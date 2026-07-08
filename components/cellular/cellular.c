/**
 * @file cellular.c
 * @brief Connection supervisor: A76XX (SIM7600-personality) PPP bring-up via
 *        esp_modem, MQTT over the resulting netif via esp-mqtt, surfaced to
 *        the app as ::CELLULAR_EVENT.
 *
 * @note **Three separate FreeRTOS tasks touch this file** — see
 *       docs/state_machine.md §1 for the full breakdown:
 *         - `supervisor_task()`, created by cellular_init(), runs the FSM below.
 *         - ESP-IDF's default event-loop task runs ip_event_handler() and
 *           ppp_status_event_handler() (registered on the global IP_EVENT /
 *           NETIF_PPP_STATUS bases), and will also run whatever handler your
 *           app registers on CELLULAR_EVENT.
 *         - esp-mqtt's own internal task (spawned by esp_mqtt_client_start())
 *           runs mqtt_event_handler().
 *       `s_events` (an event group) is the thread-safe handoff from the first
 *       two tasks *into* `supervisor_task`; esp_event_post() is the handoff
 *       *out* to the app, always dispatched on the event-loop task.
 *
 * State flow per attempt (see docs/state_machine.md §3 for the diagram):
 *   CREATE_DCE  -- build netif + DTE/DCE, create the modem device
 *   CONNECT     -- switch to DATA mode, wait for IP_EVENT_PPP_GOT_IP
 *   MQTT        -- start esp-mqtt, block until connection is lost
 *   TEARDOWN    -- stop MQTT, back to COMMAND mode; retry, or after
 *                  CELLULAR_RECONNECT_MAX_ATTEMPTS reset the modem
 *                  (AT+CRESET, + optional GPIO pulse) and recreate the DCE.
 *   After CELLULAR_MAX_RESET_CYCLES consecutive reset cycles never reach
 *   MQTT, CELLULAR_EVENT_ERROR is posted once and a long backoff applied.
 */

#include <string.h>
#include "cellular.h"
#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_ppp.h"
#include "esp_modem_api.h"
#include "mqtt_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"

#if CONFIG_CELLULAR_HAS_RESET_GPIO
#include "driver/gpio.h"
#endif

ESP_EVENT_DEFINE_BASE(CELLULAR_EVENT);

static const char *TAG = "cellular";

/** @name Event group bits
 * Set by ip_event_handler() / mqtt_event_handler() (other tasks), waited on
 * by supervisor_task(). See docs/state_machine.md §2 for why an event group
 * rather than a queue.
 * @{
 */
#define BIT_PPP_GOT_IP  BIT0 /**< Set on IP_EVENT_PPP_GOT_IP. */
#define BIT_PPP_LOST_IP BIT1 /**< Set on IP_EVENT_PPP_LOST_IP. */
#define BIT_MQTT_LOST   BIT2 /**< Set on MQTT_EVENT_DISCONNECTED. */
/** @} */

/** @brief supervisor_task() states — see docs/state_machine.md §3 for the transition diagram. */
typedef enum {
    SV_CREATE_DCE, /**< (Re)build the PPP netif + DTE/DCE and create the modem device. */
    SV_CONNECT,    /**< Switch the DCE to data mode and wait for a PPP IP lease. */
    SV_MQTT,       /**< Connected: run esp-mqtt, block until the link is lost. */
    SV_TEARDOWN,   /**< Tear down MQTT/PPP after a failure; decide retry vs. modem reset. */
} sv_state_t;

static cellular_config_t        s_config;
static EventGroupHandle_t       s_events;
static esp_netif_t              *s_netif;
static esp_modem_dce_t          *s_dce;
static esp_mqtt_client_handle_t s_mqtt;
/** Guards s_mqtt's whole lifecycle (create in start_mqtt(), destroy in
 *  stop_mqtt(), both on supervisor_task) against concurrent use from
 *  cellular_mqtt_publish(), which may be called from any other task — see
 *  docs/state_machine.md §7. */
static SemaphoreHandle_t        s_mqtt_lock;
static uint8_t                  s_failures     = 0;
static uint8_t                  s_reset_cycles = 0;
/** Whether CELLULAR_EVENT_LOST has already been posted for the current run
 *  of consecutive failures -- guards against re-posting it on every single
 *  TEARDOWN cycle while stuck retrying past CELLULAR_LOST_EVENT_THRESHOLD. */
static bool                     s_lost_posted  = false;

/** @brief Reset the failure/reset-cycle counters once a connection is fully up. Called from mqtt_event_handler(). */
static void mark_connected(void) {
    s_failures     = 0;
    s_reset_cycles = 0;
    s_lost_posted  = false;
}

/**
 * @brief Handler for the global `IP_EVENT` base; only PPP_GOT_IP/LOST_IP are of interest.
 * @note Runs on the **default event-loop task**, not supervisor_task(). Only
 *       touches the event group — never calls into esp_modem/esp-mqtt
 *       directly, keeping it fast and safe to call from that shared task.
 */
static void ip_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data) {
    if (id == IP_EVENT_PPP_GOT_IP) {
        ip_event_got_ip_t *evt = (ip_event_got_ip_t *)data;
        ESP_LOGI(TAG, "PPP got IP: " IPSTR, IP2STR(&evt->ip_info.ip));
        xEventGroupClearBits(s_events, BIT_PPP_LOST_IP);
        xEventGroupSetBits(s_events, BIT_PPP_GOT_IP);
    } else if (id == IP_EVENT_PPP_LOST_IP) {
        ESP_LOGW(TAG, "PPP lost IP");
        xEventGroupSetBits(s_events, BIT_PPP_LOST_IP);
    }
}

/**
 * @brief Handler for lwIP's `NETIF_PPP_STATUS` base (link-establishment sub-states,
 *        auth failures, etc.) — logged only, not acted on.
 * @note Runs on the default event-loop task. Diagnostic aid for bring-up:
 *       raise the log level to see phase-by-phase PPP negotiation.
 */
static void ppp_status_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data) {
    ESP_LOGD(TAG, "PPP status event %d", (int)id);
}

/**
 * @brief Handler registered directly on the esp-mqtt client instance.
 * @note Runs on **esp-mqtt's own internal task** (spawned inside
 *       esp_mqtt_client_start()) — a third task, distinct from both
 *       supervisor_task() and the default event-loop task. Signals
 *       supervisor_task() via the event group (MQTT_EVENT_DISCONNECTED) and
 *       the app via esp_event_post() (SUBSCRIBED -> READY, DATA -> MQTT_DATA).
 */
static void mqtt_event_handler(void *arg, esp_event_base_t base, int32_t event_id, void *event_data) {
    esp_mqtt_event_handle_t event = (esp_mqtt_event_handle_t)event_data;
    switch ((esp_mqtt_event_id_t)event_id) {
    case MQTT_EVENT_CONNECTED:
        ESP_LOGI(TAG, "MQTT connected, subscribing to %s", s_config.sub_topic);
        esp_mqtt_client_subscribe(event->client, s_config.sub_topic, 0);
        break;
    case MQTT_EVENT_SUBSCRIBED:
        mark_connected();
        esp_event_post(CELLULAR_EVENT, CELLULAR_EVENT_READY, NULL, 0, portMAX_DELAY);
        break;
    case MQTT_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "MQTT disconnected");
        xEventGroupSetBits(s_events, BIT_MQTT_LOST);
        break;
    case MQTT_EVENT_DATA: {
        /* Truncate to the fixed-size event payload — matches this project's
         * short command grammar ("BLK:200", "ROT:100", "5", ...). */
        cellular_mqtt_data_t msg = {0};
        size_t tlen = (size_t)event->topic_len < sizeof(msg.topic) - 1 ? (size_t)event->topic_len : sizeof(msg.topic) - 1;
        size_t plen = (size_t)event->data_len  < sizeof(msg.payload) - 1 ? (size_t)event->data_len  : sizeof(msg.payload) - 1;
        memcpy(msg.topic, event->topic, tlen);
        memcpy(msg.payload, event->data, plen);
        esp_event_post(CELLULAR_EVENT, CELLULAR_EVENT_MQTT_DATA, &msg, sizeof(msg), portMAX_DELAY);
        break;
    }
    default:
        break;
    }
}

/**
 * @brief Create and start the esp-mqtt client for the current s_config.
 * @note Called from supervisor_task() when entering ::SV_MQTT. Only this
 *       function and stop_mqtt() ever assign s_mqtt, both under s_mqtt_lock,
 *       so cellular_mqtt_publish() never sees a partially-constructed client.
 * @return ESP_OK if the client was created and its connect attempt started
 *         (does not mean connected yet — that's MQTT_EVENT_CONNECTED, async).
 */
static esp_err_t start_mqtt(void) {
    esp_mqtt_client_config_t cfg = {0};
    cfg.broker.address.uri    = s_config.mqtt_uri;
    cfg.credentials.client_id = s_config.client_id;
    if (s_config.username[0] != '\0') {
        cfg.credentials.username                    = s_config.username;
        cfg.credentials.authentication.password     = s_config.password;
    }
    esp_mqtt_client_handle_t client = esp_mqtt_client_init(&cfg);
    if (!client) return ESP_FAIL;
    esp_mqtt_client_register_event(client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL);
    esp_err_t err = esp_mqtt_client_start(client);
    if (err != ESP_OK) {
        esp_mqtt_client_destroy(client);
        return err;
    }
    xSemaphoreTake(s_mqtt_lock, portMAX_DELAY);
    s_mqtt = client;
    xSemaphoreGive(s_mqtt_lock);
    return ESP_OK;
}

/**
 * @brief Stop and destroy the esp-mqtt client, if one exists.
 * @note Called from supervisor_task() in ::SV_TEARDOWN. Holds s_mqtt_lock for
 *       the whole stop+destroy, so a cellular_mqtt_publish() call from
 *       another task either completes first (publish holds the lock too) or
 *       sees ESP_ERR_INVALID_STATE afterwards — never a dangling handle.
 */
static void stop_mqtt(void) {
    xSemaphoreTake(s_mqtt_lock, portMAX_DELAY);
    if (s_mqtt) {
        esp_mqtt_client_stop(s_mqtt);
        esp_mqtt_client_destroy(s_mqtt);
        s_mqtt = NULL;
    }
    xSemaphoreGive(s_mqtt_lock);
}

/**
 * @brief Reset the modem after CELLULAR_RECONNECT_MAX_ATTEMPTS consecutive failures.
 *
 * Software reset first (`AT+CRESET`, mirrors the old AVR firmware's
 * behaviour), then an optional hardware pulse on `CELLULAR_RESET_GPIO_NUM` if
 * `CELLULAR_HAS_RESET_GPIO` is enabled. Blocks for ~10s afterwards to give the
 * modem firmware time to finish rebooting before the caller recreates the DCE.
 *
 * @note Called from supervisor_task() (::SV_TEARDOWN) — safe to block here,
 *       nothing else depends on this task in the meantime.
 */
static void reset_modem(void) {
    ESP_LOGW(TAG, "Resetting modem (reset cycle %d)", s_reset_cycles);
    if (s_dce) {
        esp_modem_set_mode(s_dce, ESP_MODEM_MODE_COMMAND);
        esp_modem_command(s_dce, "AT+CRESET\r", NULL, 10000);
    }
#if CONFIG_CELLULAR_HAS_RESET_GPIO
    gpio_set_level(CONFIG_CELLULAR_RESET_GPIO_NUM, 0);
    vTaskDelay(pdMS_TO_TICKS(200));
    gpio_set_level(CONFIG_CELLULAR_RESET_GPIO_NUM, 1);
#endif
    vTaskDelay(pdMS_TO_TICKS(10000)); /* let modem firmware finish rebooting */
}

/**
 * @brief The connection supervisor: owns s_dce/s_netif/s_mqtt end to end.
 *
 * Runs forever on its own task (created by cellular_init()). Spends most of
 * its time blocked in xEventGroupWaitBits(), woken up by ip_event_handler()
 * or mqtt_event_handler() running on their own tasks — see the file-level
 * comment and docs/state_machine.md for the full picture. Never returns.
 *
 * @param arg Unused (FreeRTOS task signature).
 */
static void supervisor_task(void *arg) {
    sv_state_t state = SV_CREATE_DCE;

    while (1) {
        switch (state) {

        case SV_CREATE_DCE: {
            esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_PPP();
            s_netif = esp_netif_new(&netif_cfg);
            if (!s_netif) {
                ESP_LOGE(TAG, "esp_netif_new failed");
                vTaskDelay(pdMS_TO_TICKS(5000));
                break;
            }

            esp_modem_dte_config_t dte_cfg = ESP_MODEM_DTE_DEFAULT_CONFIG();
            dte_cfg.uart_config.tx_io_num = CONFIG_CELLULAR_UART_TX_PIN;
            dte_cfg.uart_config.rx_io_num = CONFIG_CELLULAR_UART_RX_PIN;
            dte_cfg.uart_config.baud_rate = CONFIG_CELLULAR_UART_BAUD;
#if CONFIG_CELLULAR_UART_FLOW_CONTROL
            dte_cfg.uart_config.rts_io_num  = CONFIG_CELLULAR_UART_RTS_PIN;
            dte_cfg.uart_config.cts_io_num  = CONFIG_CELLULAR_UART_CTS_PIN;
            dte_cfg.uart_config.flow_control = ESP_MODEM_FLOW_CONTROL_HW;
#else
            dte_cfg.uart_config.rts_io_num  = -1;
            dte_cfg.uart_config.cts_io_num  = -1;
            dte_cfg.uart_config.flow_control = ESP_MODEM_FLOW_CONTROL_NONE;
#endif

            esp_modem_dce_config_t dce_cfg = ESP_MODEM_DCE_DEFAULT_CONFIG(s_config.apn);
            s_dce = esp_modem_new_dev(ESP_MODEM_DCE_SIM7600, &dte_cfg, &dce_cfg, s_netif);
            if (!s_dce) {
                ESP_LOGE(TAG, "esp_modem_new_dev failed");
                esp_netif_destroy(s_netif);
                s_netif = NULL;
                vTaskDelay(pdMS_TO_TICKS(5000));
                break;
            }
            state = SV_CONNECT;
            break;
        }

        case SV_CONNECT: {
            xEventGroupClearBits(s_events, BIT_PPP_GOT_IP | BIT_PPP_LOST_IP);

            /* Only queryable in COMMAND mode (the UART only speaks AT here,
             * not once set_mode(DATA) switches it to carrying PPP frames) --
             * logged to help diagnose carrier-side connectivity issues, e.g.
             * a registered-but-no-data-service SIM/APN. */
            int rssi = 0, ber = 0, reg_state = -1;
            if (esp_modem_get_signal_quality(s_dce, &rssi, &ber) == ESP_OK) {
                ESP_LOGI(TAG, "Signal quality: rssi=%d ber=%d", rssi, ber);
            }
            if (esp_modem_get_network_registration_state(s_dce, &reg_state) == ESP_OK) {
                ESP_LOGI(TAG, "Network registration state: %d", reg_state);
            }

            if (esp_modem_set_mode(s_dce, ESP_MODEM_MODE_DATA) != ESP_OK) {
                ESP_LOGE(TAG, "set_mode(DATA) failed");
                state = SV_TEARDOWN;
                break;
            }
            EventBits_t bits = xEventGroupWaitBits(s_events, BIT_PPP_GOT_IP | BIT_PPP_LOST_IP,
                                                    pdFALSE, pdFALSE,
                                                    pdMS_TO_TICKS(CONFIG_CELLULAR_CONNECT_TIMEOUT_MS));
            if (bits & BIT_PPP_GOT_IP) {
                state = SV_MQTT;
            } else {
                ESP_LOGW(TAG, "PPP connect timed out or dropped");
                esp_modem_set_mode(s_dce, ESP_MODEM_MODE_COMMAND);
                state = SV_TEARDOWN;
            }
            break;
        }

        case SV_MQTT: {
            xEventGroupClearBits(s_events, BIT_MQTT_LOST);
            if (start_mqtt() != ESP_OK) {
                ESP_LOGE(TAG, "MQTT start failed");
                state = SV_TEARDOWN;
                break;
            }
            xEventGroupWaitBits(s_events, BIT_MQTT_LOST | BIT_PPP_LOST_IP,
                                 pdFALSE, pdFALSE, portMAX_DELAY);
            ESP_LOGW(TAG, "Connection lost, tearing down");
            state = SV_TEARDOWN;
            break;
        }

        case SV_TEARDOWN: {
            stop_mqtt();
            if (s_dce) esp_modem_set_mode(s_dce, ESP_MODEM_MODE_COMMAND);
            s_failures++;

            if (!s_lost_posted && s_failures >= CONFIG_CELLULAR_LOST_EVENT_THRESHOLD) {
                /* Only fires once per run of consecutive failures -- a single
                 * transient blip that reconnects quickly never reaches here. */
                esp_event_post(CELLULAR_EVENT, CELLULAR_EVENT_LOST, NULL, 0, portMAX_DELAY);
                s_lost_posted = true;
            }

            if (s_failures < CONFIG_CELLULAR_RECONNECT_MAX_ATTEMPTS) {
                vTaskDelay(pdMS_TO_TICKS(3000));
                state = SV_CONNECT;
                break;
            }

            s_failures = 0;
            s_reset_cycles++;
            reset_modem();
            if (s_dce)   { esp_modem_destroy(s_dce); s_dce = NULL; }
            if (s_netif) { esp_netif_destroy(s_netif); s_netif = NULL; }

            if (s_reset_cycles >= CONFIG_CELLULAR_MAX_RESET_CYCLES) {
                ESP_LOGE(TAG, "Giving up after %d modem reset cycles", s_reset_cycles);
                esp_event_post(CELLULAR_EVENT, CELLULAR_EVENT_ERROR, NULL, 0, portMAX_DELAY);
                s_reset_cycles = 0;
                vTaskDelay(pdMS_TO_TICKS(60000)); /* long backoff before trying the whole thing again */
            }
            state = SV_CREATE_DCE;
            break;
        }
        }
    }
}

/**
 * @brief See cellular.h for the public contract; this side just wires up the
 *        event group, the two esp_event registrations this file owns
 *        (IP_EVENT and NETIF_PPP_STATUS — mqtt_event_handler is registered
 *        later, per-client, from start_mqtt()), the optional reset GPIO, and
 *        starts supervisor_task().
 */
esp_err_t cellular_init(const cellular_config_t *config) {
    if (!config) return ESP_ERR_INVALID_ARG;
    memcpy(&s_config, config, sizeof(s_config));

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;

    s_events = xEventGroupCreate();
    if (!s_events) return ESP_ERR_NO_MEM;

    s_mqtt_lock = xSemaphoreCreateMutex();
    if (!s_mqtt_lock) return ESP_ERR_NO_MEM;

    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, ip_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(NETIF_PPP_STATUS, ESP_EVENT_ANY_ID, ppp_status_event_handler, NULL));

#if CONFIG_CELLULAR_HAS_RESET_GPIO
    gpio_config_t io_cfg = {
        .pin_bit_mask = 1ULL << CONFIG_CELLULAR_RESET_GPIO_NUM,
        .mode         = GPIO_MODE_OUTPUT,
    };
    gpio_config(&io_cfg);
    gpio_set_level(CONFIG_CELLULAR_RESET_GPIO_NUM, 1);
#endif

    BaseType_t ok = xTaskCreate(supervisor_task, "cellular_sv", 4096, NULL, 5, NULL);
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

esp_err_t cellular_mqtt_publish(const char *topic, const char *payload, int qos, bool retain) {
    if (!topic || !payload) return ESP_ERR_INVALID_ARG;

    esp_err_t err = ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_mqtt_lock, portMAX_DELAY);
    if (s_mqtt) {
        int msg_id = esp_mqtt_client_publish(s_mqtt, topic, payload, 0, qos, retain ? 1 : 0);
        err = (msg_id >= 0) ? ESP_OK : ESP_FAIL;
    }
    xSemaphoreGive(s_mqtt_lock);
    return err;
}

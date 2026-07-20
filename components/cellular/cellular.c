/**
 * @file cellular.c
 * @brief Connection supervisor: A76XX (SIM7600-personality) PPP bring-up via
 *        esp_modem, MQTT over the resulting netif via esp-mqtt, surfaced to
 *        the app as ::CELLULAR_EVENT.
 *
 * @note **Three separate FreeRTOS tasks touch this file** — see
 *       ../../docs/ARCHITECTURE.md §3.1 for the full breakdown:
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
 * State flow per attempt (see ../../docs/ARCHITECTURE.md §3.3 for the table):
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
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <ctype.h>
#include <time.h>
#include "cellular.h"
#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_ppp.h"
#include "esp_netif_sntp.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "esp_modem_api.h"
#include "mqtt_client.h"
#include "frame_mngr.h"
#include "frame_partition.h"
#include "power_sense.h"
#include "led_indicator.h"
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
 * by supervisor_task(). See ../../docs/ARCHITECTURE.md §3.1 for why an event group
 * rather than a queue.
 * @{
 */
#define BIT_PPP_GOT_IP      BIT0 /**< Set on IP_EVENT_PPP_GOT_IP. */
#define BIT_PPP_LOST_IP     BIT1 /**< Set on IP_EVENT_PPP_LOST_IP. */
#define BIT_MQTT_LOST       BIT2 /**< Set on MQTT_EVENT_DISCONNECTED. */
#define BIT_MQTT_SUBSCRIBED BIT3 /**< Set on MQTT_EVENT_SUBSCRIBED -- see SV_MQTT's subscribe-ack timeout. */
#define BIT_SNTP_SYNCED     BIT4 /**< Set on a completed SNTP sync -- see on_sntp_synced(). */
/** @} */

/** @brief supervisor_task() states — see ../../docs/ARCHITECTURE.md §3.3 for the transition table. */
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
 *  ../../docs/ARCHITECTURE.md §3.1. */
static SemaphoreHandle_t        s_mqtt_lock;
static uint8_t                  s_failures     = 0;
static uint8_t                  s_reset_cycles = 0;
/** Whether CELLULAR_EVENT_LOST has already been posted for the current run
 *  of consecutive failures -- guards against re-posting it on every single
 *  TEARDOWN cycle while stuck retrying past CELLULAR_LOST_EVENT_THRESHOLD. */
static bool                     s_lost_posted  = false;
/** Gates the "MQTT connected" SMS to once per "online session" -- set true
 *  once it's actually been sent (see notify_connected_if_pending()), reset
 *  to false whenever CELLULAR_EVENT_LOST is posted so the *next* connect
 *  (first time or a recovery -- both look the same from here) sends it
 *  again. */
static bool                     s_connected_notified = false;
/** Bounds notify_connected_if_pending()'s retries -- every attempt forces a
 *  reconnect regardless of whether the SMS itself actually sent (see its doc
 *  comment), so retrying forever would turn a slow/flaky send into an
 *  unbounded reconnect storm. Reset to 0 alongside s_connected_notified. */
static uint8_t                  s_connected_notify_attempts = 0;
#define CONNECTED_NOTIFY_MAX_ATTEMPTS 3U
/** Set right before deliberately suspending an active DATA session (SMS
 *  check/notification via a COMMAND-mode round trip) -- doing that always
 *  kills the live MQTT/PPP session underneath, so SV_TEARDOWN checks this to
 *  tell that self-inflicted teardown apart from a real failure: it skips the
 *  failure counter and CELLULAR_EVENT_LOST/notification entirely rather than
 *  treating our own scheduled SMS work as an outage. Always consumed
 *  (cleared) the moment SV_TEARDOWN is next reached, whatever the cause. */
static bool                     s_deliberate_suspend = false;
/** True once mark_connected() has fired at least once since boot -- gates
 *  whether a SV_TEARDOWN represents a real, meaningful "connection lost"
 *  (something that was working stopped working) versus just still trying to
 *  get online for the first time after a boot/power cycle, which isn't a
 *  loss of anything and would otherwise send a confusing "Connection lost"
 *  notification before the device ever connected once. */
static bool                     s_ever_connected = false;
/** Sends the one-time "Device booted up" SMS from the first free COMMAND-mode
 *  window in SV_CONNECT (see check_sms()) rather than at boot itself, since
 *  the modem isn't guaranteed responsive yet that early. */
static bool                     s_boot_notified = false;
/** Set when giving up after CELLULAR_MAX_RESET_CYCLES; consumed (SMS sent)
 *  from the next SV_CONNECT window rather than immediately -- right after a
 *  modem reset it's rarely responsive enough yet to actually send anything. */
static bool                     s_notify_giving_up = false;
/** Runtime on/off switch for the data connection -- see cellular_set_data_enabled(). */
static bool                     s_data_enabled = true;
/** Set by cellular_set_data_enabled(false); consumed (SMS sent) from
 *  SV_TEARDOWN's self-inflicted-teardown branch, where the modem has just
 *  been put back in COMMAND mode -- unlike the boot/giving-up notifications,
 *  the modem was fully functional moments ago (this isn't a cold start or
 *  post-reset state), so there's no need to defer/retry this one further. */
static bool                     s_notify_disabled = false;
/** Set once (on_sntp_synced()) and never cleared -- sntp_get_sync_status()
 *  is NOT a persistent "are we synced" flag despite the name: per its own
 *  doc comment, it reports SNTP_SYNC_STATUS_COMPLETED only momentarily right
 *  after a sync, then resets to SNTP_SYNC_STATUS_RESET while waiting for the
 *  *next* periodic resync (CONFIG_LWIP_SNTP_UPDATE_DELAY, 1h default) --
 *  even though the system clock it already set stays perfectly valid in the
 *  meantime. Checking that status directly (as an earlier version of this
 *  file did) made message_prefix() incorrectly flip back to "no time
 *  sync" once an hour. */
static bool                     s_time_synced = false;
/** Sends the one-time SIM-balance query SMS (CELLULAR_BALANCE_SMS_TEXT to
 *  CELLULAR_BALANCE_SMS_NUMBER) from the same SV_CONNECT window as
 *  "Device booted up" -- same retry-until-success pattern as
 *  s_boot_notified. Set true once the *query* sends successfully, which is
 *  not the same as having a reply yet (see s_balance_known). */
static bool                     s_balance_requested = false;
/** True once handle_balance_reply() has successfully parsed a reply --
 *  s_balance_credito/s_balance_data_gb are only meaningful when this is
 *  true. Never reset once set (the last known balance is better than none
 *  until the next boot re-queries it). */
static bool                     s_balance_known    = false;
/** Captured verbatim as substrings from the carrier's reply (see
 *  handle_balance_reply()) rather than parsed into a number -- both fields
 *  use ',' as the decimal separator (Argentine format) and nothing here
 *  does math on them, so reproducing the carrier's own formatting exactly
 *  is simpler and less error-prone than round-tripping through a float. */
static char                     s_balance_credito[16] = "";
static char                     s_balance_data_gb[16] = "";

/** @brief Reset the failure/reset-cycle counters once a connection is fully up. Called from mqtt_event_handler(). */
static void mark_connected(void) {
    s_failures      = 0;
    s_reset_cycles  = 0;
    s_lost_posted   = false;
    s_ever_connected = true;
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
        if (esp_mqtt_client_subscribe(event->client, s_config.sub_topic, 0) < 0) {
            /* Doesn't mean the connection is dead -- SV_MQTT's
             * CELLULAR_SUBSCRIBE_TIMEOUT_MS wait (guarding exactly this: no
             * BIT_MQTT_SUBSCRIBED ever arriving) will catch it either way. */
            ESP_LOGW(TAG, "esp_mqtt_client_subscribe() rejected immediately");
        }
        break;
    case MQTT_EVENT_SUBSCRIBED:
        mark_connected();
        xEventGroupSetBits(s_events, BIT_MQTT_SUBSCRIBED);
        esp_event_post(CELLULAR_EVENT, CELLULAR_EVENT_READY, NULL, 0, portMAX_DELAY);
        break;
    case MQTT_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "MQTT disconnected");
        xEventGroupSetBits(s_events, BIT_MQTT_LOST);
        break;
    case MQTT_EVENT_DATA: {
        if (event->retain) {
            /* A retained message is whatever was last published to this
             * topic, replayed by the broker to every new subscriber -- not
             * a command anyone actually just sent. Without this, a stray
             * retained publish (e.g. leftover from manual testing) gets
             * re-delivered and re-"received" as a command on every single
             * (re)connect, forever, until someone remembers to clear it on
             * the broker (publish empty with retain=true). */
            ESP_LOGI(TAG, "Ignoring retained message on topic %.*s", event->topic_len, event->topic);
            break;
        }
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
    /* Default keepalive is 120s, and esp-mqtt pings at half that (~60s) --
     * meaning a silently-dead link (e.g. an Rx Break that never gets a
     * reaction, see ../../docs/ARCHITECTURE.md §9) can take on the order of two
     * minutes to actually surface as MQTT_EVENT_DISCONNECTED. Shortening
     * this is a much less disruptive way to catch that sooner than reacting
     * to Rx Break directly (tried and reverted -- forced reconnects far more
     * often than warranted). */
    cfg.session.keepalive = CONFIG_CELLULAR_MQTT_KEEPALIVE_S;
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
 * @brief Compact mode name for the STA report -- distinguishes the
 *        background loop, ping-pong, and strip-color-rotate mode, all
 *        three of which otherwise looked identical as "MANUAL" before
 *        frame_mngr_status_t exposed pingpong_enabled/stripcolor_enabled.
 */
static const char *mode_label(const frame_mngr_status_t *fm) {
    if (fm->loop_enabled) return "LOOP";
    if (fm->pingpong_enabled) return "PPG";
    if (fm->stripcolor_enabled) return "SCR";
    return "MANUAL";
}

/** @brief Full-sentence equivalent of mode_label(), for the verbose MQTT report. */
static const char *mode_label_verbose(const frame_mngr_status_t *fm) {
    if (fm->loop_enabled) return "automatic loop";
    if (fm->pingpong_enabled) return "ping-pong mode";
    if (fm->stripcolor_enabled) return "strip-color-rotate mode";
    return "manual (paused)";
}

/**
 * @brief Builds the "STA" SMS reply body: current display/loop state (from
 *        frame_mngr, a deliberate exception to this component otherwise
 *        being topic/content-agnostic -- a status report is inherently
 *        cross-cutting), fresh signal/registration readings (we're already
 *        in command mode here, so no extra cost to ask), and frame storage
 *        stats.
 * @param link_status Caller-supplied label for the connection context this
 *        check is running in -- PPP/MQTT are necessarily both down at the
 *        exact instant any SMS check runs (COMMAND mode has no live PPP
 *        session by definition), so this can't be read back live; currently
 *        always "RECONNECTING", check_sms()'s only remaining caller
 *        (SV_CONNECT, a real outage in progress -- the actual point of this
 *        feature).
 * @note Called from supervisor_task(), synchronously, from within check_sms().
 */
static void build_status_report(char *buf, size_t buf_size, const char *link_status) {
    frame_mngr_status_t fm;
    frame_mngr_get_status(&fm);

    int rssi = 0, ber = 0, reg_state = -1;
    esp_modem_get_signal_quality(s_dce, &rssi, &ber);
    esp_modem_get_network_registration_state(s_dce, &reg_state);

    int pwr_mv = power_sense_read_mv();
    int pwr_ma = power_sense_calc_ma(pwr_mv);

    /* "\nSALDO=$" (8) + up to sizeof(s_balance_credito)-1 (15) + "/" (1) +
     * up to sizeof(s_balance_data_gb)-1 (15) + "GB" (2) + NUL (1) = 42
     * worst case -- sized with headroom so -Wformat-truncation can prove
     * this snprintf never truncates. */
    char balance_line[48] = "";
#if CONFIG_CELLULAR_BALANCE_CHECK_ENABLED
    if (s_balance_known) {
        snprintf(balance_line, sizeof(balance_line), "\nSALDO=$%s/%sGB", s_balance_credito, s_balance_data_gb);
    }
#endif

    /* Ping-pong/strip-color mode is distinguished via MODE below (PPG/SCR
     * vs. LOOP/MANUAL), but their actual colors are deliberately left out
     * of this compact report -- real SMS-segment budget (this is meant to
     * stay under ~160 chars, a single segment) for information that's
     * usually not what's being asked about via the backup channel. Full
     * detail either way is in the verbose MQTT report. */

    snprintf(buf, buf_size,
             "FRM=%u BRI=%u%% BLK=%u ROT=%s%u MODE=%s\n"
             "LINK=%s RSSI=%d REG=%d\n"
             "PWR=%dmV/%dmA LED=%s NET=%s\n"
             "FRAMES=%u/%u%s",
             (unsigned)fm.frame_num, (unsigned)fm.brightness, (unsigned)fm.blink_ms,
             fm.rotate_reversed ? "-" : "", (unsigned)fm.rotate_ms,
             mode_label(&fm),
             link_status, rssi, reg_state,
             pwr_mv, pwr_ma,
             led_indicator_get_state() ? "ON" : "OFF",
             cellular_data_enabled() ? "ON" : "OFF",
             (unsigned)frame_partition_frame_count(), (unsigned)frame_partition_capacity(),
             balance_line);
}

/** @brief Plain-English name for an esp_modem network registration state code. */
static const char *reg_state_description(int reg_state) {
    switch (reg_state) {
        case 0:  return "not registered, not searching";
        case 1:  return "registered (home network)";
        case 2:  return "searching for network";
        case 3:  return "registration denied";
        case 5:  return "registered (roaming)";
        default: return "unknown";
    }
}

/**
 * @brief Full-sentence status report for the MQTT log topic (unlike
 *        build_status_report(), not constrained to fit in a 160-char SMS).
 */
static void build_status_report_verbose(char *buf, size_t buf_size, const char *link_status) {
    frame_mngr_status_t fm;
    frame_mngr_get_status(&fm);

    int rssi = 0, ber = 0, reg_state = -1;
    esp_modem_get_signal_quality(s_dce, &rssi, &ber);
    esp_modem_get_network_registration_state(s_dce, &reg_state);

    int pwr_mv = power_sense_read_mv();
    int pwr_ma = power_sense_calc_ma(pwr_mv);

    /* " Balance: $" (11) + up to 15 + " credito, " (10) + up to 15 +
     * "GB data." (8) + NUL (1) = 60 worst case -- see build_status_report()'s
     * balance_line for why this is sized with headroom rather than exactly. */
    char balance_line[72] = "";
#if CONFIG_CELLULAR_BALANCE_CHECK_ENABLED
    if (s_balance_known) {
        snprintf(balance_line, sizeof(balance_line), " Balance: $%s credito, %sGB data.",
                 s_balance_credito, s_balance_data_gb);
    }
#endif

    snprintf(buf, buf_size,
             "Frame %u loaded, brightness %u%%, blink %ums, rotation %s%ums, mode: %s.\n"
             "Link: %s. Signal RSSI %d, registration: %s.\n"
             "Power sense: %dmV, %dmA calculated. LED indicator: %s. Data connection: %s.%s\n"
             "Ping-pong colors: ball #%06X, background #%06X. Strip colors: #%06X/#%06X/#%06X.\n"
             "Frames stored: %u of %u.",
             (unsigned)fm.frame_num, (unsigned)fm.brightness, (unsigned)fm.blink_ms,
             fm.rotate_reversed ? "reversed, " : "", (unsigned)fm.rotate_ms,
             mode_label_verbose(&fm),
             link_status, rssi, reg_state_description(reg_state),
             pwr_mv, pwr_ma,
             led_indicator_get_state() ? "on" : "off",
             cellular_data_enabled() ? "on" : "off",
             balance_line,
             (unsigned)fm.pingpong_ball_color, (unsigned)fm.pingpong_bg_color,
             (unsigned)fm.stripcolor[0], (unsigned)fm.stripcolor[1], (unsigned)fm.stripcolor[2],
             (unsigned)frame_partition_frame_count(), (unsigned)frame_partition_capacity());
}

/**
 * @brief Parses one "+CMGL: <index>,\"REC UNREAD\",\"<sender>\",..." header line.
 * @return true if index/sender were extracted; the rest of the line (status,
 *         timestamp) is intentionally ignored.
 */
static bool parse_cmgl_header(const char *line, int *index, char *sender, size_t sender_size) {
    const char *colon = strchr(line, ':');
    if (!colon) return false;
    char status[24] = {0};
    char sender_buf[32] = {0};
    if (sscanf(colon + 1, " %d,\"%23[^\"]\",\"%31[^\"]\"", index, status, sender_buf) < 3) {
        return false;
    }
    strlcpy(sender, sender_buf, sender_size);
    return true;
}

/**
 * @brief True if `known_number` (a full E.164 string, e.g. "+5491131281402")
 *        could plausibly be `sender`'s number.
 * @note Matches on just the last 10 digits rather than the whole string --
 *       carriers inconsistently include the leading "+"/country code, and
 *       Argentine mobile numbers carry a "9" mobile-access-code digit seen
 *       to be dropped in the caller-ID field in practice (a number
 *       configured as "+5491131281402" showing up as sender
 *       "+541131281402").
 */
static bool number_matches(const char *sender, const char *known_number) {
    size_t len = strlen(known_number);
    if (len < 10) return false;
    return strstr(sender, known_number + (len - 10)) != NULL;
}

/**
 * @brief True if `sender` is one of the two configured notify numbers, or if
 *        neither is configured (trust-all default, matching the old
 *        CELLULAR_SMS_TRUSTED_NUMBER behavior when left blank).
 */
static bool is_trusted_sender(const char *sender) {
    bool any_configured = (CONFIG_CELLULAR_NOTIFY_NUMBER_1[0] != '\0') ||
                          (CONFIG_CELLULAR_NOTIFY_NUMBER_2[0] != '\0');
    if (!any_configured) return true;
    return number_matches(sender, CONFIG_CELLULAR_NOTIFY_NUMBER_1) ||
           number_matches(sender, CONFIG_CELLULAR_NOTIFY_NUMBER_2);
}

/**
 * @brief Writes "CONFIG_DEVICE_ID <timestamp> " (including trailing space)
 *        into buf: CONFIG_DEVICE_ID identifies which physical device sent
 *        this, since multiple devices may share the same MQTT topics and
 *        trusted SMS numbers; the timestamp is a human-readable local
 *        (America/Argentina/Buenos_Aires, fixed UTC-3 -- see the TZ set in
 *        cellular_init(), no DST rules needed since Argentina hasn't
 *        observed DST since 2009) datetime once SNTP has completed a sync,
 *        or a boot-uptime marker (matching ESP_LOG's own "(123456)"
 *        ms-since-boot convention, so it can still be cross-referenced
 *        against the serial log) while no wall-clock time is available yet.
 * @note Always reflects the moment this is called -- i.e. when the message
 *       being built actually happened -- not whenever it's eventually
 *       delivered/read.
 */
static void message_prefix(char *buf, size_t len) {
    char ts[40];
    if (s_time_synced) {
        time_t now = time(NULL);
        struct tm tm_local;
        localtime_r(&now, &tm_local);
        strftime(ts, sizeof(ts), "%d/%m/%Y %H:%M:%S ", &tm_local);
    } else {
        snprintf(ts, sizeof(ts), "[no time sync, t=%lldms] ", (long long)(esp_timer_get_time() / 1000));
    }
    snprintf(buf, len, "%s %s", CONFIG_DEVICE_ID, ts);
}

/** @brief esp_modem_send_sms() wrapper that prefixes the same device ID + timestamp used for MQTT logs (see message_prefix()). */
static esp_err_t send_sms_ts(const char *number, const char *text) {
    char prefix[64];
    message_prefix(prefix, sizeof(prefix));
    char full[264]; /* message_prefix() (<=63 bytes) + the largest SMS reply, build_status_report()'s 181-byte compact status report (grown for NET=/mode-label state) */
    snprintf(full, sizeof(full), "%s%s", prefix, text);
    esp_err_t err = esp_modem_send_sms(s_dce, number, full);
    if (err != ESP_OK) {
        /* Unlike check_sms()'s "AT+CMGL failed" WARN, this path was
         * previously silent on failure -- every notify_numbers() caller
         * (boot/connected/lost/disabled/giving-up notifications, plus SMS
         * command replies) just saw a bare false/no-op with nothing in the
         * log explaining why, making "the notification never arrived"
         * indistinguishable from "it was never attempted". */
        ESP_LOGW(TAG, "SMS send to %s failed: %s", number, esp_err_to_name(err));
    }
    return err;
}

#if CONFIG_CELLULAR_BALANCE_CHECK_ENABLED
/**
 * @brief Sends CELLULAR_BALANCE_SMS_TEXT to CELLULAR_BALANCE_SMS_NUMBER to
 *        trigger the carrier's automated balance reply (see
 *        parse_balance_reply()).
 * @note Deliberately bypasses send_sms_ts() -- the carrier's automated
 *       system matches the message body against a fixed set of keywords
 *       (e.g. "SALDO"), so this must go out verbatim, not prefixed with our
 *       own device ID/timestamp the way every other outbound SMS is.
 */
static esp_err_t send_balance_request(void) {
    esp_err_t err = esp_modem_send_sms(s_dce, CONFIG_CELLULAR_BALANCE_SMS_NUMBER, CONFIG_CELLULAR_BALANCE_SMS_TEXT);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Balance query send to %s failed: %s", CONFIG_CELLULAR_BALANCE_SMS_NUMBER, esp_err_to_name(err));
    }
    return err;
}
#endif

/**
 * @brief Sends `text` to both configured notify numbers (best-effort -- an
 *        empty/failed one doesn't block the other). Assumes the modem is
 *        already in COMMAND mode.
 * @return true if at least one configured number's send actually succeeded,
 *         or if neither is configured (nothing to do). false means every
 *         configured send failed -- e.g. the modem isn't registered on the
 *         network yet (the case right after boot or right after a modem
 *         reset, before AT+CMGS has anything to work with) -- so a caller
 *         using this to gate a one-shot notification (see s_boot_notified,
 *         s_notify_giving_up) knows to retry later rather than silently
 *         losing the message.
 */
static bool notify_numbers(const char *text) {
    bool any_configured = false;
    bool any_ok = false;
    if (CONFIG_CELLULAR_NOTIFY_NUMBER_1[0] != '\0') {
        any_configured = true;
        if (send_sms_ts(CONFIG_CELLULAR_NOTIFY_NUMBER_1, text) == ESP_OK) any_ok = true;
    }
    if (CONFIG_CELLULAR_NOTIFY_NUMBER_2[0] != '\0') {
        any_configured = true;
        if (send_sms_ts(CONFIG_CELLULAR_NOTIFY_NUMBER_2, text) == ESP_OK) any_ok = true;
    }
    return !any_configured || any_ok;
}

#if CONFIG_CELLULAR_BALANCE_CHECK_ENABLED
/**
 * @brief True if `sender` is CELLULAR_BALANCE_SMS_NUMBER (the carrier's
 *        balance-query shortcode, e.g. "152").
 * @note Deliberately an exact match, not number_matches()'s last-10-digits
 *       substring match -- shortcodes are typically 3-6 digits, shorter
 *       than the 10 number_matches() requires (it returns false outright
 *       below that length), and don't carry a country code/leading digit
 *       to be inconsistent about the way a real MSISDN does.
 */
static bool is_balance_sender(const char *sender) {
    return strcmp(sender, CONFIG_CELLULAR_BALANCE_SMS_NUMBER) == 0;
}

/**
 * @brief Extracts the credit and remaining-data figures from Personal
 *        (Argentina)'s automated SALDO reply, e.g.:
 *        "Tu credito es de 0 y vence 31/12. Ingresa a nuestra app Mi
 *        Personal Flow https://mipersonal.personal.com.ar/webview/... para
 *        conocer tus consumos. Tenes 24,07 Gb de datos y vencen el 21/07."
 * @note Captures both figures as raw substrings (not parsed into a number)
 *       -- they use ',' as the decimal separator (Argentine format) and
 *       nothing here does arithmetic on them, so reproducing the carrier's
 *       own formatting verbatim is simpler and less lossy than round-
 *       tripping through a float. Carrier-specific: a different carrier's
 *       reply wording will need different marker strings here.
 * @param credito  Out: e.g. "0" or "150,50". At least credito_size bytes.
 * @param data_gb  Out: e.g. "24,07". At least data_gb_size bytes.
 * @return true if both figures were found.
 */
static bool parse_balance_reply(const char *body, char *credito, size_t credito_size,
                                 char *data_gb, size_t data_gb_size) {
    static const char CREDITO_MARKER[] = "credito es de ";
    static const char DATA_MARKER[]    = "Tenes ";

    const char *p = strstr(body, CREDITO_MARKER);
    if (!p) return false;
    p += sizeof(CREDITO_MARKER) - 1;
    size_t i = 0;
    while (p[i] && (isdigit((unsigned char)p[i]) || p[i] == ',' || p[i] == '.') && i < credito_size - 1) {
        credito[i] = p[i];
        i++;
    }
    credito[i] = '\0';
    if (i == 0) return false;

    p = strstr(body, DATA_MARKER);
    if (!p) return false;
    p += sizeof(DATA_MARKER) - 1;
    i = 0;
    while (p[i] && (isdigit((unsigned char)p[i]) || p[i] == ',' || p[i] == '.') && i < data_gb_size - 1) {
        data_gb[i] = p[i];
        i++;
    }
    data_gb[i] = '\0';
    return i > 0;
}

/**
 * @brief Parses a SALDO reply and, if successful, latches the result into
 *        s_balance_credito/s_balance_data_gb (see their doc comments).
 * @note Called from handle_cmgl_response() for the reassembled reply from
 *       CELLULAR_BALANCE_SMS_NUMBER -- this is a reply to a query *we*
 *       sent, not an inbound command, so it's processed regardless of
 *       is_trusted_sender().
 * @note Doesn't itself notify anyone -- if "Device booted up" is still
 *       pending, attempt_boot_notification() folds this into that one SMS
 *       once it's ready to send; if boot has *already* gone out (this
 *       reply arrived later than that), it sends its own standalone
 *       follow-up below instead, so the balance is never lost, just
 *       reported via whichever path is still available for it.
 */
static void handle_balance_reply(const char *body) {
    char credito[16], data_gb[16];
    if (!parse_balance_reply(body, credito, sizeof(credito), data_gb, sizeof(data_gb))) {
        ESP_LOGW(TAG, "Balance reply didn't match the expected format: %s", body);
        return;
    }
    strlcpy(s_balance_credito, credito, sizeof(s_balance_credito));
    strlcpy(s_balance_data_gb, data_gb, sizeof(s_balance_data_gb));
    s_balance_known = true;
    ESP_LOGI(TAG, "Balance: $%s credito, %sGB data", s_balance_credito, s_balance_data_gb);

    if (s_boot_notified) {
        /* "Balance: $" (10) + up to 15 + " credito, " (10) + up to 15 +
         * "GB data" (7) + NUL (1) = 58 worst case -- headroom for the same
         * reason as build_status_report()'s balance_line. */
        char report[72];
        snprintf(report, sizeof(report), "Balance: $%s credito, %sGB data", s_balance_credito, s_balance_data_gb);
        notify_numbers(report);
    }
}

/** Counts attempts at the boot notification while waiting for the balance
 *  reply so it can be combined into one SMS -- see
 *  attempt_boot_notification(). Bounded by
 *  CELLULAR_BOOT_BALANCE_WAIT_ATTEMPTS so a slow/failed carrier reply can't
 *  delay "Device booted up" indefinitely. */
static uint8_t s_boot_wait_attempts = 0;
#endif // CONFIG_CELLULAR_BALANCE_CHECK_ENABLED

/**
 * @brief Attempts the one-time "Device booted up" notification. When
 *        CELLULAR_BALANCE_CHECK_ENABLED, waits up to
 *        CELLULAR_BOOT_BALANCE_WAIT_ATTEMPTS total calls for the SIM
 *        balance reply first so both can go out as a single SMS ("Device
 *        booted up. Balance: ...") instead of two.
 * @note The single place both of s_boot_notified's callers (SV_CONNECT's
 *       free window and notify_connected_if_pending()) go through, so they
 *       share one wait budget and one combine-or-not decision instead of
 *       racing into two different versions of the same one-shot message.
 *       If the balance reply arrives after this already gave up and sent
 *       without it, handle_balance_reply() sends it as its own follow-up.
 */
static void attempt_boot_notification(void) {
    if (s_boot_notified) return;
#if CONFIG_CELLULAR_BALANCE_CHECK_ENABLED
    if (!s_balance_known && s_boot_wait_attempts < CONFIG_CELLULAR_BOOT_BALANCE_WAIT_ATTEMPTS) {
        s_boot_wait_attempts++;
        return;
    }
    if (s_balance_known) {
        /* "Device booted up. Balance: $" (29) + up to 15 + " credito, " (10)
         * + up to 15 + "GB data." (8) + NUL (1) = 78 worst case. */
        char msg[96];
        snprintf(msg, sizeof(msg), "Device booted up. Balance: $%s credito, %sGB data.",
                 s_balance_credito, s_balance_data_gb);
        s_boot_notified = notify_numbers(msg);
        return;
    }
#endif
    s_boot_notified = notify_numbers("Device booted up");
}

/** @brief Case-insensitive match of a (possibly whitespace-padded) SMS body against CELLULAR_SMS_TRIGGER. */
static bool body_matches_trigger(const char *body) {
    while (*body == ' ' || *body == '\t') body++;
    size_t len = strlen(body);
    while (len > 0 && (body[len - 1] == ' ' || body[len - 1] == '\t' ||
                        body[len - 1] == '\r' || body[len - 1] == '\n')) {
        len--;
    }
    size_t trigger_len = strlen(CONFIG_CELLULAR_SMS_TRIGGER);
    return len == trigger_len && strncasecmp(body, CONFIG_CELLULAR_SMS_TRIGGER, trigger_len) == 0;
}

/**
 * @brief Parses body as the same "CMD"+payload grammar the MQTT command
 *        topic uses (first 3 characters are the command, case-insensitive
 *        since this is typically hand-typed, rest is the payload) and
 *        replies with a short OK/ERR ack rather than a full status report --
 *        deliberately terse, unlike build_status_report()'s reply to
 *        CELLULAR_SMS_TRIGGER, to keep this cheap to send when signal is
 *        marginal (the exact scenario this backup channel exists for).
 * @note frame_mngr_cmd_dispatch() applies the same validation and
 *       internal-only (CON/DIS) rejection either way, so an SMS command
 *       can't do anything an MQTT command couldn't.
 */
static void handle_sms_command(const char *sender, const char *body) {
    char trimmed[32] = {0};
    strlcpy(trimmed, body, sizeof(trimmed));

    char *start = trimmed;
    while (*start == ' ' || *start == '\t') start++;
    size_t len = strlen(start);
    while (len > 0 && (start[len - 1] == ' ' || start[len - 1] == '\t' ||
                        start[len - 1] == '\r' || start[len - 1] == '\n')) {
        start[--len] = '\0';
    }

    if (len < 3) {
        ESP_LOGW(TAG, "SMS command too short: '%s'", start);
        send_sms_ts(sender, "ERR unrecognized command");
        return;
    }

    char cmd[4] = {0};
    memcpy(cmd, start, 3);
    for (int i = 0; i < 3; i++) {
        cmd[i] = (char)toupper((unsigned char)cmd[i]);
    }
    const char *payload = start + 3;

    /* "NET" toggles the data connection itself (see cellular_set_data_enabled())
     * and "OUT" toggles the status LED (see led_indicator_handle_cmd()) --
     * neither is a frame_mngr command, so both are special-cased here the
     * same way main.c special-cases them for the MQTT path. Re-enabling NET
     * ("NET1") after a deliberate lockdown can only ever arrive over SMS. */
    bool ok;
    if (strcmp(cmd, "NET") == 0) {
        ok = cellular_handle_net_cmd(payload);
    } else if (strcmp(cmd, "OUT") == 0) {
        ok = led_indicator_handle_cmd(payload);
    } else {
        ok = frame_mngr_cmd_dispatch(cmd, payload);
    }
    char reply[48];
    snprintf(reply, sizeof(reply), "%s %s%s%s", ok ? "OK" : "ERR", cmd, payload[0] ? " " : "", payload);
    ESP_LOGI(TAG, "Replying to SMS command from %s: %s", sender, reply);
    send_sms_ts(sender, reply);
}

/** @brief Deletes SMS at `index` from storage. Shared by handle_one_sms() and handle_cmgl_response()'s balance-aggregation path. */
static void delete_sms(int index) {
    char del_cmd[24];
    snprintf(del_cmd, sizeof(del_cmd), "AT+CMGD=%d\r", index);
    esp_modem_at(s_dce, del_cmd, NULL, 5000);
}

/**
 * @brief Handles one parsed "REC UNREAD" entry: replies if it's from a
 *        trusted sender, then deletes it regardless (matched or not) so the
 *        mailbox never fills up. CELLULAR_SMS_TRIGGER ("STA") gets the full
 *        status report; anything else is tried as a command via
 *        handle_sms_command().
 * @note Never called for a reply from CELLULAR_BALANCE_SMS_NUMBER --
 *       handle_cmgl_response() intercepts those before they get here (see
 *       its own doc comment for why).
 */
static void handle_one_sms(int index, const char *sender, const char *body, const char *link_status) {
    if (!is_trusted_sender(sender)) {
        ESP_LOGW(TAG, "Ignoring SMS from untrusted sender %s", sender);
    } else if (body_matches_trigger(body)) {
        char report[181]; /* ~155 (original, worst-case-with-balance) + ~8 for "NET=OFF" -- headroom over the ~160-char single-SMS-segment target, see build_status_report(). */
        build_status_report(report, sizeof(report), link_status);
        ESP_LOGI(TAG, "Replying to %s SMS from %s", CONFIG_CELLULAR_SMS_TRIGGER, sender);
        send_sms_ts(sender, report);
    } else {
        handle_sms_command(sender, body);
    }
    delete_sms(index);
}

/**
 * @brief Splits an AT+CMGL="REC UNREAD" response into (header, body) pairs
 *        and dispatches each to handle_one_sms().
 * @note Assumes a single-line message body per entry (true for our short
 *       "STA"/command grammar) -- a multi-line body would desync the parser.
 * @note CELLULAR_BALANCE_SMS_NUMBER is a special case: Personal's SALDO
 *       reply is long enough that the network splits it across multiple
 *       concatenated SMS (observed: 2 separate "REC UNREAD" entries, same
 *       sender and timestamp, each holding one half of the text -- AT+CMGL
 *       text mode doesn't surface the UDH concatenation metadata that would
 *       let this be detected more precisely, so "same shortcode, same
 *       batch" is the heuristic used instead). Every message from that
 *       sender in this batch has its body concatenated (in listing order,
 *       which matches part order) into balance_body and deleted immediately;
 *       parse_balance_reply() only runs once, on the reassembled whole,
 *       after the loop -- running it per-fragment (the original bug here)
 *       fails on both halves, since neither contains both markers alone.
 */
static void handle_cmgl_response(char *resp, const char *link_status) {
    char *saveptr = NULL;
    char *line = strtok_r(resp, "\r\n", &saveptr);
#if CONFIG_CELLULAR_BALANCE_CHECK_ENABLED
    char balance_body[400] = "";
#endif
    while (line) {
        int index;
        char sender[32];
        if (strncmp(line, "+CMGL:", 6) == 0 && parse_cmgl_header(line, &index, sender, sizeof(sender))) {
            char *body = strtok_r(NULL, "\r\n", &saveptr);
            if (body) {
#if CONFIG_CELLULAR_BALANCE_CHECK_ENABLED
                if (is_balance_sender(sender)) {
                    strlcat(balance_body, body, sizeof(balance_body));
                    delete_sms(index);
                } else
#endif
                {
                    handle_one_sms(index, sender, body, link_status);
                }
            }
        }
        line = strtok_r(NULL, "\r\n", &saveptr);
    }
#if CONFIG_CELLULAR_BALANCE_CHECK_ENABLED
    if (balance_body[0] != '\0') {
        handle_balance_reply(balance_body);
    }
#endif
}

/**
 * @brief Checks for, and replies to, a pending status-request SMS.
 * @param link_status Passed through to build_status_report() -- see its doc
 *        comment for why this can't just be read live.
 * @note Assumes the modem is *already* in COMMAND mode with no live PPP
 *       session to disturb -- free to call from SV_CONNECT (every retry
 *       attempt already passes through COMMAND mode before dialing) with
 *       zero additional disruption. Do not call this while a data session is
 *       actually up -- see cellular_set_data_enabled() ("NET0") for how to
 *       deliberately get one down first if SMS access is needed on demand.
 */
static void check_sms(const char *link_status) {
    esp_err_t txt_err = esp_modem_sms_txt_mode(s_dce, true);
    esp_err_t cs_err = esp_modem_sms_character_set(s_dce);
    ESP_LOGI(TAG, "Checking for SMS (txt_mode=%s, charset=%s)...",
             esp_err_to_name(txt_err), esp_err_to_name(cs_err));
    char resp[CONFIG_ESP_MODEM_C_API_STR_MAX];
    if (esp_modem_at_raw(s_dce, "AT+CMGL=\"REC UNREAD\"\r", resp, "OK", "ERROR", 10000) == ESP_OK) {
        ESP_LOGI(TAG, "AT+CMGL response: [%s]", resp);
        handle_cmgl_response(resp, link_status);
    } else {
        ESP_LOGW(TAG, "SMS check: AT+CMGL failed");
    }

    /* Clear every message regardless of status, not just the "REC UNREAD"
     * ones just handled above -- otherwise old read/sent messages pile up
     * in the SMS storage until it's full, and the network starts rejecting
     * new incoming SMS outright (a "+SMS FULL" URC) before they ever reach
     * "REC UNREAD" for us to see at all. */
    esp_modem_at(s_dce, "AT+CMGD=1,4\r", NULL, 5000);
}

/**
 * @brief Sends the "MQTT connected" SMS once per online session (see
 *        s_connected_notified), briefly suspending the just-established data
 *        session to do so, since a notification can only be sent with the
 *        UART in COMMAND mode.
 * @note Called from supervisor_task() (::SV_MQTT), right after the
 *       subscribe-ack succeeds -- "as close as possible" to actually
 *       connecting, whether this is the very first connect after boot or a
 *       recovery (both look identical from here, and both get the
 *       notification). That mode switch always kills the MQTT session it
 *       just established (a PPP LCP/IPCP renegotiation doesn't leave
 *       esp-mqtt's TCP socket alive underneath, even when it gets the same
 *       IP straight back) -- so rather than gamble on detecting whether it
 *       survived, this unconditionally forces BIT_PPP_LOST_IP so the
 *       SV_MQTT wait loop tears down and redials cleanly, flagged via
 *       s_deliberate_suspend so SV_TEARDOWN treats it as expected, not a
 *       real failure (no failure counted, no CELLULAR_EVENT_LOST, no
 *       re-notifying on the resulting redial -- that combination is what
 *       caused an infinite reconnect loop before this guard existed, since
 *       CELLULAR_LOST_EVENT_THRESHOLD=1 posted CELLULAR_EVENT_LOST on
 *       literally every one of these self-inflicted drops). Only consumed
 *       (s_connected_notified set true) on an actual successful send, same
 *       retry-until-success pattern as s_boot_notified.
 */
static void notify_connected_if_pending(void) {
    if (s_boot_notified && s_connected_notified) {
        /* Nothing left pending -- the common case once both have gone out. */
        return;
    }
    if (s_connected_notify_attempts >= CONNECTED_NOTIFY_MAX_ATTEMPTS) {
        /* Gave up forcing more reconnects purely to deliver these -- see
         * s_connected_notify_attempts. If "Device booted up" is still
         * pending at this point, it keeps getting free, no-reconnect-cost
         * retries from SV_CONNECT on every future genuine disconnect/retry
         * cycle regardless (this shared budget only bounds how many *extra*,
         * self-inflicted reconnects we're willing to force just for these
         * SMS). STA/SMS still reports the real connection state on request,
         * and the MQTT log line doesn't depend on either of these. */
        return;
    }
    s_connected_notify_attempts++;

    if (esp_modem_set_mode(s_dce, ESP_MODEM_MODE_COMMAND) != ESP_OK) {
        ESP_LOGW(TAG, "Connected notification: couldn't suspend data mode, skipping");
        return;
    }
    /* Try whichever of the two is still pending -- both share this one
     * disruptive COMMAND-mode window/reconnect rather than each separately
     * justifying their own, so this function keeps getting called (up to
     * CONNECTED_NOTIFY_MAX_ATTEMPTS total) for as long as *either* is still
     * missing, not just "MQTT connected" specifically (see the top-of-function
     * check above -- fixed from an earlier version that stopped retrying
     * entirely the moment s_connected_notified went true, even if
     * s_boot_notified never had). */
    attempt_boot_notification();
    if (!s_connected_notified) {
        s_connected_notified = notify_numbers("MQTT connected");
    }

    s_deliberate_suspend = true;
    xEventGroupClearBits(s_events, BIT_PPP_GOT_IP | BIT_PPP_LOST_IP | BIT_MQTT_LOST);
    esp_modem_set_mode(s_dce, ESP_MODEM_MODE_DATA);
    xEventGroupSetBits(s_events, BIT_PPP_LOST_IP);
}

/**
 * @brief The connection supervisor: owns s_dce/s_netif/s_mqtt end to end.
 *
 * Runs forever on its own task (created by cellular_init()). Spends most of
 * its time blocked in xEventGroupWaitBits(), woken up by ip_event_handler()
 * or mqtt_event_handler() running on their own tasks — see the file-level
 * comment and ../../docs/ARCHITECTURE.md §3 for the full picture. Never returns.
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
            /* Modems default to command echo ON; the purpose-built esp_modem
             * helpers (get_signal_quality, etc.) apparently tolerate that
             * fine, but generic esp_modem_at() calls (used for AT+CMGL, since
             * there's no typed helper for SMS listing) do not -- without
             * this, they capture the echoed command itself as "the response"
             * and return success in ~200ms, never actually seeing the real
             * OK/data. */
            esp_err_t echo_err = esp_modem_set_echo(s_dce, false);
            if (echo_err != ESP_OK) {
                ESP_LOGW(TAG, "esp_modem_set_echo(false) failed: %s", esp_err_to_name(echo_err));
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

            /* Tried first, before check_sms() below -- that call can block
             * up to ~10s on its own AT+CMGL timeout when the modem isn't
             * responsive yet, and right after boot/a modem reset that's
             * exactly the common case. Sending the notification first gets
             * it out (once the modem *is* responsive enough) one retry
             * cycle sooner than it otherwise would. Only consumed on an
             * actual successful send -- an attempt this early frequently
             * fails silently (not registered on the network yet), so this
             * retries on the next SV_CONNECT pass rather than giving up. */
            attempt_boot_notification();
            if (s_notify_giving_up) {
                s_notify_giving_up = !notify_numbers("Still offline after repeated reconnect/reset attempts, retrying");
            }

#if CONFIG_CELLULAR_BALANCE_CHECK_ENABLED
            /* Attempted independently of (and in parallel with) the boot
             * notification above -- both face the same "is the modem/network
             * ready yet" uncertainty and both already retry every pass until
             * they succeed, so there's nothing to gain by serializing one
             * behind the other. attempt_boot_notification() is what actually
             * waits for s_balance_known before sending, up to
             * CELLULAR_BOOT_BALANCE_WAIT_ATTEMPTS -- gating the query itself
             * on s_boot_notified would deadlock against that wait. */
            if (!s_balance_requested) {
                s_balance_requested = (send_balance_request() == ESP_OK);
            }
#endif

            /* Free while we're here anyway -- no PPP session up yet to
             * disturb, and this runs on every retry, i.e. exactly when the
             * connection is broken and an SMS backup channel matters most. */
            check_sms("RECONNECTING");

            bool data_disabled =
#if CONFIG_CELLULAR_DISABLE_DATA_CONNECTION
                true; /* compile-time SMS-only test mode */
#else
                !s_data_enabled; /* runtime SMS-only mode, toggled live via the "NET" command */
#endif
            if (data_disabled) {
                /* SMS-only mode: never dial data (so MQTT never starts
                 * either), just stay here re-checking SMS every few seconds. */
                vTaskDelay(pdMS_TO_TICKS(5000));
                break;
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
            xEventGroupClearBits(s_events, BIT_MQTT_LOST | BIT_MQTT_SUBSCRIBED);
            if (start_mqtt() != ESP_OK) {
                ESP_LOGE(TAG, "MQTT start failed");
                state = SV_TEARDOWN;
                break;
            }

            /* MQTT_EVENT_CONNECTED alone isn't "ready" -- the broker still
             * has to ack the subscribe (MQTT_EVENT_SUBSCRIBED) before the
             * app is told CELLULAR_EVENT_READY. Without this bounded wait, a
             * broker that accepts the connection but never acks (or never
             * even receives) the subscribe would leave the supervisor
             * sitting here indefinitely -- "connected" at the transport
             * level, but never functional, with no path back to a retry. */
            EventBits_t sub_bits = xEventGroupWaitBits(s_events, BIT_MQTT_SUBSCRIBED | BIT_MQTT_LOST | BIT_PPP_LOST_IP,
                                                        pdFALSE, pdFALSE,
                                                        pdMS_TO_TICKS(CONFIG_CELLULAR_SUBSCRIBE_TIMEOUT_MS));
            if (!(sub_bits & BIT_MQTT_SUBSCRIBED)) {
                ESP_LOGW(TAG, "MQTT connected but never subscribed within %dms, tearing down",
                         CONFIG_CELLULAR_SUBSCRIBE_TIMEOUT_MS);
                state = SV_TEARDOWN;
                break;
            }

            notify_connected_if_pending();

            /* If either "Device booted up" or "MQTT connected" hasn't
             * actually gone out yet, don't just silently skip it for this
             * entire online session -- keep retrying every 5s until both
             * succeed or CONNECTED_NOTIFY_MAX_ATTEMPTS is reached, still
             * watching for a real disconnect throughout. */
            bool torn_down = false;
            while (!(s_boot_notified && s_connected_notified) && s_connected_notify_attempts < CONNECTED_NOTIFY_MAX_ATTEMPTS) {
                EventBits_t bits = xEventGroupWaitBits(s_events, BIT_MQTT_LOST | BIT_PPP_LOST_IP | BIT_SNTP_SYNCED,
                                                        pdFALSE, pdFALSE, pdMS_TO_TICKS(5000));
                if (bits & (BIT_MQTT_LOST | BIT_PPP_LOST_IP)) {
                    torn_down = true;
                    break;
                }
                if (bits & BIT_SNTP_SYNCED) {
                    /* Safe to publish from here -- supervisor_task, not the
                     * lwIP task on_sntp_synced() actually runs on (see its
                     * warning comment). */
                    xEventGroupClearBits(s_events, BIT_SNTP_SYNCED);
                    cellular_mqtt_publish(s_config.pub_topic, "SNTP time synced", 0, false);
                }
                notify_connected_if_pending();
            }

            /* Blocks here for as long as the connection stays up -- SMS is
             * only actively checked from SV_CONNECT's free COMMAND-mode
             * window (every retry) or on demand via "NET0" (see
             * cellular_set_data_enabled()), not on any timer while stably
             * connected; that forced-hourly-peek approach was dropped since
             * it cost a real, visible reconnect every time just to check for
             * messages that usually weren't there. Also where a periodic
             * SNTP resync (see BIT_SNTP_SYNCED) gets logged to MQTT. */
            while (!torn_down) {
                EventBits_t bits = xEventGroupWaitBits(s_events, BIT_MQTT_LOST | BIT_PPP_LOST_IP | BIT_SNTP_SYNCED,
                                                        pdFALSE, pdFALSE, portMAX_DELAY);
                if (bits & (BIT_MQTT_LOST | BIT_PPP_LOST_IP)) {
                    break;
                }
                xEventGroupClearBits(s_events, BIT_SNTP_SYNCED);
                cellular_mqtt_publish(s_config.pub_topic, "SNTP time synced", 0, false);
            }
            ESP_LOGW(TAG, "Connection lost, tearing down");
            state = SV_TEARDOWN;
            break;
        }

        case SV_TEARDOWN: {
            stop_mqtt();
            if (s_dce) esp_modem_set_mode(s_dce, ESP_MODEM_MODE_COMMAND);

            if (s_deliberate_suspend) {
                /* We caused this drop ourselves (notify_connected_if_pending()'s
                 * SMS, or a "NET0" command) -- not a real failure, so don't
                 * count it, don't post CELLULAR_EVENT_LOST, and don't reset
                 * s_connected_notified. Just redial immediately, same as any
                 * other quick retry. */
                s_deliberate_suspend = false;
                if (s_notify_disabled) {
                    /* Already in COMMAND mode a couple lines up. Data was
                     * fully functional moments ago (this is a deliberate
                     * "NET0" lockdown, not a cold start/post-reset state), so
                     * no need to defer/retry this one the way boot/giving-up
                     * are. */
                    s_notify_disabled = false;
                    notify_numbers("MQTT disabled via NET0. Device now running SMS-only. Text NET1 to reconnect.");
                }
                vTaskDelay(pdMS_TO_TICKS(3000));
                state = SV_CONNECT;
                break;
            }

            s_failures++;

            if (s_ever_connected && !s_lost_posted && s_failures >= CONFIG_CELLULAR_LOST_EVENT_THRESHOLD) {
                /* Only fires once per run of consecutive failures -- a single
                 * transient blip that reconnects quickly never reaches here. */
                esp_event_post(CELLULAR_EVENT, CELLULAR_EVENT_LOST, NULL, 0, portMAX_DELAY);
                s_lost_posted = true;
                /* A real loss -- the next connect (first time or a recovery,
                 * indistinguishable from here) should get the "MQTT
                 * connected" notification again, with a fresh retry budget. */
                s_connected_notified = false;
                s_connected_notify_attempts = 0;
                /* Already in COMMAND mode a couple lines up -- free to send
                 * from here. */
                notify_numbers("Connection lost");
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
                /* s_dce was just destroyed above -- can't send from here.
                 * Consumed from the next SV_CONNECT window instead, once a
                 * fresh DCE exists and has had a chance to register. */
                s_notify_giving_up = true;
                vTaskDelay(pdMS_TO_TICKS(60000)); /* long backoff before trying the whole thing again */
            }
            state = SV_CREATE_DCE;
            break;
        }
        }
    }
}

/**
 * @brief esp_netif_sntp sync notification.
 *
 * @warning Runs on **lwIP's own TCP/IP task** (sntp_sync_time() is invoked
 *          via tcpip_callback()), not supervisor_task -- that task's stack
 *          is sized for lwIP's own needs, not for calling deep into
 *          esp-mqtt's client code. An earlier version of this function
 *          called cellular_mqtt_publish() directly from here (~340 bytes of
 *          stack-resident buffers, plus esp_mqtt_client_publish()'s own
 *          frame-serialization stack use on top) and reliably crashed shortly
 *          after with an assert deep in an unrelated FreeRTOS queue -- the
 *          classic signature of a stack overflow corrupting nearby heap
 *          memory. Keep this callback itself minimal: set s_time_synced
 *          (the persistent "do we have valid wall-clock time" flag
 *          message_prefix() checks) and BIT_SNTP_SYNCED, nothing else --
 *          the actual MQTT publish is done from supervisor_task (a
 *          comfortably-sized 4096-byte stack), see SV_MQTT.
 */
static void on_sntp_synced(struct timeval *tv) {
    s_time_synced = true;
    ESP_LOGI(TAG, "SNTP time synced: %lld", (long long)tv->tv_sec);
    xEventGroupSetBits(s_events, BIT_SNTP_SYNCED);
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

    /* Fixed UTC-3, no DST rules -- Argentina hasn't observed DST since 2009.
     * Purely a local libc setting, doesn't depend on connectivity; affects
     * every localtime_r() call from here on, in particular message_prefix(). */
    setenv("TZ", "ART3", 1);
    tzset();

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

    /* Started once, up front: SNTP just needs IP connectivity, which it gets
     * (and keeps re-syncing on, periodically) opportunistically whenever the
     * PPP link happens to be up, independent of supervisor_task()'s state --
     * no need to hook this to any particular connect event. wait_for_sync is
     * false since this must not block cellular_init(); on_sntp_synced() sets
     * s_time_synced once a sync actually completes, which is what
     * message_prefix() checks whenever a log/SMS line actually needs one. */
    esp_sntp_config_t sntp_cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG(CONFIG_CELLULAR_SNTP_SERVER);
    sntp_cfg.wait_for_sync = false;
    sntp_cfg.sync_cb = on_sntp_synced;
    esp_err_t sntp_err = esp_netif_sntp_init(&sntp_cfg);
    if (sntp_err != ESP_OK) {
        ESP_LOGW(TAG, "esp_netif_sntp_init() failed: %s", esp_err_to_name(sntp_err));
    }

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

    char prefix[64];
    message_prefix(prefix, sizeof(prefix));
    char full_payload[464]; /* message_prefix() (<=63 bytes) + the largest log line, cellular_publish_status()'s 400-byte verbose report */
    snprintf(full_payload, sizeof(full_payload), "%s%s", prefix, payload);

    esp_err_t err = ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_mqtt_lock, portMAX_DELAY);
    if (s_mqtt) {
        int msg_id = esp_mqtt_client_publish(s_mqtt, topic, full_payload, 0, qos, retain ? 1 : 0);
        err = (msg_id >= 0) ? ESP_OK : ESP_FAIL;
    }
    xSemaphoreGive(s_mqtt_lock);
    return err;
}

esp_err_t cellular_publish_status(void) {
    char report[400];
    build_status_report_verbose(report, sizeof(report), "up");
    return cellular_mqtt_publish(s_config.pub_topic, report, 0, false);
}

esp_err_t cellular_set_data_enabled(bool enabled) {
    if (s_data_enabled == enabled) {
        return ESP_OK;
    }
    s_data_enabled = enabled;
    if (!enabled) {
        /* Drop whatever's currently up (or mid-connect) right away instead
         * of waiting for it to eventually fail on its own. Deliberate, not a
         * failure -- s_deliberate_suspend keeps SV_TEARDOWN from posting
         * CELLULAR_EVENT_LOST or sending a "Connection lost" SMS for
         * something that was explicitly asked for. */
        s_deliberate_suspend = true;
        s_notify_disabled = true;
        xEventGroupSetBits(s_events, BIT_PPP_LOST_IP);
    }
    return ESP_OK;
}

bool cellular_data_enabled(void) {
    return s_data_enabled;
}

bool cellular_handle_net_cmd(const char *payload) {
    if (payload && strcmp(payload, "0") == 0) {
        cellular_set_data_enabled(false);
        return true;
    }
    if (payload && strcmp(payload, "1") == 0) {
        cellular_set_data_enabled(true);
        return true;
    }
    return false;
}

/**
 * @file cellular.h
 * @brief Event-driven A76XX cellular connectivity + MQTT, built on esp_modem (PPP) + esp-mqtt.
 *
 * cellular_init() brings the modem up as a PPP netif and runs the standard
 * esp-mqtt client over it. Connectivity state and incoming MQTT messages are
 * delivered via the CELLULAR_EVENT esp_event base instead of a polling API:
 *
 * @code
 * esp_event_handler_register(CELLULAR_EVENT, ESP_EVENT_ANY_ID, my_handler, NULL);
 * @endcode
 *
 * `my_handler()` receives CELLULAR_EVENT_READY/LOST/ERROR with NULL event
 * data, and CELLULAR_EVENT_MQTT_DATA with a @ref cellular_mqtt_data_t* in
 * `event_data`. That handler always runs on the **default esp_event loop
 * task** — see docs/state_machine.md §4 for why, and §6 for the recommended
 * pattern to keep it non-blocking when driving the LED strips.
 *
 * @see docs/state_machine.md for the full connection-supervisor FSM diagram,
 *      the cross-task event sequence, and a PPP primer.
 */

#ifndef CELLULAR_H
#define CELLULAR_H

#include "esp_err.h"
#include "esp_event.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Runtime configuration passed once to cellular_init(). */
typedef struct {
    char apn[32];       /**< Mobile network APN, e.g. "datos.personal.com". */
    char mqtt_uri[64];  /**< Broker URI, e.g. "mqtt://broker.hivemq.com:1883". */
    char client_id[32]; /**< MQTT client identifier. */
    char topic[32];     /**< MQTT topic to subscribe to. */
    char username[32];  /**< MQTT username; leave empty ("") for no auth. */
    char password[32];  /**< MQTT password; ignored if username is empty. */
} cellular_config_t;

/** @brief Event base for all events this component posts to the default esp_event loop. */
ESP_EVENT_DECLARE_BASE(CELLULAR_EVENT);

/**
 * @brief Event IDs posted under ::CELLULAR_EVENT.
 *
 * All of these are posted to the **default** event loop, so your handler for
 * them runs on that loop's task no matter which internal task (supervisor,
 * esp-mqtt) actually triggered the post.
 */
typedef enum {
    CELLULAR_EVENT_READY = 0, /**< PPP up, MQTT connected and subscribed. event_data: NULL.
                                *   Posted from mqtt_event_handler() on MQTT_EVENT_SUBSCRIBED. */
    CELLULAR_EVENT_LOST,      /**< PPP or MQTT dropped; supervisor is retrying. event_data: NULL.
                                *   Posted from supervisor_task() when leaving the MQTT state. */
    CELLULAR_EVENT_MQTT_DATA, /**< MQTT message received. event_data: cellular_mqtt_data_t*.
                                *   Posted from mqtt_event_handler() on MQTT_EVENT_DATA. */
    CELLULAR_EVENT_ERROR,     /**< Gave up after CELLULAR_MAX_RESET_CYCLES modem-reset cycles
                                *   without reaching MQTT. event_data: NULL. Non-fatal: the
                                *   supervisor keeps retrying (with a long backoff) afterwards. */
} cellular_event_id_t;

/**
 * @brief Delivered as event_data for ::CELLULAR_EVENT_MQTT_DATA.
 *
 * Both fields are NUL-terminated and truncated to 31 characters + NUL if the
 * incoming MQTT topic/payload is longer (matches the short-command grammar
 * this project's payloads use, e.g. "BLK:200", "ROT:100", "5").
 */
typedef struct {
    char topic[32];
    char payload[32];
} cellular_mqtt_data_t;

/**
 * @brief Bring up the modem/PPP/MQTT stack and start the connection supervisor task.
 *
 * Safe to call from a minimal app_main(): internally calls esp_netif_init() and
 * esp_event_loop_create_default(), tolerating ESP_ERR_INVALID_STATE if the
 * caller already did so.
 *
 * @param config Fully populated configuration; copied internally, caller may
 *               discard it after this call returns.
 * @return
 *  - ESP_OK on success (supervisor task started); does not block waiting for
 *    a connection — watch for ::CELLULAR_EVENT_READY.
 *  - ESP_ERR_INVALID_ARG if @p config is NULL.
 *  - ESP_ERR_NO_MEM if the event group or supervisor task could not be created.
 *  - Any other esp_netif_init()/esp_event_loop_create_default() error.
 */
esp_err_t cellular_init(const cellular_config_t *config);

#ifdef __cplusplus
}
#endif

#endif // CELLULAR_H

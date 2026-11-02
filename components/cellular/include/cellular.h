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
 * task** — see ../../docs/ARCHITECTURE.md §3.1/§3.2 for why, and main.c for
 * the pattern this project uses to stay non-blocking when driving the LED
 * strips.
 *
 * @see ../../docs/ARCHITECTURE.md §3 for the full connection-supervisor FSM,
 *      the cross-task event sequence, and everything else about this component.
 */

#ifndef CELLULAR_H
#define CELLULAR_H

#include <stdbool.h>
#include "esp_err.h"
#include "esp_event.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Max MQTT subscriptions in cellular_config_t. */
#define CELLULAR_MAX_SUBS 4
/** @brief Max MQTT topic length handled (incl. NUL). */
#define CELLULAR_TOPIC_MAX 96
/** @brief Max MQTT payload delivered in ::CELLULAR_EVENT_MQTT_DATA (incl. NUL). */
#define CELLULAR_PAYLOAD_MAX 512

/** @brief Runtime configuration passed once to cellular_init(). */
typedef struct {
    char apn[32];       /**< Mobile network APN, e.g. "datos.personal.com". */
    char mqtt_uri[64];  /**< Broker URI, e.g. "mqtt://broker.hivemq.com:1883". */
    char client_id[48]; /**< MQTT client identifier (unique per unit). */
    char device_label[32]; /**< Prefix on every published line and SMS, e.g. "7/G03/U00". */
    char sub_topics[CELLULAR_MAX_SUBS][CELLULAR_TOPIC_MAX]; /**< Topics to subscribe to (QoS 1); "" = unused. */
    char pub_topic[CELLULAR_TOPIC_MAX]; /**< Log topic for human-readable lines. */
    char lwt_topic[CELLULAR_TOPIC_MAX]; /**< Last Will topic ("" = none): broker publishes "0" retained if we vanish. */
    bool persistent_session; /**< Keep the session (and queued QoS 1 messages) across reconnects. */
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
    CELLULAR_EVENT_LOST,      /**< PPP or MQTT dropped and stayed down for
                                *   CELLULAR_LOST_EVENT_THRESHOLD consecutive
                                *   reconnect failures (debounced -- a single
                                *   transient drop that reconnects quickly
                                *   never posts this). event_data: NULL.
                                *   Posted once from supervisor_task(), in
                                *   SV_TEARDOWN, per run of failures. */
    CELLULAR_EVENT_MQTT_DATA, /**< MQTT message received. event_data: cellular_mqtt_data_t*.
                                *   Posted from mqtt_event_handler() on MQTT_EVENT_DATA. */
    CELLULAR_EVENT_ERROR,     /**< Gave up after CELLULAR_MAX_RESET_CYCLES modem-reset cycles
                                *   without reaching MQTT. event_data: NULL. Non-fatal: the
                                *   supervisor keeps retrying (with a long backoff) afterwards. */
} cellular_event_id_t;

/**
 * @brief Delivered as event_data for ::CELLULAR_EVENT_MQTT_DATA.
 *
 * Both strings are NUL-terminated; messages longer than the buffers are
 * dropped (not truncated), since a cut JSON order would be wrong, not short.
 * Retained messages are delivered too, flagged -- the handler decides
 * (e.g. accept a retained scene, ignore a retained command).
 */
typedef struct {
    char topic[CELLULAR_TOPIC_MAX];
    char payload[CELLULAR_PAYLOAD_MAX];
    bool retained;
} cellular_mqtt_data_t;

/**
 * @brief Optional handler for SMS commands other than NET (OUT, OVR and the
 *        display commands). Lets the app route them like any other order.
 * @return true to reply "OK", false for "ERR".
 */
typedef bool (*cellular_sms_cmd_handler_t)(const char *cmd, const char *payload);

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

/**
 * @brief Publish a message on the current MQTT connection.
 *
 * Thread-safe: may be called from any task, including from your
 * ::CELLULAR_EVENT handler (which runs on the default event-loop task) —
 * internally serialized against the supervisor tearing the MQTT client down
 * mid-publish. See ../../docs/ARCHITECTURE.md §3.1 for why that guard exists.
 *
 * @param topic   Destination topic, e.g. the installation log topic.
 * @param payload NUL-terminated payload to publish.
 * @param qos     MQTT QoS level (0, 1, or 2).
 * @param retain  Set the broker retain flag.
 * @return
 *  - ESP_OK on success (message hosted with esp-mqtt; not a delivery guarantee).
 *  - ESP_ERR_INVALID_ARG if @p topic or @p payload is NULL.
 *  - ESP_ERR_INVALID_STATE if there is no active MQTT connection right now
 *    (e.g. called before ::CELLULAR_EVENT_READY or during a reconnect).
 *  - ESP_FAIL if esp-mqtt rejected the publish.
 */
esp_err_t cellular_mqtt_publish(const char *topic, const char *payload, int qos, bool retain);

/**
 * @brief Like cellular_mqtt_publish(), but sends @p payload exactly as given
 *        (no "<label> <timestamp> " prefix) -- for machine-readable data
 *        such as JSON status, scenes and hello messages.
 */
esp_err_t cellular_mqtt_publish_raw(const char *topic, const char *payload, int qos, bool retain);

/**
 * @brief Builds and publishes the same system status report used for the
 *        SMS "STA" reply (frame/loop state, signal quality, registration
 *        state, 12V-rail presence, frame storage counts) to
 *        the configured log topic (cellular_config_t.pub_topic).
 *
 * Meant to be triggered by an MQTT command (e.g. "STA", since the MQTT
 * command grammar only looks at the first 3 bytes anyway), so it can only
 * be called while MQTT is actually connected -- the report is unconditionally
 * labeled "Link: up" rather than a caller-supplied context, unlike the SMS
 * variant which can also run mid-reconnect. Unlike the SMS report, this one
 * is a full-sentence, human-readable report (not squeezed into 160 chars).
 *
 * @return Whatever cellular_mqtt_publish() returns.
 */
esp_err_t cellular_publish_status(void);

/**
 * @brief Runtime on/off switch for the PPP/MQTT data connection -- the "NET"
 *        command's backing implementation, triggerable from either MQTT
 *        ("NET0"/"NET1" while connected) or SMS ("NET0"/"NET1", picked up on
 *        the same ~5s cadence as any other SMS command once the device is
 *        already in the SMS-only holding pattern).
 *
 * @param enabled false: stop dialing data entirely and drop any live
 *        connection immediately -- SMS becomes the only interface. true:
 *        resume normal operation (picked up within a few seconds).
 * @return ESP_OK always -- calling with the state it's already in is a no-op.
 * @note Not persisted across reboots/power cycles -- always defaults back to
 *       enabled.
 */
esp_err_t cellular_set_data_enabled(bool enabled);

/** @brief Current state set by cellular_set_data_enabled(); true (enabled) is the default. */
bool cellular_data_enabled(void);

/**
 * @brief Parses a "NET" command payload ("0" or "1") and applies it via
 *        cellular_set_data_enabled() -- the single place that decides what
 *        counts as a valid payload, shared by the MQTT ("NET0"/"NET1", see
 *        main.c) and SMS (handle_sms_command()) dispatch paths.
 * @return true if the payload was valid and applied, false otherwise.
 */
bool cellular_handle_net_cmd(const char *payload);

/** @brief Route SMS commands (except NET and the STA trigger) to @p fn. Call before cellular_init(). */
void cellular_set_sms_cmd_handler(cellular_sms_cmd_handler_t fn);

/** @brief True once the modem has answered at least one AT command since boot (for `id check`). */
bool cellular_modem_seen(void);

/** @brief True once SNTP has synced at least once (the system clock is real UTC). */
bool cellular_time_synced(void);

/**
 * @brief Boot-time GPS fix, if one was acquired.
 * @return true and fills lat/lon (decimal degrees) on a fix; false otherwise.
 */
bool cellular_get_location(double *lat, double *lon);

/** @brief Modem IMEI ("" until read, shortly after the modem first answers). */
const char *cellular_imei(void);

/** @brief True while MQTT is connected and subscribed. */
bool cellular_mqtt_ready(void);

#ifdef __cplusplus
}
#endif

#endif // CELLULAR_H

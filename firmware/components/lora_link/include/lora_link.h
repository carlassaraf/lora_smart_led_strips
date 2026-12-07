/**
 * @file lora_link.h
 * @brief The group protocol on top of sx127x: one master and its slaves on
 *        the group's channel (docs/ARCHITECTURE.md §12.5–§12.9).
 *
 * - **Clock**: the master's clock is the installation clock (UTC once SNTP
 *   has synced). Slaves align to it from every master packet, correcting
 *   for airtime: lora_link_clock_ms() is what frame_mngr renders with.
 * - **Scenes**: the master sends each new scene LORA_SCENE_REPEATS times and
 *   includes the current one in a beacon every LORA_BEACON_MS. Slaves post
 *   LORA_EVENT_SCENE; they never parse commands.
 * - **Status**: the master polls units 1..24 in turn (roll call) and on
 *   request; slaves answer with a lora_unit_status_t built by the app.
 *   Slaves never transmit unless asked.
 * - Every packet carries a truncated HMAC-SHA256 with the fleet key, and
 *   receivers drop replays by (sender, boot counter, sequence).
 *
 * One task owns the radio; the public functions only enqueue.
 */

#ifndef LORA_LINK_H
#define LORA_LINK_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "esp_event.h"
#include "frame_mngr.h"

#ifdef __cplusplus
extern "C" {
#endif

ESP_EVENT_DECLARE_BASE(LORA_EVENT);

/** @brief What a master sends: the display state, when it takes effect, and the replicated OUT/OVR orders. */
typedef struct __attribute__((packed)) {
    int64_t       at_ms;  /**< Installation time the state takes effect */
    frame_state_t state;
    uint8_t       out;    /**< OUT: status LED commanded on (1) / off (0) */
    uint8_t       ovr;    /**< OVR: luminaria-input override */
} lora_scene_t;

/** @brief A unit's report, sent by a slave when polled (also used by the master for itself). */
typedef struct __attribute__((packed)) {
    uint8_t  hwid[6];
    char     fw[16];
    uint32_t state_version;      /**< Version of the state being shown */
    uint32_t frames_version;     /**< Active frames image */
    uint32_t frames_crc;
    uint32_t frames_pending;     /**< Valid image waiting in the inactive slot (0 = none) */
    int16_t  power_mv;
    int32_t  power_ma;
    int16_t  temp_deci_c;        /**< LM35 */
    int16_t  aht_temp_deci_c;
    uint16_t aht_hum_deci_pct;
    uint8_t  flags;              /**< LORA_STATUS_FLAG_* */
    int16_t  rssi_dbm;           /**< Last packet heard from the master */
    int8_t   snr_db;
    uint32_t uptime_s;
    int16_t  clock_correction_ms; /**< Last clock correction applied (diagnostic) */
    char     last_error[48];
} lora_unit_status_t;

#define LORA_STATUS_FLAG_OUT     0x01
#define LORA_STATUS_FLAG_GATE    0x02 /**< luminaria_input_enabled() */
#define LORA_STATUS_FLAG_OVR     0x04
#define LORA_STATUS_FLAG_SYNCED  0x08 /**< Clock aligned to the master */

typedef enum {
    LORA_EVENT_LINK_UP = 0,   /**< Slave: first valid packet from its master. data: NULL */
    LORA_EVENT_SCENE,         /**< Slave: scene from the master. data: lora_scene_t */
    LORA_EVENT_STATUS,        /**< Master: a unit answered. data: lora_status_event_t */
    LORA_EVENT_UNIT_OFFLINE,  /**< Master: a unit that used to answer missed 2 polls. data: uint8_t unit */
} lora_event_id_t;

typedef struct __attribute__((packed)) {
    uint8_t  unit;
    int16_t  rssi_dbm;   /**< As heard by the master */
    int8_t   snr_db;
    lora_unit_status_t status;
} lora_status_event_t;

typedef enum { LORA_ROLE_MASTER = 1, LORA_ROLE_SLAVE = 2 } lora_role_t;

/** @brief Master: provides the scene to put in each beacon. Return false if none. */
typedef bool (*lora_scene_provider_t)(lora_scene_t *out);

/** @brief Slave: fills in this unit's status when polled. */
typedef void (*lora_status_builder_t)(lora_unit_status_t *out);

/**
 * @brief Start the link task. sx127x_init() must have succeeded.
 * @param scene_provider Master only (NULL on slaves).
 * @param status_builder Slave only (NULL on masters).
 */
esp_err_t lora_link_init(lora_role_t role, uint16_t inst, uint16_t group, uint8_t unit,
                         lora_scene_provider_t scene_provider, lora_status_builder_t status_builder);

/** @brief Installation clock in ms (see file comment). Usable before init (falls back to uptime). */
int64_t lora_link_clock_ms(void);

/** @brief Master: the clock is real UTC (set true once SNTP has synced). */
void lora_link_set_clock_is_utc(bool utc);

/** @brief Slave: whether the clock has been aligned to the master yet. */
bool lora_link_clock_synced(void);

/** @brief Master: send a new scene to the group now (with repeats). */
esp_err_t lora_link_send_scene(const lora_scene_t *scene);

/** @brief Master: poll one unit's status now (unit 1..24). */
esp_err_t lora_link_request_status(uint8_t unit);

/** @brief Master: poll every unit now (outside the regular roll call). */
esp_err_t lora_link_request_rollcall(void);

/** @brief Last RSSI/SNR heard from the master (slave), for status reports. */
void lora_link_last_signal(int16_t *rssi_dbm, int8_t *snr_db);

/** @brief Last clock correction applied (slave), ms. */
int16_t lora_link_last_clock_correction_ms(void);

/** @brief The group's channel frequency. */
uint32_t lora_link_frequency_hz(void);

#ifdef __cplusplus
}
#endif

#endif // LORA_LINK_H

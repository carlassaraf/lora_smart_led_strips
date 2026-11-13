/**
 * @file gps.h
 * @brief Location from a u-blox NEO-6M GPS receiver on its own UART
 *        (CONFIG_GPS_UART_NUM, RX CONFIG_GPS_RX_GPIO, TX CONFIG_GPS_TX_GPIO).
 *
 * A background task reads the receiver's NMEA output (1 Hz by default) and
 * keeps the latest position from $GxRMC and satellite count from $GxGGA.
 * Callers poll gps_get_status() whenever they want to check: the receiver
 * runs continuously, so a check is instant and never blocks.
 *
 * Fitted on masters only, and optional there: with no receiver (or broken
 * wiring) no valid NMEA arrives and gps_get_status() reports !present.
 */

#ifndef GPS_H
#define GPS_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool present;    /**< Valid NMEA received in the last few seconds: a receiver is talking. */
    bool fix;        /**< The receiver reports a valid position right now. */
    double lat;      /**< Degrees, south negative. Last fix this boot (0 if none yet). */
    double lon;      /**< Degrees, west negative. Last fix this boot (0 if none yet). */
    bool ever_fixed; /**< lat/lon hold a real position (from this boot). */
    uint8_t sats;    /**< Satellites used, from the latest $GxGGA. */
} gps_status_t;

/**
 * @brief Set up the UART and start the reader task. Call once.
 * @return ESP_OK, or the UART driver's error.
 */
esp_err_t gps_init(void);

/** @brief True once gps_init() has succeeded. */
bool gps_started(void);

/** @brief Snapshot of what the receiver has reported. All zero/false before gps_init(). */
void gps_get_status(gps_status_t *out);

#ifdef __cplusplus
}
#endif

#endif // GPS_H

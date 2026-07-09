/**
 * @file power_sense.h
 * @brief Reads the 12V-rail current sensor's output over ADC1 and reports a
 *        simple present/absent boolean.
 *
 * @warning The sensor's raw "12V present" output (~3.6V) exceeds the ESP32
 *          ADC's safe/accurate input range and is uncomfortably close to the
 *          absolute max voltage rating of any GPIO (~3.6V) -- it must be
 *          brought down with a resistor divider (e.g. a 1:1 10k/10k divider,
 *          halving it to ~1.8V) before reaching the configured ADC pin.
 *          CONFIG_POWER_SENSE_THRESHOLD_MV assumes that divider is in place;
 *          adjust it to match whatever ratio you actually use.
 */

#ifndef POWER_SENSE_H
#define POWER_SENSE_H

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Set up the ADC1 channel (CONFIG_POWER_SENSE_ADC_CHANNEL) used to
 *        sense the 12V rail. Call once before power_sense_12v_present().
 * @return ESP_OK on success.
 */
esp_err_t power_sense_init(void);

/**
 * @brief Takes a fresh ADC reading and reports whether the 12V rail is present.
 * @return true if the reading is at/above CONFIG_POWER_SENSE_THRESHOLD_MV.
 *         false on an ADC read error too (fails safe to "absent").
 */
bool power_sense_12v_present(void);

#ifdef __cplusplus
}
#endif

#endif // POWER_SENSE_H

/**
 * @file temp_sense.h
 * @brief Reads an LM35 board-temperature sensor over ADC1 and reports the
 *        temperature calculated from it, structured like power_sense.
 *
 * @note LM35 output is a fixed 10mV per degree C with 0mV at 0C (no zero
 *       point to calibrate empirically, unlike power_sense's ACS712) --
 *       see CONFIG_TEMP_SENSE_MV_PER_C. Temperature is reported in tenths
 *       of a degree C (deci-C) to keep one decimal place of resolution
 *       without pulling in floating point.
 *
 * @note Shares power_sense's ADC1 unit handle (see temp_sense_init()) rather
 *       than creating its own -- ESP-IDF's adc_oneshot driver only allows
 *       one adc_oneshot_new_unit() claim per physical unit at a time, and
 *       power_sense already holds ADC1's.
 */

#ifndef TEMP_SENSE_H
#define TEMP_SENSE_H

#include "esp_err.h"
#include "esp_adc/adc_oneshot.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Registers the ADC1 channel (CONFIG_TEMP_SENSE_ADC_CHANNEL) used to
 *        read the LM35 on the given, already-created ADC1 unit. Call once
 *        before temp_sense_read_mv()/_deci_c(), after power_sense_init().
 * @param adc1_handle The ADC1 unit handle from power_sense_get_adc_handle()
 *                     -- temp_sense does not create a unit of its own (see
 *                     the file-level @note): a second adc_oneshot_new_unit()
 *                     claim on ADC1 would fail now that power_sense holds it.
 * @return ESP_OK on success, ESP_ERR_INVALID_STATE if adc1_handle is NULL
 *         (power_sense_init() hasn't run yet or failed).
 */
esp_err_t temp_sense_init(adc_oneshot_unit_handle_t adc1_handle);

/**
 * @brief Takes a fresh ADC reading of the LM35's output.
 * @return Millivolts (calibrated if available). 0 on an ADC read error.
 */
int temp_sense_read_mv(void);

/**
 * @brief Converts a millivolt reading (as returned by temp_sense_read_mv())
 *        to tenths of a degree C, using CONFIG_TEMP_SENSE_MV_PER_C. Pure
 *        calculation, no ADC access -- use this (instead of
 *        temp_sense_read_deci_c()) when you already have an mV reading,
 *        e.g. to report both values from a single ADC conversion.
 * @return Temperature in deci-C (25.3C is reported as 253).
 */
int temp_sense_calc_deci_c(int mv);

/**
 * @brief Takes a fresh ADC reading and calculates the temperature from it.
 *        Equivalent to temp_sense_calc_deci_c(temp_sense_read_mv()); prefer
 *        that form if you also need the raw mV, to avoid two ADC reads.
 * @return Temperature in deci-C (see temp_sense_calc_deci_c()). 0 on an ADC
 *         read error too.
 */
int temp_sense_read_deci_c(void);

#ifdef __cplusplus
}
#endif

#endif // TEMP_SENSE_H

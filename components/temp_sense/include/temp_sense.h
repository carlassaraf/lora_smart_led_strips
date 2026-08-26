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
 */

#ifndef TEMP_SENSE_H
#define TEMP_SENSE_H

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Set up the ADC1 channel (CONFIG_TEMP_SENSE_ADC_CHANNEL) used to
 *        read the LM35. Call once before temp_sense_read_mv()/_deci_c().
 * @return ESP_OK on success.
 */
esp_err_t temp_sense_init(void);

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

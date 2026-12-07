/**
 * @file power_sense.h
 * @brief Reads a 12V-rail ACS712 current sensor over ADC1 and reports both
 *        the raw voltage and the current calculated from it.
 *
 * @note Calibrated empirically for this sensor/supply (ACS712 powered at
 *       3.3V, not the datasheet's nominal 5V, which is why the zero point
 *       is ~1.6V rather than ~2.5V): CONFIG_POWER_SENSE_ZERO_MV is the
 *       output at zero current, and output increases by
 *       CONFIG_POWER_SENSE_SENSITIVITY_MV per CONFIG_POWER_SENSE_SENSITIVITY_MA
 *       of current (measured: +100mV per +1.5A). Re-calibrate both constants
 *       if the sensor, its supply voltage, or the wiring changes.
 *
 * @warning No resistor divider is fitted between the sensor and the ADC pin
 *          on this hardware. At the calibrated zero point (~1.6V) this is
 *          comfortably inside the ESP32 ADC's safe/characterized range, but
 *          a large current draw pushes the output higher (see the
 *          calibration constants above) -- confirm the expected maximum
 *          current stays within a voltage the ADC pin can safely see
 *          (well under its ~3.6V absolute maximum) for this installation.
 */

#ifndef POWER_SENSE_H
#define POWER_SENSE_H

#include "esp_err.h"
#include "esp_adc/adc_oneshot.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Set up the ADC1 channel (CONFIG_POWER_SENSE_ADC_CHANNEL) used to
 *        sense the 12V rail. Call once before power_sense_read_mv()/_ma().
 * @return ESP_OK on success.
 */
esp_err_t power_sense_init(void);

/**
 * @brief Returns the ADC1 oneshot unit handle power_sense_init() created.
 * @note ESP-IDF's adc_oneshot driver exclusively claims a physical ADC unit
 *       the moment adc_oneshot_new_unit() is called for it, and only
 *       releases the claim on adc_oneshot_del_unit() -- a second
 *       adc_oneshot_new_unit(ADC_UNIT_1) call (e.g. from another component
 *       that also needs ADC1) fails outright. Any other ADC1 consumer
 *       (currently temp_sense) must reuse this handle -- passing it to
 *       adc_oneshot_config_channel() for its own channel -- rather than
 *       creating a unit of its own.
 * @return The handle, or NULL if power_sense_init() hasn't run yet (or
 *         failed before creating it).
 */
adc_oneshot_unit_handle_t power_sense_get_adc_handle(void);

/**
 * @brief Takes a fresh ADC reading of the sensor's output.
 * @return Millivolts (calibrated if available). 0 on an ADC read error.
 */
int power_sense_read_mv(void);

/**
 * @brief Converts a millivolt reading (as returned by power_sense_read_mv())
 *        to milliamps, using CONFIG_POWER_SENSE_ZERO_MV/_SENSITIVITY_MV/_MA.
 *        Pure calculation, no ADC access -- use this (instead of
 *        power_sense_read_ma()) when you already have an mV reading, e.g. to
 *        report both values from a single ADC conversion.
 * @return Milliamps, clamped to 0 (this sensor only monitors draw in one
 *         direction here, so a negative result -- e.g. ADC noise near the
 *         zero point -- is reported as 0 rather than a meaningless negative
 *         current).
 */
int power_sense_calc_ma(int mv);

/**
 * @brief Takes a fresh ADC reading and calculates the current from it.
 *        Equivalent to power_sense_calc_ma(power_sense_read_mv()); prefer
 *        that form if you also need the raw mV, to avoid two ADC reads.
 * @return Milliamps, clamped to 0 (see power_sense_calc_ma()). 0 on an ADC
 *         read error too.
 */
int power_sense_read_ma(void);

#ifdef __cplusplus
}
#endif

#endif // POWER_SENSE_H

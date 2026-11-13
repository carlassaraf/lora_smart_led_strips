/**
 * @file aht10_sense.h
 * @brief Reads ambient temperature and humidity from an AHT10 sensor over
 *        I2C, structured like power_sense/temp_sense.
 *
 * @note Uses the esp-idf-lib "aht" component from the ESP Component Registry
 *       (espressif/aht10_sense's idf_component.yml pulls in esp-idf-lib/aht,
 *       which in turn pulls in esp-idf-lib/i2cdev) rather than a hand-rolled
 *       driver -- see aht10_sense.c.
 *
 * @note Unlike power_sense/temp_sense (which share one ADC1 unit), this
 *       sensor gets its own I2C bus/port (CONFIG_AHT10_SENSE_I2C_PORT) --
 *       nothing else in this project uses I2C, so there's no handle to
 *       share.
 */

#ifndef AHT10_SENSE_H
#define AHT10_SENSE_H

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Enables the sensor on this unit and brings up the I2C bus
 *        (CONFIG_AHT10_SENSE_SDA_GPIO/_SCL_GPIO) and the AHT10 on it. Only
 *        masters have an AHT10, so only masters call this; on a unit that
 *        never does, aht10_sense_read() returns at once without touching
 *        the bus.
 * @return ESP_OK on success. Any error from the underlying i2cdev/aht init
 *         calls otherwise (e.g. ESP_ERR_INVALID_RESPONSE if the sensor
 *         doesn't ACK -- check wiring/pull-ups). The sensor stays enabled:
 *         aht10_sense_read() retries the bring-up every
 *         CONFIG_AHT10_SENSE_RETRY_MS until it answers.
 */
esp_err_t aht10_sense_init(void);

/** @brief True once the sensor has been brought up. */
bool aht10_sense_present(void);

/**
 * @brief Takes a fresh reading of both temperature and humidity in one I2C
 *        transaction (that's how the AHT10 reports them -- there's no
 *        cheaper way to get just one).
 * @param temperature_c Set to the reading in degrees C. Left at 0 on error.
 * @param humidity_pct Set to the reading in %RH. Left at 0 on error.
 * @return ESP_OK on success; ESP_ERR_NOT_SUPPORTED at once on a unit that
 *         never called aht10_sense_init() (slaves); ESP_ERR_NOT_FOUND at once
 *         while the sensor isn't up and the next bring-up attempt isn't due;
 *         otherwise whatever error the bring-up or the I2C read returned (e.g. ESP_ERR_TIMEOUT) -- unlike
 *         power_sense/temp_sense, callers can distinguish a real 0 reading
 *         from a failed one.
 */
esp_err_t aht10_sense_read(float *temperature_c, float *humidity_pct);

#ifdef __cplusplus
}
#endif

#endif // AHT10_SENSE_H

#include "aht10_sense.h"
#include "sdkconfig.h"
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "aht.h"

static const char *TAG = "aht10_sense";

static aht_t s_dev;
/* Only masters have an AHT10: they call aht10_sense_init(), slaves never do,
 * so a slave never touches the I2C bus (a dead bus costs ~4 s per read, long
 * enough to make a slave miss its status reply window). */
static bool s_enabled;
/* Sensor brought up. Until then, a read retries the bring-up at most every
 * CONFIG_AHT10_SENSE_RETRY_MS instead of giving up for good. */
static bool s_present;
static int64_t s_next_retry_us;
/* Reads come from more than one task (status, SMS reports), and one of them
 * may be retrying the bring-up. */
static SemaphoreHandle_t s_lock;

/* CONFIG_AHT10_SENSE_I2C_ADDR_VCC is a bool Kconfig option -- ESP-IDF only
 * #defines it (to 1) when enabled, leaving it completely undefined (not 0)
 * when off, so it can't be read as a plain C expression like the int
 * options below. Resolve it to a real constant here, at preprocess time. */
#if CONFIG_AHT10_SENSE_I2C_ADDR_VCC
#define AHT10_SENSE_I2C_ADDR AHT_I2C_ADDRESS_VCC
#else
#define AHT10_SENSE_I2C_ADDR AHT_I2C_ADDRESS_GND
#endif

/** @brief Bring up the bus and the sensor. Called with s_lock held. */
static esp_err_t bring_up(void) {
    s_next_retry_us = esp_timer_get_time() + (int64_t)CONFIG_AHT10_SENSE_RETRY_MS * 1000;

    esp_err_t err = i2cdev_init();
    /* Tolerate a bus already brought up (by an earlier attempt, or anything
     * else in the process). */
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "i2cdev_init failed: %s", esp_err_to_name(err));
        return err;
    }

    memset(&s_dev, 0, sizeof(s_dev));
    s_dev.mode = AHT_MODE_NORMAL;
    s_dev.type = AHT_TYPE_AHT1x;

    uint8_t addr = AHT10_SENSE_I2C_ADDR;
    err = aht_init_desc(&s_dev, addr, CONFIG_AHT10_SENSE_I2C_PORT,
                         CONFIG_AHT10_SENSE_SDA_GPIO, CONFIG_AHT10_SENSE_SCL_GPIO);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "aht_init_desc failed: %s", esp_err_to_name(err));
        return err;
    }

    /* aht_init() sends the AHT1x calibrate command (0xE1). Some sensors sold
     * as AHT10 (AHT20-family chips, or ones already calibrated at the
     * factory) NACK it but measure fine, so a failure here isn't "absent":
     * whether a measurement works is what decides. */
    err = aht_init(&s_dev);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "AHT10 rejected the calibrate command (%s); trying a measurement", esp_err_to_name(err));
    }
    float t, h;
    err = aht_get_data(&s_dev, &t, &h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "No AHT10 answering (%s): retrying in %d s", esp_err_to_name(err),
                 CONFIG_AHT10_SENSE_RETRY_MS / 1000);
        aht_free_desc(&s_dev); /* releases the bus too, for the next attempt */
        return err;
    }
    s_present = true;

    bool calibrated = false;
    if (aht_get_status(&s_dev, NULL, &calibrated) == ESP_OK && !calibrated) {
        ESP_LOGW(TAG, "AHT10 reports uncalibrated -- readings may be inaccurate");
    }

    ESP_LOGI(TAG, "AHT10 ready on I2C%d (SDA=%d, SCL=%d, addr=0x%02x): %.1f C, %.1f %%RH",
             CONFIG_AHT10_SENSE_I2C_PORT, CONFIG_AHT10_SENSE_SDA_GPIO,
             CONFIG_AHT10_SENSE_SCL_GPIO, addr, t, h);
    return ESP_OK;
}

esp_err_t aht10_sense_init(void) {
    if (s_enabled) return s_present ? ESP_OK : ESP_ERR_INVALID_STATE;
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_ERR_NO_MEM;
    s_enabled = true;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = bring_up();
    xSemaphoreGive(s_lock);
    return err;
}

bool aht10_sense_present(void) {
    return s_present;
}

esp_err_t aht10_sense_read(float *temperature_c, float *humidity_pct) {
    *temperature_c = 0;
    *humidity_pct = 0;
    if (!s_enabled) return ESP_ERR_NOT_SUPPORTED; /* a slave: no AHT10 */
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err;
    if (!s_present && esp_timer_get_time() < s_next_retry_us) {
        err = ESP_ERR_NOT_FOUND; /* not answering; next bring-up attempt later */
    } else if (!s_present && (err = bring_up()) != ESP_OK) {
        /* still not answering: logged by bring_up() */
    } else {
        err = aht_get_data(&s_dev, temperature_c, humidity_pct);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "AHT10 read failed: %s", esp_err_to_name(err));
            *temperature_c = 0;
            *humidity_pct = 0;
        }
    }
    xSemaphoreGive(s_lock);
    return err;
}

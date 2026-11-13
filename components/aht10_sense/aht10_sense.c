#include "aht10_sense.h"
#include "sdkconfig.h"
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "esp_log.h"
#include "aht.h"

static const char *TAG = "aht10_sense";

static aht_t s_dev;
/* Not every unit has an AHT10 fitted. Set only by a successful init: without
 * it, reads return straight away instead of retrying a dead bus (~4 s per
 * read, long enough to make a slave miss its status reply window). */
static bool s_present;

/* CONFIG_AHT10_SENSE_I2C_ADDR_VCC is a bool Kconfig option -- ESP-IDF only
 * #defines it (to 1) when enabled, leaving it completely undefined (not 0)
 * when off, so it can't be read as a plain C expression like the int
 * options below. Resolve it to a real constant here, at preprocess time. */
#if CONFIG_AHT10_SENSE_I2C_ADDR_VCC
#define AHT10_SENSE_I2C_ADDR AHT_I2C_ADDRESS_VCC
#else
#define AHT10_SENSE_I2C_ADDR AHT_I2C_ADDRESS_GND
#endif

esp_err_t aht10_sense_init(void) {
    esp_err_t err = i2cdev_init();
    /* Tolerate a bus already brought up by something else in the process --
     * matches cellular_init()'s tolerance of an already-created event loop.
     * Nothing else in this project uses I2C today, but this keeps
     * aht10_sense_init() safe to call more than once. */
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

    err = aht_init(&s_dev);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "No AHT10 answering (%s): ambient temperature/humidity disabled until reboot",
                 esp_err_to_name(err));
        aht_free_desc(&s_dev);
        return err;
    }
    s_present = true;

    bool calibrated = false;
    aht_get_status(&s_dev, NULL, &calibrated);
    if (!calibrated) {
        ESP_LOGW(TAG, "AHT10 reports uncalibrated -- readings may be inaccurate");
    }

    ESP_LOGI(TAG, "AHT10 ready on I2C%d (SDA=%d, SCL=%d, addr=0x%02x)",
             CONFIG_AHT10_SENSE_I2C_PORT, CONFIG_AHT10_SENSE_SDA_GPIO,
             CONFIG_AHT10_SENSE_SCL_GPIO, addr);
    return ESP_OK;
}

bool aht10_sense_present(void) {
    return s_present;
}

esp_err_t aht10_sense_read(float *temperature_c, float *humidity_pct) {
    *temperature_c = 0;
    *humidity_pct = 0;
    if (!s_present) return ESP_ERR_NOT_FOUND;
    esp_err_t err = aht_get_data(&s_dev, temperature_c, humidity_pct);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "AHT10 read failed: %s", esp_err_to_name(err));
    }
    return err;
}

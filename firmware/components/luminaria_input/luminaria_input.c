#include <string.h>

#include "luminaria_input.h"
#include "sdkconfig.h"
#include "esp_log.h"
#include "driver/gpio.h"

static const char *TAG = "luminaria_input";

static bool s_override = false;

esp_err_t luminaria_input_init(void) {
    gpio_config_t io_cfg = {
        .pin_bit_mask = 1ULL << CONFIG_LUMINARIA_INPUT_GPIO,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&io_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gpio_config failed for GPIO%d: %s", CONFIG_LUMINARIA_INPUT_GPIO, esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "Enable input ready on GPIO%d (active-low, pull-up)", CONFIG_LUMINARIA_INPUT_GPIO);
    return ESP_OK;
}

bool luminaria_input_active(void) {
    return gpio_get_level(CONFIG_LUMINARIA_INPUT_GPIO) == 0;
}

bool luminaria_input_override(void) {
    return s_override;
}

bool luminaria_input_enabled(void) {
    return s_override || luminaria_input_active();
}

bool luminaria_input_handle_cmd(const char *payload) {
    if (payload && strcmp(payload, "0") == 0) {
        s_override = false;
        return true;
    }
    if (payload && strcmp(payload, "1") == 0) {
        s_override = true;
        return true;
    }
    return false;
}

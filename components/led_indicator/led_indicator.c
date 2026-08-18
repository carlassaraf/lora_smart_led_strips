#include <string.h>

#include "led_indicator.h"
#include "sdkconfig.h"
#include "esp_log.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/timers.h"

static const char *TAG = "led_indicator";

/* Keeps bootloader_components/led_gpio_hook's hardcoded pin number (which
 * can't just read CONFIG_LED_INDICATOR_GPIO -- see LED_INDICATOR_GPIO_BOOT_HOOK_NUM's
 * doc comment) from silently drifting out of sync with this component's own
 * Kconfig-driven pin. */
_Static_assert(CONFIG_LED_INDICATOR_GPIO == LED_INDICATOR_GPIO_BOOT_HOOK_NUM,
               "CONFIG_LED_INDICATOR_GPIO changed -- update LED_INDICATOR_GPIO_BOOT_HOOK_NUM "
               "in led_indicator.h (and bootloader_components/led_gpio_hook/hooks.c) to match");

static bool s_state = false;

static void set_state(bool on) {
    s_state = on;
    gpio_set_level(CONFIG_LED_INDICATOR_GPIO, on ? 1 : 0);
}

/** @brief Fires once, CONFIG_LED_INDICATOR_BOOT_DELAY_MS after boot, to turn the indicator on. */
static void on_boot_timer(TimerHandle_t timer) {
    set_state(true);
}

void led_indicator_init(void) {
    gpio_config_t io_cfg = {
        .pin_bit_mask = 1ULL << CONFIG_LED_INDICATOR_GPIO,
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&io_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gpio_config failed for GPIO%d: %s", CONFIG_LED_INDICATOR_GPIO, esp_err_to_name(err));
        return;
    }
    set_state(false);

    TimerHandle_t timer = xTimerCreate("led_ind_boot", pdMS_TO_TICKS(CONFIG_LED_INDICATOR_BOOT_DELAY_MS),
                                        pdFALSE, NULL, on_boot_timer);
    if (!timer || xTimerStart(timer, 0) != pdPASS) {
        ESP_LOGE(TAG, "Failed to start boot indicator timer");
    }
}

bool led_indicator_handle_cmd(const char *payload) {
    if (payload && strcmp(payload, "0") == 0) {
        set_state(false);
        return true;
    }
    if (payload && strcmp(payload, "1") == 0) {
        set_state(true);
        return true;
    }
    return false;
}

bool led_indicator_get_state(void) {
    return s_state;
}

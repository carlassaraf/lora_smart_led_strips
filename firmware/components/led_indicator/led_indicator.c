#include <string.h>

#include "led_indicator.h"
#include "luminaria_input.h"
#include "sdkconfig.h"
#include "esp_log.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/timers.h"

static const char *TAG = "led_indicator";

/** @brief How often apply_output() re-checks luminaria_input_enabled() and
 *  reapplies the GPIO level -- the input can change (or "OVR" can arrive)
 *  with no OUT command to trigger a re-check on its own, so this is what
 *  actually makes the gate take effect in real time. Matches frame_mngr's
 *  own RENDER_TICK_MS, a reasonable "real-time enough" cadence for a status
 *  LED without polling needlessly fast. */
#define GATE_RECHECK_MS 100U

/* Keeps bootloader_components/led_gpio_hook's hardcoded pin number (which
 * can't just read CONFIG_LED_INDICATOR_GPIO -- see LED_INDICATOR_GPIO_BOOT_HOOK_NUM's
 * doc comment) from silently drifting out of sync with this component's own
 * Kconfig-driven pin. */
_Static_assert(CONFIG_LED_INDICATOR_GPIO == LED_INDICATOR_GPIO_BOOT_HOOK_NUM,
               "CONFIG_LED_INDICATOR_GPIO changed -- update LED_INDICATOR_GPIO_BOOT_HOOK_NUM "
               "in led_indicator.h (and bootloader_components/led_gpio_hook/hooks.c) to match");

/** Commanded state -- what "OUT" last asked for (on by default), independent
 *  of whether luminaria_input currently allows it out to the GPIO. This is
 *  what led_indicator_get_state() reports (unchanged meaning from before
 *  luminaria_input existed); see apply_output() for the actual gated level. */
static bool s_state = true;

/** Gate turn-on delay tracking (see update_gate_delay()): whether
 *  luminaria_input_enabled() was open on the previous gate tick, when it last
 *  opened, and whether CONFIG_LED_INDICATOR_ON_DELAY_MS has since elapsed. */
static bool s_gate_was_open = false;
static TickType_t s_gate_opened_at = 0;
static bool s_gate_delay_elapsed = false;

/** @brief Delays the indicator's turn-on relative to the RGB strips. Both
 *  share the same gate (luminaria_input_enabled()), and the strips follow it
 *  immediately (frame_mngr). The indicator only follows it once
 *  CONFIG_LED_INDICATOR_ON_DELAY_MS has passed since the gate opened, and
 *  turns off as soon as the gate closes (the delay restarts on the next
 *  opening). */
static void update_gate_delay(void) {
    if (!luminaria_input_enabled()) {
        s_gate_was_open = false;
        s_gate_delay_elapsed = false;
        return;
    }
    TickType_t now = xTaskGetTickCount();
    if (!s_gate_was_open) {
        s_gate_was_open = true;
        s_gate_opened_at = now;
    }
    if (!s_gate_delay_elapsed &&
        (now - s_gate_opened_at) >= pdMS_TO_TICKS(CONFIG_LED_INDICATOR_ON_DELAY_MS)) {
        s_gate_delay_elapsed = true;
    }
}

/** @brief Recomputes the actual GPIO level from s_state gated by
 *  luminaria_input_enabled() (delayed on turn-on, see update_gate_delay()),
 *  and applies it. Called whenever s_state
 *  changes (set_state()) and periodically (the "led_ind_gate" timer, see
 *  led_indicator_init()) so a physical input change or an "OVR" command --
 *  neither of which touches s_state -- still takes effect without needing a
 *  fresh "OUT" command. */
static void apply_output(void) {
    bool gate_open = luminaria_input_enabled() && s_gate_delay_elapsed;
    gpio_set_level(CONFIG_LED_INDICATOR_GPIO, (s_state && gate_open) ? 1 : 0);
}

static void set_state(bool on) {
    s_state = on;
    apply_output();
}

/** @brief Fires every GATE_RECHECK_MS -- see apply_output()'s doc comment. */
static void on_gate_timer(TimerHandle_t timer) {
    update_gate_delay();
    apply_output();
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
    apply_output();

    TimerHandle_t gate_timer = xTimerCreate("led_ind_gate", pdMS_TO_TICKS(GATE_RECHECK_MS),
                                             pdTRUE, NULL, on_gate_timer);
    if (!gate_timer || xTimerStart(gate_timer, 0) != pdPASS) {
        ESP_LOGE(TAG, "Failed to start indicator gate-recheck timer");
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

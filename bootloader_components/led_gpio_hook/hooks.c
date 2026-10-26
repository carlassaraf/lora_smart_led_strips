/**
 * @file hooks.c
 * @brief 2nd-stage bootloader hook: drives LED_INDICATOR_GPIO_BOOT_HOOK_NUM
 *        low as early as possible during boot -- before FreeRTOS/app_main()
 *        (and therefore led_indicator_init(), see led_indicator.c) even
 *        start -- so the pin never floats/glows during that gap. Ordinary
 *        app-level control (full gpio_config(), gate-recheck timer, "OUT"
 *        command, ...) takes over normally afterwards; this hook only owns
 *        the pin for the sliver of boot time before that.
 *
 * @note GPIO number is hardcoded here (LED_INDICATOR_GPIO_BOOT_HOOK_NUM,
 *       from led_indicator.h) rather than read from Kconfig -- the
 *       bootloader-stage build doesn't see CONFIG_LED_INDICATOR_GPIO (an
 *       app-side component's Kconfig option, not visible to this build).
 *       led_indicator.c statically asserts the two stay in sync on every
 *       app build.
 * @note Register-level access only (gpio_ll_*, not "driver/gpio.h"'s
 *       gpio_config()) -- the bootloader has no FreeRTOS/interrupt-allocator
 *       running yet, which gpio_config()'s interrupt handling would need.
 *       This mirrors how ESP-IDF's own bootloader_support code drives GPIOs
 *       this early (e.g. bootloader_flash_config_esp32.c's
 *       gpio_ll_func_sel() calls).
 * @note See ESP-IDF's examples/custom_bootloader/bootloader_hooks for the
 *       mechanism this is built on.
 */
#include "esp_log.h"
#include "hal/gpio_ll.h"
#include "soc/gpio_struct.h"

#include "led_indicator.h"

static const char *TAG = "led_gpio_hook";

/** Forces the linker to pull this translation unit's symbols -- including
 *  the two weak hook overrides below -- into the bootloader link. Without
 *  this, nothing in the link references anything in this file, so the
 *  linker would just drop it (see ESP-IDF's bootloader_hooks example). */
void bootloader_hooks_include(void) {
}

void bootloader_before_init(void) {
    /* Level set before output-enable so the pin never has a chance to
     * source whatever was in the output register before this ran. */
    gpio_ll_set_level(&GPIO, LED_INDICATOR_GPIO_BOOT_HOOK_NUM, 0);
    gpio_ll_output_enable(&GPIO, LED_INDICATOR_GPIO_BOOT_HOOK_NUM);
    ESP_LOGI(TAG, "GPIO%d forced low before bootloader init", LED_INDICATOR_GPIO_BOOT_HOOK_NUM);
}

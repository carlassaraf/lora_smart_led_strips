/**
 * @file led_indicator.h
 * @brief Single-GPIO status LED/"luminaria" on CONFIG_LED_INDICATOR_GPIO:
 *        commanded on by default, and can be toggled remotely via the "OUT"
 *        command (MQTT and SMS, see cellular.c's dispatch).
 *
 * @note Whatever "OUT" commands is also gated by
 *       luminaria_input_enabled() -- the GPIO only actually goes high while
 *       that gate is open, even though led_indicator_get_state() keeps
 *       reporting the *commanded* state regardless. See luminaria_input.h.
 *       The RGB strips follow that gate immediately, but the indicator only
 *       turns on CONFIG_LED_INDICATOR_ON_DELAY_MS after the gate opens; it
 *       turns off as soon as the gate closes.
 *
 * @note The GPIO is also forced low as early as possible during boot -- well
 *       before led_indicator_init() below ever runs -- by a 2nd-stage
 *       bootloader hook (bootloader_components/led_gpio_hook/hooks.c), so it
 *       never floats/glows during the gap between power-on and this
 *       component's own init. See LED_INDICATOR_GPIO_BOOT_HOOK_NUM.
 */

#ifndef LED_INDICATOR_H
#define LED_INDICATOR_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** GPIO number the bootloader hook (bootloader_components/led_gpio_hook)
 *  hardcodes -- the bootloader-stage build doesn't see Kconfig, so it can't
 *  just read CONFIG_LED_INDICATOR_GPIO the way the rest of this component
 *  does. Kept here as the one place both sides reference: the hook's source
 *  includes this header (see its CMakeLists.txt's PRIV_INCLUDE_DIRS), and
 *  led_indicator.c statically asserts this matches CONFIG_LED_INDICATOR_GPIO
 *  on every app build. Update both if the wiring ever changes. */
#define LED_INDICATOR_GPIO_BOOT_HOOK_NUM 33

/**
 * @brief Configures CONFIG_LED_INDICATOR_GPIO as an output (initially off
 *        until the gate's on-delay elapses) and starts the gate-recheck
 *        timer. Call once at startup.
 */
void led_indicator_init(void);

/**
 * @brief Validates and applies an "OUT" command payload.
 * @param payload "0" to turn off, "1" to turn on -- same strict validation
 *        style as cellular_handle_net_cmd() (exact match only, NULL-safe).
 * @return true if the payload was valid and applied, false otherwise (caller
 *         is responsible for reporting the rejection, matching how NET's
 *         rejection is reported).
 */
bool led_indicator_handle_cmd(const char *payload);

/** @brief Current on/off state, for status reports (e.g. "STA"). */
bool led_indicator_get_state(void);

#ifdef __cplusplus
}
#endif

#endif // LED_INDICATOR_H

/**
 * @file led_indicator.h
 * @brief Single-GPIO status LED: on CONFIG_LED_INDICATOR_GPIO, turns on by
 *        itself CONFIG_LED_INDICATOR_BOOT_DELAY_MS after boot (a visible
 *        "device is alive" signal independent of cellular/MQTT connectivity),
 *        and can otherwise be toggled remotely via the "OUT" command (MQTT
 *        and SMS, see cellular.c's dispatch).
 */

#ifndef LED_INDICATOR_H
#define LED_INDICATOR_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Configures CONFIG_LED_INDICATOR_GPIO as an output (initially off)
 *        and arms the boot-delay timer. Call once at startup.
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

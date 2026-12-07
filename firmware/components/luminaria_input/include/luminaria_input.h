/**
 * @file luminaria_input.h
 * @brief Active-low enable input (CONFIG_LUMINARIA_INPUT_GPIO, internal
 *        pull-up) that gates whether the RGB strips (rgb_strip/frame_mngr)
 *        and the status LED/"luminaria" (led_indicator) are actually allowed
 *        to light up.
 *
 * Wiring: the pin reads 0 ("active") when whatever it's wired to pulls it
 * low, 1 ("inactive") when left open (pulled up internally). While active,
 * both outputs run exactly as everything else in this project already
 * commands them to; while inactive, both are forced off regardless of
 * frame/brightness/"OUT" state -- everything else (the frame loop, blink/
 * rotation phase, etc.) keeps running underneath exactly as if nothing were
 * gated, so lifting the gate again reveals whatever would otherwise already
 * be showing.
 *
 * This can be overridden remotely (MQTT or SMS, see cellular.c's "OVR"
 * dispatch) with luminaria_input_handle_cmd(): "OVR1" forces the gate open
 * regardless of the physical input, "OVR0" goes back to following it.
 *
 * No debouncing/interrupt -- callers simply poll luminaria_input_enabled()
 * on their own existing cadence (frame_mngr's render_tick, led_indicator's
 * own gate timer), same read-on-demand style as power_sense/temp_sense.
 */

#ifndef LUMINARIA_INPUT_H
#define LUMINARIA_INPUT_H

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Configures CONFIG_LUMINARIA_INPUT_GPIO as an input with an internal
 *        pull-up. Call once at startup, before anything calls
 *        luminaria_input_enabled()/_active().
 * @return ESP_OK on success.
 */
esp_err_t luminaria_input_init(void);

/**
 * @brief Reads the physical input right now.
 * @return true if the pin currently reads active (low) -- i.e. whatever it's
 *         wired to is asking for the RGB strips/luminaria to run.
 */
bool luminaria_input_active(void);

/** @brief Current override flag, set by "OVR1"/"OVR0" (see luminaria_input_handle_cmd()). */
bool luminaria_input_override(void);

/**
 * @brief Whether the RGB strips/luminaria should actually be allowed to
 *        light up right now: luminaria_input_active() OR luminaria_input_override().
 *        This is the one function callers gating actual output should use.
 */
bool luminaria_input_enabled(void);

/**
 * @brief Validates and applies an "OVR" command payload.
 * @param payload "0" to follow the physical input normally, "1" to force the
 *        gate open regardless of it -- same strict validation style as
 *        led_indicator_handle_cmd()/cellular_handle_net_cmd() (exact match
 *        only, NULL-safe).
 * @return true if the payload was valid and applied, false otherwise (caller
 *         is responsible for reporting the rejection, matching how OUT/NET's
 *         rejection is reported).
 */
bool luminaria_input_handle_cmd(const char *payload);

#ifdef __cplusplus
}
#endif

#endif // LUMINARIA_INPUT_H

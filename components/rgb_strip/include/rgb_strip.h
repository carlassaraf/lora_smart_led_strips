/**
 * @file rgb_strip.h
 * @brief Drives 3 addressable RGB LED strips (GPIO25/26/27 by default) over
 *        RMT: rgb_strip_show() pushes one pixel buffer mirrored to all three
 *        strips in lock-step; rgb_strip_show_channels() pushes a different
 *        buffer to each.
 *
 * WS2811-family strips at 800kHz share the WS2812 bit timing, so this uses
 * the same RMT bytes-encoder waveform as ESP-IDF's own led_strip example
 * (see led_strip_encoder.h) — no external managed component required.
 */

#ifndef RGB_STRIP_H
#define RGB_STRIP_H

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Number of strips driven (one per configured GPIO). */
#define RGB_STRIP_COUNT 3

/** @brief *Logical* pixels per strip: what callers render into. Must match
 *         FRAME_PARTITION_FRAME_SIZE / 3. The physical LED count can be a
 *         multiple of this (see rgb_strip_set_physical_led_count()). */
#define RGB_STRIP_LED_COUNT CONFIG_RGB_STRIP_LED_COUNT

/** @brief Bytes per logical strip buffer (3 bytes/pixel) -- the size every
 *         buffer passed to rgb_strip_show()/rgb_strip_show_channels() has. */
#define RGB_STRIP_BYTES_PER_STRIP (RGB_STRIP_LED_COUNT * 3)

/** @brief Largest supported physical LED count per strip (the 300-LED variant). */
#define RGB_STRIP_MAX_PHYSICAL_LEDS 300

/**
 * @brief Set how many LEDs each physical strip has: 100 or 300 (any multiple
 *        of ::RGB_STRIP_LED_COUNT up to ::RGB_STRIP_MAX_PHYSICAL_LEDS). Each
 *        logical pixel is repeated `count / RGB_STRIP_LED_COUNT` times on the
 *        wire, so a 300-LED unit shows the same image stretched ×3, with the
 *        same timing (docs/ARCHITECTURE.md §12.6). Defaults to
 *        ::RGB_STRIP_LED_COUNT. May be called before or after rgb_strip_init().
 * @return ESP_OK, or ESP_ERR_INVALID_ARG for an unsupported count.
 */
esp_err_t rgb_strip_set_physical_led_count(uint16_t count);

/** @brief Current physical LED count per strip. */
uint16_t rgb_strip_physical_led_count(void);

/**
 * @brief Create the RMT channel + encoder for each configured GPIO and enable them.
 * @return ESP_OK on success, or the first RMT error encountered.
 */
esp_err_t rgb_strip_init(void);

/**
 * @brief Push one pixel buffer, mirrored identically to all ::RGB_STRIP_COUNT strips.
 *
 * @param pixels Buffer already in the exact per-LED byte order the strips
 *               expect on the wire — this function does no channel
 *               reordering, it just shifts the bytes out.
 * @param len    Must equal ::RGB_STRIP_BYTES_PER_STRIP.
 * @return ESP_OK, ESP_ERR_INVALID_ARG, or an rmt_transmit()/rmt_tx_wait_all_done() error.
 */
esp_err_t rgb_strip_show(const uint8_t *pixels, size_t len);

/**
 * @brief Push a different pixel buffer to each strip, instead of mirroring
 *        one buffer to all of them (see rgb_strip_show()).
 *
 * @param pixels Array of ::RGB_STRIP_COUNT buffer pointers, one per strip in
 *               the same order as the configured GPIOs; each in the same
 *               per-LED wire byte order rgb_strip_show() expects.
 * @param len    Must equal ::RGB_STRIP_BYTES_PER_STRIP -- the length of
 *               *each* buffer in `pixels`, not their combined size.
 * @return ESP_OK, ESP_ERR_INVALID_ARG, or the first rmt_transmit()/
 *         rmt_tx_wait_all_done() error encountered (every channel is still
 *         attempted regardless, same as rgb_strip_show()).
 */
esp_err_t rgb_strip_show_channels(const uint8_t *const pixels[RGB_STRIP_COUNT], size_t len);

#ifdef __cplusplus
}
#endif

#endif // RGB_STRIP_H

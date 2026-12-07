/**
 * @file rgb_strip.c
 * @brief See rgb_strip.h. One RMT TX channel + encoder per configured GPIO;
 *        rgb_strip_show() writes to all of them, one at a time, waiting for
 *        each transmission to finish before starting the next.
 */

#include "rgb_strip.h"
#include "led_strip_encoder.h"
#include "esp_log.h"
#include "driver/rmt_tx.h"
#include "freertos/FreeRTOS.h"

/** @brief 10MHz RMT resolution (0.1us/tick) -- matches the encoder's WS2812-family timing. */
#define RGB_STRIP_RMT_RESOLUTION_HZ 10000000

/** @brief Generous margin above the ~3-4ms a real transmission takes, to
 *  absorb brief system-wide stalls (observed in practice tied to PPP/MQTT
 *  connection events) without hard-failing on every one of them. */
#define RGB_STRIP_TX_WAIT_TIMEOUT_MS 300U

static const char *TAG = "rgb_strip";

static const int s_gpio[RGB_STRIP_COUNT] = {
    CONFIG_RGB_STRIP_GPIO_0,
    CONFIG_RGB_STRIP_GPIO_1,
    CONFIG_RGB_STRIP_GPIO_2,
};

static rmt_channel_handle_t s_channel[RGB_STRIP_COUNT];
static rmt_encoder_handle_t s_encoder[RGB_STRIP_COUNT];

/** Physical LEDs per strip; a multiple of RGB_STRIP_LED_COUNT. */
static uint16_t s_physical_leds = RGB_STRIP_LED_COUNT;
/** Upscaled wire buffers, one per strip (RMT reads them during transmit). */
static uint8_t s_phys_buf[RGB_STRIP_COUNT][RGB_STRIP_MAX_PHYSICAL_LEDS * 3];

esp_err_t rgb_strip_set_physical_led_count(uint16_t count) {
    if (count == 0 || count > RGB_STRIP_MAX_PHYSICAL_LEDS || count % RGB_STRIP_LED_COUNT != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    s_physical_leds = count;
    ESP_LOGI(TAG, "Physical LEDs per strip: %u (x%u upscale)", count, count / RGB_STRIP_LED_COUNT);
    return ESP_OK;
}

uint16_t rgb_strip_physical_led_count(void) {
    return s_physical_leds;
}

/**
 * @brief Expands one logical buffer into strip i's wire buffer, repeating
 *        each 3-byte pixel `scale` times.
 * @return Number of bytes to transmit.
 */
static size_t upscale(int i, const uint8_t *logical) {
    uint16_t scale = s_physical_leds / RGB_STRIP_LED_COUNT;
    uint8_t *out = s_phys_buf[i];
    for (size_t px = 0; px < RGB_STRIP_LED_COUNT; ++px) {
        for (uint16_t r = 0; r < scale; ++r) {
            *out++ = logical[px * 3 + 0];
            *out++ = logical[px * 3 + 1];
            *out++ = logical[px * 3 + 2];
        }
    }
    return (size_t)s_physical_leds * 3;
}

esp_err_t rgb_strip_init(void) {
    for (int i = 0; i < RGB_STRIP_COUNT; ++i) {
        rmt_tx_channel_config_t chan_cfg = {
            .clk_src           = RMT_CLK_SRC_DEFAULT,
            .gpio_num          = s_gpio[i],
            .mem_block_symbols = 64,
            .resolution_hz     = RGB_STRIP_RMT_RESOLUTION_HZ,
            .trans_queue_depth = 4,
        };
        esp_err_t err = rmt_new_tx_channel(&chan_cfg, &s_channel[i]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "rmt_new_tx_channel failed for GPIO%d: %s", s_gpio[i], esp_err_to_name(err));
            return err;
        }

        led_strip_encoder_config_t enc_cfg = { .resolution = RGB_STRIP_RMT_RESOLUTION_HZ };
        err = rmt_new_led_strip_encoder(&enc_cfg, &s_encoder[i]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "rmt_new_led_strip_encoder failed for GPIO%d: %s", s_gpio[i], esp_err_to_name(err));
            return err;
        }

        err = rmt_enable(s_channel[i]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "rmt_enable failed for GPIO%d: %s", s_gpio[i], esp_err_to_name(err));
            return err;
        }
    }
    ESP_LOGI(TAG, "%d strips of %u LEDs ready on GPIO %d/%d/%d",
             RGB_STRIP_COUNT, s_physical_leds, s_gpio[0], s_gpio[1], s_gpio[2]);
    return ESP_OK;
}

/**
 * @brief Transmits `pixels` on strip `i` and waits for it to finish.
 * @return ESP_OK, or the rmt_transmit()/rmt_tx_wait_all_done() error --
 *         also resets the channel on failure, see the caller's comment.
 */
static esp_err_t show_one_channel(int i, const uint8_t *pixels, size_t len) {
    rmt_transmit_config_t tx_cfg = { .loop_count = 0 };
    esp_err_t err = rmt_transmit(s_channel[i], s_encoder[i], pixels, len, &tx_cfg);
    if (err == ESP_OK) {
        err = rmt_tx_wait_all_done(s_channel[i], pdMS_TO_TICKS(RGB_STRIP_TX_WAIT_TIMEOUT_MS));
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "strip %d (GPIO%d) failed: %s -- resetting that channel",
                 i, s_gpio[i], esp_err_to_name(err));
        /* A timed-out wait leaves the channel wedged -- observed in
         * practice failing on every subsequent tick, not just once --
         * so disable+re-enable to clear whatever internal state that
         * left behind rather than losing that strip for the rest of
         * the runtime. */
        rmt_disable(s_channel[i]);
        rmt_enable(s_channel[i]);
    }
    return err;
}

esp_err_t rgb_strip_show(const uint8_t *pixels, size_t len) {
    if (!pixels || len != RGB_STRIP_BYTES_PER_STRIP) return ESP_ERR_INVALID_ARG;

    /* Every channel is attempted regardless of whether an earlier one
     * failed -- a fault isolated to one strip (bad connector, marginal
     * wiring, etc.) shouldn't also stop the other two from updating. */
    esp_err_t first_err = ESP_OK;
    for (int i = 0; i < RGB_STRIP_COUNT; ++i) {
        size_t phys_len = upscale(i, pixels);
        esp_err_t err = show_one_channel(i, s_phys_buf[i], phys_len);
        if (err != ESP_OK && first_err == ESP_OK) first_err = err;
    }
    return first_err;
}

esp_err_t rgb_strip_show_channels(const uint8_t *const pixels[RGB_STRIP_COUNT], size_t len) {
    if (!pixels || len != RGB_STRIP_BYTES_PER_STRIP) return ESP_ERR_INVALID_ARG;
    for (int i = 0; i < RGB_STRIP_COUNT; ++i) {
        if (!pixels[i]) return ESP_ERR_INVALID_ARG;
    }

    esp_err_t first_err = ESP_OK;
    for (int i = 0; i < RGB_STRIP_COUNT; ++i) {
        size_t phys_len = upscale(i, pixels[i]);
        esp_err_t err = show_one_channel(i, s_phys_buf[i], phys_len);
        if (err != ESP_OK && first_err == ESP_OK) first_err = err;
    }
    return first_err;
}

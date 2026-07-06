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

static const char *TAG = "rgb_strip";

static const int s_gpio[RGB_STRIP_COUNT] = {
    CONFIG_RGB_STRIP_GPIO_0,
    CONFIG_RGB_STRIP_GPIO_1,
    CONFIG_RGB_STRIP_GPIO_2,
};

static rmt_channel_handle_t s_channel[RGB_STRIP_COUNT];
static rmt_encoder_handle_t s_encoder[RGB_STRIP_COUNT];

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
    ESP_LOGI(TAG, "%d strips of %d LEDs ready on GPIO %d/%d/%d",
             RGB_STRIP_COUNT, RGB_STRIP_LED_COUNT, s_gpio[0], s_gpio[1], s_gpio[2]);
    return ESP_OK;
}

esp_err_t rgb_strip_show(const uint8_t *pixels, size_t len) {
    if (!pixels || len != RGB_STRIP_BYTES_PER_STRIP) return ESP_ERR_INVALID_ARG;

    rmt_transmit_config_t tx_cfg = { .loop_count = 0 };
    for (int i = 0; i < RGB_STRIP_COUNT; ++i) {
        esp_err_t err = rmt_transmit(s_channel[i], s_encoder[i], pixels, len, &tx_cfg);
        if (err != ESP_OK) return err;
        err = rmt_tx_wait_all_done(s_channel[i], pdMS_TO_TICKS(100));
        if (err != ESP_OK) return err;
    }
    return ESP_OK;
}

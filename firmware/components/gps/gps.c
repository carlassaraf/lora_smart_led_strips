#include "gps.h"
#include <string.h>
#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nmea.h"

static const char *TAG = "gps";

#define GPS_UART       ((uart_port_t)CONFIG_GPS_UART_NUM)
#define RX_BUF_SIZE    1024
#define NMEA_LINE_MAX  96
#define FRESH_US       3000000 /* NMEA comes every second: older than this means it stopped */

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static bool s_started;
static int64_t s_last_nmea_us; /* last sentence with a valid checksum */
static int64_t s_last_rmc_us;  /* last $GxRMC, fix or not */
static bool s_rmc_fix;
static bool s_ever_fixed;
static double s_lat, s_lon;
static uint8_t s_sats;

static void handle_line(const char *line) {
    nmea_msg_t m;
    if (!nmea_parse(line, &m)) return; /* noise, or a sentence cut short */
    int64_t now = esp_timer_get_time();
    bool first_fix = false;
    taskENTER_CRITICAL(&s_mux);
    s_last_nmea_us = now;
    if (m.type == NMEA_RMC) {
        s_last_rmc_us = now;
        s_rmc_fix = m.fix;
        if (m.fix) {
            first_fix = !s_ever_fixed;
            s_lat = m.lat;
            s_lon = m.lon;
            s_ever_fixed = true;
        }
    } else if (m.type == NMEA_GGA) {
        s_sats = (uint8_t)(m.sats < 0 ? 0 : m.sats > 255 ? 255 : m.sats);
    }
    taskEXIT_CRITICAL(&s_mux);
    if (first_fix) ESP_LOGI(TAG, "First fix: %.6f,%.6f", m.lat, m.lon);
}

static void gps_task(void *arg) {
    (void)arg;
    char line[NMEA_LINE_MAX];
    size_t len = 0;
    bool discarding = false; /* inside an over-long line: drop until its end */
    uint8_t buf[128];
    while (1) {
        int n = uart_read_bytes(GPS_UART, buf, sizeof(buf), pdMS_TO_TICKS(1000));
        for (int i = 0; i < n; i++) {
            char c = (char)buf[i];
            if (c == '$') { /* a new sentence always restarts the line */
                len = 0;
                discarding = false;
            }
            if (c == '\r' || c == '\n') {
                if (len && !discarding) {
                    line[len] = '\0';
                    handle_line(line);
                }
                len = 0;
                discarding = false;
            } else if (!discarding) {
                if (len + 1 < sizeof(line)) line[len++] = c;
                else discarding = true;
            }
        }
    }
}

esp_err_t gps_init(void) {
    if (s_started) return ESP_OK;
    uart_config_t cfg = {
        .baud_rate = CONFIG_GPS_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t err = uart_driver_install(GPS_UART, RX_BUF_SIZE, 0, 0, NULL, 0);
    if (err == ESP_OK) err = uart_param_config(GPS_UART, &cfg);
    if (err == ESP_OK) err = uart_set_pin(GPS_UART, CONFIG_GPS_TX_GPIO, CONFIG_GPS_RX_GPIO, UART_PIN_NO_CHANGE,
                                          UART_PIN_NO_CHANGE);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "UART%d setup failed: %s", CONFIG_GPS_UART_NUM, esp_err_to_name(err));
        return err;
    }
    if (xTaskCreate(gps_task, "gps", 3072, NULL, 3, NULL) != pdPASS) return ESP_ERR_NO_MEM;
    s_started = true;
    ESP_LOGI(TAG, "Listening for a NEO-6M on UART%d (RX GPIO%d, TX GPIO%d, %d baud)", CONFIG_GPS_UART_NUM,
             CONFIG_GPS_RX_GPIO, CONFIG_GPS_TX_GPIO, CONFIG_GPS_BAUD);
    return ESP_OK;
}

bool gps_started(void) { return s_started; }

void gps_get_status(gps_status_t *out) {
    memset(out, 0, sizeof(*out));
    if (!s_started) return;
    int64_t now = esp_timer_get_time();
    taskENTER_CRITICAL(&s_mux);
    out->present = s_last_nmea_us && now - s_last_nmea_us < FRESH_US;
    out->fix = out->present && s_rmc_fix && now - s_last_rmc_us < FRESH_US;
    out->ever_fixed = s_ever_fixed;
    out->lat = s_lat;
    out->lon = s_lon;
    out->sats = out->present ? s_sats : 0;
    taskEXIT_CRITICAL(&s_mux);
}

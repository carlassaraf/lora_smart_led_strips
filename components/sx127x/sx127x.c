/**
 * @file sx127x.c
 * @brief See sx127x.h. Register map and formulas from the Semtech SX1276/77/78/79
 *        datasheet (docs/sx1276_77_78_79.pdf), LoRa mode only.
 */

#include <string.h>
#include "sx127x.h"
#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

static const char *TAG = "sx127x";

/** @name Registers (LoRa mode)
 * @{ */
#define REG_FIFO                 0x00
#define REG_OP_MODE              0x01
#define REG_FRF_MSB              0x06
#define REG_FRF_MID              0x07
#define REG_FRF_LSB              0x08
#define REG_PA_CONFIG            0x09
#define REG_OCP                  0x0B
#define REG_LNA                  0x0C
#define REG_FIFO_ADDR_PTR        0x0D
#define REG_FIFO_TX_BASE_ADDR    0x0E
#define REG_FIFO_RX_BASE_ADDR    0x0F
#define REG_FIFO_RX_CURRENT_ADDR 0x10
#define REG_IRQ_FLAGS            0x12
#define REG_RX_NB_BYTES          0x13
#define REG_PKT_SNR_VALUE        0x19
#define REG_PKT_RSSI_VALUE       0x1A
#define REG_MODEM_CONFIG_1       0x1D
#define REG_MODEM_CONFIG_2       0x1E
#define REG_PREAMBLE_MSB         0x20
#define REG_PREAMBLE_LSB         0x21
#define REG_PAYLOAD_LENGTH       0x22
#define REG_MODEM_CONFIG_3       0x26
#define REG_DETECTION_OPTIMIZE   0x31
#define REG_DETECTION_THRESHOLD  0x37
#define REG_SYNC_WORD            0x39
#define REG_DIO_MAPPING_1        0x40
#define REG_VERSION              0x42
#define REG_PA_DAC               0x4D
/** @} */

#define MODE_LONG_RANGE  0x80
#define MODE_SLEEP       0x00
#define MODE_STDBY       0x01
#define MODE_TX          0x03
#define MODE_RX_CONT     0x05

#define IRQ_RX_DONE      0x40
#define IRQ_CRC_ERROR    0x20
#define IRQ_TX_DONE      0x08

/** Max bytes per SPI transaction without DMA (ESP32: 64), minus the address byte. */
#define SPI_CHUNK 63

static spi_device_handle_t s_dev;
static SemaphoreHandle_t s_lock;
static bool s_present;
static sx127x_config_t s_cfg = {
    .freq_hz = 915200000, .sf = 7, .bw_hz = 125000, .cr = 5,
    .tx_power_dbm = 14, .sync_word = 0x12, .preamble = 8,
};

static esp_err_t write_reg_unlocked(uint8_t reg, uint8_t val) {
    spi_transaction_t t = {
        .flags = SPI_TRANS_USE_TXDATA,
        .length = 16,
        .tx_data = { (uint8_t)(reg | 0x80), val },
    };
    return spi_device_polling_transmit(s_dev, &t);
}

static esp_err_t read_reg_unlocked(uint8_t reg, uint8_t *val) {
    spi_transaction_t t = {
        .flags = SPI_TRANS_USE_TXDATA | SPI_TRANS_USE_RXDATA,
        .length = 16,
        .tx_data = { (uint8_t)(reg & 0x7F), 0 },
    };
    esp_err_t err = spi_device_polling_transmit(s_dev, &t);
    if (err == ESP_OK) *val = t.rx_data[1];
    return err;
}

/** @brief FIFO burst write. Each access to RegFifo advances FifoAddrPtr, so
 *         splitting into several transactions is equivalent to one burst. */
static esp_err_t write_fifo_unlocked(const uint8_t *data, size_t len) {
    uint8_t buf[SPI_CHUNK + 1];
    while (len > 0) {
        size_t n = len > SPI_CHUNK ? SPI_CHUNK : len;
        buf[0] = REG_FIFO | 0x80;
        memcpy(buf + 1, data, n);
        spi_transaction_t t = { .length = (n + 1) * 8, .tx_buffer = buf };
        esp_err_t err = spi_device_polling_transmit(s_dev, &t);
        if (err != ESP_OK) return err;
        data += n;
        len -= n;
    }
    return ESP_OK;
}

static esp_err_t read_fifo_unlocked(uint8_t *data, size_t len) {
    uint8_t tx[SPI_CHUNK + 1] = {0};
    uint8_t rx[SPI_CHUNK + 1];
    while (len > 0) {
        size_t n = len > SPI_CHUNK ? SPI_CHUNK : len;
        tx[0] = REG_FIFO & 0x7F;
        spi_transaction_t t = { .length = (n + 1) * 8, .tx_buffer = tx, .rx_buffer = rx };
        esp_err_t err = spi_device_polling_transmit(s_dev, &t);
        if (err != ESP_OK) return err;
        memcpy(data, rx + 1, n);
        data += n;
        len -= n;
    }
    return ESP_OK;
}

static esp_err_t set_mode_unlocked(uint8_t mode) {
    return write_reg_unlocked(REG_OP_MODE, MODE_LONG_RANGE | mode);
}

/** @brief Pulse NRESET low, then release it to high-Z (never drive it high:
 *         GPIO2 is a strapping pin, see docs/ARCHITECTURE.md §12.7). */
static void hw_reset(void) {
    gpio_reset_pin(CONFIG_SX127X_PIN_RESET);
    gpio_set_direction(CONFIG_SX127X_PIN_RESET, GPIO_MODE_OUTPUT);
    gpio_set_level(CONFIG_SX127X_PIN_RESET, 0);
    esp_rom_delay_us(200);
    gpio_set_direction(CONFIG_SX127X_PIN_RESET, GPIO_MODE_INPUT);
    gpio_set_pull_mode(CONFIG_SX127X_PIN_RESET, GPIO_FLOATING);
    vTaskDelay(pdMS_TO_TICKS(10));
}

static uint8_t bw_code(uint32_t bw_hz) {
    if (bw_hz >= 500000) return 0x09;
    if (bw_hz >= 250000) return 0x08;
    return 0x07; /* 125 kHz */
}

static bool low_data_rate_optimize(const sx127x_config_t *c) {
    /* Required when a symbol lasts longer than 16 ms. */
    uint32_t tsym_us = (uint32_t)((1000000ULL << c->sf) / c->bw_hz);
    return tsym_us > 16000;
}

static esp_err_t apply_frequency_unlocked(uint32_t freq_hz) {
    uint64_t frf = ((uint64_t)freq_hz << 19) / 32000000ULL;
    esp_err_t err = write_reg_unlocked(REG_FRF_MSB, (uint8_t)(frf >> 16));
    if (err == ESP_OK) err = write_reg_unlocked(REG_FRF_MID, (uint8_t)(frf >> 8));
    if (err == ESP_OK) err = write_reg_unlocked(REG_FRF_LSB, (uint8_t)frf);
    return err;
}

static esp_err_t apply_config_unlocked(const sx127x_config_t *c) {
    esp_err_t err = set_mode_unlocked(MODE_SLEEP); /* LoRa bit can only change in sleep */
    if (err != ESP_OK) return err;
    err = set_mode_unlocked(MODE_STDBY);
    if (err == ESP_OK) err = apply_frequency_unlocked(c->freq_hz);

    /* PA_BOOST is the only output the RFM95 wires (PaSelect = 1).
     * Pout = 17 - (15 - OutputPower) dBm  ->  OutputPower = dBm - 2. */
    int8_t dbm = c->tx_power_dbm < 2 ? 2 : (c->tx_power_dbm > 17 ? 17 : c->tx_power_dbm);
    if (err == ESP_OK) err = write_reg_unlocked(REG_PA_CONFIG, (uint8_t)(0x80 | 0x70 | (dbm - 2)));
    if (err == ESP_OK) err = write_reg_unlocked(REG_PA_DAC, 0x84);          /* normal (not +20 dBm) */
    if (err == ESP_OK) err = write_reg_unlocked(REG_OCP, 0x20 | 0x11);      /* OCP on, 140 mA */
    if (err == ESP_OK) err = write_reg_unlocked(REG_LNA, 0x23);             /* max gain, HF boost */

    uint8_t cr_code = (uint8_t)((c->cr < 5 ? 5 : (c->cr > 8 ? 8 : c->cr)) - 4);
    if (err == ESP_OK) err = write_reg_unlocked(REG_MODEM_CONFIG_1, (uint8_t)((bw_code(c->bw_hz) << 4) | (cr_code << 1))); /* explicit header */
    if (err == ESP_OK) err = write_reg_unlocked(REG_MODEM_CONFIG_2, (uint8_t)((c->sf << 4) | 0x04));                      /* CRC on */
    if (err == ESP_OK) err = write_reg_unlocked(REG_MODEM_CONFIG_3, (uint8_t)(0x04 | (low_data_rate_optimize(c) ? 0x08 : 0))); /* AGC auto */
    if (err == ESP_OK) err = write_reg_unlocked(REG_PREAMBLE_MSB, (uint8_t)(c->preamble >> 8));
    if (err == ESP_OK) err = write_reg_unlocked(REG_PREAMBLE_LSB, (uint8_t)c->preamble);
    if (err == ESP_OK) err = write_reg_unlocked(REG_SYNC_WORD, c->sync_word);
    /* SF7..12 detection settings (SF6 isn't used). */
    if (err == ESP_OK) err = write_reg_unlocked(REG_DETECTION_OPTIMIZE, 0xC3);
    if (err == ESP_OK) err = write_reg_unlocked(REG_DETECTION_THRESHOLD, 0x0A);
    if (err == ESP_OK) err = write_reg_unlocked(REG_FIFO_TX_BASE_ADDR, 0x00);
    if (err == ESP_OK) err = write_reg_unlocked(REG_FIFO_RX_BASE_ADDR, 0x00);
    return err;
}

esp_err_t sx127x_init(void) {
    if (s_dev) return s_present ? ESP_OK : ESP_ERR_NOT_FOUND;
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_ERR_NO_MEM;

    spi_bus_config_t bus = {
        .mosi_io_num = CONFIG_SX127X_PIN_MOSI,
        .miso_io_num = CONFIG_SX127X_PIN_MISO,
        .sclk_io_num = CONFIG_SX127X_PIN_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = SPI_CHUNK + 1,
    };
    esp_err_t err = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_DISABLED);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "spi_bus_initialize failed: %s", esp_err_to_name(err));
        return err;
    }
    spi_device_interface_config_t dev = {
        .clock_speed_hz = CONFIG_SX127X_SPI_FREQ_HZ,
        .mode = 0,
        .spics_io_num = CONFIG_SX127X_PIN_CS,
        .queue_size = 1,
    };
    err = spi_bus_add_device(SPI2_HOST, &dev, &s_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "spi_bus_add_device failed: %s", esp_err_to_name(err));
        return err;
    }

    hw_reset();

    uint8_t version = sx127x_read_version();
    if (version != SX127X_EXPECTED_VERSION) {
        ESP_LOGE(TAG, "No SX127x found (RegVersion=0x%02x, expected 0x%02x) - check wiring",
                 version, SX127X_EXPECTED_VERSION);
        s_present = false;
        return ESP_ERR_NOT_FOUND;
    }
    s_present = true;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    err = apply_config_unlocked(&s_cfg);
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "SX127x ready (RegVersion=0x%02x)", version);
    return err;
}

bool sx127x_present(void) {
    return s_present;
}

uint8_t sx127x_read_version(void) {
    if (!s_dev) return 0;
    uint8_t v = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (read_reg_unlocked(REG_VERSION, &v) != ESP_OK) v = 0;
    xSemaphoreGive(s_lock);
    return v;
}

esp_err_t sx127x_configure(const sx127x_config_t *cfg) {
    if (!cfg) return ESP_ERR_INVALID_ARG;
    if (!s_present) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_cfg = *cfg;
    esp_err_t err = apply_config_unlocked(&s_cfg);
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t sx127x_set_frequency(uint32_t freq_hz) {
    if (!s_present) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = set_mode_unlocked(MODE_STDBY);
    if (err == ESP_OK) err = apply_frequency_unlocked(freq_hz);
    if (err == ESP_OK) s_cfg.freq_hz = freq_hz;
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t sx127x_standby(void) {
    if (!s_present) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = set_mode_unlocked(MODE_STDBY);
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t sx127x_transmit(const uint8_t *data, size_t len, uint32_t timeout_ms, int64_t *tx_start_us) {
    if (!s_present) return ESP_ERR_INVALID_STATE;
    if (!data || len == 0 || len > SX127X_MAX_PAYLOAD) return ESP_ERR_INVALID_SIZE;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = set_mode_unlocked(MODE_STDBY);
    if (err == ESP_OK) err = write_reg_unlocked(REG_FIFO_ADDR_PTR, 0x00);
    if (err == ESP_OK) err = write_fifo_unlocked(data, len);
    if (err == ESP_OK) err = write_reg_unlocked(REG_PAYLOAD_LENGTH, (uint8_t)len);
    if (err == ESP_OK) err = write_reg_unlocked(REG_IRQ_FLAGS, 0xFF);
    if (err == ESP_OK) {
        if (tx_start_us) *tx_start_us = esp_timer_get_time();
        err = set_mode_unlocked(MODE_TX);
    }
    xSemaphoreGive(s_lock);
    if (err != ESP_OK) return err;

    int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    while (1) {
        uint8_t flags = 0;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        err = read_reg_unlocked(REG_IRQ_FLAGS, &flags);
        if (err == ESP_OK && (flags & IRQ_TX_DONE)) {
            write_reg_unlocked(REG_IRQ_FLAGS, IRQ_TX_DONE);
            set_mode_unlocked(MODE_STDBY);
            xSemaphoreGive(s_lock);
            return ESP_OK;
        }
        xSemaphoreGive(s_lock);
        if (err != ESP_OK) return err;
        if (esp_timer_get_time() > deadline) {
            sx127x_standby();
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(1);
    }
}

esp_err_t sx127x_start_rx(void) {
    if (!s_present) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = set_mode_unlocked(MODE_STDBY);
    if (err == ESP_OK) err = write_reg_unlocked(REG_FIFO_ADDR_PTR, 0x00);
    if (err == ESP_OK) err = write_reg_unlocked(REG_IRQ_FLAGS, 0xFF);
    if (err == ESP_OK) err = set_mode_unlocked(MODE_RX_CONT);
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t sx127x_poll_rx(uint8_t *buf, size_t buf_size, size_t *len, sx127x_rx_info_t *info) {
    if (!s_present) return ESP_ERR_INVALID_STATE;
    if (!buf || !len) return ESP_ERR_INVALID_ARG;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint8_t flags = 0;
    esp_err_t err = read_reg_unlocked(REG_IRQ_FLAGS, &flags);
    if (err != ESP_OK || !(flags & IRQ_RX_DONE)) {
        xSemaphoreGive(s_lock);
        return err != ESP_OK ? err : ESP_ERR_NOT_FOUND;
    }
    int64_t now = esp_timer_get_time();
    write_reg_unlocked(REG_IRQ_FLAGS, 0xFF);
    if (flags & IRQ_CRC_ERROR) {
        xSemaphoreGive(s_lock);
        return ESP_ERR_INVALID_CRC;
    }

    uint8_t nb = 0, cur = 0, snr_raw = 0, rssi_raw = 0;
    read_reg_unlocked(REG_RX_NB_BYTES, &nb);
    read_reg_unlocked(REG_FIFO_RX_CURRENT_ADDR, &cur);
    read_reg_unlocked(REG_PKT_SNR_VALUE, &snr_raw);
    read_reg_unlocked(REG_PKT_RSSI_VALUE, &rssi_raw);
    size_t n = nb < buf_size ? nb : buf_size;
    err = write_reg_unlocked(REG_FIFO_ADDR_PTR, cur);
    if (err == ESP_OK) err = read_fifo_unlocked(buf, n);
    xSemaphoreGive(s_lock);
    if (err != ESP_OK) return err;

    *len = n;
    if (info) {
        int8_t snr = (int8_t)snr_raw / 4;
        /* HF port (RFM95, 868/915 MHz): RSSI = -157 + PacketRssi (+ SNR if negative). */
        int16_t rssi = (int16_t)(-157 + rssi_raw);
        if (snr < 0) rssi = (int16_t)(rssi + snr);
        info->rssi_dbm = rssi;
        info->snr_db = snr;
        info->rx_done_us = now;
    }
    return ESP_OK;
}

uint32_t sx127x_airtime_us(size_t payload_len) {
    const sx127x_config_t *c = &s_cfg;
    double tsym_us = (double)(1UL << c->sf) * 1e6 / (double)c->bw_hz;
    double t_preamble = ((double)c->preamble + 4.25) * tsym_us;
    int de = low_data_rate_optimize(c) ? 1 : 0;
    int cr_code = (c->cr < 5 ? 5 : c->cr) - 4;
    /* Explicit header (IH = 0), CRC on. */
    int num = 8 * (int)payload_len - 4 * c->sf + 28 + 16;
    int den = 4 * (c->sf - 2 * de);
    int ceil_part = num > 0 ? (num + den - 1) / den : 0;
    int n_payload = 8 + ceil_part * (cr_code + 4);
    return (uint32_t)(t_preamble + n_payload * tsym_us);
}

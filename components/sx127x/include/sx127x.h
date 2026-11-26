/**
 * @file sx127x.h
 * @brief Thin SX1276 (RFM95) LoRa-mode driver: SPI access, reset, TX/RX,
 *        RSSI/SNR. No protocol knowledge (that's lora_link) -- the same split
 *        as rgb_strip vs frame_mngr. See docs/ARCHITECTURE.md §12.7.
 *
 * TxDone/RxDone arrive as an interrupt on DIO0 (CONFIG_SX127X_PIN_DIO0,
 * GPIO32 on the carrier PCB), which also timestamps received packets
 * exactly. sx127x_init() tests the wire (a CAD, nothing transmitted); with
 * no DIO0 configured, or a failed test, the driver polls RegIrqFlags over
 * SPI instead, so a unit with a bad DIO0 wire still works.
 *
 * @note Thread-safe: every register access takes an internal mutex. In
 *       practice one task (lora_link) owns TX/RX; the mutex just lets the
 *       serial console's `id check` read the version register safely too.
 */

#ifndef SX127X_H
#define SX127X_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief RegVersion value of a genuine SX1276/77/78/79 (and RFM95). */
#define SX127X_EXPECTED_VERSION 0x12

/** @brief Largest LoRa payload the radio's FIFO can hold. */
#define SX127X_MAX_PAYLOAD 255

/** @brief Modem settings. Every unit that talks to another must use the same ones. */
typedef struct {
    uint32_t freq_hz;      /**< Carrier, e.g. 915200000 */
    uint8_t  sf;           /**< Spreading factor 7..12 */
    uint32_t bw_hz;        /**< 125000, 250000 or 500000 */
    uint8_t  cr;           /**< Coding rate denominator 5..8 (4/5 .. 4/8) */
    int8_t   tx_power_dbm; /**< 2..20 on PA_BOOST (the only output the RFM95 wires); >17 enables +20 dBm mode (PaDac 0x87, OCP 240 mA, 1 % duty) */
    uint8_t  sync_word;    /**< 0x12 = private network */
    uint16_t preamble;     /**< Preamble symbols, e.g. 8 */
} sx127x_config_t;

/** @brief A received packet's link quality. */
typedef struct {
    int16_t rssi_dbm;
    int8_t  snr_db;
    int64_t rx_done_us;    /**< esp_timer_get_time() at RxDone: the DIO0 edge (exact), or when polling saw it */
} sx127x_rx_info_t;

/** @brief State of the DIO0 interrupt line, as found by sx127x_init(). */
typedef enum {
    SX127X_DIO0_UNUSED, /**< Not configured (CONFIG_SX127X_PIN_DIO0 = -1): polling */
    SX127X_DIO0_OK,     /**< Wired and tested: interrupts */
    SX127X_DIO0_FAULT,  /**< Configured, but the boot test saw no edge: polling */
} sx127x_dio0_t;

/**
 * @brief Set up SPI, reset the radio and check its version register.
 * @return ESP_OK, ESP_ERR_NOT_FOUND if RegVersion isn't 0x12 (no radio, or
 *         wiring problem), or an SPI error.
 */
esp_err_t sx127x_init(void);

/** @brief True once sx127x_init() found a radio. */
bool sx127x_present(void);

/** @brief Counters and live register values, for diagnostics. */
typedef struct {
    uint32_t tx_ok;        /**< Packets sent (TxDone seen) */
    uint32_t tx_timeout;   /**< TX that never signalled TxDone */
    uint32_t rx_ok;        /**< Packets received with a good CRC (before any protocol check) */
    uint32_t rx_crc;       /**< Packets dropped for a bad CRC */
    uint32_t dio0_edges;   /**< Rising edges seen on DIO0 since boot */
    uint32_t radio_resets; /**< Times the radio was found reset (lost config) and reconfigured */
    uint32_t restore_failures; /**< Of those, how many times the config didn't stick (hardware) */
    int      dio0_level;   /**< DIO0 pin level now (-1: not configured) */
    sx127x_dio0_t dio0;    /**< Boot test result */
    bool     polling;      /**< Polling RegIrqFlags now (no working DIO0, or sx127x_set_polling) */
    uint8_t  op_mode;      /**< RegOpMode (0x85 = LoRa, RX continuous; 0x81 = LoRa, standby) */
    uint8_t  irq_flags;    /**< RegIrqFlags */
    uint8_t  dio_mapping1; /**< RegDioMapping1 (bits 7-6: 00 RxDone, 01 TxDone) */
} sx127x_diag_t;

/** @brief Fill @p out with counters and the radio's current registers. */
void sx127x_get_diag(sx127x_diag_t *out);

/** @brief Poll RegIrqFlags even if DIO0 works (true), or go back to DIO0 (false). For A/B tests. */
void sx127x_set_polling(bool force);

/** @brief Result of the DIO0 test sx127x_init() ran (for `id check`). */
sx127x_dio0_t sx127x_dio0_status(void);

/** @brief Read RegVersion (0x12 expected). Returns 0 if the driver isn't initialized. */
uint8_t sx127x_read_version(void);

/** @brief Apply modem settings (puts the radio in standby). */
esp_err_t sx127x_configure(const sx127x_config_t *cfg);

/** @brief Change only the carrier frequency (puts the radio in standby). */
esp_err_t sx127x_set_frequency(uint32_t freq_hz);

/** @brief Standby mode (stops RX). */
esp_err_t sx127x_standby(void);

/**
 * @brief Send one packet and wait for TxDone (DIO0, or polled).
 * @param timeout_ms Give up after this long (should exceed the airtime).
 * @param tx_start_us Optional: esp_timer_get_time() right before TX started.
 *        Callers that put a timestamp in the packet use this to align it.
 * @return ESP_OK, ESP_ERR_INVALID_SIZE, ESP_ERR_TIMEOUT or an SPI error.
 *         The radio is left in standby.
 */
esp_err_t sx127x_transmit(const uint8_t *data, size_t len, uint32_t timeout_ms, int64_t *tx_start_us);

/** @brief Enter continuous receive mode. */
esp_err_t sx127x_start_rx(void);

/**
 * @brief Wait up to @p timeout_ms for a packet in continuous RX.
 *
 * Returns early when sx127x_wake() is called, and -- without a working
 * DIO0 -- after one tick, so callers loop on it anyway. With 0 it only
 * checks. RegIrqFlags is read on every call, which also catches a packet
 * whose DIO0 edge was missed.
 * @param len  Out: payload length.
 * @param info Out (optional): RSSI/SNR/arrival time.
 * @return ESP_OK with a packet, ESP_ERR_NOT_FOUND if nothing yet,
 *         ESP_ERR_INVALID_CRC for a corrupted packet (dropped), or an SPI error.
 */
esp_err_t sx127x_receive(uint8_t *buf, size_t buf_size, size_t *len, sx127x_rx_info_t *info, uint32_t timeout_ms);

/**
 * @brief Make a sx127x_receive() in progress return now (e.g. new work was
 *        queued for the task that listens). Safe from any task.
 */
void sx127x_wake(void);

/** @brief Airtime of a @p payload_len-byte packet with the current settings, in µs. */
uint32_t sx127x_airtime_us(size_t payload_len);

#ifdef __cplusplus
}
#endif

#endif // SX127X_H

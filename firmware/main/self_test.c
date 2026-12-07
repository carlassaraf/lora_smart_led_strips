/**
 * @file self_test.c
 * @brief See self_test.h.
 *
 * The modem check is where the old "AT probe decides the role" idea ended up
 * (§12.3.2): the role is written at flash time, and this catches a board
 * flashed as master without a working modem, or as slave with one.
 */

#include <stdio.h>
#include <string.h>
#include "self_test.h"
#include "identity.h"
#include "sx127x.h"
#include "frame_partition.h"
#include "cellular.h"
#include "gps.h"
#include "sdkconfig.h"
#include "driver/uart.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* cellular marks the modem as seen when it answers AT: a few seconds after
 * an ESP32-only reset (it takes the modem out of a stale data mode), or
 * ~20-40 s after a cold power-up while the A7670 boots. */
#define MASTER_MODEM_DEADLINE_MS 90000 /* since boot */
#define PROBE_UART           UART_NUM_1

static bool check_radio(char *detail, size_t len) {
  uint8_t v = sx127x_read_version();
  snprintf(detail, len, "version=0x%02x", v);
  return v == SX127X_EXPECTED_VERSION;
}

static bool check_dio0(char *detail, size_t len) {
  if (!sx127x_present()) {
    snprintf(detail, len, "not tested (no radio)");
    return false;
  }
  switch (sx127x_dio0_status()) {
    case SX127X_DIO0_OK:
      snprintf(detail, len, "gpio=%d interrupts", CONFIG_SX127X_PIN_DIO0);
      return true;
    case SX127X_DIO0_UNUSED:
      snprintf(detail, len, "not configured (polling)");
      return true;
    default:
      snprintf(detail, len, "no interrupt on gpio=%d (check the DIO0 wire); polling instead", CONFIG_SX127X_PIN_DIO0);
      return false;
  }
}

static bool check_frames(char *detail, size_t len) {
  snprintf(detail, len, "count=%u version=%lu crc=%08lx slot=%u", frame_partition_frame_count(),
           (unsigned long)frame_partition_version(), (unsigned long)frame_partition_crc(),
           frame_partition_active_slot());
  return frame_partition_frame_count() > 0;
}

/** @brief Send AT a few times on the modem UART; true if anything answers OK.
 *         Only used where cellular isn't running (slaves, unprovisioned). */
static bool probe_modem_uart(void) {
  uart_config_t cfg = {
    .baud_rate = CONFIG_CELLULAR_UART_BAUD,
    .data_bits = UART_DATA_8_BITS,
    .parity = UART_PARITY_DISABLE,
    .stop_bits = UART_STOP_BITS_1,
    .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
    .source_clk = UART_SCLK_DEFAULT,
  };
  if (uart_driver_install(PROBE_UART, 512, 0, 0, NULL, 0) != ESP_OK) return false;
  uart_param_config(PROBE_UART, &cfg);
  uart_set_pin(PROBE_UART, CONFIG_CELLULAR_UART_TX_PIN, CONFIG_CELLULAR_UART_RX_PIN, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
  bool ok = false;
  char buf[128];
  for (int attempt = 0; attempt < 5 && !ok; ++attempt) {
    uart_flush_input(PROBE_UART);
    uart_write_bytes(PROBE_UART, "AT\r\n", 4);
    int n = uart_read_bytes(PROBE_UART, buf, sizeof(buf) - 1, pdMS_TO_TICKS(1000));
    if (n > 0) {
      buf[n] = '\0';
      ok = strstr(buf, "OK") != NULL; /* an actual answer, not line noise */
    }
  }
  uart_driver_delete(PROBE_UART);
  return ok;
}

static bool check_modem(char *detail, size_t len) {
  switch (identity_role()) {
    case IDENTITY_ROLE_MASTER: {
      /* cellular owns the UART; wait for it to report the modem answered. */
      while (!cellular_modem_seen() && esp_timer_get_time() / 1000 < MASTER_MODEM_DEADLINE_MS) {
        vTaskDelay(pdMS_TO_TICKS(500));
      }
      bool seen = cellular_modem_seen();
      snprintf(detail, len, seen ? "answered imei=%s" : "no answer within 90 s of boot (master needs a working A7670)",
               cellular_imei());
      return seen;
    }
    case IDENTITY_ROLE_SLAVE: {
      bool present = probe_modem_uart();
      snprintf(detail, len, present ? "a modem answered, but this unit is flashed as SLAVE" : "none (expected for a slave)");
      return !present;
    }
    default: {
      bool present = probe_modem_uart();
      snprintf(detail, len, present ? "present (unprovisioned)" : "absent (unprovisioned)");
      return true;
    }
  }
}

/** @brief Informational: the NEO-6M is optional, so this never fails the unit. */
static bool check_gps(char *detail, size_t len) {
  if (!gps_started()) {
    snprintf(detail, len, "not used (only masters read a GPS)");
    return true;
  }
  /* NMEA arrives every second from power-up, fix or not. */
  gps_status_t g;
  for (int i = 0; i < 6; i++) {
    gps_get_status(&g);
    if (g.present) break;
    vTaskDelay(pdMS_TO_TICKS(500));
  }
  if (!g.present) snprintf(detail, len, "absent (no NMEA on GPIO%d; location will be null)", CONFIG_GPS_RX_GPIO);
  else if (g.fix) snprintf(detail, len, "fix %.6f,%.6f sats=%u", g.lat, g.lon, g.sats);
  else snprintf(detail, len, "present, no fix yet sats=%u", g.sats);
  return true;
}

void self_test_register(void) {
  identity_register_check("radio", check_radio);
  identity_register_check("dio0", check_dio0);
  identity_register_check("frames", check_frames);
  identity_register_check("modem", check_modem);
  identity_register_check("gps", check_gps);
}

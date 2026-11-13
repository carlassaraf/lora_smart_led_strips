/**
 * @file unit_status.c
 * @brief See unit_status.h.
 */

#include <stdio.h>
#include <string.h>
#include "unit_status.h"
#include "identity.h"
#include "frame_mngr.h"
#include "frame_partition.h"
#include "power_sense.h"
#include "temp_sense.h"
#include "aht10_sense.h"
#include "led_indicator.h"
#include "luminaria_input.h"
#include "esp_app_desc.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static char s_last_error[48];
static portMUX_TYPE s_err_mux = portMUX_INITIALIZER_UNLOCKED;

void unit_status_set_last_error(const char *msg) {
  taskENTER_CRITICAL(&s_err_mux);
  strlcpy(s_last_error, msg ? msg : "", sizeof(s_last_error));
  taskEXIT_CRITICAL(&s_err_mux);
}

void unit_status_build(lora_unit_status_t *out) {
  memset(out, 0, sizeof(*out));
  esp_efuse_mac_get_default(out->hwid);
  strlcpy(out->fw, esp_app_get_description()->version, sizeof(out->fw));
  out->state_version = frame_mngr_version();
  out->frames_version = frame_partition_version();
  out->frames_crc = frame_partition_crc();
  out->frames_pending = frame_partition_inactive_version();

  int mv = power_sense_read_mv();
  out->power_mv = (int16_t)mv;
  out->power_ma = power_sense_calc_ma(mv);
  out->temp_deci_c = (int16_t)temp_sense_read_deci_c();
  float t = 0, h = 0;
  if (aht10_sense_read(&t, &h) == ESP_OK) {
    out->aht_temp_deci_c = (int16_t)(t * 10);
    out->aht_hum_deci_pct = (uint16_t)(h * 10);
  }

  if (led_indicator_get_state()) out->flags |= LORA_STATUS_FLAG_OUT;
  if (luminaria_input_enabled()) out->flags |= LORA_STATUS_FLAG_GATE;
  if (luminaria_input_override()) out->flags |= LORA_STATUS_FLAG_OVR;
  if (lora_link_clock_synced()) out->flags |= LORA_STATUS_FLAG_SYNCED;
  int16_t rssi = 0;
  int8_t snr = 0;
  lora_link_last_signal(&rssi, &snr); /* packed fields: no direct pointers */
  out->rssi_dbm = rssi;
  out->snr_db = snr;
  out->clock_correction_ms = lora_link_last_clock_correction_ms();
  out->uptime_s = (uint32_t)(esp_timer_get_time() / 1000000);

  taskENTER_CRITICAL(&s_err_mux);
  memcpy(out->last_error, s_last_error, sizeof(out->last_error));
  taskEXIT_CRITICAL(&s_err_mux);
  out->last_error[sizeof(out->last_error) - 1] = '\0';
}

/** @brief Copy a string into JSON-safe form (drop quotes/backslashes/control chars). */
static void json_safe(char *dst, size_t len, const char *src, size_t src_max) {
  size_t j = 0;
  for (size_t i = 0; i < src_max && src[i] && j + 1 < len; ++i) {
    char c = src[i];
    if (c == '"' || c == '\\' || (unsigned char)c < 0x20) c = ' ';
    dst[j++] = c;
  }
  dst[j] = '\0';
}

int unit_status_to_json(char *buf, size_t len, uint16_t inst, uint16_t group, uint8_t unit,
                        const lora_unit_status_t *st, int16_t heard_rssi, int8_t heard_snr, const char *extra) {
  char fw[sizeof(st->fw) + 1], err[sizeof(st->last_error) + 1];
  json_safe(fw, sizeof(fw), st->fw, sizeof(st->fw));
  json_safe(err, sizeof(err), st->last_error, sizeof(st->last_error));
  return snprintf(buf, len,
    "{\"inst\":%u,\"group\":%u,\"unit\":%u,\"role\":\"%s\",\"online\":true,"
    "\"hwid\":\"%02X%02X%02X%02X%02X%02X\",\"fw\":\"%s\",\"v\":%lu,"
    "\"frames\":{\"version\":%lu,\"crc\":\"%08lx\",\"pending\":%lu},"
    "\"power_mv\":%d,\"power_ma\":%ld,\"temp_c\":%.1f,\"aht_temp_c\":%.1f,\"aht_hum\":%.1f,"
    "\"out\":%d,\"gate\":%d,\"ovr\":%d,\"synced\":%d,"
    "\"rssi_from_master\":%d,\"snr_from_master\":%d,\"rssi_at_master\":%d,\"snr_at_master\":%d,"
    "\"uptime_s\":%lu,\"clock_corr_ms\":%d,\"last_error\":\"%s\"%s%s}",
    inst, group, unit, unit == 0 ? "master" : "slave",
    st->hwid[0], st->hwid[1], st->hwid[2], st->hwid[3], st->hwid[4], st->hwid[5], fw,
    (unsigned long)st->state_version,
    (unsigned long)st->frames_version, (unsigned long)st->frames_crc, (unsigned long)st->frames_pending,
    st->power_mv, (long)st->power_ma, st->temp_deci_c / 10.0, st->aht_temp_deci_c / 10.0, st->aht_hum_deci_pct / 10.0,
    (st->flags & LORA_STATUS_FLAG_OUT) ? 1 : 0, (st->flags & LORA_STATUS_FLAG_GATE) ? 1 : 0,
    (st->flags & LORA_STATUS_FLAG_OVR) ? 1 : 0, (st->flags & LORA_STATUS_FLAG_SYNCED) ? 1 : 0,
    st->rssi_dbm, st->snr_db, heard_rssi, heard_snr,
    (unsigned long)st->uptime_s, st->clock_correction_ms, err, extra ? "," : "", extra ? extra : "");
}

int unit_status_offline_json(char *buf, size_t len, uint16_t inst, uint16_t group, uint8_t unit) {
  return snprintf(buf, len, "{\"inst\":%u,\"group\":%u,\"unit\":%u,\"role\":\"%s\",\"online\":false}",
                  inst, group, unit, unit == 0 ? "master" : "slave");
}

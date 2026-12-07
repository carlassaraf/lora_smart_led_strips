/**
 * @file main.c
 * @brief Wires one unit of an installation together (docs/ARCHITECTURE.md §12).
 *
 * - **Unprovisioned** (empty identity): runs standalone -- the default scene
 *   (frame 3, no loop) on its own uptime clock, no radio, no cellular -- and waits for `id set`.
 * - **Master** (unit 0): receives numbered orders over MQTT, executes them
 *   with frame_mngr, sends the resulting scene to its slaves over LoRa and
 *   publishes it retained; publishes every unit's status as JSON.
 * - **Slave**: mirrors the scenes its master sends; answers status polls.
 *
 * Orders (§12.8) arrive on <prefix>/<inst>/cmd as
 *   {"v": <version>, "at": <UTC ms>, "cmds": ["FRM5", "BRI70", "OUT1"]}
 * and are applied by these rules:
 *   v == mine + 1  -> execute, effective at `at`
 *   v <= mine      -> already applied, ignore
 *   v >  mine + 1  -> gap: adopt the retained scene first if it's newer;
 *                     if still behind, execute anyway and log it (fine for a
 *                     single-group installation; multi-group installations
 *                     will take the newer scene from a neighbour master over
 *                     the backbone instead, §12.5 -- not implemented yet).
 */

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#include "esp_log.h"
#include "esp_event.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "esp_app_desc.h"
#include "cJSON.h"
#include "frame_partition.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "cellular.h"
#include "frame_mngr.h"
#include "power_sense.h"
#include "temp_sense.h"
#include "aht10_sense.h"
#include "led_indicator.h"
#include "luminaria_input.h"
#include "identity.h"
#include "rgb_strip.h"
#include "sx127x.h"
#include "lora_link.h"
#include "self_test.h"
#include "unit_status.h"
#include "gps.h"

static const char *TAG = "app";

#define MAX_ORDER_CMDS 8

/* Topics (master), built from the identity at boot. */
static char s_t_cmd[CELLULAR_TOPIC_MAX];     /* <p>/<inst>/cmd        numbered orders (in) */
static char s_t_cmd_in[CELLULAR_TOPIC_MAX];  /* <p>/<inst>/cmd/in     raw orders to be numbered (out: SMS) */
static char s_t_scene[CELLULAR_TOPIC_MAX];   /* <p>/<inst>/scene      retained current scene (in + out) */
static char s_t_maint[CELLULAR_TOPIC_MAX];   /* <p>/<inst>/<g>/+/cmd  maintenance (in) */
static char s_t_log[CELLULAR_TOPIC_MAX];     /* <p>/<inst>/log */
static char s_t_online[CELLULAR_TOPIC_MAX];  /* <p>/<inst>/<g>/0/online */

static const identity_t *s_id;
static bool s_valid_marked;

/* OUT/OVR are part of the replicated scene: they take effect at the order's
 * time, like the display state. Guarded by s_io_lock. */
static SemaphoreHandle_t s_io_lock;
static struct { bool pending; int64_t at_ms; uint8_t out; uint8_t ovr; } s_io_next;
static uint8_t s_out = 1, s_ovr = 0;

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

static bool is_master(void) { return identity_role() == IDENTITY_ROLE_MASTER; }

static void status_topic(char *buf, size_t len, uint8_t unit) {
  snprintf(buf, len, "%s/%u/%u/%u/status", CONFIG_APP_TOPIC_PREFIX, s_id->inst, s_id->group, unit);
}

static void publish_log(const char *msg) {
  if (is_master()) cellular_mqtt_publish(s_t_log, msg, 0, false);
}

/** @brief Image runs fine: cancel the bootloader's rollback (§12.12). */
static void mark_app_valid(void) {
  if (s_valid_marked) return;
  s_valid_marked = true;
  esp_ota_mark_app_valid_cancel_rollback();
}

static void to_hex(const uint8_t *in, size_t n, char *out) {
  static const char *h = "0123456789abcdef";
  for (size_t i = 0; i < n; ++i) {
    out[2 * i] = h[in[i] >> 4];
    out[2 * i + 1] = h[in[i] & 0xF];
  }
  out[2 * n] = '\0';
}

static bool from_hex(const char *in, uint8_t *out, size_t n) {
  if (!in || strlen(in) != 2 * n) return false;
  for (size_t i = 0; i < n; ++i) {
    char b[3] = { in[2 * i], in[2 * i + 1], 0 };
    char *end = NULL;
    long v = strtol(b, &end, 16);
    if (*end) return false;
    out[i] = (uint8_t)v;
  }
  return true;
}

/* ------------------------------------------------------------------ */
/* OUT / OVR (replicated, applied at the order's time)                 */
/* ------------------------------------------------------------------ */

static void apply_io_now(uint8_t out, uint8_t ovr) {
  s_out = out;
  s_ovr = ovr;
  led_indicator_handle_cmd(out ? "1" : "0");
  luminaria_input_handle_cmd(ovr ? "1" : "0");
}

/** @brief Values OUT/OVR will have at the newest known order's time. */
static void io_latest(uint8_t *out, uint8_t *ovr) {
  xSemaphoreTake(s_io_lock, portMAX_DELAY);
  *out = s_io_next.pending ? s_io_next.out : s_out;
  *ovr = s_io_next.pending ? s_io_next.ovr : s_ovr;
  xSemaphoreGive(s_io_lock);
}

static void schedule_io(uint8_t out, uint8_t ovr, int64_t at_ms) {
  xSemaphoreTake(s_io_lock, portMAX_DELAY);
  s_io_next.pending = true;
  s_io_next.at_ms = at_ms;
  s_io_next.out = out;
  s_io_next.ovr = ovr;
  xSemaphoreGive(s_io_lock);
}

/** @brief Apply scheduled OUT/OVR once the clock reaches their time (100 ms timer). */
static void io_timer_cb(void *arg) {
  (void)arg;
  bool apply = false;
  uint8_t out = 0, ovr = 0;
  xSemaphoreTake(s_io_lock, portMAX_DELAY);
  if (s_io_next.pending && lora_link_clock_ms() >= s_io_next.at_ms) {
    s_io_next.pending = false;
    out = s_io_next.out;
    ovr = s_io_next.ovr;
    apply = true;
  }
  xSemaphoreGive(s_io_lock);
  if (apply && (out != s_out || ovr != s_ovr)) apply_io_now(out, ovr);
}

/* ------------------------------------------------------------------ */
/* Scenes                                                              */
/* ------------------------------------------------------------------ */

static void make_scene(lora_scene_t *sc, const frame_state_t *st, int64_t at_ms) {
  sc->at_ms = at_ms;
  sc->state = *st;
  io_latest(&sc->out, &sc->ovr);
}

/** @brief Master: beacon content = newest state. */
static bool scene_provider(lora_scene_t *out) {
  frame_state_t st;
  int64_t at;
  frame_mngr_get_latest(&st, &at);
  make_scene(out, &st, at);
  return true;
}

/** @brief Master: retained copy of the scene, for masters coming back from an outage. */
static void publish_scene(const lora_scene_t *sc) {
  if (!cellular_mqtt_ready()) return;
  char hex[2 * sizeof(lora_scene_t) + 1];
  to_hex((const uint8_t *)sc, sizeof(*sc), hex);
  char json[2 * sizeof(lora_scene_t) + 64];
  snprintf(json, sizeof(json), "{\"v\":%lu,\"at\":%lld,\"scene\":\"%s\"}",
           (unsigned long)sc->state.version, (long long)sc->at_ms, hex);
  /* Raw publish, no "label timestamp" prefix: this is data, not a log line. */
  esp_err_t err = cellular_mqtt_publish_raw(s_t_scene, json, 1, true);
  if (err != ESP_OK) ESP_LOGW(TAG, "Scene publish failed: %s", esp_err_to_name(err));
}

/** @brief frame_mngr computed a new state: pass it on (master only). */
static void on_state(const frame_state_t *st, int64_t at_ms) {
  if (!is_master()) return;
  lora_scene_t sc;
  make_scene(&sc, st, at_ms);
  lora_link_send_scene(&sc);
  publish_scene(&sc);
}

/** @brief Adopt a scene from the master (slave) or the retained topic (master). */
static void adopt_scene(const lora_scene_t *sc, bool notify) {
  if (frame_mngr_adopt_state(&sc->state, sc->at_ms, notify) || sc->state.version == frame_mngr_version()) {
    schedule_io(sc->out, sc->ovr, sc->at_ms);
  }
}

/* ------------------------------------------------------------------ */
/* Orders                                                              */
/* ------------------------------------------------------------------ */

static bool is_io_cmd(const char *c) { return strncmp(c, "OUT", 3) == 0 || strncmp(c, "OVR", 3) == 0; }

static bool io_payload_ok(const char *c) { return strcmp(c + 3, "0") == 0 || strcmp(c + 3, "1") == 0; }

/** @brief Execute one numbered order: display commands through frame_mngr, OUT/OVR scheduled. */
static void execute_order(uint32_t v, int64_t at_ms, const char *const cmds[], size_t n) {
  const char *frame_cmds[MAX_ORDER_CMDS];
  size_t nf = 0;
  uint8_t out, ovr;
  io_latest(&out, &ovr);
  bool io_changed = false;
  for (size_t i = 0; i < n && i < MAX_ORDER_CMDS; ++i) {
    if (is_io_cmd(cmds[i])) {
      if (!io_payload_ok(cmds[i])) {
        char msg[64];
        snprintf(msg, sizeof(msg), "Rejected '%s' in order %lu (must be 0 or 1)", cmds[i], (unsigned long)v);
        publish_log(msg);
        unit_status_set_last_error(msg);
        continue;
      }
      uint8_t val = cmds[i][3] == '1';
      if (strncmp(cmds[i], "OUT", 3) == 0) out = val; else ovr = val;
      io_changed = true;
    } else {
      frame_cmds[nf++] = cmds[i];
    }
  }
  if (io_changed) schedule_io(out, ovr, at_ms);
  /* Always advances the version, even with no display command (keeps numbering gap-free). */
  frame_mngr_apply_order(v, at_ms, frame_cmds, nf);
}

static void handle_order_json(const char *payload) {
  cJSON *root = cJSON_Parse(payload);
  if (!root) { publish_log("Rejected order: not valid JSON"); return; }
  const cJSON *jv = cJSON_GetObjectItem(root, "v");
  const cJSON *jat = cJSON_GetObjectItem(root, "at");
  const cJSON *jcmds = cJSON_GetObjectItem(root, "cmds");
  if (!cJSON_IsNumber(jv) || !cJSON_IsNumber(jat) || !cJSON_IsArray(jcmds) || jv->valuedouble < 1) {
    publish_log("Rejected order: needs numeric v >= 1, numeric at, and a cmds array");
    cJSON_Delete(root);
    return;
  }
  uint32_t v = (uint32_t)jv->valuedouble;
  int64_t at = (int64_t)jat->valuedouble;
  /* `at` is UTC from the manager. If this master's clock isn't UTC yet (no
   * SNTP sync since boot) or the two disagree wildly, honouring `at` could
   * mean "in 50 years" or "an hour ago": use our own now + lead instead, so
   * the order still takes effect promptly for this group. */
  int64_t now = lora_link_clock_ms();
  if (!cellular_time_synced() || at > now + 60000 || at < now - 60000) {
    char warn[112];
    snprintf(warn, sizeof(warn), "Order v%lu: 'at' not usable (clock %s), applying at local now+%dms",
             (unsigned long)v, cellular_time_synced() ? "differs >60 s" : "not synced yet", CONFIG_APP_LOCAL_ORDER_LEAD_MS);
    ESP_LOGW(TAG, "%s", warn);
    publish_log(warn);
    at = now + CONFIG_APP_LOCAL_ORDER_LEAD_MS;
  }
  const char *cmds[MAX_ORDER_CMDS];
  size_t n = 0;
  const cJSON *it;
  cJSON_ArrayForEach(it, jcmds) {
    if (n < MAX_ORDER_CMDS && cJSON_IsString(it)) cmds[n++] = it->valuestring;
  }

  uint32_t mine = frame_mngr_version();
  char msg[96];
  if (v <= mine) {
    ESP_LOGI(TAG, "Order v%lu already applied (at v%lu)", (unsigned long)v, (unsigned long)mine);
  } else {
    if (v > mine + 1) {
      snprintf(msg, sizeof(msg), "Order gap: got v%lu while at v%lu; applying anyway", (unsigned long)v, (unsigned long)mine);
      ESP_LOGW(TAG, "%s", msg);
      publish_log(msg);
    }
    execute_order(v, at, cmds, n);
    snprintf(msg, sizeof(msg), "Order v%lu accepted (%u cmds), effective at %lld", (unsigned long)v, (unsigned)n, (long long)at);
    publish_log(msg);
  }
  cJSON_Delete(root);
}

static void handle_scene_json(const char *payload) {
  cJSON *root = cJSON_Parse(payload);
  if (!root) return;
  const cJSON *js = cJSON_GetObjectItem(root, "scene");
  lora_scene_t sc;
  if (cJSON_IsString(js) && from_hex(js->valuestring, (uint8_t *)&sc, sizeof(sc))) {
    if (sc.state.version > frame_mngr_version()) {
      ESP_LOGI(TAG, "Catching up from the retained scene (v%lu)", (unsigned long)sc.state.version);
      adopt_scene(&sc, true);
    }
  }
  cJSON_Delete(root);
}

/* ------------------------------------------------------------------ */
/* Status                                                              */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* Location (master: NEO-6M)                                           */
/* ------------------------------------------------------------------ */

#define GPS_BOOT_RECHECK_MS 5000
#define GPS_MOVED_DEG       0.0005 /* ~50 m: less is the receiver's own jitter */

/** Result of the last GPS check: what the hello and the status report. */
typedef enum { GPS_ABSENT, GPS_NO_FIX, GPS_FIX } gps_state_t;
static const char *const gps_state_names[] = { "absent", "no_fix", "fix" };
static portMUX_TYPE s_loc_mux = portMUX_INITIALIZER_UNLOCKED;
static gps_state_t s_gps_state = GPS_ABSENT;
static bool s_loc_valid;   /* s_loc_lat/lon hold a checked fix (kept when later checks have none) */
static double s_loc_lat, s_loc_lon;
static uint8_t s_gps_sats;

static bool get_location(double *lat, double *lon) {
  taskENTER_CRITICAL(&s_loc_mux);
  bool valid = s_loc_valid;
  *lat = s_loc_lat;
  *lon = s_loc_lon;
  taskEXIT_CRITICAL(&s_loc_mux);
  return valid;
}

/** @brief Location as JSON members: "lat":x,"lon":y (null when there's never been a fix). */
static void location_json(char *buf, size_t len) {
  double lat, lon;
  if (get_location(&lat, &lon)) snprintf(buf, len, "\"lat\":%.6f,\"lon\":%.6f", lat, lon);
  else snprintf(buf, len, "\"lat\":null,\"lon\":null");
}

/**
 * @brief One GPS check: take the receiver's current position, if it has one.
 * @return true if the location is new or moved (the hello needs republishing).
 */
static bool check_gps(void) {
  gps_status_t g;
  gps_get_status(&g);
  gps_state_t state = !g.present ? GPS_ABSENT : g.fix ? GPS_FIX : GPS_NO_FIX;
  bool changed = false;
  taskENTER_CRITICAL(&s_loc_mux);
  gps_state_t before = s_gps_state;
  s_gps_state = state;
  s_gps_sats = g.sats;
  if (state == GPS_FIX && (!s_loc_valid || fabs(g.lat - s_loc_lat) > GPS_MOVED_DEG ||
                           fabs(g.lon - s_loc_lon) > GPS_MOVED_DEG)) {
    s_loc_lat = g.lat;
    s_loc_lon = g.lon;
    s_loc_valid = true;
    changed = true;
  }
  taskEXIT_CRITICAL(&s_loc_mux);
  if (changed) {
    ESP_LOGI(TAG, "GPS location %.6f,%.6f (%u satellites)", g.lat, g.lon, g.sats);
  } else if (state != before) {
    ESP_LOGI(TAG, "GPS: %s (%u satellites)", state == GPS_ABSENT ? "no NEO-6M answering" : gps_state_names[state],
             g.sats);
  }
  return changed;
}

/* ------------------------------------------------------------------ */

static void publish_unit_status(uint8_t unit, const lora_unit_status_t *st, int16_t rssi, int8_t snr,
                                const char *extra) {
  char topic[CELLULAR_TOPIC_MAX];
  status_topic(topic, sizeof(topic), unit);
  char json[896];
  unit_status_to_json(json, sizeof(json), s_id->inst, s_id->group, unit, st, rssi, snr, extra);
  cellular_mqtt_publish_raw(topic, json, 1, true);
}

static void publish_own_status(void) {
  lora_unit_status_t st;
  unit_status_build(&st);
  char loc[64], extra[128];
  location_json(loc, sizeof(loc));
  taskENTER_CRITICAL(&s_loc_mux);
  gps_state_t state = s_gps_state;
  unsigned sats = s_gps_sats;
  taskEXIT_CRITICAL(&s_loc_mux);
  snprintf(extra, sizeof(extra), "\"gps\":\"%s\",\"gps_sats\":%u,%s", gps_state_names[state], sats, loc);
  publish_unit_status(0, &st, 0, 0, extra);
}

static void publish_hello(void) {
  char topic[CELLULAR_TOPIC_MAX];
  snprintf(topic, sizeof(topic), "%s/%u/%u/0/hello", CONFIG_APP_TOPIC_PREFIX, s_id->inst, s_id->group);
  char loc[64];
  location_json(loc, sizeof(loc));
  char json[384];
  snprintf(json, sizeof(json),
           "{\"inst\":%u,\"group\":%u,\"hwid\":\"%s\",\"imei\":\"%s\",\"fw\":\"%s\",\"leds\":%u,"
           "\"frames_version\":%lu,\"frames_crc\":\"%08lx\",%s,\"lora_freq_hz\":%lu}",
           s_id->inst, s_id->group, identity_hwid(), cellular_imei(), esp_app_get_description()->version,
           s_id->leds, (unsigned long)frame_partition_version(), (unsigned long)frame_partition_crc(), loc,
           (unsigned long)lora_link_frequency_hz());
  cellular_mqtt_publish_raw(topic, json, 1, true);
}

/**
 * @brief Master housekeeping: own status every APP_STATUS_PERIOD_MS, GPS
 *        check at boot and every APP_GPS_CHECK_PERIOD_MS, clock source flag.
 */
static void master_task(void *arg) {
  (void)arg;
  int64_t next_status = 0;
  int64_t next_gps = 0; /* boot check: right away, then every GPS_BOOT_RECHECK_MS until a fix */
  bool hello_owed = false;
  while (1) {
    lora_link_set_clock_is_utc(cellular_time_synced());
    int64_t now = esp_timer_get_time() / 1000;
    if (now >= next_gps) {
      hello_owed |= check_gps();
      double lat, lon;
      bool boot_window = now < CONFIG_APP_GPS_CHECK_PERIOD_MS;
      next_gps = now + (boot_window && !get_location(&lat, &lon) ? GPS_BOOT_RECHECK_MS : CONFIG_APP_GPS_CHECK_PERIOD_MS);
    }
    if (cellular_mqtt_ready()) {
      /* Without MQTT, the hello published on connect carries the location anyway. */
      if (hello_owed) publish_hello();
      hello_owed = false;
      if (now >= next_status) {
        publish_own_status();
        next_status = now + CONFIG_APP_STATUS_PERIOD_MS;
      }
    } else {
      hello_owed = false;
    }
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}

/* ------------------------------------------------------------------ */
/* SMS                                                                 */
/* ------------------------------------------------------------------ */

/**
 * @brief SMS commands (except NET/STA): forwarded to the manager to be
 *        numbered like any order when MQTT is up; otherwise numbered and
 *        applied locally, and the scene still reaches the slaves (§12.8).
 */
static bool on_sms_cmd(const char *cmd, const char *payload) {
  char full[48];
  snprintf(full, sizeof(full), "%s%s", cmd, payload);
  bool valid = is_io_cmd(full) ? io_payload_ok(full) : frame_mngr_cmd_validate(cmd, payload);
  if (!valid) return false;
  if (cellular_mqtt_ready()) {
    char json[96];
    snprintf(json, sizeof(json), "{\"cmds\":[\"%s\"],\"src\":\"sms\",\"from\":\"%s\"}", full, identity_label());
      if (cellular_mqtt_publish_raw(s_t_cmd_in, json, 1, false) == ESP_OK) return true;
  }
  const char *cmds[1] = { full };
  execute_order(frame_mngr_version() + 1, lora_link_clock_ms() + CONFIG_APP_LOCAL_ORDER_LEAD_MS, cmds, 1);
  return true;
}

/* ------------------------------------------------------------------ */
/* Event handlers                                                      */
/* ------------------------------------------------------------------ */

static void on_frame_mngr_error(const char *message) {
  unit_status_set_last_error(message);
  publish_log(message);
}

/** @brief Maintenance command for one unit of this group: STA (status), ROL (roll call), NET0/NET1 (unit 0 only). */
static void handle_maintenance(const char *topic, const char *payload) {
  /* topic = <p>/<inst>/<group>/<unit>/cmd */
  const char *end = strrchr(topic, '/');
  if (!end || end == topic) return;
  const char *start = end - 1;
  while (start > topic && *(start - 1) != '/') start--;
  int unit = atoi(start);
  if (unit < 0 || unit > IDENTITY_MAX_UNIT) return;
  if (strncmp(payload, "STA", 3) == 0) {
    if (unit == 0) publish_own_status();
    else lora_link_request_status((uint8_t)unit);
  } else if (strncmp(payload, "ROL", 3) == 0) {
    lora_link_request_rollcall();
    publish_own_status();
  } else if (unit == 0 && strncmp(payload, "NET", 3) == 0) {
    /* NET is about this master's own data connection (§3.8), so it's a
     * maintenance command for unit 0, not an installation-wide order. */
    if (!cellular_handle_net_cmd(payload + 3)) publish_log("Rejected NET payload (must be NET0 or NET1)");
  } else {
    char msg[96 + CELLULAR_TOPIC_MAX];
    snprintf(msg, sizeof(msg), "Rejected maintenance command '%.8s' for unit %d (display orders go to %s)",
             payload, unit, s_t_cmd);
    publish_log(msg);
  }
}

static void on_cellular_event(void *arg, esp_event_base_t base, int32_t id, void *event_data) {
  switch (id) {
    case CELLULAR_EVENT_READY: {
      frame_mngr_set_link_up();
      mark_app_valid();
          cellular_mqtt_publish_raw(s_t_online, "1", 1, true);
      publish_hello();
      publish_own_status();
      publish_log("Connected and ready for orders");
      lora_link_request_rollcall();
      break;
    }
    case CELLULAR_EVENT_LOST:
      frame_mngr_set_link_down();
      break;
    case CELLULAR_EVENT_MQTT_DATA: {
      const cellular_mqtt_data_t *msg = (const cellular_mqtt_data_t *)event_data;
      if (strcmp(msg->topic, s_t_scene) == 0) {
        handle_scene_json(msg->payload);
      } else if (msg->retained) {
        ESP_LOGI(TAG, "Ignoring retained message on %s", msg->topic); /* stale command */
      } else if (strcmp(msg->topic, s_t_cmd) == 0) {
        handle_order_json(msg->payload);
      } else {
        handle_maintenance(msg->topic, msg->payload);
      }
      break;
    }
    default:
      break;
  }
}

static void on_lora_event(void *arg, esp_event_base_t base, int32_t id, void *event_data) {
  switch (id) {
    case LORA_EVENT_LINK_UP:
      frame_mngr_set_link_up();
      mark_app_valid();
      break;
    case LORA_EVENT_SCENE:
      adopt_scene((const lora_scene_t *)event_data, false);
      break;
    case LORA_EVENT_STATUS: {
      const lora_status_event_t *ev = (const lora_status_event_t *)event_data;
      publish_unit_status(ev->unit, &ev->status, ev->rssi_dbm, ev->snr_db, NULL);
      break;
    }
    case LORA_EVENT_UNIT_OFFLINE: {
      uint8_t unit = *(const uint8_t *)event_data;
      char topic[CELLULAR_TOPIC_MAX], json[128];
      status_topic(topic, sizeof(topic), unit);
      unit_status_offline_json(json, sizeof(json), s_id->inst, s_id->group, unit);
          cellular_mqtt_publish_raw(topic, json, 1, true);
      char msg[64];
      snprintf(msg, sizeof(msg), "Unit %u stopped answering", unit);
      publish_log(msg);
      break;
    }
    default:
      break;
  }
}

/* ------------------------------------------------------------------ */
/* Boot                                                                */
/* ------------------------------------------------------------------ */

static void start_master(void) {
  aht10_sense_init(); /* masters only; before cellular, whose SMS reports read it. Retried if it doesn't answer */
  const char *p = CONFIG_APP_TOPIC_PREFIX;
  snprintf(s_t_cmd, sizeof(s_t_cmd), "%s/%u/cmd", p, s_id->inst);
  snprintf(s_t_cmd_in, sizeof(s_t_cmd_in), "%s/%u/cmd/in", p, s_id->inst);
  snprintf(s_t_scene, sizeof(s_t_scene), "%s/%u/scene", p, s_id->inst);
  snprintf(s_t_maint, sizeof(s_t_maint), "%s/%u/%u/+/cmd", p, s_id->inst, s_id->group);
  snprintf(s_t_log, sizeof(s_t_log), "%s/%u/log", p, s_id->inst);
  snprintf(s_t_online, sizeof(s_t_online), "%s/%u/%u/0/online", p, s_id->inst, s_id->group);

  cellular_config_t config = {
    .apn = CONFIG_CELLULAR_APN,
    .mqtt_uri = CONFIG_CELLULAR_MQTT_URI,
    .username = CONFIG_CELLULAR_MQTT_USERNAME,
    .password = CONFIG_CELLULAR_MQTT_PASSWORD,
    .persistent_session = true,
  };
  snprintf(config.client_id, sizeof(config.client_id), "columna-%u-%u-%u", s_id->inst, s_id->group, s_id->unit);
  strlcpy(config.device_label, identity_label(), sizeof(config.device_label));
  strlcpy(config.sub_topics[0], s_t_cmd, CELLULAR_TOPIC_MAX);
  strlcpy(config.sub_topics[1], s_t_scene, CELLULAR_TOPIC_MAX);
  strlcpy(config.sub_topics[2], s_t_maint, CELLULAR_TOPIC_MAX);
  strlcpy(config.pub_topic, s_t_log, sizeof(config.pub_topic));
  strlcpy(config.lwt_topic, s_t_online, sizeof(config.lwt_topic));

  esp_err_t err = lora_link_init(LORA_ROLE_MASTER, s_id->inst, s_id->group, 0, scene_provider, NULL);
  if (err != ESP_OK) ESP_LOGE(TAG, "LoRa link not started (%s): slaves won't follow", esp_err_to_name(err));

  cellular_set_sms_cmd_handler(on_sms_cmd);
  esp_event_handler_register(CELLULAR_EVENT, ESP_EVENT_ANY_ID, on_cellular_event, NULL);
  cellular_init(&config);
  gps_init(); /* optional: without a NEO-6M the location stays null */
  xTaskCreate(master_task, "master_task", 4096, NULL, 4, NULL);
}

static void start_slave(void) {
  esp_err_t err = lora_link_init(LORA_ROLE_SLAVE, s_id->inst, s_id->group, s_id->unit, NULL, unit_status_build);
  if (err != ESP_OK) ESP_LOGE(TAG, "LoRa link not started (%s): this slave can't follow its master", esp_err_to_name(err));
}

void app_main(void)
{
  esp_event_loop_create_default(); /* slaves have no cellular to create it */
  identity_init(); /* first: everything below depends on who this unit is */
  rgb_strip_set_physical_led_count(identity_led_count());

  luminaria_input_init(); /* before frame_mngr/led_indicator, both gate their output on it */
  frame_mngr_init();
  frame_mngr_set_error_callback(on_frame_mngr_error);
  power_sense_init();
  temp_sense_init(power_sense_get_adc_handle()); /* shares power_sense's ADC1 unit */
  led_indicator_init();
  sx127x_init();
  self_test_register();

  if (!identity_provisioned()) {
    ESP_LOGW(TAG, "Unprovisioned: running standalone. Set the identity with 'id set' on the serial console.");
    mark_app_valid();
    return;
  }

  s_id = identity_get();
  s_io_lock = xSemaphoreCreateMutex();
  frame_mngr_set_seed(s_id->inst);
  frame_mngr_set_clock(lora_link_clock_ms);
  frame_mngr_set_state_callback(on_state);
  esp_event_handler_register(LORA_EVENT, ESP_EVENT_ANY_ID, on_lora_event, NULL);

  const esp_timer_create_args_t io_timer_args = { .callback = io_timer_cb, .name = "io_sched" };
  esp_timer_handle_t io_timer;
  if (esp_timer_create(&io_timer_args, &io_timer) == ESP_OK) esp_timer_start_periodic(io_timer, 100 * 1000);

  if (is_master()) start_master();
  else start_slave();
}

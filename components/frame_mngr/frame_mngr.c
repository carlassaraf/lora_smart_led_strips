/**
 * @file frame_mngr.c
 * @brief See frame_mngr.h and docs/ARCHITECTURE.md §12.8/§12.10.
 *
 * Two kinds of state live here:
 * - The **display state** (frame_state_t): replicated, deterministic, a pure
 *   function of the orders applied. Protected by s_lock because orders
 *   arrive from other tasks (MQTT handler, LoRa task) while the render task
 *   reads it.
 * - The **indicator overlay**: local to this unit (yellow blink until the
 *   link first comes up, 60 s fallback), only touched by the render task.
 *
 * Determinism rules (§12.8): no esp_random(); every command is evaluated at
 * its order's apply time, not when it arrived; the CLR snapshot is part of
 * the replicated state.
 */

#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "frame_mngr.h"
#include "rgb_strip.h"
#include "luminaria_input.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

static const char *TAG = "frame_mngr";

_Static_assert(FRAME_PARTITION_FRAME_SIZE == RGB_STRIP_BYTES_PER_STRIP,
               "frame_partition frame size must match the rgb_strip logical buffer size");
_Static_assert(sizeof(frame_scene_t) == 49, "frame_scene_t is a wire format: keep it at 49 bytes");
_Static_assert(sizeof(frame_state_t) == 103, "frame_state_t is a wire format: keep it at 103 bytes");

/** @name Defaults / timing
 * @{ */
#define INDICATOR_BLINK_MS         200U
#define LOOP_ROTATE_MS             100U
#define LOOP_SWITCH_MS             120000U
#define LOOP_EXCLUDE_FRAME         21U
#define LOOP_DEFAULT_BRIGHTNESS    70U
#define BOOT_FRAME                 3U
#define DISCONNECTED_FALLBACK_MS   60000U
#define RENDER_TICK_MS             100U
#define CMD_MAX_INTERVAL_MS        3600000U
#define RGB_COLOR_MAX              0xFFFFFFU
#define PINGPONG_BALL_SIZE         1U
#define PINGPONG_DEFAULT_STEP_MS   100U
#define FILL_DEFAULT_STEP_MS       200U
#define STRIPCOLOR_DEFAULT_STEP_MS 1000U
#define PENDING_MAX                4
/** @} */

#define N_LEDS ((int64_t)RGB_STRIP_LED_COUNT)

/** @brief Values that move with time, evaluated from a scene at one instant. */
typedef struct {
  uint16_t frame;
  uint16_t rotate_offset;
  uint16_t pingpong_pos;
  int8_t   pingpong_dir;
  uint16_t fill_pos;
  uint8_t  stripcolor_offset;
  bool     blink_on;
} dyn_t;

typedef struct {
  frame_state_t state;
  int64_t at_ms;
} pending_t;

static SemaphoreHandle_t s_lock;
static frame_state_t s_state;      /**< What's showing (guarded by s_lock) */
static int64_t s_state_at;         /**< When s_state took effect */
static pending_t s_pending[PENDING_MAX]; /**< Computed states waiting for their apply time, oldest first */
static int s_pending_n;

static frame_mngr_clock_fn_t s_clock;
static uint32_t s_seed;
static frame_mngr_error_cb_t s_error_cb;
static frame_mngr_state_cb_t s_state_cb;

/* Local overlay (render task only, except the queue). */
static QueueHandle_t s_link_queue;     /**< bool: true = up, false = down */
static bool s_indicator = true;
static int64_t s_indicator_raised_us;
static bool s_ever_linked_up;
static bool s_strip_fault_reported;

/* Render buffers (render task only). */
static uint8_t s_frame_data[FRAME_PARTITION_FRAME_SIZE];
static uint16_t s_loaded_frame;
static uint8_t s_render_buf[RGB_STRIP_BYTES_PER_STRIP];
static uint8_t s_stripcolor_buf[RGB_STRIP_COUNT][RGB_STRIP_BYTES_PER_STRIP];

static int64_t default_clock(void) { return esp_timer_get_time() / 1000; }
static int64_t now_ms(void) { return s_clock ? s_clock() : default_clock(); }

/* ------------------------------------------------------------------ */
/* Error reporting: collected while the lock is held, sent after.      */
/* ------------------------------------------------------------------ */

#define MAX_ERRORS 4
typedef struct {
  char msg[MAX_ERRORS][128];
  int n;
} errors_t;

static void add_error(errors_t *e, const char *fmt, ...) {
  if (!e || e->n >= MAX_ERRORS) return;
  va_list args;
  va_start(args, fmt);
  vsnprintf(e->msg[e->n], sizeof(e->msg[0]), fmt, args);
  va_end(args);
  e->n++;
}

static void flush_errors(const errors_t *e) {
  for (int i = 0; i < e->n; ++i) {
    ESP_LOGW(TAG, "%s", e->msg[i]);
    if (s_error_cb) s_error_cb(e->msg[i]);
  }
}

static void report_error_now(const char *fmt, ...) {
  char buf[128];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  ESP_LOGW(TAG, "%s", buf);
  if (s_error_cb) s_error_cb(buf);
}

/* ------------------------------------------------------------------ */
/* Payload parsing (unchanged rules, §3.5)                             */
/* ------------------------------------------------------------------ */

static bool parse_int_payload_base(const char *payload, long min, long max, int base, int *out) {
  if (!payload || *payload == '\0') return false;
  char *endptr = NULL;
  errno = 0;
  long val = strtol(payload, &endptr, base);
  if (endptr == payload || *endptr != '\0' || errno == ERANGE) return false;
  if (val < min || val > max) return false;
  *out = (int)val;
  return true;
}

static bool parse_int_payload(const char *payload, long min, long max, int *out) {
  return parse_int_payload_base(payload, min, max, 10, out);
}

static bool parse_stripcolor_payload(const char *payload, uint32_t out[RGB_STRIP_COUNT]) {
  if (!payload || strlen(payload) != RGB_STRIP_COUNT * 6) return false;
  for (int i = 0; i < RGB_STRIP_COUNT; ++i) {
    char chunk[7];
    memcpy(chunk, payload + i * 6, 6);
    chunk[6] = '\0';
    int val;
    if (!parse_int_payload_base(chunk, 0, RGB_COLOR_MAX, 16, &val)) return false;
    out[i] = (uint32_t)val;
  }
  return true;
}

bool frame_mngr_cmd_validate(const char *cmd, const char *payload) {
  int val;
  if (!cmd) return false;
  if (strcmp(cmd, "FRM") == 0) return parse_int_payload(payload, 1, frame_partition_frame_count(), &val);
  if (strcmp(cmd, "BRI") == 0) return parse_int_payload(payload, 0, 100, &val);
  if (strcmp(cmd, "BLK") == 0) return parse_int_payload(payload, 0, CMD_MAX_INTERVAL_MS, &val);
  if (strcmp(cmd, "ROT") == 0) return parse_int_payload(payload, 0, CMD_MAX_INTERVAL_MS, &val);
  if (strcmp(cmd, "INV") == 0) return true;
  if (strcmp(cmd, "AUT") == 0) return true;
  if (strcmp(cmd, "CLR") == 0) return true;
  if (strcmp(cmd, "PPG") == 0) return parse_int_payload(payload, 0, 1, &val);
  if (strcmp(cmd, "PPC") == 0) return parse_int_payload_base(payload, 0, RGB_COLOR_MAX, 16, &val);
  if (strcmp(cmd, "PPK") == 0) return parse_int_payload_base(payload, 0, RGB_COLOR_MAX, 16, &val);
  if (strcmp(cmd, "SCR") == 0) return parse_int_payload(payload, 0, 1, &val);
  if (strcmp(cmd, "SCL") == 0) { uint32_t tmp[RGB_STRIP_COUNT]; return parse_stripcolor_payload(payload, tmp); }
  if (strcmp(cmd, "FIL") == 0) return parse_int_payload(payload, 0, 1, &val);
  return false; /* unknown, or internal-only (CON/DIS) */
}

/* ------------------------------------------------------------------ */
/* Time evaluation: everything below is a pure function                 */
/* ------------------------------------------------------------------ */

static int64_t steps(int64_t t, int64_t t0, uint32_t interval_ms) {
  if (interval_ms == 0 || t <= t0) return 0;
  return (t - t0) / interval_ms;
}

static int64_t wrap(int64_t x, int64_t m) {
  int64_t r = x % m;
  return r < 0 ? r + m : r;
}

/** @brief Deterministic 64-bit mix (splitmix64 finalizer). */
static uint64_t mix64(uint64_t x) {
  x += 0x9E3779B97F4A7C15ULL;
  x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
  x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
  return x ^ (x >> 31);
}

/** @brief The loop's "random" frame for slot k: the same on every unit of
 *         the installation (seed) for the same order (version). */
static uint16_t loop_pick(uint32_t version, int64_t k, uint16_t fallback) {
  uint16_t cap = frame_partition_frame_count();
  if (cap == 0) return fallback;
  if (cap == 1) return 1;
  uint64_t h = mix64(((uint64_t)s_seed << 32) ^ version ^ mix64((uint64_t)k));
  uint16_t f = (uint16_t)(h % cap) + 1;
  if (f == LOOP_EXCLUDE_FRAME) f = (uint16_t)(f % cap) + 1;
  return f;
}

static uint32_t interval_or(uint32_t v, uint32_t dflt) { return v > 0 ? v : dflt; }

static void eval(const frame_state_t *st, int64_t t, dyn_t *d) {
  const frame_scene_t *s = &st->cur;

  d->frame = s->frame_num;
  if (s->flags & FRAME_SCENE_LOOP) {
    int64_t k = steps(t, s->t0_ms, LOOP_SWITCH_MS);
    if (k > 0) d->frame = loop_pick(st->version, k, s->frame_num);
  }

  d->blink_on = s->blink_ms == 0 || (steps(t, s->t0_ms, s->blink_ms) % 2) == 0;

  d->rotate_offset = s->rotate_offset0;
  d->pingpong_pos = s->pingpong_pos0;
  d->pingpong_dir = s->pingpong_dir0 >= 0 ? 1 : -1;
  d->fill_pos = s->fill_pos0;
  d->stripcolor_offset = s->stripcolor_offset0;

  if (s->flags & FRAME_SCENE_PINGPONG) {
    int64_t max = N_LEDS - PINGPONG_BALL_SIZE;
    if (max > 0) {
      int64_t period = 2 * max;
      int64_t idx0 = d->pingpong_dir > 0 ? s->pingpong_pos0 : wrap(2 * max - s->pingpong_pos0, period);
      int64_t idx = wrap(idx0 + steps(t, s->t0_ms, interval_or(s->rotate_ms, PINGPONG_DEFAULT_STEP_MS)), period);
      d->pingpong_pos = (uint16_t)(idx <= max ? idx : 2 * max - idx);
      d->pingpong_dir = idx < max ? 1 : -1;
    }
  } else if (s->flags & FRAME_SCENE_STRIPCOLOR) {
    int64_t n = steps(t, s->t0_ms, interval_or(s->rotate_ms, STRIPCOLOR_DEFAULT_STEP_MS));
    d->stripcolor_offset = (uint8_t)wrap(s->stripcolor_offset0 + n, RGB_STRIP_COUNT);
  } else if (s->flags & FRAME_SCENE_FILL) {
    int64_t n = steps(t, s->t0_ms, interval_or(s->rotate_ms, FILL_DEFAULT_STEP_MS));
    d->fill_pos = (uint16_t)wrap(s->fill_pos0 + n, N_LEDS + 1);
  } else if (s->rotate_ms > 0) {
    int64_t n = steps(t, s->t0_ms, s->rotate_ms);
    d->rotate_offset = (uint16_t)wrap(s->rotate_offset0 + (int64_t)s->rotate_dir * n, N_LEDS);
  }
}

/** @brief Re-anchor a state at time @p at, keeping everything where it is
 *         at that instant. Every command starts from this. */
static void rebase(frame_state_t *st, int64_t at) {
  dyn_t d;
  eval(st, at, &d);
  frame_scene_t *s = &st->cur;
  s->frame_num = d.frame;
  s->rotate_offset0 = d.rotate_offset;
  s->pingpong_pos0 = d.pingpong_pos;
  s->pingpong_dir0 = d.pingpong_dir;
  s->fill_pos0 = d.fill_pos;
  s->stripcolor_offset0 = d.stripcolor_offset;
  s->t0_ms = at;
}

static void default_state(frame_state_t *st) {
  memset(st, 0, sizeof(*st));
  frame_scene_t *s = &st->cur;
  /* Version 0: BOOT_FRAME with the loop off (as if FRM3 had been sent;
   * rotation stays on), anchored at clock 0, so every unit of an
   * installation shows the same thing before any order. AUT starts the loop. */
  s->t0_ms = 0;
  s->frame_num = BOOT_FRAME;
  s->brightness = LOOP_DEFAULT_BRIGHTNESS;
  s->rotate_ms = LOOP_ROTATE_MS;
  s->rotate_dir = 1;
  s->pingpong_dir0 = 1;
  s->flags = 0;
  s->ball_color = 0xFFFFFFU;
  s->bg_color = 0x000000U;
  s->stripcolor[0] = 0xFF0000U;
  s->stripcolor[1] = 0x00FF00U;
  s->stripcolor[2] = 0x0000FFU;
}

/* ------------------------------------------------------------------ */
/* Command handlers: pure functions of (state, payload)                */
/* ------------------------------------------------------------------ */

static void snapshot(frame_state_t *st) {
  st->prev = st->cur;
  st->prev_valid = 1;
}

static void apply_cmd(frame_state_t *st, const char *cmd, const char *payload, errors_t *err) {
  frame_scene_t *s = &st->cur;
  int val;
  if (!frame_mngr_cmd_validate(cmd, payload)) {
    add_error(err, "Rejected '%s' with payload '%s': unknown command or invalid payload",
              cmd, payload ? payload : "");
    return;
  }
  if (strcmp(cmd, "FRM") == 0) {
    parse_int_payload(payload, 1, frame_partition_frame_count(), &val);
    snapshot(st);
    s->frame_num = (uint16_t)val;
    s->rotate_offset0 = 0;
    s->flags &= (uint8_t)~FRAME_SCENE_LOOP;
  } else if (strcmp(cmd, "BRI") == 0) {
    parse_int_payload(payload, 0, 100, &val);
    s->brightness = (uint8_t)val;
    s->flags &= (uint8_t)~FRAME_SCENE_LOOP;
  } else if (strcmp(cmd, "BLK") == 0) {
    parse_int_payload(payload, 0, CMD_MAX_INTERVAL_MS, &val);
    s->blink_ms = (uint32_t)val;
    s->flags &= (uint8_t)~FRAME_SCENE_LOOP;
  } else if (strcmp(cmd, "ROT") == 0) {
    parse_int_payload(payload, 0, CMD_MAX_INTERVAL_MS, &val);
    s->rotate_ms = (uint32_t)val;
    s->rotate_offset0 = 0;
    s->flags &= (uint8_t)~FRAME_SCENE_LOOP;
  } else if (strcmp(cmd, "INV") == 0) {
    s->rotate_dir = (int8_t)(s->rotate_dir >= 0 ? -1 : 1);
    s->flags &= (uint8_t)~FRAME_SCENE_LOOP;
  } else if (strcmp(cmd, "AUT") == 0) {
    /* Resume the loop from what's showing now; next switch a full interval later (t0 = now). */
    s->flags = FRAME_SCENE_LOOP;
  } else if (strcmp(cmd, "CLR") == 0) {
    if (!st->prev_valid) {
      add_error(err, "Rejected CLR: no previous scenario to restore");
      return;
    }
    int64_t t0 = s->t0_ms;
    *s = st->prev;
    s->t0_ms = t0; /* restart its animations from the saved positions */
    st->prev_valid = 0;
  } else if (strcmp(cmd, "PPG") == 0) {
    parse_int_payload(payload, 0, 1, &val);
    snapshot(st);
    if (val) {
      s->flags = FRAME_SCENE_PINGPONG;
      s->pingpong_pos0 = 0;
      s->pingpong_dir0 = 1;
    } else {
      s->flags &= (uint8_t)~FRAME_SCENE_PINGPONG;
    }
  } else if (strcmp(cmd, "PPC") == 0) {
    parse_int_payload_base(payload, 0, RGB_COLOR_MAX, 16, &val);
    s->ball_color = (uint32_t)val;
  } else if (strcmp(cmd, "PPK") == 0) {
    parse_int_payload_base(payload, 0, RGB_COLOR_MAX, 16, &val);
    s->bg_color = (uint32_t)val;
  } else if (strcmp(cmd, "SCR") == 0) {
    parse_int_payload(payload, 0, 1, &val);
    if (val) {
      s->flags = FRAME_SCENE_STRIPCOLOR;
      s->stripcolor_offset0 = 0;
    } else {
      s->flags &= (uint8_t)~FRAME_SCENE_STRIPCOLOR;
    }
  } else if (strcmp(cmd, "SCL") == 0) {
    uint32_t colors[RGB_STRIP_COUNT];
    parse_stripcolor_payload(payload, colors);
    memcpy(s->stripcolor, colors, sizeof(colors)); /* packed field: no direct pointer */
  } else if (strcmp(cmd, "FIL") == 0) {
    parse_int_payload(payload, 0, 1, &val);
    snapshot(st);
    if (val) {
      s->flags = FRAME_SCENE_FILL;
      s->fill_pos0 = 0;
    } else {
      s->flags &= (uint8_t)~FRAME_SCENE_FILL;
    }
  }
}

/* ------------------------------------------------------------------ */
/* State queue (call with s_lock held)                                  */
/* ------------------------------------------------------------------ */

static const pending_t *latest_locked(pending_t *tmp) {
  if (s_pending_n > 0) return &s_pending[s_pending_n - 1];
  tmp->state = s_state;
  tmp->at_ms = s_state_at;
  return tmp;
}

static void push_locked(const frame_state_t *st, int64_t at) {
  if (s_pending_n == PENDING_MAX) {
    /* Full: the oldest takes effect right away. */
    s_state = s_pending[0].state;
    s_state_at = s_pending[0].at_ms;
    memmove(&s_pending[0], &s_pending[1], sizeof(pending_t) * (PENDING_MAX - 1));
    s_pending_n--;
  }
  s_pending[s_pending_n].state = *st;
  s_pending[s_pending_n].at_ms = at;
  s_pending_n++;
}

/** @brief Move every pending state whose time has come into s_state. */
static void promote_locked(int64_t now) {
  while (s_pending_n > 0 && s_pending[0].at_ms <= now) {
    s_state = s_pending[0].state;
    s_state_at = s_pending[0].at_ms;
    memmove(&s_pending[0], &s_pending[1], sizeof(pending_t) * (PENDING_MAX - 1));
    s_pending_n--;
  }
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

void frame_mngr_apply_order(uint32_t version, int64_t at_ms, const char *const cmds[], size_t n_cmds) {
  errors_t err = {0};
  frame_state_t st;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  pending_t tmp;
  const pending_t *base = latest_locked(&tmp);
  st = base->state;
  if (at_ms < base->at_ms) at_ms = base->at_ms; /* never before the state it builds on */
  rebase(&st, at_ms);
  for (size_t i = 0; i < n_cmds; ++i) {
    const char *c = cmds[i];
    if (!c || strlen(c) < 3) {
      add_error(&err, "Rejected empty/short command in order %lu", (unsigned long)version);
      continue;
    }
    char cmd[4] = { c[0], c[1], c[2], '\0' };
    apply_cmd(&st, cmd, c + 3, &err);
  }
  st.version = version;
  push_locked(&st, at_ms);
  xSemaphoreGive(s_lock);

  flush_errors(&err);
  ESP_LOGI(TAG, "Order v%lu (%u cmds) takes effect at %lld", (unsigned long)version, (unsigned)n_cmds, (long long)at_ms);
  if (s_state_cb) s_state_cb(&st, at_ms);
}

bool frame_mngr_cmd_dispatch(const char *cmd, const char *payload) {
  if (!frame_mngr_cmd_validate(cmd, payload)) {
    report_error_now("Rejected '%s' with payload '%s': unknown command or invalid payload",
                     cmd ? cmd : "", payload ? payload : "");
    return false;
  }
  char full[48];
  snprintf(full, sizeof(full), "%s%s", cmd, payload ? payload : "");
  const char *cmds[1] = { full };
  frame_mngr_apply_order(frame_mngr_version() + 1, now_ms(), cmds, 1);
  return true;
}

bool frame_mngr_adopt_state(const frame_state_t *state, int64_t at_ms, bool notify) {
  if (!state) return false;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  pending_t tmp;
  const pending_t *base = latest_locked(&tmp);
  bool newer = state->version > base->state.version;
  if (newer) push_locked(state, at_ms);
  xSemaphoreGive(s_lock);
  if (newer) {
    ESP_LOGI(TAG, "Adopted state v%lu (effective %lld)", (unsigned long)state->version, (long long)at_ms);
    if (notify && s_state_cb) s_state_cb(state, at_ms);
  }
  return newer;
}

void frame_mngr_get_latest(frame_state_t *out, int64_t *at_ms) {
  xSemaphoreTake(s_lock, portMAX_DELAY);
  pending_t tmp;
  const pending_t *p = latest_locked(&tmp);
  if (out) *out = p->state;
  if (at_ms) *at_ms = p->at_ms;
  xSemaphoreGive(s_lock);
}

uint32_t frame_mngr_version(void) {
  frame_state_t st;
  frame_mngr_get_latest(&st, NULL);
  return st.version;
}

void frame_mngr_get_status(frame_mngr_status_t *out) {
  if (!out) return;
  frame_state_t st;
  int64_t t = now_ms();
  xSemaphoreTake(s_lock, portMAX_DELAY);
  promote_locked(t);
  st = s_state;
  xSemaphoreGive(s_lock);
  dyn_t d;
  eval(&st, t, &d);
  const frame_scene_t *s = &st.cur;
  out->frame_num = d.frame;
  out->brightness = s->brightness;
  out->blink_ms = s->blink_ms;
  out->rotate_ms = s->rotate_ms;
  out->rotate_reversed = s->rotate_dir < 0;
  out->loop_enabled = (s->flags & FRAME_SCENE_LOOP) != 0;
  out->pingpong_enabled = (s->flags & FRAME_SCENE_PINGPONG) != 0;
  out->pingpong_ball_color = s->ball_color;
  out->pingpong_bg_color = s->bg_color;
  out->stripcolor_enabled = (s->flags & FRAME_SCENE_STRIPCOLOR) != 0;
  memcpy(out->stripcolor, s->stripcolor, sizeof(out->stripcolor));
  out->fill_enabled = (s->flags & FRAME_SCENE_FILL) != 0;
  out->version = st.version;
}

void frame_mngr_set_clock(frame_mngr_clock_fn_t fn) { s_clock = fn; }
void frame_mngr_set_seed(uint32_t seed) { s_seed = seed; }
void frame_mngr_set_error_callback(frame_mngr_error_cb_t cb) { s_error_cb = cb; }
void frame_mngr_set_state_callback(frame_mngr_state_cb_t cb) { s_state_cb = cb; }

void frame_mngr_set_link_up(void) {
  bool up = true;
  if (s_link_queue) xQueueSend(s_link_queue, &up, 0);
}

void frame_mngr_set_link_down(void) {
  bool up = false;
  if (s_link_queue) xQueueSend(s_link_queue, &up, 0);
}

/* ------------------------------------------------------------------ */
/* Rendering                                                           */
/* ------------------------------------------------------------------ */

static void fill_solid(uint8_t *buf, uint8_t r, uint8_t g, uint8_t b) {
  for (size_t i = 0; i < RGB_STRIP_LED_COUNT; ++i) {
    buf[i * 3 + 0] = b;
    buf[i * 3 + 1] = r;
    buf[i * 3 + 2] = g;
  }
}

static uint8_t scale(uint8_t c, uint32_t brightness) { return (uint8_t)((c * brightness) / 100); }

static void fill_pingpong(uint8_t *buf, const frame_scene_t *s, const dyn_t *d, uint32_t bri) {
  for (size_t i = 0; i < RGB_STRIP_LED_COUNT; ++i) {
    bool ball = i >= d->pingpong_pos && i < (size_t)d->pingpong_pos + PINGPONG_BALL_SIZE;
    uint32_t c = ball ? s->ball_color : s->bg_color;
    buf[i * 3 + 0] = scale((uint8_t)c, bri);
    buf[i * 3 + 1] = scale((uint8_t)(c >> 16), bri);
    buf[i * 3 + 2] = scale((uint8_t)(c >> 8), bri);
  }
}

static void fill_progressive(uint8_t *buf, const frame_scene_t *s, const dyn_t *d, uint32_t bri) {
  memset(buf, 0, RGB_STRIP_BYTES_PER_STRIP);
  size_t start = s->rotate_dir >= 0 ? 0 : (RGB_STRIP_LED_COUNT - d->fill_pos);
  for (size_t i = 0; i < d->fill_pos; ++i) {
    size_t idx = start + i;
    buf[idx * 3 + 0] = scale((uint8_t)s->ball_color, bri);
    buf[idx * 3 + 1] = scale((uint8_t)(s->ball_color >> 16), bri);
    buf[idx * 3 + 2] = scale((uint8_t)(s->ball_color >> 8), bri);
  }
}

static void report_strip_result(esp_err_t err) {
  if (err != ESP_OK) {
    if (!s_strip_fault_reported) {
      s_strip_fault_reported = true;
      report_error_now("rgb_strip_show failed: %s", esp_err_to_name(err));
    }
  } else {
    s_strip_fault_reported = false;
  }
}

static void update_overlay(void) {
  bool up;
  while (xQueueReceive(s_link_queue, &up, 0) == pdTRUE) {
    if (up) {
      s_indicator = false;
      s_ever_linked_up = true;
    } else if (!s_ever_linked_up) {
      s_indicator = true;
      s_indicator_raised_us = esp_timer_get_time();
    }
  }
  if (s_indicator && esp_timer_get_time() - s_indicator_raised_us >= (int64_t)DISCONNECTED_FALLBACK_MS * 1000) {
    s_indicator = false; /* stop waiting: show the scene anyway */
  }
}

static void render_tick(int64_t t) {
  update_overlay();

  frame_state_t st;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  promote_locked(t);
  st = s_state;
  xSemaphoreGive(s_lock);

  dyn_t d;
  eval(&st, t, &d);
  const frame_scene_t *s = &st.cur;
  uint32_t bri = s->brightness > 100 ? 100 : s->brightness;
  bool strips_enabled = luminaria_input_enabled();

  if (d.frame != s_loaded_frame) {
    if (frame_partition_read(d.frame, s_frame_data, sizeof(s_frame_data)) == ESP_OK) {
      s_loaded_frame = d.frame;
    } else {
      memset(s_frame_data, 0, sizeof(s_frame_data));
      s_loaded_frame = d.frame; /* don't retry every tick */
      report_error_now("Failed to read frame %u from partition", (unsigned)d.frame);
    }
  }

  if (s_indicator) {
    bool on = ((esp_timer_get_time() / 1000) / INDICATOR_BLINK_MS) % 2 == 0;
    if (on) fill_solid(s_render_buf, 255, 255, 0);
    else memset(s_render_buf, 0, sizeof(s_render_buf));
  } else if (!d.blink_on) {
    memset(s_render_buf, 0, sizeof(s_render_buf));
  } else if (s->flags & FRAME_SCENE_STRIPCOLOR) {
    const uint8_t *channels[RGB_STRIP_COUNT];
    for (int i = 0; i < RGB_STRIP_COUNT; ++i) {
      uint32_t c = s->stripcolor[(i + d.stripcolor_offset) % RGB_STRIP_COUNT];
      if (strips_enabled) {
        fill_solid(s_stripcolor_buf[i], scale((uint8_t)(c >> 16), bri), scale((uint8_t)(c >> 8), bri), scale((uint8_t)c, bri));
      } else {
        memset(s_stripcolor_buf[i], 0, sizeof(s_stripcolor_buf[i]));
      }
      channels[i] = s_stripcolor_buf[i];
    }
    report_strip_result(rgb_strip_show_channels(channels, RGB_STRIP_BYTES_PER_STRIP));
    return;
  } else if (s->flags & FRAME_SCENE_PINGPONG) {
    fill_pingpong(s_render_buf, s, &d, bri);
  } else if (s->flags & FRAME_SCENE_FILL) {
    fill_progressive(s_render_buf, s, &d, bri);
  } else {
    for (size_t i = 0; i < RGB_STRIP_LED_COUNT; ++i) {
      size_t src = (i + d.rotate_offset) % RGB_STRIP_LED_COUNT;
      for (int c = 0; c < 3; ++c) {
        s_render_buf[i * 3 + c] = scale(s_frame_data[src * 3 + c], bri);
      }
    }
  }

  if (!strips_enabled) memset(s_render_buf, 0, sizeof(s_render_buf));
  report_strip_result(rgb_strip_show(s_render_buf, sizeof(s_render_buf)));
}

static void frame_mngr_task(void *arg) {
  (void)arg;
  s_indicator = true;
  s_indicator_raised_us = esp_timer_get_time();
  while (1) {
    int64_t t = now_ms();
    render_tick(t);
    /* Sleep until the next RENDER_TICK_MS boundary of the installation
     * clock, so every unit samples the same instants (§12.10). */
    int64_t next = (t / RENDER_TICK_MS + 1) * RENDER_TICK_MS;
    int64_t wait = next - now_ms();
    if (wait < 1) wait = 1;
    if (wait > RENDER_TICK_MS) wait = RENDER_TICK_MS;
    TickType_t ticks = pdMS_TO_TICKS((uint32_t)wait);
    vTaskDelay(ticks > 0 ? ticks : 1);
  }
}

void frame_mngr_init(void) {
  frame_partition_init();
  rgb_strip_init();
  s_lock = xSemaphoreCreateMutex();
  s_link_queue = xQueueCreate(8, sizeof(bool));
  default_state(&s_state);
  s_state_at = 0;
  xTaskCreate(frame_mngr_task, "frame_mngr_task", 4096, NULL, 5, NULL);
}

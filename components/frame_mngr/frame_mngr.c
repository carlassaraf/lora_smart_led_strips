#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "frame_mngr.h"
#include "rgb_strip.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

static const char *TAG = "frame_mngr";

_Static_assert(FRAME_PARTITION_FRAME_SIZE == RGB_STRIP_BYTES_PER_STRIP,
               "frame_partition frame size must match the rgb_strip pixel buffer size");

/** @name Loop / indicator defaults / timing
 * @{
 */
#define INDICATOR_BLINK_MS        200U    /**< Disconnected-indicator overlay: yellow, blinking every 200ms. */
#define LOOP_ROTATE_MS            100U    /**< Rotation speed applied whenever the loop (re)starts. */
#define LOOP_SWITCH_MS            60000U  /**< How often the loop picks a new random frame. */
#define LOOP_EXCLUDE_FRAME        21U     /**< Never picked by the loop. */
#define LOOP_DEFAULT_BRIGHTNESS   70U     /**< Brightness applied whenever the loop (re)starts. */
#define CONNECT_FIRST_FRAME       3U      /**< First frame shown whenever recovering from a visible disconnect. */
#define DISCONNECTED_FALLBACK_MS  60000U  /**< How long the indicator can stay raised before giving up on waiting and looping (from CONNECT_FIRST_FRAME) anyway. */
#define RENDER_TICK_MS            100U    /**< Cadence of the render/timer step below. */
#define CMD_MAX_INTERVAL_MS       3600000U /**< Sanity ceiling for BLK/ROT payloads (1h) -- not a technical limit, just a bound against garbage/absurd values. */
/** @} */

// Current frame structure -- base pattern + blink/brightness/rotation settings.
// Only ever touched from frame_mngr_task, so it needs no lock.
static frame_t s_current_frame = {0};
// Dispatch command queue
static QueueHandle_t s_cmd_queue = NULL;

/** Background random-frame loop: enabled by default, paused by any FRM/BRI/BLK/ROT
 *  command, resumed by "AUT" or a reboot. Runs regardless of link connectivity. */
static bool          s_loop_enabled      = true;
static int64_t       s_frame_switch_us   = 0; /**< Last loop frame switch. */

// s_current_frame's own blink/rotate phase -- driven by BLK/ROT commands, or by
// the loop's defaults whenever it (re)starts. Kept ticking even while the
// disconnected-indicator overlay below is what's actually being shown.
static int64_t       s_blink_toggle_us  = 0;
static bool          s_blink_on         = true;
static int64_t       s_rotate_tick_us   = 0;
static uint16_t      s_rotate_offset    = 0; /**< In LEDs, 0..RGB_STRIP_LED_COUNT-1. */
static int8_t        s_rotate_dir       = 1; /**< +1 or -1; flipped by "INV". */

/** Disconnected-indicator overlay: a pure render-time substitution (solid yellow
 *  blink) that replaces whatever s_current_frame/loop/pause state would otherwise
 *  show, without touching any of it -- so lifting the overlay reveals exactly
 *  what was already running underneath. Set by DIS, cleared by CON. */
static bool          s_link_lost_indicator = true;
static bool          s_indicator_blink_on    = true;
static int64_t       s_indicator_toggle_us   = 0;
static int64_t       s_indicator_raised_us   = 0; /**< When the overlay was last raised -- drives DISCONNECTED_FALLBACK_MS. */
/** True once the link has come up at least once since boot -- gates whether
 *  a later DIS raises the indicator overlay at all (see handle_link_down_cmd()). */
static bool          s_ever_linked_up        = false;

static uint8_t       s_render_buf[RGB_STRIP_BYTES_PER_STRIP];

/** Optional sink for command-rejection diagnostics; see frame_mngr_set_error_callback(). */
static frame_mngr_error_cb_t s_error_cb = NULL;

/** Edge-triggers the rgb_strip_show() failure report in render_tick() below --
 *  it's called every RENDER_TICK_MS (100ms), so reporting every single
 *  repeated failure while a fault persists would flood the log topic; only
 *  the onset of a run of failures is actually new information. */
static bool s_strip_fault_reported = false;

// Frame manager task prototype
static void frame_mngr_task(void *arg);
// Dispatch command handlers
static void handle_frame_cmd(const char *payload);
static void handle_brightness_cmd(const char *payload);
static void handle_blink_cmd(const char *payload);
static void handle_rotate_cmd(const char *payload);
static void handle_invert_cmd(const char *payload);
static void handle_resume_cmd(const char *payload);
static void handle_link_up_cmd(const char *payload);
static void handle_link_down_cmd(const char *payload);
// Render/loop helpers
static void render_tick(void);
static void enter_loop_mode(void);
static void enter_loop_mode_with_frame(uint16_t frame_num);
static void resume_from_disconnect(void);
static void raise_indicator(void);
static void reset_render_phase(void);
static void reset_rotation_phase(void);
static void reset_indicator_phase(void);
static void fill_solid(uint8_t *buf, uint8_t r, uint8_t g, uint8_t b);
static bool parse_int_payload(const char *payload, long min, long max, int *out);
static bool cmd_payload_is_valid(const char *cmd, const char *payload);
static void report_error(const char *fmt, ...);
static uint16_t pick_random_frame(void);
static void load_frame_or_warn(uint16_t frame_num);
static inline int64_t now_us(void) { return esp_timer_get_time(); }

// Command dispatch table
static const struct {
  const char *cmd;
  void (*handler)(const char *payload);
} cmd_dispatch_table[] = {
  {"FRM", handle_frame_cmd},
  {"BRI", handle_brightness_cmd},
  {"BLK", handle_blink_cmd},
  {"ROT", handle_rotate_cmd},
  {"INV", handle_invert_cmd},
  {"AUT", handle_resume_cmd},
  {"CON", handle_link_up_cmd},
  {"DIS", handle_link_down_cmd},
};

void frame_mngr_init(void) {
  frame_partition_init();
  rgb_strip_init();
  // Queue for dispatching commands to the frame manager task
  s_cmd_queue = xQueueCreate(10, sizeof(frame_cmd_t));
  xTaskCreate(frame_mngr_task, "frame_mngr_task", 4096, NULL, 5, NULL);
}

void frame_mngr_set_error_callback(frame_mngr_error_cb_t cb) {
  s_error_cb = cb;
}

static void send_cmd(const char *cmd, const char *payload) {
  frame_cmd_t cmd_data = {0};
  strncpy(cmd_data.cmd, cmd, sizeof(cmd_data.cmd) - 1);
  cmd_data.payload = (void *)payload;
  if (xQueueSend(s_cmd_queue, &cmd_data, 0) != pdTRUE) {
    ESP_LOGE(TAG, "Failed to send command '%s' to queue", cmd);
  }
}

/**
 * @brief Commands accepted from frame_mngr_cmd_dispatch() (i.e. from MQTT,
 *        via main.c) but NOT from anywhere else -- link-state changes are
 *        only legitimate coming from the cellular component itself, via
 *        frame_mngr_set_link_up()/_down(), which call send_cmd() directly
 *        and so bypass this check entirely.
 */
static bool is_internal_only_cmd(const char *cmd) {
  return strcmp(cmd, "CON") == 0 || strcmp(cmd, "DIS") == 0;
}

/**
 * @brief Synchronous pre-validation for frame_mngr_cmd_dispatch(), so callers
 *        (MQTT, SMS) get an immediate accept/reject answer without waiting on
 *        frame_mngr_task to actually dequeue and apply the command. Mirrors
 *        the same ranges each handle_*_cmd() applies internally -- kept as
 *        the single source of truth for what's a legal payload, not a
 *        separate copy of it.
 */
static bool cmd_payload_is_valid(const char *cmd, const char *payload) {
  int val;
  if (strcmp(cmd, "FRM") == 0) return parse_int_payload(payload, 1, frame_partition_frame_count(), &val);
  if (strcmp(cmd, "BRI") == 0) return parse_int_payload(payload, 0, 100, &val);
  if (strcmp(cmd, "BLK") == 0) return parse_int_payload(payload, 0, CMD_MAX_INTERVAL_MS, &val);
  if (strcmp(cmd, "ROT") == 0) return parse_int_payload(payload, 0, CMD_MAX_INTERVAL_MS, &val);
  if (strcmp(cmd, "INV") == 0) return true;
  if (strcmp(cmd, "AUT") == 0) return true;
  return false; /* unknown command */
}

bool frame_mngr_cmd_dispatch(const char *cmd, const char *payload) {
  if (is_internal_only_cmd(cmd)) {
    report_error("Rejected '%s': internal-only, not externally triggerable", cmd);
    return false;
  }
  if (!cmd_payload_is_valid(cmd, payload)) {
    report_error("Rejected '%s' with payload '%s': unknown command or invalid payload",
                 cmd, payload ? payload : "(null)");
    return false;
  }
  send_cmd(cmd, payload);
  return true;
}

void frame_mngr_set_link_up(void) {
  send_cmd("CON", NULL);
}

void frame_mngr_set_link_down(void) {
  send_cmd("DIS", NULL);
}

void frame_mngr_get_status(frame_mngr_status_t *out) {
  if (!out) return;
  out->frame_num       = (uint16_t)s_current_frame.frame_num;
  out->brightness      = s_current_frame.frame_brightness;
  out->blink_ms        = s_current_frame.frame_blink_ms;
  out->rotate_ms       = s_current_frame.frame_rot_speed_ms;
  out->rotate_reversed = s_rotate_dir < 0;
  out->loop_enabled    = s_loop_enabled;
}

static void frame_mngr_task(void *arg) {
  // Boot default: presumed disconnected until the first CON, loop primed and
  // running in the background so it's already showing something sensible the
  // moment the indicator overlay lifts.
  raise_indicator();
  enter_loop_mode();

  while (1) {
    frame_cmd_t cmd_data;
    if (xQueueReceive(s_cmd_queue, &cmd_data, 0) == pdTRUE) {
      // New command received, process it
      ESP_LOGI(TAG, "Received command: %s with payload: %s", cmd_data.cmd,
               cmd_data.payload ? (const char *)cmd_data.payload : "");
      for (size_t i = 0; i < sizeof(cmd_dispatch_table) / sizeof(cmd_dispatch_table[0]); ++i) {
        if (strncmp(cmd_data.cmd, cmd_dispatch_table[i].cmd, sizeof(cmd_data.cmd)) == 0) {
          cmd_dispatch_table[i].handler((const char *)cmd_data.payload);
          break;
        }
      }
    }
    render_tick();
    vTaskDelay(pdMS_TO_TICKS(RENDER_TICK_MS));
  }
}

/**
 * @brief Reads the frame data from the partition and updates the current frame structure.
 * @param payload The payload containing the frame number to read.
 */
static void handle_frame_cmd(const char *payload) {
  int frame_num;
  if (parse_int_payload(payload, 1, frame_partition_frame_count(), &frame_num)) {
    load_frame_or_warn((uint16_t)frame_num);
    reset_rotation_phase();
    s_loop_enabled = false;
  } else {
    report_error("Rejected FRM payload '%s' (must be an integer 1-%u)",
                 payload ? payload : "(null)", (unsigned)frame_partition_frame_count());
  }
}

static void handle_brightness_cmd(const char *payload) {
  int val;
  if (parse_int_payload(payload, 0, 100, &val)) {
    s_current_frame.frame_brightness = (uint32_t)val;
    s_loop_enabled = false;
  } else {
    report_error("Rejected BRI payload '%s' (must be an integer 0-100)", payload ? payload : "(null)");
  }
}

static void handle_blink_cmd(const char *payload) {
  int val;
  if (parse_int_payload(payload, 0, CMD_MAX_INTERVAL_MS, &val)) {
    s_current_frame.frame_blink_ms = (uint32_t)val;
    s_blink_on = true;
    s_blink_toggle_us = now_us();
    s_loop_enabled = false;
  } else {
    report_error("Rejected BLK payload '%s' (must be an integer 0-%u)",
                 payload ? payload : "(null)", (unsigned)CMD_MAX_INTERVAL_MS);
  }
}

static void handle_rotate_cmd(const char *payload) {
  int val;
  if (parse_int_payload(payload, 0, CMD_MAX_INTERVAL_MS, &val)) {
    s_current_frame.frame_rot_speed_ms = (uint32_t)val;
    reset_rotation_phase();
    s_loop_enabled = false;
  } else {
    report_error("Rejected ROT payload '%s' (must be an integer 0-%u)",
                 payload ? payload : "(null)", (unsigned)CMD_MAX_INTERVAL_MS);
  }
}

/** @brief Reverses the rotation (marquee) direction; takes effect from the current offset onward. */
static void handle_invert_cmd(const char *payload) {
  (void)payload;
  s_rotate_dir = (int8_t)(-s_rotate_dir);
  s_loop_enabled = false;
}

/**
 * @brief Resumes the background loop from whatever frame/brightness/blink/
 *        rotation a preceding manual command left in place, rather than
 *        jumping to a new random frame with the loop's own defaults (that's
 *        what enter_loop_mode() is for -- used instead on a reconnect, see
 *        resume_from_disconnect()).
 * @note Delays the next random-frame switch a full LOOP_SWITCH_MS out from
 *       now, so the current frame stays visible for one full interval
 *       before the loop starts picking new ones.
 */
static void handle_resume_cmd(const char *payload) {
  (void)payload;
  s_frame_switch_us = now_us();
  s_loop_enabled = true;
}

/**
 * @brief Reacts to the link coming up.
 *
 * Two cases:
 * - The indicator overlay is raised: this is the very first connect since
 *   boot (or the initial DISCONNECTED_FALLBACK_MS wait never having been
 *   interrupted) -- clear it with the existing "fresh start" behavior
 *   (resume_from_disconnect()).
 * - The indicator was never raised (see handle_link_down_cmd() -- this is a
 *   reconnect after already having connected once): nothing to lower, so
 *   just resume the loop from wherever it currently is if it was paused,
 *   exactly like "AUT" -- a disconnect/reconnect blip should never discard
 *   a manually-set frame/brightness/blink/rotation or force a jump back to
 *   CONNECT_FIRST_FRAME. If the loop was already running throughout, do
 *   nothing at all.
 */
static void handle_link_up_cmd(const char *payload) {
  (void)payload;
  if (s_link_lost_indicator) {
    resume_from_disconnect();
  } else if (!s_loop_enabled) {
    handle_resume_cmd(NULL);
  }
  s_ever_linked_up = true;
}

/**
 * @brief Raises the disconnected-indicator overlay -- but only for the very
 *        first link-down since boot (still searching for a connection).
 * @note Later disconnections (s_ever_linked_up already true) are
 *       deliberately *not* shown visually -- they're reported via SMS/MQTT
 *       text instead (see cellular.c's notifications) -- so a run of quick
 *       reconnects isn't visually disruptive with a repeated yellow blink.
 */
static void handle_link_down_cmd(const char *payload) {
  (void)payload;
  if (!s_ever_linked_up) {
    raise_indicator();
  }
}

/**
 * @brief Common "recovering from a visible disconnect" action: forces a
 *        fresh loop start from CONNECT_FIRST_FRAME (overriding any pause)
 *        and clears the indicator. Used both when CON arrives after the
 *        overlay was actually raised, and when DISCONNECTED_FALLBACK_MS
 *        elapses without ever reconnecting.
 */
static void resume_from_disconnect(void) {
  enter_loop_mode_with_frame(CONNECT_FIRST_FRAME);
  s_link_lost_indicator = false;
}

static void raise_indicator(void) {
  s_link_lost_indicator = true;
  s_indicator_raised_us = now_us();
  reset_indicator_phase();
}

/** @brief (Re)starts the background loop: random frame, 100ms rotation, no blink, 70% brightness. */
static void enter_loop_mode(void) {
  enter_loop_mode_with_frame(pick_random_frame());
}

/** @brief Same as enter_loop_mode(), but with an explicit frame instead of a random pick. */
static void enter_loop_mode_with_frame(uint16_t frame_num) {
  load_frame_or_warn(frame_num);
  s_current_frame.frame_blink_ms     = 0;
  s_current_frame.frame_rot_speed_ms = LOOP_ROTATE_MS;
  s_current_frame.frame_brightness   = LOOP_DEFAULT_BRIGHTNESS;
  s_frame_switch_us = now_us();
  s_loop_enabled = true;
  s_rotate_dir = 1;
  reset_render_phase();
}

static void reset_render_phase(void) {
  s_blink_on        = true;
  s_blink_toggle_us = now_us();
  reset_rotation_phase();
}

/** @brief Zeroes the rotation offset/timer so a new frame or a new ROT value starts unshifted. */
static void reset_rotation_phase(void) {
  s_rotate_offset  = 0;
  s_rotate_tick_us = now_us();
}

static void reset_indicator_phase(void) {
  s_indicator_blink_on  = true;
  s_indicator_toggle_us = now_us();
}

static void fill_solid(uint8_t *buf, uint8_t r, uint8_t g, uint8_t b) {
  for (size_t i = 0; i < RGB_STRIP_LED_COUNT; ++i) {
    buf[i * 3 + 0] = b;
    buf[i * 3 + 1] = r;
    buf[i * 3 + 2] = g;
  }
}

/**
 * @brief Strictly parses a command payload as a base-10 integer in [min, max].
 *
 * Unlike atoi() (which silently returns 0 for anything it can't parse,
 * indistinguishable from an explicit "0" payload), this requires the whole
 * payload to be a valid, fully-consumed integer -- garbage, empty, or
 * partially-numeric payloads ("", "abc", "12abc") are all rejected rather
 * than silently coerced into some value.
 *
 * @param out Only written on success.
 * @return true if payload was a valid integer within range.
 */
static bool parse_int_payload(const char *payload, long min, long max, int *out) {
  if (!payload || *payload == '\0') return false;
  char *endptr = NULL;
  errno = 0;
  long val = strtol(payload, &endptr, 10);
  if (endptr == payload || *endptr != '\0' || errno == ERANGE) return false;
  if (val < min || val > max) return false;
  *out = (int)val;
  return true;
}

/**
 * @brief Logs a rejected-command message locally and, if registered, hands
 *        it to the error callback (see frame_mngr_set_error_callback()) --
 *        e.g. so main.c can publish it back over MQTT for remote monitoring.
 */
static void report_error(const char *fmt, ...) {
  char buf[128];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  ESP_LOGW(TAG, "%s", buf);
  if (s_error_cb) {
    s_error_cb(buf);
  }
}

static void load_frame_or_warn(uint16_t frame_num) {
  if (frame_partition_read(frame_num, s_current_frame.frame_data, sizeof(s_current_frame.frame_data)) == ESP_OK) {
    s_current_frame.frame_num = frame_num;
  } else {
    report_error("Failed to read frame %u from partition", (unsigned)frame_num);
  }
}

/** @brief Picks a random 1-indexed frame from the partition, excluding LOOP_EXCLUDE_FRAME. */
static uint16_t pick_random_frame(void) {
  uint16_t cap = frame_partition_frame_count();
  if (cap == 0) return 0;
  if (cap == 1) return 1;
  uint16_t f;
  do {
    f = (uint16_t)(esp_random() % cap) + 1;
  } while (f == LOOP_EXCLUDE_FRAME);
  return f;
}

/**
 * @brief Advances the loop/blink/rotation/indicator timers and pushes the
 *        resulting frame out to the LED strips. Called once per
 *        frame_mngr_task loop iteration (every RENDER_TICK_MS).
 */
static void render_tick(void) {
  int64_t t = now_us();

  // Give up waiting after DISCONNECTED_FALLBACK_MS: start looping from
  // CONNECT_FIRST_FRAME anyway, even though still not actually reconnected.
  if (s_link_lost_indicator &&
      (t - s_indicator_raised_us) >= (int64_t)DISCONNECTED_FALLBACK_MS * 1000) {
    resume_from_disconnect();
  }

  // Background loop: pick a new random frame every LOOP_SWITCH_MS, regardless
  // of link connectivity -- it keeps running even while masked by the
  // disconnected-indicator overlay below.
  if (s_loop_enabled && (t - s_frame_switch_us) >= (int64_t)LOOP_SWITCH_MS * 1000) {
    load_frame_or_warn(pick_random_frame());
    s_frame_switch_us = t;
  }

  // Current frame's own blink (BLK-driven, or 0 while the loop is active).
  if (s_current_frame.frame_blink_ms == 0) {
    s_blink_on = true;
  } else if ((t - s_blink_toggle_us) >= (int64_t)s_current_frame.frame_blink_ms * 1000) {
    s_blink_on = !s_blink_on;
    s_blink_toggle_us = t;
  }

  // Current frame's own rotation (marquee shift of the pixel buffer), in
  // whichever direction "INV" last left it.
  if (s_current_frame.frame_rot_speed_ms > 0 &&
      (t - s_rotate_tick_us) >= (int64_t)s_current_frame.frame_rot_speed_ms * 1000) {
    int32_t next = (int32_t)s_rotate_offset + s_rotate_dir;
    if (next < 0) next += (int32_t)RGB_STRIP_LED_COUNT;
    else if (next >= (int32_t)RGB_STRIP_LED_COUNT) next -= (int32_t)RGB_STRIP_LED_COUNT;
    s_rotate_offset = (uint16_t)next;
    s_rotate_tick_us = t;
  }

  // Disconnected-indicator's own blink, independent of the current frame's.
  if (s_link_lost_indicator &&
      (t - s_indicator_toggle_us) >= (int64_t)INDICATOR_BLINK_MS * 1000) {
    s_indicator_blink_on = !s_indicator_blink_on;
    s_indicator_toggle_us = t;
  }

  // Compose: the indicator overlay wins outright when raised (full-intensity
  // yellow blink, ignoring brightness/rotate/blink settings underneath);
  // otherwise render the current frame with rotate + brightness, gated off
  // entirely during a blink's "off" phase.
  if (s_link_lost_indicator) {
    if (s_indicator_blink_on) {
      fill_solid(s_render_buf, 255, 255, 0);
    } else {
      memset(s_render_buf, 0, sizeof(s_render_buf));
    }
  } else if (!s_blink_on) {
    memset(s_render_buf, 0, sizeof(s_render_buf));
  } else {
    uint32_t brightness = s_current_frame.frame_brightness > 100 ? 100 : s_current_frame.frame_brightness;
    for (size_t i = 0; i < RGB_STRIP_LED_COUNT; ++i) {
      size_t src = (i + s_rotate_offset) % RGB_STRIP_LED_COUNT;
      for (int c = 0; c < 3; ++c) {
        s_render_buf[i * 3 + c] = (uint8_t)((s_current_frame.frame_data[src * 3 + c] * brightness) / 100);
      }
    }
  }

  esp_err_t err = rgb_strip_show(s_render_buf, sizeof(s_render_buf));
  if (err != ESP_OK) {
    if (!s_strip_fault_reported) {
      s_strip_fault_reported = true;
      report_error("rgb_strip_show failed: %s", esp_err_to_name(err));
    }
  } else {
    s_strip_fault_reported = false;
  }
}

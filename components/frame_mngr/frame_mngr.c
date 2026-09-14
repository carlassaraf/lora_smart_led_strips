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
#include "luminaria_input.h"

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
#define LOOP_SWITCH_MS            120000U /**< How often the loop picks a new random frame. */
#define LOOP_EXCLUDE_FRAME        21U     /**< Never picked by the loop. */
#define LOOP_DEFAULT_BRIGHTNESS   70U     /**< Brightness applied whenever the loop (re)starts. */
#define CONNECT_FIRST_FRAME       3U      /**< First frame shown whenever recovering from a visible disconnect. */
#define DISCONNECTED_FALLBACK_MS  60000U  /**< How long the indicator can stay raised before giving up on waiting and looping (from CONNECT_FIRST_FRAME) anyway. */
#define RENDER_TICK_MS            100U    /**< Cadence of the render/timer step below. */
#define CMD_MAX_INTERVAL_MS       3600000U /**< Sanity ceiling for BLK/ROT payloads (1h) -- not a technical limit, just a bound against garbage/absurd values. */
/** @} */

/** @brief Max packed-24-bit-RGB (0xRRGGBB) payload -- shared by PPC/PPK and SCL. */
#define RGB_COLOR_MAX 0xFFFFFFU

/** @name Ping-pong mode defaults
 * @{
 */
#define PINGPONG_BALL_SIZE       1U   /**< Pixels wide -- fixed, not currently a separate command. */
#define PINGPONG_DEFAULT_STEP_MS 100U /**< Fallback step interval if ROT is currently 0 when "PPG1" is issued -- a 0 interval would just freeze the ball. */
/** @} */

/** @name Fill mode defaults
 * @{
 */
#define FILL_DEFAULT_STEP_MS 200U /**< Fallback step interval if ROT is currently 0 when "FIL1" is issued -- a 0 interval would light the whole strip in one tick. */
/** @} */

/** @name Strip-color-rotate mode defaults
 * @{
 */
#define STRIPCOLOR_DEFAULT_STEP_MS 1000U /**< Fallback rotation interval if ROT is currently 0 when "SCR1" is issued -- a 0 interval would rotate every render tick. */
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

/** Ping-pong mode: a few pixels bouncing back and forth, instead of showing
 *  s_current_frame. A render-time substitution like the indicator overlay --
 *  never touches s_current_frame.frame_data, so turning it off (PPG0) just
 *  reveals whatever was already there, no save/restore needed. Reuses
 *  s_current_frame's own brightness/blink/rotation-speed fields (BRI/BLK/ROT
 *  apply to it exactly as they do to a stored frame) rather than inventing
 *  ping-pong-specific ones. Mutually exclusive with the loop, same as any
 *  other manual command; cleared by "AUT" (see handle_resume_cmd()). */
static bool          s_pingpong_enabled    = false;
static uint16_t      s_pingpong_pos        = 0; /**< Leftmost lit pixel, 0..RGB_STRIP_LED_COUNT-PINGPONG_BALL_SIZE. */
static int8_t        s_pingpong_dir        = 1; /**< +1 or -1; bounces (doesn't wrap) at either end. */
static int64_t       s_pingpong_tick_us    = 0;
static uint32_t      s_pingpong_ball_color = 0xFFFFFFU; /**< Packed 0xRRGGBB, default white. Set by "PPC" -- also the lit-pixel color for fill mode, see below. */
static uint32_t      s_pingpong_bg_color   = 0x000000U; /**< Packed 0xRRGGBB, default black/off. Set by "PPK". */

/** Fill mode: pixels light up one by one (from either end, see s_rotate_dir/
 *  "INV") until the whole strip is lit, then it resets to all-off and starts
 *  over. A render-time substitution like ping-pong/strip-color-rotate --
 *  never touches s_current_frame.frame_data. Deliberately reuses existing
 *  settings instead of inventing fill-specific ones: "ROT" is the step
 *  interval (falling back to FILL_DEFAULT_STEP_MS if currently 0), "BRI"/
 *  "BLK" apply exactly as they do to a stored frame, "PPC"
 *  (s_pingpong_ball_color) is the lit-pixel color, and "INV" (s_rotate_dir)
 *  picks which end fills first. Mutually exclusive with ping-pong/
 *  strip-color-rotate/the loop, same as any other manual command; cleared
 *  by "AUT" (see handle_resume_cmd()). */
static bool          s_fill_enabled      = false;
static uint16_t      s_fill_pos          = 0; /**< Count of lit pixels, 0..RGB_STRIP_LED_COUNT. */
static int64_t       s_fill_tick_us      = 0;

/** Strip-color-rotate mode: each of the RGB_STRIP_COUNT physical strip
 *  outputs shows one full-strip solid color (from s_stripcolor[]), instead
 *  of all three mirroring the same stored frame -- the only mode that needs
 *  rgb_strip_show_channels() instead of rgb_strip_show(). A render-time
 *  substitution like ping-pong/the indicator overlay -- never touches
 *  s_current_frame.frame_data. Reuses "ROT" as the rotation interval
 *  (falling back to STRIPCOLOR_DEFAULT_STEP_MS if currently 0) and
 *  BRI/BLK exactly as a stored frame does, same reuse pattern ping-pong
 *  established. Mutually exclusive with the loop, same as any other manual
 *  command; cleared by "AUT" (see handle_resume_cmd()). */
static bool          s_stripcolor_enabled  = false;
static uint32_t      s_stripcolor[RGB_STRIP_COUNT] = {0xFF0000U, 0x00FF00U, 0x0000FFU}; /**< Packed 0xRRGGBB per strip, before rotation. Set by "SCL". */
static uint8_t       s_stripcolor_offset   = 0; /**< Rotation offset into s_stripcolor[], 0..RGB_STRIP_COUNT-1. */
static int64_t       s_stripcolor_tick_us  = 0;

static uint8_t       s_render_buf[RGB_STRIP_BYTES_PER_STRIP];
static uint8_t       s_stripcolor_buf[RGB_STRIP_COUNT][RGB_STRIP_BYTES_PER_STRIP]; /**< One solid-color buffer per strip, used only by the branch above. */

/**
 * @brief Snapshot of everything needed to fully restore a previously-running
 *        scenario -- see save_scenario_snapshot()/handle_clear_cmd().
 */
typedef struct {
  frame_t  frame;
  bool     loop_enabled;
  int8_t   rotate_dir;
  bool     pingpong_enabled;
  uint16_t pingpong_pos;
  int8_t   pingpong_dir;
  uint32_t pingpong_ball_color;
  uint32_t pingpong_bg_color;
  bool     fill_enabled;
  uint16_t fill_pos;
} frame_scenario_t;

/** One level of "undo" for scene changes (FRM/PPG), restored by "CLR".
 *  Not persisted -- lost on reboot, in-RAM only, same as the rest of this
 *  file's state. See save_scenario_snapshot()/handle_clear_cmd(). */
static frame_scenario_t s_prev_scenario;
static bool             s_prev_scenario_saved = false;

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
static void handle_clear_cmd(const char *payload);
static void handle_link_up_cmd(const char *payload);
static void handle_link_down_cmd(const char *payload);
static void handle_pingpong_enable_cmd(const char *payload);
static void handle_pingpong_ball_color_cmd(const char *payload);
static void handle_pingpong_bg_color_cmd(const char *payload);
static void handle_stripcolor_enable_cmd(const char *payload);
static void handle_stripcolor_colors_cmd(const char *payload);
static void handle_fill_enable_cmd(const char *payload);
// Render/loop helpers
static void report_strip_result(esp_err_t err);
static void render_tick(void);
static void enter_loop_mode(void);
static void enter_loop_mode_with_frame(uint16_t frame_num);
static void resume_from_disconnect(void);
static void raise_indicator(void);
static void reset_render_phase(void);
static void reset_rotation_phase(void);
static void reset_indicator_phase(void);
static void fill_solid(uint8_t *buf, uint8_t r, uint8_t g, uint8_t b);
static void fill_pingpong(uint8_t *buf, uint32_t brightness);
static void fill_progressive(uint8_t *buf, uint32_t brightness);
static bool parse_stripcolor_payload(const char *payload, uint32_t out[RGB_STRIP_COUNT]);
static bool parse_int_payload_base(const char *payload, long min, long max, int base, int *out);
static bool parse_int_payload(const char *payload, long min, long max, int *out);
static bool cmd_payload_is_valid(const char *cmd, const char *payload);
static void report_error(const char *fmt, ...);
static uint16_t pick_random_frame(void);
static void load_frame_or_warn(uint16_t frame_num);
static void save_scenario_snapshot(void);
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
  {"CLR", handle_clear_cmd},
  {"CON", handle_link_up_cmd},
  {"DIS", handle_link_down_cmd},
  {"PPG", handle_pingpong_enable_cmd},
  {"PPC", handle_pingpong_ball_color_cmd},
  {"PPK", handle_pingpong_bg_color_cmd},
  {"SCR", handle_stripcolor_enable_cmd},
  {"SCL", handle_stripcolor_colors_cmd},
  {"FIL", handle_fill_enable_cmd},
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

/**
 * @brief Queues `cmd`/`payload` for frame_mngr_task to dequeue and apply on
 *        its own schedule (RENDER_TICK_MS cadence, not necessarily right
 *        away).
 * @note Copies `payload` into the queue item rather than storing the
 *       pointer -- callers' payload buffers are frequently transient and
 *       don't outlive this call: main.c's MQTT path points into
 *       CELLULAR_EVENT_MQTT_DATA's event_data, which esp_event only
 *       guarantees valid for the duration of the handler that received it
 *       (esp_event.c calloc()s a fresh copy per post and frees it once
 *       handlers return -- nothing keeps it alive for a queue this command
 *       might still be sitting in 100+ms later); cellular.c's SMS path
 *       points into a stack buffer local to the function that calls
 *       frame_mngr_cmd_dispatch(), gone the moment that function returns.
 *       Storing just the pointer (an earlier version of this function did)
 *       meant frame_mngr_task could read freed/reused memory by the time it
 *       actually dequeued the command -- observed on real hardware as
 *       commands applying with a different command's payload (heap reuse
 *       landing on a sibling event from the same rapid-fire batch) or
 *       outright garbage.
 */
static void send_cmd(const char *cmd, const char *payload) {
  frame_cmd_t cmd_data = {0};
  strncpy(cmd_data.cmd, cmd, sizeof(cmd_data.cmd) - 1);
  strlcpy(cmd_data.payload, payload ? payload : "", sizeof(cmd_data.payload));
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
  if (strcmp(cmd, "CLR") == 0) return true;
  if (strcmp(cmd, "PPG") == 0) return parse_int_payload(payload, 0, 1, &val);
  if (strcmp(cmd, "PPC") == 0) return parse_int_payload_base(payload, 0, RGB_COLOR_MAX, 16, &val);
  if (strcmp(cmd, "PPK") == 0) return parse_int_payload_base(payload, 0, RGB_COLOR_MAX, 16, &val);
  if (strcmp(cmd, "SCR") == 0) return parse_int_payload(payload, 0, 1, &val);
  if (strcmp(cmd, "SCL") == 0) { uint32_t tmp[RGB_STRIP_COUNT]; return parse_stripcolor_payload(payload, tmp); }
  if (strcmp(cmd, "FIL") == 0) return parse_int_payload(payload, 0, 1, &val);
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
  out->frame_num           = (uint16_t)s_current_frame.frame_num;
  out->brightness          = s_current_frame.frame_brightness;
  out->blink_ms            = s_current_frame.frame_blink_ms;
  out->rotate_ms           = s_current_frame.frame_rot_speed_ms;
  out->rotate_reversed     = s_rotate_dir < 0;
  out->loop_enabled        = s_loop_enabled;
  out->pingpong_enabled    = s_pingpong_enabled;
  out->pingpong_ball_color = s_pingpong_ball_color;
  out->pingpong_bg_color   = s_pingpong_bg_color;
  out->stripcolor_enabled  = s_stripcolor_enabled;
  memcpy(out->stripcolor, s_stripcolor, sizeof(out->stripcolor));
  out->fill_enabled        = s_fill_enabled;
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
      ESP_LOGI(TAG, "Received command: %s with payload: %s", cmd_data.cmd, cmd_data.payload);
      for (size_t i = 0; i < sizeof(cmd_dispatch_table) / sizeof(cmd_dispatch_table[0]); ++i) {
        if (strncmp(cmd_data.cmd, cmd_dispatch_table[i].cmd, sizeof(cmd_data.cmd)) == 0) {
          cmd_dispatch_table[i].handler(cmd_data.payload);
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
    save_scenario_snapshot();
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

/** @brief Reverses s_rotate_dir; takes effect from the current state onward, not seamlessly. Drives the marquee rotation direction, and (in fill mode) which end fills from -- ping-pong/strip-color-rotate ignore it, their own direction/order is independent. */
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
 *        resume_from_disconnect()). Also exits ping-pong, strip-color-
 *        rotate, and fill mode, if any is active -- "AUT" means "resume
 *        normal automatic operation," which supersedes them the same way it
 *        supersedes a paused FRM/BRI/etc frame.
 * @note Delays the next random-frame switch a full LOOP_SWITCH_MS out from
 *       now, so the current frame stays visible for one full interval
 *       before the loop starts picking new ones.
 */
static void handle_resume_cmd(const char *payload) {
  (void)payload;
  s_pingpong_enabled = false;
  s_stripcolor_enabled = false;
  s_fill_enabled = false;
  s_frame_switch_us = now_us();
  s_loop_enabled = true;
}

/**
 * @brief Restores whatever scenario (frame + brightness/blink/rotation/loop/
 *        ping-pong/fill state) was running immediately before the *last*
 *        scene-changing command -- "FRM", "PPG", or "FIL" (see
 *        save_scenario_snapshot(), called from handle_frame_cmd()/
 *        handle_pingpong_enable_cmd()/handle_fill_enable_cmd()).
 *        Ordinary tweaks in between (BRI/BLK/ROT/INV/AUT) don't overwrite the
 *        saved snapshot, so "CLR" always reaches back to the scenario that
 *        was active before that FRM/PPG/FIL, not e.g. "state before the last BRI".
 * @note One level only: restoring consumes the snapshot, so a second "CLR"
 *       in a row is rejected (nothing to restore) until another FRM/PPG/FIL
 *       saves a fresh one. In-RAM only -- lost on reboot/power loss.
 */
static void handle_clear_cmd(const char *payload) {
  (void)payload;
  if (!s_prev_scenario_saved) {
    report_error("Rejected CLR: no previous scenario to restore");
    return;
  }
  s_current_frame        = s_prev_scenario.frame;
  s_loop_enabled          = s_prev_scenario.loop_enabled;
  s_rotate_dir            = s_prev_scenario.rotate_dir;
  s_pingpong_enabled      = s_prev_scenario.pingpong_enabled;
  s_pingpong_pos          = s_prev_scenario.pingpong_pos;
  s_pingpong_dir          = s_prev_scenario.pingpong_dir;
  s_pingpong_ball_color   = s_prev_scenario.pingpong_ball_color;
  s_pingpong_bg_color     = s_prev_scenario.pingpong_bg_color;
  s_fill_enabled          = s_prev_scenario.fill_enabled;
  s_fill_pos              = s_prev_scenario.fill_pos;
  s_prev_scenario_saved   = false;
  reset_render_phase();
  s_pingpong_tick_us = now_us();
  s_fill_tick_us = now_us();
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
 *   reconnect after already having connected once): nothing to lower, and
 *   nothing else to do either -- a disconnect/reconnect blip leaves
 *   whatever state was in place (loop running, or paused on a manually-set
 *   frame/brightness/blink/rotation/ping-pong) completely untouched, and
 *   never forces a jump back to CONNECT_FIRST_FRAME. If a client was in the
 *   middle of setting up a specific frame when the link dropped, the
 *   expectation is that it stays exactly as they left it; only an explicit
 *   "AUT" resumes the loop from a manual pause -- a reconnect is not
 *   treated as an implicit one.
 */
static void handle_link_up_cmd(const char *payload) {
  (void)payload;
  if (s_link_lost_indicator) {
    resume_from_disconnect();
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
 * @brief Enables/disables ping-pong mode ("a few pixels bouncing back and
 *        forth"). Pauses the loop like any other manual command; disabling
 *        it does *not* auto-resume the loop (matches how turning off a
 *        static frame doesn't either) -- use "AUT" for that. Enabling it
 *        also turns off strip-color-rotate/fill mode if either was active --
 *        these render-time substitutions are mutually exclusive.
 * @note Speed/brightness/blink are deliberately not separate ping-pong
 *       settings -- "ROT"/"BRI"/"BLK" apply to it directly, same as they do
 *       to a stored frame (see fill_pingpong()/render_tick()).
 */
static void handle_pingpong_enable_cmd(const char *payload) {
  int val;
  if (!parse_int_payload(payload, 0, 1, &val)) {
    report_error("Rejected PPG payload '%s' (must be 0 or 1)", payload ? payload : "(null)");
    return;
  }
  save_scenario_snapshot();
  s_pingpong_enabled = (val != 0);
  if (s_pingpong_enabled) {
    s_stripcolor_enabled = false;
    s_fill_enabled = false;
    s_pingpong_pos = 0;
    s_pingpong_dir = 1;
    s_pingpong_tick_us = now_us();
    s_loop_enabled = false;
  }
}

/** @brief Sets the ping-pong ball color (packed 0xRRGGBB, e.g. 16711680 = red). */
static void handle_pingpong_ball_color_cmd(const char *payload) {
  int val;
  if (parse_int_payload_base(payload, 0, RGB_COLOR_MAX, 16, &val)) {
    s_pingpong_ball_color = (uint32_t)val;
  } else {
    report_error("Rejected PPC payload '%s' (must be a hex RGB color, e.g. FF0000, 000000-FFFFFF)",
                 payload ? payload : "(null)");
  }
}

/** @brief Sets the ping-pong background color (packed 0xRRGGBB). */
static void handle_pingpong_bg_color_cmd(const char *payload) {
  int val;
  if (parse_int_payload_base(payload, 0, RGB_COLOR_MAX, 16, &val)) {
    s_pingpong_bg_color = (uint32_t)val;
  } else {
    report_error("Rejected PPK payload '%s' (must be a hex RGB color, e.g. 0000FF, 000000-FFFFFF)",
                 payload ? payload : "(null)");
  }
}

/**
 * @brief Parses an SCL payload: RGB_STRIP_COUNT back-to-back 6-hex-digit
 *        RRGGBB colors, no separators (e.g. "FF000000FF000000FF" for
 *        strip 0 = red, strip 1 = green, strip 2 = blue), in strip order.
 * @param out Only written (all RGB_STRIP_COUNT entries) on success.
 * @return true if the payload was exactly the right length and every chunk
 *         was a valid hex color.
 */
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

/**
 * @brief Enables/disables strip-color-rotate mode ("SCR1"/"SCR0"). Pauses
 *        the loop like any other manual command; disabling does *not*
 *        auto-resume it (matches how turning off ping-pong doesn't either)
 *        -- use "AUT" for that. Enabling it also turns off ping-pong/fill
 *        mode if either was active -- these render-time substitutions are
 *        mutually exclusive.
 */
static void handle_stripcolor_enable_cmd(const char *payload) {
  int val;
  if (!parse_int_payload(payload, 0, 1, &val)) {
    report_error("Rejected SCR payload '%s' (must be 0 or 1)", payload ? payload : "(null)");
    return;
  }
  s_stripcolor_enabled = (val != 0);
  if (s_stripcolor_enabled) {
    s_pingpong_enabled = false;
    s_fill_enabled = false;
    s_stripcolor_offset = 0;
    s_stripcolor_tick_us = now_us();
    s_loop_enabled = false;
  }
}

/** @brief Sets the three strip colors (see parse_stripcolor_payload()) -- doesn't itself enable strip-color-rotate mode, use "SCR1" for that. */
static void handle_stripcolor_colors_cmd(const char *payload) {
  uint32_t colors[RGB_STRIP_COUNT];
  if (parse_stripcolor_payload(payload, colors)) {
    memcpy(s_stripcolor, colors, sizeof(s_stripcolor));
  } else {
    report_error("Rejected SCL payload '%s' (must be %u hex digits: %u RRGGBB colors back-to-back)",
                 payload ? payload : "(null)", (unsigned)(RGB_STRIP_COUNT * 6), (unsigned)RGB_STRIP_COUNT);
  }
}

/**
 * @brief Enables/disables fill mode ("FIL1"/"FIL0") -- pixels light up one
 *        by one until the whole strip is lit, then reset to all-off and
 *        start over. Pauses the loop like any other manual command;
 *        disabling does *not* auto-resume it -- use "AUT" for that. Enabling
 *        it also turns off ping-pong/strip-color-rotate mode if either was
 *        active -- these render-time substitutions are mutually exclusive.
 * @note No fill-specific settings beyond the enable flag: "ROT" is the step
 *       interval (falling back to FILL_DEFAULT_STEP_MS if currently 0),
 *       "BRI"/"BLK" apply exactly as they do to a stored frame, "PPC" is the
 *       lit-pixel color (shared with ping-pong), and "INV" (s_rotate_dir)
 *       picks which end fills first (see fill_progressive()/render_tick()).
 */
static void handle_fill_enable_cmd(const char *payload) {
  int val;
  if (!parse_int_payload(payload, 0, 1, &val)) {
    report_error("Rejected FIL payload '%s' (must be 0 or 1)", payload ? payload : "(null)");
    return;
  }
  save_scenario_snapshot();
  s_fill_enabled = (val != 0);
  if (s_fill_enabled) {
    s_pingpong_enabled = false;
    s_stripcolor_enabled = false;
    s_fill_pos = 0;
    s_fill_tick_us = now_us();
    s_loop_enabled = false;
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
  s_pingpong_enabled = false;
  s_stripcolor_enabled = false;
  s_fill_enabled = false;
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
 * @brief Renders the ping-pong ball: s_pingpong_bg_color everywhere except
 *        PINGPONG_BALL_SIZE pixels at s_pingpong_pos, which get
 *        s_pingpong_ball_color, both scaled by brightness (0-100) and
 *        written in the same B/R/G wire order fill_solid() uses.
 */
static void fill_pingpong(uint8_t *buf, uint32_t brightness) {
  uint8_t bg_r   = (uint8_t)(s_pingpong_bg_color >> 16);
  uint8_t bg_g   = (uint8_t)(s_pingpong_bg_color >> 8);
  uint8_t bg_b   = (uint8_t)(s_pingpong_bg_color);
  uint8_t ball_r = (uint8_t)(s_pingpong_ball_color >> 16);
  uint8_t ball_g = (uint8_t)(s_pingpong_ball_color >> 8);
  uint8_t ball_b = (uint8_t)(s_pingpong_ball_color);

  for (size_t i = 0; i < RGB_STRIP_LED_COUNT; ++i) {
    bool is_ball = (i >= s_pingpong_pos && i < (size_t)s_pingpong_pos + PINGPONG_BALL_SIZE);
    uint8_t r = is_ball ? ball_r : bg_r;
    uint8_t g = is_ball ? ball_g : bg_g;
    uint8_t b = is_ball ? ball_b : bg_b;
    buf[i * 3 + 0] = (uint8_t)((b * brightness) / 100);
    buf[i * 3 + 1] = (uint8_t)((r * brightness) / 100);
    buf[i * 3 + 2] = (uint8_t)((g * brightness) / 100);
  }
}

/**
 * @brief Renders fill mode: s_fill_pos pixels lit with s_pingpong_ball_color
 *        (shared with ping-pong -- set by "PPC"), the rest off, both scaled
 *        by brightness (0-100) and written in the same B/R/G wire order
 *        fill_solid()/fill_pingpong() use.
 * @note Which end fills first follows s_rotate_dir ("INV"): +1 (the
 *       default) fills from pixel 0 upward, -1 from the far end backward.
 *       Flipping it mid-fill takes effect immediately -- the lit *count*
 *       (s_fill_pos) doesn't change, but which end it's counted from does,
 *       same "takes effect from the current state onward, not seamlessly"
 *       behavior INV already has for the marquee rotation.
 */
static void fill_progressive(uint8_t *buf, uint32_t brightness) {
  uint8_t r = (uint8_t)(s_pingpong_ball_color >> 16);
  uint8_t g = (uint8_t)(s_pingpong_ball_color >> 8);
  uint8_t b = (uint8_t)(s_pingpong_ball_color);
  uint8_t lit_r = (uint8_t)((r * brightness) / 100);
  uint8_t lit_g = (uint8_t)((g * brightness) / 100);
  uint8_t lit_b = (uint8_t)((b * brightness) / 100);

  memset(buf, 0, RGB_STRIP_BYTES_PER_STRIP);
  size_t start = (s_rotate_dir >= 0) ? 0 : (RGB_STRIP_LED_COUNT - s_fill_pos);
  for (size_t i = 0; i < s_fill_pos; ++i) {
    size_t idx = start + i;
    buf[idx * 3 + 0] = lit_b;
    buf[idx * 3 + 1] = lit_r;
    buf[idx * 3 + 2] = lit_g;
  }
}

/**
 * @brief Strictly parses a command payload as an integer in [min, max], in
 *        the given base (10 for ordinary numeric payloads, 16 for hex color
 *        payloads -- see PPC/PPK).
 *
 * Unlike atoi() (which silently returns 0 for anything it can't parse,
 * indistinguishable from an explicit "0" payload), this requires the whole
 * payload to be a valid, fully-consumed integer -- garbage, empty, or
 * partially-numeric payloads ("", "abc", "12abc") are all rejected rather
 * than silently coerced into some value. Base 16 tolerates an optional
 * "0x"/"0X" prefix (strtol()'s own behavior) but doesn't require one --
 * "FF0000" and "0xFF0000" both parse the same.
 *
 * @param out Only written on success.
 * @return true if payload was a valid integer within range.
 */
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

/** @brief parse_int_payload_base() in base 10 -- the ordinary case, used by every numeric command except PPC/PPK. */
static bool parse_int_payload(const char *payload, long min, long max, int *out) {
  return parse_int_payload_base(payload, min, max, 10, out);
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

/**
 * @brief Captures everything "CLR" needs to later restore the scenario
 *        that's about to be replaced by an incoming FRM/PPG command --
 *        see handle_clear_cmd(). Overwrites whatever was previously saved
 *        (only one level of history is kept).
 */
static void save_scenario_snapshot(void) {
  s_prev_scenario.frame               = s_current_frame;
  s_prev_scenario.loop_enabled        = s_loop_enabled;
  s_prev_scenario.rotate_dir          = s_rotate_dir;
  s_prev_scenario.pingpong_enabled    = s_pingpong_enabled;
  s_prev_scenario.pingpong_pos        = s_pingpong_pos;
  s_prev_scenario.pingpong_dir        = s_pingpong_dir;
  s_prev_scenario.pingpong_ball_color = s_pingpong_ball_color;
  s_prev_scenario.pingpong_bg_color   = s_pingpong_bg_color;
  s_prev_scenario.fill_enabled        = s_fill_enabled;
  s_prev_scenario.fill_pos            = s_fill_pos;
  s_prev_scenario_saved               = true;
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
 * @brief Shared tail of render_tick()'s two push paths (rgb_strip_show()
 *        and rgb_strip_show_channels()) -- edge-triggers the failure report
 *        (called every RENDER_TICK_MS, so logging every single repeated
 *        failure while a fault persists would flood the log topic; only
 *        the onset of a run of failures is actually new information).
 */
static void report_strip_result(esp_err_t err) {
  if (err != ESP_OK) {
    if (!s_strip_fault_reported) {
      s_strip_fault_reported = true;
      report_error("rgb_strip_show failed: %s", esp_err_to_name(err));
    }
  } else {
    s_strip_fault_reported = false;
  }
}

/**
 * @brief Advances the loop/blink/rotation/indicator timers and pushes the
 *        resulting frame out to the LED strips. Called once per
 *        frame_mngr_task loop iteration (every RENDER_TICK_MS).
 */
static void render_tick(void) {
  int64_t t = now_us();

  // Gate for the actual pixel push at the bottom of this function -- everything
  // above it (loop/blink/rotation/ping-pong/fill/indicator phase, frame
  // selection) keeps advancing regardless, so lifting the gate again reveals
  // whatever would otherwise already be showing. See luminaria_input.h.
  bool strips_enabled = luminaria_input_enabled();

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

  if (s_pingpong_enabled) {
    // Ping-pong position: bounces at either end instead of wrapping, unlike
    // the marquee rotation below. Reuses "ROT"'s own value as the step
    // interval (falling back to a sane default if it's currently 0, which
    // would otherwise just freeze the ball) rather than a separate setting.
    uint32_t interval_ms = s_current_frame.frame_rot_speed_ms > 0
                                ? s_current_frame.frame_rot_speed_ms
                                : PINGPONG_DEFAULT_STEP_MS;
    if ((t - s_pingpong_tick_us) >= (int64_t)interval_ms * 1000) {
      int32_t max_pos = (int32_t)RGB_STRIP_LED_COUNT - (int32_t)PINGPONG_BALL_SIZE;
      int32_t next = (int32_t)s_pingpong_pos + s_pingpong_dir;
      if (next < 0) {
        next = 0;
        s_pingpong_dir = 1;
      } else if (next > max_pos) {
        next = max_pos;
        s_pingpong_dir = -1;
      }
      s_pingpong_pos = (uint16_t)next;
      s_pingpong_tick_us = t;
    }
  } else if (s_stripcolor_enabled) {
    // Strip-color rotation: which s_stripcolor[] entry goes to which strip
    // shifts by one position, wrapping. Reuses "ROT"'s own value as the
    // interval, same fallback-if-zero pattern as ping-pong above.
    uint32_t interval_ms = s_current_frame.frame_rot_speed_ms > 0
                                ? s_current_frame.frame_rot_speed_ms
                                : STRIPCOLOR_DEFAULT_STEP_MS;
    if ((t - s_stripcolor_tick_us) >= (int64_t)interval_ms * 1000) {
      s_stripcolor_offset = (uint8_t)((s_stripcolor_offset + 1) % RGB_STRIP_COUNT);
      s_stripcolor_tick_us = t;
    }
  } else if (s_fill_enabled) {
    // Fill mode: light one more pixel every interval; once the whole strip
    // is lit, hold it for one interval then snap back to all-off and start
    // over. Reuses "ROT"'s own value as the interval, same fallback-if-zero
    // pattern as ping-pong/strip-color-rotate above.
    uint32_t interval_ms = s_current_frame.frame_rot_speed_ms > 0
                                ? s_current_frame.frame_rot_speed_ms
                                : FILL_DEFAULT_STEP_MS;
    if ((t - s_fill_tick_us) >= (int64_t)interval_ms * 1000) {
      s_fill_pos = (s_fill_pos >= RGB_STRIP_LED_COUNT) ? 0 : (uint16_t)(s_fill_pos + 1);
      s_fill_tick_us = t;
    }
  } else if (s_current_frame.frame_rot_speed_ms > 0 &&
             (t - s_rotate_tick_us) >= (int64_t)s_current_frame.frame_rot_speed_ms * 1000) {
    // Current frame's own rotation (marquee shift of the pixel buffer), in
    // whichever direction "INV" last left it.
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
  // strip-color-rotate mode is the one case that needs a different buffer
  // per strip instead of one buffer mirrored to all three (see below);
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
  } else if (s_stripcolor_enabled) {
    uint32_t brightness = s_current_frame.frame_brightness > 100 ? 100 : s_current_frame.frame_brightness;
    const uint8_t *channels[RGB_STRIP_COUNT];
    for (int i = 0; i < RGB_STRIP_COUNT; ++i) {
      uint32_t color = s_stripcolor[(i + s_stripcolor_offset) % RGB_STRIP_COUNT];
      uint8_t r = (uint8_t)((uint8_t)(color >> 16) * brightness / 100);
      uint8_t g = (uint8_t)((uint8_t)(color >> 8)  * brightness / 100);
      uint8_t b = (uint8_t)((uint8_t)(color)       * brightness / 100);
      fill_solid(s_stripcolor_buf[i], r, g, b);
      channels[i] = s_stripcolor_buf[i];
    }
    if (!strips_enabled) {
      for (int i = 0; i < RGB_STRIP_COUNT; ++i) {
        memset(s_stripcolor_buf[i], 0, sizeof(s_stripcolor_buf[i]));
      }
    }
    report_strip_result(rgb_strip_show_channels(channels, RGB_STRIP_BYTES_PER_STRIP));
    return;
  } else if (s_pingpong_enabled) {
    uint32_t brightness = s_current_frame.frame_brightness > 100 ? 100 : s_current_frame.frame_brightness;
    fill_pingpong(s_render_buf, brightness);
  } else if (s_fill_enabled) {
    uint32_t brightness = s_current_frame.frame_brightness > 100 ? 100 : s_current_frame.frame_brightness;
    fill_progressive(s_render_buf, brightness);
  } else {
    uint32_t brightness = s_current_frame.frame_brightness > 100 ? 100 : s_current_frame.frame_brightness;
    for (size_t i = 0; i < RGB_STRIP_LED_COUNT; ++i) {
      size_t src = (i + s_rotate_offset) % RGB_STRIP_LED_COUNT;
      for (int c = 0; c < 3; ++c) {
        s_render_buf[i * 3 + c] = (uint8_t)((s_current_frame.frame_data[src * 3 + c] * brightness) / 100);
      }
    }
  }

  if (!strips_enabled) {
    memset(s_render_buf, 0, sizeof(s_render_buf));
  }
  report_strip_result(rgb_strip_show(s_render_buf, sizeof(s_render_buf)));
}

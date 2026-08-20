#include <stdint.h>
#include <stdbool.h>

#include "frame_partition.h"
#include "rgb_strip.h"

/** @brief Frame structure */
typedef struct {
  uint8_t frame_data[FRAME_PARTITION_FRAME_SIZE]; /**< Current frame RGB data */
  uint32_t frame_num;           /**< Current frame number */
  uint32_t frame_blink_ms;      /**< Current frame blink duration in milliseconds */
  uint32_t frame_brightness;    /**< Current frame brightness level */
  uint32_t frame_rot_speed_ms;  /**< Current frame rotation speed in milliseconds */
} frame_t;

/** @brief Must comfortably fit the longest payload send_cmd() ever copies into it -- see its own doc comment for why this has to be a value, not a pointer. */
#define FRAME_CMD_PAYLOAD_MAX 32

typedef struct {
  char cmd[4];                          /**< Command string (e.g., "FRM", "BRI", "BLK", "ROT") */
  char payload[FRAME_CMD_PAYLOAD_MAX];  /**< Payload associated with the command, always NUL-terminated (empty string if none) */
} frame_cmd_t;

/** @brief Snapshot of frame_mngr's current display/loop state (e.g. for an SMS status report). */
typedef struct {
  uint16_t frame_num;             /**< Currently loaded frame number. */
  uint32_t brightness;            /**< 0-100. */
  uint32_t blink_ms;              /**< 0 = disabled. */
  uint32_t rotate_ms;             /**< 0 = disabled. */
  bool     rotate_reversed;       /**< true if rotation direction has been flipped via "INV". */
  bool     loop_enabled;          /**< true = background random-frame loop active, false = paused by a manual command (including ping-pong/strip-color-rotate/fill mode). */
  bool     pingpong_enabled;      /**< true = ping-pong mode active ("PPG1"). */
  uint32_t pingpong_ball_color;   /**< Packed 0xRRGGBB, set by "PPC". Meaningful regardless of pingpong_enabled -- retained across mode switches. Also the lit-pixel color for fill mode. */
  uint32_t pingpong_bg_color;     /**< Packed 0xRRGGBB, set by "PPK". Meaningful regardless of pingpong_enabled -- retained across mode switches. */
  bool     stripcolor_enabled;    /**< true = strip-color-rotate mode active ("SCR1"). */
  uint32_t stripcolor[RGB_STRIP_COUNT]; /**< Packed 0xRRGGBB per strip, set by "SCL". Meaningful regardless of stripcolor_enabled -- retained across mode switches. */
  bool     fill_enabled;          /**< true = fill mode active ("FIL1"). */
} frame_mngr_status_t;

/** @brief Initialize the frame manager, frame storage, and LED strips. */
void frame_mngr_init(void);

/** @brief Called with a human-readable message whenever a command is rejected. */
typedef void (*frame_mngr_error_cb_t)(const char *message);

/**
 * @brief Registers a callback for command-rejection diagnostics (e.g. to
 *        publish them back over MQTT so they're visible without serial
 *        console access -- see main.c). NULL disables it (the default);
 *        rejections are always logged locally via ESP_LOG regardless of
 *        whether a callback is set.
 * @note Called synchronously from whichever context rejected the command --
 *       frame_mngr_cmd_dispatch()'s caller for an internal-only command
 *       (e.g. "CON"/"DIS" arriving over MQTT; typically the event-loop
 *       task), or frame_mngr_task itself for a bad payload. Keep it quick
 *       and non-blocking, same constraint as a CELLULAR_EVENT handler.
 */
void frame_mngr_set_error_callback(frame_mngr_error_cb_t cb);

/**
 * @brief Best-effort snapshot of the current display/loop state.
 * @param out Destination; unmodified if NULL.
 * @note Reads frame_mngr_task's state directly from the caller's task, not
 *       queued through it -- safe since every field is a plain scalar, but
 *       the result can be a slightly inconsistent snapshot if a command is
 *       being processed at that exact instant. Fine for a human-readable
 *       status report; not intended for anything safety-critical.
 */
void frame_mngr_get_status(frame_mngr_status_t *out);

/**
 * @brief Handle a command received from the cellular component (MQTT or SMS).
 * @param cmd The command string (e.g., "FRM", "BRI", "BLK", "ROT").
 * @param payload The payload associated with the command.
 * @return true if the command was recognized, allowed (not internal-only),
 *         and had a valid payload -- i.e. it was accepted and queued for
 *         frame_mngr_task to apply. false if it was rejected (also reported
 *         via the error callback, see frame_mngr_set_error_callback()).
 *         Note this only reflects whether the command was accepted, not
 *         that frame_mngr_task has actually applied it yet.
 */
bool frame_mngr_cmd_dispatch(const char *cmd, const char *payload);

/**
 * @brief Notify the frame manager that the cellular/MQTT link just became
 *        ready. Purely lifts the disconnected-indicator overlay (solid
 *        yellow blink) -- it does not touch the background random-frame
 *        loop or a paused/manually-commanded frame, either of which
 *        continues running underneath exactly as it was.
 * @note Queued to frame_mngr_task, safe to call from any task (e.g. a
 *       CELLULAR_EVENT_READY handler on the event-loop task).
 */
void frame_mngr_set_link_up(void);

/**
 * @brief Notify the frame manager that the cellular/MQTT link was lost (or
 *        never established yet). Purely raises the disconnected-indicator
 *        overlay (solid yellow, 200ms blink) on top of whatever is currently
 *        showing, without resetting it -- the loop (if running) keeps
 *        picking new random frames in the background, and a paused/manual
 *        frame is left untouched; both simply reappear once
 *        frame_mngr_set_link_up() lifts the overlay again.
 * @note Queued to frame_mngr_task, safe to call from any task (e.g. a
 *       CELLULAR_EVENT_LOST handler on the event-loop task).
 */
void frame_mngr_set_link_down(void);
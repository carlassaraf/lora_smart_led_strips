/**
 * @file frame_mngr.h
 * @brief What the LED strips show. Every unit of an installation renders the
 *        same **scene** from the same **clock**, so they stay in step
 *        without exchanging pixels (docs/ARCHITECTURE.md §12.8, §12.10).
 *
 * - A scene is a complete display state plus the time it took effect
 *   (`t0`). Every animation (rotation, blink, ping-pong, fill, strip-color
 *   rotation, the loop's frame changes) is computed from `(scene, t0, now)`
 *   -- never stepped forward tick by tick -- so two units with the same scene
 *   and clock render identical pixels, and nothing drifts.
 * - Commands (FRM, BRI, ...) keep their meaning. They're applied as numbered
 *   **orders** with an apply time: frame_mngr_apply_order() computes the
 *   resulting state immediately (deterministically, evaluated at the apply
 *   time) and switches to it when the clock reaches that time.
 * - frame_state_t (scene + CLR snapshot + version) is what masters send to
 *   slaves over LoRa and publish over MQTT; frame_mngr_adopt_state() takes
 *   one in.
 *
 * The disconnected-indicator overlay (CON/DIS) stays local to each unit.
 */

#ifndef FRAME_MNGR_H
#define FRAME_MNGR_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#include "frame_partition.h"
#include "rgb_strip.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @name frame_scene_t.flags
 * @{ */
#define FRAME_SCENE_LOOP       0x01 /**< Background loop running (frame changes every 120 s) */
#define FRAME_SCENE_PINGPONG   0x02
#define FRAME_SCENE_STRIPCOLOR 0x04
#define FRAME_SCENE_FILL       0x08
/** @} */

/**
 * @brief One display state, anchored at `t0` (installation clock, ms).
 *        Packed: it travels over LoRa and MQTT as is (49 bytes).
 */
typedef struct __attribute__((packed)) {
  int64_t  t0_ms;              /**< When this scene took effect; anchor for every animation */
  uint16_t frame_num;          /**< Frame shown at t0 (the loop moves on from it) */
  uint8_t  brightness;         /**< 0..100 */
  uint32_t blink_ms;           /**< 0 = no blink */
  uint32_t rotate_ms;          /**< Step interval for rotation/ping-pong/fill/strip-color; 0 = no rotation */
  int8_t   rotate_dir;         /**< +1 / -1 (INV) */
  uint8_t  flags;              /**< FRAME_SCENE_* */
  uint16_t rotate_offset0;     /**< Rotation offset at t0 */
  uint16_t pingpong_pos0;      /**< Ping-pong position at t0 */
  int8_t   pingpong_dir0;      /**< Ping-pong direction at t0 */
  uint16_t fill_pos0;          /**< Fill count at t0 */
  uint8_t  stripcolor_offset0; /**< Strip-color offset at t0 */
  uint32_t ball_color;         /**< PPC, 0xRRGGBB (also fill color) */
  uint32_t bg_color;           /**< PPK, 0xRRGGBB */
  uint32_t stripcolor[RGB_STRIP_COUNT]; /**< SCL, 0xRRGGBB each */
} frame_scene_t;

/** @brief Everything needed to reproduce a unit's display exactly (103 bytes). */
typedef struct __attribute__((packed)) {
  uint32_t      version;    /**< Number of the last order applied; the newest state always wins */
  frame_scene_t cur;
  frame_scene_t prev;       /**< CLR snapshot (one level of undo) */
  uint8_t       prev_valid;
} frame_state_t;

/** @brief Snapshot of the current display state (for status reports). */
typedef struct {
  uint16_t frame_num;             /**< Frame showing right now. */
  uint32_t brightness;            /**< 0-100. */
  uint32_t blink_ms;              /**< 0 = disabled. */
  uint32_t rotate_ms;             /**< 0 = disabled. */
  bool     rotate_reversed;       /**< true if rotation direction has been flipped via "INV". */
  bool     loop_enabled;          /**< true = background loop active. */
  bool     pingpong_enabled;      /**< "PPG1" */
  uint32_t pingpong_ball_color;   /**< "PPC", 0xRRGGBB. Also the fill color. */
  uint32_t pingpong_bg_color;     /**< "PPK", 0xRRGGBB. */
  bool     stripcolor_enabled;    /**< "SCR1" */
  uint32_t stripcolor[RGB_STRIP_COUNT]; /**< "SCL", 0xRRGGBB per strip. */
  bool     fill_enabled;          /**< "FIL1" */
  uint32_t version;               /**< Last order applied. */
} frame_mngr_status_t;

/** @brief Called with a human-readable message whenever a command is rejected. */
typedef void (*frame_mngr_error_cb_t)(const char *message);

/**
 * @brief Called whenever a new state has been computed (from an order, a
 *        local command or an adopted state), with the time it takes effect.
 *        A master uses it to pass the state to its slaves before `at_ms`.
 * @note Runs on the caller's task, outside frame_mngr's lock.
 */
typedef void (*frame_mngr_state_cb_t)(const frame_state_t *state, int64_t at_ms);

/** @brief Clock source: installation time in ms. */
typedef int64_t (*frame_mngr_clock_fn_t)(void);

/** @brief Initialize frame storage, the LED strips and the render task. */
void frame_mngr_init(void);

/** @brief Installation clock used for rendering (default: ms since boot). */
void frame_mngr_set_clock(frame_mngr_clock_fn_t now_ms);

/** @brief Seed for the loop's frame picks; every unit of an installation must use the same (its installation number). */
void frame_mngr_set_seed(uint32_t seed);

/** @brief See frame_mngr_error_cb_t. NULL disables it. */
void frame_mngr_set_error_callback(frame_mngr_error_cb_t cb);

/** @brief See frame_mngr_state_cb_t. NULL disables it. */
void frame_mngr_set_state_callback(frame_mngr_state_cb_t cb);

/** @brief Current display state, evaluated now. */
void frame_mngr_get_status(frame_mngr_status_t *out);

/**
 * @brief Synchronously check a command without applying it (e.g. before an
 *        order is accepted). Internal-only commands (CON/DIS) are invalid.
 */
bool frame_mngr_cmd_validate(const char *cmd, const char *payload);

/**
 * @brief Apply one numbered order: a list of commands ("FRM5", "BRI70", ...)
 *        that take effect together at @p at_ms (installation clock).
 *
 * The resulting state is computed right away from the newest known state,
 * evaluated at @p at_ms, so it's identical on every unit that applies the
 * same orders. Invalid commands are skipped and reported; the version
 * still advances to @p version. The state callback fires with the result.
 */
void frame_mngr_apply_order(uint32_t version, int64_t at_ms, const char *const cmds[], size_t n_cmds);

/**
 * @brief Apply one command locally, effective now, as the next version
 *        (unprovisioned units, and SMS orders on a master without data).
 * @return true if the command was valid and applied.
 */
bool frame_mngr_cmd_dispatch(const char *cmd, const char *payload);

/**
 * @brief Take in a state computed elsewhere (from the master, a neighbour,
 *        or the retained MQTT scene), effective at @p at_ms. Ignored unless
 *        its version is newer than the newest known one.
 * @param notify Fire the state callback (a master passing it on to slaves).
 * @return true if adopted.
 */
bool frame_mngr_adopt_state(const frame_state_t *state, int64_t at_ms, bool notify);

/** @brief Newest known state (pending or current) and the time it takes/took effect. */
void frame_mngr_get_latest(frame_state_t *out, int64_t *at_ms);

/** @brief Version of the newest known state. */
uint32_t frame_mngr_version(void);

/**
 * @brief Lift the disconnected-indicator overlay (local to this unit).
 *        Queued, safe from any task.
 */
void frame_mngr_set_link_up(void);

/**
 * @brief Raise the disconnected-indicator overlay -- only before the link
 *        has ever come up since boot (later drops aren't shown on the LEDs).
 */
void frame_mngr_set_link_down(void);

#ifdef __cplusplus
}
#endif

#endif // FRAME_MNGR_H

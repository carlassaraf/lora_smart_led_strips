#include <stdint.h>
#include <stdbool.h>

#include "frame_partition.h"

/** @brief Frame structure */
typedef struct {
  uint8_t frame_data[FRAME_PARTITION_FRAME_SIZE]; /**< Current frame RGB data */
  uint32_t frame_num;           /**< Current frame number */
  uint32_t frame_blink_ms;      /**< Current frame blink duration in milliseconds */
  uint32_t frame_brightness;    /**< Current frame brightness level */
  uint32_t frame_rot_speed_ms;  /**< Current frame rotation speed in milliseconds */
} frame_t;

typedef struct {
  char cmd[4];                  /**< Command string (e.g., "FRM", "BRI", "BLK", "ROT") */
  void *payload;                /**< Payload associated with the command */
} frame_cmd_t;

/** @brief Initialize the frame manager, frame storage, and LED strips. */
void frame_mngr_init(void);

/**
 * @brief Handle a command received from the cellular component.
 * @param cmd The command string (e.g., "FRM", "BRI", "BLK", "ROT").
 * @param payload The payload associated with the command.
 */
void frame_mngr_cmd_dispatch(const char *cmd, const char *payload);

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
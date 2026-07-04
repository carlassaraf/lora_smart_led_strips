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

/** @brief Initialize the frame manager and storage */
void frame_mngr_init(void);

/**
 * @brief Handle a command received from the cellular component.
 * @param cmd The command string (e.g., "FRM", "BRI", "BLK", "ROT").
 * @param payload The payload associated with the command.
 */
void frame_mngr_cmd_dispatch(const char *cmd, const char *payload);
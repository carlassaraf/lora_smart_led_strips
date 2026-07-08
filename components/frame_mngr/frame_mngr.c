#include <stdlib.h>
#include <string.h>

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

/** @name Link-state defaults / timing
 * @{
 */
#define LINK_DOWN_BLINK_MS            200U    /**< Disconnected: yellow, blinking every 200ms. */
#define LINK_DOWN_TIMEOUT_MS          60000U  /**< How long to stay on the plain blink before falling back to the random-frame loop. */
#define LINK_DOWN_IDLE_ROTATE_MS      100U    /**< Rotation speed once the random-frame loop kicks in. */
#define LINK_DOWN_IDLE_SWITCH_MS      60000U  /**< How often the random-frame loop picks a new frame. */
#define LINK_DOWN_IDLE_EXCLUDE_FRAME  21U     /**< Never picked by the random-frame loop. */
#define LINK_UP_DEFAULT_FRAME         3U      /**< Connected default frame number. */
#define LINK_UP_DEFAULT_ROTATE_MS     100U    /**< Connected default rotation speed. */
#define RENDER_TICK_MS                100U    /**< Cadence of the render/timer step below. */
/** @} */

/** @brief Top-level connectivity state driving the disconnected/connected defaults. */
typedef enum {
  LINK_STATE_DOWN,      /**< Disconnected, showing the plain yellow blink. */
  LINK_STATE_DOWN_IDLE, /**< Disconnected for >= LINK_DOWN_TIMEOUT_MS, rotating through random frames. */
  LINK_STATE_UP,         /**< Connected. */
} link_state_t;

// Current frame structure -- base pattern + blink/brightness/rotation settings.
// Only ever touched from frame_mngr_task, so it needs no lock.
static frame_t s_current_frame = {0};
// Dispatch command queue
static QueueHandle_t s_cmd_queue = NULL;

static link_state_t s_link_state       = LINK_STATE_DOWN;
static int64_t       s_link_change_us   = 0; /**< When we entered s_link_state (DOWN/UP), or DOWN->DOWN_IDLE. */
static int64_t       s_frame_switch_us  = 0; /**< Last random-frame switch, DOWN_IDLE only. */
static int64_t       s_blink_toggle_us  = 0;
static bool          s_blink_on         = true;
static int64_t       s_rotate_tick_us   = 0;
static uint16_t      s_rotate_offset    = 0; /**< In LEDs, 0..RGB_STRIP_LED_COUNT-1. */
static uint8_t       s_render_buf[RGB_STRIP_BYTES_PER_STRIP];

// Frame manager task prototype
static void frame_mngr_task(void *arg);
// Dispatch command handlers
static void handle_frame_cmd(const char *payload);
static void handle_brightness_cmd(const char *payload);
static void handle_blink_cmd(const char *payload);
static void handle_rotate_cmd(const char *payload);
static void handle_link_up_cmd(const char *payload);
static void handle_link_down_cmd(const char *payload);
// Render/link-state helpers
static void render_tick(void);
static void reset_render_phase(void);
static void fill_solid(uint8_t *buf, uint8_t r, uint8_t g, uint8_t b);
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

static void send_cmd(const char *cmd, const char *payload) {
  frame_cmd_t cmd_data = {0};
  strncpy(cmd_data.cmd, cmd, sizeof(cmd_data.cmd) - 1);
  cmd_data.payload = (void *)payload;
  if (xQueueSend(s_cmd_queue, &cmd_data, 0) != pdTRUE) {
    ESP_LOGE(TAG, "Failed to send command '%s' to queue", cmd);
  }
}

void frame_mngr_cmd_dispatch(const char *cmd, const char *payload) {
  send_cmd(cmd, payload);
}

void frame_mngr_set_link_up(void) {
  send_cmd("CON", NULL);
}

void frame_mngr_set_link_down(void) {
  send_cmd("DIS", NULL);
}

static void frame_mngr_task(void *arg) {
  // Establish the disconnected default before the very first render tick.
  handle_link_down_cmd(NULL);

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
  int frame_num = atoi(payload);
  if (frame_num > 0 && frame_num <= frame_partition_frame_count()) {
    load_frame_or_warn((uint16_t)frame_num);
  } else {
    ESP_LOGW(TAG, "Invalid frame number: %d", frame_num);
  }
}

static void handle_brightness_cmd(const char *payload) {
  int val = atoi(payload);
  if (val < 0) val = 0;
  if (val > 100) val = 100;
  s_current_frame.frame_brightness = (uint32_t)val;
}

static void handle_blink_cmd(const char *payload) {
  int val = atoi(payload);
  if (val < 0) val = 0;
  s_current_frame.frame_blink_ms = (uint32_t)val;
  s_blink_on = true;
  s_blink_toggle_us = now_us();
}

static void handle_rotate_cmd(const char *payload) {
  int val = atoi(payload);
  if (val < 0) val = 0;
  s_current_frame.frame_rot_speed_ms = (uint32_t)val;
  s_rotate_tick_us = now_us();
}

/** @brief Applies the connected default: frame 3, 100ms rotation, no blink, 70% brightness. */
static void handle_link_up_cmd(const char *payload) {
  (void)payload;
  s_link_state = LINK_STATE_UP;
  s_link_change_us = now_us();
  load_frame_or_warn(LINK_UP_DEFAULT_FRAME);
  s_current_frame.frame_blink_ms     = 0;
  s_current_frame.frame_rot_speed_ms = LINK_UP_DEFAULT_ROTATE_MS;
  s_current_frame.frame_brightness   = 70;
  reset_render_phase();
}

/** @brief Applies the disconnected default: solid yellow, 200ms blink, no rotation. */
static void handle_link_down_cmd(const char *payload) {
  (void)payload;
  s_link_state = LINK_STATE_DOWN;
  s_link_change_us = now_us();
  s_current_frame.frame_num = 22; // hardcoded pattern, not read from partition -- 22 matches the old firmware's solid-yellow frame number
  fill_solid(s_current_frame.frame_data, 255, 255, 0); // yellow
  s_current_frame.frame_blink_ms     = LINK_DOWN_BLINK_MS;
  s_current_frame.frame_rot_speed_ms = 0;
  s_current_frame.frame_brightness   = 70;
  reset_render_phase();
}

static void reset_render_phase(void) {
  s_blink_on        = true;
  s_blink_toggle_us = now_us();
  s_rotate_offset   = 0;
  s_rotate_tick_us  = now_us();
}

static void fill_solid(uint8_t *buf, uint8_t r, uint8_t g, uint8_t b) {
  for (size_t i = 0; i < RGB_STRIP_LED_COUNT; ++i) {
    buf[i * 3 + 0] = b;
    buf[i * 3 + 1] = r;
    buf[i * 3 + 2] = g;
  }
}

static void load_frame_or_warn(uint16_t frame_num) {
  if (frame_partition_read(frame_num, s_current_frame.frame_data, sizeof(s_current_frame.frame_data)) == ESP_OK) {
    s_current_frame.frame_num = frame_num;
  } else {
    ESP_LOGE(TAG, "Failed to read frame %u from partition", (unsigned)frame_num);
  }
}

/** @brief Picks a random 1-indexed frame from the partition, excluding LINK_DOWN_IDLE_EXCLUDE_FRAME. */
static uint16_t pick_random_frame(void) {
  uint16_t cap = frame_partition_frame_count();
  if (cap == 0) return 0;
  if (cap == 1) return 1;
  uint16_t f;
  do {
    f = (uint16_t)(esp_random() % cap) + 1;
  } while (f == LINK_DOWN_IDLE_EXCLUDE_FRAME);
  return f;
}

/**
 * @brief Advances the blink/rotation/link-timeout timers and pushes the
 *        resulting frame out to the LED strips. Called once per
 *        frame_mngr_task loop iteration (every RENDER_TICK_MS).
 */
static void render_tick(void) {
  int64_t t = now_us();

  // Link-state timeouts: disconnected -> disconnected random-frame loop.
  if (s_link_state == LINK_STATE_DOWN &&
      (t - s_link_change_us) >= (int64_t)LINK_DOWN_TIMEOUT_MS * 1000) {
    s_link_state = LINK_STATE_DOWN_IDLE;
    load_frame_or_warn(pick_random_frame());
    s_current_frame.frame_blink_ms     = 0;
    s_current_frame.frame_rot_speed_ms = LINK_DOWN_IDLE_ROTATE_MS;
    s_frame_switch_us = t;
    reset_render_phase();
  } else if (s_link_state == LINK_STATE_DOWN_IDLE &&
             (t - s_frame_switch_us) >= (int64_t)LINK_DOWN_IDLE_SWITCH_MS * 1000) {
    load_frame_or_warn(pick_random_frame());
    s_frame_switch_us = t;
  }

  // Blink.
  if (s_current_frame.frame_blink_ms == 0) {
    s_blink_on = true;
  } else if ((t - s_blink_toggle_us) >= (int64_t)s_current_frame.frame_blink_ms * 1000) {
    s_blink_on = !s_blink_on;
    s_blink_toggle_us = t;
  }

  // Rotation (marquee shift of the pixel buffer).
  if (s_current_frame.frame_rot_speed_ms > 0 &&
      (t - s_rotate_tick_us) >= (int64_t)s_current_frame.frame_rot_speed_ms * 1000) {
    s_rotate_offset = (uint16_t)((s_rotate_offset + 1) % RGB_STRIP_LED_COUNT);
    s_rotate_tick_us = t;
  }

  // Compose: rotate + brightness, gated off entirely during a blink's "off" phase.
  if (!s_blink_on) {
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
    ESP_LOGW(TAG, "rgb_strip_show failed: %s", esp_err_to_name(err));
  }
}

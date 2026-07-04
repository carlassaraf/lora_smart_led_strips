#include "esp_log.h"
#include "frame_mngr.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

static const char *TAG = "FRAME_MNGR";

// Current frame structure
static frame_t s_current_frame = {0};
// Dispatch command queue
static QueueHandle_t s_cmd_queue = NULL;

// Frame manager task prototype
static void frame_mngr_task(void *arg);
// Dispatch command handlers
static void handle_frame_cmd(const char *payload);
static void handle_brightness_cmd(const char *payload);
static void handle_blink_cmd(const char *payload);
static void handle_rotate_cmd(const char *payload);

// Command dispatch table
static const struct {
  const char *cmd;
  void (*handler)(const char *payload);
} cmd_dispatch_table[] = {
  {"FRM", handle_frame_cmd},
  {"BRI", handle_brightness_cmd},
  {"BLK", handle_blink_cmd},
  {"ROT", handle_rotate_cmd}
};

void frame_mngr_init(void) {
  frame_partition_init();
  // Queue for dispatching commands to the frame manager task
  s_cmd_queue = xQueueCreate(10, sizeof(frame_cmd_t));
  xTaskCreate(frame_mngr_task, "frame_mngr_task", 4096, NULL, 5, NULL);
}

void frame_mngr_cmd_dispatch(const char *cmd, const char *payload) {
  // Push the command to the queue for processing in the frame manager task
  frame_cmd_t cmd_data = {0};
  strncpy(cmd_data.cmd, cmd, sizeof(cmd_data.cmd) - 1);
  cmd_data.cmd[sizeof(cmd_data.cmd) - 1] = '\0';
  cmd_data.payload = (void *)payload;
  // Send the command to the queue
  if (xQueueSend(s_cmd_queue, &cmd_data, 0) != pdTRUE) {
    ESP_LOGE(TAG, "Failed to send command to queue");
  }
}

static void frame_mngr_task(void *arg) {

  while(1) {
    frame_cmd_t cmd_data;
    if(xQueueReceive(s_cmd_queue, &cmd_data, 0) == pdTRUE) {
      // New command received, process it
      ESP_LOGI(TAG, "Received command: %s with payload: %s", cmd_data.cmd, (const char *)cmd_data.payload);
      for (size_t i = 0; i < sizeof(cmd_dispatch_table) / sizeof(cmd_dispatch_table[0]); ++i) {
        if (strncmp(cmd_data.cmd, cmd_dispatch_table[i].cmd, sizeof(cmd_data.cmd)) == 0) {
          cmd_dispatch_table[i].handler((const char *)cmd_data.payload);
          break;
        }
      }
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

/**
 * @brief Reads the frame data from the partition and updates the current frame structure.
 * @param payload The payload containing the frame number to read.
 */
static void handle_frame_cmd(const char *payload) {
  int frame_num = atoi(payload);
  if (frame_num > 0 && frame_num <= frame_partition_capacity()) {
    if (frame_partition_read(frame_num, s_current_frame.frame_data, sizeof(s_current_frame.frame_data)) == ESP_OK) {
      s_current_frame.frame_num = frame_num;
      ESP_LOGI(TAG, "Frame %d data read successfully", frame_num);
      ESP_LOG_BUFFER_HEXDUMP(TAG, s_current_frame.frame_data, sizeof(s_current_frame.frame_data), ESP_LOG_INFO);
    } else {
      ESP_LOGE(TAG, "Failed to read frame %d from partition", frame_num);
    }
  } else {
    ESP_LOGW(TAG, "Invalid frame number: %d", frame_num);
  }
}

static void handle_brightness_cmd(const char *payload) {

}

static void handle_blink_cmd(const char *payload) {

}

static void handle_rotate_cmd(const char *payload) {

}
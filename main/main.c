#include "esp_log.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "cellular.h"
#include "frame_partition.h"

static void on_cellular_event(void *arg, esp_event_base_t base, int32_t id, void *event_data);

void app_main(void)
{
  const cellular_config_t config = {
    .apn        = CONFIG_CELLULAR_APN,
    .mqtt_uri   = CONFIG_CELLULAR_MQTT_URI,
    .client_id  = CONFIG_CELLULAR_MQTT_CLIENT_ID,
    .sub_topic  = CONFIG_CELLULAR_MQTT_SUB_TOPIC,
    .pub_topic  = CONFIG_CELLULAR_MQTT_PUB_TOPIC,
    .username   = CONFIG_CELLULAR_MQTT_USERNAME,
    .password   = CONFIG_CELLULAR_MQTT_PASSWORD,
  };
  cellular_init(&config);
  frame_partition_init();
  esp_event_handler_register(CELLULAR_EVENT, ESP_EVENT_ANY_ID, on_cellular_event, NULL);
}

/**
 * @brief Handle events posted by the cellular component.
 * @param arg Unused (esp_event signature).
 * @param base Unused (esp_event signature).
 * @param id The event ID (esp_event signature).
 * @param event_data The event data (esp_event signature).
 * @note This handler runs on the default esp_event loop task, so it must not block for long periods of time. 
 * It is safe to call cellular_mqtt_publish() from this handler
 */
static void on_cellular_event(void *arg, esp_event_base_t base, int32_t id, void *event_data)
{
  switch (id) {
    case CELLULAR_EVENT_READY:
      break;
    case CELLULAR_EVENT_LOST:
      break;
    case CELLULAR_EVENT_MQTT_DATA: {
      cellular_mqtt_data_t *msg = (cellular_mqtt_data_t *)event_data;
      ESP_LOGI("CELLULAR", "MQTT message received on topic %s: %s", msg->topic, msg->payload);
      // Echo the received message back to the broker on the configured publish topic
      cellular_mqtt_publish(CONFIG_CELLULAR_MQTT_PUB_TOPIC, msg->payload, 0, false);
      // Handle the received message
      if(!strcmp(msg->topic, CONFIG_CELLULAR_MQTT_SUB_TOPIC)) {
        // The message is some command or frame to render
        ESP_LOGI("CELLULAR", "Processing message: %s", msg->payload);
        // Look for FRAME prefix in the payload to determine if it's a frame to render
        if (strncmp(msg->payload, "FRAME", 5) == 0) {
          // Extract the frame number from the payload
          int frame_num = atoi(msg->payload + 5);
          ESP_LOGI("CELLULAR", "Frame number extracted: %d, Frame capacity: %d", frame_num, frame_partition_capacity());
          // Validate the frame number
          if (frame_num > 0 && frame_num <= frame_partition_capacity()) {
            uint8_t frame_data[FRAME_PARTITION_FRAME_SIZE];
            // Read the frame data from the partition
            if (frame_partition_read(frame_num, frame_data, sizeof(frame_data)) == ESP_OK) {
              // Here you would send the frame_data to the LED strip or other display
              ESP_LOGI("CELLULAR", "Frame %d data read successfully", frame_num);
              ESP_LOG_BUFFER_HEXDUMP("CELLULAR", frame_data, sizeof(frame_data), ESP_LOG_INFO);
            } else {
              ESP_LOGE("CELLULAR", "Failed to read frame %d from partition", frame_num);
            }
            // Add your message processing logic here
          } else {
            ESP_LOGW("CELLULAR", "Received message on unexpected topic: %s", msg->topic);
          }
        }
        // Handle other types of messages here if needed
      }
      break;
    }
    case CELLULAR_EVENT_ERROR:
        break;
  }
}
#include <string.h>

#include "esp_log.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "cellular.h"
#include "frame_mngr.h"
#include "power_sense.h"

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
  frame_mngr_init();
  power_sense_init();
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
      frame_mngr_set_link_up();
      break;
    case CELLULAR_EVENT_LOST:
      frame_mngr_set_link_down();
      break;
    case CELLULAR_EVENT_MQTT_DATA: {
      cellular_mqtt_data_t *msg = (cellular_mqtt_data_t *)event_data;
      ESP_LOGI("CELLULAR", "MQTT message received on topic %s: %s", msg->topic, msg->payload);
      // Echo the received message back to the broker on the configured publish topic
      cellular_mqtt_publish(CONFIG_CELLULAR_MQTT_PUB_TOPIC, msg->payload, 0, false);
      // First three characters of the topic are the command, e.g., "FRM", "BRI", "BLK", "ROT", rest is payload
      char cmd[4] = {0}; char *payload = NULL;
      strncpy(cmd, msg->payload, sizeof(cmd) - 1);
      cmd[sizeof(cmd) - 1] = '\0'; payload = msg->payload + 3; // Skip the command part
      if (strcmp(cmd, "STA") == 0) {
        // "STA"(T): publish a full system status report instead of a frame command
        cellular_publish_status();
      } else {
        frame_mngr_cmd_dispatch(cmd, payload);
      }
      }
      break;
    case CELLULAR_EVENT_ERROR:
        break;
  }
}
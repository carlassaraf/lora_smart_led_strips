#include <string.h>
#include <stdio.h>

#include "esp_log.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "cellular.h"
#include "frame_mngr.h"
#include "power_sense.h"
#include "temp_sense.h"
#include "aht10_sense.h"
#include "led_indicator.h"
#include "luminaria_input.h"
#include "identity.h"
#include "rgb_strip.h"
#include "sx127x.h"
#include "frame_partition.h"

static void on_cellular_event(void *arg, esp_event_base_t base, int32_t id, void *event_data);
static void on_frame_mngr_error(const char *message);

/** @brief `id check`: the RFM95 answers on SPI with the expected version. */
static bool check_radio(char *detail, size_t len)
{
  uint8_t v = sx127x_read_version();
  snprintf(detail, len, "version=0x%02x", v);
  return v == SX127X_EXPECTED_VERSION;
}

/** @brief `id check`: a valid frames image is active. */
static bool check_frames(char *detail, size_t len)
{
  snprintf(detail, len, "count=%u version=%lu crc=%08lx slot=%u", frame_partition_frame_count(),
           (unsigned long)frame_partition_version(), (unsigned long)frame_partition_crc(),
           frame_partition_active_slot());
  return frame_partition_frame_count() > 0;
}

void app_main(void)
{
  identity_init(); // first: everything below depends on who this unit is
  rgb_strip_set_physical_led_count(identity_led_count());
  sx127x_init();
  identity_register_check("radio", check_radio);
  identity_register_check("frames", check_frames);

  const cellular_config_t config = {
    .apn          = CONFIG_CELLULAR_APN,
    .mqtt_uri     = CONFIG_CELLULAR_MQTT_URI,
    .client_id    = CONFIG_DEVICE_ID,
    .device_label = CONFIG_DEVICE_ID,
    .sub_topics   = { CONFIG_CELLULAR_MQTT_SUB_TOPIC },
    .pub_topic    = CONFIG_CELLULAR_MQTT_PUB_TOPIC,
    .username     = CONFIG_CELLULAR_MQTT_USERNAME,
    .password     = CONFIG_CELLULAR_MQTT_PASSWORD,
  };
  cellular_init(&config);
  luminaria_input_init(); // before frame_mngr/led_indicator, both gate their output on it
  frame_mngr_init();
  frame_mngr_set_error_callback(on_frame_mngr_error);
  power_sense_init();
  temp_sense_init(power_sense_get_adc_handle()); // shares power_sense's ADC1 unit -- see power_sense_get_adc_handle()
  aht10_sense_init();
  esp_event_handler_register(CELLULAR_EVENT, ESP_EVENT_ANY_ID, on_cellular_event, NULL);
  led_indicator_init();
}

/**
 * @brief Publishes rejected-command diagnostics (bad payload, or an
 *        internal-only command like CON/DIS arriving over MQTT) back to the
 *        log topic, so they're visible to whatever's monitoring it without
 *        needing serial console access.
 * @note Called synchronously from frame_mngr -- either the event-loop task
 *       (for a synchronously-rejected command) or frame_mngr_task (for a bad
 *       payload); cellular_mqtt_publish() is safe from any task.
 */
static void on_frame_mngr_error(const char *message)
{
  cellular_mqtt_publish(CONFIG_CELLULAR_MQTT_PUB_TOPIC, message, 0, false);
}

/** @brief Human-readable name for a command code, for the received-command log line. */
static const char *cmd_description(const char *cmd)
{
  if (strcmp(cmd, "FRM") == 0) return "load frame";
  if (strcmp(cmd, "BRI") == 0) return "set brightness";
  if (strcmp(cmd, "BLK") == 0) return "set blink interval";
  if (strcmp(cmd, "ROT") == 0) return "set rotation speed";
  if (strcmp(cmd, "INV") == 0) return "invert rotation direction";
  if (strcmp(cmd, "AUT") == 0) return "resume automatic loop";
  if (strcmp(cmd, "CLR") == 0) return "restore previous scenario";
  if (strcmp(cmd, "STA") == 0) return "status request";
  if (strcmp(cmd, "NET") == 0) return "enable/disable data connection";
  if (strcmp(cmd, "PPG") == 0) return "enable/disable ping-pong mode";
  if (strcmp(cmd, "PPC") == 0) return "set ping-pong ball color";
  if (strcmp(cmd, "PPK") == 0) return "set ping-pong background color";
  if (strcmp(cmd, "OUT") == 0) return "set LED output state";
  if (strcmp(cmd, "OVR") == 0) return "override enable-input gate";
  if (strcmp(cmd, "SCR") == 0) return "enable/disable strip-color-rotate mode";
  if (strcmp(cmd, "SCL") == 0) return "set strip colors";
  if (strcmp(cmd, "FIL") == 0) return "enable/disable fill mode";
  return "unknown command";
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
      // Published every time this fires (including the extra resubscribe caused by
      // cellular's own "MQTT connected" SMS, see cellular.c) -- cheap and always
      // accurate, so no need to gate it: this is the signal that commands can be sent.
      cellular_mqtt_publish(CONFIG_CELLULAR_MQTT_PUB_TOPIC, "Connected and ready for commands", 0, false);
      break;
    case CELLULAR_EVENT_LOST:
      frame_mngr_set_link_down();
      break;
    case CELLULAR_EVENT_MQTT_DATA: {
      cellular_mqtt_data_t *msg = (cellular_mqtt_data_t *)event_data;
      if (msg->retained) break; // a retained command is stale, never a live order
      ESP_LOGI("CELLULAR", "MQTT message received on topic %s: %s", msg->topic, msg->payload);
      // First three characters of the payload are the command, e.g., "FRM", "BRI", "BLK", "ROT", rest is payload
      char cmd[4] = {0}; char *payload = NULL;
      strncpy(cmd, msg->payload, sizeof(cmd) - 1);
      cmd[sizeof(cmd) - 1] = '\0'; payload = msg->payload + 3; // Skip the command part
      // Log a human-readable description of the received command to the log topic
      char log_msg[96];
      if (payload[0] != '\0') {
        snprintf(log_msg, sizeof(log_msg), "Received command: %s ('%s') with value '%s'", cmd_description(cmd), cmd, payload);
      } else {
        snprintf(log_msg, sizeof(log_msg), "Received command: %s ('%s')", cmd_description(cmd), cmd);
      }
      cellular_mqtt_publish(CONFIG_CELLULAR_MQTT_PUB_TOPIC, log_msg, 0, false);
      if (strcmp(cmd, "STA") == 0) {
        // "STA"(T): publish a full system status report instead of a frame command
        cellular_publish_status();
      } else if (strcmp(cmd, "NET") == 0) {
        // "NET0"/"NET1": drop/resume the data connection itself -- see cellular_set_data_enabled().
        // Re-enabling ("NET1") after a lockdown can only ever actually arrive over SMS, since
        // there's no MQTT to receive it on once disabled -- this branch mainly serves "NET0".
        if (!cellular_handle_net_cmd(payload)) {
          char err_msg[64];
          snprintf(err_msg, sizeof(err_msg), "Rejected NET payload '%s' (must be 0 or 1)", payload[0] ? payload : "(null)");
          cellular_mqtt_publish(CONFIG_CELLULAR_MQTT_PUB_TOPIC, err_msg, 0, false);
        }
      } else if (strcmp(cmd, "OUT") == 0) {
        if (!led_indicator_handle_cmd(payload)) {
          char err_msg[64];
          snprintf(err_msg, sizeof(err_msg), "Rejected OUT payload '%s' (must be 0 or 1)", payload[0] ? payload : "(null)");
          cellular_mqtt_publish(CONFIG_CELLULAR_MQTT_PUB_TOPIC, err_msg, 0, false);
        }
      } else if (strcmp(cmd, "OVR") == 0) {
        if (!luminaria_input_handle_cmd(payload)) {
          char err_msg[64];
          snprintf(err_msg, sizeof(err_msg), "Rejected OVR payload '%s' (must be 0 or 1)", payload[0] ? payload : "(null)");
          cellular_mqtt_publish(CONFIG_CELLULAR_MQTT_PUB_TOPIC, err_msg, 0, false);
        }
      } else {
        frame_mngr_cmd_dispatch(cmd, payload);
      }
      }
      break;
    case CELLULAR_EVENT_ERROR:
        break;
  }
}
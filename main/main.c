#include "esp_log.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "cellular.h"

void app_main(void)
{
  const cellular_config_t config = {
    .apn        = CONFIG_CELLULAR_APN,
    .mqtt_uri   = CONFIG_CELLULAR_MQTT_URI,
    .client_id  = CONFIG_CELLULAR_MQTT_CLIENT_ID,
    .topic      = CONFIG_CELLULAR_MQTT_TOPIC,
    .username   = CONFIG_CELLULAR_MQTT_USERNAME,
    .password   = CONFIG_CELLULAR_MQTT_PASSWORD,
  };
  cellular_init(&config);
}
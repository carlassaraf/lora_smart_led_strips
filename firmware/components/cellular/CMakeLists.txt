idf_component_register(SRCS "cellular.c"
                        INCLUDE_DIRS "include"
                        REQUIRES esp_modem mqtt esp_event esp_netif lwip esp_driver_gpio frame_mngr frame_partition power_sense led_indicator temp_sense aht10_sense luminaria_input esp_app_format)

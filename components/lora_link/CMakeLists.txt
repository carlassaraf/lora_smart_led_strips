idf_component_register(SRCS "lora_link.c"
                        INCLUDE_DIRS "include"
                        REQUIRES sx127x frame_mngr esp_event esp_timer nvs_flash mbedtls console)

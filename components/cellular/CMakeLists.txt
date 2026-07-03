idf_component_register(SRCS "cellular.c"
                        INCLUDE_DIRS "include"
                        REQUIRES esp_modem mqtt esp_event esp_netif driver)

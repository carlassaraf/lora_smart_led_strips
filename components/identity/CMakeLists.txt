idf_component_register(SRCS "identity.c"
                        INCLUDE_DIRS "include"
                        REQUIRES nvs_flash console esp_timer esp_hw_support esp_system esp_app_format)

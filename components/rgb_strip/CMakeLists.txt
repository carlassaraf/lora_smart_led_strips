idf_component_register(SRCS "rgb_strip.c" "led_strip_encoder.c"
                    INCLUDE_DIRS "include"
                    PRIV_INCLUDE_DIRS "."
                    REQUIRES esp_driver_rmt)

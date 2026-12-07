idf_component_register(SRCS "aht10_sense.c"
                        INCLUDE_DIRS "include"
                        REQUIRES aht i2cdev esp_timer)

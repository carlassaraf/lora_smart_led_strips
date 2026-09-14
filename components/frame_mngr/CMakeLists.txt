idf_component_register(SRCS "frame_mngr.c"
                    INCLUDE_DIRS "include"
                    REQUIRES "frame_partition" "rgb_strip" "esp_timer" "luminaria_input")

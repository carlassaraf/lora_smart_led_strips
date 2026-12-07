idf_component_register(SRCS "frame_partition.c"
                        INCLUDE_DIRS "include"
                        REQUIRES esp_partition nvs_flash esp_rom)

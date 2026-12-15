idf_component_register(SRCS "app_core.c"
                       INCLUDE_DIRS "include"
                       REQUIRES board_extras sfx esp_driver_gpio nvs_flash)

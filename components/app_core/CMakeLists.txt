idf_component_register(SRCS "app_core.c" "panel.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "."
                       REQUIRES board_extras sfx
                       PRIV_REQUIRES sysconf net ble_link storage esp_driver_gpio nvs_flash)

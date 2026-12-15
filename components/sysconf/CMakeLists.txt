idf_component_register(SRCS "sysconf.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES board_extras sfx nvs_flash esp_timer esp_app_format)

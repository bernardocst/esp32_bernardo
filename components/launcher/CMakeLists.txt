idf_component_register(SRCS "launcher.c"
                       INCLUDE_DIRS "include"
                       REQUIRES app_core
                       PRIV_REQUIRES sfx esp_timer)

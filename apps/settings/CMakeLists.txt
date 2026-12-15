idf_component_register(SRCS "settings.c"
                       PRIV_REQUIRES app_core sysconf net ble_link board_extras sfx ui_kit
                                     esp_timer esp_psram spi_flash esp_app_format esp_hw_support)

if(APP_SELFTEST)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE APP_SELFTEST)
endif()

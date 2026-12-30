idf_component_register(SRCS "main.c"
                       EMBED_FILES "../../assets/startup.wav"
                       PRIV_REQUIRES app_core launcher visor hello watchface paint level soundboard tiltrush settings files recorder net ble_link sfx sysconf)

if(APP_SELFTEST)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE APP_SELFTEST)
endif()

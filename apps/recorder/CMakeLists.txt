idf_component_register(SRCS "recorder.c"
                       PRIV_REQUIRES app_core storage sfx ui_kit vfs)

if(APP_SELFTEST)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE APP_SELFTEST)
endif()

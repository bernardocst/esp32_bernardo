idf_component_register(SRCS "main.c"
                       PRIV_REQUIRES app_core launcher hello watchface paint level soundboard tiltrush)

if(APP_SELFTEST)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE APP_SELFTEST)
endif()

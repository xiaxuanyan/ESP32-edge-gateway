idf_component_register(
    SRCS
        "config.c"
    INCLUDE_DIRS
        "."
    REQUIRES
        esp_event freertos app_config
)
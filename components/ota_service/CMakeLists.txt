idf_component_register(
    SRCS
        "ota_service.c"
    INCLUDE_DIRS
        "."
    REQUIRES
        esp_event freertos config
)

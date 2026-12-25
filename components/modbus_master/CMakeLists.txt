idf_component_register(
    SRCS
        "modbus_master.c"
    INCLUDE_DIRS
        "."
    REQUIRES
        esp_event freertos app_config
)
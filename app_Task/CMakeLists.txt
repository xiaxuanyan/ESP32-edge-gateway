idf_component_register(
    SRCS
        "app_task.c"
    INCLUDE_DIRS
        "."
    REQUIRES
        esp_event freertos config
)

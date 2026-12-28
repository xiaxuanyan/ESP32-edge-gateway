idf_component_register(
    SRCS
        "storage_buf.c"
    INCLUDE_DIRS
        "."
    REQUIRES
        esp_event freertos config esp_partition
)

idf_component_register(
    SRCS
        "main.c"
    REQUIRES
        esp_event freertos config
    PRIV_REQUIRES
        net_wifi nvs_flash mqtt_service
)

idf_component_register(
    SRCS
        "net_wifi.c"
    INCLUDE_DIRS
        "."
    REQUIRES
        esp_event freertos config
    PRIV_REQUIRES
        esp_wifi esp_netif
)

option(GATEWAY_MODBUS_TEST "Run the Modbus RTU bench test instead of the gateway" OFF)
if(GATEWAY_MODBUS_TEST)
    set(app_entry "modbus_test.c")
else()
    set(app_entry "main.c")
endif()

idf_component_register(
    SRCS
        "${app_entry}"
    REQUIRES
        esp_event freertos config
    PRIV_REQUIRES
        net_wifi nvs_flash mqtt_service modbus_master
)

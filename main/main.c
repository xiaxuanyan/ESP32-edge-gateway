#include <stdio.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#include "esp_log.h"
#include "nvs_flash.h"

#include "net_wifi.h"

static const char *const TAG = "gateway";

void app_main(void)
{
    ESP_LOGI(TAG, "Gateway application started");

    /* 初始化 NVS */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    /* 初始化 WiFi */
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(net_wifi_init_sta());
    if (net_wifi_wait_connected(10000)) {
        ESP_LOGI(TAG, "wifi 连接成功，等待mqtt");
    } else {
        ESP_LOGW(TAG, "WiFi连接超时");
    }
}

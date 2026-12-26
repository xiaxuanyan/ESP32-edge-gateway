#include <stdio.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#include "esp_log.h"
#include "nvs_flash.h"

#include "net_wifi.h"
#include "mqtt_service.h"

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

    ESP_LOGI(TAG, "WiFi连接成功，开始连接MQTT");

    /* 启动 MQTT */
    ESP_ERROR_CHECK(mqtt_service_start());

    /* 等待 MQTT 连接 */
    if (!mqtt_service_wait_connected(10000)) {
        ESP_LOGW(TAG, "MQTT连接超时");
        return;
    }

    ESP_LOGI(TAG, "MQTT连接成功，开始测试发布");

    /* 测试 QoS 1 同步发布 */
    esp_err_t pub_ret = mqtt_service_publish_sync(
        "gateway/test",
        "{\"temperature\":25.6,\"humidity\":60}",
        5000
    );

    /* 判断服务器是否应答 */
    if (pub_ret == ESP_OK) {
        ESP_LOGI(TAG, "服务器应答成功，数据发送完成");
    } else {
        ESP_LOGE(TAG, "发布失败: %s", esp_err_to_name(pub_ret));
    }
}

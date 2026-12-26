#include "net_wifi.h"
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_log.h"
#include "esp_bit_defs.h"
#include "my_config.h"

static const char *TAG = "NET_WIFI";
static EventGroupHandle_t s_wifi_event_group = NULL;

/* EventGroup 中的“已连上 Wi-Fi 并拿到 IP”标志位 */
#define WIFI_CONNECTED_BIT BIT0

/* 第一部分：系统有 Wi-Fi 消息时自动调用的回调（只留最基础的 3 件事） */
static void wifi_event_handler(void *arg,
                               esp_event_base_t event_base,
                               int32_t event_id,
                               void *event_data)
{
    //WiFi类别事件STA模式启动成功，进行连接WiFi
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        ESP_ERROR_CHECK(esp_wifi_connect());                                    // 网卡就绪 → 去连 Wi-Fi（发起WiFi连接）
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        /* 【新增】取出断开原因码 + 清除在线标志位 */
        const wifi_event_sta_disconnected_t *event =(const wifi_event_sta_disconnected_t *)event_data;
        xEventGroupClearBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
        ESP_LOGW(TAG, "disconnected (reason=%u), retry...", (unsigned int)event->reason);
        esp_wifi_connect();                                           // 断开了 → 重连
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = (const ip_event_got_ip_t *)event_data;
        ESP_LOGI(TAG, "got ip: " IPSTR, IP2STR(&event->ip_info.ip));
        /* 【新增】点亮“已联网”标志位，唤醒正在等待的任务 */
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);    // 拿到 IP → 打印出来！
    }
}

/* 第二部分：开机启动 Wi-Fi（纯最基础的 6 步） */
esp_err_t net_wifi_init_sta(void)
{
        /* 【新增】防止重复初始化 + 真正创建事件标志组 */
    if (s_wifi_event_group != NULL) {
        return ESP_OK;
    }
    s_wifi_event_group = xEventGroupCreate();
    if (s_wifi_event_group == NULL) {
        return ESP_ERR_NO_MEM;
    }
    ESP_ERROR_CHECK(esp_netif_init());                                                    // 1. 开 TCP/IP 协议栈
    ESP_ERROR_CHECK(esp_event_loop_create_default());                                     // 2. 开系统事件循环
    //创建默认的 Wi-Fi STA（站点模式）网络接口
    if(esp_netif_create_default_wifi_sta() == NULL) {
        return ESP_FAIL;
    }                                                                                      // 3. 建 STA 网卡
    //使用默认参数填充 Wi-Fi 驱动配置结构体
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));                                                 // 4. 初始化 Wi-Fi 驱动

    /* 5. 注册回调：监听 Wi-Fi 事件 和 拿到 IP 事件 */
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    /* 6. 填账号密码 → 选 STA 模式 → 写入配置 → 启动 */
    wifi_config_t wifi_config = {
        .sta = {
            .ssid = CONFIG_GATEWAY_WIFI_SSID,
            .password = CONFIG_GATEWAY_WIFI_PASSWORD,
        },
    };
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_max_tx_power(40);  // 把发射功率调到最大，单位 dBm

    return ESP_OK;
}

/*判断是否触发了WiFi是否连接成功标记*/
bool net_wifi_is_connected(void)
{
    if (s_wifi_event_group == NULL) {
        return false;
    }
    return (xEventGroupGetBits(s_wifi_event_group) & WIFI_CONNECTED_BIT) != 0;
}

/* 阻塞等待连上 Wi-Fi 并拿到 IP（或超过 timeout_ms 超时返回 false） */
bool net_wifi_wait_connected(uint32_t timeout_ms)
{
    if (s_wifi_event_group == NULL) {
        return false;
    }
    EventBits_t bits = xEventGroupWaitBits(s_wifi_event_group,
                                           WIFI_CONNECTED_BIT,
                                           pdFALSE,
                                           pdFALSE,
                                           pdMS_TO_TICKS(timeout_ms));
    return (bits & WIFI_CONNECTED_BIT) != 0;
}
#include "mqtt_service.h"
#include "mqtt_client.h"    // esp_mqtt_* 函数和 MQTT_EVENT_* 常量
#include "esp_log.h"
#include "esp_bit_defs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_err.h"
#include "esp_event.h"
#include "my_config.h"         // Wi-Fi SSID、密码和 MQTT Broker URI

#define MQTT_CONNECTED_BIT BIT0   // “MQTT 已在线”标志位
#define MQTT_PUBACK_BIT    BIT1   // 刚收到服务器 PUBACK 回执
#define MQTT_DISCONN_BIT   BIT2   // 中途断开连接

static const char *TAG = "MQTT_SVC";
static esp_mqtt_client_handle_t s_client = NULL;        //初始化完成标志

static EventGroupHandle_t s_mqtt_event_group = NULL;    // MQTT 状态事件标志组
static SemaphoreHandle_t s_pub_mutex = NULL;            // 发布互斥锁，避免多任务同时发包导致底层出错
static volatile int s_last_acked_msg_id = -1;           // 回调最新签收的消息编号（用于 QoS 1 发布后等待 PUBACK 回执）

static void mqtt_event_handler(void *handler_args,
                               esp_event_base_t base,
                               int32_t event_id,
                               void *event_data)
{
    (void)handler_args;
    (void)base;

    esp_mqtt_event_handle_t event = (esp_mqtt_event_handle_t)event_data;
    esp_mqtt_client_handle_t client = event->client;

    if (event_id == MQTT_EVENT_CONNECTED) {
        ESP_LOGI(TAG, "MQTT连接成功!");

        /* 点亮“MQTT 已在线”标志位，唤醒正在等待的任务 */
        xEventGroupSetBits(s_mqtt_event_group, MQTT_CONNECTED_BIT);

        /* 由外部调 mqtt_service_publish() 发真实/动态数据；
         * 保留订阅：每次连上/断线重连后自动重新订阅指令主题
         */
        esp_mqtt_client_subscribe(client, "gateway/cmd", 1);

    } else if (event_id == MQTT_EVENT_DISCONNECTED) {
        /* 灭掉“MQTT 已在线”标志位 */
        xEventGroupClearBits(s_mqtt_event_group, MQTT_CONNECTED_BIT);
        ESP_LOGW(TAG, "MQTT 断开");
        xEventGroupSetBits(s_mqtt_event_group, MQTT_DISCONN_BIT);  // 中途断线立刻叫醒等回执的任务

    } else if (event_id == MQTT_EVENT_PUBLISHED) {
        /* QoS 1 收到服务器 PUBACK 回执时触发（打印对应的消息编号 msg_id） */
        ESP_LOGI(TAG, "MQTT publish ack, msg_id=%d", event->msg_id);
        s_last_acked_msg_id = event->msg_id;                         // 写下签收编号
        xEventGroupSetBits(s_mqtt_event_group, MQTT_PUBACK_BIT);     // 点亮回执位唤醒发布任务
        //收到订阅主题的消息
    } else if (event_id == MQTT_EVENT_DATA) {
        ESP_LOGI(TAG, "recv topic=%.*s, data=%.*s",
                 event->topic_len, event->topic,
                 event->data_len, event->data);

    } else if (event_id == MQTT_EVENT_ERROR) {
        /* 出错时打印底层错误类型和 socket errno，方便一秒排错 */
        ESP_LOGE(TAG, "MQTT_EVENT_ERROR");
        if (event->error_handle != NULL) {
            ESP_LOGE(TAG, "error_type=%d, sock_errno=%d",
                     event->error_handle->error_type,
                     event->error_handle->esp_transport_sock_errno);
        }
    }
}

/* 初始化并启动 MQTT 客户端 */
esp_err_t mqtt_service_start(void)
{
    /* 防重复初始化 + 创建 MQTT 状态事件标志组 */
    if (s_client != NULL) {
        return ESP_OK;
    }
    s_mqtt_event_group = xEventGroupCreate();
    if (s_mqtt_event_group == NULL) {
        return ESP_ERR_NO_MEM;
    }
     /* 创建同步发送互斥锁 */
    s_pub_mutex = xSemaphoreCreateMutex();
    if (s_pub_mutex == NULL) {
        vEventGroupDelete(s_mqtt_event_group);
        s_mqtt_event_group = NULL;
        return ESP_ERR_NO_MEM;
    }

    /* 指向电脑的局域网 IP 和 1883 端口 */
    esp_mqtt_client_config_t mqtt_cfg = {
        .broker.address.uri = GATEWAY_MQTT_BROKER_URI,
    };

    /* 按配置创建客户端句柄 */
    s_client = esp_mqtt_client_init(&mqtt_cfg);

    /* 注册回调函数（监听所有 MQTT 事件） */
    esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL);

    /* 启动连接（底层断线会自动重连） */
    ESP_ERROR_CHECK(esp_mqtt_client_start(s_client));

    return ESP_OK;
}

/* 读取事件组中已在线标志位 */
bool mqtt_service_is_connected(void)
{
    if (s_mqtt_event_group == NULL) {
        return false;
    }
    return (xEventGroupGetBits(s_mqtt_event_group) & MQTT_CONNECTED_BIT) != 0;
}
/* 初始化后连接成功或者超时 */
bool mqtt_service_wait_connected(uint32_t timeout_ms)
{
    if (s_mqtt_event_group == NULL) {
        return false;
    }
    EventBits_t bits = xEventGroupWaitBits(s_mqtt_event_group,
                                           MQTT_CONNECTED_BIT,
                                           pdFALSE,
                                           pdFALSE,
                                           pdMS_TO_TICKS(timeout_ms));
    return (bits & MQTT_CONNECTED_BIT) != 0;
}

/* QoS 1 同步发布：真正等到服务器回传对应 msg_id 的 PUBACK 才返回 ESP_OK */
esp_err_t mqtt_service_publish_sync(const char *topic, const char *payload, uint32_t timeout_ms)
{
    if (s_client == NULL || s_pub_mutex == NULL || topic == NULL || payload == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_pub_mutex, portMAX_DELAY);

    if (!mqtt_service_is_connected()) {
        xSemaphoreGive(s_pub_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    /* 1. 发之前先清掉旧回执标志（防局域网回执太快导致漏接） */
    s_last_acked_msg_id = -1;
    xEventGroupClearBits(s_mqtt_event_group, MQTT_PUBACK_BIT | MQTT_DISCONN_BIT);

    /* 2. 以 QoS 1 发送，拿到本条消息编号 msg_id（ESP32内部的标识符） */
    int msg_id = esp_mqtt_client_publish(s_client, topic, payload, 0, 1, 0);
    if (msg_id < 0) {
        xSemaphoreGive(s_pub_mutex);
        return ESP_FAIL;
    }

    /* 3. 等待服务器回传对应的 PUBACK（或中途断线/超时） */
    TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeout_ms);
    esp_err_t result = ESP_ERR_TIMEOUT;

    for (;;) {
        if (s_last_acked_msg_id == msg_id) {
            result = ESP_OK;
            break;
        }

        TickType_t now = xTaskGetTickCount();
        if ((int32_t)(deadline - now) <= 0) {
            result = ESP_ERR_TIMEOUT;
            break;
        }

        EventBits_t bits = xEventGroupWaitBits(s_mqtt_event_group,
                                               MQTT_PUBACK_BIT | MQTT_DISCONN_BIT,
                                               pdTRUE,
                                               pdFALSE,
                                               deadline - now);
        if (bits & MQTT_DISCONN_BIT) {
            result = ESP_FAIL;
            break;
        }
        if ((bits & MQTT_PUBACK_BIT) == 0) {
            result = ESP_ERR_TIMEOUT;
            break;
        }
    }

    xSemaphoreGive(s_pub_mutex);
    return result;
}
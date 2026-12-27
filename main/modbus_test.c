/* 独立的 0x03 读取测试。只在 GATEWAY_MODBUS_TEST=ON 时作为应用入口。 */
#include <inttypes.h>
#include <stdint.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "modbus_master.h"

static const char *TAG = "MB_TEST";

void app_main(void)
{
    const modbus_master_config_t cfg = {
        .uart_num = UART_NUM_1,
        .tx_pin = 17,
        .rx_pin = 18,
        .rts_pin = UART_PIN_NO_CHANGE,  // 自动收发模块。手动 DE/RE 请改为实际 GPIO。
        .baud_rate = 9600,
        .timeout_ms = 500,
    };
    const uint8_t slave = 1;
    const uint16_t start = 0;
    uint16_t regs[2];
    uint32_t attempts = 0;
    uint32_t failures = 0;

    esp_err_t err = modbus_master_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "UART init failed: %s", esp_err_to_name(err));
        return;
    }
    ESP_LOGI(TAG, "RTU 9600 8N1 | slave=1 FC=03 start=0 count=2 | period=2000 ms");
    TickType_t last = xTaskGetTickCount();
    for (;;) {
        ++attempts;
        err = modbus_master_read_holding_regs(slave, start, 2, regs);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "#%" PRIu32 " OK regs[0]=%u (0x%04X) regs[1]=%u (0x%04X) failures=%" PRIu32,
                     attempts, (unsigned)regs[0], (unsigned)regs[0],
                     (unsigned)regs[1], (unsigned)regs[1], failures);
        } else {
            ++failures;
            ESP_LOGW(TAG, "#%" PRIu32 " %s failures=%" PRIu32,
                     attempts, esp_err_to_name(err), failures);
        }
        xTaskDelayUntil(&last, pdMS_TO_TICKS(2000));
    }
}

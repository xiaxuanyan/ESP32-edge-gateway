#include "modbus_master.h"

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include "esp_err.h"
#include "esp_log.h"
#include "driver/uart.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"


static const char *TAG = "MODBUS_MASTER";
static SemaphoreHandle_t modbus_mutex = NULL;  // 互斥锁，用于保护 Modbus 主机操作的线程安全
static modbus_master_config_t s_cfg;  // Modbus 主机配置结构体，保存初始化时的配置参数
static bool s_inited = false;  // 标记 Modbus 主机是否已初始化

#define MB_FC_READ_HOLDING   0x03
#define MB_MAX_READ_REGS     125   /* Modbus 规范：一次 0x03 最多读 125 个寄存器 */
#define MB_RTU_ADU_MAX       256   /* RTU 单帧最大长度 */



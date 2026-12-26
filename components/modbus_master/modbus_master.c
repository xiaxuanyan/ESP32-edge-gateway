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


//CRC-16/MODBUS版，反射多项式0xA001，向右移一位验证，低位开始
static uint16_t crc16(const uint8_t *data,size_t len)
{
    uint16_t crc = 0xffff;
    for(size_t i = 0; i < len; i++)
    {
        crc ^= data[i];
        for(uint8_t j = 0; j < 8; j++)
        {
            if(crc & 0x0001){
                crc = (crc >> 1) ^ 0xA001;
            }else crc >>= 1;
        }
    }
    return crc;
}
// 拆分，拼接16bit函数
static uint16_t read_put16(const uint8_t *p)
{
    return (uint16_t)p[0] << 8 | p[1];
}

static void write_put16(uint8_t *p,uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static void write_crc16(uint8_t *p, size_t len)
{
    uint16_t crc = crc16(p, len);
    p[len]     = (uint8_t)(crc & 0xFF);
    p[len + 1] = (uint8_t)(crc >> 8);
}
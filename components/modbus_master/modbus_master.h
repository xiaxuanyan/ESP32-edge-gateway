#pragma once

#include <stdint.h>
#include "esp_err.h"      // 提供 esp_err_t / ESP_OK / ESP_ERR_TIMEOUT 等错误码
#include "driver/uart.h"  

#ifdef __cplusplus
extern "C" {
#endif

/* Modbus 主机串口初始化配置结构体 */
typedef struct {
    uart_port_t uart_num;   /* 使用的串口号，例如 UART_NUM_1 */
    int tx_pin;             /* TX 引脚号，例如 17 */
    int rx_pin;             /* RX 引脚号，例如 18 */
    int rts_pin;            /* RS-485 DE/RE 方向控制脚；若买的是【自动流控模块】，填 UART_PIN_NO_CHANGE (-1) */
    int baud_rate;          /* 波特率，常用 9600 */
    uint32_t timeout_ms;    /* 等待从机回复的超时时间（毫秒），例如 500 */
} modbus_master_config_t;

/* 初始化 Modbus RTU 主机（配置 UART 引脚、波特率、安装驱动、创建互斥锁） */
esp_err_t modbus_master_init(const modbus_master_config_t *cfg);

/* 功能码  0x03：读取从机多个保持寄存器
 * slave_id   : 从机站号 (1..247)
 * start_addr : 起始寄存器地址 (0..65535)
 * count      : 读取寄存器数量 (1..125)
 * out_regs   : 调用方提供的输出数组，长度至少为 count
 */
esp_err_t modbus_master_read_holding_regs(uint8_t slave_id,
                                          uint16_t start_addr,
                                          uint16_t count,
                                          uint16_t *out_regs);

#ifdef __cplusplus
}
#endif
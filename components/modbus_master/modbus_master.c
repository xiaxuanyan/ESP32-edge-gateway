#include "modbus_master.h"

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include "esp_err.h"
#include "esp_log.h"
#include "driver/uart.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"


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

//主机读从机数据
static size_t mb_build_read_holding_req(uint8_t slave_id,               //从机地址
                                        uint16_t start_addr,            //起始寄存器地址
                                        uint16_t count,                 //读取寄存器数量
                                        uint8_t tx[8])
{
    tx[0] = slave_id;
    tx[1] = MB_FC_READ_HOLDING;
    write_put16(&tx[2], start_addr);
    write_put16(&tx[4], count);
    write_crc16(tx, 6);
    return 8;
}

//接收从机后进行解析数据
static esp_err_t mb_parse_read_holding_resp(const uint8_t *rx, 
                                            size_t rx_len,              //接收到的从机响应长度
                                            uint8_t expected_slave,     //期望的从机站号
                                            uint16_t count,             //期望读取的寄存器数量
                                            uint16_t *out_regs)         //输出寄存器数组，长度至少为 count
{
    //异常帧最低有5字节
    if (rx_len < 5) {
    return ESP_ERR_INVALID_SIZE;
    }
    //CRC校验
    uint16_t slave_crc16 = (uint16_t)rx[rx_len - 2] | ((uint16_t)rx[rx_len - 1] << 8);
    uint16_t calc_crc16 = crc16(rx, rx_len - 2);
    if (slave_crc16 != calc_crc16) 
    {
        ESP_LOGE(TAG, "CRC16 校验失败: slave 0x%04X, calc 0x%04X", slave_crc16, calc_crc16);
        return ESP_ERR_INVALID_CRC;
    }
    //从机站号检查
    if(rx[0] != expected_slave)
    {
        ESP_LOGE(TAG, "读取到从机 ID: expected %u, got %u", expected_slave, rx[0]);
        return ESP_ERR_INVALID_RESPONSE;
    }
    //异常帧
    if(rx[1] == (MB_FC_READ_HOLDING | 0x80)) 
    {
        ESP_LOGE(TAG, "从机返回异常码: 0x%02X", rx[2]);
        return ESP_ERR_INVALID_RESPONSE;
    }
    //功能码检查
    if(rx[1] != MB_FC_READ_HOLDING)
    {
        ESP_LOGE(TAG, "读取到功能码出错: 需要 0x%02X, 读取到 0x%02X", MB_FC_READ_HOLDING, rx[1]);
        return ESP_ERR_INVALID_RESPONSE;
    }
    //寄存器数量检查
    size_t expected_bites = (size_t)count * 2;
    if(rx[2] != expected_bites || rx_len != expected_bites + 5)
    {
        ESP_LOGE(TAG, "读取到寄存器数量出错: 需要 %zu 个字节, 读取到 %u 个字节", expected_bites, rx[2]);
        return ESP_ERR_INVALID_RESPONSE;
    }
    //寄存器值放入输出数组
    for(uint16_t i = 0; i < count; i++)
    {
        out_regs[i] = read_put16(&rx[3 + i * 2]);
    }

    return ESP_OK;
}


esp_err_t modbus_master_init(const modbus_master_config_t *cfg)
{
    if(cfg == NULL || cfg->baud_rate <= 0){
        ESP_LOGE(TAG, "modbus_master_init: cfg is NULL and 波特率有问题");
        return ESP_ERR_INVALID_ARG;
    }
    if(s_inited){
        return ESP_OK;
    }
    //创建互斥锁
    modbus_mutex = xSemaphoreCreateMutex();
    if(modbus_mutex == NULL){

        return ESP_ERR_NO_MEM;
    }
    //创建环形缓冲区
    esp_err_t err = uart_driver_install(cfg->uart_num, 512, 0, 0, NULL, 0);
    if(err != ESP_OK){
        vSemaphoreDelete(modbus_mutex);
        modbus_mutex = NULL;
        return err;
    }
    //配置 UART 参数
    uart_config_t uart_config = {
        .baud_rate = cfg->baud_rate,        // 波特率（当前为9600）
        .data_bits = UART_DATA_8_BITS,      // 8位数据位
        .parity    = UART_PARITY_DISABLE,   // 禁用奇偶校验
        .stop_bits = UART_STOP_BITS_1,      // 1位停止位
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, // 禁用硬件流控
        .source_clk = UART_SCLK_DEFAULT,    // 使用默认时钟源
    };
    err = uart_param_config(cfg->uart_num, &uart_config);
    if(err != ESP_OK){
        goto fail;
    }
    // 配置 UART 引脚
    err = uart_set_pin(cfg->uart_num,
                   cfg->tx_pin,
                   cfg->rx_pin,
                   cfg->rts_pin,
                   UART_PIN_NO_CHANGE);
    if (err != ESP_OK) {
        goto fail;
    }
    /* 6. 若接了手动 DE/RE 方向脚，开启硬件 RS-485 半双工自动切换方向；自动流控模块则跳过 */
    if (cfg->rts_pin != UART_PIN_NO_CHANGE) {
        err = uart_set_mode(cfg->uart_num, UART_MODE_RS485_HALF_DUPLEX);
        if (err != ESP_OK) {
            goto fail;
        }
    }

    s_cfg = *cfg;  // 保存配置参数
    if(s_cfg.timeout_ms == 0){
        s_cfg.timeout_ms = 500; // 默认超时时间 500ms
    }
    s_inited = true;

    ESP_LOGI(TAG, "Modbus 主机初始化成功: UART%d, TX=%d, RX=%d, RTS=%d, 波特率=%d, 超时=%lu ms",
            (int)s_cfg.uart_num, s_cfg.tx_pin, s_cfg.rx_pin, s_cfg.rts_pin,
             s_cfg.baud_rate, (unsigned long)s_cfg.timeout_ms);
    return ESP_OK;

    fail:
        uart_driver_delete(cfg->uart_num);
        vSemaphoreDelete(modbus_mutex);
        modbus_mutex = NULL;
        return err;
}

/* IDF 一次读取多字节时可能逐段重新等待。整帧共用一个截止时间，
 * 每次仅阻塞等待一个字节，避免分段到达时重复使用完整的超时。 */
static esp_err_t mb_receive_holding(uint8_t slave_id, uint16_t count,
                                    uint16_t *out_regs, TickType_t timeout)
{
    uint8_t rx[MB_RTU_ADU_MAX];
    size_t expected = 5u + 2u * count;
    const TickType_t start = xTaskGetTickCount();

    for (size_t i = 0; i < expected; ++i) {
        const TickType_t elapsed = xTaskGetTickCount() - start;
        if (elapsed >= timeout) {
            return ESP_ERR_TIMEOUT;
        }
        int n = uart_read_bytes(s_cfg.uart_num, &rx[i], 1, timeout - elapsed);
        if (n < 0) {
            return ESP_FAIL;
        }
        if (n == 0) {
            return ESP_ERR_TIMEOUT;
        }
        if (i == 1 && rx[1] == (MB_FC_READ_HOLDING | 0x80)) {
            expected = 5;  // 站号、异常功能码、异常码、CRC16
        }
        if (i == 2 && rx[1] == MB_FC_READ_HOLDING && rx[2] != count * 2u) {
            return ESP_ERR_INVALID_RESPONSE;
        }
    }
    return mb_parse_read_holding_resp(rx, expected, slave_id, count, out_regs);
}

esp_err_t modbus_master_read_holding_regs(uint8_t slave_id,
                                          uint16_t start_addr,
                                          uint16_t count,
                                          uint16_t *out_regs)
{
    if(!s_inited){
        return ESP_ERR_INVALID_STATE;
    }
    if (slave_id == 0 || slave_id > 247 || count == 0 || count > MB_MAX_READ_REGS ||
        (uint32_t)start_addr + count > 0x10000u || out_regs == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    // 请求帧缓冲区
    uint8_t tx[8];
    size_t tx_len = mb_build_read_holding_req(slave_id, start_addr, count, tx);
    TickType_t timeout = pdMS_TO_TICKS(s_cfg.timeout_ms);
    if (timeout == 0) {
        timeout = 1;
    }
    //拿总线互斥锁（防止别的任务同时占用 485 总线）
    if(xSemaphoreTake(modbus_mutex, timeout + pdMS_TO_TICKS(200)) != pdTRUE){
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t err = uart_flush_input(s_cfg.uart_num);
    if (err != ESP_OK) {
        goto unlock;
    }

    int written = uart_write_bytes(s_cfg.uart_num, (const char *)tx, tx_len);           //发送了多少个字节
    if (written < 0 || (size_t)written != tx_len) {
        ESP_LOGE(TAG, "写入 Modbus 请求帧失败: 需要写入 %zu 字节, 实际写入 %d 字节", tx_len, written);
        err = ESP_FAIL;
        goto unlock;
    }
    err = uart_wait_tx_done(s_cfg.uart_num, timeout);
    if (err == ESP_OK) {
        err = mb_receive_holding(slave_id, count, out_regs, timeout);
    }
unlock:
        xSemaphoreGive(modbus_mutex);  // 释放互斥锁
        return err;
}

#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef int uart_port_t;
typedef struct { int baud_rate, data_bits, parity, stop_bits, flow_ctrl, source_clk; } uart_config_t;
enum {
    UART_PIN_NO_CHANGE = -1, UART_NUM_1 = 1, UART_DATA_8_BITS, UART_PARITY_DISABLE,
    UART_STOP_BITS_1, UART_HW_FLOWCTRL_DISABLE, UART_SCLK_DEFAULT, UART_MODE_RS485_HALF_DUPLEX
};
#define uart_driver_install(port, rx, tx, len, queue, flags) ESP_OK
#define uart_driver_delete(port) ((void)(port))
#define uart_param_config(port, cfg) ((void)(cfg), ESP_OK)
#define uart_set_pin(port, tx, rx, rts, cts) ESP_OK
#define uart_set_mode(port, mode) ESP_OK

esp_err_t uart_flush_input(uart_port_t port);
int uart_write_bytes(uart_port_t port, const void *buf, size_t length);
esp_err_t uart_wait_tx_done(uart_port_t port, uint32_t ticks);
int uart_read_bytes(uart_port_t port, void *buf, uint32_t length, uint32_t ticks);

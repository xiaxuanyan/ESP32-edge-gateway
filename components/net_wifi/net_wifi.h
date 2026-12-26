#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <esp_err.h>

esp_err_t net_wifi_init_sta(void);
bool net_wifi_wait_connected(uint32_t timeout_ms);
bool net_wifi_is_connected(void);
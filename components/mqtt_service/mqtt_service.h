#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

esp_err_t mqtt_service_start(void);
bool mqtt_service_is_connected(void);
bool mqtt_service_wait_connected(uint32_t timeout_ms);
esp_err_t mqtt_service_publish_sync(const char *topic, const char *payload, uint32_t timeout_ms);
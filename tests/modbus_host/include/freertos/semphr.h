#pragma once
#include "freertos/FreeRTOS.h"

typedef int *SemaphoreHandle_t;
SemaphoreHandle_t xSemaphoreCreateMutex(void);
int xSemaphoreTake(SemaphoreHandle_t m, TickType_t wait);
int xSemaphoreGive(SemaphoreHandle_t m);
#define vSemaphoreDelete(m) ((void)(m))

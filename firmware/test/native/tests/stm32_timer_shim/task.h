#pragma once
#include "FreeRTOS.h"

TaskHandle_t xTaskGetCurrentTaskHandle();
void vTaskNotifyGiveFromISR(TaskHandle_t, BaseType_t* woken);
void vTaskDelay(TickType_t);

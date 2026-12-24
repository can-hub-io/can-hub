#pragma once

#include "freertos/FreeRTOS.h"

typedef struct FakeQueue *QueueHandle_t;

QueueHandle_t xQueueCreate(uint32_t depth, uint32_t item_size);
BaseType_t xQueueReceive(QueueHandle_t queue, void *item, uint32_t ticks);
uint32_t uxQueueMessagesWaitingFromISR(QueueHandle_t queue);
BaseType_t xQueueSendFromISR(QueueHandle_t queue, const void *item, BaseType_t *woken);

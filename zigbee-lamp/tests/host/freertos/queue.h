#pragma once
#include <stdint.h>
typedef void *QueueHandle_t;
#define portMAX_DELAY UINT32_MAX
int xQueueReceive(QueueHandle_t queue, void *event, uint32_t ticks);
void xQueueReset(QueueHandle_t queue);

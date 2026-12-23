#pragma once
typedef int SemaphoreHandle_t;
#define xSemaphoreCreateMutex() 1
#define xSemaphoreTake(lock, timeout) ((void)(lock))
#define xSemaphoreGive(lock) ((void)(lock))

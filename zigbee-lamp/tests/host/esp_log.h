#pragma once
#include <stdio.h>

/* Keep compiler format checking without printing expected failures. */
#define ESP_LOGI(tag, ...) do { (void)(tag); if (0) printf(__VA_ARGS__); } while (0)
#define ESP_LOGW ESP_LOGI
#define ESP_LOGE ESP_LOGI
#define ESP_LOGD ESP_LOGI
#define ESP_LOG_BUFFER_HEX_LEVEL(tag, data, len, level) ((void)0)

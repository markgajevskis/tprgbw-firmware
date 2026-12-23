#pragma once
#include <assert.h>
#include "esp_err.h"
#include "esp_log.h"
#define ESP_ERROR_CHECK(call) assert((call) == ESP_OK)
#define ESP_RETURN_ON_ERROR(call, ...) do { esp_err_t rc = (call); if (rc) return rc; } while (0)

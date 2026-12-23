#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef uint8_t esp_partition_type_t;
typedef struct { uint32_t address, size; uint8_t subtype; } esp_partition_t;

const esp_partition_t *esp_partition_find_first(esp_partition_type_t type, uint8_t subtype,
                                                const char *label);
esp_err_t esp_partition_read(const esp_partition_t *part, size_t offset, void *data, size_t n);

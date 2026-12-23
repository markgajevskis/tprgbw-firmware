#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_ota_ops.h"

/* One sequential Zigbee file, with a 56-byte header and a six-byte tag.
 * No flash write can start until the complete prefix has been validated. */
enum { OTA_PREFIX_SIZE = 62 };
typedef struct {
    const esp_partition_t *partition;
    esp_ota_handle_t handle;
    uint32_t version, size, offset;
    uint8_t prefix[OTA_PREFIX_SIZE];
    bool writing, verified;
} ota_update_t;

bool ota_offer_valid(uint16_t manufacturer, uint16_t type, uint32_t version, uint32_t size);
bool ota_update_start(ota_update_t *update, uint16_t manufacturer, uint16_t type,
                      uint32_t version, uint32_t size);
bool ota_update_write(ota_update_t *update, uint32_t offset, const uint8_t *block, uint8_t length);
bool ota_update_verify(ota_update_t *update);
void ota_update_abort(ota_update_t *update);

/* Called from app_main once at startup. Returns immediately outside a trial boot. */
void ota_check_boot(bool started);

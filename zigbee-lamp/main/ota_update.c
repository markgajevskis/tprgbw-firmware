#include "ota_update.h"
#include "board.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

static const char *TAG = "ota_update";

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t le32(const uint8_t *p)
{
    return le16(p) | ((uint32_t)le16(p + 2) << 16);
}

static const esp_partition_t *select_slot(uint16_t manufacturer, uint16_t type,
                                          uint32_t version, uint32_t size)
{
    if (manufacturer != LAMP_OTA_MANUFACTURER || type != LAMP_OTA_IMAGE_TYPE ||
        version <= LAMP_OTA_VERSION || version == UINT32_MAX || size <= OTA_PREFIX_SIZE)
        return NULL;
    const uint32_t payload = size - OTA_PREFIX_SIZE;
    /* A v2 signed image ends with a complete 4 KiB signature sector. */
    if (payload <= 4096 || payload % 4096) return NULL;
    const esp_partition_t *slot = esp_ota_get_next_update_partition(NULL);
    return slot && payload <= slot->size ? slot : NULL;
}

bool ota_offer_valid(uint16_t manufacturer, uint16_t type, uint32_t version, uint32_t size)
{
    return select_slot(manufacturer, type, version, size) != NULL;
}

void ota_update_abort(ota_update_t *update)
{
    if (update->writing) esp_ota_abort(update->handle);
    *update = (ota_update_t){0};
}

bool ota_update_start(ota_update_t *update, uint16_t manufacturer, uint16_t type,
                      uint32_t version, uint32_t size)
{
    ota_update_abort(update);
    update->partition = select_slot(manufacturer, type, version, size);
    if (!update->partition) return false;
    update->version = version;
    update->size = size;
    return true;
}

/* This product accepts exactly the format emitted by tools/pack_zha.py. */
static bool valid_header(const ota_update_t *update)
{
    const uint8_t *p = update->prefix;
    return le32(p) == 0x0beef11e && le16(p + 4) == 0x0100 &&
           le16(p + 6) == 56 && le16(p + 8) == 0 &&
           le16(p + 10) == LAMP_OTA_MANUFACTURER && le16(p + 12) == LAMP_OTA_IMAGE_TYPE &&
           le32(p + 14) == update->version && le16(p + 18) == 2 &&
           le32(p + 52) == update->size && le16(p + 56) == 0 &&
           le32(p + 58) == update->size - sizeof(update->prefix);
}

bool ota_update_write(ota_update_t *update, uint32_t offset, const uint8_t *block, uint8_t length)
{
    if (!update->partition || update->verified || !block || !length ||
        offset != update->offset || length > update->size - offset) return false;

    const size_t end = sizeof(update->prefix);
    if (offset < end) {
        size_t n = end - offset;
        if (n > length) n = length;
        memcpy(update->prefix + offset, block, n);
        block += n;
        length -= n;
        update->offset += n;
        if (update->offset < end) return true;
        if (!valid_header(update)) return false;

        /* Erase a sector at a time. Erasing a whole slot here stalls the router. */
        esp_err_t err = esp_ota_begin(update->partition, OTA_WITH_SEQUENTIAL_WRITES, &update->handle);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "OTA begin failed: %s", esp_err_to_name(err));
            return false;
        }
        update->writing = true;
    }
    if (length) {
        esp_err_t err = esp_ota_write(update->handle, block, length);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "OTA write failed: %s", esp_err_to_name(err));
            return false;
        }
        update->offset += length;
    }
    return true;
}

/* The outer Zigbee header is editable. Match its counter to the +N suffix
 * inside the signed ESP descriptor before accepting any new boot target. */
static bool signed_version_matches(const esp_app_desc_t *desc, uint32_t version)
{
    if (strncmp(desc->project_name, "zigbee-lamp", sizeof(desc->project_name))) return false;
    const char *end = memchr(desc->version, 0, sizeof(desc->version));
    if (!end) return false;
    const char *suffix = strchr(desc->version, '+');
    if (!suffix || suffix == desc->version || ++suffix == end || *suffix == '0') return false;
    uint64_t value = 0;
    for (; suffix < end; ++suffix) {
        if (*suffix < '0' || *suffix > '9') return false;
        value = value * 10 + (*suffix - '0');
        if (value >= UINT32_MAX) return false;
    }
    return value == version;
}

bool ota_update_verify(ota_update_t *update)
{
    if (!update->writing || update->offset != update->size) return false;
    /* IDF verifies the image signature against the running application's key.
     * esp_ota_end consumes the handle on both success and failure. */
    update->writing = false;
    esp_err_t err = esp_ota_end(update->handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA validation failed: %s", esp_err_to_name(err));
        return false;
    }
    esp_app_desc_t desc;
    if (esp_ota_get_partition_description(update->partition, &desc) != ESP_OK ||
        !signed_version_matches(&desc, update->version)) {
        ESP_LOGE(TAG, "Signed application identity or version mismatch");
        return false;
    }
    update->verified = true;
    return true;
}

void ota_check_boot(bool started)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (!running || running->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY) return;
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(running, &state) != ESP_OK || state != ESP_OTA_IMG_PENDING_VERIFY)
        return;

    /* Run in app_main, independent of the Zigbee task. A reset during this
     * interval also causes the rollback-enabled bootloader to revert. */
    board_set_ota_trial(true);
    ESP_LOGI(TAG, "Trial boot, waiting for the board and a coordinator reply");
    const int64_t start = esp_timer_get_time();
    while (started && esp_timer_get_time() - start < 180000000) {
        if (esp_timer_get_time() - start >= 20000000 && board_online()) {
            if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
                board_set_ota_trial(false);
                ESP_LOGI(TAG, "Trial boot confirmed");
                return;
            }
            ESP_LOGE(TAG, "Could not confirm trial boot");
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }

    ESP_LOGE(TAG, "Trial boot failed, reverting to previous application");
    while (!board_try_begin_maintenance()) vTaskDelay(pdMS_TO_TICKS(20));
    esp_ota_mark_app_invalid_rollback_and_reboot();
    esp_restart(); /* Still pending if the explicit rollback operation failed. */
}

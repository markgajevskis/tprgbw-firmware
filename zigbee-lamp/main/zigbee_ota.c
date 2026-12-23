#include "zigbee_ota.h"
#include "zigbee_lights.h"
#include "board.h"
#include "ota_update.h"
#include "esp_check.h"
#include "esp_random.h"
#include "esp_timer.h"
#include <string.h>

#define SECOND_US 1000000LL
static const char *TAG = "zigbee_ota";

/* The SDK drives Image Notify, block requests, retries and Upgrade End.
 * Everything below runs in a stack callback or under the Zigbee lock. */
static ota_update_t update;
static int64_t last_block, restart_at, query_at;
static uint8_t previous_block[UINT8_MAX], previous_size;
static bool applied, owns_maintenance;

void zigbee_ota_add_client(ezb_af_ep_desc_t endpoint)
{
    const ezb_zcl_ota_upgrade_cluster_client_config_t config = {
        .upgrade_server_id = EZB_ZCL_OTA_UPGRADE_UPGRADE_SERVER_ID_DEFAULT_VALUE,
        .manufacturer_id = LAMP_OTA_MANUFACTURER,
        .image_type_id = LAMP_OTA_IMAGE_TYPE,
    };
    ezb_zcl_cluster_desc_t client = ezb_zcl_ota_upgrade_create_cluster_desc(
        &config, EZB_ZCL_CLUSTER_CLIENT);
    if (!client) ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
    const uint32_t version = LAMP_OTA_VERSION;
    ESP_ERROR_CHECK(ezb_zcl_ota_upgrade_cluster_desc_add_attr(client,
        EZB_ZCL_ATTR_OTA_UPGRADE_CURRENT_FILE_VERSION_ID, &version));
    ESP_ERROR_CHECK(ezb_af_endpoint_add_cluster_desc(endpoint, client));
}

void zigbee_ota_configure(void)
{
    /* Keep ZHA blocks small enough for ordinary routed Zigbee frames. */
    ESP_ERROR_CHECK(ezb_zcl_ota_upgrade_set_download_block_size(RGB_ENDPOINT, 48));
    ESP_ERROR_CHECK(ezb_zcl_ota_upgrade_set_download_retry(RGB_ENDPOINT, 5, 5000));
    ESP_LOGI(TAG, "OTA client ep=%u file version=%lu", RGB_ENDPOINT, (unsigned long)LAMP_OTA_VERSION);
}

static void cancel_update(void)
{
    board_set_ota_transfer(false);
    if (owns_maintenance) board_end_maintenance();
    owns_maintenance = false;
    applied = false;
    restart_at = 0;
    previous_size = 0;
    ota_update_abort(&update);
}

static bool same_image(uint16_t manufacturer, uint16_t type, uint32_t version)
{
    return manufacturer == LAMP_OTA_MANUFACTURER && type == LAMP_OTA_IMAGE_TYPE &&
           update.partition && version == update.version;
}

static bool progress(const ezb_zcl_ota_upgrade_client_progress_message_t *msg)
{
    const int64_t now = esp_timer_get_time();
    switch (msg->in.progress) {
    case EZB_ZCL_OTA_UPGRADE_PROGRESS_START: {
        const ezb_zcl_ota_upgrade_client_progress_start_t *s = &msg->in.start;
        cancel_update();
        if (!ota_update_start(&update, s->manuf_code, s->image_type, s->file_version, s->image_size))
            return false;
        last_block = now;
        board_set_ota_transfer(true);
        ESP_LOGI(TAG, "Downloading version %lu (%lu bytes)", (unsigned long)s->file_version,
                 (unsigned long)s->image_size);
        return true;
    }
    case EZB_ZCL_OTA_UPGRADE_PROGRESS_RECEIVING: {
        const ezb_zcl_ota_upgrade_client_progress_receiving_t *r = &msg->in.receiving;
        /* A delayed response can repeat the last block. Acknowledge only a
         * byte-for-byte repeat, without writing or extending the stall timer. */
        if (r->file_offset < update.offset) {
            return !update.verified && r->block && previous_size &&
                   r->block_size == previous_size && update.offset - r->file_offset == previous_size &&
                   memcmp(r->block, previous_block, previous_size) == 0;
        }
        if (!ota_update_write(&update, r->file_offset, r->block, r->block_size)) return false;
        previous_size = r->block_size;
        memcpy(previous_block, r->block, previous_size);
        last_block = now;
        if ((update.offset >> 16) != (r->file_offset >> 16))
            ESP_LOGI(TAG, "Downloaded %lu%%", (unsigned long)(update.offset * 100 / update.size));
        return true;
    }
    case EZB_ZCL_OTA_UPGRADE_PROGRESS_CHECK:
        return same_image(msg->in.check.manuf_code, msg->in.check.image_type, msg->in.check.file_version) &&
               ota_update_verify(&update);
    case EZB_ZCL_OTA_UPGRADE_PROGRESS_APPLY:
        applied = update.verified &&
            same_image(msg->in.apply.manuf_code, msg->in.apply.image_type, msg->in.apply.file_version);
        return applied;
    case EZB_ZCL_OTA_UPGRADE_PROGRESS_FINISH:
        if (!applied || msg->in.finish.count_down_delay == UINT32_MAX) return false;
        /* ZHA normally requests immediate installation. Allow its response to
         * complete before quiescing PWM and selecting the verified slot. */
        restart_at = now + (1LL + msg->in.finish.count_down_delay) * SECOND_US;
        ESP_LOGI(TAG, "Verified OTA version %lu, waiting for restart", (unsigned long)update.version);
        return true;
    case EZB_ZCL_OTA_UPGRADE_PROGRESS_ABORT:
        ESP_LOGW(TAG, "OTA cancelled by stack");
        cancel_update();
        return true;
    default:
        return false;
    }
}

void zigbee_ota_action(ezb_zcl_core_action_callback_id_t id, void *message)
{
    if (!message) return;
    if (id == EZB_ZCL_CORE_OTA_UPGRADE_QUERY_NEXT_IMAGE_RSP_CB_ID) {
        ezb_zcl_ota_upgrade_query_next_image_rsp_message_t *msg = message;
        const ezb_zcl_ota_upgrade_new_image_t *image = &msg->in.image;
        /* No image available is normal until the ZHA user starts an update. */
        const bool available = image->status == EZB_ZCL_OTA_UPGRADE_STATUS_CODE_SUCCESS;
        bool accept = !available || (msg->info.status == EZB_ZCL_STATUS_SUCCESS &&
            !update.partition && ota_offer_valid(image->manuf_code, image->image_type,
                                                 image->file_version, image->size));
        if (image->status == EZB_ZCL_OTA_UPGRADE_STATUS_CODE_NO_IMAGE_AVAILABLE || available)
            query_at = esp_timer_get_time() + 6 * 3600 * SECOND_US;
        msg->out.result = accept ? EZB_ZCL_STATUS_SUCCESS : EZB_ZCL_STATUS_ABORT;
    } else if (id == EZB_ZCL_CORE_OTA_UPGRADE_CLIENT_PROGRESS_CB_ID) {
        ezb_zcl_ota_upgrade_client_progress_message_t *msg = message;
        if ((msg->info.status == EZB_ZCL_STATUS_SUCCESS ||
             msg->in.progress == EZB_ZCL_OTA_UPGRADE_PROGRESS_ABORT) && progress(msg)) {
            msg->out.result = EZB_ZCL_STATUS_SUCCESS;
        } else {
            ESP_LOGE(TAG, "OTA rejected at step %d, offset %lu", msg->in.progress,
                     (unsigned long)update.offset);
            cancel_update();
            msg->out.result = EZB_ZCL_STATUS_ABORT;
        }
    }
}

static void query_server(int64_t now)
{
    if (!query_at) query_at = now + (45 + esp_random() % 30) * SECOND_US;
    if (now < query_at || !board_online()) return;
    /* zigpy registers its HA OTA server on coordinator endpoint 1. */
    const ezb_zcl_ota_upgrade_query_next_image_req_cmd_t query = {
        .cmd_ctrl = {.dst_addr = EZB_ADDRESS_SHORT(0), .dst_ep = 1, .src_ep = RGB_ENDPOINT},
        .payload = {.manuf_code = LAMP_OTA_MANUFACTURER, .image_type = LAMP_OTA_IMAGE_TYPE,
                    .file_version = LAMP_OTA_VERSION},
    };
    /* Retry a lost reply. A response moves the next check out to six hours. */
    query_at = now + 300 * SECOND_US;
    ezb_err_t err = ezb_zcl_ota_upgrade_query_next_image_cmd_req(&query);
    if (err != EZB_ERR_NONE) ESP_LOGW(TAG, "OTA query failed: %d", err);
}

bool zigbee_ota_tick(void)
{
    const int64_t now = esp_timer_get_time();
    if (!update.partition) {
        query_server(now);
    } else if (!restart_at) {
        if (now - last_block > 120 * SECOND_US) {
            ESP_LOGW(TAG, "Stalled update discarded");
            cancel_update();
        }
    } else if (now >= restart_at) {
        /* Do not disrupt a PD NVM repair. Leave LEDs working during download. */
        if (!owns_maintenance) owns_maintenance = board_try_begin_maintenance();
        if (owns_maintenance && board_maintenance_ready()) {
            esp_err_t err = esp_ota_set_boot_partition(update.partition);
            if (err == ESP_OK) return true;
            ESP_LOGE(TAG, "Could not activate update: %s", esp_err_to_name(err));
            cancel_update();
        } else if (now - restart_at > 30 * SECOND_US) {
            ESP_LOGE(TAG, "Board not ready to restart, retaining current firmware");
            cancel_update();
        }
    }
    return false;
}

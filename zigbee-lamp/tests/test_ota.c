/* Replay an actual release through SDK callbacks. The mock IDF validator
 * compares the stream with the independently verified signed application. */
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "board.h"
#include "ota_update.h"
#include "zigbee_ota.h"
#include "zigbee_lights.h"

static uint8_t *file, *app;
static uint32_t size, app_size, version;
static int64_t now;
static esp_partition_t slot = {.size = 0x170000, .subtype = 0x10};
static esp_partition_t running;
static esp_ota_img_states_t state;
static bool online, maintenance, outputs_off, opened, matches, activated;
static bool write_error, activate_error, rollback;
static bool transfer_led, trial_led;
static size_t written;
static unsigned queries, aborted;
static jmp_buf reboot;

int64_t esp_timer_get_time(void) { return now; }
uint32_t esp_random(void) { return 0; }
void vTaskDelay(unsigned ms) { assert(trial_led); now += ms * 1000LL; }
bool board_online(void) { return online; }
void board_set_ota_transfer(bool active) { transfer_led = active; }
void board_set_ota_trial(bool pending) { trial_led = pending; }
bool board_try_begin_maintenance(void)
{
    if (maintenance) return false;
    maintenance = true;
    return true;
}
bool board_maintenance_ready(void) { return outputs_off; }
void board_end_maintenance(void) { assert(maintenance); maintenance = false; }
_Noreturn void esp_restart(void) { longjmp(reboot, 1); }

const esp_partition_t *esp_ota_get_running_partition(void) { return &running; }
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *from)
{
    assert(!from);
    return &slot;
}

esp_err_t esp_ota_begin(const esp_partition_t *p, size_t mode, esp_ota_handle_t *handle)
{
    assert(!opened && p == &slot && mode == OTA_WITH_SEQUENTIAL_WRITES);
    *handle = 7;
    written = 0;
    opened = matches = true;
    return ESP_OK;
}

esp_err_t esp_ota_write(esp_ota_handle_t handle, const void *data, size_t n)
{
    assert(transfer_led && opened && handle == 7 && written + n <= app_size);
    matches &= !memcmp(data, app + written, n);
    written += n;
    return write_error ? ESP_FAIL : ESP_OK;
}

esp_err_t esp_ota_end(esp_ota_handle_t handle)
{
    assert(opened && handle == 7);
    opened = false;
    return matches && written == app_size ? ESP_OK : ESP_FAIL;
}

esp_err_t esp_ota_abort(esp_ota_handle_t handle)
{
    assert(opened && handle == 7);
    opened = false;
    ++aborted;
    return ESP_OK;
}

esp_err_t esp_ota_get_partition_description(const esp_partition_t *p, esp_app_desc_t *desc)
{
    assert(p == &slot && !opened && matches);
    memcpy(desc->version, app + 48, 32);
    memcpy(desc->project_name, app + 80, 32);
    return ESP_OK;
}

esp_err_t esp_ota_set_boot_partition(const esp_partition_t *p)
{
    assert(transfer_led && p == &slot && !opened && matches && maintenance && outputs_off);
    if (activate_error) return ESP_FAIL;
    activated = true;
    return ESP_OK;
}

esp_err_t esp_ota_get_state_partition(const esp_partition_t *p, esp_ota_img_states_t *out)
{
    assert(p == &running);
    *out = state;
    return ESP_OK;
}

esp_err_t esp_ota_mark_app_valid_cancel_rollback(void)
{
    assert(trial_led && online && state == ESP_OTA_IMG_PENDING_VERIFY);
    state = ESP_OTA_IMG_VALID;
    return ESP_OK;
}

esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot(void)
{
    assert(trial_led && state == ESP_OTA_IMG_PENDING_VERIFY && maintenance);
    rollback = true;
    esp_restart();
}

ezb_zcl_cluster_desc_t ezb_zcl_ota_upgrade_create_cluster_desc(const void *cfg, uint8_t role)
{
    const ezb_zcl_ota_upgrade_cluster_client_config_t *client = cfg;
    assert(role == EZB_ZCL_CLUSTER_CLIENT && client->manufacturer_id == 0xFFF1 &&
           client->image_type_id == 0x5202);
    return &slot;
}
ezb_err_t ezb_zcl_ota_upgrade_cluster_desc_add_attr(ezb_zcl_cluster_desc_t c, uint16_t id,
                                                     const void *value)
{
    assert(c == &slot && id == EZB_ZCL_ATTR_OTA_UPGRADE_CURRENT_FILE_VERSION_ID);
    assert(*(const uint32_t *)value == LAMP_OTA_VERSION);
    return EZB_ERR_NONE;
}
ezb_err_t ezb_af_endpoint_add_cluster_desc(ezb_af_ep_desc_t ep, ezb_zcl_cluster_desc_t c)
{
    assert(ep == &running && c == &slot);
    return EZB_ERR_NONE;
}
ezb_err_t ezb_zcl_ota_upgrade_set_download_block_size(uint8_t ep, uint8_t bytes)
{
    assert(ep == RGB_ENDPOINT && bytes == 48);
    return EZB_ERR_NONE;
}
ezb_err_t ezb_zcl_ota_upgrade_set_download_retry(uint8_t ep, uint8_t retries, uint32_t ms)
{
    assert(ep == RGB_ENDPOINT && retries && ms);
    return EZB_ERR_NONE;
}
ezb_err_t ezb_zcl_ota_upgrade_query_next_image_cmd_req(const ezb_zcl_ota_upgrade_query_next_image_req_cmd_t *q)
{
    assert(q->cmd_ctrl.src_ep == RGB_ENDPOINT && q->cmd_ctrl.dst_ep == 1 &&
           ezb_address_is_short(&q->cmd_ctrl.dst_addr, 0) && q->payload.file_version == LAMP_OTA_VERSION &&
           q->payload.manuf_code == 0xFFF1 && q->payload.image_type == 0x5202);
    ++queries;
    return EZB_ERR_NONE;
}

static bool send_progress(ezb_zcl_ota_upgrade_client_progress_message_t msg)
{
    msg.info.dst_ep = RGB_ENDPOINT;
    msg.info.cluster_id = EZB_ZCL_CLUSTER_ID_OTA_UPGRADE;
    msg.out.result = EZB_ZCL_STATUS_FAIL;
    zigbee_ota_action(EZB_ZCL_CORE_OTA_UPGRADE_CLIENT_PROGRESS_CB_ID, &msg);
    if (msg.out.result != EZB_ZCL_STATUS_SUCCESS ||
        msg.in.progress == EZB_ZCL_OTA_UPGRADE_PROGRESS_ABORT) {
        assert(!transfer_led);
    } else {
        assert(transfer_led);
    }
    return msg.out.result == EZB_ZCL_STATUS_SUCCESS;
}

static void start(void)
{
    ezb_zcl_ota_upgrade_client_progress_message_t msg = {
        .in = {.progress = EZB_ZCL_OTA_UPGRADE_PROGRESS_START,
               .start = {0xFFF1, 0x5202, version, size}},
    };
    assert(send_progress(msg));
}

static bool block(uint32_t offset, uint8_t length)
{
    ezb_zcl_ota_upgrade_client_progress_message_t msg = {
        .in = {.progress = EZB_ZCL_OTA_UPGRADE_PROGRESS_RECEIVING,
               .receiving = {offset, length, file + offset}},
    };
    return send_progress(msg);
}

static bool event(ezb_zcl_ota_upgrade_progress_t step)
{
    ezb_zcl_ota_upgrade_client_progress_message_t msg = {.in.progress = step};
    if (step == EZB_ZCL_OTA_UPGRADE_PROGRESS_CHECK)
        msg.in.check = (ezb_zcl_ota_upgrade_client_progress_check_t){0xFFF1, 0x5202, version};
    if (step == EZB_ZCL_OTA_UPGRADE_PROGRESS_APPLY)
        msg.in.apply = (ezb_zcl_ota_upgrade_client_progress_apply_t){0xFFF1, 0x5202, version};
    return send_progress(msg);
}

static void download(unsigned chunk)
{
    start();
    for (uint32_t offset = 0; offset < size; offset += chunk)
        assert(block(offset, size - offset < chunk ? size - offset : chunk));
    assert(written == app_size && !activated);
}

static void finish(void)
{
    assert(event(EZB_ZCL_OTA_UPGRADE_PROGRESS_CHECK));
    assert(event(EZB_ZCL_OTA_UPGRADE_PROGRESS_APPLY));
    assert(event(EZB_ZCL_OTA_UPGRADE_PROGRESS_FINISH));
    assert(!zigbee_ota_tick() && !maintenance);
    now += 1000001;
}

static void rejection_tests(void)
{
    assert(!ota_offer_valid(0xFFF1, 0x5202, 1, size));
    assert(!ota_offer_valid(0xFFF1, 0x5202, LAMP_OTA_VERSION, size));
    assert(!ota_offer_valid(0xFFF1, 0x5202, UINT32_MAX, size));
    assert(!ota_offer_valid(0xFFF1, 0x5202, version, size - 1));
    assert(!ota_offer_valid(0xFFF1, 0x5202, version, slot.size + 4096 + 62));
    assert(!ota_offer_valid(0xFFF1, 0x5203, version, size));
    assert(!ota_offer_valid(0xFFF2, 0x5202, version, size));
    ezb_zcl_ota_upgrade_query_next_image_rsp_message_t rsp = {
        .in.image = {.manuf_code = 0xFFF1, .image_type = 0x5202, .file_version = version, .size = size},
    };
    zigbee_ota_action(EZB_ZCL_CORE_OTA_UPGRADE_QUERY_NEXT_IMAGE_RSP_CB_ID, &rsp);
    assert(rsp.out.result == EZB_ZCL_STATUS_SUCCESS);
    rsp.in.image.file_version = LAMP_OTA_VERSION;
    zigbee_ota_action(EZB_ZCL_CORE_OTA_UPGRADE_QUERY_NEXT_IMAGE_RSP_CB_ID, &rsp);
    assert(rsp.out.result == EZB_ZCL_STATUS_ABORT);

    const unsigned fields[] = {0, 4, 6, 8, 10, 12, 14, 18, 52, 56, 58};
    for (unsigned i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
        start();
        file[fields[i]] ^= 1;
        assert(!block(0, 62) && !opened);
        file[fields[i]] ^= 1;
    }
    start();
    assert(block(0, 30) && !block(31, 32));
    start();
    assert(block(0, 62) && opened && written == 0);
    assert(!event(EZB_ZCL_OTA_UPGRADE_PROGRESS_CHECK) && !opened);
    start();
    assert(block(0, 80) && event(EZB_ZCL_OTA_UPGRADE_PROGRESS_ABORT) && !opened);
    start();
    write_error = true;
    assert(!block(0, 80) && !opened);
    write_error = false;
    start();
    /* A stalled half-written slot stays inactive. A retry starts at zero. */
    for (uint32_t offset = 0; offset < size / 2; offset += 48) assert(block(offset, 48));
    assert(written > app_size / 3 && written < app_size && !activated);
    now += 119000000;
    assert(!zigbee_ota_tick() && transfer_led && opened);
    now += 2000000;
    assert(!zigbee_ota_tick() && !transfer_led && !opened && !activated && aborted == 4);
    assert(!event(EZB_ZCL_OTA_UPGRADE_PROGRESS_FINISH));

    file[128] ^= 0x40;
    download(48);
    assert(!event(EZB_ZCL_OTA_UPGRADE_PROGRESS_CHECK));
    file[128] ^= 0x40;
    ++version;
    memcpy(file + 14, &version, 4);
    download(64); /* Changed outer file version, authentic older application. */
    assert(!event(EZB_ZCL_OTA_UPGRADE_PROGRESS_CHECK));
    --version;
    memcpy(file + 14, &version, 4);
    assert(!activated);
    puts("OTA metadata, bad blocks, interruption, write error, tampering and downgrade prevention: PASS");
}

static void repeat_tests(void)
{
    start();
    assert(block(0, 48) && block(0, 48) && !opened);
    assert(block(48, 48) && written == 34);
    assert(block(48, 48) && written == 34);
    /* Retrying a block must not hide a stalled transfer. */
    now += 119000000;
    assert(block(48, 48) && written == 34);
    now += 2000000;
    assert(!zigbee_ota_tick() && !opened && !transfer_led && !activated);

    start();
    assert(!block(48, 48)); /* No cached block from the previous session. */
    start();
    assert(block(0, 48) && block(48, 48));
    file[80] ^= 1;
    assert(!block(48, 48) && !opened);
    file[80] ^= 1;
    start();
    assert(block(0, 48) && block(48, 48) && !block(0, 48));
    start();
    assert(block(0, 48) && !block(24, 48));

    download(48);
    const unsigned last = (size - 1) / 48 * 48;
    assert(block(last, size - last) && written == app_size);
    assert(event(EZB_ZCL_OTA_UPGRADE_PROGRESS_CHECK));
    assert(event(EZB_ZCL_OTA_UPGRADE_PROGRESS_ABORT) && !activated);
    puts("OTA exact repeats, changed blocks, overlaps and progress deadline: PASS");
}

static void install_tests(void)
{
    download(62);
    finish();
    activate_error = outputs_off = true;
    assert(!zigbee_ota_tick() && !activated && !maintenance && !transfer_led);
    activate_error = outputs_off = false;
    download(48);
    finish();
    maintenance = true; /* PD owns the board. */
    assert(!zigbee_ota_tick() && transfer_led && !activated);
    maintenance = false;
    assert(!zigbee_ota_tick() && maintenance && !activated);
    outputs_off = true;
    assert(zigbee_ota_tick() && activated && transfer_led);
    maintenance = false;
    puts("OTA signed image stream, PD interlock, PWM shutdown and boot selection: PASS");
}

static void trial_tests(void)
{
    transfer_led = false; /* Booting starts a fresh board task. */
    now = 0;
    ota_check_boot(true);
    assert(!now && !trial_led);
    running = slot;
    online = true;
    state = ESP_OTA_IMG_PENDING_VERIFY;
    ota_check_boot(true);
    assert(state == ESP_OTA_IMG_VALID && now == 20000000 && !trial_led);
    online = false;
    now = 0;
    ota_check_boot(true);
    assert(!now && !trial_led);
    state = ESP_OTA_IMG_PENDING_VERIFY;
    if (!setjmp(reboot)) {
        ota_check_boot(true);
        assert(false);
    }
    assert(rollback && now == 180000000);
    rollback = maintenance = trial_led = false;
    if (!setjmp(reboot)) {
        ota_check_boot(false);
        assert(false);
    }
    assert(rollback && now == 180000000);
    puts("Factory boot, confirmation, missing coordinator and failed startup rollback: PASS");
}

static uint8_t *read_file(const char *path, uint32_t *length)
{
    FILE *f = fopen(path, "rb");
    assert(f && !fseek(f, 0, SEEK_END));
    long n = ftell(f);
    assert(n > 256 && n <= 0x170000 + 62);
    rewind(f);
    uint8_t *data = malloc(n);
    assert(data && fread(data, 1, n, f) == (size_t)n);
    fclose(f);
    *length = n;
    return data;
}

int main(int argc, char **argv)
{
    assert(argc == 3);
    file = read_file(argv[1], &size);
    app = read_file(argv[2], &app_size);
    memcpy(&version, file + 14, 4);
    assert(version > 1 && version == LAMP_OTA_VERSION + 1 && app_size + 62 == size);
    zigbee_ota_add_client(&running);
    zigbee_ota_configure();
    assert(!zigbee_ota_tick());
    now = 60000000;
    assert(!zigbee_ota_tick() && !queries);
    online = true;
    assert(!zigbee_ota_tick() && queries == 1);
    now += 300000000;
    assert(!zigbee_ota_tick() && queries == 2);
    ezb_zcl_ota_upgrade_query_next_image_rsp_message_t rsp = {
        .in.image.status = EZB_ZCL_OTA_UPGRADE_STATUS_CODE_NO_IMAGE_AVAILABLE,
    };
    zigbee_ota_action(EZB_ZCL_CORE_OTA_UPGRADE_QUERY_NEXT_IMAGE_RSP_CB_ID, &rsp);
    now += 301000000;
    assert(!zigbee_ota_tick() && queries == 2 && !transfer_led);
    rejection_tests();
    repeat_tests();
    install_tests();
    trial_tests();
    free(app);
    free(file);
    return 0;
}

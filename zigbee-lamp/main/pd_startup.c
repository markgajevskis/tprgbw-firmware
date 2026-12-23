#include "pd_startup.h"
#include "board.h"
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

static const char *TAG = "pd_startup";

static esp_err_t wait_for_shutdown(stusb4531_handle_t pd)
{
    const int64_t deadline = esp_timer_get_time() + 250000;
    while (!board_maintenance_ready()) {
        if (esp_timer_get_time() >= deadline) return ESP_ERR_TIMEOUT;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    const stusb4531_power_requirement_t requirement = {
        .required_voltage_mv = 5000, .minimum_current_ma = 250
    };
    stusb4531_power_status_t power;
    esp_err_t err = stusb4531_get_power_status(pd, &requirement, &power);
    if (err != ESP_OK) return err;
    if (!power.lamp_power_ok || power.contract_type != STUSB4531_CONTRACT_FIXED ||
        !board_aux_power_good()) return ESP_ERR_INVALID_STATE;
    return ESP_OK;
}

static esp_err_t load_or_backup(nvs_handle_t nvs, bool attempted,
                                const uint8_t current[32], uint8_t original[32])
{
    size_t size = 32;
    esp_err_t err = nvs_get_blob(nvs, "original", original, &size);
    if (err == ESP_ERR_NVS_NOT_FOUND && !attempted) {
        err = nvs_set_blob(nvs, "original", current, 32);
        if (err == ESP_OK) err = nvs_commit(nvs);
        size = 32;
        if (err == ESP_OK) err = nvs_get_blob(nvs, "original", original, &size);
        if (err == ESP_OK && (size != 32 || memcmp(original, current, 32)))
            return ESP_ERR_INVALID_RESPONSE;
    }
    if (err == ESP_OK && size != 32) return ESP_ERR_INVALID_SIZE;
    return err;
}

/* Bootstrap migration v1. Requires AUX + a live 5 V USB contract and an
 * original NVM backup. An attempted write is recorded BEFORE touching NVM;
 * interrupted/failed writes never cause an automatic programming loop. */
esp_err_t pd_check_startup(stusb4531_handle_t pd, const stusb4531_sink_config_t *boot)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("pd_boot", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    uint8_t done = 0, attempted = 0, original[32];
    err = nvs_get_u8(nvs, "done_v1", &done);
    if (err == ESP_OK && done == 1) goto out;
    if (err == ESP_OK && done != 0) { err = ESP_ERR_INVALID_STATE; goto out; }
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) goto out;
    err = nvs_get_u8(nvs, "attempt_v4", &attempted);
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) goto out;
    if (attempted > 1) { err = ESP_ERR_INVALID_STATE; goto out; }
    if (!board_aux_power_good() || !board_try_begin_maintenance()) {
        err = ESP_ERR_INVALID_STATE;
        goto out;
    }
    err = wait_for_shutdown(pd);
    if (err != ESP_OK) goto finished;
    /* This migration is specific to the backed-up v0.2 board configuration.
     * Byte mapping was checked by functional export/reload on this chip.
     * Opcode 3 unexpectedly swaps the two capability bytes on reload and
     * persists unrelated live fields; use AN6388 raw writes instead. */
    static const uint8_t factory[32] = {
        0x83,0x04,0x31,0x45,0,0,0,0, 0x10,0x32,0x11,0xf7,0x87,0,0,0,
        0xc0,0x20,0,0x97,0x03,0x3c,0x03,0, 0xa6,0x3c,0,0x58,0,0xc8,0x5a,0x1e
    };
    static const uint8_t exported[32] = {
        0x83,0x04,0x31,0x45,0,0,0,0, 0x10,0x32,0x11,0xf7,0x87,0,0x06,0,
        0xc0,0xe0,0,0x97,0x03,0x05,0x11,0, 0x22,0x05,0x19,0,0,0,0,0
    };
    uint8_t target[32];
    memcpy(target, factory, sizeof(target));
    target[21] = 0x05; /* 2.5 W PDP */
    target[22] = 0x01; /* Only fixed 5 V PDO1 */
    target[24] = 0x22; /* PDO1 default current (500 mA); preserve unused PDO3 */
    target[25] = 0x19; target[26] = 0x04; /* unused VSEL 5 V, USB capable */
    target[27] = 0; /* Fixed PDOs only */
    target[29] = target[30] = target[31] = 0; /* No PPS */
    uint8_t current[32];
    err = stusb4531_read_nvm(pd, current);
    if (err != ESP_OK) goto finished;
    err = load_or_backup(nvs, attempted, current, original);
    if (err != ESP_OK) goto finished;
    const bool already_programmed = memcmp(current, target, sizeof(target)) == 0;
    /* WRITE_CUST processes changed sectors in order. Only accept the exact
     * factory -> target boundary observed after sector 2 completed. */
    const bool resume_sector3 = attempted == 1 && !memcmp(current, target, 24) &&
                                !memcmp(current + 24, factory + 24, 8);
    if (attempted && !already_programmed && !resume_sector3) {
        ESP_LOGE(TAG, "Previous startup NVM write incomplete; image differs from target, manual recovery required");
        err = ESP_ERR_INVALID_STATE;
        goto finished;
    }
    if (memcmp(original, factory, sizeof(original))) {
        ESP_LOGE(TAG, "Original NVM backup differs from known factory image; manual review required");
        err = ESP_ERR_INVALID_STATE;
        goto finished;
    }
    if (resume_sector3) {
        uint8_t resumed = 0;
        err = nvs_get_u8(nvs, "resume_s3_v1", &resumed);
        if (err == ESP_OK && resumed) {
            ESP_LOGE(TAG, "Sector 3 recovery already attempted; manual recovery required");
            err = ESP_ERR_INVALID_STATE;
            goto finished;
        }
        if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) goto finished;
    } else if (!already_programmed && memcmp(current, factory, sizeof(current)) &&
               memcmp(current, exported, sizeof(current))) {
        err = ESP_ERR_INVALID_STATE;
        goto finished;
    }
    if (!board_aux_power_good()) { err = ESP_ERR_INVALID_STATE; goto finished; }
    if (already_programmed) {
        ESP_LOGI(TAG, "Startup NVM matches target; verifying without rewriting STUSB4531");
    } else {
        err = nvs_set_u8(nvs, resume_sector3 ? "resume_s3_v1" : "attempt_v4", 1);
        if (err == ESP_OK) err = nvs_commit(nvs);
        if (err != ESP_OK) goto finished;
        if (!board_aux_power_good()) { err = ESP_ERR_INVALID_STATE; goto finished; }
        if (resume_sector3)
            ESP_LOGW(TAG, "Resuming startup NVM repair: sector 3 only");
        else
            ESP_LOGW(TAG, "Programming one-time STUSB4531 startup profile: fixed 5V/500mA only; original NVM backed up");
        err = stusb4531_write_nvm_checked(pd, current, target);
    }
    /* Reload restarts the controller and can interrupt USB power. */
    if (err == ESP_OK && !board_aux_power_good()) err = ESP_ERR_INVALID_STATE;
    if (err == ESP_OK) err = stusb4531_reload_nvm(pd);
    if (err == ESP_OK) err = stusb4531_verify_sink_config(pd, boot);
    if (err != ESP_OK) ESP_LOGE(TAG, "Startup profile reload failed: %s", esp_err_to_name(err));
    if (err == ESP_OK) {
        uint8_t programmed[32];
        err = stusb4531_read_nvm(pd, programmed);
        if (err == ESP_OK && memcmp(programmed, target, sizeof(programmed)))
            err = ESP_ERR_INVALID_RESPONSE;
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "Programmed startup NVM:");
            for (unsigned i = 0; i < 4; ++i) {
                ESP_LOGI(TAG, "NVM sector %u", i);
                ESP_LOG_BUFFER_HEX_LEVEL(TAG, programmed + i * 8, 8, ESP_LOG_INFO);
            }
            err = nvs_set_blob(nvs, "startup_v1", programmed, sizeof(programmed));
            if (err == ESP_OK) err = nvs_set_u8(nvs, "done_v1", 1);
            if (err == ESP_OK) err = nvs_commit(nvs);
            if (err == ESP_OK)
                ESP_LOGI(TAG, "Startup profile verified and saved");
        }
    }
finished:
    board_end_maintenance();
out:
    nvs_close(nvs);
    return err;
}

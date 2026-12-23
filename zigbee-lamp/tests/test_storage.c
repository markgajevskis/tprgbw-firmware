#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "aux_psu.h"
#include "board.h"
#include "nvs.h"
#include "pd_startup.h"

static uint8_t factory[32], target[32], chip[32], backup[32];
static bool have_backup, done, attempted, resumed, aux = true, off = true, maintenance;
static bool commit_failed, fail_write, contract_ok = true;
static int writes, reloads, reads;
static int64_t now;
static esp_err_t aux_read;
static uint32_t aux_mw;

int64_t esp_timer_get_time(void) { return now; }
void vTaskDelay(unsigned ms) { now += ms * 1000; }
bool board_aux_power_good(void) { return aux; }
bool board_maintenance_ready(void) { return maintenance && off; }
bool board_try_begin_maintenance(void)
{
    if (maintenance) return false;
    maintenance = true;
    return true;
}
void board_end_maintenance(void) { assert(maintenance); maintenance = false; }

esp_err_t nvs_open(const char *ns, int mode, nvs_handle_t *out)
{
    (void)mode;
    *out = !strcmp(ns, "pd_boot") ? 1 : 2;
    return ESP_OK;
}
void nvs_close(nvs_handle_t h) { (void)h; }
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return commit_failed ? ESP_FAIL : ESP_OK; }

static bool *marker(const char *key)
{
    if (!strcmp(key, "attempt_v4")) return &attempted;
    if (!strcmp(key, "resume_s3_v1")) return &resumed;
    assert(!strcmp(key, "done_v1"));
    return &done;
}

esp_err_t nvs_get_u8(nvs_handle_t h, const char *key, uint8_t *value)
{
    assert(h == 1);
    if (!*marker(key)) return ESP_ERR_NVS_NOT_FOUND;
    *value = 1;
    return ESP_OK;
}

esp_err_t nvs_set_u8(nvs_handle_t h, const char *key, uint8_t value)
{
    assert(h == 1 && value == 1);
    *marker(key) = true;
    return ESP_OK;
}

esp_err_t nvs_get_u32(nvs_handle_t h, const char *key, uint32_t *value)
{
    assert(h == 2 && !strcmp(key, "aux_power_mw"));
    *value = aux_mw;
    return aux_read;
}

esp_err_t nvs_set_u32(nvs_handle_t h, const char *key, uint32_t value)
{
    assert(h == 2 && !strcmp(key, "aux_power_mw"));
    aux_mw = value;
    return ESP_OK;
}

esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *data, size_t *size)
{
    assert(h == 1 && !strcmp(key, "original") && *size == 32);
    if (!have_backup) return ESP_ERR_NVS_NOT_FOUND;
    memcpy(data, backup, 32);
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *data, size_t size)
{
    assert(h == 1 && size == 32);
    if (!strcmp(key, "original")) {
        assert(!have_backup);
        memcpy(backup, data, size);
        have_backup = true;
    } else {
        assert(!strcmp(key, "startup_v1") && !memcmp(data, target, 32));
    }
    return ESP_OK;
}

esp_err_t stusb4531_get_power_status(stusb4531_handle_t pd,
    const stusb4531_power_requirement_t *req, stusb4531_power_status_t *power)
{
    (void)pd;
    assert(req->required_voltage_mv == 5000);
    *power = (stusb4531_power_status_t){.lamp_power_ok = contract_ok,
        .contract_type = STUSB4531_CONTRACT_FIXED, .negotiated_voltage_mv = 5000};
    return ESP_OK;
}

esp_err_t stusb4531_read_nvm(stusb4531_handle_t pd, uint8_t sectors[32])
{
    (void)pd;
    assert(maintenance && off && aux && contract_ok);
    ++reads;
    memcpy(sectors, chip, 32);
    return ESP_OK;
}

esp_err_t stusb4531_write_nvm_checked(stusb4531_handle_t pd,
    const uint8_t expected[32], const uint8_t sectors[32])
{
    (void)pd;
    assert(maintenance && off && aux && attempted && have_backup && !commit_failed);
    assert(!memcmp(expected, chip, 32) && !memcmp(sectors, target, 32));
    assert(!memcmp(backup, factory, 32));
    ++writes;
    if (fail_write) return ESP_FAIL;
    memcpy(chip, sectors, 32);
    return ESP_OK;
}

esp_err_t stusb4531_reload_nvm(stusb4531_handle_t pd)
{
    (void)pd;
    assert(maintenance && off && aux && !memcmp(chip, target, 32));
    ++reloads;
    return ESP_OK;
}

esp_err_t stusb4531_verify_sink_config(stusb4531_handle_t pd, const stusb4531_sink_config_t *boot)
{
    (void)pd;
    assert(boot->fixed_pdo_count == 1 && !boot->pps_enabled);
    return ESP_OK;
}

static void load_image(const char *path, uint8_t image[32])
{
    FILE *f = fopen(path, "rb");
    assert(f && fread(image, 1, 32, f) == 32 && fgetc(f) == EOF);
    fclose(f);
}

static esp_err_t check_startup(void)
{
    const stusb4531_sink_config_t boot = {.fixed_pdo_count = 1, .pdo2_voltage_mv = 5000};
    esp_err_t result = pd_check_startup(NULL, &boot);
    assert(!maintenance);
    return result;
}

int main(int argc, char **argv)
{
    assert(argc == 3);
    load_image(argv[1], factory);
    load_image(argv[2], target);
    memcpy(chip, factory, 32);
    aux = false;
    assert(check_startup() == ESP_ERR_INVALID_STATE);
    aux = true;
    off = false;
    assert(check_startup() == ESP_ERR_TIMEOUT);
    off = true;
    contract_ok = false;
    assert(check_startup() == ESP_ERR_INVALID_STATE && !reads);
    contract_ok = true;
    commit_failed = true;
    assert(check_startup() == ESP_FAIL && !writes);
    commit_failed = false;
    assert(check_startup() == ESP_OK && writes == 1 && reloads == 1 && done);
    int prior_reads = reads;
    assert(check_startup() == ESP_OK && reads == prior_reads && writes == 1);
    done = false;
    assert(check_startup() == ESP_OK && done && writes == 1 && reloads == 2);

    done = false;
    chip[0] ^= 1;
    assert(check_startup() == ESP_ERR_INVALID_STATE && writes == 1);
    memcpy(chip, target, 24);
    memcpy(chip + 24, factory + 24, 8);
    fail_write = true;
    assert(check_startup() == ESP_FAIL && resumed && writes == 2);
    assert(check_startup() == ESP_ERR_INVALID_STATE && writes == 2 && !done);

    aux_read = ESP_ERR_NVS_NOT_FOUND;
    assert(aux_psu_init() == ESP_OK && aux_psu_power_mw() == 24000);
    aux_read = ESP_FAIL;
    assert(aux_psu_init() == ESP_OK && aux_psu_power_mw() == 0);
    aux_read = ESP_OK;
    aux_mw = 200001;
    assert(aux_psu_init() == ESP_OK && aux_psu_power_mw() == 0);
    aux_mw = 12000;
    assert(aux_psu_init() == ESP_OK && aux_psu_power_mw() == 12000);
    commit_failed = true;
    assert(aux_psu_set_watts(15) == ESP_FAIL && aux_psu_power_mw() == 12000);
    commit_failed = false;
    assert(aux_psu_set_watts(15) == ESP_OK && aux_psu_power_mw() == 15000);
    puts("AUX settings, PD backup, output interlock and interrupted migration: PASS");
}

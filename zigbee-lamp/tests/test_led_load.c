#include "led_load.h"
#include "board.h"
#include "nvs.h"
#include "power_policy.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t limit;
static bool running, done;
static int64_t now = 1000000;
static board_rail_t sample = {.gain_ppm = RAIL_GAIN_UNITY, .lights_off = true, .rail_mv = 12001};
static bool locked, refuse, never_off, present, bad_read, fail_commit, fail_write;
static uint32_t stored, queued, bound;
static uint32_t saved_limit;
static bool has_limit, writing_limit;
static unsigned writes;
int64_t esp_timer_get_time(void) { return now; }
void vTaskDelay(unsigned ms) { now += ms * 1000; }
board_rail_t board_read_rail(void) { return sample; }
void board_set_aux_limit_off(bool off) { sample.aux_limit_off = off; }
uint32_t aux_psu_power_mw(void) { return 24000; }
void board_set_power_profile(uint32_t value, uint32_t aux) { bound = value; limit = aux; }
void board_load_cancel(void) { running = done = false; }
const char *board_load_start(void) { running = true; return "RUN"; }
const char *board_load_poll(unsigned *remaining)
{
    *remaining = running ? 6000 : 0;
    return running ? "RUN" : done ? "DONE" : "STOPPED";
}
bool board_try_begin_maintenance(void) { assert(!locked); return locked = !refuse; }
bool board_maintenance_ready(void) { assert(locked); return !never_off; }
void board_end_maintenance(void) { assert(locked); locked = false; }

esp_err_t nvs_open(const char *ns, int mode, nvs_handle_t *nvs)
{
    assert(!strcmp(ns, "lamp_settings"));
    if (mode == NVS_READONLY && !present && !has_limit) return ESP_ERR_NVS_NOT_FOUND;
    *nvs = 1;
    return ESP_OK;
}
void nvs_close(nvs_handle_t nvs) { assert(nvs == 1); }
esp_err_t nvs_get_u32(nvs_handle_t nvs, const char *key, uint32_t *value)
{
    assert(nvs == 1);
    if (!strcmp(key, "aux_limit_v1")) {
        if (!has_limit) return ESP_ERR_NVS_NOT_FOUND;
        *value = saved_limit;
        return bad_read ? ESP_FAIL : ESP_OK;
    }
    assert(!strcmp(key, "led_load_v2"));
    if (!present) return ESP_ERR_NVS_NOT_FOUND;
    *value = stored;
    return bad_read ? ESP_FAIL : ESP_OK;
}
esp_err_t nvs_set_u32(nvs_handle_t nvs, const char *key, uint32_t value)
{
    writing_limit = !strcmp(key, "aux_limit_v1");
    assert(nvs == 1 && (writing_limit || !strcmp(key, "led_load_v2")) && locked && sample.lights_off);
    if (fail_write) return ESP_FAIL;
    ++writes;
    queued = value;
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t nvs)
{
    assert(nvs == 1 && locked);
    if (fail_commit) return ESP_FAIL;
    if (writing_limit) {
        saved_limit = queued;
        has_limit = true;
    } else {
        stored = queued;
        present = true;
    }
    return ESP_OK;
}

static void check(const char *op, const char *expected)
{
    char command[100], reply[RAIL_LINE_SIZE];
    snprintf(command, sizeof(command), "TPRGBW-POWER 12345678 %s", op);
    assert(led_load_command(command, reply));
    if (!strstr(reply, expected)) fprintf(stderr, "%s -> %s\n", op, reply);
    assert(strstr(reply, expected) && !locked);
}

static void measure(void)
{
    check("READ", "OK");
    check("START", "RUN");
    check("POLL", "12001 6000");
    running = false;
    done = true;
    check("POLL", "DONE");
}

static void check_aux_limit(void)
{
    const uint32_t profile = stored;
    check("READ", "2800 1500 12001 0 ON");
    sample.lights_off = false;
    check("LIMIT OFF", "LIMIT LIGHTS");
    sample.lights_off = true;
    sample.voltage_override = true;
    check("LIMIT OFF", "LIMIT BLOCKED");
    sample.voltage_override = false;
    refuse = true;
    check("LIMIT OFF", "LIMIT BUSY");
    refuse = false;
    assert(!has_limit && !sample.aux_limit_off);
    check("LIMIT OFF", "LIMIT OK ACTIVE 2800 1500 12001 0 OFF");
    check("LIMIT ON", "LIMIT EXPIRED");
    sample.aux_limit_off = false;
    led_load_init();
    assert(sample.aux_limit_off && stored == profile);
    check("READ", "12001 0 OFF");
    check("AUX 2000", "2800 2000 12001 0 OFF");
    sample.voltage_override = true;
    check("READ", "12001 0 HELD");
    check("LIMIT ON", "LIMIT OK BLOCKED 2800 2000 12001 0 ON");
    sample.voltage_override = false;
    led_load_init();
    assert(!sample.aux_limit_off && bound == 31600 && limit == 24000);
    saved_limit = 1; /* A corrupted value must never opt out. */
    led_load_init();
    check("READ", "12001 0 UNCONFIRMED");
    check("LIMIT OFF", "LIMIT STORAGE");
    assert(!sample.aux_limit_off);
    check("LIMIT ON", "12001 0 ON");
    for (int i=0; i<3; ++i) {
        check("READ", "12001 0 ON");
        fail_write = i == 0;
        fail_commit = i == 1;
        bad_read = i == 2;
        check("LIMIT OFF", "LIMIT STORAGE");
        assert(!sample.aux_limit_off);
        fail_write = fail_commit = bad_read = false;
        led_load_init();
        assert(!sample.aux_limit_off);
    }
    puts("AUX-only limit, readback, storage, voltage interlock and reboot: PASS");
}

int main(void)
{
    char reply[RAIL_LINE_SIZE];
    led_load_init();
    check("READ", "READ OK DEFAULT 0 2000 12001 0 ON");
    assert(limit == UINT32_MAX && !bound);
    const char *invalid[] = {"TPRGBW-LOAD 12345678 READ", "TPRGBW-POWER 222 READ",
        "TPRGBW-POWER 12345678 SAVE -2800 2000", "TPRGBW-POWER 12345678 SAVE 02800 2000",
        "TPRGBW-POWER 12345678 SAVE 2800 ", "TPRGBW-POWER 12345678 SAVE 2800 2000x",
        "TPRGBW-POWER 12345678 AUX 200000", "TPRGBW-POWER 12345678 START ",
        "TPRGBW-POWER 12345678 LIMIT", "TPRGBW-POWER 12345678 LIMIT OFF ",
        "TPRGBW-POWER 12345678 LIMIT 0", "TPRGBW-POWER 12345678 LIMIT OFF EXTRA"};
    for (unsigned i=0; i<sizeof(invalid)/sizeof(*invalid); ++i)
        assert(!led_load_command(invalid[i], reply));
    check("SAVE 2800 2000", "RETEST");
    check("START", "RUN");
    check("SAVE 2800 2000", "RETEST");
    check("CANCEL", "OK");
    check("POLL", "STOPPED");
    check("SAVE 2800 2000", "RETEST");
    measure();
    check("READ", "OK");
    check("SAVE 2800 2000", "RETEST");
    measure();
    now += 120000000;
    check("SAVE 2800 2000", "EXPIRED");
    measure();
    assert(led_load_command("TPRGBW-POWER 00000000 SAVE 2800 2000", reply));
    assert(strstr(reply, "EXPIRED"));
    check("SAVE 280 2000", "RANGE");
    check("SAVE 3000 2000", "RANGE");
    check("SAVE 2800 100", "RANGE");
    check("SAVE 2800 16667", "RANGE");
    sample.lights_off = false;
    check("SAVE 2800 2000", "LIGHTS");
    sample.lights_off = true;
    refuse = true;
    check("SAVE 2800 2000", "BUSY");
    refuse = false;
    never_off = true;
    check("SAVE 2800 2000", "BUSY");
    never_off = false;
    sample.voltage_override = true;
    check("SAVE 2800 2000", "BLOCKED");
    sample.voltage_override = false;
    assert(writes == 0 && !bound);
    check("SAVE 2800 2000", "OK ACTIVE 2800 2000");
    check("SAVE 2750 3000", "EXPIRED");
    assert(writes == 1 && bound == 31600 && limit == 24000);
    bound = limit = 0;
    led_load_init();
    assert(bound == 31600 && limit == 24000);
    check("READ", "OK ACTIVE 2800 2000");
    check("AUX 1500", "OK ACTIVE 2800 1500");
    assert(bound == 31600 && limit == 18000);
    sample.voltage_override = true;
    check("READ", "OK BLOCKED 2800 1500");
    check("RESET", "OK BLOCKED 0 1500");
    sample.voltage_override = false;
    led_load_init();
    assert(!bound && limit == 18000);
    stored = 2800;
    led_load_init();
    assert(!bound && !limit);
    check("READ", "STORAGE UNKNOWN");
    check("START", "STORAGE");
    check("AUX 1000", "OK DEFAULT 0 1000");
    for (int i=0; i<3; ++i) {
        measure();
        fail_write = i == 0;
        fail_commit = i == 1;
        bad_read = i == 2;
        check("SAVE 2800 1500", "STORAGE UNKNOWN");
        assert(!bound && !limit);
        fail_write = fail_commit = bad_read = false;
        led_load_init();
        /* A readback failure may follow a durable write, never a partial pair. */
        assert(i == 2 ? bound == 31600 && limit == 18000 : !bound && limit == 12000);
    }
    puts("Timed test authorization, storage, reboot, AUX rating changes and reset: PASS");
    check_aux_limit();
    return 0;
}

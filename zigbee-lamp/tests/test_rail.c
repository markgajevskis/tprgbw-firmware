#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include "board.h"
#include "light_math.h"
#include "nvs.h"
#include "power_policy.h"
#include "rail_calibration.h"

static int64_t now = 1000000;
static board_rail_t sample = {.uncorrected_mv = 11880, .adc_code = 2150, .check_pin_mv = 1082,
                              .aux = true, .lights_off = true};
static bool busy, maintenance, off = true, stale, probing, fail_write, fail_commit, bad_readback;
static int noise_mv;
static unsigned writes;
static uint32_t stored, pending;
static uint32_t saved_override;
static bool saving_override, switched_during_commit;
static esp_err_t mode_error = ESP_ERR_NVS_NOT_FOUND;
static esp_err_t read_err = ESP_ERR_NVS_NOT_FOUND;

int64_t esp_timer_get_time(void) { return now; }
void vTaskDelay(unsigned ms) { now += ms * 1000; }
board_rail_t board_read_rail(void)
{
    board_rail_t copy = sample;
    copy.time_us = stale ? now - 100000 : now;
    if (!probing) copy.uncorrected_mv = 0;
    else if ((now / 20000) % 2) copy.uncorrected_mv += noise_mv;
    return copy;
}
void board_set_rail_probe(bool enabled) { assert(enabled != probing); probing = enabled; }
void board_set_rail_gain(uint32_t ppm) { sample.gain_ppm = ppm; }
bool board_override_ready(uint32_t source_epoch)
{
    assert(maintenance && off && sample.lights_off);
    if (!sample.aux || stale || source_epoch != sample.source_epoch) return false;
    return true;
}
void board_set_voltage_override(bool enabled) { sample.voltage_override = enabled; }
bool board_try_begin_maintenance(void)
{
    assert(!maintenance);
    return maintenance = !busy;
}
bool board_maintenance_ready(void) { return maintenance && off; }
void board_end_maintenance(void) { assert(maintenance); maintenance = false; }

esp_err_t nvs_open(const char *ns, int mode, nvs_handle_t *out)
{
    assert(!strcmp(ns, "lamp_settings"));
    *out = mode;
    return ESP_OK;
}
void nvs_close(nvs_handle_t h) { (void)h; }
esp_err_t nvs_get_u32(nvs_handle_t h, const char *key, uint32_t *value)
{
    if (!strcmp(key, "rail_bypass_v1")) {
        *value = saved_override + (h == NVS_READWRITE && bad_readback);
        return mode_error;
    }
    assert(!strcmp(key, "rail_ppm_v1"));
    *value = stored + (h == NVS_READWRITE && bad_readback);
    return read_err;
}
esp_err_t nvs_set_u32(nvs_handle_t h, const char *key, uint32_t value)
{
    assert(h == NVS_READWRITE);
    saving_override = !strcmp(key, "rail_bypass_v1");
    if (saving_override) {
        assert(!value || (maintenance && off && sample.lights_off));
    } else {
        assert(!strcmp(key, "rail_ppm_v1") && maintenance && off);
        assert(rail_gain_valid(value));
        ++writes;
    }
    pending = value;
    return fail_write ? ESP_FAIL : ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t h)
{
    assert(h == NVS_READWRITE);
    if (fail_commit) return ESP_FAIL;
    if (saving_override) {
        saved_override = pending;
        mode_error = ESP_OK;
        if (switched_during_commit) ++sample.source_epoch;
        return ESP_OK;
    }
    stored = pending;
    read_err = ESP_OK;
    return ESP_OK;
}

static void check_capture(const char *op, const char *result, const char *stats)
{
    char input[RAIL_LINE_SIZE], reply[RAIL_LINE_SIZE], expected[RAIL_LINE_SIZE];
    snprintf(input, sizeof(input), "TPRGBW-CAL 12345678 %s", op);
    snprintf(expected, sizeof(expected), "TPRGBW-CAL 12345678 %s", result);
    assert(rail_command(input, reply));
    char *guard = reply;
    if (!strncmp(reply, "TPRGBW-ADC ", 11)) {
        guard = strchr(reply, '\n');
        assert(guard);
        *guard++ = '\0';
        assert(!strncmp(reply, "TPRGBW-ADC 12345678 ", 20));
        if (stats) assert(!strcmp(reply + 20, stats));
    } else assert(!stats);
    char *response = strchr(guard, '\n');
    assert(response);
    *response++ = '\0';
    assert(!strncmp(guard, "TPRGBW-GUARD 12345678 ", 22));
    assert((strstr(guard, " ACTIVE") != NULL) == sample.voltage_override);
    if (strcmp(response, expected)) fprintf(stderr, "Got %s, expected %s\n", response, expected);
    assert(!strcmp(response, expected) && !maintenance && !probing);
}

static void check(const char *op, const char *result) { check_capture(op, result, NULL); }
static void read_default(void) { check("READ", "READ OK 11880 1000000"); }

static void check_override(void)
{
    char reply[RAIL_LINE_SIZE];
    sample.uncorrected_mv = 5872;
    check("OVERRIDE BOTH PERSIST 12000", "OVERRIDE EXPIRED 0 1000000");
    check("READ", "READ RANGE 0 1000000");
    assert(!rail_command("TPRGBW-CAL 12345678 OVERRIDE", reply));
    assert(!rail_command("TPRGBW-CAL 12345678 OVERRIDE BOTH 12000", reply));
    assert(!rail_command("TPRGBW-CAL 12345678 OVERRIDE USB 12000", reply));
    assert(!rail_command("TPRGBW-CAL 12345678 OVERRIDE BOTH PERSIST 12000x", reply));
    check("OVERRIDE BOTH PERSIST 05000", "OVERRIDE RANGE 0 1000000");
    check("READ", "READ RANGE 0 1000000");
    check("OVERRIDE BOTH PERSIST 13201", "OVERRIDE RANGE 0 1000000");
    check("READ", "READ RANGE 0 1000000");
    now += 120000000;
    check("OVERRIDE BOTH PERSIST 12000", "OVERRIDE EXPIRED 0 1000000");
    sample.aux = false;
    check("READ", "READ AUX 0 1000000");
    sample.aux = true;
    check("OVERRIDE BOTH PERSIST 12000", "OVERRIDE BLOCKED 0 1000000");
    check("READ", "READ RANGE 0 1000000");
    ++sample.source_epoch;
    check("OVERRIDE BOTH PERSIST 12000", "OVERRIDE CHANGED 0 1000000");
    check("READ", "READ RANGE 0 1000000");
    busy = true;
    check("OVERRIDE BOTH PERSIST 12000", "OVERRIDE BUSY 0 1000000");
    busy = false;
    check("READ", "READ RANGE 0 1000000");
    sample.lights_off = false;
    check("OVERRIDE BOTH PERSIST 12000", "OVERRIDE LIGHTS 0 1000000");
    sample.lights_off = true;
    assert(!sample.voltage_override);

    check("READ", "READ RANGE 0 1000000");
    switched_during_commit = true;
    check("OVERRIDE BOTH PERSIST 12000", "OVERRIDE CHANGED 0 1000000");
    switched_during_commit = false;
    assert(!saved_override && !sample.voltage_override);
    check("READ", "READ RANGE 0 1000000");
    bad_readback = true;
    check("OVERRIDE BOTH PERSIST 12000", "OVERRIDE STORAGE 0 1000000");
    bad_readback = false;
    assert(!saved_override && !sample.voltage_override);
    assert(rail_command("TPRGBW-CAL 12345678 READ", reply));
    assert(strstr(reply, "TPRGBW-GUARD 12345678 READ UNKNOWN\n"));
    check("PROTECT", "PROTECT OK 0 1000000");

    assert(rail_command("TPRGBW-CAL 12345678 READ", reply));
    assert(strstr(reply, "TPRGBW-GUARD 12345678 READ READY\n"));
    check("OVERRIDE BOTH PERSIST 12000", "OVERRIDE OK 0 1000000");
    assert(sample.voltage_override && saved_override && !writes);
    sample.voltage_override = false;
    rail_calibration_load();
    assert(sample.voltage_override && sample.gain_ppm == RAIL_GAIN_UNITY);
    check("OVERRIDE BOTH PERSIST 12000", "OVERRIDE EXPIRED 0 1000000");
    sample.uncorrected_mv = 11880;
    read_default();
    check("SAVE 12000", "SAVE ACTIVE 11880 1000000");
    sample.lights_off = false;
    stale = true;
    fail_write = true;
    check("PROTECT", "PROTECT STORAGE 0 1000000");
    assert(!sample.voltage_override && saved_override);
    fail_write = false;
    check("PROTECT", "PROTECT OK 0 1000000");
    rail_calibration_load();
    assert(!sample.voltage_override && !saved_override && !writes);
    saved_override = 1; /* A stray value must not enable an override at boot. */
    rail_calibration_load();
    assert(!sample.voltage_override);
    check("PROTECT", "PROTECT OK 0 1000000");
    stale = false;
    sample.lights_off = true;
    sample.uncorrected_mv = 0;
    check("READ", "READ ADC 0 1000000");
    fail_commit = true;
    check("OVERRIDE BOTH PERSIST 12000", "OVERRIDE STORAGE 0 1000000");
    assert(!sample.voltage_override);
    fail_commit = false;
    check("PROTECT", "PROTECT OK 0 1000000");
    check("READ", "READ ADC 0 1000000");
    check("OVERRIDE BOTH PERSIST 12000", "OVERRIDE OK 0 1000000");
    sample.aux = false;
    check("READ", "READ AUX 0 1000000");
    check("PROTECT", "PROTECT OK 0 1000000");
    assert(!sample.voltage_override && !saved_override);
    sample.aux = true;
    sample.uncorrected_mv = 11880;
}

int main(void)
{
    assert(rail_correct_mv(0, 1050000) == 0 && rail_correct_mv(-1, 1000000) == 0);
    assert(rail_correct_mv(INT_MAX, 950000) == 0 && rail_correct_mv(12000, UINT32_MAX) == 0);
    assert(rail_correct_mv(12000, 949999) == 0 && rail_correct_mv(12000, 1050001) == 0);
    assert(rail_correct_mv(12000, 950000) == 11400 && rail_correct_mv(12000, 1050000) == 12600);
    for (int mv = 0; mv <= 3300; ++mv)
        assert(rail_correct_mv(mv * RAIL_DIVIDER_RATIO, RAIL_GAIN_UNITY) == mv * 11);
    assert(!light_power_allowed(rail_correct_mv(5000, 1050000), true, false, 0, false));
    assert(!light_power_allowed(rail_correct_mv(15000, 950000), false, true, 12000, false));
    assert(!light_power_allowed(rail_correct_mv(10800, 990000), true, false, 0, false));
    assert(!light_power_allowed(rail_correct_mv(9900, 1010000), false, true, 9000, false));

    rail_calibration_load();
    assert(sample.gain_ppm == RAIL_GAIN_UNITY && !writes);
    char reply[RAIL_LINE_SIZE];
    assert(!rail_command("erase", reply));
    assert(!rail_command("TPRGBW-CAL 1234567 READ", reply));
    assert(!rail_command("TPRGBW-CAL 12345678 SAVE 12.00", reply));
    assert(!rail_command("TPRGBW-CAL 12345678 SAVE 12000x", reply));
    check_override();
    check("SAVE 12000", "SAVE EXPIRED 0 1000000");
    read_default();
    assert(rail_command("TPRGBW-CAL 00000000 SAVE 12000", reply));
    assert(strstr(reply, "EXPIRED"));
    now += 120000000;
    check("SAVE 12000", "SAVE EXPIRED 0 1000000");
    read_default();
    check("SAVE 00000", "SAVE RANGE 11880 1000000");
    read_default();
    check("SAVE 13201", "SAVE RANGE 11880 1000000");
    read_default();
    check("SAVE 11000", "SAVE RANGE 11880 1000000");
    read_default();
    sample.uncorrected_mv = 12001;
    check("SAVE 12000", "SAVE CHANGED 11880 1000000");
    sample.uncorrected_mv = 0;
    check("READ", "READ ADC 0 1000000");
    sample.uncorrected_mv = 11880;
    sample.aux = false;
    check("READ", "READ AUX 0 1000000");
    check("SAVE 12000", "SAVE RANGE 0 1000000");
    sample.aux = true;
    sample.lights_off = false;
    check("READ", "READ LIGHTS 0 1000000");
    sample.lights_off = true;
    stale = true;
    check("READ", "READ STALE 0 1000000");
    stale = false;
    noise_mv = 220;
    check_capture("READ", "READ OK 11990 1000000", "READ 11880 11990 12100 2150 1082");
    noise_mv = 330;
    check_capture("SAVE 12000", "SAVE UNSTABLE 11990 1000000", "SAVE 11880 12045 12210 2150 1082");
    check_capture("READ", "READ UNSTABLE 0 1000000", "READ 11880 12045 12210 2150 1082");
    check("SAVE 12000", "SAVE RANGE 0 1000000");
    noise_mv = 0;
    sample.uncorrected_mv = 13497; /* 1.227 V at GPIO0, meter reads 12 V. */
    sample.check_pin_mv = 1090;
    check_capture("READ", "READ OK 13497 1000000", "READ 13497 13497 13497 2150 1090");
    check("SAVE 12000", "SAVE RANGE 13497 1000000");
    sample.uncorrected_mv = 14190;
    sample.check_pin_mv = 0;
    check_capture("READ", "READ RANGE 0 1000000", "READ 14190 14190 14190 2150 0");
    sample.uncorrected_mv = 11880;
    sample.check_pin_mv = 1082;
    read_default();
    busy = true;
    check("SAVE 12000", "SAVE BUSY 11880 1000000");
    busy = false;
    read_default();
    off = false;
    check("SAVE 12000", "SAVE BUSY 11880 1000000");
    off = true;
    assert(!writes);

    read_default();
    fail_write = true;
    check("SAVE 12000", "SAVE STORAGE 11880 1000000");
    fail_write = false;
    read_default();
    fail_commit = true;
    check("SAVE 12000", "SAVE STORAGE 11880 1000000");
    fail_commit = false;
    read_default();
    bad_readback = true;
    check("SAVE 12000", "SAVE STORAGE 11880 1000000");
    bad_readback = false;
    /* Commit succeeded before readback failed. Another save matching RAM
     * must replace the stale value in flash before reporting success. */
    assert(stored == 1010101 && sample.gain_ppm == RAIL_GAIN_UNITY);
    read_default();
    check("SAVE 11880", "SAVE OK 11880 1000000");
    rail_calibration_load();
    assert(sample.gain_ppm == RAIL_GAIN_UNITY && stored == RAIL_GAIN_UNITY);
    read_default();
    check("SAVE 12000", "SAVE OK 11880 1010101");
    assert(rail_correct_mv(11880, sample.gain_ppm) == 12000);
    sample.gain_ppm = 0;
    rail_calibration_load();
    assert(sample.gain_ppm == 1010101);
    check("SAVE 12000", "SAVE EXPIRED 0 1010101");
    check("READ", "READ OK 11880 1010101");
    unsigned before = writes;
    check("SAVE 12000", "SAVE OK 11880 1010101");
    assert(writes == before);
    check("READ", "READ OK 11880 1010101");
    check("SAVE 11700", "SAVE OK 11880 984848");
    assert(rail_correct_mv(11880, sample.gain_ppm) == 11700);
    check("READ", "READ OK 11880 984848");
    check("OVERRIDE BOTH PERSIST 12000", "OVERRIDE OK 11880 984848");
    rail_calibration_load();
    assert(sample.voltage_override && sample.gain_ppm == 984848);
    check("PROTECT", "PROTECT OK 0 984848");
    rail_calibration_load();
    assert(!sample.voltage_override && sample.gain_ppm == 984848);
    stored = 2;
    rail_calibration_load();
    assert(rail_correct_mv(11880, sample.gain_ppm) == 0);
    sample.aux = false;
    check("READ", "READ AUX 0 0");
    check("RESET", "RESET OK 0 1000000");
    assert(stored == RAIL_GAIN_UNITY);
    read_err = ESP_FAIL;
    rail_calibration_load();
    assert(sample.gain_ppm == 0);
    puts("Rail calibration, USB commands, sample stability, interlocks and NVS recovery: PASS");
}

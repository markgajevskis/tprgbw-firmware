#include "rail_calibration.h"
#include "board.h"
#include "power_policy.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include <stdio.h>
#include <string.h>

static const char *TAG = "rail";
static const char *KEY = "rail_ppm_v1";
static const char *OVERRIDE_KEY = "rail_bypass_v1";
/* Accept only this exact, versioned opt-in. A missing key means normal checks. */
static const uint32_t OVERRIDE_BOTH = 0x5241494Cu;
static bool override_uncertain, gain_uncertain;

void rail_calibration_load(void)
{
    uint32_t ppm = 0, mode = 0;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("lamp_settings", NVS_READONLY, &nvs);
    esp_err_t mode_err = err;
    if (err == ESP_OK) {
        err = nvs_get_u32(nvs, KEY, &ppm);
        mode_err = nvs_get_u32(nvs, OVERRIDE_KEY, &mode);
        nvs_close(nvs);
    }
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        ppm = RAIL_GAIN_UNITY;
    } else if (err != ESP_OK || !rail_gain_valid(ppm)) {
        ESP_LOGE(TAG, "Invalid rail calibration. Restore the default over USB.");
        ppm = 0;
    }
    override_uncertain = mode_err != ESP_ERR_NVS_NOT_FOUND &&
        (mode_err != ESP_OK || (mode != 0 && mode != OVERRIDE_BOTH));
    if (override_uncertain) ESP_LOGE(TAG, "Unverified voltage override. Restore checks over USB.");
    board_set_voltage_override(mode_err == ESP_OK && mode == OVERRIDE_BOTH);
    board_set_rail_gain(ppm);
    gain_uncertain = !rail_gain_valid(ppm);
}

static bool store_setting(const char *key, uint32_t value)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("lamp_settings", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return false;
    err = nvs_set_u32(nvs, key, value);
    if (err == ESP_OK) err = nvs_commit(nvs);
    uint32_t check = 0;
    if (err == ESP_OK) err = nvs_get_u32(nvs, key, &check);
    nvs_close(nvs);
    return err == ESP_OK && check == value;
}

static const char *store_gain(uint32_t ppm)
{
    if (!rail_gain_valid(ppm)) return "RANGE";
    /* A failed readback can leave a new gain in flash and the old one in RAM.
     * The next save must verify flash even when the requested gain matches RAM. */
    if (!gain_uncertain && board_read_rail().gain_ppm == ppm) return "OK";
    gain_uncertain = !store_setting(KEY, ppm);
    if (gain_uncertain) return "STORAGE";
    board_set_rail_gain(ppm);
    return "OK";
}

typedef struct {
    int low_mv, average_mv, high_mv;
    int code, check_pin_mv;
} capture_t;

/* Keep a rejected capture for diagnostics. It must never authorize a gain change. */
static const char *collect(capture_t *capture)
{
    enum { SAMPLES = 32 };
    int total = 0, code_total = 0, check_total = 0;
    bool check_valid = true;
    int64_t previous = esp_timer_get_time();
    for (unsigned count = 0; count < SAMPLES;) {
        vTaskDelay(pdMS_TO_TICKS(20));
        const board_rail_t sample = board_read_rail();
        if (esp_timer_get_time() - sample.time_us >= 100000 ||
            sample.time_us - previous >= 100000) return "STALE";
        if (sample.time_us <= previous) continue;
        previous = sample.time_us;
        if (!sample.lights_off) return "LIGHTS";
        if (!sample.aux) return "AUX";
        const int mv = sample.uncorrected_mv;
        if (!mv) return "ADC";
        if (!count || mv < capture->low_mv) capture->low_mv = mv;
        if (mv > capture->high_mv) capture->high_mv = mv;
        total += mv;
        code_total += sample.adc_code;
        if (!sample.check_pin_mv) check_valid = false;
        check_total += sample.check_pin_mv;
        ++count;
    }
    capture->average_mv = (total + SAMPLES / 2) / SAMPLES;
    capture->code = (code_total + SAMPLES / 2) / SAMPLES;
    if (check_valid) capture->check_pin_mv = (check_total + SAMPLES / 2) / SAMPLES;
    if (capture->low_mv < 10000 || capture->high_mv > 14000) return "RANGE";
    if (capture->high_mv - capture->low_mv > 220) return "UNSTABLE";
    return "OK";
}

static const char *measure(capture_t *capture)
{
    board_set_rail_probe(true);
    const char *status = collect(capture);
    board_set_rail_probe(false);
    return status;
}

/* Changes to the voltage policy use the same PWM shutdown as PD maintenance.
 * Only a successful call owns the maintenance lock. */
static const char *begin_change(void)
{
    if (!board_read_rail().lights_off) return "LIGHTS";
    if (!board_try_begin_maintenance()) return "BUSY";
    const int64_t deadline = esp_timer_get_time() + 250000;
    while (!board_maintenance_ready()) {
        if (esp_timer_get_time() >= deadline) {
            board_end_maintenance();
            return "BUSY";
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return NULL;
}

static const char *apply(int raw_mv, int meter_mv, capture_t *capture)
{
    const char *result = begin_change();
    if (result) return result;
    if (!meter_mv) {
        /* Allow recovery on computer power even if the ADC or trim is bad. */
        result = store_gain(RAIL_GAIN_UNITY);
    } else {
        result = measure(capture);
        if (strcmp(result, "OK")) goto done;
        const int now_mv = capture->average_mv;
        if (now_mv < raw_mv - 60 || now_mv > raw_mv + 60) {
            result = "CHANGED";
            goto done;
        }
        /* Always use the original divider reading, never compound earlier trims. */
        uint32_t ppm = ((uint64_t)meter_mv * RAIL_GAIN_UNITY + raw_mv / 2) / raw_mv;
        result = store_gain(ppm);
    }
done:
    board_end_maintenance();
    return result;
}

static const char *restore_checks(void)
{
    /* Restore protection immediately, even when flash storage is failing.
     * An unconfirmed write must remain visible and retryable over USB. */
    board_set_voltage_override(false);
    override_uncertain = !store_setting(OVERRIDE_KEY, 0);
    return override_uncertain ? "STORAGE" : "OK";
}

static const char *enable_override(uint32_t source_epoch)
{
    const char *result = begin_change();
    if (result) return result;
    result = "CHANGED";
    if (board_override_ready(source_epoch)) {
        const bool saved = store_setting(OVERRIDE_KEY, OVERRIDE_BOTH);
        if (saved && board_override_ready(source_epoch)) {
            board_set_voltage_override(true);
            result = "OK";
        } else {
            /* The NVS write may already be durable despite an error. */
            restore_checks();
            if (!saved || override_uncertain) result = "STORAGE";
        }
    }
    board_end_maintenance();
    return result;
}

static bool parse_meter(const char *digits, int *mv)
{
    if (strlen(digits) != 5 || strspn(digits, "0123456789") != 5) return false;
    *mv = 0;
    for (int i = 0; i < 5; ++i) *mv = *mv * 10 + digits[i] - '0';
    return true;
}

/* A READ issues one two-minute preview. Reinstating protection is always
 * possible, even if the ADC is broken or lights are currently requested. */
bool rail_command(const char *line, char reply[RAIL_LINE_SIZE])
{
    static char token[9];
    static int preview_mv;
    static int64_t expires;
    static uint32_t source_epoch;
    static bool can_override;
    const char prefix[] = "TPRGBW-CAL ";
    if (strncmp(line, prefix, sizeof(prefix) - 1)) return false;
    const char *id = line + sizeof(prefix) - 1;
    if (strspn(id, "0123456789") != 8 || id[8] != ' ') return false;
    const char *op = id + 9;
    const char *status;
    int raw_mv = 0;
    capture_t capture = {0};
    const char persist[] = "OVERRIDE BOTH PERSIST ";
    if (!strcmp(op, "READ")) {
        source_epoch = board_read_rail().source_epoch;
        status = measure(&capture);
        if (!strcmp(status, "OK")) raw_mv = capture.average_mv;
        const board_rail_t sample = board_read_rail();
        can_override = sample.aux && sample.lights_off && rail_gain_valid(sample.gain_ppm) &&
            sample.source_epoch == source_epoch && !sample.voltage_override && !override_uncertain &&
            (raw_mv || !strcmp(status, "ADC") || !strcmp(status, "UNSTABLE") || !strcmp(status, "RANGE"));
        memcpy(token, id, 8);
        preview_mv = raw_mv;
        expires = esp_timer_get_time() + 120000000;
    } else if (!strcmp(op, "PROTECT")) {
        expires = 0;
        status = restore_checks();
    } else {
        int meter_mv = 0;
        if (!strncmp(op, "SAVE ", 5) && parse_meter(op + 5, &meter_mv)) {
            op = "SAVE";
        } else if (!strncmp(op, persist, sizeof(persist) - 1) &&
                   parse_meter(op + sizeof(persist) - 1, &meter_mv)) {
            op = "OVERRIDE";
        } else if (strcmp(op, "RESET")) return false;
        status = "EXPIRED";
        if (!memcmp(token, id, 8) && esp_timer_get_time() < expires) {
            expires = 0;
            raw_mv = preview_mv;
            if (board_read_rail().voltage_override || override_uncertain) status = "ACTIVE";
            else if (!strcmp(op, "RESET")) status = apply(0, 0, &capture);
            else if (meter_mv < 10800 || meter_mv > 13200) status = "RANGE";
            else if (!strcmp(op, "OVERRIDE")) status = can_override ? enable_override(source_epoch) : "BLOCKED";
            else if (!raw_mv) status = "RANGE";
            else status = apply(raw_mv, meter_mv, &capture);
        }
    }
    /* A separate line keeps the original beta5+4 reply readable by older guides. */
    int used = 0;
    if (capture.average_mv) {
        used = snprintf(reply, RAIL_LINE_SIZE, "TPRGBW-ADC %.8s %s %d %d %d %d %d\n",
                        id, op, capture.low_mv, capture.average_mv, capture.high_mv,
                        capture.code, capture.check_pin_mv);
        if (used < 0 || used >= RAIL_LINE_SIZE) return false;
    }
    const board_rail_t final = board_read_rail();
    const char *guard = override_uncertain ? "UNKNOWN" : final.voltage_override ? "ACTIVE" :
                        (!strcmp(op, "READ") && can_override ? "READY" : "NORMAL");
    const int written = snprintf(reply + used, RAIL_LINE_SIZE - used,
        "TPRGBW-GUARD %.8s %s %s\nTPRGBW-CAL %.8s %s %s %d %lu", id, op, guard,
        id, op, status, raw_mv, (unsigned long)final.gain_ppm);
    return written >= 0 && written < RAIL_LINE_SIZE - used;
}

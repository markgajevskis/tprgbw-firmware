#include "led_load.h"
#include "aux_psu.h"
#include "board.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "power_policy.h"
#include "sdkconfig.h"
#include "usb_settings.h"
#include <stdio.h>
#include <string.h>

/* One atomic record. 4-bit format, 12-bit measured input and 16-bit AUX
 * rating, both in mA. Never import a reading from the old manual workflow. */
#define LOAD_KEY "led_load_v2"
#define FORMAT 0xB0000000u
/* Separate from the two currents, including on an uncalibrated lamp.
 * Only this exact value opts out. Missing or unreadable settings limit AUX. */
#define LIMIT_KEY "aux_limit_v1"
#define LIMIT_OFF 0x41555821u
#define SESSION_US 120000000
static uint32_t record;
static bool uncertain, limit_uncertain;
static char token[8];
static int64_t expires;
static bool completed;

static uint32_t measured(uint32_t word) { return (word >> 16) & 0xFFF; }
static uint32_t rating(uint32_t word) { return word & 0xFFFF; }

static uint32_t led_mw(uint32_t ma)
{
    return power_full_load_mw(ma, CONFIG_TPRGBW_BOARD_RESERVE_MW, CONFIG_TPRGBW_WHITE_MW);
}

static bool valid_rating(uint32_t ma)
{
    return ma >= 250 && ma <= POWER_AUX_MAX_MW / 12;
}

static bool blocked(void)
{
#ifndef CONFIG_TPRGBW_LAB_CALIBRATION
    return true;
#else
    const board_rail_t sample = board_read_rail();
    return sample.voltage_override || !rail_gain_valid(sample.gain_ppm);
#endif
}

static void publish(uint32_t word, bool error)
{
    record = error ? 0 : word;
    uncertain = error;
    uint32_t full = 0;
#ifdef CONFIG_TPRGBW_LAB_CALIBRATION
    full = led_mw(measured(record));
#endif
    /* UINT32_MAX leaves the original AUX setting (including zero) in force. */
    uint32_t aux = !word ? UINT32_MAX : 12 * rating(word);
    if (error || !CONFIG_TPRGBW_AUX_POWER_MW) aux = 0;
    board_set_power_profile(full, aux);
    if (error) ESP_LOGE("led_load", "Unconfirmed power settings. AUX LEDs inhibited.");
    else if (word) ESP_LOGI("led_load", "12 V input=%lumA, AUX rating=%lumA",
                            (unsigned long)measured(word), (unsigned long)rating(word));
}

void led_load_init(void)
{
    expires = 0;
    completed = false;
    uint32_t word = 0, mode = 0;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("lamp_settings", NVS_READONLY, &nvs);
    esp_err_t mode_err = err;
    if (err == ESP_OK) {
        err = nvs_get_u32(nvs, LOAD_KEY, &word);
        mode_err = nvs_get_u32(nvs, LIMIT_KEY, &mode);
        nvs_close(nvs);
    }
    limit_uncertain = mode_err != ESP_ERR_NVS_NOT_FOUND &&
        (mode_err != ESP_OK || (mode != 0 && mode != LIMIT_OFF));
    board_set_aux_limit_off(mode_err == ESP_OK && mode == LIMIT_OFF);
    if (limit_uncertain) ESP_LOGE("led_load", "Unconfirmed AUX limiter setting. Limiting enabled.");
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        publish(0, false);
        return;
    }
    bool valid = (word & 0xF0000000u) == FORMAT && valid_rating(rating(word)) &&
                 (!measured(word) || led_mw(measured(word)));
    publish(word, err != ESP_OK || !valid);
}

static const char *limit_status(void)
{
#ifdef CONFIG_TPRGBW_DISABLE_LED_LIMITS
    return "DEBUG";
#else
    if (limit_uncertain) return "UNCONFIRMED";
    const board_rail_t sample = board_read_rail();
    if (!sample.aux_limit_off) return "ON";
#ifdef CONFIG_TPRGBW_DISABLE_VOLTAGE_CHECK
    return "HELD";
#else
    return sample.voltage_override || !rail_gain_valid(sample.gain_ppm) ? "HELD" : "OFF";
#endif
#endif
}

static const char *set_limit(bool off)
{
    if (off && (uncertain || limit_uncertain)) return "STORAGE";
    if (off && blocked()) return "BLOCKED";
    const char *error = usb_begin_change();
    if (error) return error;
    const board_rail_t sample = board_read_rail();
    if (!sample.lights_off) error = "LIGHTS";
    else if (limit_uncertain || sample.aux_limit_off != off) {
        limit_uncertain = !usb_store_setting(LIMIT_KEY, off ? LIMIT_OFF : 0);
        /* A failed readback may follow a durable write. Try to undo a
         * failed opt-out and always limit the running lamp on failure. */
        if (limit_uncertain && off) usb_store_setting(LIMIT_KEY, 0);
        board_set_aux_limit_off(off && !limit_uncertain);
        if (limit_uncertain) error = "STORAGE";
    }
    board_end_maintenance();
    return error ? error : "OK";
}

static const char *change(uint32_t ma, uint32_t aux)
{
    if (!valid_rating(aux) || (ma && !led_mw(ma))) return "RANGE";
    const char *error = usb_begin_change();
    if (error) return error;
    const uint32_t word = FORMAT | (ma << 16) | aux;
    if (!board_read_rail().lights_off) error = "LIGHTS";
    else if (ma && ma != measured(record) && blocked()) error = "BLOCKED";
    else if (uncertain || record != word) {
        if (usb_store_setting(LOAD_KEY, word)) publish(word, false);
        else {
            /* The commit could have succeeded before readback failed. Do
             * not keep driving a possibly smaller adapter with the old limit. */
            publish(0, true);
            error = "STORAGE";
        }
    }
    board_end_maintenance();
    return error ? error : "OK";
}

static bool number(const char **cursor, uint32_t *value)
{
    const char *p = *cursor;
    if (*p++ != ' ' || *p == '0') return false;
    size_t n = strspn(p, "0123456789");
    if (!n || n > 5) return false;
    *value = 0;
    while (n--) *value = *value * 10 + *p++ - '0';
    *cursor = p;
    return true;
}

/* The USB task owns this session. A new READ, cancellation or reboot loses
 * the test result. Only the board task can report a completed run. */
bool led_load_command(const char *line, char reply[RAIL_LINE_SIZE])
{
    const char prefix[] = "TPRGBW-POWER ";
    if (strncmp(line, prefix, sizeof(prefix) - 1)) return false;
    const char *id = line + sizeof(prefix) - 1;
    if (strspn(id, "0123456789") != 8 || id[8] != ' ') return false;
    const char *op = id + 9;
    const bool off = !strcmp(op, "LIMIT OFF");
    uint32_t ma = 0, aux = 0;
    unsigned remaining = 0;
    if (off || !strcmp(op, "LIMIT ON")) {
        op = "LIMIT";
    } else if (!strncmp(op, "SAVE ", 5) || !strncmp(op, "AUX ", 4)) {
        const char *p = strchr(op, ' ');
        if (*op == 'S' && !number(&p, &ma)) return false;
        if (!number(&p, &aux) || *p) return false;
        op = ma ? "SAVE" : "AUX";
    } else if (strcmp(op, "READ") && strcmp(op, "START") && strcmp(op, "POLL") &&
               strcmp(op, "CANCEL") && strcmp(op, "RESET")) return false;

    const int64_t now = esp_timer_get_time();
    const char *result = "OK";
    if (!strcmp(op, "READ")) {
        board_load_cancel();
        completed = false;
        memcpy(token, id, sizeof(token));
        expires = now + SESSION_US;
        if (uncertain) result = "STORAGE";
    } else if (memcmp(token, id, sizeof(token)) || now >= expires) {
        result = "EXPIRED";
    } else if (!strcmp(op, "CANCEL")) {
        board_load_cancel();
        completed = false;
    } else if (!strcmp(op, "START")) {
        completed = false;
        result = uncertain ? "STORAGE" : board_load_start();
        if (!strcmp(result, "RUN")) {
            expires = now + SESSION_US;
            remaining = BOARD_LOAD_TEST_MS;
        }
    } else if (!strcmp(op, "POLL")) {
        result = board_load_poll(&remaining);
        completed = !strcmp(result, "DONE");
        if (completed) {
            expires = now + SESSION_US;
            board_load_cancel();
        }
    } else {
        if (!strcmp(op, "LIMIT")) result = set_limit(off);
        else if (ma && !completed) result = "RETEST";
        else if (ma && blocked()) result = "BLOCKED";
        else if (!strcmp(op, "RESET")) result = record ? change(0, rating(record)) : "RETEST";
        else result = change(ma ? ma : measured(record), aux);
        if (!strcmp(result, "OK") || uncertain) {
            board_load_cancel();
            completed = false;
            expires = 0;
        }
    }
    const char *state = uncertain ? "UNKNOWN" : blocked() ? "BLOCKED" :
                        measured(record) ? "ACTIVE" : "DEFAULT";
    const uint32_t aux_ma = uncertain ? 0 : record ? rating(record) : aux_psu_power_mw() / 12;
    snprintf(reply, RAIL_LINE_SIZE, "TPRGBW-POWER %.8s %s %s %s %lu %lu %u %u %s", id, op, result, state,
             (unsigned long)measured(record), (unsigned long)aux_ma, (unsigned)board_read_rail().rail_mv, remaining,
             limit_status());
    return true;
}

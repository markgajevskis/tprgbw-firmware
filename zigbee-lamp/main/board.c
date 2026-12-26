#include "board.h"
#include "light_math.h"
#include "power_policy.h"
#include "rail_adc.h"
#include "aux_psu.h"
#include "sdkconfig.h"
#include <string.h>
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "board";
#ifdef CONFIG_TPRGBW_DISABLE_VOLTAGE_CHECK
static const bool bypass_voltage_check = true;
#else
static const bool bypass_voltage_check = false;
#endif
#ifdef CONFIG_TPRGBW_DISABLE_LED_LIMITS
static const bool bypass_limits = true;
#else
static const bool bypass_limits = false;
#endif
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static uint16_t s_pwm[4];
static const uint32_t board_channel_mw[4] = {CONFIG_TPRGBW_RED_MW, CONFIG_TPRGBW_GREEN_MW,
    CONFIG_TPRGBW_BLUE_MW, CONFIG_TPRGBW_WHITE_MW};
static uint32_t s_full_led_mw, s_aux_limit_mw = UINT32_MAX;
static bool s_identify, s_pd_ready, s_pd_fault, s_aux_good;
static bool s_maintenance, s_maintenance_ready;
static bool s_ota_transfer, s_ota_trial;
static board_zb_state_t s_network;
static board_pair_event_t s_pair_event;
static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_temp_cal;
static bool s_probe;
static board_rail_t s_rail; /* Zero gain inhibits output until NVS has been checked. */
static int64_t s_pd_updated;
static uint32_t s_pd_voltage_mv, s_pd_power_mw;
static int16_t s_temperature = INT16_MIN;
static board_pd_event_t s_pd_event;
static int64_t s_pd_event_at;

/* The board task owns the test deadline and the PWM hardware. The USB task
 * can start or cancel the test, but can never extend the eight seconds. */
#define LOAD_TEST_US (BOARD_LOAD_TEST_MS * 1000)
#define LOAD_LINK_US 1200000
static struct {
    bool ready, running;
    const char *result;
    int64_t started, last_poll;
} s_test;

static bool test_busy(void)
{
    return s_maintenance || s_probe || s_ota_trial || s_ota_transfer || s_identify;
}

const char *board_load_start(void)
{
#ifndef CONFIG_TPRGBW_LAB_CALIBRATION
    return "BLOCKED";
#else
    portENTER_CRITICAL(&s_lock);
    const int64_t now = esp_timer_get_time();
    const char *status = "RUN";
    s_test.result = NULL;
    if (s_test.running || test_busy()) status = "BUSY";
    else if (s_rail.voltage_override || !rail_gain_valid(s_rail.gain_ppm)) status = "BLOCKED";
    else if (!s_rail.lights_off || s_pwm[0] || s_pwm[1] || s_pwm[2] || s_pwm[3]) status = "LIGHTS";
    else if (!s_test.ready || !s_aux_good || now - s_rail.time_us >= 100000 ||
             !gpio_get_level(BOARD_MUX_ST)) status = "VOLTAGE";
    else {
        s_test.running = true;
        s_test.started = s_test.last_poll = now;
    }
    portEXIT_CRITICAL(&s_lock);
    return status;
#endif
}

const char *board_load_poll(unsigned *remaining_ms)
{
    portENTER_CRITICAL(&s_lock);
    const int64_t now = esp_timer_get_time();
    if (now - s_test.last_poll >= LOAD_LINK_US) {
        s_test.running = false;
        s_test.result = NULL;
    }
    if (s_test.running) s_test.last_poll = now;
    const int64_t left = s_test.started + LOAD_TEST_US - now;
    *remaining_ms = s_test.running && left > 0 ? (left + 999) / 1000 : 0;
    const char *status = s_test.running ? "RUN" : s_test.result ? s_test.result : "STOPPED";
    portEXIT_CRITICAL(&s_lock);
    return status;
}

void board_load_cancel(void)
{
    portENTER_CRITICAL(&s_lock);
    s_test.running = false;
    s_test.result = NULL;
    portEXIT_CRITICAL(&s_lock);
}

/* Called under s_lock once per ADC sample. A trip ends the run permanently. */
static bool test_tick(int64_t now, bool ready, bool previously_on, bool latched)
{
    s_test.ready = ready && s_aux_good && s_rail.lights_off && !test_busy();
    if (!s_test.running) return false;
    if (now - s_test.last_poll >= LOAD_LINK_US) s_test.result = "STOPPED";
    else if (!ready || !s_aux_good) s_test.result = "VOLTAGE";
    else if (!s_test.ready) s_test.result = "BUSY";
    else if (previously_on && !latched) s_test.result = "DUTY";
    else if (now - s_test.started >= LOAD_TEST_US) s_test.result = previously_on ? "DONE" : "STOPPED";
    else return true;
    s_test.running = false;
    return false;
}

void board_pd_notify(board_pd_event_t event)
{
    portENTER_CRITICAL(&s_lock);
    const bool changed = s_pd_event != event;
    if (changed) {
        s_pd_event = event;
        s_pd_event_at = esp_timer_get_time();
    }
    portEXIT_CRITICAL(&s_lock);
    if (changed) {
        const char *result = event == BOARD_PD_SUCCESS ? "SUCCESS (three short flashes)" :
            event == BOARD_PD_FAILURE ? "FAILURE (two long flashes)" :
            event == BOARD_PD_NEGOTIATING ? "NEGOTIATING (fast blinking)" : "USB absent";
        ESP_LOGI(TAG, "STAT PD event: %s", result);
    }
}

int16_t board_temperature_centi_c(void)
{
    portENTER_CRITICAL(&s_lock);
    int16_t value = s_temperature;
    portEXIT_CRITICAL(&s_lock);
    return value;
}

board_rail_t board_read_rail(void)
{
    portENTER_CRITICAL(&s_lock);
    board_rail_t sample = s_rail;
    portEXIT_CRITICAL(&s_lock);
    return sample;
}

void board_set_rail_probe(bool enabled)
{
    portENTER_CRITICAL(&s_lock);
    s_probe = enabled;
    portEXIT_CRITICAL(&s_lock);
}

void board_set_rail_gain(uint32_t ppm)
{
    portENTER_CRITICAL(&s_lock);
    s_rail.gain_ppm = ppm;
    s_aux_good = false;
    portEXIT_CRITICAL(&s_lock);
}

bool board_override_ready(uint32_t source_epoch)
{
    /* Confirm the same uninterrupted AUX selection that was seen on READ.
     * The mux pin alone cannot distinguish AUX from an invalid input. */
    portENTER_CRITICAL(&s_lock);
    const bool ready = !bypass_voltage_check && !bypass_limits && s_maintenance_ready &&
        s_rail.aux && s_rail.source_epoch == source_epoch && s_rail.time_us &&
        esp_timer_get_time() - s_rail.time_us < 100000 && gpio_get_level(BOARD_MUX_ST) &&
        s_rail.lights_off && !(s_pwm[0] || s_pwm[1] || s_pwm[2] || s_pwm[3]) &&
        rail_gain_valid(s_rail.gain_ppm);
    portEXIT_CRITICAL(&s_lock);
    return ready;
}

void board_set_voltage_override(bool enabled)
{
    portENTER_CRITICAL(&s_lock);
    s_rail.voltage_override = enabled;
    s_aux_good = false;
    portEXIT_CRITICAL(&s_lock);
}

bool board_aux_power_good(void)
{
    portENTER_CRITICAL(&s_lock);
    bool good = s_aux_good && !s_test.running && esp_timer_get_time() - s_rail.time_us < 100000;
    portEXIT_CRITICAL(&s_lock);
    return good && gpio_get_level(BOARD_MUX_ST) != 0;
}

bool board_try_begin_maintenance(void)
{
    portENTER_CRITICAL(&s_lock);
    const bool available = !s_maintenance && !s_test.running;
    if (available) {
        s_maintenance = true;
        s_maintenance_ready = false;
    }
    portEXIT_CRITICAL(&s_lock);
    return available;
}

bool board_maintenance_ready(void)
{
    portENTER_CRITICAL(&s_lock);
    bool ready = s_maintenance_ready;
    portEXIT_CRITICAL(&s_lock);
    return ready;
}

void board_end_maintenance(void)
{
    portENTER_CRITICAL(&s_lock);
    s_maintenance = s_maintenance_ready = false;
    portEXIT_CRITICAL(&s_lock);
}

void board_set_light(const uint16_t pwm[4], bool identify)
{
    portENTER_CRITICAL(&s_lock);
    s_test.running = false;
    memcpy(s_pwm, pwm, sizeof(s_pwm));
    s_identify = identify;
    portEXIT_CRITICAL(&s_lock);
}

void board_set_power_profile(uint32_t led_mw, uint32_t aux_mw)
{
    portENTER_CRITICAL(&s_lock);
    s_full_led_mw = led_mw;
    s_aux_limit_mw = aux_mw;
    portEXIT_CRITICAL(&s_lock);
}

void board_set_aux_limit_off(bool off)
{
    portENTER_CRITICAL(&s_lock);
    s_rail.aux_limit_off = off;
    portEXIT_CRITICAL(&s_lock);
}

void board_set_network(board_zb_state_t state)
{
    portENTER_CRITICAL(&s_lock);
    s_network = state;
    portEXIT_CRITICAL(&s_lock);
}

void board_set_ota_transfer(bool active)
{
    portENTER_CRITICAL(&s_lock);
    s_ota_transfer = active;
    if (active) s_test.running = false;
    portEXIT_CRITICAL(&s_lock);
}

void board_set_ota_trial(bool pending)
{
    portENTER_CRITICAL(&s_lock);
    s_ota_trial = pending;
    if (pending) s_test.running = false;
    portEXIT_CRITICAL(&s_lock);
}

bool board_online(void)
{
    portENTER_CRITICAL(&s_lock);
    bool online = s_network == BOARD_ZB_JOINED && s_rail.time_us &&
                  esp_timer_get_time() - s_rail.time_us < 500000;
    portEXIT_CRITICAL(&s_lock);
    return online;
}

void board_set_pd(bool ready, bool fault, uint32_t voltage_mv, uint32_t power_mw)
{
    portENTER_CRITICAL(&s_lock);
    s_pd_ready = ready;
    s_pd_fault = fault;
    s_pd_voltage_mv = voltage_mv;
    s_pd_power_mw = power_mw;
    s_pd_updated = esp_timer_get_time();
    portEXIT_CRITICAL(&s_lock);
}

board_pair_event_t board_take_pair_event(void)
{
    portENTER_CRITICAL(&s_lock);
    board_pair_event_t event = s_pair_event;
    s_pair_event = BOARD_PAIR_NONE;
    portEXIT_CRITICAL(&s_lock);
    return event;
}

static bool poll_pair_button(int64_t now)
{
    static bool raw_last, pressed, long_sent;
    static int64_t edge, press_start;
    const bool raw = gpio_get_level(BOARD_PAIR) == 0;
    board_pair_event_t event = BOARD_PAIR_NONE;

    if (raw != raw_last) {
        raw_last = raw;
        edge = now;
    }
    if (raw != pressed && now - edge >= 40000) {
        pressed = raw;
        if (pressed) {
            press_start = edge;
            long_sent = false;
        } else if (!long_sent) {
            event = BOARD_PAIR_JOIN;
        }
    }
    if (pressed && raw && !long_sent && now - press_start >= 5000000) {
        long_sent = true;
        event = BOARD_PAIR_RESET;
    }
    if (event != BOARD_PAIR_NONE) {
        portENTER_CRITICAL(&s_lock);
        /* A later tap must not overwrite an unconsumed long press. */
        if (s_pair_event != BOARD_PAIR_RESET) s_pair_event = event;
        portEXIT_CRITICAL(&s_lock);
    }
    return pressed && long_sent;
}

static void sample_temperature(void)
{
    int total_mv = 0, total_code = 0;
    bool valid = s_temp_cal != NULL;
    for (int i = 0; valid && i < 16; ++i) {
        int raw_temp, temp_mv;
        valid = adc_oneshot_read(s_adc, ADC_CHANNEL_1, &raw_temp) == ESP_OK &&
            adc_cali_raw_to_voltage(s_temp_cal, raw_temp, &temp_mv) == ESP_OK;
        if (valid) {
            total_mv += temp_mv;
            total_code += raw_temp;
        }
    }
    int temp_mv = (total_mv + 8) / 16;
    /* TC1047A: 500 mV at 0 C, 10 mV/C, specified -40..125 C. */
    int centi_c = (temp_mv - 500) * 10 + CONFIG_TPRGBW_TEMP_OFFSET_CENTI_C;
    valid = valid && temp_mv >= 100 && temp_mv <= 1750 && centi_c >= -4000 && centi_c <= 12500;
    portENTER_CRITICAL(&s_lock);
    s_temperature = valid ? centi_c : INT16_MIN;
    s_rail.temp_adc = valid ? (total_code + 8) / 16 : 0;
    portEXIT_CRITICAL(&s_lock);
}

static void apply_pwm(const uint16_t pwm[4], bool maintenance)
{
    static uint16_t last_pwm[4];
    for (int i = 0; i < 4; ++i) {
        if (pwm[i] != last_pwm[i]) {
            ESP_ERROR_CHECK(ledc_set_duty(LEDC_LOW_SPEED_MODE, i, pwm[i]));
            ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE, i));
            last_pwm[i] = pwm[i];
        }
    }
    if (maintenance) {
        /* Confirm that all four channels have latched zero before a PD write. */
        bool off = true;
        for (int i = 0; i < 4; ++i)
            off &= ledc_get_duty(LEDC_LOW_SPEED_MODE, i) == 0;
        portENTER_CRITICAL(&s_lock);
        s_maintenance_ready = s_maintenance && off;
        portEXIT_CRITICAL(&s_lock);
    }
}

static void update_indicators(int64_t now, board_zb_state_t network, bool updating, bool allowed,
                              bool override, bool usb_fault, board_pd_event_t pd_event,
                              int64_t pd_event_age, bool identify)
{
    const int phase_ms = (now / 1000) % 2000;
    bool conn = network == BOARD_ZB_JOINED;
    /* Two brief gaps in steady CONN. Keep joining and power warnings distinct. */
    if (conn && updating)
        conn = !(phase_ms < 100 || (phase_ms >= 240 && phase_ms < 340));
    if (network == BOARD_ZB_JOINING) conn = (phase_ms % 500) < 250;
    bool stat = allowed ? phase_ms < 80 : (phase_ms % 500) < 250;
    if (usb_fault) stat = (phase_ms < 100 || (phase_ms >= 200 && phase_ms < 300));
    /* USB result is visible even when AUX supplies the lamp. */
    if (pd_event != BOARD_PD_NONE && pd_event_age < 10000000) {
        int t = (pd_event_age / 1000) % 2000;
        if (pd_event == BOARD_PD_NEGOTIATING) stat = (t % 200) < 100;
        if (pd_event == BOARD_PD_SUCCESS) stat = t < 100 || (t >= 200 && t < 300) || (t >= 400 && t < 500);
        if (pd_event == BOARD_PD_FAILURE) stat = t < 300 || (t >= 600 && t < 900);
    }
    /* Preserve fault and inhibition patterns when power is unavailable. */
    if (override && allowed) stat = phase_ms < 800 && phase_ms % 200 < 80;
    if (identify) stat = conn = (phase_ms % 200) < 100;
    ESP_ERROR_CHECK(gpio_set_level(BOARD_STAT, stat));
    ESP_ERROR_CHECK(gpio_set_level(BOARD_CONN, conn));
}

typedef struct {
    bool latched;
    int64_t last_trip;
} output_guard_t;

/* A marginal supply can recover as soon as PWM stops. Remember the loss
 * on that input even if the mux switches away before the ADC samples it. */
static void record_trip(output_guard_t *guard, int64_t now)
{
    guard->latched = guard->last_trip && now - guard->last_trip < 10000000;
    guard->last_trip = now;
}

static void board_task(void *arg)
{
    (void)arg;
    uint16_t last_logged_request[4] = {0};
    bool cap_last = false, previous_aux_off = false;
    uint32_t last_logged_budget = 0;
    bool allowed_last = false;
    int64_t last_log = 0;
    power_stability_t rail = {0}, aux_check = {0}, lab = {0};
    output_guard_t aux_guard = {0}, usb_guard = {0};
    bool was_lit = false, testing = false;
    uint32_t previous_gain = 0;
    bool previous_override = false;
    int64_t last_temp = 0;
    for (;;) {
        const int64_t now = esp_timer_get_time();
        const bool pair_held = poll_pair_button(now);
        uint16_t pwm[4];
        portENTER_CRITICAL(&s_lock);
        memcpy(pwm, s_pwm, sizeof(pwm));
        const bool identify = s_identify;
        const bool maintenance = s_maintenance;
        const bool probe = s_probe;
        const uint32_t gain = s_rail.gain_ppm;
        const bool override = s_rail.voltage_override;
        const bool aux_off = s_rail.aux_limit_off;
        const uint32_t measured_mw = s_full_led_mw, aux_limit = s_aux_limit_mw;
        const bool pd_ready = s_pd_ready && !s_pd_fault && now - s_pd_updated < 500000;
        const bool pd_fault = s_pd_fault;
        const uint32_t pd_mv = s_pd_voltage_mv, pd_mw = s_pd_power_mw;
        const board_zb_state_t network = s_network;
        const bool updating = s_ota_transfer || s_ota_trial;
        const board_pd_event_t pd_event = s_pd_event;
        const int64_t pd_event_age = now - s_pd_event_at;
        portEXIT_CRITICAL(&s_lock);

        const bool lights_off = !(pwm[0] || pwm[1] || pwm[2] || pwm[3]);
        const rail_adc_reading_t adc = rail_adc_read(probe && lights_off);
        const int raw_mv = adc.pin_mv * RAIL_DIVIDER_RATIO;
        const int rail_mv = rail_correct_mv(raw_mv, gain);
        const bool aux = gpio_get_level(BOARD_MUX_ST) != 0;
        const bool override_changed = override != previous_override;
        if (override_changed) {
            if (override) ESP_LOGW(TAG, "Saved voltage override for AUX and USB PD LEDs. Power limits remain active.");
            else ESP_LOGI(TAG, "Voltage checks restored for AUX and USB PD");
            previous_override = override;
        }
        const bool policy_changed = gain != previous_gain || override_changed;
        if (policy_changed) {
            rail = aux_check = lab = (power_stability_t){0};
            previous_gain = gain;
        }
        /* The override skips only the ADC window. USB still needs a fresh,
         * fault-free 9–12 V contract. Invalid settings keep outputs off. */
        const bool valid = light_power_allowed(rail_mv, aux, pd_ready, pd_mv,
                                               bypass_voltage_check || (override && rail_gain_valid(gain)));
        const uint32_t nominal_mv = aux ? 12000 : pd_mv;
        /* Apply the pause only to the input that was driving the LEDs.
         * A healthy alternative still qualifies in the normal 200 ms. */
        output_guard_t *previous = rail.aux ? &aux_guard : &usb_guard;
        const output_guard_t *selected = aux ? &aux_guard : &usb_guard;
        const bool voltage_trip = !valid && (aux || (pd_ready && pd_mv >= 9000 && pd_mv <= 12000));
        const bool tripped = was_lit && !lights_off && !policy_changed &&
                             (aux != rail.aux || voltage_trip);
        if (lights_off || policy_changed) {
            aux_guard = usb_guard = (output_guard_t){0};
        } else if (tripped) {
            record_trip(previous, now);
        }
        const bool inhibited = selected->latched ||
                               (selected->last_trip && now - selected->last_trip < 2000000);
        const bool stable = power_source_stable(&rail, now, aux, valid ? nominal_mv : 0);
        /* Neither the gain nor an override may authorize PD maintenance. */
        const bool raw_aux = aux && light_power_allowed(raw_mv, true, false, 0, false);
        const bool raw_stable = power_source_stable(&aux_check, now, aux, raw_aux ? 12000 : 0);
        const bool at_12v = rail_mv >= 11700 && rail_mv <= 12300;
        const bool lab_stable = power_source_stable(&lab, now, aux, aux && at_12v ? 12000 : 0);
        bool latched = true;
        if (testing) {
            for (int i = 0; i < 4; ++i)
                latched &= ledc_get_duty(LEDC_LOW_SPEED_MODE, i) == BOARD_PWM_MAX;
        }
        portENTER_CRITICAL(&s_lock);
        s_aux_good = aux && !bypass_voltage_check && !override && !s_rail.voltage_override &&
                     stable && raw_stable && !inhibited && gain == s_rail.gain_ppm;
        if (s_rail.aux != aux || now - s_rail.time_us >= 100000) ++s_rail.source_epoch;
        s_rail.time_us = now;
        s_rail.rail_adc = adc.pin_mv ? adc.code : 0;
        s_rail.rail_mv = rail_mv > 0 && rail_mv <= UINT16_MAX ? rail_mv : 0;
        s_rail.uncorrected_mv = adc.mean_pin_mv * RAIL_DIVIDER_RATIO;
        s_rail.adc_code = adc.mean_code;
        s_rail.check_pin_mv = adc.check_pin_mv;
        s_rail.aux = aux;
        s_rail.lights_off = lights_off;
        const bool was_testing = testing;
        testing = test_tick(now, lab_stable, was_testing, latched);
        if (testing) s_rail.lights_off = false;
        portEXIT_CRITICAL(&s_lock);

        /* A lower AUX rating still applies if voltage checks are suspended.
         * Only a settled 12 V / 3 A contract qualifies for full PD output. */
        const uint32_t source_mw = !aux ? pd_mw :
            aux_limit == UINT32_MAX ? aux_psu_power_mw() : aux_limit;
        const bool calibrated = measured_mw && !override && !bypass_voltage_check &&
            !bypass_limits && rail_gain_valid(gain) && rail_mv <= 12300;
        const bool full_pd = calibrated && !aux && pd_ready && pd_mv == 12000 && pd_mw == POWER_LAB_MW;
        const uint32_t cap_mw = calibrated && (aux || full_pd) ?
            POWER_LAB_MW - CONFIG_TPRGBW_BOARD_RESERVE_MW : CONFIG_TPRGBW_LED_CAP_MW;
        const uint32_t budget_mw = power_led_budget(source_mw, cap_mw,
            CONFIG_TPRGBW_BOARD_RESERVE_MW, aux || full_pd ? 100 : CONFIG_TPRGBW_PD_UTILIZATION_PERCENT);
        /* Re-evaluate the selected input on every tick. Never carry the AUX
         * preference into PD, or combine it with the voltage override. */
        const bool aux_bypass = aux_off && !override && !bypass_voltage_check && rail_gain_valid(gain);
        const bool unlimited = bypass_limits || (aux && aux_bypass && budget_mw > 0);
        const uint32_t pwm_budget = testing ? UINT32_MAX : power_pwm_budget(source_mw, budget_mw, unlimited);
        const bool allowed = testing || (!was_testing && stable && pwm_budget > 0 && !maintenance && !inhibited);
        const uint32_t full_mw = calibrated ? measured_mw : CONFIG_TPRGBW_COMBINED_FULL_MW;
        /* Test output never enters the persistent Zigbee or wired light state. */
        if (testing) {
            for (int i = 0; i < 4; ++i) pwm[i] = BOARD_PWM_MAX;
        }
        uint16_t requested_pwm[4];
        memcpy(requested_pwm, pwm, sizeof(requested_pwm));
        /* Reuse the limiter's normalization/estimation without a power cap.
         * This is the demand before shared scaling, not measured consumption. */
        const uint32_t requested_mw = power_limit_pwm(requested_pwm, board_channel_mw, full_mw, UINT32_MAX);
        const bool cap_active = allowed && requested_mw > pwm_budget;
        const unsigned scale_permille = !allowed ? 0 : cap_active ?
            (uint64_t)pwm_budget * 1000 / requested_mw : 1000;
        if (!allowed) memset(pwm, 0, sizeof(pwm));
        uint32_t estimated_mw = power_limit_pwm(pwm, board_channel_mw, full_mw, allowed ? pwm_budget : 0);
        apply_pwm(pwm, maintenance);
        was_lit = pwm[0] || pwm[1] || pwm[2] || pwm[3];
        if (tripped)
            ESP_LOGW(TAG, "%s under load on %s. %s",
                     previous == selected ? "Rail out of range" : "Source changed",
                     previous == &aux_guard ? "AUX" : "USB",
                     previous->latched ? "Turn both lights off before retrying this input." :
                                         "Waiting 2 s before reusing this input.");
        update_indicators(now, network, updating, allowed, override, pd_fault && !aux, pd_event,
                          pd_event_age, identify || pair_held);
        if (now - last_temp >= 1000000) {
            sample_temperature();
            last_temp = now;
        }
        const bool demand_changed = memcmp(requested_pwm, last_logged_request, sizeof(requested_pwm)) != 0 ||
                                    budget_mw != last_logged_budget;
        if (override_changed || aux_off != previous_aux_off || allowed != allowed_last ||
            cap_active != cap_last || now - last_log >= 10000000 ||
            (demand_changed && now - last_log >= 500000)) {
            ESP_LOGI(TAG, "rail=%dmV%s raw_rail=%dmV gain_ppm=%lu gpio0=%dmV adc_code=%d mux=%s PD=%s outputs=%s", rail_mv,
                     bypass_voltage_check ? " (voltage check disabled)" : override ? " (saved voltage override)" : "",
                     raw_mv, (unsigned long)gain, adc.pin_mv, adc.code,
                     aux ? "AUX/HiZ" : "USB", pd_ready ? "ready" : "unavailable",
                     allowed ? "enabled" : "inhibited");
            ESP_LOGI(TAG, "LED cap=%s budget=%lumW requested=%lumW estimate=%lumW scale=%u.%u%% aux_limit=%s temperature=%d centi-C (invalid=-32768)",
                testing ? "TEST" : unlimited ? "BYPASSED" : (cap_active ? "ON" : "OFF"),
                (unsigned long)(allowed && !testing ? budget_mw : 0),
                (unsigned long)requested_mw, (unsigned long)estimated_mw,
                scale_permille / 10, scale_permille % 10,
                bypass_limits ? "DEBUG" : aux_bypass ? "OFF" : aux_off ? "HELD" : "ON",
                board_temperature_centi_c());
            ESP_LOGI(TAG, "PWM requested=%u/%u/%u/%u applied=%u/%u/%u/%u",
                requested_pwm[0], requested_pwm[1], requested_pwm[2], requested_pwm[3],
                pwm[0], pwm[1], pwm[2], pwm[3]);
            ESP_LOGD(TAG, "LEDC duty=%lu/%lu/%lu/%lu pad=%d/%d/%d/%d",
                     (unsigned long)ledc_get_duty(LEDC_LOW_SPEED_MODE, 0),
                     (unsigned long)ledc_get_duty(LEDC_LOW_SPEED_MODE, 1),
                     (unsigned long)ledc_get_duty(LEDC_LOW_SPEED_MODE, 2),
                     (unsigned long)ledc_get_duty(LEDC_LOW_SPEED_MODE, 3),
                     gpio_get_level(BOARD_PWM_R), gpio_get_level(BOARD_PWM_G),
                     gpio_get_level(BOARD_PWM_B), gpio_get_level(BOARD_PWM_W));
            allowed_last = allowed;
            previous_aux_off = aux_off;
            cap_last = cap_active;
            last_logged_budget = budget_mw;
            memcpy(last_logged_request, requested_pwm, sizeof(requested_pwm));
            last_log = now;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void board_init(void)
{
    const int pins[] = {BOARD_PWM_R, BOARD_PWM_G, BOARD_PWM_B, BOARD_PWM_W};
    gpio_config_t outputs = {.pin_bit_mask = (1ULL << BOARD_STAT) | (1ULL << BOARD_CONN),
        .mode = GPIO_MODE_OUTPUT};
    ESP_ERROR_CHECK(gpio_config(&outputs));
    /* Configure pad pulls/mux/sleep state before LEDC takes ownership. An input
     * configuration avoids reserving the output for the GPIO driver in IDF 6.1. */
    gpio_config_t pwm_pads = {.pin_bit_mask = (1ULL << BOARD_PWM_R) | (1ULL << BOARD_PWM_G) |
        (1ULL << BOARD_PWM_B) | (1ULL << BOARD_PWM_W), .mode = GPIO_MODE_INPUT,
        .pull_down_en = GPIO_PULLDOWN_ENABLE};
    ESP_ERROR_CHECK(gpio_config(&pwm_pads));
    for (int i = 0; i < 4; ++i) {
        ESP_ERROR_CHECK(gpio_set_level(pins[i], 0));
        ESP_ERROR_CHECK(gpio_set_direction(pins[i], GPIO_MODE_OUTPUT));
    }
    ESP_ERROR_CHECK(gpio_set_level(BOARD_STAT, 0));
    ESP_ERROR_CHECK(gpio_set_level(BOARD_CONN, 0));
    gpio_config_t inputs = {.pin_bit_mask = (1ULL << BOARD_PAIR) | (1ULL << BOARD_MUX_ST) |
        (1ULL << BOARD_PD_ALERT), .mode = GPIO_MODE_INPUT}; /* External pull-ups. */
    ESP_ERROR_CHECK(gpio_config(&inputs));
    ledc_timer_config_t timer = {.speed_mode = LEDC_LOW_SPEED_MODE, .timer_num = LEDC_TIMER_0,
        .duty_resolution = LEDC_TIMER_12_BIT, .freq_hz = 4000, .clk_cfg = LEDC_AUTO_CLK};
    ESP_ERROR_CHECK(ledc_timer_config(&timer));
    for (int i = 0; i < 4; ++i) {
        ledc_channel_config_t channel = {.gpio_num = pins[i], .speed_mode = LEDC_LOW_SPEED_MODE,
            .channel = i, .timer_sel = LEDC_TIMER_0, .duty = 0};
        ESP_ERROR_CHECK(ledc_channel_config(&channel));
        ESP_ERROR_CHECK(gpio_input_enable(pins[i])); /* Diagnostic pad readback. */
    }
    adc_oneshot_unit_init_cfg_t unit = {.unit_id = ADC_UNIT_1};
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit, &s_adc));
    if (bypass_voltage_check)
        ESP_LOGW(TAG, "PSU voltage checking disabled on AUX and USB PD; divider readings are diagnostic only");
    esp_err_t err = rail_adc_init(s_adc);
    if (err != ESP_OK) ESP_LOGE(TAG, "Rail ADC unavailable: %s", esp_err_to_name(err));
    /* 12 dB covers the TC1047A's 1.75 V upper endpoint. */
    adc_oneshot_chan_cfg_t channel = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    err = adc_oneshot_config_channel(s_adc, ADC_CHANNEL_1, &channel);
    adc_cali_curve_fitting_config_t calibration = {.unit_id = ADC_UNIT_1, .chan = ADC_CHANNEL_1,
        .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    if (err == ESP_OK) err = adc_cali_create_scheme_curve_fitting(&calibration, &s_temp_cal);
    if (err != ESP_OK) ESP_LOGE(TAG, "Temperature ADC unavailable: %s", esp_err_to_name(err));
    if (bypass_limits) ESP_LOGW(TAG, "LED power limiting disabled on AUX and USB PD; budgets are informational");
    ESP_LOGI(TAG, "Configured LED cap=%dmW; full-duty R/G/B/W=%d/%d/%d/%dmW",
        CONFIG_TPRGBW_LED_CAP_MW, CONFIG_TPRGBW_RED_MW, CONFIG_TPRGBW_GREEN_MW,
        CONFIG_TPRGBW_BLUE_MW, CONFIG_TPRGBW_WHITE_MW);
    ESP_LOGI(TAG, "Combined full-duty power bound=%dmW (0=unknown)", CONFIG_TPRGBW_COMBINED_FULL_MW);
    ESP_LOGI(TAG, "AUX supply rating=%dmW; board reserve=%dmW",
        CONFIG_TPRGBW_AUX_POWER_MW, CONFIG_TPRGBW_BOARD_RESERVE_MW);
    ESP_LOGI(TAG, "RGBW PWM=20/21/22/23, PAIR=6, STAT=%d, CONN=%d", BOARD_STAT, BOARD_CONN);
    if (xTaskCreate(board_task, "board", 3072, NULL, 6, NULL) != pdPASS) ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
}

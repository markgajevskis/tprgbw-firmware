/* Exercise the production board loop with virtual GPIO, LEDC, time and ADC. */
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include "board.h"
#include "aux_psu.h"
#include "power_policy.h"
#include "rail_adc.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_adc/adc_cali_scheme.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static void (*loop)(void *);
static jmp_buf done;
static int64_t now = 1000000;
static bool aux = true;
static bool sample_indicators, conn, stat;
static bool test_sag, sag_on_pd, sag_on_mux, test_handover;
static int pin_mv = 534;
static unsigned duty[4], step;
static uint32_t rating = 24000;
static const uint16_t full[4] = {4095,4095,4095,4095}, off[4] = {0};

int64_t esp_timer_get_time(void) { return now; }
uint32_t aux_psu_power_mw(void) { return rating; }
int gpio_get_level(int pin) { return pin == BOARD_MUX_ST ? aux : 1; }
esp_err_t gpio_set_direction(int pin, int mode) { (void)pin; (void)mode; return ESP_OK; }
esp_err_t gpio_config(const gpio_config_t *cfg) { (void)cfg; return ESP_OK; }
esp_err_t gpio_set_level(int pin, int level)
{
    if (pin == BOARD_CONN) conn = level;
    if (pin == BOARD_STAT) stat = level;
    return ESP_OK;
}
esp_err_t gpio_input_enable(int pin) { (void)pin; return ESP_OK; }
esp_err_t ledc_set_duty(int mode, int channel, unsigned value)
{
    assert(mode == LEDC_LOW_SPEED_MODE && value <= 4095);
    duty[channel] = value;
    return ESP_OK;
}
unsigned ledc_get_duty(int mode, int channel) { (void)mode; return duty[channel]; }
esp_err_t ledc_update_duty(int mode, int channel) { (void)mode; (void)channel; return ESP_OK; }
esp_err_t ledc_timer_config(const ledc_timer_config_t *cfg) { (void)cfg; return ESP_OK; }
esp_err_t ledc_channel_config(const ledc_channel_config_t *cfg) { (void)cfg; return ESP_OK; }

esp_err_t rail_adc_init(adc_oneshot_unit_handle_t unit) { (void)unit; return ESP_OK; }
rail_adc_reading_t rail_adc_read(bool probe)
{
    (void)probe;
    return (rail_adc_reading_t){.pin_mv = pin_mv};
}
esp_err_t adc_oneshot_new_unit(const adc_oneshot_unit_init_cfg_t *cfg, adc_oneshot_unit_handle_t *unit)
{
    (void)cfg; *unit = 1; return ESP_OK;
}
esp_err_t adc_oneshot_config_channel(adc_oneshot_unit_handle_t unit, int channel,
                                     const adc_oneshot_chan_cfg_t *cfg)
{
    (void)unit; (void)channel; (void)cfg; return ESP_OK;
}
esp_err_t adc_cali_create_scheme_curve_fitting(const adc_cali_curve_fitting_config_t *cfg,
                                               adc_cali_handle_t *curve)
{
    (void)cfg; (void)curve; return ESP_FAIL;
}
esp_err_t adc_oneshot_read(adc_oneshot_unit_handle_t unit, int channel, int *code)
{
    (void)unit; (void)channel; (void)code; return ESP_FAIL;
}
esp_err_t adc_cali_raw_to_voltage(adc_cali_handle_t curve, int code, int *mv)
{
    (void)curve; (void)code; (void)mv; return ESP_FAIL;
}

int xTaskCreate(void (*task)(void *), const char *name, unsigned stack,
                void *arg, unsigned priority, void *handle)
{
    (void)name; (void)stack; (void)arg; (void)priority; (void)handle;
    loop = task;
    return pdPASS;
}

static void arm(void)
{
    const board_rail_t sample = board_read_rail();
    assert(board_maintenance_ready());
    assert(!board_override_ready(sample.source_epoch + 1));
    assert(board_override_ready(sample.source_epoch));
    board_set_voltage_override(true);
    board_end_maintenance();
    board_set_light(full, false);
}

static void sag_step(bool lit)
{
    static unsigned starts;
    static bool previous;
    assert(!board_read_rail().voltage_override);
    if (lit && !previous) ++starts;
    if (step < 500) {
        /* 12.001 V unloaded, 10.780 V under load. A single low sample
         * must turn the outputs off on the very next 20 ms iteration. */
        assert(!lit || !previous);
        if (step == 10 || step == 111) assert(lit);
        if (sag_on_mux) {
            /* AUX drops out under load. A 5 V USB host keeps the MCU
             * alive until AUX returns one sample later. */
            aux = !lit;
            pin_mv = lit ? 455 : 1091;
        } else {
            pin_mv = lit ? 980 : 1091;
        }
    } else if (step == 500) {
        assert(!lit && starts == 2 && !board_aux_power_good());
        board_set_light(off, false);
    } else if (step == 502) {
        assert(!lit);
        board_set_light(full, false);
    } else if (step == 520) {
        assert(lit && starts == 3);
        pin_mv = 1210; /* 13.310 V also cuts off immediately. */
    } else if (step == 521) {
        assert(!lit);
        pin_mv = 1091;
    } else if (step == 621) {
        assert(lit && starts == 4);
        longjmp(done, 1);
    }
    previous = lit;
    ++step;
    now += 20000;
    if (sag_on_pd) board_set_pd(true, false, 12000, 24000);
}

static void handover_step(bool lit)
{
    /* A healthy alternate source qualifies normally. Switching back
     * quickly must still respect the previous input's retry timer. */
    const bool expected = step == 10 || (step >= 21 && step <= 30) || step == 111;
    assert(lit == expected);
    if (step == 10) aux = false;
    if (step == 30) aux = true;
    if (step == 111) longjmp(done, 1);
    ++step;
    now += 20000;
    board_set_pd(true, false, 12000, 24000);
}

void vTaskDelay(unsigned ms)
{
    assert(ms == 20);
    if (sample_indicators) longjmp(done, 1);
    const bool lit = duty[0] || duty[1] || duty[2] || duty[3];
    if (test_handover) {
        handover_step(lit);
        return;
    }
    if (test_sag) {
        sag_step(lit);
        return;
    }
    /* Every enable must requalify the source for 200 ms. */
    const bool expected = step == 24 || (step >= 26 && step <= 40) ||
        (step >= 65 && step <= 78) || step == 103 || step == 114 || step == 125 || step == 137;
    if (lit != expected) fprintf(stderr, "Unexpected output at step %u\n", step);
    assert(lit == expected);
    if (lit) {
        assert(board_read_rail().voltage_override);
        assert(duty[0] > 0 && duty[0] * 47900 <= (aux ? 22000u : 7000u) * 4095);
    }
    assert(!board_aux_power_good());
    switch (step++) {
    case 12:
        assert(!board_override_ready(board_read_rail().source_epoch));
        board_set_light(off, false);
        assert(board_try_begin_maintenance());
        break;
    case 13: arm(); break;
    case 24: rating = 0; break;
    case 25:
        rating = 24000;
        pin_mv = 1091; /* Even plausible readings must not authorize PD writes. */
        break;
    case 40:
        pin_mv = 534;
        aux = false;
        board_set_pd(true, false, 5000, 10000); /* 5 V must stay off. */
        break;
    case 41: assert(board_read_rail().voltage_override); break;
    case 54: board_set_pd(true, false, 12000, 10000); break;
    /* A stale contract inhibits the outputs at step 79. */
    case 79: board_set_pd(true, true, 12000, 10000); break;
    case 92:
        now += 1000000; /* The later switch back to AUX is after its retry pause. */
        board_set_pd(true, false, 9000, 10000);
        break;
    case 103: aux = true; break;
    case 114: now += 100000; break;
    case 125: board_set_voltage_override(false); break;
    case 126:
        assert(!board_read_rail().voltage_override);
        board_set_voltage_override(true);
        break;
    case 137: board_set_rail_gain(0); break;
    case 138:
        longjmp(done, 1);
    }
    now += 20000;
}

static void check_indicators(unsigned elapsed_ms, bool want_conn, bool want_stat)
{
    now = 6000000 + elapsed_ms * 1000LL;
    if (!setjmp(done)) loop(NULL);
    assert(conn == want_conn && stat == want_stat);
}

static void test_indicators(void)
{
    sample_indicators = true;
    board_set_light(off, false);
    board_set_network(BOARD_ZB_JOINED);
    now = 6000000;
    board_pd_notify(BOARD_PD_FAILURE); /* Two long STAT flashes, independent of OTA. */
    check_indicators(0, true, true);
    board_set_ota_transfer(true);
    check_indicators(0, false, true);
    check_indicators(80, false, true);
    check_indicators(100, true, true);
    check_indicators(220, true, true);
    check_indicators(240, false, true);
    check_indicators(320, false, false);
    check_indicators(340, true, false);
    check_indicators(600, true, true);
    check_indicators(1980, true, false);
    check_indicators(2000, false, true);
    board_set_ota_transfer(false);
    check_indicators(2000, true, true);
    board_set_ota_trial(true);
    check_indicators(2000, false, true);
    board_set_network(BOARD_ZB_JOINING);
    check_indicators(2000, true, true);
    check_indicators(2400, false, false);
    board_set_network(BOARD_ZB_IDLE);
    check_indicators(2600, false, true);
    board_set_network(BOARD_ZB_JOINED);
    board_set_light(off, true);
    check_indicators(2700, false, false);
    board_set_light(off, false);
    board_set_ota_trial(false);
    check_indicators(4000, true, true);
    puts("OTA double blink, trial boot, network state, Identify and independent STAT warnings: PASS");
}

int main(int argc, char **argv)
{
    const char *scenario = argc > 1 ? argv[1] : "";
    sag_on_mux = !strcmp(scenario, "mux");
    sag_on_pd = !strcmp(scenario, "pd");
    test_sag = sag_on_mux || sag_on_pd || !strcmp(scenario, "sag");
    test_handover = !strcmp(scenario, "handover");
    assert(argc == 1 || test_sag || test_handover);
    if (test_sag || test_handover) pin_mv = 1091;
    board_init();
    board_set_rail_gain(RAIL_GAIN_UNITY);
    if (sag_on_pd) {
        aux = false;
        board_set_pd(true, false, 12000, 24000);
    }
    board_set_light(full, false);
    if (!setjmp(done)) loop(NULL);
    if (test_handover) {
        puts("Healthy alternate source, quick return and per-input delays: PASS");
        return 0;
    }
    if (test_sag) {
        printf("Loaded %s, one delayed retry, off/on recovery and immediate cutoff: PASS\n",
               sag_on_mux ? "AUX dropout to USB" : sag_on_pd ? "PD sag" : "AUX sag");
        return 0;
    }
    assert(step == 139);
    puts("Voltage override on AUX and PD, budgets, 5 V, stale/faulted contracts and restore: PASS");
    test_indicators();
}

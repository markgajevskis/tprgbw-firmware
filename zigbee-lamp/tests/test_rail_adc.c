#include <assert.h>
#include <stdio.h>
#include "rail_adc.h"
#include "esp_adc/adc_cali_scheme.h"

static adc_atten_t range;
static unsigned reads, timeout_at, clipped_at;
static bool fail_restore;

esp_err_t adc_oneshot_config_channel(adc_oneshot_unit_handle_t unit, int channel,
                                     const adc_oneshot_chan_cfg_t *config)
{
    assert(unit == 1 && channel == ADC_CHANNEL_0 && config->bitwidth == ADC_BITWIDTH_DEFAULT);
    if (fail_restore && config->atten == ADC_ATTEN_DB_6) return ESP_FAIL;
    range = config->atten;
    return ESP_OK;
}

esp_err_t adc_cali_create_scheme_curve_fitting(const adc_cali_curve_fitting_config_t *config,
                                               adc_cali_handle_t *curve)
{
    assert(config->unit_id == ADC_UNIT_1 && config->chan == ADC_CHANNEL_0);
    static int ranges[4];
    ranges[config->atten] = config->atten;
    *curve = &ranges[config->atten];
    return ESP_OK;
}

esp_err_t adc_oneshot_read(adc_oneshot_unit_handle_t unit, int channel, int *code)
{
    assert(unit == 1 && channel == ADC_CHANNEL_0);
    if (++reads == timeout_at) return ESP_ERR_TIMEOUT;
    /* First conversion is intentionally different. Alternate +/- 40
     * counts around the expected GPIO0 code on each subsequent read. */
    const int center = range == ADC_ATTEN_DB_6 ? 2454 : 3270;
    *code = reads == clipped_at ? 4095 : reads % 17 == 1 ? 2500 :
            center + (reads % 2 ? 40 : -40);
    return ESP_OK;
}

esp_err_t adc_cali_raw_to_voltage(adc_cali_handle_t curve, int code, int *mv)
{
    assert(*curve == (int)range);
    *mv = code / (range == ADC_ATTEN_DB_6 ? 2 : 3);
    return ESP_OK;
}

int main(void)
{
    assert(rail_adc_init(1) == ESP_OK && range == ADC_ATTEN_DB_6);
    rail_adc_reading_t r = rail_adc_read(false);
    assert(reads == 1 && r.pin_mv == 1250 && !r.mean_pin_mv && !r.check_pin_mv);
    reads = 0;
    r = rail_adc_read(true);
    assert(reads == 34 && range == ADC_ATTEN_DB_6);
    assert(r.pin_mv == 1250 && r.code == 2500);
    assert(r.mean_code == 2454 && r.mean_pin_mv == 1227 && r.check_pin_mv == 1090);

    for (unsigned i = 1; i <= 34; ++i) {
        reads = 0;
        timeout_at = i;
        r = rail_adc_read(true);
        assert(range == ADC_ATTEN_DB_6 && !r.check_pin_mv);
        assert(r.pin_mv == (i == 1 ? 0 : 1250));
        assert(r.mean_pin_mv == (i <= 17 ? 0 : 1227));
    }
    timeout_at = reads = 0;
    clipped_at = 9;
    r = rail_adc_read(true);
    assert(!r.mean_pin_mv && !r.mean_code && !r.check_pin_mv);
    clipped_at = reads = 0;
    fail_restore = true;
    r = rail_adc_read(true);
    assert(!r.pin_mv && !r.mean_pin_mv && range == ADC_ATTEN_DB_2_5);
    r = rail_adc_read(false);
    assert(!r.pin_mv && reads == 34);
    fail_restore = false;
    r = rail_adc_read(false);
    assert(r.pin_mv == 1250 && range == ADC_ATTEN_DB_6 && reads == 35);
    puts("Rail ADC burst averaging, range selection, clipping and recovery: PASS");
}

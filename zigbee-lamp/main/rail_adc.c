#include "rail_adc.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_log.h"

static adc_oneshot_unit_handle_t s_unit;
static adc_cali_handle_t s_primary, s_check;
static bool s_primary_ready;

static esp_err_t select_range(adc_atten_t atten)
{
    const adc_oneshot_chan_cfg_t config = {.atten = atten, .bitwidth = ADC_BITWIDTH_DEFAULT};
    return adc_oneshot_config_channel(s_unit, ADC_CHANNEL_0, &config);
}

static esp_err_t create_curve(adc_atten_t atten, adc_cali_handle_t *handle)
{
    const adc_cali_curve_fitting_config_t config = {
        .unit_id = ADC_UNIT_1, .chan = ADC_CHANNEL_0, .atten = atten, .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    return adc_cali_create_scheme_curve_fitting(&config, handle);
}

esp_err_t rail_adc_init(adc_oneshot_unit_handle_t unit)
{
    s_unit = unit;
    esp_err_t err = select_range(ADC_ATTEN_DB_6);
    if (err == ESP_OK) err = create_curve(ADC_ATTEN_DB_6, &s_primary);
    if (err != ESP_OK) return err;
    s_primary_ready = true;
    err = create_curve(ADC_ATTEN_DB_2_5, &s_check);
    if (err != ESP_OK) ESP_LOGW("rail", "ADC comparison unavailable: %s", esp_err_to_name(err));
    return ESP_OK;
}

/* Average 12-bit codes before curve fitting. Never turn clipping or a failed
 * conversion into a usable calibration point. */
static int burst(adc_cali_handle_t curve, int *mean_code)
{
    enum { COUNT = 16 };
    int total = 0, mv = 0;
    for (unsigned i = 0; i < COUNT; ++i) {
        int code;
        if (adc_oneshot_read(s_unit, ADC_CHANNEL_0, &code) != ESP_OK || code <= 0 || code >= 4095)
            return 0;
        total += code;
    }
    const int mean = (total + COUNT / 2) / COUNT;
    if (adc_cali_raw_to_voltage(curve, mean, &mv) != ESP_OK || mv <= 0) return 0;
    if (mean_code) *mean_code = mean;
    return mv;
}

rail_adc_reading_t rail_adc_read(bool probe)
{
    rail_adc_reading_t r = {0};
    if (!s_primary) return r;
    /* A failed restore must never pair a different range with the primary curve. */
    if (!s_primary_ready) {
        s_primary_ready = select_range(ADC_ATTEN_DB_6) == ESP_OK;
        if (!s_primary_ready) return r;
    }
    if (adc_oneshot_read(s_unit, ADC_CHANNEL_0, &r.code) != ESP_OK ||
        r.code <= 0 || r.code >= 4095 ||
        adc_cali_raw_to_voltage(s_primary, r.code, &r.pin_mv) != ESP_OK ||
        r.pin_mv <= 0 || r.pin_mv > 1900) {
        r.pin_mv = 0;
        return r;
    }
    if (!probe) return r;

    /* Exclude the first conversion after a channel or range change from
     * each USB burst. The first 6 dB sample above still guards live power. */
    r.mean_pin_mv = burst(s_primary, &r.mean_code);
    if (!r.mean_pin_mv || !s_check) return r;
    int discard;
    if (select_range(ADC_ATTEN_DB_2_5) == ESP_OK &&
        adc_oneshot_read(s_unit, ADC_CHANNEL_0, &discard) == ESP_OK) {
        const int mv = burst(s_check, NULL);
        if (mv <= 1300) r.check_pin_mv = mv;
    }
    s_primary_ready = select_range(ADC_ATTEN_DB_6) == ESP_OK;
    if (!s_primary_ready) return (rail_adc_reading_t){0};
    return r;
}

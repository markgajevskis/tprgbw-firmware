#pragma once
#include "esp_err.h"
typedef int adc_oneshot_unit_handle_t;
typedef enum { ADC_ATTEN_DB_2_5 = 1, ADC_ATTEN_DB_6 = 2, ADC_ATTEN_DB_12 = 3 } adc_atten_t;
enum { ADC_UNIT_1, ADC_CHANNEL_0 = 0, ADC_CHANNEL_1 = 1, ADC_BITWIDTH_DEFAULT = 0 };
typedef struct { int unit_id; } adc_oneshot_unit_init_cfg_t;
esp_err_t adc_oneshot_new_unit(const adc_oneshot_unit_init_cfg_t *config, adc_oneshot_unit_handle_t *unit);
typedef struct { adc_atten_t atten; int bitwidth; } adc_oneshot_chan_cfg_t;
esp_err_t adc_oneshot_config_channel(adc_oneshot_unit_handle_t unit, int channel,
                                     const adc_oneshot_chan_cfg_t *config);
esp_err_t adc_oneshot_read(adc_oneshot_unit_handle_t unit, int channel, int *code);

#pragma once
#include "adc_oneshot.h"
#include "adc_cali.h"
typedef struct { int unit_id, chan; adc_atten_t atten; int bitwidth; } adc_cali_curve_fitting_config_t;
esp_err_t adc_cali_create_scheme_curve_fitting(const adc_cali_curve_fitting_config_t *config,
                                               adc_cali_handle_t *curve);

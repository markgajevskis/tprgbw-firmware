#pragma once
#include "esp_err.h"
typedef const int *adc_cali_handle_t;
esp_err_t adc_cali_raw_to_voltage(adc_cali_handle_t curve, int code, int *mv);

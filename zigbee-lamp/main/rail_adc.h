#pragma once

#include <stdbool.h>
#include "esp_adc/adc_oneshot.h"

/* ADC1 is owned by the board task. Only the single 6 dB conversion used in
 * normal operation feeds the power checks. USB measurements are additional. */
typedef struct {
    int code;
    int pin_mv;
    int mean_code;
    int mean_pin_mv;
    int check_pin_mv;
} rail_adc_reading_t;

esp_err_t rail_adc_init(adc_oneshot_unit_handle_t unit);
rail_adc_reading_t rail_adc_read(bool probe);

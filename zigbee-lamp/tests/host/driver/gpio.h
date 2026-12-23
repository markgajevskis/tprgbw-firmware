#pragma once
#include <stdint.h>
#include "esp_check.h"
typedef int gpio_num_t;
enum { GPIO_MODE_OUTPUT, GPIO_MODE_INPUT, GPIO_PULLDOWN_ENABLE };
typedef struct { uint64_t pin_bit_mask; int mode, pull_down_en; } gpio_config_t;
esp_err_t gpio_config(const gpio_config_t *config);
esp_err_t gpio_set_direction(gpio_num_t pin, int mode);
esp_err_t gpio_set_level(gpio_num_t pin, int level);
esp_err_t gpio_input_enable(gpio_num_t pin);
int gpio_get_level(gpio_num_t pin);

#pragma once
#include <stdint.h>
#include "esp_err.h"

/* Initialize after nvs_flash_init, before starting Zigbee. */
esp_err_t aux_psu_init(void);
uint32_t aux_psu_power_mw(void);
/* Serialized writes, committed before publishing a new budget. */
esp_err_t aux_psu_set_watts(float watts);

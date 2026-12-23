#pragma once

#include "stusb4531.h"

/* One-time rev V0.2 migration. Only call on verified AUX with a steady 5 V
 * fixed USB contract. Reconfigure the runtime profile after maintenance. */
esp_err_t pd_check_startup(stusb4531_handle_t pd, const stusb4531_sink_config_t *boot);

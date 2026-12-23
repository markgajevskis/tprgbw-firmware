#pragma once

#include <stdbool.h>
#include "ezbee/app_signals.h"
#include "ezbee/zcl/zcl_core.h"

bool zigbee_network_signal(const ezb_app_signal_t *signal);
/* Observe incoming ZCL traffic without consuming the frame. */
bool zigbee_network_observe_zcl(const ezb_zcl_raw_frame_t *frame);

/* Call under the Zigbee lock. Returns true once ZCL attributes can be used. */
bool zigbee_network_tick(void);

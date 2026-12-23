#pragma once

#include <stdbool.h>
#include "ezbee/af.h"
#include "ezbee/zcl.h"

void zigbee_ota_add_client(ezb_af_ep_desc_t endpoint);
void zigbee_ota_configure(void);
void zigbee_ota_action(ezb_zcl_core_action_callback_id_t id, void *message);
/* Called with the Zigbee lock. Restart only after releasing the lock. */
bool zigbee_ota_tick(void);

#pragma once
/* Use the actual stack's type and callback declarations without ESP-IDF HAL. */
#include <stddef.h>
#include "ezbee/bdb.h"
#include "ezbee/nwk.h"
#include "ezbee/zdo.h"
_Noreturn void esp_zigbee_factory_reset(void);

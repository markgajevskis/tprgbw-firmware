#pragma once

#include <stdint.h>
#include "ezbee/zcl/zcl_core.h"

/* Modbus registers hold requested 16-bit duties, before the board limits. */
void light_control_read(uint16_t rgbw[4]);
void light_control_write(uint8_t first, uint8_t count, const uint16_t *values);

/* Run under the Zigbee lock. Neither RS-485 nor the board task takes it. */
void light_control_command(const ezb_zcl_cmd_hdr_t *header);
void light_control_sync(void);

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "rail_calibration.h"

void rs485_start(void);
bool rs485_read_address(uint8_t *address);
bool rs485_usb_command(const char *line, char reply[RAIL_LINE_SIZE]);

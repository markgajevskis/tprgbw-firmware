#pragma once

#include "rail_calibration.h"

/* Load before enabling either input. Only the USB task can change the record. */
void led_load_init(void);
bool led_load_command(const char *line, char reply[RAIL_LINE_SIZE]);

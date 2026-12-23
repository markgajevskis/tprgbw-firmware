#pragma once
#include <stdbool.h>

/* Load once after NVS initialization. Only the USB task handles subsequent commands. */
void rail_calibration_load(void);
void rail_usb_start(void);

#define RAIL_LINE_SIZE 160
bool rail_command(const char *line, char reply[RAIL_LINE_SIZE]);

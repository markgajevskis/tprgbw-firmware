#pragma once

#include <stdbool.h>
#include <stdint.h>

/* NULL means the USB task owns maintenance and must call board_end_maintenance. */
const char *usb_begin_change(void);
bool usb_store_setting(const char *key, uint32_t value);

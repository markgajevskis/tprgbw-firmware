#pragma once
#include <stdint.h>
#include "freertos/queue.h"

int usb_serial_jtag_read_bytes(void *buf, uint32_t length, uint32_t ticks);

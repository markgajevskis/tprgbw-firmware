#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { RTU_MAX_FRAME = 256, RTU_DEFAULT_BAUD = 19200, RTU_MAX_ADDRESS = 247 };

/* One coherent snapshot per request. Register and wire ordering is R,G,B,W. */
typedef struct {
    uint8_t address;
    uint32_t baud, uptime_ms, firmware;
    uint16_t rgbw[4];
    uint16_t rail_adc, temp_adc, rail_mv;
    int16_t temperature;
} modbus_status_t;

typedef struct {
    uint8_t first, count;
    uint16_t rgbw[4];
    uint32_t next_baud;
} modbus_write_t;

/* Check the RTU envelope independently of the destination address. */
bool modbus_valid_frame(const uint8_t *frame, size_t size);

/* A broadcast can produce a write with zero response bytes. Apply next_baud
 * only after the last stop bit of a unicast response. */
size_t modbus_process(const modbus_status_t *status, const uint8_t *frame, size_t size,
                      uint8_t reply[RTU_MAX_FRAME], modbus_write_t *write);

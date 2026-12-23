#pragma once

#include <stdbool.h>
#include <stdint.h>

#define RGB_ENDPOINT 10
#define WHITE_ENDPOINT 11

typedef struct {
    uint16_t x, y;
    uint8_t rgb_level, white_level; /* Zero when off or unavailable. */
    bool identify;
} zigbee_lights_t;

/* Capture both endpoints under the stack lock. Convert to PWM after release. */
zigbee_lights_t zigbee_read_lights(void);

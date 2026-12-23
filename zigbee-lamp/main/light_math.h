#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Independent RGB and white endpoints; XY is normalized to preserve hue. */
void light_xy_to_rgbw(bool on, uint8_t level, uint16_t x, uint16_t y,
                     bool white_on, uint8_t white_level, uint16_t pwm[4]);
bool light_power_allowed(int rail_mv, bool aux_selected, bool pd_ready,
                         uint32_t pd_mv, bool bypass_voltage_check);

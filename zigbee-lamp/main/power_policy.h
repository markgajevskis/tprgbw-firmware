#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define POWER_AUX_MAX_MW 200000u

/* R9 = 100 kΩ, R10 = 10 kΩ. The per-board trim is a multiplier in ppm. */
#define RAIL_DIVIDER_RATIO 11
#define RAIL_GAIN_UNITY 1000000u
bool rail_gain_valid(uint32_t ppm);
int rail_correct_mv(int uncorrected_mv, uint32_t ppm);

/* Validate the HA float before conversion; preserve output on failure. */
bool power_aux_watts_to_mw(float watts, uint32_t *mw);

typedef struct {
    int64_t since_us;
    int64_t last_sample_us;
    uint32_t nominal_mv;
    bool aux;
} power_stability_t;

/* Pass nominal_mv=0 on any invalid sample. Start with a zeroed state. */
bool power_source_stable(power_stability_t *state, int64_t now_us, bool aux, uint32_t nominal_mv);

typedef struct {
    uint32_t voltage_mv;
    uint32_t current_ma;
    uint32_t power_mw; /* Rounded down to STUSB4531 DEVICE_PDP resolution. */
    bool pps;
} power_offer_t;

/* Prefer highest usable voltage <=12 V, then power; ignore AVS/variable PDOs. */
power_offer_t power_select_offer(const uint32_t *pdos, size_t count);
uint32_t power_led_budget(uint32_t source_mw, uint32_t cap_mw,
                          uint32_t reserve_mw, unsigned utilization_percent);
/* Original RGBW assembly on 12 V AUX. Total current includes the board. */
#define POWER_LAB_MA 3000u
#define POWER_LAB_MW (12u * POWER_LAB_MA)
uint32_t power_full_load_mw(uint32_t ma, uint32_t reserve_mw, uint32_t white_mw);
/* Keep a missing or disabled source off even when scaling is bypassed. */
static inline uint32_t power_pwm_budget(uint32_t source_mw, uint32_t budget_mw, bool bypass)
{
    if (!source_mw) return 0;
    return bypass ? UINT32_MAX : budget_mw;
}
/* Estimate at rated 12 V even on 9 V: conservative for resistive LED strips.
 * Scales all four channels together, preserving RGB hue and RGB:white ratio.
 * combined_full_mw is an optional measured upper bound with ALL channels at
 * full duty (0 means unknown). Channel ratings must also be upper bounds. */
uint32_t power_limit_pwm(uint16_t pwm[4], const uint32_t channel_mw[4],
                         uint32_t combined_full_mw, uint32_t budget_mw);

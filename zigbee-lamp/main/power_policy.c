#include "power_policy.h"
#include <math.h>

bool rail_gain_valid(uint32_t ppm)
{
    return ppm >= 950000 && ppm <= 1050000;
}

int rail_correct_mv(int uncorrected_mv, uint32_t ppm)
{
    /* A failed conversion or corrupt trim must never produce a plausible rail. */
    if (uncorrected_mv <= 0 || uncorrected_mv > 3300 * RAIL_DIVIDER_RATIO ||
        !rail_gain_valid(ppm)) return 0;
    return (int)(((uint64_t)uncorrected_mv * ppm + RAIL_GAIN_UNITY / 2) / RAIL_GAIN_UNITY);
}

bool power_aux_watts_to_mw(float watts, uint32_t *mw)
{
    if (!mw || !isfinite(watts) || watts < 0 || watts > POWER_AUX_MAX_MW / 1000.0f) return false;
    *mw = (uint32_t)(watts * 1000.0f + 0.5f);
    return true;
}

static uint32_t min_u32(uint32_t a, uint32_t b) { return a < b ? a : b; }

bool power_source_stable(power_stability_t *state, int64_t now_us, bool aux, uint32_t nominal_mv)
{
    /* A valid AUX reading cannot qualify USB, even if both are at 12 V.
     * A stalled sampling task must also requalify the rail. */
    if (nominal_mv != state->nominal_mv || aux != state->aux ||
        now_us - state->last_sample_us >= 100000) {
        state->since_us = now_us;
        state->nominal_mv = nominal_mv;
        state->aux = aux;
    }
    state->last_sample_us = now_us;
    return nominal_mv != 0 && now_us - state->since_us >= 200000;
}

power_offer_t power_select_offer(const uint32_t *pdos, size_t count)
{
    power_offer_t best = {0};
    uint32_t source_pdp = 0;
    for (size_t i = 0; i < count; ++i) {
        uint32_t p = pdos[i];
        if ((p >> 30) == 0) {
            uint32_t mw = (((p >> 10) & 1023) * 50) * ((p & 1023) * 10) / 1000;
            if (mw > source_pdp) source_pdp = mw;
        }
    }
    for (size_t i = 0; i < count; ++i) {
        uint32_t p = pdos[i], mv = 0, ma = 0;
        bool pps = false;
        if ((p >> 30) == 0) {
            mv = ((p >> 10) & 1023) * 50;
            ma = (p & 1023) * 10;
        } else if ((p >> 28) == 12) { /* SPR PPS only, APDO subtype 0. */
            uint32_t lo = ((p >> 8) & 255) * 100;
            mv = min_u32(((p >> 17) & 255) * 100, 12000);
            if (mv < lo) continue;
            ma = (p & 127) * 50;
            if (p & (1UL << 27)) {
                if (!source_pdp || !mv) continue;
                ma = min_u32(ma, source_pdp * 1000 / mv);
            }
            pps = true;
        }
        /* Keep USB 5 V for MCU operation; 9..12 V is the lamp range. */
        if (mv < 9000 || mv > 12000) continue;
        ma = min_u32(ma, 3000);
        uint32_t mw = mv * ma / 1000;
        uint32_t quantum = mw > 10000 ? 1000 : 500;
        mw = mw / quantum * quantum;
        /* Use the same conservative current for the PPS request and budgeting. */
        if (pps) ma = min_u32(ma, mw * 1000 / mv) / 50 * 50;
        if (mw < 3000 || ma < 250) continue;
        if (mv > best.voltage_mv || (mv == best.voltage_mv && mw > best.power_mw) ||
            (mv == best.voltage_mv && mw == best.power_mw && best.pps && !pps))
            best = (power_offer_t){mv, ma, mw, pps};
    }
    return best;
}

uint32_t power_led_budget(uint32_t source_mw, uint32_t cap_mw,
                          uint32_t reserve_mw, unsigned utilization_percent)
{
    if (utilization_percent > 100) utilization_percent = 100;
    uint32_t usable = (uint64_t)source_mw * utilization_percent / 100;
    return usable > reserve_mw ? min_u32(usable - reserve_mw, cap_mw) : 0;
}

uint32_t power_full_load_mw(uint32_t ma, uint32_t reserve_mw, uint32_t white_mw)
{
    /* A reading at the lab supply's current limit is ambiguous. Reject
     * implausibly low entries too, e.g. a decimal point in the wrong place.
     * Subtract the same fixed overhead from the reading and the PSU budget. */
    if (!ma || ma >= POWER_LAB_MA || ma * 12 <= reserve_mw) return 0;
    const uint32_t led_mw = ma * 12 - reserve_mw;
    return led_mw >= white_mw ? led_mw : 0;
}

static uint64_t weighted_power(const uint16_t pwm[4], const uint32_t channel_mw[4],
                               uint32_t combined_full_mw)
{
    uint64_t weighted = 0;
    uint16_t peak = 0;
    for (unsigned i = 0; i < 4; ++i) {
        weighted += (uint64_t)pwm[i] * channel_mw[i];
        if (pwm[i] > peak) peak = pwm[i];
    }
    /* If sum(actual full-duty powers) <= combined_full_mw, then
     * sum(duty[i] * actual[i]) <= max(duty) * combined_full_mw.
     * Both estimates are upper bounds; using the smaller is still safe.
     * This avoids counting a whole-strip measurement once per channel. */
    const uint64_t combined = (uint64_t)peak * combined_full_mw;
    if (combined_full_mw && combined < weighted) weighted = combined;
    return weighted;
}

uint32_t power_limit_pwm(uint16_t pwm[4], const uint32_t channel_mw[4],
                         uint32_t combined_full_mw, uint32_t budget_mw)
{
    for (unsigned i = 0; i < 4; ++i) {
        if (pwm[i] > 4095) pwm[i] = 4095;
        /* An unknown channel rating cannot provide a meaningful power limit. */
        if (!channel_mw[i]) pwm[i] = 0;
    }
    uint64_t weighted = weighted_power(pwm, channel_mw, combined_full_mw);
    const uint64_t limit = (uint64_t)budget_mw * 4095;
    if (weighted > limit) {
        for (unsigned i = 0; i < 4; ++i) pwm[i] = (uint64_t)pwm[i] * limit / weighted;
    }
    weighted = weighted_power(pwm, channel_mw, combined_full_mw);
    return (weighted + 4094) / 4095;
}

#include "light_math.h"
#include <math.h>
#include <string.h>

void light_xy_to_rgbw(bool on, uint8_t level, uint16_t x, uint16_t y,
                     bool white_on, uint8_t white_level, uint16_t pwm[4])
{
    memset(pwm, 0, 4 * sizeof(*pwm));
    if (white_on && white_level < 255) pwm[3] = (4095u * white_level + 127u) / 254u;
    if (!on || level == 0 || level == 255 || y == 0 || x > 65279 || y > 65279) return;
    const float cx = x / 65535.0f, cy = y / 65535.0f;
    if (cx + cy > 1.0f) return;
    const float X = cx / cy, Z = (1.0f - cx - cy) / cy;
    /* Match Home Assistant's Wide RGB D65 -> XY conversion, rather than
     * decoding its coordinates with an sRGB-primary matrix. Keep linear
     * intensities for PWM; gamma-encoded UI RGB is not a duty percentage.
     * Reference: home-assistant/core homeassistant/util/color.py. The gamut
     * is nominal for interoperability, not measured strip chromaticities. */
    float rgb[3] = {
        fmaxf(0, 1.656492f * X - 0.354851f - 0.255038f * Z),
        fmaxf(0, -0.707196f * X + 1.655397f + 0.036152f * Z),
        fmaxf(0, 0.051713f * X - 0.121364f + 1.011530f * Z),
    };
    const float peak = fmaxf(rgb[0], fmaxf(rgb[1], rgb[2]));
    if (peak <= 0 || !isfinite(peak)) return;
    for (int i = 0; i < 3; ++i) rgb[i] /= peak;
    const float scale = 4095.0f * level / 254.0f;
    for (int i = 0; i < 3; ++i) pwm[i] = (uint16_t)lroundf(rgb[i] * scale);
}

bool light_power_allowed(int rail_mv, bool aux_selected, bool pd_ready,
                         uint32_t pd_mv, bool bypass_voltage_check)
{
    if (aux_selected)
        return bypass_voltage_check || (rail_mv >= 10800 && rail_mv <= 13200);
    if (!pd_ready || pd_mv < 9000 || pd_mv > 12000) return false;
    return bypass_voltage_check ||
           (rail_mv >= (int)(pd_mv * 90 / 100) && rail_mv <= (int)(pd_mv * 110 / 100));
}

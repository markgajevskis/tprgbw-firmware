#include "light_math.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    uint16_t p[4], half[4];
    light_xy_to_rgbw(false, 254, 20493, 21561, false, 254, p);
    for (int i = 0; i < 4; ++i) assert(p[i] == 0);
    light_xy_to_rgbw(false, 254, 0, 0, true, 254, p);
    assert(p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 4095);
    /* HA RGB white -> rounded XY (0.323,0.329), then ZCL quantization.
     * Regression: the old matrix produced 100%/86.7%/86.7%. */
    light_xy_to_rgbw(true, 254, 21167, 21561, false, 0, p);
    for (int i = 0; i < 3; ++i) assert(p[i] > 4080 && p[i] <= 4095);
    assert(p[3] == 0);
    light_xy_to_rgbw(true, 127, 21167, 21561, true, 127, half);
    for (int i = 0; i < 3; ++i) assert(half[i] >= p[i]/2 && half[i] <= p[i]/2 + 1);
    assert(half[3] == 2048);
    light_xy_to_rgbw(true, 254, 45940, 19594, false, 0, p); /* HA red */
    assert(p[0] == 4095 && p[1] < 5 && p[2] < 5);
    light_xy_to_rgbw(true, 254, 11272, 48954, false, 0, p); /* HA green */
    assert(p[1] == 4095 && p[0] < 5 && p[2] < 5);
    light_xy_to_rgbw(true, 254, 8912, 2621, false, 0, p); /* HA blue */
    assert(p[2] == 4095 && p[0] < 5 && p[1] < 5);
    /* UI (255,254,254) rounds to XY (0.324,0.329): about 99%, not 86%. */
    light_xy_to_rgbw(true, 254, 21233, 21561, false, 0, p);
    assert(p[0]==4095 && p[1]>4030 && p[2]>4030);
    /* HA (255,128,64) -> XY (0.587,0.358), independently calculated
     * linear light intensities about 1,0.216,0.051. */
    light_xy_to_rgbw(true, 254, 38469, 23461, true, 254, p);
    assert(p[0]==4095 && p[1]>875 && p[1]<895 && p[2]>200 && p[2]<220);
    assert(p[3]==4095);
    /* Reserved/invalid XY and levels must never overflow PWM, or affect W. */
    for (unsigned x = 0; x <= 65535; x += 257) {
        for (unsigned y = 0; y <= 65535; y += 257) {
            light_xy_to_rgbw(true, 254, x, y, true, 64, p);
            for (int i = 0; i < 4; ++i) assert(p[i] <= 4095);
            assert(p[3] == (4095u * 64 + 127) / 254);
            if (x + y > 65535 || y == 0 || x > 65279 || y > 65279)
                assert(p[0] == 0 && p[1] == 0 && p[2] == 0);
        }
    }
    light_xy_to_rgbw(true, 255, 20493, 21561, true, 255, p);
    for (int i = 0; i < 4; ++i) assert(p[i] == 0);
    assert(light_power_allowed(12000, true, false, 12000, false));
    assert(light_power_allowed(12000, false, true, 12000, false));
    assert(!light_power_allowed(12000, false, false, 12000, false));
    assert(!light_power_allowed(5000, true, true, 12000, false));
    assert(!light_power_allowed(0, true, true, 12000, false));
    assert(!light_power_allowed(15000, true, true, 12000, false));
    assert(!light_power_allowed(10799, true, false, 12000, false));
    assert(light_power_allowed(10800, true, false, 12000, false));
    assert(light_power_allowed(13200, false, true, 12000, false));
    assert(!light_power_allowed(13201, false, true, 12000, false));
    assert(light_power_allowed(8100, false, true, 9000, false));
    assert(light_power_allowed(9900, false, true, 9000, false));
    assert(!light_power_allowed(9901, false, true, 9000, false));
    assert(!light_power_allowed(0, false, true, 9000, false));

    /* Missing, low and high readings must never interrupt debug output. */
    const int bad_rails[] = {0, 5000, 15000};
    for (unsigned i = 0; i < sizeof(bad_rails) / sizeof(bad_rails[0]); ++i) {
        assert(light_power_allowed(bad_rails[i], true, false, 0, true));
        assert(light_power_allowed(bad_rails[i], false, true, 9000, true));
        assert(light_power_allowed(bad_rails[i], false, true, 12000, true));
    }
    assert(!light_power_allowed(12000, false, false, 12000, true));
    assert(!light_power_allowed(12000, false, true, 5000, true));
    assert(!light_power_allowed(12000, false, true, 15000, true));
    puts("RGB/white independence, XY gamut/bounds, dimming and power gating: PASS");
}

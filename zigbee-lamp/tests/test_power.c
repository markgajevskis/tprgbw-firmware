#include "power_policy.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#define FIX(v, i) ((((v)/50u) << 10) | ((i)/10u))
#define PPS(lo, hi, i) ((3UL << 30) | (((hi)/100u) << 17) | (((lo)/100u) << 8) | ((i)/50u))

static void check_source_switches(void)
{
    power_stability_t rail = {0};
    for (int i = 0; i < 10; ++i)
        assert(!power_source_stable(&rail, i * 20000, true, 12000));
    assert(!power_source_stable(&rail, 199999, true, 12000));
    assert(power_source_stable(&rail, 200000, true, 12000));
    assert(!power_source_stable(&rail, 220000, false, 12000)); /* AUX to USB */
    assert(!power_source_stable(&rail, 300000, false, 12000));
    assert(!power_source_stable(&rail, 370000, false, 12000));
    assert(power_source_stable(&rail, 420000, false, 12000));
    assert(!power_source_stable(&rail, 430000, false, 9000));
    assert(!power_source_stable(&rail, 480000, false, 0)); /* fault */
    assert(!power_source_stable(&rail, 500000, false, 9000));
    assert(!power_source_stable(&rail, 580000, false, 9000));
    assert(!power_source_stable(&rail, 650000, false, 9000));
    assert(power_source_stable(&rail, 700000, false, 9000));
    assert(!power_source_stable(&rail, 800000, false, 9000)); /* stale */
}

int main(void)
{
    check_source_switches();
    uint32_t mw = 0;
    assert(power_aux_watts_to_mw(24.125f, &mw) && mw == 24125);
    assert(!power_aux_watts_to_mw(NAN, &mw) && mw == 24125);
    assert(!power_aux_watts_to_mw(INFINITY, &mw));
    assert(!power_aux_watts_to_mw(-1, &mw));
    assert(!power_aux_watts_to_mw(201, &mw));
    const uint32_t big[] = {FIX(5000,3000), FIX(9000,3000), FIX(12000,3000), FIX(15000,3000), FIX(20000,3250)};
    power_offer_t o = power_select_offer(big, 5);
    assert(o.voltage_mv == 12000 && o.current_ma == 3000 && o.power_mw == 36000 && !o.pps);
    const uint32_t small[] = {FIX(5000,3000), FIX(9000,2220), FIX(12000,1670)};
    o = power_select_offer(small, 3);
    assert(o.voltage_mv == 12000 && o.power_mw == 20000);
    const uint32_t nine[] = {FIX(5000,3000), FIX(9000,2220), FIX(15000,3000)};
    o = power_select_offer(nine, 3);
    assert(o.voltage_mv == 9000 && o.power_mw == 19000);
    const uint32_t pps[] = {FIX(5000,3000), FIX(9000,3000), PPS(3300,16000,3000)};
    o = power_select_offer(pps, 3);
    assert(o.voltage_mv == 12000 && o.pps && o.power_mw == 36000);
    const uint32_t limited[] = {FIX(5000,3000), FIX(9000,2220), PPS(3300,16000,3000) | (1UL<<27)};
    o = power_select_offer(limited, 3);
    assert(o.voltage_mv == 12000 && o.pps && o.power_mw == 19000 && o.current_ma == 1550);
    const uint32_t usb[] = {FIX(5000,3000), FIX(15000,3000), FIX(20000,3000)};
    assert(power_select_offer(usb,3).power_mw == 0);
    assert(power_select_offer(NULL,0).power_mw == 0);
    const uint32_t over[] = {FIX(12000,5000)};
    assert(power_select_offer(over,1).power_mw == 36000);
    const uint32_t avs[] = {(3UL<<30) | (1UL<<28) | 0xffffff};
    assert(power_select_offer(avs,1).power_mw == 0);
    assert(power_led_budget(20000,30000,2000,90) == 16000);
    assert(power_led_budget(36000,30000,2000,90) == 30000);
    assert(power_led_budget(1000,30000,2000,90) == 0);
    assert(power_pwm_budget(20000,16000,false) == 16000);
    assert(power_pwm_budget(0,0,true) == 0);
    assert(power_pwm_budget(30000,0,true) == UINT32_MAX);
    const uint32_t rgbw[4] = {9600,10200,9100,19000};
    const uint32_t bound = power_full_load_mw(2800, 2000, 19000);
    assert(bound == 31600);
    assert(power_full_load_mw(1750, 2000, 19000) == 19000);
    assert(power_full_load_mw(2999, 2000, 19000) == 33988);
    assert(!power_full_load_mw(0, 2000, 19000));
    assert(!power_full_load_mw(280, 2000, 19000));
    assert(!power_full_load_mw(1749, 2000, 19000));
    assert(!power_full_load_mw(3000, 2000, 19000));
    assert(!power_full_load_mw(UINT32_MAX, 2000, 19000));
    for (unsigned ma=250; ma<=5000; ++ma) {
        uint16_t test[4] = {4095,4095,4095,4095};
        uint32_t budget = power_led_budget(ma * 12, 34000, 2000, 100);
        uint32_t applied = power_limit_pwm(test, rgbw, bound, budget);
        assert(applied + 2000 <= ma * 12 && applied <= 34000);
        for (int j=0; j<4; ++j)
            assert(test[j] == (ma >= 2800 ? 4095 : 4095 * budget / bound));
    }
    uint16_t white_only[4] = {0,0,0,4095};
    assert(power_limit_pwm(white_only, rgbw, bound, 22000) == 19000 && white_only[3] == 4095);
    uint16_t uncapped[4] = {4095,4095,4095,4095};
    assert(power_limit_pwm(uncapped,rgbw,0,power_pwm_budget(20000,16000,true)) == 47900);
    for (int j=0;j<4;++j) assert(uncapped[j] == 4095);
    const uint32_t rgb_only[4] = {9600,10200,9100,0};
    assert(power_limit_pwm(uncapped,rgb_only,0,power_pwm_budget(30000,28000,true)) == 28900);
    assert(uncapped[3] == 0);
    const uint32_t ratings[4] = {5000,6000,7000,12000};
    uint32_t rng = 123;
    for (unsigned n=0; n<100000; ++n) {
        uint16_t pwm[4], original[4];
        for (int j=0;j<4;++j) { rng=rng*1664525u+1013904223u; original[j]=pwm[j]=rng%4096; }
        rng=rng*1664525u+1013904223u;
        uint32_t budget=rng%36001;
        uint32_t estimate=power_limit_pwm(pwm,ratings,0,budget);
        assert(estimate<=budget);
        for (int j=0;j<4;++j) assert(pwm[j]<=original[j]);
    }
    uint16_t p[4]={4095,2048,1024,0};
    assert(power_limit_pwm(p,ratings,0,0)==0);
    for (int j=0;j<4;++j) assert(p[j]==0);
    /* Installed strip set: <=30 W with ALL channels fully on. Conservative
     * individual bounds must not count that same measurement four times. */
    const uint32_t coarse[4]={30000,30000,30000,30000};
    uint16_t full[4]={4095,4095,4095,4095};
    assert(power_limit_pwm(full,coarse,30000,30000)==30000);
    for (int j=0;j<4;++j) assert(full[j]==4095);
    uint16_t low_rgb[4]={81,81,81,4095};
    assert(power_limit_pwm(low_rgb,coarse,30000,30000)==30000);
    assert(low_rgb[0]==81 && low_rgb[1]==81 && low_rgb[2]==81 && low_rgb[3]==4095);
    assert(power_limit_pwm(full,coarse,30000,16000)==16000);
    for (int j=0;j<4;++j) assert(full[j]==2184);
    /* Individual measurements refine single-channel demand on smaller PSUs. */
    uint16_t white[4]={0,0,0,4095};
    assert(power_limit_pwm(white,ratings,30000,16000)==12000 && white[3]==4095);
    /* Physical-power invariant for unknown channel distribution: arbitrary
     * actual powers summing to <=30 W must fit every enforced source budget. */
    for (unsigned n=0;n<100000;++n) {
        uint16_t pwm[4], original[4];
        uint32_t actual[4], remaining=30000;
        for (int j=0;j<4;++j) {
            rng=rng*1664525u+1013904223u; original[j]=pwm[j]=rng%4096;
            rng=rng*1664525u+1013904223u; actual[j]=rng%(remaining+1); remaining-=actual[j];
        }
        rng=rng*1664525u+1013904223u;
        uint32_t budget=rng%36001;
        assert(power_limit_pwm(pwm,coarse,30000,budget)<=budget);
        uint64_t physical=0;
        for (int j=0;j<4;++j) {
            assert(pwm[j]<=original[j]);
            physical+=(uint64_t)pwm[j]*actual[j];
            if (budget>=30000) assert(pwm[j]==original[j]);
        }
        assert(physical<=(uint64_t)budget*4095);
    }
    uint16_t disabled[4]={4095,4095,4095,4095};
    assert(power_limit_pwm(disabled,coarse,30000,0)==0);
    for (int j=0;j<4;++j) assert(disabled[j]==0);
    /* Measured strip calibration: independent W fits the 2 A AUX supply;
     * RGB neutral white fits 12 V/3 A PD, but combined RGB+W must be capped. */
    const uint32_t calibrated[4]={9600,10200,9100,19000};
    uint32_t aux_budget=power_led_budget(24000,30000,2000,100);
    assert(aux_budget==22000);
    uint16_t calibrated_white[4]={0,0,0,4095};
    assert(power_limit_pwm(calibrated_white,calibrated,0,aux_budget)==19000);
    assert(calibrated_white[3]==4095);
    uint16_t calibrated_rgb[4]={4095,4095,4095,0};
    assert(power_limit_pwm(calibrated_rgb,calibrated,0,30000)==28900);
    for (int j=0;j<3;++j) assert(calibrated_rgb[j]==4095);
    uint16_t calibrated_all[4]={4095,4095,4095,4095};
    assert(power_limit_pwm(calibrated_all,calibrated,0,30000)<=30000);
    for (int j=0;j<4;++j) assert(calibrated_all[j]<4095 && calibrated_all[j]>2500);
    assert(power_led_budget(0,30000,2000,100)==0);
    puts("PD offer selection, current ceiling, power reserve and PWM budget: PASS");
}

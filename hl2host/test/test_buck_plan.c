// Host tests for the buck sync clock plan.

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "../main/buck_plan.h"

#define KEEP 30000u
#define WANT 100000u

// Brute force: nearest harmonic, from the harmonics themselves.
static double nearest(uint32_t dial, int div)
{
    double f = (double)BUCK_SRC_HZ / div, best = 1e18;
    for (int n = 1; n * f < 60e6; n++) {
        double d = dial > n * f ? dial - n * f : n * f - dial;
        if (d < best) {
            best = d;
        }
    }
    return dial < f && dial < best ? dial : best;
}

int main(void)
{
    // The ESP-IDF LEDC driver turns a frequency into a divider with 8
    // fraction bits, rounding (ledc_calculate_divisor). buck_clock_hz must
    // give back exactly div << 8: no fraction, so no jitter.
    for (int div = BUCK_DIV_MIN; div <= BUCK_DIV_MAX; div++) {
        uint64_t hz = buck_clock_hz(div), precision = 2;
        uint64_t div_param = ((80000000ull << 8) + hz * precision / 2) / (hz * precision);
        assert(div_param == (uint64_t)div << 8);
    }
    assert(buck_clock_hz(80) == 500000);

    // Distance against brute force, including dials right on a harmonic.
    for (uint32_t dial = 1000000; dial < 55000000; dial += 7919) {
        for (int div = BUCK_DIV_MIN; div <= BUCK_DIV_MAX; div += 3) {
            double want = nearest(dial, div);
            uint32_t got = buck_harmonic_distance_hz(dial, div);
            assert(got <= want + 0.001 && got + 1 > want - 0.001);
        }
    }
    assert(buck_harmonic_distance_hz(14000000, 80) == 0); // 28th harmonic of 500 kHz
    assert(buck_harmonic_distance_hz(14074000, 80) == 74000);

    // Every dial from 1.8 to 54 MHz gets a clock with its nearest harmonic
    // at least WANT away, close to 500 kHz when it can be. Except near 40 MHz:
    // every 40 MHz / div has a harmonic right there (as does the ESP32's own
    // crystal), and nothing is far enough. That's outside the HL2's bands.
    int worst_div_off = 0;
    for (uint32_t dial = 1800000; dial <= 54000000; dial += 1000) {
        if (dial > 39500000 && dial < 40500000) {
            continue;
        }
        int div = buck_pick_div(dial, -1, KEEP, WANT);
        assert(div >= BUCK_DIV_MIN && div <= BUCK_DIV_MAX);
        assert(buck_harmonic_distance_hz(dial, div) >= WANT);
        int off = div > BUCK_DIV_NOMINAL ? div - BUCK_DIV_NOMINAL : BUCK_DIV_NOMINAL - div;
        if (off > worst_div_off) {
            worst_div_off = off;
        }
    }

    // Hysteresis: tune across 20 m in 100 Hz steps as the firmware does.
    // Every harmonic stays at least KEEP from the dial, and the clock moves
    // only now and then.
    int div = buck_pick_div(14000000, -1, KEEP, WANT), changes = 0;
    for (uint32_t dial = 14000000; dial <= 14350000; dial += 100) {
        int next = buck_pick_div(dial, div, KEEP, WANT);
        if (next != div) {
            changes++;
            assert(buck_harmonic_distance_hz(dial, next) >= WANT);
        }
        div = next;
        assert(buck_harmonic_distance_hz(dial, div) >= KEEP);
    }
    assert(changes >= 1 && changes <= 4);

    // A divider out of range is never kept.
    assert(buck_pick_div(14074000, 7, KEEP, WANT) != 7);

    printf("buck plan: ok (pick stays within %d counts of 500 kHz; %d clock changes across 20 m)\n",
           worst_div_off, changes);
    return 0;
}

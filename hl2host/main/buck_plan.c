#include "buck_plan.h"

#include <stdlib.h>

uint32_t buck_clock_hz(int div) { return (BUCK_SRC_HZ + (uint32_t)div / 2) / (uint32_t)div; }

uint32_t buck_harmonic_distance_hz(uint32_t dial_hz, int div)
{
    // Harmonics sit at n x 40 MHz / div; scale everything by div to stay exact.
    uint64_t r = ((uint64_t)dial_hz * (uint64_t)div) % BUCK_SRC_HZ;
    uint64_t d = r < BUCK_SRC_HZ - r ? r : BUCK_SRC_HZ - r;
    return (uint32_t)(d / (uint64_t)div);
}

int buck_pick_div(uint32_t dial_hz, int cur_div, uint32_t keep_hz, uint32_t want_hz)
{
    if (cur_div >= BUCK_DIV_MIN && cur_div <= BUCK_DIV_MAX && buck_harmonic_distance_hz(dial_hz, cur_div) >= keep_hz) {
        return cur_div;
    }
    int best = -1, far = BUCK_DIV_NOMINAL;
    uint32_t far_d = 0;
    for (int div = BUCK_DIV_MIN; div <= BUCK_DIV_MAX; div++) {
        uint32_t d = buck_harmonic_distance_hz(dial_hz, div);
        if (d >= want_hz && (best < 0 || abs(div - BUCK_DIV_NOMINAL) < abs(best - BUCK_DIV_NOMINAL))) {
            best = div;
        }
        if (d > far_d) {
            far_d = d;
            far = div;
        }
    }
    return best >= 0 ? best : far;
}

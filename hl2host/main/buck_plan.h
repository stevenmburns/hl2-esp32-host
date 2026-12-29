#pragma once

// Where to put the 5 V buck's switching harmonics. The ESP32 clocks the
// buck's RT/SYNC pin from the LEDC: 80 MHz APB / (2 x div), a whole-number
// divide of the crystal-locked clock, so the clock has no jitter and every
// harmonic lands exactly where this plan says. Pure arithmetic: tested on the
// host.

#include <stdint.h>

#define BUCK_SRC_HZ 40000000u // LEDC clock / 2 (one-bit duty)
#define BUCK_DIV_MIN 40       // 1 MHz: higher costs switching loss
#define BUCK_DIV_MAX 100      // 400 kHz: lower raises L3's ripple current
#define BUCK_DIV_NOMINAL 80   // 500 kHz, the frequency R8 sets on its own

// The clock for div, rounded to whole hertz. Passing this to the LEDC driver
// gives back exactly div: its rounding error is far below one count.
uint32_t buck_clock_hz(int div);

// How far dial_hz is from the nearest harmonic of 40 MHz / div, in hertz
// (rounded down).
uint32_t buck_harmonic_distance_hz(uint32_t dial_hz, int div);

// Keep cur_div while its nearest harmonic is at least keep_hz from the dial.
// Otherwise choose the divider nearest the nominal 500 kHz whose nearest
// harmonic is at least want_hz away, or failing that the one that puts it
// farthest. want_hz above keep_hz means tuning doesn't flip the clock back
// and forth.
int buck_pick_div(uint32_t dial_hz, int cur_div, uint32_t keep_hz, uint32_t want_hz);

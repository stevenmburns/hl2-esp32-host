// Tuning state: VFO frequency and step size, driven by encoder detents and
// clicks. Pure C (no ESP-IDF) so it is unit tested on the host.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define TUNING_MIN_HZ 100000u   // HL2 tunes 0-38.4 MHz; its filters cover HF
#define TUNING_MAX_HZ 30000000u

typedef struct {
    uint32_t freq_hz;
    uint8_t step_idx; // index into the step table
} tuning_t;

// Clamps freq_hz into range; step_idx out of range becomes the 100 Hz step.
void tuning_init(tuning_t *t, uint32_t freq_hz, unsigned step_idx);
uint32_t tuning_step_hz(const tuning_t *t);
unsigned tuning_n_steps(void);

// Move by `detents` steps (negative = down). A frequency off the step grid
// first snaps to the grid in the direction of travel, so with a 1 kHz step
// 14.200.050 goes to 14.201.000 on +1 and 14.200.000 on -1. Stops at the
// band edges. Returns true if the frequency changed.
bool tuning_turn(tuning_t *t, int32_t detents);

// Next (larger) step size, wrapping from the largest back to the smallest.
void tuning_next_step(tuning_t *t);

// Encoder counts to detents with hysteresis: a detent is reported only when
// the count reaches the next multiple of counts_per_detent, measured from the
// last reported position, so contact bounce around a rest position cannot
// produce spurious steps.
typedef struct {
    int32_t base;         // count at the last reported detent
    int counts_per_detent;
} tuning_detent_t;

void tuning_detent_init(tuning_detent_t *d, int counts_per_detent, int32_t count);
// Returns the number of whole detents moved since the last call.
int32_t tuning_detent_update(tuning_detent_t *d, int32_t count);

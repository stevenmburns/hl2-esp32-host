#include "tuning.h"

static const uint32_t STEPS_HZ[] = {10, 100, 1000, 10000, 100000};
#define N_STEPS (sizeof(STEPS_HZ) / sizeof(STEPS_HZ[0]))
#define DEFAULT_STEP_IDX 1

static uint32_t clamp_freq(int64_t hz)
{
    return hz < TUNING_MIN_HZ ? TUNING_MIN_HZ : hz > TUNING_MAX_HZ ? TUNING_MAX_HZ : (uint32_t)hz;
}

void tuning_init(tuning_t *t, uint32_t freq_hz, unsigned step_idx)
{
    t->freq_hz = clamp_freq(freq_hz);
    t->step_idx = step_idx < N_STEPS ? (uint8_t)step_idx : DEFAULT_STEP_IDX;
}

uint32_t tuning_step_hz(const tuning_t *t)
{
    return STEPS_HZ[t->step_idx];
}

unsigned tuning_n_steps(void)
{
    return N_STEPS;
}

bool tuning_turn(tuning_t *t, int32_t detents)
{
    if (detents == 0) {
        return false;
    }
    int64_t step = STEPS_HZ[t->step_idx];
    int64_t f = t->freq_hz;
    int64_t below = f / step * step; // grid point at or below f
    if (detents > 0) {
        f = below + step * detents; // from off-grid, the first detent lands on the next grid point
    } else {
        int64_t above = below == f ? f : below + step;
        f = above + step * detents;
    }
    uint32_t nf = clamp_freq(f);
    bool changed = nf != t->freq_hz;
    t->freq_hz = nf;
    return changed;
}

void tuning_next_step(tuning_t *t)
{
    t->step_idx = (uint8_t)((t->step_idx + 1) % N_STEPS);
}

void tuning_detent_init(tuning_detent_t *d, int counts_per_detent, int32_t count)
{
    d->counts_per_detent = counts_per_detent > 0 ? counts_per_detent : 1;
    d->base = count;
}

int32_t tuning_detent_update(tuning_detent_t *d, int32_t count)
{
    int32_t diff = count - d->base;
    int32_t n = diff / d->counts_per_detent; // truncates toward zero: partial turns report nothing
    d->base += n * d->counts_per_detent;
    return n;
}

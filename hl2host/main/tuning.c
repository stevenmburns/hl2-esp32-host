#include "tuning.h"

#include <stddef.h>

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

void tuning_btn_init(tuning_btn_t *b, int poll_ms, int stable_polls, int long_ms)
{
    *b = (tuning_btn_t){.level = 1, .poll_ms = poll_ms, .stable_polls = stable_polls, .long_ms = long_ms};
}

tuning_btn_event_t tuning_btn_update(tuning_btn_t *b, int raw_level)
{
    tuning_btn_event_t ev = TUNING_BTN_NONE;
    if (raw_level == b->level) {
        b->stable = 0;
    } else if (++b->stable >= b->stable_polls) {
        b->level = raw_level;
        b->stable = 0;
        if (b->level == 0) {
            b->held_ms = 0;
            b->long_sent = false;
        } else if (!b->long_sent) {
            ev = TUNING_BTN_CLICK;
        }
    }
    if (b->level == 0 && !b->long_sent) {
        b->held_ms += b->poll_ms;
        if (b->held_ms >= b->long_ms) {
            b->long_sent = true;
            ev = TUNING_BTN_LONG;
        }
    }
    return ev;
}

bool tuning_btn_busy(const tuning_btn_t *b) { return b->stable != 0 || (b->level == 0 && !b->long_sent); }

// WSJT-X's default dial frequencies, HF only (the HL2's range here).
static const uint32_t k_ft8_dials[] = {1840000,  3573000,  5357000,  7074000,  10136000,
                                       14074000, 18100000, 21074000, 24915000, 28074000};
static const uint32_t k_ft4_dials[] = {3575000,  7047500,  10140000, 14080000,
                                       18104000, 21140000, 24919000, 28180000};

const char *radio_mode_name(radio_mode_t m)
{
    static const char *const names[] = {[RADIO_SSB] = "SSB", [RADIO_FT8] = "FT8", [RADIO_FT4] = "FT4"};
    return m < RADIO_N_MODES ? names[m] : "?";
}

static const uint32_t *dials(radio_mode_t m, int *n)
{
    if (m == RADIO_FT8) {
        *n = (int)(sizeof(k_ft8_dials) / sizeof(k_ft8_dials[0]));
        return k_ft8_dials;
    }
    if (m == RADIO_FT4) {
        *n = (int)(sizeof(k_ft4_dials) / sizeof(k_ft4_dials[0]));
        return k_ft4_dials;
    }
    *n = 0;
    return NULL;
}

int radio_dial_count(radio_mode_t m)
{
    int n;
    dials(m, &n);
    return n;
}

uint32_t radio_dial_hz(radio_mode_t m, int i)
{
    int n;
    const uint32_t *d = dials(m, &n);
    return (i >= 0 && i < n) ? d[i] : 0;
}

int radio_dial_nearest(radio_mode_t m, uint32_t hz)
{
    int n, best = 0;
    const uint32_t *d = dials(m, &n);
    for (int i = 1; i < n; i++) {
        uint32_t db = d[best] > hz ? d[best] - hz : hz - d[best];
        uint32_t di = d[i] > hz ? d[i] - hz : hz - d[i];
        if (di < db) {
            best = i;
        }
    }
    return best;
}

uint32_t radio_dial_hop(radio_mode_t m, uint32_t hz, int32_t detents)
{
    int n = radio_dial_count(m);
    if (n == 0) {
        return hz;
    }
    int64_t i = (int64_t)radio_dial_nearest(m, hz) + detents;
    i = i < 0 ? 0 : i >= n ? n - 1 : i;
    return radio_dial_hz(m, (int)i);
}

static const struct {
    const char *name;
    uint32_t lo, hi, ssb; // edges and the first-visit frequency
} k_bands[RADIO_N_BANDS] = {
    {"160m", 1800000, 2000000, 1900000},    {"80m", 3500000, 4000000, 3800000},
    {"40m", 7000000, 7300000, 7200000},     {"30m", 10100000, 10150000, 10120000},
    {"20m", 14000000, 14350000, 14200000},  {"17m", 18068000, 18168000, 18130000},
    {"15m", 21000000, 21450000, 21300000},  {"12m", 24890000, 24990000, 24950000},
    {"10m", 28000000, 29700000, 28400000},
};

const char *radio_band_name(int i)
{
    return (i >= 0 && i < RADIO_N_BANDS) ? k_bands[i].name : "";
}

int radio_band_of(uint32_t hz)
{
    for (int i = 0; i < RADIO_N_BANDS; i++) {
        if (hz >= k_bands[i].lo && hz <= k_bands[i].hi) {
            return i;
        }
    }
    return -1;
}

void band_mem_init(band_mem_t *m)
{
    for (int i = 0; i < RADIO_N_BANDS; i++) {
        m->hz[i] = k_bands[i].ssb;
    }
}

void band_mem_note(band_mem_t *m, uint32_t hz)
{
    int b = radio_band_of(hz);
    if (b >= 0) {
        m->hz[b] = hz;
    }
}

uint32_t band_mem_hop(const band_mem_t *m, uint32_t hz, int32_t detents)
{
    int b = radio_band_of(hz);
    int64_t i;
    if (b >= 0) {
        i = (int64_t)b + detents;
    } else if (detents == 0) {
        return hz;
    } else {
        int above = 0; // first band starting above hz
        while (above < RADIO_N_BANDS && k_bands[above].lo < hz) {
            above++;
        }
        i = detents > 0 ? (int64_t)above + detents - 1 : (int64_t)above + detents;
    }
    i = i < 0 ? 0 : i >= RADIO_N_BANDS ? RADIO_N_BANDS - 1 : i;
    return m->hz[i];
}

int tuning_knob(int v, int32_t detents, int step, int lo, int hi)
{
    int64_t x = (int64_t)v + (int64_t)detents * step;
    return x < lo ? lo : x > hi ? hi : (int)x;
}

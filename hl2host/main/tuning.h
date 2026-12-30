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

// Push button: debounced press/release, told apart as a short click (on
// release) or a long press (as soon as it has been held long_ms).
typedef enum { TUNING_BTN_NONE, TUNING_BTN_CLICK, TUNING_BTN_LONG } tuning_btn_event_t;

typedef struct {
    int level;     // debounced level: 1 released, 0 pressed (switch to ground)
    int stable;    // polls the raw level has disagreed with `level`
    int held_ms;   // time pressed so far
    bool long_sent;
    int poll_ms, stable_polls, long_ms;
} tuning_btn_t;

void tuning_btn_init(tuning_btn_t *b, int poll_ms, int stable_polls, int long_ms);
// Call every poll_ms with the raw pin level.
tuning_btn_event_t tuning_btn_update(tuning_btn_t *b, int raw_level);
// True while the button still needs polls without a new edge: a level change
// being debounced, or a press not yet long enough to count as long.
bool tuning_btn_busy(const tuning_btn_t *b);

// Operating modes, and the FT8/FT4 dial frequencies (USB) per band.
typedef enum { RADIO_SSB, RADIO_FT8, RADIO_FT4, RADIO_N_MODES } radio_mode_t;

const char *radio_mode_name(radio_mode_t m);
// Number of dial frequencies for m (0 for SSB) and the i-th, ascending.
int radio_dial_count(radio_mode_t m);
uint32_t radio_dial_hz(radio_mode_t m, int i);
// Index of the dial frequency nearest hz.
int radio_dial_nearest(radio_mode_t m, uint32_t hz);
// Move `detents` dial frequencies from the one nearest hz, stopping at the
// ends; returns the new frequency.
uint32_t radio_dial_hop(radio_mode_t m, uint32_t hz, int32_t detents);

// Amateur bands for the band knob (no 60 m: it is channelised and USB,
// unlike the rest of the low bands). Each band remembers the last frequency
// tuned in it; the first visit lands on a typical SSB frequency.
#define RADIO_N_BANDS 9

typedef struct {
    uint32_t hz[RADIO_N_BANDS];
} band_mem_t;

const char *radio_band_name(int i); // "160m" .. "10m"
// Index of the band containing hz, or -1 outside every band.
int radio_band_of(uint32_t hz);
void band_mem_init(band_mem_t *m);
// Remember hz as the last frequency of its band (ignored outside the bands).
void band_mem_note(band_mem_t *m, uint32_t hz);
// Move `detents` bands from the one containing hz (from outside the bands,
// the first band in the direction of travel counts as one), stopping at the
// ends; returns the remembered frequency there.
uint32_t band_mem_hop(const band_mem_t *m, uint32_t hz, int32_t detents);

// Add detents * step to v and clamp to [lo, hi]: for volume and gain knobs.
int tuning_knob(int v, int32_t detents, int step, int lo, int hi);

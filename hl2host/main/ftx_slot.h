// Slot capture for FT8/FT4: cuts the continuous receive audio into
// buffers that start on UTC slot boundaries. Pure C.
//
// The producer (the radio task) pushes audio with the wall-clock time at
// which it arrived. Samples come from the HL2's clock and arrive in bursts,
// so each sample's time is estimated from a running sample count, anchored
// to wall-clock time by a slow filter; a jump of more than half a second
// (lost stream, clock step) re-anchors.
//
// When a slot's capture length is reached the buffer is handed to the
// consumer (the decode task) without copying: there are two buffers, and
// the producer fills the one the consumer does not hold. If the consumer
// still holds the other buffer at hand-over time, the new slot is dropped.
#pragma once

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    float *buf[2];
    int cap;        // samples per buffer
    int rate;       // samples per second; must divide 1e6
    int64_t dt_us;  // 1e6 / rate
    int64_t slot_us;
    int capture_n;  // samples captured from each slot's start
    int max_late_n; // a slot first seen later than this into it is skipped
    // Timing: estimated wall-clock time of the next sample.
    bool anchored;
    int64_t t_next_us;
    int64_t tau_us; // anchor filter time constant
    // Filling.
    int w;        // buffer being filled
    int64_t slot; // slot being filled (time / slot_us), or INT64_MIN
    int pos;      // next write position in buf[w]
    bool idle;    // not capturing until the next slot starts
    // Hand-over.
    atomic_int held;   // buffer the consumer holds, or -1
    int64_t held_slot; // its slot number
    uint32_t captured, dropped, skipped, reanchored;
} ftx_slot_t;

// b0 and b1 hold cap samples each.
void ftx_slot_init(ftx_slot_t *s, float *b0, float *b1, int cap, int rate);
// Slot length and how much of each slot to capture (<= cap / rate seconds).
// Restarts capture: the slot in progress is abandoned.
void ftx_slot_set_period(ftx_slot_t *s, double slot_s, double capture_s);
// Forget the time anchor and the slot in progress (stream restarted).
void ftx_slot_reset(ftx_slot_t *s);

// Producer. now_us is the wall-clock time (microseconds since the epoch) at
// which the last of the n samples arrived. Returns true if a slot was handed
// over during this call.
bool ftx_slot_push(ftx_slot_t *s, const float *x, int n, int64_t now_us);

// Consumer: the held buffer's index (its capture_n samples are in buf[i])
// and slot number, or -1 if none is waiting. release() hands it back.
int ftx_slot_take(ftx_slot_t *s, int64_t *slot);
void ftx_slot_release(ftx_slot_t *s);

#include "ftx_slot.h"

#include <string.h>

#define REANCHOR_US 500000 // timing error beyond which the anchor is reset
#define TAU_US 10000000    // anchor filter: 10 s, so 30 ms arrival bursts average out
#define MAX_LATE_S 1.0     // FT8/FT4 signals start 0.5 s in; ft8_lib looks back 1.6 s

void ftx_slot_init(ftx_slot_t *s, float *b0, float *b1, int cap, int rate)
{
    memset(s, 0, sizeof(*s));
    s->buf[0] = b0;
    s->buf[1] = b1;
    s->cap = cap;
    s->rate = rate;
    s->dt_us = 1000000 / rate;
    s->tau_us = TAU_US;
    atomic_init(&s->held, -1);
    ftx_slot_set_period(s, 15.0, 14.0);
}

static void restart_slot(ftx_slot_t *s)
{
    s->slot = INT64_MIN;
    s->idle = true;
}

void ftx_slot_set_period(ftx_slot_t *s, double slot_s, double capture_s)
{
    s->slot_us = (int64_t)(slot_s * 1e6 + 0.5);
    int n = (int)(capture_s * s->rate + 0.5);
    s->capture_n = n > s->cap ? s->cap : n;
    s->max_late_n = (int)(MAX_LATE_S * s->rate);
    restart_slot(s);
}

void ftx_slot_reset(ftx_slot_t *s)
{
    s->anchored = false;
    restart_slot(s);
}

static int64_t floor_div(int64_t a, int64_t b)
{
    int64_t q = a / b;
    return (a % b != 0 && (a < 0) != (b < 0)) ? q - 1 : q;
}

static void hand_over(ftx_slot_t *s)
{
    if (atomic_load_explicit(&s->held, memory_order_acquire) == -1) {
        s->held_slot = s->slot;
        atomic_store_explicit(&s->held, s->w, memory_order_release);
        s->w ^= 1;
        s->captured++;
    } else {
        s->dropped++; // the consumer is still busy; reuse this buffer
    }
}

bool ftx_slot_push(ftx_slot_t *s, const float *x, int n, int64_t now_us)
{
    if (n <= 0) {
        return false;
    }
    // Time of x[0] if the anchor is right, and how far off the arrival is.
    int64_t span = (int64_t)(n - 1) * s->dt_us;
    int64_t err = now_us - (s->t_next_us + span);
    if (!s->anchored || err > REANCHOR_US || err < -REANCHOR_US) {
        if (s->anchored) {
            s->reanchored++;
        }
        s->anchored = true;
        s->t_next_us = now_us - span;
        restart_slot(s); // samples around a jump can't be placed reliably
    } else {
        // First-order filter, weighted by the time this chunk covers.
        s->t_next_us += err * ((int64_t)n * s->dt_us) / s->tau_us;
    }

    bool handed = false;
    int64_t t = s->t_next_us;
    for (int i = 0; i < n; i++, t += s->dt_us) {
        int64_t slot = floor_div(t, s->slot_us);
        if (slot != s->slot) {
            // A new slot: capture it if it started recently enough, padding
            // the samples before this one with silence.
            s->slot = slot;
            int64_t into = t - slot * s->slot_us;
            int off = (int)(into / s->dt_us);
            if (off > s->max_late_n) {
                s->idle = true;
                s->skipped++;
            } else {
                s->idle = false;
                memset(s->buf[s->w], 0, sizeof(float) * (size_t)off);
                s->pos = off;
            }
        }
        if (s->idle) {
            continue;
        }
        s->buf[s->w][s->pos++] = x[i];
        if (s->pos >= s->capture_n) {
            hand_over(s);
            handed = true;
            s->idle = true;
        }
    }
    s->t_next_us = t;
    return handed;
}

int ftx_slot_take(ftx_slot_t *s, int64_t *slot)
{
    int i = atomic_load_explicit(&s->held, memory_order_acquire);
    if (i >= 0 && slot) {
        *slot = s->held_slot;
    }
    return i;
}

void ftx_slot_release(ftx_slot_t *s) { atomic_store_explicit(&s->held, -1, memory_order_release); }

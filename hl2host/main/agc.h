// Audio AGC: peak envelope with instant attack, a hang time, then
// exponential decay. Because the envelope takes each new peak before the
// gain is applied to it, the output never exceeds the target. Pure C.
#pragma once

typedef struct {
    float target;  // output peak level, full scale = 1.0
    float min_env; // target / max_gain: quieter input gets max_gain
    float decay;   // per-sample envelope factor once the hang time is over
    int hang, hang_left;
    float env;
} agc_t;

// fs: sample rate; target: output peak (e.g. 0.5); max_gain_db: gain for
// weak signals and noise; hang_ms then decay_db_per_s once a peak passes.
void agc_init(agc_t *a, float fs, float target, float max_gain_db, float hang_ms, float decay_db_per_s);

// In place, no delay.
void agc_process(agc_t *a, float *x, int n);

// Current gain in dB (for display or logging).
float agc_gain_db(const agc_t *a);

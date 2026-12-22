// Fractional-ratio resampler (e.g. 8 kHz -> 48 kHz) whose ratio can be
// trimmed continuously, plus the controller that trims it to keep an output
// FIFO at a target fill: the HL2's clock paces the input, the audio device's
// clock paces the output, and the two differ by tens of ppm. Pure C.
#pragma once

#include <stdint.h>

#define RS_TAPS 16    // input samples per output: 70 dB image rejection
#define RS_PHASES 64  // filter table resolution; linear interpolation between rows

typedef struct {
    float table[(RS_PHASES + 1) * RS_TAPS];
    float line[2 * RS_TAPS]; // doubled delay line, newest first from pos
    int pos;
    // Fixed point, 32 fractional bits: the S3 FPU has no double precision.
    uint64_t mu;   // time of the next output within the current input interval
    uint64_t step; // input samples per output sample
    double nominal;
} resamp_t;

// in_rate / out_rate fixes the nominal step. For upsampling or ratios near
// 1 only (in_rate <= out_rate * 1.01): the -6 dB cutoff is the input's
// Nyquist frequency, so upsampling images are removed, but 16 taps cannot
// make the much lower cutoff that heavy downsampling would need.
void resamp_init(resamp_t *r, double in_rate, double out_rate);

// Trim the rate: ppm > 0 consumes input faster (fewer outputs per input).
void resamp_set_trim_ppm(resamp_t *r, double ppm);

// Consume all n_in samples; write up to out_cap outputs, return how many.
// About n_in / step are produced, so size out_cap for that plus 2.
int resamp_process(resamp_t *r, const float *in, int n_in, float *out, int out_cap);

// ---- Drift control ---------------------------------------------------------

typedef struct {
    double target;      // FIFO fill to hold, in output samples
    double avg;         // smoothed fill
    double avg_tau;     // smoothing time constant, s
    double kp, ki;      // ppm per sample of error, ppm per sample-second
    double integ;       // integral term, ppm
    double limit_ppm;
    double ppm;         // last output
} drift_ctl_t;

// out_rate: FIFO drain rate; target: fill to hold; avg_s: smoothing of the
// fill; settle_s: loop time constant (roughly); limit_ppm: clamp.
//
// A rate can only be measured to (arrival jitter / averaging time): WiFi
// bunches packets by tens of ms, so the loop must be slow (a minute) to keep
// pitch wobble small, and the FIFO deep enough to ride out the bunching.
void drift_ctl_init(drift_ctl_t *c, double out_rate, double target, double avg_s, double settle_s,
                    double limit_ppm);

// Call after each input block with the FIFO fill and the seconds since the
// last call; returns the trim to pass to resamp_set_trim_ppm.
double drift_ctl_update(drift_ctl_t *c, double fill, double dt);

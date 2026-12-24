// Subtract decoded FT8/FT4 signals from slot audio, so a second pass can
// decode what they covered.
//
// A decoded message is re-encoded to its tones and resynthesised as a unit
// GFSK waveform c(t). Its frequency and start time are refined (the
// decoder's are on a 3.125 Hz / 80 ms grid for FT8), then the signal's
// complex amplitude A(t) is estimated by low-pass filtering audio * conj(c)
// (so fading and slow drift are followed), and Re(A c) is subtracted.
#pragma once

#include <stdint.h>

#include "ftx_rx.h"

typedef struct ftx_sub ftx_sub_t;

// max_samples: the longest audio buffer that will be passed in.
ftx_sub_t *ftx_sub_create(int sample_rate, int max_samples);
void ftx_sub_free(ftx_sub_t *s);

// Subtract one signal from audio[0..n). tones: nn symbols (79 FT8, 105
// FT4); *f0_hz: frequency of tone 0; *t0_s: start of the first symbol,
// seconds from audio[0]. Both are refined and updated. Returns 0, or -1
// (nothing subtracted) if the message does not fit the buffers.
int ftx_subtract(ftx_sub_t *s, ftx_proto_t proto, float *audio, int n, const uint8_t *tones, int nn, float *f0_hz,
                 float *t0_s);

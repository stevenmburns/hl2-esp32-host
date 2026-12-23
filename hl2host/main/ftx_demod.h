// Fine demodulation of one FT8/FT4 candidate. Pure C.
//
// ft8_lib reads a candidate's tones off the slot's waterfall, on a grid of
// half a tone spacing by half a symbol, with a two-symbol window: a
// candidate can be 1.6 Hz and 40 ms (FT8) away from the signal, and its
// tones then pick up the neighbouring bins and symbols, which on a crowded
// band hold other signals. Here the candidate is instead
//   1. moved to baseband: the slot's spectrum (one FFT, per pass) is cut to
//      the signal's band and transformed back at a low rate;
//   2. aligned: the frequency and start time with the most energy in the
//      sync tones, searched finely around the candidate's;
//   3. demodulated: each symbol's tone energies over exactly that symbol,
//      turned into bit likelihoods and LDPC-decoded.
#pragma once

#include <stdbool.h>

#include <ft8/message.h>

#include "ftx_rx.h"

typedef struct ftx_demod ftx_demod_t;

// For slots of up to max_s seconds at sample_rate. NULL if out of memory or
// if the rate gives no whole number of baseband samples per symbol.
ftx_demod_t *ftx_demod_create(int sample_rate, float max_s);
void ftx_demod_free(ftx_demod_t *d);

// The slot's audio (n samples from its start): computes its spectrum.
void ftx_demod_load(ftx_demod_t *d, const float *audio, int n);

// Decode near f0_hz (lowest tone) and t0_s (start of the first symbol, from
// the start of the audio). On success fills msg and the refined f0 and t0.
bool ftx_demod_decode(ftx_demod_t *d, ftx_proto_t proto, float f0_hz, float t0_s, int ldpc_iterations,
                      ftx_message_t *msg, float *f0_out, float *t0_out, int *ldpc_errors);

// Experimental: bit metric (-1, the default: 0 for FT8, 1 for FT4; 0: dB
// differences, as ft8_lib; 1: amplitude differences; 2: log-likelihoods
// against the noise, times scale; 3: those, rescaled like 0).
void ftx_demod_set_metric(int metric, float scale);

// Experimental: ordered-statistics decoding (ftx_osd.h) when belief
// propagation fails, at this depth (0: off, the default); a result is kept
// if its distance is at most max_dist of the total |LLR|, and its CRC holds.
void ftx_demod_set_osd(int depth, int pairs, float max_dist);

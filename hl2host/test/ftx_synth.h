// Test signal generator for FT8/FT4: GFSK-modulated messages with exact
// frequency, start time and SNR. Shared by test_ftx.c and ftx_bench.c.
#pragma once

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <ft8/constants.h>
#include <ft8/encode.h>
#include <ft8/message.h>

#include "ftx_rx.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// Gaussian frequency pulse for GFSK: a 1-symbol rectangle smoothed by a
// Gaussian of bandwidth-time product bt (2.0 for FT8, 1.0 for FT4).
static inline double synth_pulse(double t, double bt)
{
    const double k = M_PI * sqrt(2.0 / log(2.0));
    return 0.5 * (erf(k * bt * (t + 0.5)) - erf(k * bt * (t - 0.5)));
}

// Encode text to tones; returns the tone count (79 or 105), 0 on error.
static inline int synth_tones(ftx_proto_t proto, const char *text, uint8_t *tones)
{
    ftx_message_t msg;
    ftx_message_init(&msg);
    if (ftx_message_encode(&msg, NULL, text) != FTX_MESSAGE_RC_OK) {
        return 0;
    }
    if (proto == FTX_FT4) {
        ft4_encode(msg.payload, tones);
        return FT4_NN;
    }
    ft8_encode(msg.payload, tones);
    return FT8_NN;
}

// Instantaneous phase increment of a GFSK message, per sample at rate fs.
// dphi must hold nn * sps samples; the tones' first symbol is centred on
// f0 + tone * spacing.
static inline void synth_dphi(const uint8_t *tones, int nn, double f0, double spacing, double bt, int sps, double fs,
                       double *dphi)
{
    int n = nn * sps;
    for (int i = 0; i < n; i++) {
        double t = (i + 0.5) / sps; // in symbols
        double f = f0;
        int s0 = (int)t - 2, s1 = (int)t + 2;
        for (int s = s0; s <= s1; s++) {
            // Repeat the first and last tones beyond the ends.
            int ts = s < 0 ? tones[0] : s >= nn ? tones[nn - 1] : tones[s];
            f += spacing * ts * synth_pulse(t - s - 0.5, bt);
        }
        // The pulse sums to 1 across all symbols; the 5 used capture all
        // but ~1e-9 of it at bt >= 1.
        dphi[i] = 2.0 * M_PI * f / fs;
    }
}

typedef struct {
    ftx_proto_t proto;
    const char *text;
    double freq_hz; // audio frequency of tone 0; negative = opposite sideband
    double dt_s;    // start time minus 0.5 s
    double snr_db;  // in 2500 Hz
} synth_msg_t;

// Gaussian noise (Box-Muller) from a small LCG, so runs are repeatable.
typedef struct {
    uint64_t s;
    int have;
    double spare;
} synth_rng_t;

static inline double synth_uniform(synth_rng_t *r)
{
    r->s = r->s * 6364136223846793005ull + 1442695040888963407ull;
    return ((r->s >> 11) + 0.5) * (1.0 / 9007199254740992.0);
}

static inline double synth_gauss(synth_rng_t *r)
{
    if (r->have) {
        r->have = 0;
        return r->spare;
    }
    double u = synth_uniform(r), v = synth_uniform(r);
    double m = sqrt(-2.0 * log(u));
    r->spare = m * sin(2.0 * M_PI * v);
    r->have = 1;
    return m * cos(2.0 * M_PI * v);
}

// Add a message to complex baseband x (n samples at fs, I/Q interleaved,
// doubles) relative to a noise of total power noise_pow over fs.
static inline void synth_add_iq(double *x, int n, double fs, const synth_msg_t *m, double noise_pow)
{
    uint8_t tones[FT4_NN];
    int nn = synth_tones(m->proto, m->text, tones);
    if (nn == 0) {
        abort();
    }
    double period = m->proto == FTX_FT4 ? FT4_SYMBOL_PERIOD : FT8_SYMBOL_PERIOD;
    double bt = m->proto == FTX_FT4 ? 1.0 : 2.0;
    int sps = (int)lround(fs * period);
    double *dphi = malloc(sizeof(double) * (size_t)nn * sps);
    double f0 = m->freq_hz;
    // On the opposite sideband the tones still go up in audio frequency,
    // so in I/Q they go down.
    double spacing = (f0 < 0 ? -1.0 : 1.0) / period;
    synth_dphi(tones, nn, f0, spacing, bt, sps, fs, dphi);
    double amp = sqrt(noise_pow * 2500.0 / fs * pow(10.0, m->snr_db / 10.0));
    int start = (int)lround((0.5 + m->dt_s) * fs);
    double ph = 0.0;
    int ramp = sps / 8;
    for (int i = 0; i < nn * sps; i++) {
        int k = start + i;
        double env = 1.0;
        if (i < ramp) {
            env = 0.5 * (1.0 - cos(M_PI * i / ramp));
        } else if (i >= nn * sps - ramp) {
            env = 0.5 * (1.0 - cos(M_PI * (nn * sps - 1 - i) / ramp));
        }
        if (k >= 0 && k < n) {
            x[2 * k] += amp * env * cos(ph);
            x[2 * k + 1] += amp * env * sin(ph);
        }
        ph = fmod(ph + dphi[i], 2.0 * M_PI);
    }
    free(dphi);
}

// Same for real audio: a real tone a*cos has power a^2/2; noise of total
// power noise_pow spreads over 0..fs/2.
static inline void synth_add_audio(float *x, int n, double fs, const synth_msg_t *m, double noise_pow)
{
    uint8_t tones[FT4_NN];
    int nn = synth_tones(m->proto, m->text, tones);
    if (nn == 0) {
        abort();
    }
    double period = m->proto == FTX_FT4 ? FT4_SYMBOL_PERIOD : FT8_SYMBOL_PERIOD;
    double bt = m->proto == FTX_FT4 ? 1.0 : 2.0;
    int sps = (int)lround(fs * period);
    double *dphi = malloc(sizeof(double) * (size_t)nn * sps);
    synth_dphi(tones, nn, m->freq_hz, 1.0 / period, bt, sps, fs, dphi);
    double amp = sqrt(2.0 * noise_pow * 2500.0 / (fs / 2.0) * pow(10.0, m->snr_db / 10.0));
    int start = (int)lround((0.5 + m->dt_s) * fs);
    double ph = 0.0;
    int ramp = sps / 8;
    for (int i = 0; i < nn * sps; i++) {
        int k = start + i;
        double env = 1.0;
        if (i < ramp) {
            env = 0.5 * (1.0 - cos(M_PI * i / ramp));
        } else if (i >= nn * sps - ramp) {
            env = 0.5 * (1.0 - cos(M_PI * (nn * sps - 1 - i) / ramp));
        }
        if (k >= 0 && k < n) {
            x[k] += (float)(amp * env * cos(ph));
        }
        ph = fmod(ph + dphi[i], 2.0 * M_PI);
    }
    free(dphi);
}

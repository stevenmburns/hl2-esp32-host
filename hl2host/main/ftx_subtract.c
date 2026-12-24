#include "ftx_subtract.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <ft8/constants.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// Everything per sample or per block is single precision: the ESP32-S3's
// FPU has no double, and its trig is slow, so phases are carried by
// complex rotation (renormalised once a block) rather than recomputed.
//
// Work is done on blocks of BLK samples. A symbol is a whole number of
// blocks at 8 and 12 kHz for both modes (FT8 1280 / 1920 samples, FT4
// 384 / 576).
#define BLK 32
#define SEG 8 // reference: deviation updated every SEG samples

// Amplitude estimate: a triangular low-pass ENV_SYMBOLS symbols either side.
#define ENV_SYMBOLS 1

// Search: start time within +-SEARCH_T_SYM symbols, frequency within
// +-SEARCH_F_STEPS / SEARCH_F_DIV tone spacings (the decoder's grid is half
// a symbol and half a spacing).
#define SEARCH_T_SYM 0.3f
#define SEARCH_F_DIV 32
#define SEARCH_F_STEPS 8

typedef struct {
    float r, i;
} cpx_t;

static inline cpx_t cmul(cpx_t a, cpx_t b) { return (cpx_t){a.r * b.r - a.i * b.i, a.r * b.i + a.i * b.r}; }
static inline cpx_t cexpj(double ph) { return (cpx_t){(float)cos(ph), (float)sin(ph)}; }

// Pull a rotating phasor back to unit magnitude (one Newton step).
static inline cpx_t renorm(cpx_t a)
{
    float k = 1.5f - 0.5f * (a.r * a.r + a.i * a.i);
    return (cpx_t){a.r * k, a.i * k};
}

typedef struct {
    int sps;       // samples per symbol
    int m;         // blocks per symbol
    int n_tones;   // 8 or 4
    int nn;        // symbols
    float spacing; // Hz
    float *pseg;   // 3 * sps / SEG: frequency pulse centred on its symbol, mean per segment
} sub_mode_t;

struct ftx_sub {
    float rate;
    sub_mode_t mode[2];
    int max_blocks;
    cpx_t *zb;  // per-block correlation (search: with tone 0; then the full reference)
    cpx_t *acc; // search: prefix sums
    cpx_t *env; // per-block amplitude
};

static double gfsk_pulse(double t, double bt)
{
    const double k = M_PI * sqrt(2.0 / log(2.0));
    return 0.5 * (erf(k * bt * (t + 0.5)) - erf(k * bt * (t - 0.5)));
}

static int mode_init(sub_mode_t *md, float rate, ftx_proto_t proto)
{
    const float period = proto == FTX_FT4 ? FT4_SYMBOL_PERIOD : FT8_SYMBOL_PERIOD;
    const double bt = proto == FTX_FT4 ? 1.0 : 2.0;
    md->sps = (int)lroundf(rate * period);
    if (md->sps % BLK != 0) {
        return -1;
    }
    md->m = md->sps / BLK;
    md->n_tones = proto == FTX_FT4 ? 4 : 8;
    md->nn = proto == FTX_FT4 ? FT4_NN : FT8_NN;
    md->spacing = 1.0f / period;
    md->pseg = malloc(sizeof(float) * 3 * (size_t)(md->sps / SEG));
    if (!md->pseg) {
        return -1;
    }
    for (int q = 0; q < 3 * md->sps / SEG; q++) {
        double sum = 0;
        for (int j = 0; j < SEG; j++) {
            sum += gfsk_pulse((q * SEG + j + 0.5) / md->sps - 1.5, bt);
        }
        md->pseg[q] = (float)(sum / SEG);
    }
    return 0;
}

ftx_sub_t *ftx_sub_create(int sample_rate, int max_samples)
{
    ftx_sub_t *s = calloc(1, sizeof(*s));
    if (!s) {
        return NULL;
    }
    s->rate = (float)sample_rate;
    if (mode_init(&s->mode[FTX_FT8], s->rate, FTX_FT8) || mode_init(&s->mode[FTX_FT4], s->rate, FTX_FT4)) {
        ftx_sub_free(s);
        return NULL;
    }
    s->max_blocks = max_samples / BLK + 2 * s->mode[FTX_FT8].m + 2;
    s->zb = malloc(sizeof(cpx_t) * (size_t)s->max_blocks);
    s->acc = malloc(sizeof(cpx_t) * ((size_t)s->max_blocks + 1));
    s->env = malloc(sizeof(cpx_t) * (size_t)s->max_blocks);
    if (!s->zb || !s->acc || !s->env) {
        ftx_sub_free(s);
        return NULL;
    }
    return s;
}

void ftx_sub_free(ftx_sub_t *s)
{
    if (!s) {
        return;
    }
    free(s->mode[0].pseg);
    free(s->mode[1].pseg);
    free(s->zb);
    free(s->acc);
    free(s->env);
    free(s);
}

static inline float sample_at(const float *audio, int n, int i) { return i >= 0 && i < n ? audio[i] : 0.0f; }

// ---- Search -----------------------------------------------------------------
// The audio is mixed down by f0 (tone 0) and summed per block: zb[b], blocks
// from sample r0. Tone m then sits at m * spacing in zb; a trial frequency
// offset df and start r0 + tau * BLK score
//     sum_k |sum_{blocks q of symbol k} zb[q] e^{-j 2 pi (tone_k spacing + df) t_q}|^2,
// each symbol's energy at its tone, coherent within the symbol (t_q a
// block's centre). Rotating by the block centre stands in for rotating each
// sample, and GFSK smoothing is ignored: both move the score, not its peak.

static void mix_blocks(const ftx_sub_t *s, const float *audio, int n, int r0, int nb, double f, cpx_t *zb)
{
    const cpx_t w = cexpj(-2.0 * M_PI * f / s->rate);
    cpx_t ph = cexpj(-2.0 * M_PI * fmod(f * r0 / s->rate, 1.0));
    for (int b = 0; b < nb; b++) {
        const int i0 = r0 + b * BLK;
        cpx_t acc = {0, 0};
        if (i0 >= 0 && i0 + BLK <= n) {
            const float *x = audio + i0;
            for (int j = 0; j < BLK; j++) {
                acc.r += x[j] * ph.r;
                acc.i += x[j] * ph.i;
                ph = cmul(ph, w);
            }
        } else {
            for (int j = 0; j < BLK; j++) {
                float x = sample_at(audio, n, i0 + j);
                acc.r += x * ph.r;
                acc.i += x * ph.i;
                ph = cmul(ph, w);
            }
        }
        zb[b] = acc;
        ph = renorm(ph);
    }
}

static void search(ftx_sub_t *s, const sub_mode_t *md, const float *audio, int n, const uint8_t *tones, double f0,
                   int s0, double *best_f, int *best_s0)
{
    const int r_blocks = (int)ceilf(SEARCH_T_SYM * md->m);
    const int n_tau = 2 * r_blocks + 1;
    const int r0 = s0 - r_blocks * BLK;
    const int nb = md->nn * md->m + 2 * r_blocks;
    *best_f = f0;
    *best_s0 = s0;
    if (n_tau > 64 || nb > s->max_blocks) {
        return;
    }
    mix_blocks(s, audio, n, r0, nb, f0, s->zb);

    // Per symbol k (tone t), the window of its m blocks starting at block
    // p = k m + tau, rotated by f = t spacing + df:
    //     G(p) = sum_{q<m} zb[p + q] W^q,  W = e^{-j 2 pi f BLK / rate}.
    // |G| is the symbol's energy (the window's absolute phase drops out),
    // and a sliding DFT steps p by one block in O(1):
    //     G(p + 1) = (G(p) - zb[p]) W^-1 + zb[p + m] W^(m - 1).
    float best = -1.0f;
    const double blk_s = BLK / (double)s->rate;
    const int m = md->m;
    for (int q = -SEARCH_F_STEPS; q <= SEARCH_F_STEPS; q++) {
        const double df = (double)q * md->spacing / SEARCH_F_DIV;
        float score[64] = {0};
        cpx_t w[8], winv[8], wm1[8];
        for (int t = 0; t < md->n_tones; t++) {
            const double f = t * md->spacing + df;
            w[t] = cexpj(-2.0 * M_PI * f * blk_s);
            winv[t] = cexpj(2.0 * M_PI * f * blk_s);
            wm1[t] = cexpj(-2.0 * M_PI * f * blk_s * (m - 1));
        }
        for (int k = 0; k < md->nn; k++) {
            const int t = tones[k];
            const cpx_t *z = s->zb + k * m;
            cpx_t g = {0, 0}, ph = {1, 0};
            for (int j = 0; j < m; j++) {
                cpx_t v = cmul(z[j], ph);
                g.r += v.r;
                g.i += v.i;
                ph = cmul(ph, w[t]);
            }
            for (int tau = 0;; tau++) {
                score[tau] += g.r * g.r + g.i * g.i;
                if (tau + 1 == n_tau) {
                    break;
                }
                cpx_t d = {g.r - z[tau].r, g.i - z[tau].i};
                g = cmul(d, winv[t]);
                cpx_t add = cmul(z[tau + m], wm1[t]);
                g.r += add.r;
                g.i += add.i;
            }
        }
        for (int tau = 0; tau < n_tau; tau++) {
            if (score[tau] > best) {
                best = score[tau];
                *best_f = f0 + df;
                *best_s0 = r0 + tau * BLK;
            }
        }
    }
}

// ---- Reference and subtraction ------------------------------------------------
// The unit GFSK reference c(i) for the message starting at sample s0, tone 0
// at f0, generated block by block in order: per sample a carrier rotation
// and a small deviation rotation (third-order Taylor; the step is at most
// 0.05 rad).

typedef struct {
    const sub_mode_t *md;
    const uint8_t *tones;
    cpx_t w0;   // carrier step
    cpx_t ref;  // reference at the next sample
    float kdev; // 2 pi spacing / rate
} ref_gen_t;

static void ref_init(ref_gen_t *g, const ftx_sub_t *s, const sub_mode_t *md, const uint8_t *tones, double f0, int s0)
{
    g->md = md;
    g->tones = tones;
    g->w0 = cexpj(2.0 * M_PI * f0 / s->rate);
    g->ref = cexpj(2.0 * M_PI * fmod(f0 * s0 / s->rate, 1.0));
    g->kdev = (float)(2.0 * M_PI * md->spacing / s->rate);
}

// Triangular low-pass of zb[0..nb) with weights h - |d|, |d| < h, as two
// box sums: acc[e] = sum zb[e - h + 1 .. e] for e in [0, nb + h - 1)
// (zb zero outside its range), then env[b] = sum acc[b .. b + h - 1].
static void triangle_filter(const cpx_t *zb, cpx_t *acc, cpx_t *env, int nb, int h)
{
    cpx_t run = {0, 0};
    for (int e = 0; e < nb + h - 1; e++) {
        if (e < nb) {
            run.r += zb[e].r;
            run.i += zb[e].i;
        }
        if (e - h >= 0 && e - h < nb) {
            run.r -= zb[e - h].r;
            run.i -= zb[e - h].i;
        }
        acc[e] = run;
    }
    run = (cpx_t){0, 0};
    for (int e = 0; e < h; e++) {
        run.r += acc[e].r;
        run.i += acc[e].i;
    }
    for (int b = 0; b < nb; b++) {
        env[b] = run;
        run.r -= acc[b].r;
        run.i -= acc[b].i;
        if (b + h < nb + h - 1) {
            run.r += acc[b + h].r;
            run.i += acc[b + h].i;
        }
    }
}

// Sum of the triangle's weights over the blocks that exist: h^2 less the
// parts beyond either end.
static int tri_weight(int b, int nb, int h)
{
    int w = h * h;
    int l = h - 1 - b, r = h - 1 - (nb - 1 - b);
    if (l > 0) {
        w -= l * (l + 1) / 2;
    }
    if (r > 0) {
        w -= r * (r + 1) / 2;
    }
    return w;
}

static inline int tone_at(const ref_gen_t *g, int k)
{
    return g->tones[k < 0 ? 0 : k >= g->md->nn ? g->md->nn - 1 : k];
}

// Fill c[0..BLK) for block b of the message (blocks never straddle symbols).
// The deviation is taken as constant over each SEG samples at its mean
// there, so the phase is exact at segment ends and within a segment off by
// at most about 1e-3 rad (the GFSK frequency is smooth on that scale).
static void ref_block(ref_gen_t *g, int b, cpx_t *c)
{
    const sub_mode_t *md = g->md;
    const int ss = md->sps / SEG; // segments per symbol
    const int k = b * BLK / md->sps;
    const float t_prev = (float)tone_at(g, k - 1), t_cur = (float)tone_at(g, k), t_next = (float)tone_at(g, k + 1);
    const float *p = md->pseg + (b * BLK - k * md->sps) / SEG;
    cpx_t ref = g->ref;
    for (int q = 0; q < BLK / SEG; q++) {
        float d = g->kdev * (t_prev * p[q + 2 * ss] + t_cur * p[q + ss] + t_next * p[q]);
        float d2 = d * d;
        const cpx_t w = cmul(g->w0, (cpx_t){1.0f - 0.5f * d2, d - d * d2 * (1.0f / 6.0f)});
        for (int j = 0; j < SEG; j++) {
            c[q * SEG + j] = ref;
            ref = cmul(ref, w);
        }
    }
    g->ref = renorm(ref);
}

int ftx_subtract(ftx_sub_t *s, ftx_proto_t proto, float *audio, int n, const uint8_t *tones, int nn, float *f0_hz,
                 float *t0_s)
{
    const sub_mode_t *md = &s->mode[proto];
    if (nn != md->nn) {
        return -1;
    }
    double f0;
    int s0;
    search(s, md, audio, n, tones, *f0_hz, (int)lroundf(*t0_s * s->rate), &f0, &s0);
    *f0_hz = (float)f0;
    *t0_s = (float)s0 / s->rate;

    // Correlate with the full reference, per block.
    const int nb = md->nn * md->m;
    if (nb > s->max_blocks) {
        return -1;
    }
    cpx_t c[BLK];
    ref_gen_t g;
    ref_init(&g, s, md, tones, f0, s0);
    for (int b = 0; b < nb; b++) {
        ref_block(&g, b, c);
        cpx_t acc = {0, 0};
        for (int j = 0; j < BLK; j++) {
            float x = sample_at(audio, n, s0 + b * BLK + j);
            acc.r += x * c[j].r;
            acc.i -= x * c[j].i; // x * conj(c)
        }
        s->zb[b] = acc;
    }
    // Amplitude per block: a triangular low-pass (weights h - |d|, |d| < h)
    // as two running sums of h blocks, normalised by the same filter run on
    // ones, so the ends are averages of what there is.
    // audio = Re(A c) = (A c + conj(A c)) / 2, so A = 2 * lowpass(audio conj(c)).
    const int h = ENV_SYMBOLS * md->m;
    if (nb + h - 1 > s->max_blocks + 1) {
        return -1;
    }
    triangle_filter(s->zb, s->acc, s->env, nb, h);
    for (int b = 0; b < nb; b++) {
        float scale = 2.0f / ((float)tri_weight(b, nb, h) * BLK);
        s->env[b].r *= scale;
        s->env[b].i *= scale;
    }
    // Subtract Re(A c), A interpolated linearly between block centres:
    // in a block's first half from the previous block's value, in its
    // second half towards the next one's, stepped per sample.
    ref_init(&g, s, md, tones, f0, s0);
    for (int b = 0; b < nb; b++) {
        ref_block(&g, b, c);
        const cpx_t a0 = s->env[b];
        const cpx_t lo = b > 0 ? s->env[b - 1] : a0, hi = b + 1 < nb ? s->env[b + 1] : a0;
        const int i0 = s0 + b * BLK;
        for (int half = 0; half < 2; half++) {
            const cpx_t other = half ? hi : lo;
            const float dr = (other.r - a0.r) / BLK, di = (other.i - a0.i) / BLK;
            // |position from the centre| in blocks at the half's first sample, and its step.
            const float u0 = half ? 0.5f / BLK : 0.5f - 0.5f / BLK, du = half ? 1.0f : -1.0f;
            float ar = a0.r + u0 * BLK * dr, ai = a0.i + u0 * BLK * di;
            const float sr = du * dr, si = du * di;
            const int j0 = half * (BLK / 2);
            for (int j = j0; j < j0 + BLK / 2; j++) {
                const int i = i0 + j;
                if (i >= 0 && i < n) {
                    audio[i] -= ar * c[j].r - ai * c[j].i;
                }
                ar += sr;
                ai += si;
            }
        }
    }
    return 0;
}

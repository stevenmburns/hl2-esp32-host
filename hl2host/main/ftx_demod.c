#include "ftx_demod.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <fft/kiss_fft.h>
#include <fft/kiss_fftr.h>
#include <ft8/constants.h>
#include <ft8/crc.h>
#include <ft8/ldpc.h>

#include "ftx_osd.h"

// The prefix sums and alignment scores: double, or float, which the
// ESP32-S3's FPU does in hardware (double is done in software there).
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#if defined(FTX_DEMOD_DOUBLE) || defined(CONFIG_HL2_FTX_DEMOD_DOUBLE)
typedef double acc_t;
#else
typedef float acc_t;
#endif

// Time per stage, when built with FTX_DEMOD_PROFILE.
ftx_demod_prof_t ftx_demod_prof;
#ifdef FTX_DEMOD_PROFILE
#ifdef ESP_PLATFORM
#include "esp_timer.h"
#define PROF_NOW() esp_timer_get_time()
#else
#include <time.h>
static int64_t prof_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}
#define PROF_NOW() prof_now()
#endif
#define PROF_BEGIN() int64_t prof_t = PROF_NOW()
#define PROF_MARK(field)                                                                                              \
    do {                                                                                                              \
        int64_t prof_n = PROF_NOW();                                                                                  \
        ftx_demod_prof.field += prof_n - prof_t;                                                                      \
        prof_t = prof_n;                                                                                              \
    } while (0)
#else
#define PROF_BEGIN() (void)0
#define PROF_MARK(field) (void)0
#endif

// Baseband: NB samples over the whole (zero-padded) slot, so the rate is
// sample_rate * NB / nfft (250 Hz for 8 kHz audio): 40 samples an FT8
// symbol, 12 an FT4 one.
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define NB 4096
#define MAX_TONES 8
#define MAX_NN 105

struct ftx_demod {
    int rate;
    int nfft;
    float bin_hz;  // spectrum resolution
    float bb_rate; // baseband sample rate
    kiss_fftr_cfg fwd;
    kiss_fft_cfg inv;
    float *time;        // nfft
    kiss_fft_cpx *spec; // nfft / 2 + 1
    kiss_fft_cpx *bb_f, *bb;
    acc_t *pre_re, *pre_im; // prefix sums, MAX_TONES x span
    int span_cap;
};

typedef struct {
    int n_tones, nn, sps;
    float spacing;  // Hz
    float symbol_s; // s
    bool is_sync[MAX_NN];
    int sync_tone[MAX_NN];
    int data_sym[MAX_NN]; // data symbol k -> channel symbol
    int nd, bits;
    const uint8_t *gray;
} layout_t;

static void layout(layout_t *L, ftx_proto_t proto, float bb_rate)
{
    memset(L, 0, sizeof(*L));
    if (proto == FTX_FT4) {
        L->n_tones = 4, L->nn = FT4_NN, L->nd = FT4_ND, L->bits = 2;
        L->symbol_s = FT4_SYMBOL_PERIOD;
        L->gray = kFT4_Gray_map;
        for (int g = 0; g < FT4_NUM_SYNC; g++) {
            for (int i = 0; i < FT4_LENGTH_SYNC; i++) {
                int s = 1 + g * FT4_SYNC_OFFSET + i;
                L->is_sync[s] = true;
                L->sync_tone[s] = kFT4_Costas_pattern[g][i];
            }
        }
        for (int k = 0; k < FT4_ND; k++) {
            L->data_sym[k] = k + (k < 29 ? 5 : k < 58 ? 9 : 13);
        }
    } else {
        L->n_tones = 8, L->nn = FT8_NN, L->nd = FT8_ND, L->bits = 3;
        L->symbol_s = FT8_SYMBOL_PERIOD;
        L->gray = kFT8_Gray_map;
        for (int g = 0; g < FT8_NUM_SYNC; g++) {
            for (int i = 0; i < FT8_LENGTH_SYNC; i++) {
                int s = g * FT8_SYNC_OFFSET + i;
                L->is_sync[s] = true;
                L->sync_tone[s] = kFT8_Costas_pattern[i];
            }
        }
        for (int k = 0; k < FT8_ND; k++) {
            L->data_sym[k] = k + (k < 29 ? 7 : 14);
        }
    }
    L->spacing = 1.0f / L->symbol_s;
    L->sps = (int)lroundf(L->symbol_s * bb_rate);
}

ftx_demod_t *ftx_demod_create(int sample_rate, float max_s)
{
    ftx_demod_t *d = calloc(1, sizeof(*d));
    if (!d) {
        return NULL;
    }
    d->rate = sample_rate;
    d->nfft = NB;
    while (d->nfft < max_s * sample_rate) {
        d->nfft *= 2;
    }
    d->bin_hz = (float)sample_rate / (float)d->nfft;
    d->bb_rate = (float)sample_rate * NB / (float)d->nfft;
    // Whole samples per symbol for both protocols.
    for (int p = 0; p < 2; p++) {
        float sps = (p ? FT4_SYMBOL_PERIOD : FT8_SYMBOL_PERIOD) * d->bb_rate;
        if (fabsf(sps - roundf(sps)) > 1e-3f) {
            free(d);
            return NULL;
        }
    }
    d->fwd = kiss_fftr_alloc(d->nfft, 0, NULL, NULL);
    d->inv = kiss_fft_alloc(NB, 1, NULL, NULL);
    d->time = malloc(sizeof(float) * (size_t)d->nfft);
    d->spec = malloc(sizeof(kiss_fft_cpx) * (size_t)(d->nfft / 2 + 1));
    d->bb_f = malloc(sizeof(kiss_fft_cpx) * NB);
    d->bb = malloc(sizeof(kiss_fft_cpx) * NB);
    d->span_cap = NB + 1;
    d->pre_re = malloc(sizeof(acc_t) * MAX_TONES * (size_t)d->span_cap);
    d->pre_im = malloc(sizeof(acc_t) * MAX_TONES * (size_t)d->span_cap);
    if (!d->fwd || !d->inv || !d->time || !d->spec || !d->bb_f || !d->bb || !d->pre_re || !d->pre_im) {
        ftx_demod_free(d);
        return NULL;
    }
    memset(d->spec, 0, sizeof(kiss_fft_cpx) * (size_t)(d->nfft / 2 + 1));
    return d;
}

void ftx_demod_free(ftx_demod_t *d)
{
    if (!d) {
        return;
    }
    free(d->fwd);
    free(d->inv);
    free(d->time);
    free(d->spec);
    free(d->bb_f);
    free(d->bb);
    free(d->pre_re);
    free(d->pre_im);
    free(d);
}

void ftx_demod_load(ftx_demod_t *d, const float *audio, int n)
{
    if (n > d->nfft) {
        n = d->nfft;
    }
    PROF_BEGIN();
    memcpy(d->time, audio, sizeof(float) * (size_t)n);
    memset(d->time + n, 0, sizeof(float) * (size_t)(d->nfft - n));
    kiss_fftr(d->fwd, d->time, d->spec);
    PROF_MARK(load_us);
}

// The band around fc_hz, at the baseband rate; returns the exact centre
// (the nearest spectrum bin).
static float baseband(ftx_demod_t *d, float fc_hz, float pass_hz, float stop_hz)
{
    const int kc = (int)lroundf(fc_hz / d->bin_hz);
    const int half = d->nfft / 2;
    for (int m = -NB / 2; m < NB / 2; m++) {
        float f = fabsf((float)m * d->bin_hz);
        float w = f <= pass_hz ? 1.0f : f >= stop_hz ? 0.0f : 0.5f + 0.5f * cosf((float)M_PI * (f - pass_hz) / (stop_hz - pass_hz));
        int k = kc + m;
        kiss_fft_cpx v = {0.0f, 0.0f};
        if (w > 0.0f && k >= 0 && k <= half) {
            v.r = d->spec[k].r * w;
            v.i = d->spec[k].i * w;
        }
        d->bb_f[(m + NB) % NB] = v;
    }
    kiss_fft(d->inv, d->bb_f, d->bb);
    return (float)kc * d->bin_hz;
}

// Prefix sums of bb * exp(-j w_k q) for each tone k at offset df, over
// q in [q0, q0 + span): energy of tone k over [a, b) is |P[b] - P[a]|^2.
static void prefix(ftx_demod_t *d, const layout_t *L, float df, int q0, int span)
{
    for (int k = 0; k < L->n_tones; k++) {
        double w = 2.0 * M_PI * (((double)k - (L->n_tones - 1) / 2.0) * L->spacing + df) / d->bb_rate;
        acc_t cr = (acc_t)cos(w * q0), ci = (acc_t)-sin(w * q0); // exp(-j w q)
        const acc_t sr = (acc_t)cos(w), si = (acc_t)-sin(w);
        acc_t ar = 0, ai = 0;
        acc_t *pr = d->pre_re + (size_t)k * d->span_cap, *pi = d->pre_im + (size_t)k * d->span_cap;
        pr[0] = pi[0] = 0;
        for (int i = 0; i < span; i++) {
            int q = q0 + i;
            if (q >= 0 && q < NB) {
                acc_t zr = d->bb[q].r, zi = d->bb[q].i;
                ar += zr * cr - zi * ci;
                ai += zr * ci + zi * cr;
            }
            pr[i + 1] = ar;
            pi[i + 1] = ai;
            acc_t t = cr * sr - ci * si;
            ci = cr * si + ci * sr;
            cr = t;
            if ((i & 63) == 63) { // keep the rotation on the unit circle
                acc_t g = (acc_t)1.5 - (acc_t)0.5 * (cr * cr + ci * ci); // ~1 / |c|, |c| near 1
                cr *= g, ci *= g;
            }
        }
    }
}

static inline acc_t tone_pow(const ftx_demod_t *d, int k, int a, int b)
{
    const acc_t *pr = d->pre_re + (size_t)k * d->span_cap, *pi = d->pre_im + (size_t)k * d->span_cap;
    acc_t re = pr[b] - pr[a], im = pi[b] - pi[a];
    return re * re + im * im;
}

static int s_metric = -1; // -1: per protocol
static int s_osd_depth, s_osd_pairs;
static float s_osd_max = 1.0f;
int s_osd_used;
void ftx_demod_set_osd(int depth, int pairs, float max_dist)
{
    s_osd_depth = depth;
    s_osd_pairs = pairs;
    s_osd_max = max_dist;
}
static float s_scale = 1.0f;
void ftx_demod_set_metric(int metric, float scale)
{
    s_metric = metric;
    s_scale = scale;
}

static int cmp_float(const void *a, const void *b)
{
    float x = *(const float *)a, y = *(const float *)b;
    return (x > y) - (x < y);
}

static void pack_bits(const uint8_t *bits, int n, uint8_t *packed)
{
    memset(packed, 0, (size_t)(n + 7) / 8);
    for (int i = 0; i < n; i++) {
        if (bits[i]) {
            packed[i / 8] |= (uint8_t)(0x80u >> (i % 8));
        }
    }
}

// The candidate's bit likelihoods, at its best alignment (written to
// *f0_out, *t0_out). False if it cannot be demodulated.
static bool demod_llr(ftx_demod_t *d, ftx_proto_t proto, float f0_hz, float t0_s, float log174[FTX_LDPC_N],
                      float *f0_out, float *t0_out)
{
    layout_t L;
    layout(&L, proto, d->bb_rate);
    const float half_bw = (L.n_tones - 1) / 2.0f * L.spacing;
    PROF_BEGIN();
    const float fc = baseband(d, f0_hz + half_bw, half_bw + L.spacing * 1.5f, half_bw + L.spacing * 3.5f);
    PROF_MARK(baseband_us);
    // f0 of the band's centre bin; df below is relative to it.
    const float f0c = fc - half_bw;
    const float df_max = 0.4f * L.spacing, df_step = L.spacing / 25.0f;
    const int p_range = (int)lroundf(0.6f * L.sps);
    const int p0 = (int)lroundf(t0_s * d->bb_rate);
    const int q0 = p0 - p_range;
    const int span = 2 * p_range + L.nn * L.sps;
    if (span + 1 > d->span_cap) {
        return false;
    }

    float best_df = 0.0f;
    int best_p = p0;
    acc_t best = -1;
    for (float df = (f0_hz - f0c) - df_max; df <= (f0_hz - f0c) + df_max + 1e-4f; df += df_step) {
        prefix(d, &L, df, q0, span);
        for (int p = p0 - p_range; p <= p0 + p_range; p++) {
            acc_t sync = 0, all = 0;
            for (int s = 0; s < L.nn; s++) {
                if (!L.is_sync[s]) {
                    continue;
                }
                int a = p - q0 + s * L.sps, b = a + L.sps;
                acc_t tot = 0;
                for (int k = 0; k < L.n_tones; k++) {
                    tot += tone_pow(d, k, a, b);
                }
                sync += tone_pow(d, L.sync_tone[s], a, b);
                all += tot;
            }
            acc_t score = all > 0 ? sync / all : 0;
            if (score > best) {
                best = score, best_df = df, best_p = p;
            }
        }
    }

    PROF_MARK(search_us);
    // Demodulate at the best alignment.
    prefix(d, &L, best_df, q0, span);
    *f0_out = f0c + best_df;
    *t0_out = (float)best_p / d->bb_rate;
    float pw[MAX_NN][MAX_TONES]; // data symbols' tone powers (gray order)
    float sorted[MAX_NN * MAX_TONES];
    // On the recordings: dB differences for FT8 (logs keep a strong
    // neighbour from swamping a symbol), amplitude differences for FT4.
    const int metric = s_metric >= 0 ? s_metric : proto == FTX_FT4 ? 1 : 0;
    for (int k = 0; k < L.nd; k++) {
        int s = L.data_sym[k];
        int a = best_p - q0 + s * L.sps, b = a + L.sps;
        for (int j = 0; j < L.n_tones; j++) {
            pw[k][j] = (float)tone_pow(d, L.gray[j], a, b);
            sorted[k * L.n_tones + j] = pw[k][j];
        }
    }
    // Noise power per tone: the median tone power (most tones of a symbol
    // hold only noise), over ln 2 for the median of an exponential.
    float noise = 1.0f;
    if (metric >= 2) {
        int nt = L.nd * L.n_tones;
        qsort(sorted, (size_t)nt, sizeof(float), cmp_float);
        noise = sorted[nt / 2] / 0.6931f + 1e-30f;
    }
    for (int k = 0; k < L.nd; k++) {
        float s2[MAX_TONES];
        for (int j = 0; j < L.n_tones; j++) {
            s2[j] = metric == 0   ? 10.0f * log10f(pw[k][j] + 1e-30f)
                    : metric == 1 ? sqrtf(pw[k][j])
                                    : pw[k][j] / noise;
        }
        for (int bit = 0; bit < L.bits; bit++) {
            int mask = 1 << (L.bits - 1 - bit);
            float on = -1e30f, off = -1e30f;
            if (metric >= 2) { // log-sum-exp, relative to the largest
                float mx = s2[0];
                for (int j = 1; j < L.n_tones; j++) {
                    mx = s2[j] > mx ? s2[j] : mx;
                }
                double son = 0.0, soff = 0.0;
                for (int j = 0; j < L.n_tones; j++) {
                    double e = exp((double)(s2[j] - mx));
                    if (j & mask) {
                        son += e;
                    } else {
                        soff += e;
                    }
                }
                log174[L.bits * k + bit] = (float)(log(son + 1e-300) - log(soff + 1e-300)) * s_scale;
                continue;
            }
            for (int j = 0; j < L.n_tones; j++) {
                if (j & mask) {
                    on = s2[j] > on ? s2[j] : on;
                } else {
                    off = s2[j] > off ? s2[j] : off;
                }
            }
            log174[L.bits * k + bit] = on - off;
        }
    }
    if (metric == 2) {
        PROF_MARK(llr_us);
        return true; // exact likelihoods: no rescaling
    }
    // As ft8_lib: scale to a fixed variance.
    float sum = 0.0f, sum2 = 0.0f;
    for (int i = 0; i < FTX_LDPC_N; i++) {
        sum += log174[i];
        sum2 += log174[i] * log174[i];
    }
    float var = (sum2 - sum * sum / FTX_LDPC_N) / FTX_LDPC_N;
    if (!(var > 0.0f)) {
        return false;
    }
    float g = sqrtf(24.0f / var);
    for (int i = 0; i < FTX_LDPC_N; i++) {
        log174[i] *= g;
    }
    PROF_MARK(llr_us);
    return true;
}

// Belief propagation, then OSD if that is on: true, with msg filled, if
// the result passes the CRC. max_dist: OSD's acceptance limit, as a share
// of total (the sum of |LLR| before any bits were forced).
static bool decode_llr(ftx_proto_t proto, const float log174[FTX_LDPC_N], int ldpc_iterations, float total,
                       float max_dist, ftx_message_t *msg, int *ldpc_errors, uint8_t plain[FTX_LDPC_N])
{
    int errors = 0;
    PROF_BEGIN();
    bp_decode((float *)log174, ldpc_iterations, plain, &errors);
    PROF_MARK(bp_us);
    if (ldpc_errors) {
        *ldpc_errors = errors;
    }
    if (errors > 0) {
        if (s_osd_depth <= 0) {
            return false;
        }
        float dist = ftx_osd_decode(log174, s_osd_depth, s_osd_pairs, plain);
        PROF_MARK(osd_us);
        if (dist > max_dist * total) {
            return false;
        }
        s_osd_used++;
    }
    uint8_t a91[FTX_LDPC_K_BYTES];
    pack_bits(plain, FTX_LDPC_K, a91);
    uint16_t crc_got = ftx_extract_crc(a91);
    a91[9] &= 0xF8;
    a91[10] = 0;
    if (crc_got != ftx_compute_crc(a91, 96 - 14)) {
        return false;
    }
    msg->hash = crc_got;
    for (int i = 0; i < FTX_PAYLOAD_LENGTH_BYTES; i++) {
        msg->payload[i] = proto == FTX_FT4 ? a91[i] ^ kFT4_XOR_sequence[i] : a91[i];
    }
    return true;
}

static float abs_sum(const float *x, int n)
{
    float t = 0.0f;
    for (int i = 0; i < n; i++) {
        t += fabsf(x[i]);
    }
    return t;
}

bool ftx_demod_decode(ftx_demod_t *d, ftx_proto_t proto, float f0_hz, float t0_s, int ldpc_iterations,
                      ftx_message_t *msg, float *f0_out, float *t0_out, int *ldpc_errors)
{
    return ftx_demod_decode_ap(d, proto, f0_hz, t0_s, ldpc_iterations, NULL, 0, msg, f0_out, t0_out, ldpc_errors,
                               NULL);
}

static float s_ap_max = 1.0f;
void ftx_demod_set_ap(float max_dist) { s_ap_max = max_dist; }

bool ftx_demod_decode_ap(ftx_demod_t *d, ftx_proto_t proto, float f0_hz, float t0_s, int ldpc_iterations,
                         const ftx_ap_t *ap, int n_ap, ftx_message_t *msg, float *f0_out, float *t0_out,
                         int *ldpc_errors, int *ap_used)
{
    float log174[FTX_LDPC_N];
    uint8_t plain[FTX_LDPC_N];
    if (ap_used) {
        *ap_used = -1;
    }
    if (!demod_llr(d, proto, f0_hz, t0_s, log174, f0_out, t0_out)) {
        return false;
    }
    const float total = abs_sum(log174, FTX_LDPC_N);
    if (decode_llr(proto, log174, ldpc_iterations, total, s_osd_max, msg, ldpc_errors, plain)) {
        return true;
    }
    // A priori: the bits a hypothesis knows are forced to a confidence above
    // any received bit's, and the rest decoded as before.
    float mag = 0.0f;
    for (int i = 0; i < FTX_LDPC_N; i++) {
        mag = fabsf(log174[i]) > mag ? fabsf(log174[i]) : mag;
    }
    mag *= 1.01f;
    for (int h = 0; h < n_ap; h++) {
        float llr[FTX_LDPC_N];
        memcpy(llr, log174, sizeof(llr));
        for (int i = 0; i < FTX_LDPC_K; i++) {
            if (ap[h].mask[i / 8] & (0x80 >> (i % 8))) {
                llr[i] = ap[h].bits[i / 8] & (0x80 >> (i % 8)) ? mag : -mag;
            }
        }
        if (!decode_llr(proto, llr, ldpc_iterations, total, s_ap_max, msg, NULL, plain)) {
            continue;
        }
        // Belief propagation may still overturn a forced bit.
        bool agree = true;
        for (int i = 0; i < FTX_LDPC_K && agree; i++) {
            if (ap[h].mask[i / 8] & (0x80 >> (i % 8))) {
                agree = plain[i] == ((ap[h].bits[i / 8] >> (7 - i % 8)) & 1);
            }
        }
        if (agree) {
            if (ap_used) {
                *ap_used = h;
            }
            return true;
        }
    }
    return false;
}

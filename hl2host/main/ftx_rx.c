#include "ftx_rx.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_timer.h"
static int64_t now_us(void) { return esp_timer_get_time(); }
#else
#include <time.h>
static int64_t now_us(void) { return (int64_t)clock() * 1000000 / CLOCKS_PER_SEC; }
#endif

#include <common/monitor.h>
#include <ft8/constants.h>
#include <ft8/decode.h>
#include <ft8/encode.h>
#include <ft8/message.h>

#include "ftx_demod.h"
#include "ftx_subtract.h"

// Decoder settings, as in ft8_lib's reference decoder.
#ifndef MIN_SCORE
#define MIN_SCORE 10
#endif
#ifndef MAX_CANDIDATES
#define MAX_CANDIDATES 140
#endif
#define LDPC_ITERATIONS 25
#define TIME_OSR 2
#define FREQ_OSR 2

// Audio is scaled so its RMS sits here before the waterfall is built. The
// waterfall stores 0.5 dB steps from -120 dB to +7.5 dB; at this level the
// noise in one bin lands near -70 dB, far from both ends.
#define TARGET_RMS 0.1f
#define MAX_GAIN_DB 100.0f

// Measured on synthetic signals of known SNR (test_ftx.c checks it, and
// ftx_bench compares with WSJT-X's figures on real recordings).
#define SNR_CAL_DB 1.2f

// ---- Callsign hash table ----------------------------------------------------
// Messages can carry a callsign as a 10, 12 or 22-bit hash; it is resolved
// from callsigns heard in full in earlier messages. Entries age by one per
// slot and are dropped after HASH_MAX_AGE slots.

#define HASH_SIZE 256
#define HASH_MAX_AGE 40 // 10 minutes of FT8

typedef struct {
    char call[12];
    uint32_t hash22;
    uint8_t age;
} hash_entry_t;

// ---- QSO history, for a priori decoding ------------------------------------
// Messages between two plain callsigns (or a CQ) heard in the last
// HIST_SLOTS slots, with the sender's frequency.

#define HIST_MAX 128
#define HIST_SLOTS 4
#define MAX_HYP 128
#define MAX_HYP_CAND 16 // hypotheses tried on one candidate

typedef struct {
    char to[12], de[12];
    float f_de;
    uint32_t slot;
    uint8_t proto;
} hist_t;

typedef struct {
    ftx_ap_t ap;
    float f; // the sender's lowest tone, Hz
} hyp_t;

struct ftx_rx {
    monitor_t mon[2]; // indexed by ftx_proto_t
    int rate;
    float *col_noise; // noise power per waterfall column
    uint8_t *col_lvl; // mean level per waterfall column
    uint8_t *column;  // scratch: one waterfall column
    int max_samples;
    ftx_stream_t *own; // for ftx_rx_decode, made on first use
    ftx_sub_t *sub;
    ftx_demod_t *demod; // NULL: off
    int demod_mode;
    int passes;
    int64_t budget_us; // 0: none
    // Per slot, in the struct rather than static (PSRAM on the board).
    ftx_candidate_t cands[MAX_CANDIDATES];
    ftx_candidate_t failed[2][MAX_CANDIDATES]; // failures: previous pass, this pass
    float subtracted_hz[FTX_MAX_DECODES];   // the previous pass's subtractions
    ftx_message_t seen[FTX_MAX_DECODES];
    ftx_candidate_t seen_cand[FTX_MAX_DECODES];
    float seen_f0[FTX_MAX_DECODES], seen_t0[FTX_MAX_DECODES]; // as decoded: for subtraction
    void (*yield)(void);
    hash_entry_t calls[HASH_SIZE];
    bool ap_on;
    uint32_t slot_no[2]; // slots decoded, per protocol
    hist_t hist[HIST_MAX];
    hyp_t hyp[MAX_HYP];
    int n_hyp;
};

// ft8_lib's hash callbacks carry no context pointer, so the table in use is
// set for the duration of a decode.
static ftx_rx_t *s_active;

static void hash_save(const char *call, uint32_t hash22)
{
    hash_entry_t *t = s_active->calls;
    int i = (int)((hash22 >> 12) * 23u % HASH_SIZE);
    for (int probe = 0; probe < HASH_SIZE; probe++, i = (i + 1) % HASH_SIZE) {
        if (t[i].call[0] == '\0' || (t[i].hash22 == hash22 && strcmp(t[i].call, call) == 0)) {
            strncpy(t[i].call, call, sizeof(t[i].call) - 1);
            t[i].call[sizeof(t[i].call) - 1] = '\0';
            t[i].hash22 = hash22;
            t[i].age = 0;
            return;
        }
    }
    // Full: replace the oldest entry.
    int oldest = 0;
    for (int k = 1; k < HASH_SIZE; k++) {
        if (t[k].age > t[oldest].age) {
            oldest = k;
        }
    }
    strncpy(t[oldest].call, call, sizeof(t[oldest].call) - 1);
    t[oldest].hash22 = hash22;
    t[oldest].age = 0;
}

static bool hash_lookup(ftx_callsign_hash_type_t type, uint32_t hash, char *call)
{
    int shift = type == FTX_CALLSIGN_HASH_10_BITS ? 12 : type == FTX_CALLSIGN_HASH_12_BITS ? 10 : 0;
    const hash_entry_t *t = s_active->calls;
    for (int i = 0; i < HASH_SIZE; i++) {
        if (t[i].call[0] != '\0' && (t[i].hash22 >> shift) == hash) {
            strcpy(call, t[i].call);
            return true;
        }
    }
    call[0] = '\0';
    return false;
}

static void hash_age(ftx_rx_t *rx)
{
    for (int i = 0; i < HASH_SIZE; i++) {
        if (rx->calls[i].call[0] != '\0' && ++rx->calls[i].age > HASH_MAX_AGE) {
            memset(&rx->calls[i], 0, sizeof(rx->calls[i]));
        }
    }
}

static ftx_callsign_hash_interface_t s_hash_if = {.lookup_hash = hash_lookup, .save_hash = hash_save};

// ---- Setup ------------------------------------------------------------------

static void power_table_init(void);
static void monitor_setup(monitor_t *mon, int p, int rate);

float ftx_slot_seconds(ftx_proto_t proto) { return proto == FTX_FT4 ? FT4_SLOT_TIME : FT8_SLOT_TIME; }

ftx_rx_t *ftx_rx_create(int sample_rate)
{
    ftx_rx_t *rx = calloc(1, sizeof(*rx));
    if (!rx) {
        return NULL;
    }
    power_table_init();
    rx->rate = sample_rate;
    // For the passes after the first, which rebuild the waterfall from the
    // audio with signals subtracted.
    monitor_setup(&rx->mon[0], 0, sample_rate);
    monitor_setup(&rx->mon[1], 1, sample_rate);
    rx->max_samples = (int)(FT8_SLOT_TIME * sample_rate);
    rx->sub = ftx_sub_create(sample_rate, rx->max_samples);
    rx->passes = FTX_DEFAULT_PASSES;
    int cols = 0, rows = 0;
    for (int p = 0; p < 2; p++) {
        const ftx_waterfall_t *wf = &rx->mon[p].wf;
        cols = wf->freq_osr * wf->num_bins > cols ? wf->freq_osr * wf->num_bins : cols;
        rows = wf->max_blocks * wf->time_osr > rows ? wf->max_blocks * wf->time_osr : rows;
    }
    rx->col_noise = malloc(sizeof(float) * (size_t)cols);
    rx->col_lvl = malloc((size_t)cols);
    rx->column = malloc((size_t)(rows > cols ? rows : cols));
    if (!rx->sub || !rx->col_noise || !rx->col_lvl || !rx->column || !rx->mon[0].wf.mag || !rx->mon[1].wf.mag) {
        ftx_rx_free(rx);
        return NULL;
    }
    return rx;
}

void ftx_rx_set_yield(ftx_rx_t *rx, void (*yield)(void)) { rx->yield = yield; }

void ftx_rx_set_demod(ftx_rx_t *rx, int mode)
{
    if (mode && !rx->demod) {
        rx->demod = ftx_demod_create(rx->rate, FT8_SLOT_TIME);
    }
    rx->demod_mode = rx->demod ? mode : 0;
}

void ftx_rx_set_ap(ftx_rx_t *rx, bool on) { rx->ap_on = on; }

void ftx_rx_set_passes(ftx_rx_t *rx, int passes) { rx->passes = passes < 1 ? 1 : passes; }

void ftx_rx_set_budget_ms(ftx_rx_t *rx, int ms) { rx->budget_us = ms > 0 ? (int64_t)ms * 1000 : 0; }

void ftx_rx_free(ftx_rx_t *rx)
{
    if (!rx) {
        return;
    }
    monitor_free(&rx->mon[0]);
    monitor_free(&rx->mon[1]);
    ftx_stream_free(rx->own);
    ftx_demod_free(rx->demod);
    ftx_sub_free(rx->sub);
    free(rx->col_noise);
    free(rx->col_lvl);
    free(rx->column);
    free(rx);
}

// ---- Stream ---------------------------------------------------------------------

struct ftx_stream {
    monitor_t mon[2]; // indexed by ftx_proto_t
    int rate;
    float *work; // the slot's audio, scaled once the gain is known
    int max_samples;
    ftx_proto_t proto;
    int n;      // samples in work
    int done;   // of those, in the waterfall
    float gain; // 0 until set
    int64_t wf_us;
};

static void monitor_setup(monitor_t *mon, int p, int rate)
{
    monitor_config_t cfg = {
        .f_min = FTX_F_MIN_HZ,
        .f_max = FTX_F_MAX_HZ,
        .sample_rate = rate,
        .time_osr = TIME_OSR,
        .freq_osr = FREQ_OSR,
        .protocol = p == FTX_FT8 ? FTX_PROTOCOL_FT8 : FTX_PROTOCOL_FT4,
    };
    monitor_init(mon, &cfg);
}

ftx_stream_t *ftx_stream_create(int sample_rate)
{
    ftx_stream_t *s = calloc(1, sizeof(*s));
    if (!s) {
        return NULL;
    }
    s->rate = sample_rate;
    monitor_setup(&s->mon[0], 0, sample_rate);
    monitor_setup(&s->mon[1], 1, sample_rate);
    s->max_samples = (int)(FT8_SLOT_TIME * sample_rate);
    s->work = malloc(sizeof(float) * (size_t)s->max_samples);
    if (!s->work || !s->mon[0].wf.mag || !s->mon[1].wf.mag) {
        ftx_stream_free(s);
        return NULL;
    }
    ftx_stream_begin(s, FTX_FT8);
    return s;
}

void ftx_stream_free(ftx_stream_t *s)
{
    if (!s) {
        return;
    }
    monitor_free(&s->mon[0]);
    monitor_free(&s->mon[1]);
    free(s->work);
    free(s);
}

void ftx_stream_begin(ftx_stream_t *s, ftx_proto_t proto)
{
    s->proto = proto;
    monitor_reset(&s->mon[proto]);
    s->n = s->done = 0;
    s->gain = 0.0f;
    s->wf_us = 0;
}

// One gain for the whole slot, from the RMS of its first FTX_GAIN_S (or of
// all of it, if shorter): exactly those samples however the audio was fed.
static void stream_set_gain(ftx_stream_t *s)
{
    const int gain_n = (int)(FTX_GAIN_S * s->rate);
    const int m = s->n < gain_n ? s->n : gain_n;
    double sq = 0.0;
    for (int i = 0; i < m; i++) {
        sq += (double)s->work[i] * s->work[i];
    }
    float rms = m > 0 ? (float)sqrt(sq / m) : 0.0f;
    float max_gain = powf(10.0f, MAX_GAIN_DB / 20.0f);
    s->gain = rms > TARGET_RMS / max_gain ? TARGET_RMS / rms : max_gain;
    for (int i = 0; i < s->n; i++) {
        s->work[i] *= s->gain;
    }
}

static void stream_run(ftx_stream_t *s)
{
    monitor_t *mon = &s->mon[s->proto];
    const int bs = mon->block_size;
    if (s->done + bs > s->n) {
        return;
    }
    int64_t t0 = now_us();
    for (; s->done + bs <= s->n; s->done += bs) {
        monitor_process(mon, s->work + s->done);
    }
    s->wf_us += now_us() - t0;
}

void ftx_stream_feed(ftx_stream_t *s, const float *x, int n)
{
    if (n > s->max_samples - s->n) {
        n = s->max_samples - s->n;
    }
    if (n <= 0) {
        return;
    }
    float *w = s->work + s->n;
    if (s->gain > 0.0f) {
        for (int i = 0; i < n; i++) {
            w[i] = x[i] * s->gain;
        }
    } else {
        memcpy(w, x, sizeof(float) * (size_t)n);
    }
    s->n += n;
    if (s->gain == 0.0f && s->n >= (int)(FTX_GAIN_S * s->rate)) {
        stream_set_gain(s);
    }
    if (s->gain > 0.0f) {
        stream_run(s);
    }
}

// ---- SNR ----------------------------------------------------------------------

// Waterfall level (0.5 dB steps from -120 dB) to power: a table, since
// the noise baseline converts every waterfall cell.
static float s_power[256];

static void power_table_init(void)
{
    if (s_power[255] == 0.0f) {
        for (int i = 0; i < 256; i++) {
            s_power[i] = powf(10.0f, WF_ELEM_MAG((WF_ELEM_T)i) / 10.0f);
        }
    }
}

static inline float wf_power(WF_ELEM_T v) { return s_power[WF_ELEM_MAG_INT(v)]; }

// Noise baseline. Band noise is rarely flat (receiver filters, other
// stations' splatter), so each signal is measured against the noise near its
// own frequency:
//   1. per waterfall column (one frequency bin at one subdivision), the mean
//      power over the slot. The mean, not the median: on a busy band the
//      carpet of weak, undecodable signals is part of the noise a signal has
//      to beat, and WSJT-X counts it too. (With the median, our SNR read
//      8 dB above WSJT-X's on real recordings; with the mean, about 3 dB.)
//   2. per column, a low percentile of those means within +-300 Hz, which
//      skips columns raised by strong signals.
#define BASELINE_HALF_HZ 300.0f
#define BASELINE_PCT 25

static uint8_t select_u8(uint8_t *v, int n, int k)
{
    int lo = 0, hi = n - 1;
    while (lo < hi) { // quickselect
        uint8_t pivot = v[(lo + hi) / 2];
        int i = lo, j = hi;
        while (i <= j) {
            while (v[i] < pivot) i++;
            while (v[j] > pivot) j--;
            if (i <= j) {
                uint8_t t = v[i];
                v[i++] = v[j];
                v[j--] = t;
            }
        }
        if (k <= j) {
            hi = j;
        } else if (k >= i) {
            lo = i;
        } else {
            break;
        }
    }
    return v[k];
}

static void noise_baseline(const ftx_waterfall_t *wf, float symbol_period, float *noise, uint8_t *lvl,
                           uint8_t *scratch)
{
    const int cols = wf->freq_osr * wf->num_bins;
    const int rows = wf->num_blocks * wf->time_osr;
    if (rows == 0) {
        for (int c = 0; c < cols; c++) {
            noise[c] = 1.0f;
        }
        return;
    }
    for (int c = 0; c < cols; c++) {
        double acc = 0.0;
        for (int r = 0; r < rows; r++) {
            acc += wf_power(wf->mag[(size_t)r * cols + c]);
        }
        // Stored as a level index, like the waterfall, for the percentile.
        float db = 10.0f * log10f((float)(acc / rows) + 1e-30f);
        int v = (int)lroundf(2.0f * db + 240.0f);
        lvl[c] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
    const int half = (int)(BASELINE_HALF_HZ * symbol_period); // in bins
    for (int sub = 0; sub < wf->freq_osr; sub++) {
        const uint8_t *m = lvl + sub * wf->num_bins;
        for (int b = 0; b < wf->num_bins; b++) {
            int lo = b - half < 0 ? 0 : b - half;
            int hi = b + half >= wf->num_bins ? wf->num_bins - 1 : b + half;
            int n = hi - lo + 1;
            memcpy(scratch, m + lo, (size_t)n);
            uint8_t v = select_u8(scratch, n, n * BASELINE_PCT / 100);
            noise[sub * wf->num_bins + b] = wf_power((WF_ELEM_T)v);
        }
    }
}

// SNR in 2500 Hz: the decoded message is re-encoded to its tones and the
// power in each tone's bin is compared with the noise in a bin.
static float estimate_snr(const ftx_waterfall_t *wf, const ftx_candidate_t *cand, const ftx_message_t *msg,
                          const float *col_noise, float bin_noise_bw_hz)
{
    uint8_t tones[FT4_NN > FT8_NN ? FT4_NN : FT8_NN];
    int nn;
    if (wf->protocol == FTX_PROTOCOL_FT4) {
        ft4_encode(msg->payload, tones);
        nn = FT4_NN;
    } else {
        ft8_encode(msg->payload, tones);
        nn = FT8_NN;
    }
    int base = ((cand->time_offset * wf->time_osr + cand->time_sub) * wf->freq_osr + cand->freq_sub) * wf->num_bins +
               cand->freq_offset;
    // Noise: mean over the signal's tone columns.
    const int n_tones = wf->protocol == FTX_PROTOCOL_FT4 ? 4 : 8;
    const float *cn = col_noise + cand->freq_sub * wf->num_bins;
    double nsum = 0.0;
    int nused = 0;
    for (int t = 0; t < n_tones; t++) {
        int bin = cand->freq_offset + t;
        if (bin >= 0 && bin < wf->num_bins) {
            nsum += cn[bin];
            nused++;
        }
    }
    if (nused == 0) {
        return -30.0f;
    }
    float noise = (float)(nsum / nused);

    double sum = 0.0;
    int used = 0;
    for (int k = 0; k < nn; k++) {
        int block = cand->time_offset + k;
        int bin = cand->freq_offset + tones[k];
        if (block < 0 || block >= wf->num_blocks || bin < 0 || bin >= wf->num_bins) {
            continue;
        }
        sum += wf_power(wf->mag[base + k * wf->block_stride + tones[k]]);
        used++;
    }
    if (used == 0) {
        return -30.0f;
    }
    float s = (float)(sum / used) - noise;
    float ratio = s > noise * 1e-3f ? s / noise : 1e-3f;
    return 10.0f * log10f(ratio * bin_noise_bw_hz / 2500.0f) + SNR_CAL_DB;
}

// ---- Decode -------------------------------------------------------------------

static float cand_hz(const ftx_candidate_t *c, const monitor_t *mon)
{
    return (mon->min_bin + c->freq_offset + (float)c->freq_sub / mon->wf.freq_osr) / mon->symbol_period;
}

// Did this candidate fail in the previous pass, with nothing subtracted near
// it since?
static bool unchanged_failure(const ftx_candidate_t *c, const ftx_candidate_t *failed, int n_failed,
                              const float *subtracted_hz, int n_subtracted, float near_hz, const monitor_t *mon)
{
    bool tried = false;
    for (int i = 0; i < n_failed && !tried; i++) {
        tried = failed[i].time_offset == c->time_offset && failed[i].time_sub == c->time_sub &&
                failed[i].freq_offset == c->freq_offset && failed[i].freq_sub == c->freq_sub;
    }
    if (!tried) {
        return false;
    }
    const float f = cand_hz(c, mon);
    for (int i = 0; i < n_subtracted; i++) {
        if (fabsf(subtracted_hz[i] - f) < near_hz) {
            return false;
        }
    }
    return true;
}

int ftx_rx_decode(ftx_rx_t *rx, ftx_proto_t proto, const float *audio, int n, ftx_decode_t *out, int max_out,
                  ftx_stats_t *stats)
{
    if (!rx->own && !(rx->own = ftx_stream_create(rx->rate))) {
        return 0;
    }
    ftx_stream_begin(rx->own, proto);
    ftx_stream_feed(rx->own, audio, n);
    return ftx_rx_decode_stream(rx, rx->own, out, max_out, stats, NULL, NULL);
}

// A plain callsign: capitals and digits, with a digit (whether it packs as
// a standard one, ft8_lib's packer decides).
static bool plain_call(const char *w)
{
    size_t n = strlen(w);
    bool digit = false;
    if (n < 3 || n > 11) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (w[i] >= '0' && w[i] <= '9') {
            digit = true;
        } else if (w[i] < 'A' || w[i] > 'Z') {
            return false;
        }
    }
    return digit;
}

// Remember a decoded message, replacing the oldest entry when full.
static void hist_add(ftx_rx_t *rx, ftx_proto_t proto, const char *text, float f)
{
    // The first two words.
    char to[12], de[12];
    const char *sp = strchr(text, ' ');
    if (!sp || sp - text >= (int)sizeof(to)) {
        return;
    }
    memcpy(to, text, (size_t)(sp - text));
    to[sp - text] = '\0';
    const char *w = sp + 1, *end = strchr(w, ' ');
    size_t len = end ? (size_t)(end - w) : strlen(w);
    if (len >= sizeof(de)) {
        return;
    }
    memcpy(de, w, len);
    de[len] = '\0';
    if (!plain_call(de) || (strcmp(to, "CQ") != 0 && !plain_call(to))) {
        return;
    }
    int slot = 0;
    for (int i = 0; i < HIST_MAX; i++) {
        if (rx->hist[i].to[0] == '\0') {
            slot = i;
            break;
        }
        if (rx->hist[i].slot < rx->hist[slot].slot) {
            slot = i;
        }
    }
    hist_t *h = &rx->hist[slot];
    snprintf(h->to, sizeof(h->to), "%s", to);
    snprintf(h->de, sizeof(h->de), "%s", de);
    h->f_de = f;
    h->slot = rx->slot_no[proto];
    h->proto = (uint8_t)proto;
}

static bool hist_recent(const ftx_rx_t *rx, const hist_t *h, ftx_proto_t proto)
{
    return h->to[0] != '\0' && h->proto == proto && rx->slot_no[proto] - h->slot <= HIST_SLOTS &&
           rx->slot_no[proto] != h->slot;
}

// Where `call` last transmitted, or < 0 if not heard sending.
static float hist_freq(const ftx_rx_t *rx, ftx_proto_t proto, const char *call)
{
    float f = -1.0f;
    uint32_t best = 0;
    for (int i = 0; i < HIST_MAX; i++) {
        const hist_t *h = &rx->hist[i];
        if (hist_recent(rx, h, proto) && strcmp(h->de, call) == 0 && (f < 0.0f || h->slot >= best)) {
            f = h->f_de, best = h->slot;
        }
    }
    return f;
}

// "to de ...": callsign fields and message type known; sent at f.
static void hyp_add(ftx_rx_t *rx, ftx_proto_t proto, const char *to, const char *de, float f)
{
    if (rx->n_hyp >= MAX_HYP || f < 0.0f) {
        return;
    }
    ftx_message_t m;
    if (ftx_message_encode_std(&m, &s_hash_if, to, de, "RR73") != FTX_MESSAGE_RC_OK) {
        return;
    }
    hyp_t *y = &rx->hyp[rx->n_hyp];
    memset(y, 0, sizeof(*y));
    // c28 r1 c28 r1 (bits 0-57) and i3 (74-76).
    for (int i = 0; i < 77; i++) {
        if (i < 58 || i >= 74) {
            y->ap.mask[i / 8] |= (uint8_t)(0x80 >> (i % 8));
        }
    }
    for (int i = 0; i < 10; i++) {
        uint8_t b = proto == FTX_FT4 ? m.payload[i] ^ kFT4_XOR_sequence[i] : m.payload[i];
        y->ap.bits[i] = b & y->ap.mask[i];
    }
    for (int k = 0; k < rx->n_hyp; k++) {
        if (memcmp(&rx->hyp[k].ap, &y->ap, sizeof(y->ap)) == 0 && fabsf(rx->hyp[k].f - f) < 1.0f) {
            return;
        }
    }
    y->f = f;
    rx->n_hyp++;
}

// What the last few slots' QSOs make likely in this one: a station that
// called CQ calls again; in "A B ...", B sends to A again and A answers B
// (on A's frequency, if A has been heard).
static void hyp_build(ftx_rx_t *rx, ftx_proto_t proto)
{
    rx->n_hyp = 0;
    for (int i = 0; i < HIST_MAX; i++) {
        const hist_t *h = &rx->hist[i];
        if (!hist_recent(rx, h, proto)) {
            continue;
        }
        hyp_add(rx, proto, h->to, h->de, h->f_de);
        if (strcmp(h->to, "CQ") != 0) {
            hyp_add(rx, proto, h->de, h->to, hist_freq(rx, proto, h->to));
        }
    }
}

int ftx_rx_decode_stream(ftx_rx_t *rx, ftx_stream_t *s, ftx_decode_t *out, int max_out, ftx_stats_t *stats,
                         ftx_pass_cb_t cb, void *ctx)
{
    // A slot shorter than FTX_GAIN_S, or the last partial block's worth.
    if (s->gain == 0.0f) {
        stream_set_gain(s);
    }
    stream_run(s);
    const ftx_proto_t proto = s->proto;
    float *work = s->work;
    const int n = s->n < rx->max_samples ? s->n : rx->max_samples;
    // Pass 1 reads the stream's waterfall; later passes rebuild this one
    // from the audio with signals subtracted. Same layout.
    monitor_t *mon = &s->mon[proto];
    const ftx_waterfall_t *wf = &mon->wf;
    ftx_candidate_t *cands = rx->cands;
    ftx_message_t *seen = rx->seen;
    ftx_candidate_t *seen_cand = rx->seen_cand;
    // A candidate that failed in the previous pass, at a frequency where
    // nothing was subtracted since, sees the same waterfall and would fail
    // again: it is skipped. "Near": the two signals' tones overlap, with a
    // tone spacing to spare.
    const int n_tones = proto == FTX_FT4 ? 4 : 8;
    const float near_hz = (float)(n_tones + 1) / mon->symbol_period;
    int n_failed = 0, n_subtracted = 0, skipped = 0;
    // Hann window: noise bandwidth 1.5 bins; bins are rate / nfft apart.
    const float bin_bw = 1.5f * (float)rx->rate / (float)mon->nfft;
    const int bs = mon->block_size;
    int n_seen = 0, n_out = 0, total_cand = 0, pass = 0;
    int64_t t_wf = 0, t_search = 0, t_noise = 0, t_decode = 0;
    s_active = rx;
    rx->slot_no[proto]++;
    if (rx->ap_on) {
        hyp_build(rx, proto);
    }
    const int64_t t_begin = now_us();
    bool out_of_time = false;
    for (pass = 0; pass < rx->passes; pass++) {
        int64_t t0 = now_us();
        if (pass > 0) {
            mon = &rx->mon[proto];
            wf = &mon->wf;
            monitor_reset(mon);
            for (int pos = 0; pos + bs <= n; pos += bs) {
                monitor_process(mon, work + pos);
            }
        }
        if (rx->demod_mode) {
            ftx_demod_load(rx->demod, work, n);
        }
        int64_t t1 = now_us();
        int n_cand = ftx_find_candidates(wf, MAX_CANDIDATES, cands, MIN_SCORE);
        total_cand += n_cand;
        int64_t t2 = now_us();
        noise_baseline(wf, mon->symbol_period, rx->col_noise, rx->col_lvl, rx->column);
        int64_t t3 = now_us();

        const int first_new = n_seen, first_out = n_out;
        ftx_candidate_t *failed_prev = rx->failed[pass & 1], *failed_now = rx->failed[(pass + 1) & 1];
        int n_failed_now = 0;
        for (int c = 0; c < n_cand && n_seen < FTX_MAX_DECODES; c++) {
            const ftx_candidate_t *cand = &cands[c];
            if (rx->yield && c % 20 == 19) {
                rx->yield();
            }
            if (rx->budget_us && c % 8 == 0 && now_us() - t_begin > rx->budget_us) {
                out_of_time = true;
                break;
            }
            if (pass > 0 && unchanged_failure(cand, failed_prev, n_failed, rx->subtracted_hz, n_subtracted, near_hz,
                                              mon)) {
                skipped++;
                failed_now[n_failed_now++] = *cand; // still failed, still unchanged
                continue;
            }
            ftx_message_t msg;
            ftx_decode_status_t st = {0};
            float f0 = cand_hz(cand, mon);
            float t0s = (cand->time_offset + (float)cand->time_sub / wf->time_osr - 1.0f) * mon->symbol_period;
            bool ok = rx->demod_mode != 2 && ftx_decode_candidate(wf, cand, LDPC_ITERATIONS, &msg, &st);
            int ap_used = -1;
            if (!ok && rx->demod_mode) {
                // The hypotheses about a sender near this frequency.
                ftx_ap_t ap[MAX_HYP_CAND];
                int n_ap = 0;
                const float tol = 2.0f / mon->symbol_period;
                for (int k = 0; rx->ap_on && k < rx->n_hyp && n_ap < MAX_HYP_CAND; k++) {
                    if (fabsf(rx->hyp[k].f - f0) <= tol) {
                        ap[n_ap++] = rx->hyp[k].ap;
                    }
                }
                ok = ftx_demod_decode_ap(rx->demod, proto, f0, t0s, LDPC_ITERATIONS, ap, n_ap, &msg, &f0, &t0s,
                                         &st.ldpc_errors, &ap_used);
            }
            if (!ok) {
                failed_now[n_failed_now++] = *cand;
                continue;
            }
            bool dup = false;
            for (int k = 0; k < n_seen && !dup; k++) {
                dup = memcmp(seen[k].payload, msg.payload, sizeof(msg.payload)) == 0;
            }
            if (dup) {
                continue;
            }
            // A codeword with a good CRC (1 in 16384 by chance, so they turn
            // up once the decoder works hard) that is no valid message is
            // not kept, and nothing of it is subtracted.
            char text[FTX_TEXT_LEN];
            ftx_message_offsets_t offsets;
            if (ftx_message_decode(&msg, &s_hash_if, text, &offsets) != FTX_MESSAGE_RC_OK || text[0] == '\0') {
                failed_now[n_failed_now++] = *cand;
                continue;
            }
            if (rx->ap_on) {
                hist_add(rx, proto, text, f0);
            }
            seen_cand[n_seen] = *cand;
            rx->seen_f0[n_seen] = f0;
            rx->seen_t0[n_seen] = t0s;
            seen[n_seen++] = msg;
            if (n_out >= max_out) {
                continue;
            }
            ftx_decode_t *d = &out[n_out++];
            strcpy(d->text, text);
            d->freq_hz = f0;
            // A waterfall row's analysis frame ends one symbol after the row's
            // nominal time, so the best-matching row is one symbol late.
            d->dt_s = t0s - 0.5f;
            d->score = cand->score;
            d->ldpc_errors = st.ldpc_errors;
            d->ap = ap_used >= 0;
            d->snr_db = estimate_snr(wf, cand, &msg, rx->col_noise, bin_bw);
        }
        int64_t t4 = now_us();
        t_wf += t1 - t0, t_search += t2 - t1, t_noise += t3 - t2, t_decode += t4 - t3;
        if (cb) {
            cb(ctx, pass + 1, out, first_out, n_out);
        }
        // Another pass: only if this one found something, and if one more
        // like it (with its subtractions, about as long again) fits.
        const bool another_fits = !rx->budget_us || (t4 - t_begin) + (t4 - t0) <= rx->budget_us;
        if (out_of_time || n_seen == first_new || pass + 1 == rx->passes || !another_fits) {
            out_of_time = out_of_time || (!another_fits && n_seen > first_new && pass + 1 < rx->passes);
            pass++;
            break;
        }
        n_failed = n_failed_now;
        n_subtracted = 0;
        // Take this pass's signals out of the audio for the next.
        for (int k = first_new; k < n_seen; k++) {
            const ftx_candidate_t *cand = &seen_cand[k];
            rx->subtracted_hz[n_subtracted++] = cand_hz(cand, mon);
            uint8_t tones[FT4_NN > FT8_NN ? FT4_NN : FT8_NN];
            int nn;
            if (proto == FTX_FT4) {
                ft4_encode(seen[k].payload, tones);
                nn = FT4_NN;
            } else {
                ft8_encode(seen[k].payload, tones);
                nn = FT8_NN;
            }
            float f0 = rx->seen_f0[k], t0s = rx->seen_t0[k];
            ftx_subtract(rx->sub, proto, work, n, tones, nn, &f0, &t0s);
            if (rx->yield && (k - first_new) % 10 == 9) {
                rx->yield();
            }
            if (rx->budget_us && now_us() - t_begin > rx->budget_us) {
                out_of_time = true;
                break;
            }
        }
        t_decode += now_us() - t4;
        if (out_of_time) {
            pass++;
            break;
        }
    }
    hash_age(rx);
    s_active = NULL;

    if (stats) {
        stats->candidates = total_cand;
        stats->decoded = n_seen;
        stats->passes = pass;
        stats->skipped = skipped;
        stats->out_of_time = out_of_time;
        stats->gain_db = 20.0f * log10f(s->gain);
        stats->stream_ms = (int)(s->wf_us / 1000);
        stats->waterfall_ms = (int)(t_wf / 1000);
        stats->search_ms = (int)(t_search / 1000);
        stats->noise_ms = (int)(t_noise / 1000);
        stats->decode_ms = (int)(t_decode / 1000);
    }
    return n_out;
}

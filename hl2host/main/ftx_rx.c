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
#include <ft8/decode.h>
#include <ft8/encode.h>
#include <ft8/message.h>

// Decoder settings, as in ft8_lib's reference decoder.
#define MIN_SCORE 10
#define MAX_CANDIDATES 140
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

struct ftx_rx {
    monitor_t mon[2]; // indexed by ftx_proto_t
    int rate;
    float *block;     // one scaled block of audio
    float *col_noise; // noise power per waterfall column
    uint8_t *col_lvl; // mean level per waterfall column
    uint8_t *column;  // scratch: one waterfall column
    void (*yield)(void);
    hash_entry_t calls[HASH_SIZE];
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

float ftx_slot_seconds(ftx_proto_t proto) { return proto == FTX_FT4 ? FT4_SLOT_TIME : FT8_SLOT_TIME; }

ftx_rx_t *ftx_rx_create(int sample_rate)
{
    ftx_rx_t *rx = calloc(1, sizeof(*rx));
    if (!rx) {
        return NULL;
    }
    power_table_init();
    rx->rate = sample_rate;
    for (int p = 0; p < 2; p++) {
        monitor_config_t cfg = {
            .f_min = FTX_F_MIN_HZ,
            .f_max = FTX_F_MAX_HZ,
            .sample_rate = sample_rate,
            .time_osr = TIME_OSR,
            .freq_osr = FREQ_OSR,
            .protocol = p == FTX_FT8 ? FTX_PROTOCOL_FT8 : FTX_PROTOCOL_FT4,
        };
        monitor_init(&rx->mon[p], &cfg);
    }
    rx->block = malloc(sizeof(float) * (size_t)rx->mon[FTX_FT8].block_size);
    int cols = 0, rows = 0;
    for (int p = 0; p < 2; p++) {
        const ftx_waterfall_t *wf = &rx->mon[p].wf;
        cols = wf->freq_osr * wf->num_bins > cols ? wf->freq_osr * wf->num_bins : cols;
        rows = wf->max_blocks * wf->time_osr > rows ? wf->max_blocks * wf->time_osr : rows;
    }
    rx->col_noise = malloc(sizeof(float) * (size_t)cols);
    rx->col_lvl = malloc((size_t)cols);
    rx->column = malloc((size_t)(rows > cols ? rows : cols));
    if (!rx->block || !rx->col_noise || !rx->col_lvl || !rx->column || !rx->mon[0].wf.mag || !rx->mon[1].wf.mag) {
        ftx_rx_free(rx);
        return NULL;
    }
    return rx;
}

void ftx_rx_set_yield(ftx_rx_t *rx, void (*yield)(void)) { rx->yield = yield; }

void ftx_rx_free(ftx_rx_t *rx)
{
    if (!rx) {
        return;
    }
    monitor_free(&rx->mon[0]);
    monitor_free(&rx->mon[1]);
    free(rx->block);
    free(rx->col_noise);
    free(rx->col_lvl);
    free(rx->column);
    free(rx);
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

int ftx_rx_decode(ftx_rx_t *rx, ftx_proto_t proto, const float *audio, int n, ftx_decode_t *out, int max_out,
                  ftx_stats_t *stats)
{
    monitor_t *mon = &rx->mon[proto];
    monitor_reset(mon);

    // One gain for the whole slot, from its RMS.
    double sq = 0.0;
    for (int i = 0; i < n; i++) {
        sq += (double)audio[i] * audio[i];
    }
    float rms = n > 0 ? (float)sqrt(sq / n) : 0.0f;
    float max_gain = powf(10.0f, MAX_GAIN_DB / 20.0f);
    float gain = rms > TARGET_RMS / max_gain ? TARGET_RMS / rms : max_gain;

    int64_t t0 = now_us();
    const int bs = mon->block_size;
    for (int pos = 0; pos + bs <= n; pos += bs) {
        for (int i = 0; i < bs; i++) {
            rx->block[i] = audio[pos + i] * gain;
        }
        monitor_process(mon, rx->block);
    }

    const ftx_waterfall_t *wf = &mon->wf;
    static ftx_candidate_t cands[MAX_CANDIDATES];
    int64_t t1 = now_us();
    int n_cand = ftx_find_candidates(wf, MAX_CANDIDATES, cands, MIN_SCORE);
    int64_t t2 = now_us();

    s_active = rx;
    noise_baseline(wf, mon->symbol_period, rx->col_noise, rx->col_lvl, rx->column);
    int64_t t3 = now_us();
    // Hann window: noise bandwidth 1.5 bins; bins are rate / nfft apart.
    float bin_bw = 1.5f * (float)rx->rate / (float)mon->nfft;

    static ftx_message_t seen[FTX_MAX_DECODES];
    int n_seen = 0, n_out = 0;
    for (int c = 0; c < n_cand && n_seen < FTX_MAX_DECODES; c++) {
        const ftx_candidate_t *cand = &cands[c];
        if (rx->yield && c % 20 == 19) {
            rx->yield();
        }
        ftx_message_t msg;
        ftx_decode_status_t st;
        if (!ftx_decode_candidate(wf, cand, LDPC_ITERATIONS, &msg, &st)) {
            continue;
        }
        bool dup = false;
        for (int k = 0; k < n_seen && !dup; k++) {
            dup = memcmp(seen[k].payload, msg.payload, sizeof(msg.payload)) == 0;
        }
        if (dup) {
            continue;
        }
        seen[n_seen++] = msg;
        if (n_out >= max_out) {
            continue;
        }
        ftx_decode_t *d = &out[n_out++];
        ftx_message_offsets_t offsets;
        if (ftx_message_decode(&msg, &s_hash_if, d->text, &offsets) != FTX_MESSAGE_RC_OK) {
            strcpy(d->text, "(undecodable)");
        }
        d->freq_hz = (mon->min_bin + cand->freq_offset + (float)cand->freq_sub / wf->freq_osr) / mon->symbol_period;
        // A waterfall row's analysis frame ends one symbol after the row's
        // nominal time, so the best-matching row is one symbol late.
        d->dt_s = (cand->time_offset + (float)cand->time_sub / wf->time_osr - 1.0f) * mon->symbol_period - 0.5f;
        d->score = cand->score;
        d->ldpc_errors = st.ldpc_errors;
        d->snr_db = estimate_snr(wf, cand, &msg, rx->col_noise, bin_bw);
    }
    hash_age(rx);
    s_active = NULL;

    if (stats) {
        stats->candidates = n_cand;
        stats->decoded = n_seen;
        stats->gain_db = 20.0f * log10f(gain);
        int64_t t4 = now_us();
        stats->waterfall_ms = (int)((t1 - t0) / 1000);
        stats->search_ms = (int)((t2 - t1) / 1000);
        stats->noise_ms = (int)((t3 - t2) / 1000);
        stats->decode_ms = (int)((t4 - t3) / 1000);
    }
    return n_out;
}

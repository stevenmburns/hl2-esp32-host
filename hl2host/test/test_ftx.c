// FT8/FT4 receive tests: synthetic signals through the real chain
// (ssb_rx digital passband -> ftx_rx), and slot capture timing.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ftx_demod.h"
#include "ftx_log.h"
#include "ftx_rx.h"
#include "ftx_slot.h"
#include "ftx_subtract.h"
#include "ftx_synth.h"
#include "ssb_rx.h"

#include <ft8/ldpc.h>

// ft8_lib's own decoder, compiled in under other names for comparison.
void ref_bp_decode(float codeword[], int max_iters, uint8_t plain[], int *ok);

static int failures;
#define CHECK(c, ...)                                                          \
    do {                                                                       \
        if (!(c)) {                                                            \
            fprintf(stderr, "%s:%d: CHECK(%s) failed: ", __FILE__, __LINE__, #c); \
            fprintf(stderr, __VA_ARGS__);                                      \
            fprintf(stderr, "\n");                                             \
            failures++;                                                        \
        }                                                                      \
    } while (0)

#define IQ_RATE SSB_IN_RATE
#define AUDIO_RATE SSB_OUT_RATE
#define SLOT_MAX_S 15
#define CAPTURE_FT8_S 14.0
#define CAPTURE_FT4_S 6.5

static double iqd[2 * IQ_RATE * SLOT_MAX_S];
static int32_t iq[2 * IQ_RATE * SLOT_MAX_S];
static float audio[AUDIO_RATE * SLOT_MAX_S];
static ftx_decode_t dec[FTX_MAX_DECODES];
static int n_audio; // samples in audio[] from the last run_iq

// Build a slot of I/Q (noise + messages, scaled by level), run it through
// the digital passband and decode. Returns the decode count.
static int run_iq(ftx_rx_t *rx, ftx_proto_t proto, const synth_msg_t *msgs, int n_msgs, double level,
                  uint64_t seed, ftx_stats_t *st)
{
    const double capture = proto == FTX_FT4 ? CAPTURE_FT4_S : CAPTURE_FT8_S;
    const int n = (int)(capture * IQ_RATE);
    // Noise: total power 1e-4 (-40 dBFS) over 48 kHz, i.e. about -74 dBFS
    // in 2500 Hz, roughly an HL2 noise floor with the preamp on.
    const double noise_pow = 1e-4;
    synth_rng_t r = {.s = seed};
    double sd = sqrt(noise_pow / 2.0);
    for (int i = 0; i < 2 * n; i++) {
        iqd[i] = sd * synth_gauss(&r);
    }
    for (int k = 0; k < n_msgs; k++) {
        synth_add_iq(iqd, n, IQ_RATE, &msgs[k], noise_pow);
    }
    for (int i = 0; i < 2 * n; i++) {
        double v = iqd[i] * level * 8388607.0;
        iq[i] = (int32_t)lrint(v > 8388607.0 ? 8388607.0 : v < -8388607.0 ? -8388607.0 : v);
    }
    static ssb_rx_t s;
    ssb_rx_init(&s, SSB_USB, 100.0f, 3100.0f);
    n_audio = ssb_rx_process(&s, iq, n, audio, (int)(sizeof(audio) / sizeof(audio[0])));
    return ftx_rx_decode(rx, proto, audio, n_audio, dec, FTX_MAX_DECODES, st);
}

static const ftx_decode_t *find(int n, const char *text)
{
    for (int i = 0; i < n; i++) {
        if (strcmp(dec[i].text, text) == 0) {
            return &dec[i];
        }
    }
    return NULL;
}

static void check_decodes(const char *what, int n, const synth_msg_t *want, int n_want, double snr_tol)
{
    for (int k = 0; k < n_want; k++) {
        const ftx_decode_t *d = find(n, want[k].text);
        if (want[k].freq_hz < 0) {
            CHECK(d == NULL, "%s: opposite-sideband \"%s\" was decoded", what, want[k].text);
            continue;
        }
        CHECK(d != NULL, "%s: \"%s\" not decoded", what, want[k].text);
        if (!d) {
            continue;
        }
        CHECK(fabs(d->freq_hz - want[k].freq_hz) <= 3.2, "%s: \"%s\" at %.1f Hz, sent at %.1f", what,
              want[k].text, d->freq_hz, want[k].freq_hz);
        // The chain delays audio by ~14 ms; time resolution is 80 ms (FT8).
        double dt_tol = want[k].proto == FTX_FT4 ? 0.03 : 0.09;
        CHECK(fabs(d->dt_s - want[k].dt_s) <= dt_tol, "%s: \"%s\" DT %.3f, sent %.3f", what, want[k].text,
              d->dt_s, want[k].dt_s);
        CHECK(fabs(d->snr_db - want[k].snr_db) <= snr_tol, "%s: \"%s\" SNR %.1f dB, sent %.1f", what,
              want[k].text, d->snr_db, want[k].snr_db);
    }
    // Nothing else.
    int expected = 0;
    for (int k = 0; k < n_want; k++) {
        expected += want[k].freq_hz > 0;
    }
    CHECK(n == expected, "%s: %d decodes, expected %d", what, n, expected);
    if (n != expected) {
        for (int i = 0; i < n; i++) {
            fprintf(stderr, "   %+5.1f dB %+5.2f s %6.1f Hz  %s\n", dec[i].snr_db, dec[i].dt_s, dec[i].freq_hz,
                    dec[i].text);
        }
    }
}

static const synth_msg_t ft8_band[] = {
    {FTX_FT8, "CQ K1ABC FN42", 600.0, 0.0, -8.0},
    {FTX_FT8, "K1ABC W9XYZ EN37", 1212.5, 0.3, -12.0},
    {FTX_FT8, "W9XYZ K1ABC -15", 1850.0, -0.2, 0.0},
    {FTX_FT8, "W9XYZ K1ABC RR73", 2400.0, 0.5, -15.0},
    {FTX_FT8, "CQ DX G4ABC IO91", 2900.0, 0.1, -5.0},
    // Strong signal on the wrong sideband: must not appear.
    {FTX_FT8, "CQ JA1XYZ PM95", -1500.0, 0.0, 10.0},
};
#define N_FT8_BAND (int)(sizeof(ft8_band) / sizeof(ft8_band[0]))

static void test_ft8_band(ftx_rx_t *rx)
{
    ftx_stats_t st;
    int n = run_iq(rx, FTX_FT8, ft8_band, N_FT8_BAND, 1.0, 1, &st);
    check_decodes("FT8", n, ft8_band, N_FT8_BAND, 1.0);
    printf("  FT8 band: %d decodes from %d candidates\n", n, st.candidates);
    for (int i = 0; i < n; i++) {
        printf("   %+5.1f dB %+5.2f s %6.1f Hz  %s\n", dec[i].snr_db, dec[i].dt_s, dec[i].freq_hz, dec[i].text);
    }
}

// The level correction makes decoding independent of the input level.
static void test_levels(ftx_rx_t *rx)
{
    const double levels_db[] = {-60.0, -30.0, 18.0};
    for (size_t i = 0; i < sizeof(levels_db) / sizeof(levels_db[0]); i++) {
        char what[32];
        snprintf(what, sizeof(what), "FT8 at %+.0f dB", levels_db[i]);
        int n = run_iq(rx, FTX_FT8, ft8_band, N_FT8_BAND, pow(10.0, levels_db[i] / 20.0), 1, NULL);
        check_decodes(what, n, ft8_band, N_FT8_BAND, 1.0);
    }
}

static void test_ft4(ftx_rx_t *rx)
{
    static const synth_msg_t ft4_band[] = {
        {FTX_FT4, "CQ K1ABC FN42", 700.0, 0.0, -6.0},
        {FTX_FT4, "K1ABC W9XYZ EN37", 1500.0, 0.2, -10.0},
        {FTX_FT4, "W9XYZ K1ABC R-07", 2300.0, -0.1, 3.0},
        {FTX_FT4, "CQ JA1XYZ PM95", -1200.0, 0.0, 10.0},
    };
    ftx_stats_t st;
    int n = run_iq(rx, FTX_FT4, ft4_band, 4, 1.0, 2, &st);
    check_decodes("FT4", n, ft4_band, 4, 1.5);
    printf("  FT4 band: %d decodes from %d candidates\n", n, st.candidates);
}

// Noise only: no false decodes over many slots.
static void test_noise_only(ftx_rx_t *rx)
{
    int false_decodes = 0;
    for (int seed = 100; seed < 110; seed++) {
        false_decodes += run_iq(rx, FTX_FT8, NULL, 0, 1.0, (uint64_t)seed, NULL);
    }
    CHECK(false_decodes == 0, "%d false decodes in 10 slots of noise", false_decodes);
}

// The laptop's deep settings (fine demodulation, then OSD): the same clean
// decodes on the test bands, still no false decodes in noise (OSD finds a
// codeword with a good CRC now and then: those must not get through), and
// more weak signals than the default.
static void test_deep(ftx_rx_t *rx)
{
    static const synth_msg_t weak = {FTX_FT8, "K1ABC W9XYZ EN37", 1300.0, 0.1, -19.5};
    int weak_default = 0, weak_deep = 0;
    for (int seed = 300; seed < 316; seed++) {
        int n = run_iq(rx, FTX_FT8, &weak, 1, 1.0, (uint64_t)seed, NULL);
        weak_default += find(n, weak.text) != NULL;
    }
    ftx_rx_set_demod(rx, 1);
    ftx_demod_set_osd(2, 20, 1.0f);
    for (int seed = 300; seed < 316; seed++) {
        int n = run_iq(rx, FTX_FT8, &weak, 1, 1.0, (uint64_t)seed, NULL);
        weak_deep += find(n, weak.text) != NULL;
    }
    int n = run_iq(rx, FTX_FT8, ft8_band, N_FT8_BAND, 1.0, 1, NULL);
    check_decodes("deep FT8", n, ft8_band, N_FT8_BAND, 1.0);
    int false_decodes = 0;
    for (int seed = 400; seed < 420; seed++) {
        false_decodes += run_iq(rx, FTX_FT8, NULL, 0, 1.0, (uint64_t)seed, NULL);
        false_decodes += run_iq(rx, FTX_FT4, NULL, 0, 1.0, (uint64_t)seed, NULL);
    }
    ftx_demod_set_osd(0, 0, 1.0f);
    ftx_rx_set_demod(rx, 0);
    printf("  deep: weak -19.5 dB message %d/16 (default %d/16), %d false decodes in 40 noise slots\n", weak_deep,
           weak_default, false_decodes);
    CHECK(false_decodes == 0, "deep: %d false decodes in 40 slots of noise", false_decodes);
    CHECK(weak_deep >= weak_default + 3, "deep: weak message %d/16, default %d/16", weak_deep, weak_default);
}

// A priori decoding: a slot of QSOs in progress, then the replies they
// predict, too weak to decode without knowing the callsigns.
static const synth_msg_t ap_prime[] = {
    {FTX_FT8, "CQ K1ABC FN42", 1000.0, 0.0, -10.0},  {FTX_FT8, "K1ABC W9XYZ EN37", 1500.0, 0.2, -10.0},
    {FTX_FT8, "CQ N7QQ DM43", 400.0, 0.1, -12.0},    {FTX_FT8, "VE3AB K2XY -11", 700.0, -0.1, -8.0},
    {FTX_FT8, "K2XY VE3AB R-09", 2100.0, 0.3, -9.0}, {FTX_FT8, "G4ABC JA1XYZ PM95", 2500.0, 0.0, -11.0},
    {FTX_FT8, "CQ DL1ZZ JO62", 1800.0, 0.4, -10.0},  {FTX_FT8, "W1AW KH6XX BL11", 2800.0, -0.2, -12.0},
};
#define N_AP_PRIME (int)(sizeof(ap_prime) / sizeof(ap_prime[0]))

static void test_ap(void)
{
    ftx_rx_t *rx = ftx_rx_create(8000);
    ftx_rx_set_demod(rx, 1);
    ftx_demod_set_osd(2, 20, 1.0f);
    static const synth_msg_t reply = {FTX_FT8, "W9XYZ K1ABC -15", 1000.0, 0.1, -21.0};
    int with_ap = 0, without = 0, flagged = 0;
    for (int on = 0; on < 2; on++) {
        ftx_rx_set_ap(rx, on);
        for (int seed = 500; seed < 516; seed++) {
            int n = run_iq(rx, FTX_FT8, ap_prime, N_AP_PRIME, 1.0, (uint64_t)seed, NULL);
            if (on) {
                check_decodes("a priori: priming slot", n, ap_prime, N_AP_PRIME, 2.0);
            }
            n = run_iq(rx, FTX_FT8, &reply, 1, 1.0, (uint64_t)seed + 100, NULL);
            const ftx_decode_t *d = find(n, reply.text);
            *(on ? &with_ap : &without) += d != NULL;
            flagged += on && d && d->ap;
        }
    }
    // Noise only, with the history full of QSOs: 3 slots after each priming.
    int false_decodes = 0;
    for (int seed = 600; seed < 610; seed++) {
        run_iq(rx, FTX_FT8, ap_prime, N_AP_PRIME, 1.0, (uint64_t)seed, NULL);
        for (int k = 1; k <= 3; k++) {
            false_decodes += run_iq(rx, FTX_FT8, NULL, 0, 1.0, (uint64_t)seed * 10 + (uint64_t)k, NULL);
        }
    }
    ftx_demod_set_osd(0, 0, 1.0f);
    ftx_rx_free(rx);
    printf("  a priori: weak -21 dB reply %d/16 (without %d/16, %d marked), %d false decodes in 30 noise slots\n",
           with_ap, without, flagged, false_decodes);
    CHECK(false_decodes == 0, "a priori: %d false decodes in 30 slots of noise", false_decodes);
    CHECK(with_ap >= without + 6, "a priori: weak reply %d/16, without %d/16", with_ap, without);
    CHECK(flagged >= with_ap - without, "a priori: %d marked", flagged);
}

// ---- Decode log (the web page's JSON) ---------------------------------------

static int count_str(const char *s, const char *sub)
{
    int n = 0;
    for (const char *p = strstr(s, sub); p; p = strstr(p + 1, sub)) {
        n++;
    }
    return n;
}

static void test_log(void)
{
    static ftx_log_entry_t store[8];
    ftx_log_t log;
    ftx_log_init(&log, store, 8);
    static char buf[4096];
    int n = ftx_log_json(&log, 0, buf, sizeof(buf));
    CHECK(n > 0 && strcmp(buf, "{\"decodes\":[],\"last\":0,\"more\":false}") == 0, "log: empty: %s", buf);

    ftx_decode_t d = {.snr_db = -12.4f, .dt_s = 0.23f, .freq_hz = 1234.4f, .ap = true};
    snprintf(d.text, sizeof(d.text), "CQ K1ABC FN42");
    ftx_log_add(&log, 1797000000, FTX_FT8, 14074000, &d);
    n = ftx_log_json(&log, 0, buf, sizeof(buf));
    CHECK(strstr(buf, "{\"seq\":1,\"t\":1797000000,\"proto\":\"FT8\",\"dial\":14074000,\"snr\":-12,\"dt\":0.2,"
                      "\"freq\":1234,\"ap\":true,\"text\":\"CQ K1ABC FN42\"}") != NULL,
          "log: one entry: %s", buf);
    CHECK(strstr(buf, "\"last\":1,") != NULL, "log: last: %s", buf);

    // Quotes and backslashes (free text can hold neither, but the JSON
    // must survive anything).
    snprintf(d.text, sizeof(d.text), "A\"B\\C");
    ftx_log_add(&log, 1797000000, FTX_FT4, 14080000, &d);
    ftx_log_json(&log, 1, buf, sizeof(buf));
    CHECK(strstr(buf, "\"text\":\"A\\\"B\\\\C\"") != NULL && strstr(buf, "\"proto\":\"FT4\"") != NULL,
          "log: escaping: %s", buf);
    CHECK(count_str(buf, "\"seq\"") == 1, "log: since 1 gives only entry 2: %s", buf);

    // Wrap: 20 entries in a ring of 8 keep 13..20.
    snprintf(d.text, sizeof(d.text), "K1ABC W9XYZ -15");
    for (int i = 3; i <= 20; i++) {
        ftx_log_add(&log, 1797000015, FTX_FT8, 14074000, &d);
    }
    ftx_log_json(&log, 0, buf, sizeof(buf));
    CHECK(count_str(buf, "\"seq\"") == 8 && strstr(buf, "{\"seq\":13,") && strstr(buf, "\"last\":20,"),
          "log: wrap: %s", buf);

    // Too little room: some entries, "more", and "last" where it stopped.
    n = ftx_log_json(&log, 0, buf, 400);
    CHECK(n > 0 && n < 400 && strstr(buf, "\"more\":true") != NULL, "log: partial: %s", buf);
    int got = count_str(buf, "\"seq\"");
    char want[32];
    snprintf(want, sizeof(want), "\"last\":%d,", 12 + got);
    CHECK(got >= 1 && got < 8 && strstr(buf, want) != NULL, "log: partial last (%d entries): %s", got, buf);

    // A page that saw more than the board has (the board restarted).
    ftx_log_json(&log, 500, buf, sizeof(buf));
    CHECK(strstr(buf, "\"decodes\":[]") && strstr(buf, "\"last\":20,"), "log: since > newest: %s", buf);
    CHECK(ftx_log_json(&log, 0, buf, 20) == -1, "log: tiny buffer");
}

// ---- Slot capture -----------------------------------------------------------
// Each test streams "audio" whose value is the sample's index, so a
// captured buffer shows exactly which samples it holds.

#define SR 8000
#define CAP (15 * SR)
static float sb0[CAP], sb1[CAP];

typedef struct {
    ftx_slot_t s;
    double true_t0;   // wall time of sample 0, seconds
    double rate;      // the HL2's true sample rate
    uint64_t idx;     // next sample index
    synth_rng_t rng;
    double max_delay; // arrival delay: uniform 0..max_delay seconds
    int taken;        // slots the consumer has taken
    int64_t last_slot;
    double first_err; // first sample's position error in the last slot, samples
    double worst_err;
    int auto_release;
} stream_t;

static void stream_init(stream_t *st, double t0, double rate, double max_delay)
{
    memset(st, 0, sizeof(*st));
    ftx_slot_init(&st->s, sb0, sb1, CAP, SR);
    st->true_t0 = t0;
    st->rate = rate;
    st->rng.s = 7;
    st->max_delay = max_delay;
    st->auto_release = 1;
}

// Check a handed-over buffer: sample k must be the one taken at slot start
// + k / SR (allowing for the HL2's rate offset).
static void consume(stream_t *st)
{
    int64_t slot;
    int b = ftx_slot_take(&st->s, &slot);
    if (b < 0) {
        return;
    }
    if (slot == st->last_slot && st->taken) {
        return; // already checked, consumer still holding it
    }
    double slot_t = slot * (st->s.slot_us / 1e6);
    double want0 = (slot_t - st->true_t0) * st->rate; // index at slot start
    const float *buf = st->s.buf[b];
    // Skip the silence padding (sample values are indices, so only the very
    // first sample of the stream is a genuine 0, and it is followed by 1).
    int k = 0;
    while (k + 1 < st->s.capture_n && buf[k] == 0.0f && buf[k + 1] != 1.0f) {
        k++;
    }
    double err = buf[k] - (want0 + k * st->rate / SR);
    st->first_err = err;
    int last = st->s.capture_n - 1;
    double err_last = buf[last] - (want0 + last * st->rate / SR);
    if (fabs(err) > st->worst_err) {
        st->worst_err = fabs(err);
    }
    if (fabs(err_last) > st->worst_err) {
        st->worst_err = fabs(err_last);
    }
    // Contiguous within the buffer.
    for (int j = k + 1; j < st->s.capture_n; j++) {
        if (buf[j] != buf[j - 1] + 1.0f) {
            CHECK(0, "slot %lld: sample %d is %.0f after %.0f", (long long)slot, j, buf[j], buf[j - 1]);
            break;
        }
    }
    st->taken++;
    st->last_slot = slot;
    if (st->auto_release) {
        ftx_slot_release(&st->s);
    }
}

// Stream for `seconds` in 21-sample chunks (one EP6 packet at 8 kHz).
static void stream_run(stream_t *st, double seconds)
{
    static float chunk[21];
    uint64_t end = st->idx + (uint64_t)(seconds * st->rate);
    while (st->idx < end) {
        for (int i = 0; i < 21; i++) {
            chunk[i] = (float)(st->idx + (uint64_t)i);
        }
        double t_last = st->true_t0 + (double)(st->idx + 20) / st->rate;
        double delay = st->max_delay * synth_uniform(&st->rng);
        ftx_slot_push(&st->s, chunk, 21, (int64_t)llround((t_last + delay) * 1e6));
        st->idx += 21;
        consume(st);
    }
}

static void test_slot_alignment(void)
{
    static stream_t st;
    // Join 3 s into a slot (t0 = 1.5e9 s is a slot boundary for FT8 and FT4): that slot is
    // skipped, the next ones are captured from their first sample.
    stream_init(&st, 1.5e9 + 3.0, SR, 0.0);
    stream_run(&st, 60.0);
    CHECK(st.s.skipped == 1, "skipped %u", st.s.skipped);
    CHECK(st.taken == 3, "took %d slots", st.taken); // the slots at 15, 30 and 45 s
    CHECK(st.worst_err <= 1.0, "alignment error %.1f samples", st.worst_err);
    CHECK(st.s.dropped == 0 && st.s.reanchored == 0, "dropped %u reanchored %u", st.s.dropped,
          st.s.reanchored);

    // Joining 0.3 s in: captured, with 0.3 s of silence first.
    stream_init(&st, 1.5e9 + 0.3, SR, 0.0);
    int64_t slot;
    stream_run(&st, 14.0); // ends at 14.3 s: past the 14.0 s capture
    CHECK(st.taken == 1 && st.s.skipped == 0, "late join: took %d, skipped %u", st.taken, st.s.skipped);
    CHECK(st.worst_err <= 1.0, "late join: alignment error %.1f samples", st.worst_err);
    (void)slot;
}

static void test_slot_jitter_and_drift(void)
{
    static stream_t st;
    // WiFi bursts: arrivals 0..30 ms late. The anchor averages them out to
    // the mean delay, 15 ms = 120 samples, which shows as samples arriving
    // "early" in the buffer.
    stream_init(&st, 1.5e9 + 0.0, SR, 0.030);
    stream_run(&st, 300.0);
    CHECK(st.worst_err <= 0.030 * SR, "jitter: worst alignment %.0f samples", st.worst_err);
    CHECK(st.s.reanchored == 0, "reanchored %u", st.s.reanchored);
    CHECK(st.taken >= 19, "took %d", st.taken);

    // HL2 clock 200 ppm fast for 20 minutes: the anchor follows it.
    stream_init(&st, 1.5e9 + 0.0, SR * (1.0 + 200e-6), 0.0);
    stream_run(&st, 1200.0);
    // The anchor lags a drifting clock by drift x tau = 2 ms, and a buffer
    // filled at the fast rate is 200 ppm x 14 s = 2.8 ms long at its end.
    // Without tracking the error would reach 240 ms after 20 minutes.
    CHECK(st.worst_err <= 0.008 * SR, "drift: worst alignment %.0f samples", st.worst_err);
    CHECK(st.s.reanchored == 0, "reanchored %u", st.s.reanchored);
}

static void test_slot_busy_and_gap(void)
{
    static stream_t st;
    stream_init(&st, 1.5e9 + 0.0, SR, 0.0);
    st.auto_release = 0;
    stream_run(&st, 14.5); // slot 0 handed over and held
    CHECK(st.taken == 1, "took %d", st.taken);
    int64_t s0;
    int b0 = ftx_slot_take(&st.s, &s0);
    float first = st.s.buf[b0][100];
    stream_run(&st, 15.0); // slot 1 completes while slot 0 is held
    CHECK(st.s.dropped == 1, "dropped %u", st.s.dropped);
    CHECK(st.s.buf[b0][100] == first, "held buffer was overwritten");
    ftx_slot_release(&st.s);
    st.auto_release = 1;
    stream_run(&st, 15.0); // slot 2 goes through
    CHECK(st.taken == 2 && st.s.captured == 2, "took %d captured %u", st.taken, st.s.captured);

    // A 2 s gap in the stream (HL2 restarted): re-anchor, skip the slot in
    // progress, then carry on.
    stream_init(&st, 1.5e9 + 0.0, SR, 0.0);
    stream_run(&st, 20.0);
    st.true_t0 += 2.0; // samples now arrive 2 s later than the count implies
    stream_run(&st, 40.0);
    CHECK(st.s.reanchored == 1, "reanchored %u", st.s.reanchored);
    CHECK(st.worst_err <= 1.0, "after gap: alignment %.1f samples", st.worst_err);
    CHECK(st.taken == 3, "took %d", st.taken); // 0, then 30 and 45 s (15 s slot cut by the gap)

    // A 0.6 s jump 3 s into a slot: that slot must not be handed over with
    // its two halves misaligned.
    stream_init(&st, 1.5e9 + 0.0, SR, 0.0);
    stream_run(&st, 18.0);
    st.true_t0 += 0.6;
    stream_run(&st, 30.0);
    CHECK(st.s.reanchored == 1 && st.s.skipped == 1, "small jump: reanchored %u skipped %u", st.s.reanchored,
          st.s.skipped);
    CHECK(st.worst_err <= 1.0, "small jump: alignment %.1f samples", st.worst_err);
    CHECK(st.taken == 2, "small jump: took %d", st.taken); // the slots at 0 and 30 s

    // FT4: 7.5 s slots, 6.5 s captured.
    stream_init(&st, 1.5e9 + 0.0, SR, 0.0);
    ftx_slot_set_period(&st.s, 7.5, 6.5);
    stream_run(&st, 30.0);
    CHECK(st.taken == 4 && st.s.capture_n == 52000, "FT4: took %d, capture %d", st.taken, st.s.capture_n);
}

// ---- LDPC -------------------------------------------------------------------
// Our bp_decode against ft8_lib's on noisy codewords: same outcome, bar the
// odd case decided by float rounding at the margin.

static void codeword_bits(const uint8_t *payload, uint8_t *bits)
{
    uint8_t tones[FT8_NN];
    ft8_encode(payload, tones);
    int b = 0;
    for (int k = 0; k < FT8_NN; k++) {
        if (k < 7 || (k >= 36 && k < 43) || k >= 72) {
            continue; // Costas sync
        }
        int v = 0;
        while (kFT8_Gray_map[v] != tones[k]) {
            v++;
        }
        bits[b++] = (uint8_t)((v >> 2) & 1);
        bits[b++] = (uint8_t)((v >> 1) & 1);
        bits[b++] = (uint8_t)(v & 1);
    }
}

static void test_ldpc_matches_reference(void)
{
    synth_rng_t r = {.s = 42};
    int trials = 0, agree = 0, ok_ref = 0, ok_ours = 0, wrong = 0;
    for (double sigma = 0.6; sigma <= 1.21; sigma += 0.15) {
        for (int t = 0; t < 400; t++) {
            uint8_t payload[10] = {0};
            for (int i = 0; i < 10; i++) {
                payload[i] = (uint8_t)(synth_uniform(&r) * 256.0);
            }
            payload[9] &= 0xF8; // 77 bits
            uint8_t bits[FTX_LDPC_N];
            codeword_bits(payload, bits);
            float llr[FTX_LDPC_N], llr2[FTX_LDPC_N];
            for (int i = 0; i < FTX_LDPC_N; i++) {
                llr[i] = llr2[i] = (float)(2.0 / (sigma * sigma) * ((bits[i] ? 1.0 : -1.0) + sigma * synth_gauss(&r)));
            }
            uint8_t p1[FTX_LDPC_N], p2[FTX_LDPC_N];
            int e1, e2;
            ref_bp_decode(llr, 25, p1, &e1);
            bp_decode(llr2, 25, p2, &e2);
            trials++;
            ok_ref += e1 == 0;
            ok_ours += e2 == 0;
            if (e2 == 0 && memcmp(p2, bits, FTX_LDPC_N) != 0) {
                wrong++;
            }
            agree += (e1 == 0) == (e2 == 0) && (e1 != 0 || memcmp(p1, p2, FTX_LDPC_N) == 0);
        }
    }
    printf("  LDPC: %d trials, ft8_lib decoded %d, ours %d, outcomes agree in %d\n", trials, ok_ref, ok_ours, agree);
    CHECK(agree >= trials * 995 / 1000, "outcomes differ in %d of %d trials", trials - agree, trials);
    CHECK(ok_ours >= ok_ref - trials / 500, "ours decoded %d, ft8_lib %d", ok_ours, ok_ref);
    CHECK(ok_ref > trials / 4 && ok_ref < trials * 9 / 10, "test range: ft8_lib decoded %d of %d", ok_ref, trials);
    CHECK(wrong == 0, "%d decodes to the wrong codeword", wrong);
}

// ---- Subtraction ------------------------------------------------------------

// A clean signal, started from the decoder's coarse frequency and time: the
// refinement finds the true ones, and subtraction leaves little behind,
// also when the signal fades.
static void subtract_one(ftx_proto_t proto, double fade_hz)
{
    const int rate = AUDIO_RATE;
    const int n = (int)(CAPTURE_FT8_S * rate);
    synth_msg_t m = {proto, "K1ABC W9XYZ EN37", 1003.3, 0.217, 0.0};
    memset(audio, 0, sizeof(float) * (size_t)n);
    synth_add_audio(audio, n, rate, &m, 1e-4);
    double e0 = 0.0;
    for (int i = 0; i < n; i++) {
        if (fade_hz > 0) {
            audio[i] *= (float)(1.0 + 0.6 * sin(2.0 * M_PI * fade_hz * i / rate));
        }
        e0 += (double)audio[i] * audio[i];
    }
    uint8_t tones[FT4_NN];
    int nn = synth_tones(proto, m.text, tones);
    const double period = proto == FTX_FT4 ? FT4_SYMBOL_PERIOD : FT8_SYMBOL_PERIOD;
    // Guesses as far off as the decoder's grid allows: 0.45 of half a tone
    // spacing, and 0.45 of half a symbol.
    float f0 = (float)(m.freq_hz + 0.45 * 0.5 / period);
    float t0 = (float)(0.5 + m.dt_s - 0.45 * 0.5 * period);
    ftx_sub_t *sub = ftx_sub_create(rate, n);
    ftx_subtract(sub, proto, audio, n, tones, nn, &f0, &t0);
    ftx_sub_free(sub);
    double e1 = 0.0;
    for (int i = 0; i < n; i++) {
        e1 += (double)audio[i] * audio[i];
    }
    double left_db = 10.0 * log10(e1 / e0);
    const char *what = proto == FTX_FT4 ? "FT4" : "FT8";
    printf("  subtract %s%s: residual %.1f dB, f %+.2f Hz, t %+.1f ms\n", what, fade_hz > 0 ? " (fading)" : "",
           left_db, f0 - m.freq_hz, 1e3 * (t0 - 0.5 - m.dt_s));
    CHECK(fabs(f0 - m.freq_hz) <= 0.04 / period, "%s: refined frequency off by %.2f Hz", what, f0 - m.freq_hz);
    CHECK(fabs(t0 - 0.5 - m.dt_s) <= 0.03 * period, "%s: refined start off by %.1f ms", what,
          1e3 * (t0 - 0.5 - m.dt_s));
    CHECK(left_db <= -20.0, "%s%s: %.1f dB of the signal left after subtraction", what,
          fade_hz > 0 ? " (fading)" : "", left_db);
}

static void test_subtract(void)
{
    subtract_one(FTX_FT8, 0.0);
    subtract_one(FTX_FT8, 0.2);
    subtract_one(FTX_FT4, 0.0);
}

// A weak signal under a strong one, 12.5 Hz apart: only a second pass, on
// the audio with the strong one subtracted, decodes it.
static void test_overlap(ftx_rx_t *rx)
{
    static const synth_msg_t pair[] = {
        {FTX_FT8, "CQ K1ABC FN42", 1000.0, 0.0, 6.0},
        {FTX_FT8, "W9XYZ G4ABC IO91", 1012.5, 0.24, -10.0},
    };
    ftx_rx_set_passes(rx, 1);
    int n1 = run_iq(rx, FTX_FT8, pair, 2, 1.0, 7, NULL);
    bool weak1 = find(n1, pair[1].text) != NULL;
    ftx_rx_set_passes(rx, FTX_DEFAULT_PASSES);
    ftx_stats_t st;
    int n = run_iq(rx, FTX_FT8, pair, 2, 1.0, 7, &st);
    printf("  overlap: one pass %d decodes, %d passes %d decodes\n", n1, st.passes, n);
    CHECK(!weak1, "test premise: the weak signal decoded without subtraction");
    check_decodes("overlap", n, pair, 2, 1.5);
}

// The board feeds a slot as it arrives, a few samples at a time, and shows
// each pass's decodes as the pass ends. Fed in odd-sized chunks (crossing
// the level-setting second and the waterfall blocks at arbitrary points),
// the decodes are exactly those of the slot fed at once; the per-pass
// reports add up to them, strong signal first, the one under it second.
typedef struct {
    int calls, last_pass, total_new, new_by_pass[8];
    bool order_ok;
    char first_text[FTX_TEXT_LEN];
} pass_log_t;

static void on_pass(void *ctx, int pass, const ftx_decode_t *out, int first_new, int n_out)
{
    pass_log_t *log = ctx;
    log->calls++;
    log->order_ok = log->order_ok && pass == log->last_pass + 1 && first_new == log->total_new && n_out >= first_new;
    log->last_pass = pass;
    log->total_new = n_out;
    if (pass < 8) {
        log->new_by_pass[pass] = n_out - first_new;
    }
    if (pass == 1 && n_out > 0) {
        strcpy(log->first_text, out[0].text);
    }
}

static void test_stream_chunks(ftx_rx_t *rx)
{
    static const synth_msg_t pair[] = {
        {FTX_FT8, "CQ K1ABC FN42", 1000.0, 0.0, 6.0},
        {FTX_FT8, "W9XYZ G4ABC IO91", 1012.5, 0.24, -10.0},
    };
    ftx_stats_t whole_st;
    int n_whole = run_iq(rx, FTX_FT8, pair, 2, 1.0, 7, &whole_st);
    static ftx_decode_t ref[FTX_MAX_DECODES];
    memcpy(ref, dec, sizeof(ref[0]) * (size_t)n_whole);

    ftx_stream_t *s = ftx_stream_create(AUDIO_RATE);
    CHECK(s != NULL, "stream create");
    if (!s) {
        return;
    }
    ftx_stream_begin(s, FTX_FT8);
    for (int pos = 0, k = 0; pos < n_audio; k++) {
        int m = 13 + (k * 37) % 120;
        m = m < n_audio - pos ? m : n_audio - pos;
        ftx_stream_feed(s, audio + pos, m);
        pos += m;
    }
    pass_log_t log = {.order_ok = true};
    ftx_stats_t st;
    int n = ftx_rx_decode_stream(rx, s, dec, FTX_MAX_DECODES, &st, on_pass, &log);
    ftx_stream_free(s);

    CHECK(n == n_whole && n == 2, "chunked: %d decodes, whole %d", n, n_whole);
    for (int i = 0; i < n && i < n_whole; i++) {
        CHECK(strcmp(dec[i].text, ref[i].text) == 0 && dec[i].freq_hz == ref[i].freq_hz &&
                  dec[i].dt_s == ref[i].dt_s && dec[i].snr_db == ref[i].snr_db,
              "chunked decode %d differs: \"%s\" %.2f Hz %.3f s %.2f dB, whole \"%s\" %.2f Hz %.3f s %.2f dB", i,
              dec[i].text, dec[i].freq_hz, dec[i].dt_s, dec[i].snr_db, ref[i].text, ref[i].freq_hz, ref[i].dt_s,
              ref[i].snr_db);
    }
    CHECK(st.gain_db == whole_st.gain_db && st.candidates == whole_st.candidates, "chunked: gain %.2f/%.2f dB, "
          "candidates %d/%d", st.gain_db, whole_st.gain_db, st.candidates, whole_st.candidates);
    CHECK(log.order_ok && log.calls == st.passes && log.total_new == n, "pass reports: %d calls for %d passes, "
          "%d decodes reported of %d", log.calls, st.passes, log.total_new, n);
    CHECK(log.new_by_pass[1] == 1 && strcmp(log.first_text, pair[0].text) == 0 && log.new_by_pass[2] == 1,
          "pass 1 gave %d (\"%s\"), pass 2 gave %d", log.new_by_pass[1], log.first_text, log.new_by_pass[2]);
    printf("  chunked feed: %d decodes, as whole; by pass %d, %d, %d\n", n, log.new_by_pass[1], log.new_by_pass[2],
           log.new_by_pass[3]);
}

int main(void)
{
    test_subtract();
    test_ldpc_matches_reference();
    test_slot_alignment();
    test_slot_jitter_and_drift();
    test_slot_busy_and_gap();

    ftx_rx_t *rx = ftx_rx_create(AUDIO_RATE);
    CHECK(rx != NULL, "create");
    if (!rx) {
        return 1;
    }
    test_ft8_band(rx);
    test_levels(rx);
    test_ft4(rx);
    test_overlap(rx);
    test_stream_chunks(rx);
    test_noise_only(rx);
    test_deep(rx);
    test_ap();
    test_log();
    ftx_rx_free(rx);
    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("ftx: all tests passed\n");
    return 0;
}

// Resampler quality and the drift loop against simulated mismatched clocks.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../main/audio_fifo.h"
#include "../main/audio_cfg.h"
#include "../main/fir_design.h"
#include "../main/resamp.h"

static int failures;
#define CHECK(c, ...)                                                          \
    do {                                                                       \
        if (!(c)) {                                                            \
            fprintf(stderr, "%s:%d: CHECK(%s) failed: ", __FILE__, __LINE__, #c); \
            fprintf(stderr, __VA_ARGS__);                                      \
            fputc('\n', stderr);                                               \
            failures++;                                                        \
        }                                                                      \
    } while (0)

#define IN_RATE 8000.0
#define OUT_RATE 48000.0
#define N_IN 8000
static float in[N_IN];
static float out[7 * N_IN];

static void tone(float *x, int n, double f, double amp)
{
    for (int k = 0; k < n; k++) {
        x[k] = (float)(amp * sin(2.0 * M_PI * f * k / IN_RATE));
    }
}

// Least-squares fit of a sinusoid at f over x; returns its amplitude and
// the RMS of what is left (images, interpolation error).
static void fit(const float *x, int n, double f, double fs, double *amp, double *resid_rms)
{
    double cc = 0, ss = 0, cs = 0, xc = 0, xs = 0;
    for (int k = 0; k < n; k++) {
        double c = cos(2 * M_PI * f * k / fs), s = sin(2 * M_PI * f * k / fs);
        cc += c * c; ss += s * s; cs += c * s; xc += x[k] * c; xs += x[k] * s;
    }
    double det = cc * ss - cs * cs;
    double a = (xc * ss - xs * cs) / det, b = (xs * cc - xc * cs) / det;
    double r = 0;
    for (int k = 0; k < n; k++) {
        double e = x[k] - (a * cos(2 * M_PI * f * k / fs) + b * sin(2 * M_PI * f * k / fs));
        r += e * e;
    }
    *amp = sqrt(a * a + b * b);
    *resid_rms = sqrt(r / n);
}

static void test_quality(void)
{
    static resamp_t r;
    for (double f = 300.0; f <= 2700.0; f += 400.0) {
        resamp_init(&r, IN_RATE, OUT_RATE);
        tone(in, N_IN, f, 0.5);
        int n = resamp_process(&r, in, N_IN, out, (int)(sizeof(out) / sizeof(out[0])));
        CHECK(abs(n - 48000) <= 1, "%d outputs for 8000 inputs", n);
        double amp, resid;
        fit(out + 600, n - 1200, f, OUT_RATE, &amp, &resid); // skip the filter's start-up
        double gain_db = 20 * log10(amp / 0.5);
        double snr_db = 20 * log10((amp / sqrt(2.0)) / resid);
        CHECK(fabs(gain_db) < (f <= 2300 ? 0.1 : 0.5), "%.0f Hz gain %.2f dB", f, gain_db);
        CHECK(snr_db > 60.0, "%.0f Hz: images/error only %.1f dB down", f, snr_db);
    }
}

static void test_trim_and_chunks(void)
{
    static resamp_t a, b;
    resamp_init(&a, IN_RATE, OUT_RATE);
    resamp_set_trim_ppm(&a, 1000.0);
    tone(in, N_IN, 1000.0, 0.5);
    int n = resamp_process(&a, in, N_IN, out, (int)(sizeof(out) / sizeof(out[0])));
    CHECK(abs(n - 47952) <= 1, "+1000 ppm: %d outputs (want 47952)", n);

    // Same output whether fed at once or in 21-sample packets.
    static float whole[7 * N_IN], parts[7 * N_IN];
    resamp_init(&a, IN_RATE, OUT_RATE);
    resamp_init(&b, IN_RATE, OUT_RATE);
    int nw = resamp_process(&a, in, N_IN, whole, 7 * N_IN), np = 0;
    for (int j = 0; j < N_IN; j += 21) {
        int len = N_IN - j < 21 ? N_IN - j : 21;
        np += resamp_process(&b, in + j, len, parts + np, 7 * N_IN - np);
    }
    CHECK(nw == np && memcmp(whole, parts, sizeof(float) * (size_t)nw) == 0, "chunked output differs");

}

// Producer: HL2-paced packets of 21 audio samples at 8 kHz * (1 + drift).
// With wifi set, arrivals bunch like the board saw: every 7-10 s a stall of
// up to 40 ms, after which the queued packets arrive together, plus 2 ms of
// random delay on every packet. Consumer: the audio device pulls 240-sample
// DMA blocks at exactly 48 kHz. Same loop settings as the firmware.
static void simulate(double drift_ppm, double seconds, int wifi)
{
    static resamp_t r;
    drift_ctl_t c;
    const double target = AUDIO_OUT_TARGET_FILL;
    resamp_init(&r, IN_RATE, OUT_RATE);
    drift_ctl_init(&c, OUT_RATE, target, AUDIO_DRIFT_AVG_S, AUDIO_DRIFT_SETTLE_S, AUDIO_DRIFT_LIMIT_PPM);
    double fill = target, t_cons = 0, t_last_ctl = 0, stall_until = 0, next_stall = 8.0;
    const double prod_period = 21.0 / (IN_RATE * (1.0 + drift_ppm * 1e-6)), cons_period = 240.0 / OUT_RATE;
    double min_fill = fill, max_fill = fill, max_dev_late = 0, sum_late = 0;
    long late_n = 0, k = 0, sent = 0;
    static float pkt[21], o[200];
    srand(11);
    for (;;) {
        double t_sent = sent * prod_period; // radio clock
        if (t_sent >= seconds) {
            break;
        }
        double t_arrive = t_sent;
        if (wifi) {
            if (t_sent >= next_stall) {
                stall_until = t_sent + 0.010 + 0.030 * rand() / (double)RAND_MAX;
                next_stall = t_sent + 7.0 + 3.0 * rand() / (double)RAND_MAX;
            }
            t_arrive = fmax(t_sent, stall_until) + 0.002 * rand() / (double)RAND_MAX;
        }
        if (t_arrive <= t_cons) {
            for (int j = 0; j < 21; j++, k++) {
                pkt[j] = (float)(0.3 * sin(2 * M_PI * 700.0 * k / IN_RATE));
            }
            fill += resamp_process(&r, pkt, 21, o, 200);
            double ppm = drift_ctl_update(&c, fill, t_arrive - t_last_ctl);
            resamp_set_trim_ppm(&r, ppm);
            t_last_ctl = t_arrive;
            if (t_sent > seconds / 2) {
                max_dev_late = fmax(max_dev_late, fabs(ppm - drift_ppm));
                sum_late += fill;
                late_n++;
            }
            sent++;
        } else {
            fill -= 240;
            t_cons += cons_period;
        }
        min_fill = fmin(min_fill, fill);
        max_fill = fmax(max_fill, fill);
    }
    double mean_late = sum_late / late_n;
    // The FIFO never runs dry or overflows (the firmware's FIFO holds 16384).
    CHECK(min_fill > 240 && max_fill < AUDIO_FIFO_SIZE - 300, "drift %+.0f ppm%s: fill ranged %.0f..%.0f", drift_ppm,
          wifi ? " wifi" : "", min_fill, max_fill);
    // Pitch: under about 3000 ppm (0.3%) is inaudible. With clean arrivals
    // the trim sits within a few ppm; WiFi bunching moves it more.
    double allow = wifi ? 300.0 : 20.0;
    CHECK(max_dev_late < allow, "drift %+.0f ppm%s: trim strays %.1f ppm in the second half", drift_ppm,
          wifi ? " wifi" : "", max_dev_late);
    // The integral term holds the mean on target; proportional alone would
    // sit drift / kp away (about 290 samples at 100 ppm).
    CHECK(fabs(mean_late - target) < 100, "drift %+.0f ppm%s: mean fill %.0f vs %.0f", drift_ppm, wifi ? " wifi" : "",
          mean_late, target);
    printf("  drift %+5.0f ppm%s: fill %.0f..%.0f, late mean %.0f, trim within %.1f ppm\n", drift_ppm,
           wifi ? " wifi" : "     ", min_fill, max_fill, mean_late, max_dev_late);
}

static void test_fifo(void)
{
    static audio_fifo_t f;
    static int16_t a[3000], b[3000];
    f.head = f.tail = 0xFFFFF000u; // indices wrap through 2^32 during the test
    uint32_t next_put = 0, next_get = 0;
    srand(7);
    for (int round = 0; round < 20000; round++) {
        uint32_t n = (uint32_t)(rand() % 3000);
        for (uint32_t k = 0; k < n; k++) {
            a[k] = (int16_t)(next_put + k);
        }
        uint32_t fill = audio_fifo_fill(&f);
        uint32_t put = audio_fifo_put(&f, a, n);
        CHECK(put == (n < AUDIO_FIFO_SIZE - fill ? n : AUDIO_FIFO_SIZE - fill), "put %u of %u at fill %u", put, n, fill);
        next_put += put;
        n = (uint32_t)(rand() % 3000);
        fill = audio_fifo_fill(&f);
        uint32_t got = audio_fifo_get(&f, b, n);
        CHECK(got == (n < fill ? n : fill), "got %u of %u at fill %u", got, n, fill);
        for (uint32_t k = 0; k < got; k++) {
            if (b[k] != (int16_t)(next_get + k)) {
                CHECK(0, "sample %u wrong", next_get + k);
                return;
            }
        }
        next_get += got;
        CHECK(audio_fifo_fill(&f) == next_put - next_get, "fill bookkeeping");
    }
}

int main(void)
{
    test_fifo();
    test_quality();
    test_trim_and_chunks();
    simulate(100.0, 900.0, 0);
    simulate(-100.0, 900.0, 0);
    simulate(100.0, 900.0, 1);
    simulate(-100.0, 900.0, 1);
    simulate(0.0, 900.0, 1);
    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("resamp: all tests passed\n");
    return 0;
}

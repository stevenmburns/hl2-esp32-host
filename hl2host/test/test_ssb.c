// SSB chain and AGC: fed generated I/Q tones as HL2 24-bit samples.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "../main/agc.h"
#include "../main/fir_design.h"
#include "../main/ssb_rx.h"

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

#define N_IN (SSB_IN_RATE / 2) // 0.5 s
#define SETTLE 400             // output samples skipped: both filters' delay
static int32_t iq[2 * N_IN];
static float audio[N_IN / SSB_DECIM + 1];

static float db(double x) { return (float)(20.0 * log10(x + 1e-30)); }

// Complex tone exp(j 2 pi f t) at amplitude amp (full scale 1.0) as 24-bit I/Q.
static void make_tone(double f, double amp)
{
    for (int n = 0; n < N_IN; n++) {
        double ph = 2.0 * M_PI * f * n / SSB_IN_RATE;
        iq[2 * n] = (int32_t)lrint(amp * 8388607.0 * cos(ph));
        iq[2 * n + 1] = (int32_t)lrint(amp * 8388607.0 * sin(ph));
    }
}

// Run a tone through a fresh chain; return output RMS after settling, as a
// ratio to the input's RMS-equivalent (a real cosine at amp has RMS amp/sqrt2).
static double gain_pb(ssb_mode_t mode, float lo, float hi, double f, double amp, int *n_out)
{
    static ssb_rx_t s;
    ssb_rx_init(&s, mode, lo, hi);
    make_tone(f, amp);
    int n = ssb_rx_process(&s, iq, N_IN, audio, (int)(sizeof(audio) / sizeof(audio[0])));
    if (n_out) {
        *n_out = n;
    }
    double sum = 0.0;
    for (int k = SETTLE; k < n; k++) {
        sum += (double)audio[k] * audio[k];
    }
    return sqrt(sum / (n - SETTLE)) / (amp / sqrt(2.0));
}

static double gain_at(ssb_mode_t mode, double f, double amp, int *n_out)
{
    return gain_pb(mode, 300.0f, 2700.0f, f, amp, n_out);
}

// Frequency of the output tone from zero crossings.
static double out_freq(int n)
{
    int crossings = 0, first = -1, last = -1;
    for (int k = SETTLE + 1; k < n; k++) {
        if (audio[k - 1] < 0.0f && audio[k] >= 0.0f) {
            if (first < 0) {
                first = k;
            }
            last = k;
            crossings++;
        }
    }
    return crossings > 1 ? (double)(crossings - 1) * SSB_OUT_RATE / (last - first) : 0.0;
}

static void test_fir_design(void)
{
    float h[31];
    fir_lowpass(h, 31, 0.1, 6.0);
    double sum = 0.0;
    for (int k = 0; k < 31; k++) {
        sum += h[k];
        CHECK(fabsf(h[k] - h[30 - k]) < 1e-7f, "tap %d not symmetric", k);
    }
    CHECK(fabs(sum - 1.0) < 1e-6, "DC gain %f", sum);
}

static void test_usb(void)
{
    int n;
    double g = gain_at(SSB_USB, 1000.0, 0.5, &n);
    CHECK(n == N_IN / SSB_DECIM, "output count %d", n);
    CHECK(fabs(db(g)) < 0.1, "USB 1 kHz gain %.2f dB", db(g));
    double f = out_freq(n);
    CHECK(fabs(f - 1000.0) < 1.0, "USB +1 kHz came out at %.1f Hz", f);

    // Flat passband.
    for (double t = 450.0; t <= 2550.0; t += 150.0) {
        g = gain_at(SSB_USB, t, 0.5, NULL);
        CHECK(fabs(db(g)) < 0.2, "USB passband %.0f Hz: %.2f dB", t, db(g));
    }
    // -6 dB edges.
    CHECK(fabs(db(gain_at(SSB_USB, 300.0, 0.5, NULL)) + 6.02) < 0.3, "300 Hz edge %.2f dB",
          db(gain_at(SSB_USB, 300.0, 0.5, NULL)));
    CHECK(fabs(db(gain_at(SSB_USB, 2700.0, 0.5, NULL)) + 6.02) < 0.3, "2700 Hz edge %.2f dB",
          db(gain_at(SSB_USB, 2700.0, 0.5, NULL)));

    // Opposite sideband, out of band, and what the decimation would fold
    // onto the passband (9 kHz and -7 kHz both alias to +1 kHz at 8 kHz).
    const double reject[][2] = {
        {-1000.0, 70.0}, {-300.0, 70.0}, {-2700.0, 70.0}, {100.0, 70.0},
        {3200.0, 70.0},  {9000.0, 80.0}, {-7000.0, 80.0}, {13300.0, 80.0},
    };
    for (size_t i = 0; i < sizeof(reject) / sizeof(reject[0]); i++) {
        g = gain_at(SSB_USB, reject[i][0], 0.5, NULL);
        CHECK(db(g) < -reject[i][1], "USB tone at %+.0f Hz only %.1f dB down (want %.0f)", reject[i][0],
              -db(g), reject[i][1]);
    }
}

// The FT8/FT4 passband: 100-3100 Hz, so the decoder's 200-3000 Hz is flat.
static void test_digital_passband(void)
{
    for (double t = 200.0; t <= 3000.0; t += 100.0) {
        double g = gain_pb(SSB_USB, 100.0f, 3100.0f, t, 0.5, NULL);
        CHECK(fabs(db(g)) < 0.2, "digital passband %.0f Hz: %.2f dB", t, db(g));
    }
    // The opposite sideband, above the band, and what decimation folds into
    // 200-3000 Hz: -5000 -> +3000, -6000 -> +2000, 8500 -> +500,
    // 10900 -> +2900 at 8 kHz.
    const double reject[][2] = {
        {-200.0, 70.0},  {-1500.0, 70.0}, {-3000.0, 70.0}, {3300.0, 70.0},
        {-5000.0, 80.0}, {-6000.0, 80.0}, {8500.0, 80.0},  {10900.0, 80.0},
    };
    for (size_t i = 0; i < sizeof(reject) / sizeof(reject[0]); i++) {
        double g = gain_pb(SSB_USB, 100.0f, 3100.0f, reject[i][0], 0.5, NULL);
        CHECK(db(g) < -reject[i][1], "digital: tone at %+.0f Hz only %.1f dB down (want %.0f)",
              reject[i][0], -db(g), reject[i][1]);
    }
    // set_passband on a running chain gives the same as a fresh one.
    static ssb_rx_t s;
    ssb_rx_init(&s, SSB_USB, 300.0f, 2700.0f);
    ssb_rx_set_passband(&s, 100.0f, 3100.0f);
    make_tone(2950.0, 0.5);
    int n = ssb_rx_process(&s, iq, N_IN, audio, (int)(sizeof(audio) / sizeof(audio[0])));
    double sum = 0.0;
    for (int k = SETTLE; k < n; k++) {
        sum += (double)audio[k] * audio[k];
    }
    CHECK(fabs(db(sqrt(sum / (n - SETTLE)) / (0.5 / sqrt(2.0)))) < 0.2, "after set_passband");
}

static void test_lsb(void)
{
    int n;
    double g = gain_at(SSB_LSB, -1000.0, 0.5, &n);
    CHECK(fabs(db(g)) < 0.1, "LSB -1 kHz gain %.2f dB", db(g));
    double f = out_freq(n);
    CHECK(fabs(f - 1000.0) < 1.0, "LSB -1 kHz came out at %.1f Hz", f);
    g = gain_at(SSB_LSB, 1000.0, 0.5, NULL);
    CHECK(db(g) < -70.0, "LSB rejects +1 kHz only by %.1f dB", -db(g));

    // Switching mode on a running chain moves the passband.
    static ssb_rx_t s;
    ssb_rx_init(&s, SSB_USB, 300.0f, 2700.0f);
    ssb_rx_set_mode(&s, SSB_LSB);
    make_tone(-1500.0, 0.5);
    int m = ssb_rx_process(&s, iq, N_IN, audio, (int)(sizeof(audio) / sizeof(audio[0])));
    double sum = 0.0;
    for (int k = SETTLE; k < m; k++) {
        sum += (double)audio[k] * audio[k];
    }
    CHECK(fabs(db(sqrt(sum / (m - SETTLE)) / (0.5 / sqrt(2.0)))) < 0.2, "after set_mode(LSB)");
}

static void test_chunking(void)
{
    // Feeding EP6-sized chunks (126 samples) gives the same output as one call.
    static ssb_rx_t a, b;
    static float whole[N_IN / SSB_DECIM + 1], parts[N_IN / SSB_DECIM + 1];
    ssb_rx_init(&a, SSB_USB, 300.0f, 2700.0f);
    ssb_rx_init(&b, SSB_USB, 300.0f, 2700.0f);
    make_tone(1234.0, 0.3);
    int nw = ssb_rx_process(&a, iq, N_IN, whole, N_IN / SSB_DECIM + 1);
    int np = 0;
    for (int j = 0; j < N_IN; j += 126) {
        int len = N_IN - j < 126 ? N_IN - j : 126;
        np += ssb_rx_process(&b, iq + 2 * j, len, parts + np, N_IN / SSB_DECIM + 1 - np);
    }
    CHECK(nw == np, "%d vs %d samples", nw, np);
    int diff = 0;
    for (int k = 0; k < nw && k < np; k++) {
        diff += whole[k] != parts[k];
    }
    CHECK(diff == 0, "%d samples differ", diff);
}

// ---- AGC ------------------------------------------------------------------

#define FS 8000.0f
static float buf[3 * 8000];

static void sine(float *x, int n, float amp, float f, int start)
{
    for (int k = 0; k < n; k++) {
        x[k] = amp * sinf(2.0f * (float)M_PI * f * (float)(start + k) / FS);
    }
}

static float peak(const float *x, int n)
{
    float p = 0.0f;
    for (int k = 0; k < n; k++) {
        p = fmaxf(p, fabsf(x[k]));
    }
    return p;
}

static void test_agc(void)
{
    agc_t a;
    // Weak steady tone is brought up to the target.
    agc_init(&a, FS, 0.5f, 80.0f, 250.0f, 20.0f);
    sine(buf, 8000, 0.001f, 700.0f, 0);
    agc_process(&a, buf, 8000);
    float p = peak(buf + 4000, 4000);
    CHECK(fabsf(p - 0.5f) < 0.01f, "weak tone peak %.4f", p);

    // A sudden 50 dB jump never overshoots the target.
    sine(buf, 8000, 0.3f, 700.0f, 8000);
    agc_process(&a, buf, 8000);
    p = peak(buf, 8000);
    CHECK(p <= 0.5f * 1.01f, "overshoot on step up: peak %.4f", p);
    CHECK(p > 0.49f, "loud tone peak %.4f", p);

    // Back to weak: gain holds through the hang time, then recovers at
    // 20 dB/s, so 50 dB takes about 2.5 s plus the hang.
    sine(buf, 3 * 8000, 0.001f, 700.0f, 16000);
    agc_process(&a, buf, 3 * 8000);
    p = peak(buf + 800, 800); // 0.1..0.2 s: inside the hang time
    CHECK(p < 0.002f, "gain recovered during hang: peak %.4f", p);
    float mid = peak(buf + 8000 + 4000, 400); // about 1.5 s: part way
    CHECK(mid > 0.005f && mid < 0.1f, "recovery at 1.5 s: peak %.4f", mid);
    p = peak(buf + 3 * 8000 - 800, 800);
    CHECK(fabsf(p - 0.5f) < 0.02f, "recovered peak %.4f", p);

    // Gain never exceeds the maximum: a -120 dBFS tone gets exactly +80 dB.
    agc_init(&a, FS, 0.5f, 80.0f, 250.0f, 20.0f);
    sine(buf, 8000, 1e-6f, 700.0f, 0);
    agc_process(&a, buf, 8000);
    p = peak(buf + 4000, 4000);
    CHECK(fabsf(p - 1e-6f * 1e4f) < 1e-4f, "max gain: peak %.6f", p);
    CHECK(fabsf(agc_gain_db(&a) - 80.0f) < 0.01f, "gain %.2f dB", agc_gain_db(&a));

    // Silence in, silence out (no division by zero).
    agc_init(&a, FS, 0.5f, 80.0f, 250.0f, 20.0f);
    for (int k = 0; k < 800; k++) {
        buf[k] = 0.0f;
    }
    agc_process(&a, buf, 800);
    CHECK(peak(buf, 800) == 0.0f, "silence");
}

int main(void)
{
    test_fir_design();
    test_usb();
    test_lsb();
    test_digital_passband();
    test_chunking();
    test_agc();
    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("ssb: all tests passed\n");
    return 0;
}

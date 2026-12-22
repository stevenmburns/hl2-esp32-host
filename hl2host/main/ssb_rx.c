#include "ssb_rx.h"

#include <math.h>
#include <string.h>

#include "fir_design.h"

#define KAISER_BETA(db) (0.1102 * ((db) - 8.7))

static void design_bpf(ssb_rx_t *s)
{
    float lp[SSB_BPF_TAPS];
    double half_bw = (s->hi_hz - s->lo_hz) / 2.0;
    double centre = (s->hi_hz + s->lo_hz) / 2.0 * (s->mode == SSB_USB ? 1.0 : -1.0);
    fir_lowpass(lp, SSB_BPF_TAPS, half_bw / SSB_OUT_RATE, KAISER_BETA(75.0));
    const double m = (SSB_BPF_TAPS - 1) / 2.0;
    for (int k = 0; k < SSB_BPF_TAPS; k++) {
        // Shift about the centre tap so the passband response stays real
        // (pure delay) and the real part of the output is the audio.
        double ph = 2.0 * M_PI * centre / SSB_OUT_RATE * (k - m);
        s->bpf_hr[k] = (float)(lp[k] * cos(ph));
        s->bpf_hi[k] = (float)(lp[k] * sin(ph));
    }
}

void ssb_rx_init(ssb_rx_t *s, ssb_mode_t mode, float lo_hz, float hi_hz)
{
    memset(s, 0, sizeof(*s));
    s->mode = mode;
    s->lo_hz = lo_hz;
    s->hi_hz = hi_hz;
    // -6 dB at 4150 Hz: flat to 3 kHz, 80 dB down by 5.3 kHz.
    fir_lowpass(s->dec_h, SSB_DEC_TAPS, 4150.0 / SSB_IN_RATE, KAISER_BETA(85.0));
    design_bpf(s);
}

void ssb_rx_set_mode(ssb_rx_t *s, ssb_mode_t mode)
{
    if (mode != s->mode) {
        s->mode = mode;
        design_bpf(s);
    }
}

// Dot product with four independent accumulators: one running sum would
// make every multiply-add wait for the previous one (FPU latency).
static inline float dot(const float *a, const float *b, int n)
{
    float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f, s3 = 0.0f;
    int k = 0;
    for (; k + 4 <= n; k += 4) {
        s0 += a[k] * b[k];
        s1 += a[k + 1] * b[k + 1];
        s2 += a[k + 2] * b[k + 2];
        s3 += a[k + 3] * b[k + 3];
    }
    for (; k < n; k++) {
        s0 += a[k] * b[k];
    }
    return (s0 + s1) + (s2 + s3);
}

// Push one sample into a doubled delay line of length n; afterwards
// line[pos .. pos+n-1] holds the newest .. oldest samples.
static inline int push(float *line, int n, int pos, float v)
{
    pos = pos == 0 ? n - 1 : pos - 1;
    line[pos] = v;
    line[pos + n] = v;
    return pos;
}

int ssb_rx_process(ssb_rx_t *s, const int32_t *iq, int n_in, float *audio, int audio_cap)
{
    const float scale = 1.0f / 8388608.0f; // 2^23: 24-bit full scale -> 1.0
    int n_out = 0;
    for (int j = 0; j < n_in; j++) {
        int pos = push(s->dec_i, SSB_DEC_TAPS, s->dec_pos, (float)iq[2 * j] * scale);
        push(s->dec_q, SSB_DEC_TAPS, s->dec_pos, (float)iq[2 * j + 1] * scale);
        s->dec_pos = pos;
        if (++s->dec_phase < SSB_DECIM) {
            continue;
        }
        s->dec_phase = 0;

        float di = dot(s->dec_h, s->dec_i + pos, SSB_DEC_TAPS);
        float dq = dot(s->dec_h, s->dec_q + pos, SSB_DEC_TAPS);

        int bp = push(s->bpf_i, SSB_BPF_TAPS, s->bpf_pos, di);
        push(s->bpf_q, SSB_BPF_TAPS, s->bpf_pos, dq);
        s->bpf_pos = bp;
        // Re(h * x) = hr.xi - hi.xq
        float y = dot(s->bpf_hr, s->bpf_i + bp, SSB_BPF_TAPS) - dot(s->bpf_hi, s->bpf_q + bp, SSB_BPF_TAPS);
        if (n_out < audio_cap) {
            audio[n_out++] = y;
        }
    }
    return n_out;
}

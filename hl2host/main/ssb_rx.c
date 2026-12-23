#include "ssb_rx.h"

#include <math.h>
#include <string.h>

#include "dsp_dot.h"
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
    // -6 dB at 4000 Hz: flat to 3.1 kHz, 80 dB down by 4.9 kHz. Anything
    // from 4.9 kHz up folds to 3.1 kHz or above at 8 kHz, outside any
    // passband we use (the widest is 100-3100 Hz for FT8/FT4).
    fir_lowpass(s->dec_h, SSB_DEC_TAPS, 4000.0 / SSB_IN_RATE, KAISER_BETA(85.0));
    design_bpf(s);
}

void ssb_rx_set_mode(ssb_rx_t *s, ssb_mode_t mode)
{
    if (mode != s->mode) {
        s->mode = mode;
        design_bpf(s);
    }
}

void ssb_rx_set_passband(ssb_rx_t *s, float lo_hz, float hi_hz)
{
    if (lo_hz != s->lo_hz || hi_hz != s->hi_hz) {
        s->lo_hz = lo_hz;
        s->hi_hz = hi_hz;
        design_bpf(s);
    }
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

        float di = dsp_dot(s->dec_h, s->dec_i + pos, SSB_DEC_TAPS);
        float dq = dsp_dot(s->dec_h, s->dec_q + pos, SSB_DEC_TAPS);

        int bp = push(s->bpf_i, SSB_BPF_TAPS, s->bpf_pos, di);
        push(s->bpf_q, SSB_BPF_TAPS, s->bpf_pos, dq);
        s->bpf_pos = bp;
        // Re(h * x) = hr.xi - hi.xq
        float y = dsp_dot(s->bpf_hr, s->bpf_i + bp, SSB_BPF_TAPS) - dsp_dot(s->bpf_hi, s->bpf_q + bp, SSB_BPF_TAPS);
        if (n_out < audio_cap) {
            audio[n_out++] = y;
        }
    }
    return n_out;
}

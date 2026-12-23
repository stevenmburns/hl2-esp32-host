// SSB receive chain: 48 kHz complex I/Q in, 8 kHz real audio out.
//
//   I/Q 48k --lowpass, keep 1 in 6--> I/Q 8k --complex bandpass--> Re() --> audio 8k
//
// The bandpass is a real lowpass shifted up (USB) or down (LSB) to the
// passband centre, so the unwanted sideband lands in its stopband. Taking
// the real part of the filtered signal yields the audio. Pure C, float.
#pragma once

#include <stdint.h>

#define SSB_IN_RATE 48000
#define SSB_DECIM 6
#define SSB_OUT_RATE (SSB_IN_RATE / SSB_DECIM)
#define SSB_DEC_TAPS 145  // flat to 3.1 kHz, >= 80 dB from 4.9 kHz (what folds onto 0..3.1 kHz)
#define SSB_BPF_TAPS 193  // 200 Hz transitions, >= 70 dB stopband

typedef enum { SSB_USB, SSB_LSB } ssb_mode_t;

typedef struct {
    // Decimator: real taps applied to I and Q; doubled delay lines so a
    // window of the last N samples is always contiguous.
    float dec_h[SSB_DEC_TAPS];
    float dec_i[2 * SSB_DEC_TAPS], dec_q[2 * SSB_DEC_TAPS];
    int dec_pos, dec_phase;
    // Sideband filter: complex taps; only Re(y) is computed.
    float bpf_hr[SSB_BPF_TAPS], bpf_hi[SSB_BPF_TAPS];
    float bpf_i[2 * SSB_BPF_TAPS], bpf_q[2 * SSB_BPF_TAPS];
    int bpf_pos;
    ssb_mode_t mode;
    float lo_hz, hi_hz;
} ssb_rx_t;

// lo_hz and hi_hz are the audio passband's -6 dB edges, e.g. 300 and 2700.
void ssb_rx_init(ssb_rx_t *s, ssb_mode_t mode, float lo_hz, float hi_hz);
// Change sideband; filter history is kept.
void ssb_rx_set_mode(ssb_rx_t *s, ssb_mode_t mode);
// Change the passband edges (within 0..3100 Hz); filter history is kept.
void ssb_rx_set_passband(ssb_rx_t *s, float lo_hz, float hi_hz);

// iq: n_in interleaved I,Q pairs as 24-bit values in int32 (HL2 EP6 samples).
// Writes up to audio_cap samples of audio (full scale = 1.0) and returns how
// many; n_in / 6 on average, so audio_cap >= n_in / 6 + 1 is always enough.
int ssb_rx_process(ssb_rx_t *s, const int32_t *iq, int n_in, float *audio, int audio_cap);

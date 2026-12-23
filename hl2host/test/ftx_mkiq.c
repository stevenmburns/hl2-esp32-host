// Turn FT8 recordings (12 kHz real audio, one 15 s slot each) into 48 kHz
// complex I/Q as an HL2 tuned to the dial frequency would see them (USB:
// audio f appears at +f), for the fake HL2's --iq-slots playback.
//
//   ftx_mkiq OUT.iq IN1.wav [IN2.wav ...]
//
// OUT.iq: float32 I,Q pairs, 15 s (720000 pairs) per input, in order, each
// scaled to an RMS of -30 dBFS.
//
// Method: at 12 kHz, mix down by 1600 Hz and lowpass at +-1550 Hz (only the
// positive audio frequencies 50-3150 Hz survive), interpolate by 4 to
// 48 kHz, mix back up by 1600 Hz.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fir_design.h"

#define IN_RATE 12000
#define OUT_RATE 48000
#define SLOT_IN (15 * IN_RATE)
#define SHIFT_HZ 1600.0
#define SB_TAPS 801 // sideband filter at 12 kHz: 1550 Hz, 100 Hz transition, 80 dB
#define UP_TAPS 97  // interpolation at 48 kHz: 4 kHz, images from 8.85 kHz

static float *load_wav16(const char *path, int *n)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    unsigned char h[44];
    if (fread(h, 1, 44, f) != 44 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) {
        fclose(f);
        return NULL;
    }
    // ft8_lib's recordings have the canonical 44-byte header.
    int rate = h[24] | h[25] << 8 | h[26] << 16 | h[27] << 24;
    int ch = h[22] | h[23] << 8, bits = h[34] | h[35] << 8;
    if (rate != IN_RATE || ch != 1 || bits != 16 || memcmp(h + 36, "data", 4)) {
        fclose(f);
        return NULL;
    }
    float *x = calloc(SLOT_IN, sizeof(float));
    int k = 0;
    unsigned char s[2];
    while (k < SLOT_IN && fread(s, 1, 2, f) == 2) {
        x[k++] = (float)(int16_t)(s[0] | s[1] << 8) / 32768.0f;
    }
    fclose(f);
    *n = k;
    return x;
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: ftx_mkiq OUT.iq IN.wav...\n");
        return 2;
    }
    static float hsb[SB_TAPS], hup[UP_TAPS];
    fir_lowpass(hsb, SB_TAPS, 1550.0 / IN_RATE, 0.1102 * (80.0 - 8.7));
    fir_lowpass(hup, UP_TAPS, 4000.0 / OUT_RATE, 0.1102 * (80.0 - 8.7));
    FILE *out = fopen(argv[1], "wb");
    if (!out) {
        perror(argv[1]);
        return 1;
    }
    static double bi[SLOT_IN], bq[SLOT_IN];
    static float iq[2 * SLOT_IN * 4];
    for (int a = 2; a < argc; a++) {
        int n = 0;
        float *x = load_wav16(argv[a], &n);
        if (!x) {
            fprintf(stderr, "%s: not a 12 kHz 16-bit mono WAV\n", argv[a]);
            return 1;
        }
        // Mix down and sideband-filter at 12 kHz (centred taps: no delay).
        for (int i = 0; i < SLOT_IN; i++) {
            double si = 0, sq = 0;
            for (int k = 0; k < SB_TAPS; k++) {
                int j = i - k + SB_TAPS / 2;
                if (j < 0 || j >= SLOT_IN) {
                    continue;
                }
                double ph = -2.0 * M_PI * SHIFT_HZ * j / IN_RATE;
                si += hsb[k] * x[j] * cos(ph);
                sq += hsb[k] * x[j] * sin(ph);
            }
            bi[i] = si;
            bq[i] = sq;
        }
        free(x);
        // Interpolate by 4 and mix up at 48 kHz.
        double sum2 = 0;
        for (int m = 0; m < 4 * SLOT_IN; m++) {
            double si = 0, sq = 0;
            for (int k = 0; k < UP_TAPS; k++) {
                int u = m - k + UP_TAPS / 2;
                if (u < 0 || u % 4 || u / 4 >= SLOT_IN) {
                    continue;
                }
                si += hup[k] * bi[u / 4];
                sq += hup[k] * bq[u / 4];
            }
            si *= 4.0, sq *= 4.0;
            double ph = 2.0 * M_PI * SHIFT_HZ * m / OUT_RATE;
            double c = cos(ph), s = sin(ph);
            iq[2 * m] = (float)(si * c - sq * s);
            iq[2 * m + 1] = (float)(si * s + sq * c);
            sum2 += (double)iq[2 * m] * iq[2 * m] + (double)iq[2 * m + 1] * iq[2 * m + 1];
        }
        double g = pow(10.0, -30.0 / 20.0) / sqrt(sum2 / (4.0 * SLOT_IN) + 1e-30);
        for (int i = 0; i < 8 * SLOT_IN; i++) {
            iq[i] = (float)(iq[i] * g);
        }
        fwrite(iq, sizeof(float), 8 * SLOT_IN, out);
        fprintf(stderr, "%d: %s (%d samples)\n", a - 2, argv[a], n);
    }
    fclose(out);
    return 0;
}

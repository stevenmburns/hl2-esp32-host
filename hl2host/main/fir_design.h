// Windowed-sinc (Kaiser) FIR design, run once at init. Pure C.
#pragma once

#ifndef M_PI // not in strict ISO C
#define M_PI 3.14159265358979323846
#endif

// Linear-phase lowpass with n taps (odd n gives an integer group delay of
// (n-1)/2), -6 dB cutoff at fc (cycles/sample, 0..0.5) and Kaiser window
// shape beta (about 0.1102 * (stopband_dB - 8.7) for stopbands over 50 dB).
// DC gain is normalised to exactly 1.
// Modified Bessel function I0, for Kaiser windows.
double fir_bessel_i0(double x);

void fir_lowpass(float *h, int n, double fc, double beta);

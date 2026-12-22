#include "fir_design.h"

#include <math.h>

// Modified Bessel function of the first kind, order 0 (power series).
double fir_bessel_i0(double x)
{
    double sum = 1.0, term = 1.0, q = x * x / 4.0;
    for (int k = 1; k < 50; k++) {
        term *= q / ((double)k * k);
        sum += term;
        if (term < sum * 1e-12) {
            break;
        }
    }
    return sum;
}

void fir_lowpass(float *h, int n, double fc, double beta)
{
    const double m = (n - 1) / 2.0;
    const double i0b = fir_bessel_i0(beta);
    double sum = 0.0;
    for (int k = 0; k < n; k++) {
        double t = k - m;
        double sinc = t == 0.0 ? 2.0 * fc : sin(2.0 * M_PI * fc * t) / (M_PI * t);
        double r = m > 0 ? t / m : 0.0;
        double w = fir_bessel_i0(beta * sqrt(fmax(0.0, 1.0 - r * r))) / i0b;
        h[k] = (float)(sinc * w);
        sum += sinc * w;
    }
    for (int k = 0; k < n; k++) {
        h[k] = (float)(h[k] / sum);
    }
}

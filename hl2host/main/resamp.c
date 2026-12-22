#include "resamp.h"

#include <math.h>
#include <string.h>

#include "dsp_dot.h"
#include "fir_design.h"

#define KAISER_BETA_70DB 6.76
#define ONE ((uint64_t)1 << 32)
#define PHASE_BITS 6
_Static_assert((1 << PHASE_BITS) == RS_PHASES, "phase table size");

// Continuous windowed sinc: cutoff fc (cycles per input sample), support
// |x| <= RS_TAPS / 2.
static double kernel(double x, double fc)
{
    const double half = RS_TAPS / 2.0;
    if (fabs(x) >= half) {
        return 0.0;
    }
    double s = x == 0.0 ? 2.0 * fc : sin(2.0 * M_PI * fc * x) / (M_PI * x);
    double r = x / half;
    return s * fir_bessel_i0(KAISER_BETA_70DB * sqrt(1.0 - r * r)) / fir_bessel_i0(KAISER_BETA_70DB);
}

// Time convention: after pushing input x[n], line[pos + i] = x[n - i]. An
// output at fractional time n - RS_TAPS/2 + mu (0 <= mu < 1), i.e. half the
// filter length behind the newest sample, is
//     y = sum_i x[n - i] * g(RS_TAPS/2 - i - mu)
// and table row p holds those coefficients for mu = p / RS_PHASES.
void resamp_init(resamp_t *r, double in_rate, double out_rate)
{
    memset(r, 0, sizeof(*r));
    const double fc = 0.5;
    for (int p = 0; p <= RS_PHASES; p++) {
        double mu = (double)p / RS_PHASES, sum = 0.0;
        float *row = r->table + p * RS_TAPS;
        for (int i = 0; i < RS_TAPS; i++) {
            row[i] = (float)kernel(RS_TAPS / 2.0 - i - mu, fc);
            sum += row[i];
        }
        for (int i = 0; i < RS_TAPS; i++) {
            row[i] = (float)(row[i] / sum); // unity DC gain at every phase
        }
    }
    r->nominal = in_rate / out_rate;
    resamp_set_trim_ppm(r, 0.0);
}

void resamp_set_trim_ppm(resamp_t *r, double ppm)
{
    r->step = (uint64_t)llround(r->nominal * (1.0 + ppm * 1e-6) * 4294967296.0);
}

int resamp_process(resamp_t *r, const float *in, int n_in, float *out, int out_cap)
{
    int n_out = 0;
    for (int j = 0; j < n_in; j++) {
        r->pos = r->pos == 0 ? RS_TAPS - 1 : r->pos - 1;
        r->line[r->pos] = in[j];
        r->line[r->pos + RS_TAPS] = in[j];
        // Emit every output whose time falls in this input interval.
        while (r->mu < ONE) {
            uint32_t frac = (uint32_t)r->mu; // mu < 1: all fractional bits
            int p = (int)(frac >> (32 - PHASE_BITS));
            float f = (float)(frac & ((1u << (32 - PHASE_BITS)) - 1)) * (1.0f / (float)(1u << (32 - PHASE_BITS)));
            const float *a = r->table + p * RS_TAPS, *b = a + RS_TAPS, *x = r->line + r->pos;
            float y0 = dsp_dot(a, x, RS_TAPS), y1 = dsp_dot(b, x, RS_TAPS);
            if (n_out < out_cap) {
                out[n_out++] = y0 + f * (y1 - y0);
            }
            r->mu += r->step;
        }
        r->mu -= ONE;
    }
    return n_out;
}

void drift_ctl_init(drift_ctl_t *c, double out_rate, double target, double avg_s, double settle_s,
                    double limit_ppm)
{
    memset(c, 0, sizeof(*c));
    c->target = target;
    c->avg_tau = avg_s;
    c->avg = target;
    c->limit_ppm = limit_ppm;
    // The FIFO integrates the rate error: d(fill)/dt = -out_rate * (trim - drift) * 1e-6.
    // A proportional gain kp (ppm per sample) closes the loop with time
    // constant 1 / (out_rate * kp * 1e-6); the integral removes the steady
    // offset, set for critical damping.
    c->kp = 1e6 / (out_rate * settle_s);
    c->ki = c->kp * c->kp * out_rate * 1e-6 / 4.0;
}

double drift_ctl_update(drift_ctl_t *c, double fill, double dt)
{
    double k = dt / (c->avg_tau + dt);
    c->avg += k * (fill - c->avg);
    double e = c->avg - c->target; // too full -> consume input faster -> positive trim
    c->integ += c->ki * e * dt;
    if (c->integ > c->limit_ppm) {
        c->integ = c->limit_ppm;
    } else if (c->integ < -c->limit_ppm) {
        c->integ = -c->limit_ppm;
    }
    double ppm = c->kp * e + c->integ;
    c->ppm = ppm > c->limit_ppm ? c->limit_ppm : ppm < -c->limit_ppm ? -c->limit_ppm : ppm;
    return c->ppm;
}

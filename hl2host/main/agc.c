#include "agc.h"

#include <math.h>
#include <string.h>

void agc_init(agc_t *a, float fs, float target, float max_gain_db, float hang_ms, float decay_db_per_s)
{
    memset(a, 0, sizeof(*a));
    a->target = target;
    a->min_env = target / powf(10.0f, max_gain_db / 20.0f);
    a->env = a->min_env;
    a->decay = powf(10.0f, -decay_db_per_s / 20.0f / fs);
    a->hang = (int)(hang_ms * fs / 1000.0f);
}

void agc_process(agc_t *a, float *x, int n)
{
    for (int j = 0; j < n; j++) {
        float mag = fabsf(x[j]);
        if (mag >= a->env) {
            a->env = mag;
            a->hang_left = a->hang;
        } else if (a->hang_left > 0) {
            a->hang_left--;
        } else {
            a->env *= a->decay;
            if (a->env < a->min_env) {
                a->env = a->min_env;
            }
        }
        x[j] *= a->target / a->env;
    }
}

float agc_gain_db(const agc_t *a)
{
    return 20.0f * log10f(a->target / a->env);
}

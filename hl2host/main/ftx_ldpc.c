// Belief-propagation (sum-product) decoder for the FT8/FT4 (174,91) LDPC
// code, replacing ft8_lib's ldpc.c (same interface, ldpc.h; the vendored
// file is left out of the build, not edited).
//
// Same algorithm and the same tanh/atanh approximations as ft8_lib's
// bp_decode, arranged to cost less on the ESP32-S3 (which has no fast
// float divide and a single-issue FPU):
//   * a variable's message to a check is its total belief minus that
//     check's own contribution, not a fresh sum of the other two;
//   * a check's message to each variable comes from prefix and suffix
//     products over the row, not a product of the other five or six;
//   * edges are walked row by row through precomputed index tables;
//   * tanh and atanh (ft8_lib's approximations) are looked up in tables.
// Results match ft8_lib's to float rounding (test_ftx.c compares them).
#include <stdbool.h>
#include <stdint.h>

#include <ft8/constants.h>
#include <ft8/ldpc.h>

#define N FTX_LDPC_N
#define M FTX_LDPC_M
#define MAX_ROW 7

// Edge tables, built on first use from ft8_lib's 1-based kFTX_LDPC_Nm/Mn.
static bool s_ready;
static uint8_t s_deg[M];                // edges in each check
static uint8_t s_var[M][MAX_ROW];       // variable at each edge of a check
static uint8_t s_slot[M][MAX_ROW];      // which of the variable's 3 checks this edge is

static void build_tables(void)
{
    for (int m = 0; m < M; m++) {
        s_deg[m] = kFTX_LDPC_Num_rows[m];
        for (int i = 0; i < s_deg[m]; i++) {
            int n = kFTX_LDPC_Nm[m][i] - 1;
            s_var[m][i] = (uint8_t)n;
            for (int k = 0; k < 3; k++) {
                if (kFTX_LDPC_Mn[n][k] - 1 == m) {
                    s_slot[m][i] = (uint8_t)k;
                }
            }
        }
    }
    s_ready = true;
}

// ft8_lib's approximations (Pade-type rational functions).
static inline float fast_tanh(float x)
{
    if (x < -4.97f) {
        return -1.0f;
    }
    if (x > 4.97f) {
        return 1.0f;
    }
    float x2 = x * x;
    float a = x * (945.0f + x2 * (105.0f + x2));
    float b = 945.0f + x2 * (420.0f + x2 * 15.0f);
    return a / b;
}

static inline float fast_atanh(float x)
{
    float x2 = x * x;
    float a = x * (945.0f + x2 * (-735.0f + x2 * 64.0f));
    float b = (945.0f + x2 * (-1050.0f + x2 * 225.0f));
    return a / b;
}

// The same two functions, tabulated: a float divide costs tens of cycles on
// the ESP32-S3 and the decoder needs ~1000 of each per iteration. Linear
// interpolation between 1024 points stays within 1e-5 of the functions.
#define TANH_MAX 4.97f
#define LUT_N 1024
static float s_tanh[LUT_N + 2], s_atanh[LUT_N + 2];

static void build_luts(void)
{
    for (int i = 0; i <= LUT_N + 1; i++) {
        s_tanh[i] = fast_tanh(TANH_MAX * (float)i / LUT_N);
        float x = (float)i / LUT_N;
        s_atanh[i] = fast_atanh(x > 1.0f ? 1.0f : x);
    }
}

static inline float lut(const float *t, float u) // u >= 0, in table steps
{
    int i = (int)u;
    if (i >= LUT_N) {
        return t[LUT_N];
    }
    float f = u - (float)i;
    return t[i] + f * (t[i + 1] - t[i]);
}

static inline float tanh_lut(float x)
{
    float a = x < 0.0f ? -x : x;
    float y = a >= TANH_MAX ? 1.0f : lut(s_tanh, a * (LUT_N / TANH_MAX));
    return x < 0.0f ? -y : y;
}

static inline float atanh_lut(float x)
{
    float a = x < 0.0f ? -x : x;
    float y = lut(s_atanh, a * LUT_N);
    return x < 0.0f ? -y : y;
}

static int parity_errors(const uint8_t *plain)
{
    int errors = 0;
    for (int m = 0; m < M; m++) {
        uint8_t x = 0;
        for (int i = 0; i < s_deg[m]; i++) {
            x ^= plain[s_var[m][i]];
        }
        errors += x != 0;
    }
    return errors;
}

void bp_decode(float codeword[], int max_iters, uint8_t plain[], int *ok)
{
    if (!s_ready) {
        build_luts();
        build_tables();
    }
    float tov[N][3] = {{0}}; // check -> variable
    float toc[M][MAX_ROW];   // variable -> check, as tanh(-T/2)
    float total[N];
    int min_errors = M;

    for (int iter = 0; iter < max_iters; iter++) {
        int plain_sum = 0;
        for (int n = 0; n < N; n++) {
            total[n] = codeword[n] + tov[n][0] + tov[n][1] + tov[n][2];
            plain[n] = total[n] > 0.0f;
            plain_sum += plain[n];
        }
        if (plain_sum == 0) {
            break; // all zeros is not a valid message
        }
        int errors = parity_errors(plain);
        if (errors < min_errors) {
            min_errors = errors;
            if (errors == 0) {
                break;
            }
        }

        // Variables to checks.
        for (int m = 0; m < M; m++) {
            for (int i = 0; i < s_deg[m]; i++) {
                int n = s_var[m][i];
                toc[m][i] = tanh_lut(-(total[n] - tov[n][s_slot[m][i]]) * 0.5f);
            }
        }
        // Checks to variables: product of the row's other entries.
        for (int m = 0; m < M; m++) {
            int d = s_deg[m];
            float pre[MAX_ROW + 1], suf[MAX_ROW + 1];
            pre[0] = 1.0f;
            suf[d] = 1.0f;
            for (int i = 0; i < d; i++) {
                pre[i + 1] = pre[i] * toc[m][i];
            }
            for (int i = d - 1; i >= 0; i--) {
                suf[i] = suf[i + 1] * toc[m][i];
            }
            for (int i = 0; i < d; i++) {
                tov[s_var[m][i]][s_slot[m][i]] = -2.0f * atanh_lut(pre[i] * suf[i + 1]);
            }
        }
    }
    *ok = min_errors;
}

// ft8_lib's alternative decoder is not used by its decode path; the
// sum-product decoder above stands in for it so the interface is complete.
void ldpc_decode(float codeword[], int max_iters, uint8_t plain[], int *ok)
{
    bp_decode(codeword, max_iters, plain, ok);
}

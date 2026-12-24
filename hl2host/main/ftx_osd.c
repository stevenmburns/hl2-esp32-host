#include "ftx_osd.h"

#include <math.h>
#include <stdbool.h>
#include <string.h>

#include <ft8/constants.h>

#define N FTX_LDPC_N // 174
#define K FTX_LDPC_K // 91
#define W 3          // 64-bit words per row

typedef struct {
    uint64_t w[W];
} row_t;

static inline bool get(const row_t *r, int i) { return (r->w[i >> 6] >> (i & 63)) & 1u; }
static inline void set(row_t *r, int i) { r->w[i >> 6] |= (uint64_t)1 << (i & 63); }
static inline void xor_row(row_t *a, const row_t *b)
{
    for (int k = 0; k < W; k++) {
        a->w[k] ^= b->w[k];
    }
}

// Generator rows: message bit r gives codeword bit r and the parity bits
// whose generator row has bit r (encode.c's layout: message first).
static row_t s_gen[K];
static bool s_gen_ready;

static void gen_init(void)
{
    memset(s_gen, 0, sizeof(s_gen));
    for (int r = 0; r < K; r++) {
        set(&s_gen[r], r);
        for (int i = 0; i < FTX_LDPC_M; i++) {
            if (kFTX_LDPC_generator[i][r / 8] & (0x80u >> (r % 8))) {
                set(&s_gen[r], K + i);
            }
        }
    }
    s_gen_ready = true;
}

typedef struct {
    float rel;
    int idx;
} rel_t;

// Insertion sort would do, but 174 entries: a simple shell sort, descending.
static void sort_rel(rel_t *v, int n)
{
    for (int gap = n / 2; gap > 0; gap /= 2) {
        for (int i = gap; i < n; i++) {
            rel_t t = v[i];
            int j = i;
            for (; j >= gap && v[j - gap].rel < t.rel; j -= gap) {
                v[j] = v[j - gap];
            }
            v[j] = t;
        }
    }
}

// Distance of codeword c (permuted order) from the hard decisions y: sum of
// reliabilities where they differ.
static float distance(const row_t *c, const row_t *y, const float *rel)
{
    float d = 0.0f;
    for (int k = 0; k < W; k++) {
        uint64_t x = c->w[k] ^ y->w[k];
        while (x) {
            int b = __builtin_ctzll(x);
            d += rel[k * 64 + b];
            x &= x - 1;
        }
    }
    return d;
}

float ftx_osd_decode(const float llr[174], int depth, int pairs, uint8_t plain[174])
{
    if (!s_gen_ready) {
        gen_init();
    }
    // Columns by reliability, most reliable first.
    rel_t order[N];
    for (int i = 0; i < N; i++) {
        order[i].rel = fabsf(llr[i]);
        order[i].idx = i;
    }
    sort_rel(order, N);
    float rel[W * 64] = {0};
    row_t y = {{0}};
    for (int j = 0; j < N; j++) {
        rel[j] = order[j].rel;
        if (llr[order[j].idx] > 0.0f) {
            set(&y, j);
        }
    }
    // Generator rows in permuted column order.
    row_t g[K];
    for (int r = 0; r < K; r++) {
        memset(&g[r], 0, sizeof(g[r]));
        for (int j = 0; j < N; j++) {
            if (get(&s_gen[r], order[j].idx)) {
                set(&g[r], j);
            }
        }
    }
    // Gaussian elimination, pivoting on the most reliable columns first:
    // row r ends up the only row with a 1 in column piv[r].
    int piv[K];
    int rank = 0;
    for (int col = 0; col < N && rank < K; col++) {
        int p = -1;
        for (int r = rank; r < K; r++) {
            if (get(&g[r], col)) {
                p = r;
                break;
            }
        }
        if (p < 0) {
            continue;
        }
        row_t t = g[p];
        g[p] = g[rank];
        g[rank] = t;
        for (int r = 0; r < K; r++) {
            if (r != rank && get(&g[r], col)) {
                xor_row(&g[r], &g[rank]);
            }
        }
        piv[rank++] = col;
    }
    // Order 0: the codeword agreeing with y on the pivot columns.
    row_t best = {{0}};
    for (int r = 0; r < rank; r++) {
        if (get(&y, piv[r])) {
            xor_row(&best, &g[r]);
        }
    }
    const row_t c0 = best;
    float best_d = distance(&c0, &y, rel);
    if (depth >= 1) {
        for (int r = 0; r < rank; r++) {
            row_t c = c0;
            xor_row(&c, &g[r]);
            float d = distance(&c, &y, rel);
            if (d < best_d) {
                best_d = d, best = c;
            }
        }
    }
    if (depth >= 2) {
        int lo = rank - pairs < 0 ? 0 : rank - pairs; // least reliable pivots
        for (int a = lo; a < rank; a++) {
            row_t ca = c0;
            xor_row(&ca, &g[a]);
            for (int b = a + 1; b < rank; b++) {
                row_t c = ca;
                xor_row(&c, &g[b]);
                float d = distance(&c, &y, rel);
                if (d < best_d) {
                    best_d = d, best = c;
                }
            }
        }
    }
    for (int j = 0; j < N; j++) {
        plain[order[j].idx] = get(&best, j);
    }
    return best_d;
}

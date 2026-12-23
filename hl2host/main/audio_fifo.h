// Lock-free single-producer / single-consumer ring of int16 samples. The
// producer (radio task) and consumer (I2S task) may run on different
// cores: indices are published with release stores and read with acquire
// loads. Capacity is a power of two; indices run freely and wrap. Pure C.
#pragma once

#include <stdint.h>

#define AUDIO_FIFO_SIZE 16384u // 340 ms at 48 kHz

typedef struct {
    int16_t buf[AUDIO_FIFO_SIZE];
    uint32_t head; // written by the producer only
    uint32_t tail; // written by the consumer only
} audio_fifo_t;

static inline uint32_t audio_fifo_fill(const audio_fifo_t *f)
{
    return __atomic_load_n(&f->head, __ATOMIC_ACQUIRE) - __atomic_load_n(&f->tail, __ATOMIC_ACQUIRE);
}

// Producer: append up to n samples; returns how many fit.
static inline uint32_t audio_fifo_put(audio_fifo_t *f, const int16_t *x, uint32_t n)
{
    uint32_t head = f->head, tail = __atomic_load_n(&f->tail, __ATOMIC_ACQUIRE);
    uint32_t space = AUDIO_FIFO_SIZE - (head - tail);
    if (n > space) {
        n = space;
    }
    for (uint32_t k = 0; k < n; k++) {
        f->buf[(head + k) & (AUDIO_FIFO_SIZE - 1)] = x[k];
    }
    __atomic_store_n(&f->head, head + n, __ATOMIC_RELEASE);
    return n;
}

// Consumer: remove up to n samples; returns how many were available.
static inline uint32_t audio_fifo_get(audio_fifo_t *f, int16_t *x, uint32_t n)
{
    uint32_t tail = f->tail, head = __atomic_load_n(&f->head, __ATOMIC_ACQUIRE);
    if (n > head - tail) {
        n = head - tail;
    }
    for (uint32_t k = 0; k < n; k++) {
        x[k] = f->buf[(tail + k) & (AUDIO_FIFO_SIZE - 1)];
    }
    __atomic_store_n(&f->tail, tail + n, __ATOMIC_RELEASE);
    return n;
}

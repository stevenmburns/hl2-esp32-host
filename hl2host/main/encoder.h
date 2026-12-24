// Rotary encoder with push switch (EC11 or a KY-040 style module), read
// with the PCNT quadrature counter and a polled, debounced button.
#pragma once

#include <stdint.h>

#include "esp_err.h"

typedef struct {
    void (*on_turn)(int32_t detents); // positive = clockwise
    void (*on_click)(void); // short press, on release
    void (*on_long)(void);  // held ENCODER_LONG_MS, while still held
} encoder_cb_t;

#define ENCODER_LONG_MS 600

// Pins and counts per detent come from menuconfig. Starts a polling task on
// core 0; the callbacks run on it.
esp_err_t encoder_start(const encoder_cb_t *cb);

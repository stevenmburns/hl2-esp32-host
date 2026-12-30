// Rotary encoders with push switches (EC11 or KY-040 style modules), each
// read with its own PCNT quadrature counter and a debounced button. The task
// sleeps until an edge on an encoder pin, a switch pin or the expander's INT
// line, polls every 5 ms while anything is moving, then sleeps again.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct {
    void (*on_turn)(int32_t detents); // positive = clockwise
    void (*on_click)(void); // short press, on release
    void (*on_long)(void);  // held ENCODER_LONG_MS, while still held
} encoder_cb_t;

typedef struct {
    int pin_a, pin_b;
    int pin_sw;               // switch on a GPIO, or < 0 for none / on the expander
    int sw_iox_bit;           // with pin_sw < 0: input expander bit, or < 0 for no switch
    bool reverse;             // swap A and B
    const char *name;         // for the log
} encoder_pins_t;

#define ENCODER_LONG_MS 600
#define ENCODER_MAX 4 // the ESP32-S3 has four PCNT units

// Register an encoder (before encoder_start). Counts per detent come from
// menuconfig and apply to all of them.
esp_err_t encoder_add(const encoder_pins_t *pins, const encoder_cb_t *cb);

// Start one task on core 0 for every encoder added; the callbacks run on it,
// so they never run concurrently with each other. Expander switches with no
// INT pin (CONFIG_HL2_IOX_PIN_INT = -1) keep it polling every 5 ms.
esp_err_t encoder_start(void);

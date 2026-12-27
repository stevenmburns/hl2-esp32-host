// Pin plan check: with nearly every free GPIO of the ESP32-S3 in use, a
// menuconfig change can easily put two functions on one pin. Pure C.
#pragma once

typedef struct {
    int gpio; // < 0: not used
    const char *what;
} pin_use_t;

// Calls report(a, b) for each pair of entries sharing a GPIO, and for
// each entry on a pin that must not be used (b is NULL then): 22-25 do
// not exist, 26-37 are flash/PSRAM, 43/44 are the console UART, and
// strapping pin 45 sets the flash voltage at reset. Returns the number
// of problems.
int pins_check(const pin_use_t *uses, int n, void (*report)(const pin_use_t *a, const pin_use_t *b));

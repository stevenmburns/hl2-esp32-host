// Two PCA8574 (or PCF8574) I2C expanders: one for inputs (the encoders'
// push switches and spare buttons), one for outputs (reset lines, the
// amplifier enable, spare LEDs). Keeping inputs and outputs on separate
// chips means a write can never drive a button line low: the PCA8574 has
// no direction register, only a strong low and a weak high.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

// Input expander bits: the push switch of each encoder.
#define IOX_IN_SW_TUNE 0
#define IOX_IN_SW_VOL 1
#define IOX_IN_SW_GAIN 2
#define IOX_IN_SW_BAND 3

// Output expander bits.
#define IOX_OUT_LCD_RST 0 // both displays, active low
#define IOX_OUT_ETH_RST 1 // W5500, active low
#define IOX_OUT_AMP_EN 2  // MAX98357A SD: high = on (not used with the codec board)

// Bring up the I2C bus and find both chips. Returns ESP_OK if the bus came
// up, even when a chip does not answer (that chip's calls then do nothing,
// and iox_in_ok / iox_out_ok say so). At power-up every output pin floats
// high, so the resets are released and the amplifier is on.
esp_err_t iox_init(void);
bool iox_in_ok(void);
bool iox_out_ok(void);

// All 8 input levels (1 = high, so a pressed switch reads 0). Reads the
// chip only when its interrupt line says something changed (or every call
// if no interrupt pin is configured); otherwise returns the last value.
// Before iox_init, or with no input chip, returns 0xFF (nothing pressed).
uint8_t iox_read_inputs(void);

// The input chip's interrupt GPIO, or -1 when there is none (no INT pin
// configured, or no input chip answering): then only iox_read_inputs on a
// timer can see a switch change.
int iox_int_pin(void);
// True while the interrupt line is low: a change iox_read_inputs has not yet
// cleared. Always false without an interrupt pin.
bool iox_in_pending(void);

// Set one output bit; the others keep their last value. Safe from any task.
esp_err_t iox_set_output(int bit, bool level);

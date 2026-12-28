// NXP SGTL5000 codec, as on the PJRC Teensy audio board (Rev C, D, D2):
// I2S slave at 48 kHz with MCLK = 256 x Fs from the ESP32, headphone and
// line outputs from the DAC, microphone into the ADC.
#pragma once

#include <stdbool.h>

#include "esp_err.h"

// Call with MCLK, BCLK and WS already running. Takes about half a second
// (the analog supplies ramp up). The headphone output starts at 0 dB, and
// unmuted.
esp_err_t sgtl5000_init(void);

esp_err_t sgtl5000_hp_mute(bool mute);

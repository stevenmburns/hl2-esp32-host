// FT8/FT4 receive: slot capture on the radio task, decoding on its own task
// on core 0 at low priority (it uses a burst of CPU after each slot).
#pragma once

#include "esp_err.h"
#include "tuning.h"

// Allocate the slot buffers (PSRAM) and decoder, start the decode task.
esp_err_t ftx_start(void);

// Request a mode (any task). RADIO_SSB stops capture.
void ftx_set_mode(radio_mode_t mode);

// Receive audio at SSB_OUT_RATE, before AGC. Radio task only.
void ftx_feed(const float *audio, int n);

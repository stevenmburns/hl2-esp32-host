// FT8/FT4 receive. The radio task hands audio to a capture task on core 1,
// which cuts it into slots and builds each slot's first waterfall as the
// audio arrives; a decode task on core 0, at low priority, decodes the slot
// when its capture ends, showing each pass's decodes as the pass ends.
#pragma once

#include "esp_err.h"
#include "tuning.h"

// Allocate the slot buffers (PSRAM) and decoder, start the decode task.
esp_err_t ftx_start(void);

// Request a mode (any task). RADIO_SSB stops capture.
void ftx_set_mode(radio_mode_t mode);

// Receive audio at SSB_OUT_RATE, before AGC. Radio task only.
void ftx_feed(const float *audio, int n);

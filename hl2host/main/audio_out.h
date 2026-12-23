// Audio output: I2S at 48 kHz fed from a FIFO by its own task, so the
// audio device's clock sets the pace. The radio task pushes resampled audio
// and reads the fill level to trim the resampler.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "audio_cfg.h"
#include "esp_err.h"


esp_err_t audio_out_start(void);

// Producer side (one task only). Samples are full scale +-1.0; returns how
// many fitted (the rest are dropped and counted as an overrun).
int audio_out_write(const float *x, int n);
uint32_t audio_out_fill(void);
// False while (re)filling to the target after start-up or an underrun; the
// drift controller should hold off until then.
bool audio_out_playing(void);

typedef struct {
    uint32_t underruns, overruns;
    uint32_t blocks; // 240-frame blocks written since start: 200 per second
} audio_out_stats_t;
audio_out_stats_t audio_out_stats(void);

#pragma once

#include <stdint.h>

#include "esp_err.h"
#include "hl2_discovery.h"

typedef struct {
    float pkt_per_s;
    uint32_t lost;  // in the last second
    float dbfs;     // mean signal power, -999 if no samples
    float freq_hz;  // power-weighted mean frequency offset
} hl2_stream_stats_t;

typedef struct {
    uint32_t (*get_freq_hz)(void); // RX1 and TX frequency; polled, safe to change any time
    int (*get_lna_db)(void);       // HL2 receive gain, dB; polled like the frequency
    hl2_rate_t rate;
    void (*on_streaming)(void);                         // first data arrived (optional)
    void (*on_stats)(const hl2_stream_stats_t *stats);  // once a second (optional)
    // Each packet's RX1 samples, interleaved I,Q as 24-bit values (optional).
    // Runs on the radio task between packets: keep it well under 2.6 ms.
    void (*on_iq)(const int32_t *iq, int n_samples);
} hl2_stream_cfg_t;

// Start the radio streaming to us, keep it fed with EP2 packets (one per
// received EP6 packet at 48 kHz, so TX can later ride the same pacing), and
// log packet rate, losses and signal statistics once a second.
// Returns when the radio stops sending (ESP_ERR_TIMEOUT) or on socket error.
esp_err_t hl2_stream_run(const hl2_radio_t *radio, const hl2_stream_cfg_t *cfg);

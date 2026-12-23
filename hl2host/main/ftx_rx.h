// FT8/FT4 decoding of one recorded slot, on top of ft8_lib. Pure C.
//
// The caller records a slot's audio (starting at the slot boundary) and
// hands the whole buffer over; ftx_rx scales it to a fixed level, builds
// ft8_lib's waterfall, decodes every candidate and estimates each signal's
// SNR the way WSJT-X reports it (in a 2500 Hz bandwidth).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define FTX_TEXT_LEN 36   // ft8_lib's FTX_MAX_MESSAGE_LENGTH
#define FTX_MAX_DECODES 128
#define FTX_F_MIN_HZ 200.0f
#define FTX_F_MAX_HZ 3000.0f

typedef enum { FTX_FT8, FTX_FT4 } ftx_proto_t;

typedef struct {
    float snr_db;  // in 2500 Hz, as WSJT-X shows it
    float dt_s;    // start time minus the nominal 0.5 s into the slot
    float freq_hz; // audio frequency of the lowest tone
    int score;     // sync score of the candidate
    int ldpc_errors;
    char text[FTX_TEXT_LEN];
} ftx_decode_t;

typedef struct {
    int candidates; // sync candidates found, over all passes
    int skipped;    // of those, not decoded again: failed before, nothing changed near them
    int decoded;    // distinct messages
    int passes;     // decode passes run (a pass after one that decoded
                    // something works on the audio with those subtracted)
    bool out_of_time; // stopped by the time budget
    float gain_db;  // level correction applied to the slot
    // Time spent, ms: waterfall, sync search, noise baseline, LDPC + SNR.
    int waterfall_ms, search_ms, noise_ms, decode_ms;
} ftx_stats_t;

typedef struct ftx_rx ftx_rx_t;

// Allocates both protocols' waterfalls (about 250 KB at 8 kHz) with malloc.
ftx_rx_t *ftx_rx_create(int sample_rate);
void ftx_rx_free(ftx_rx_t *rx);

// Slot length in seconds: 15 for FT8, 7.5 for FT4.
float ftx_slot_seconds(ftx_proto_t proto);

// Optional: called between candidates during a decode, so a long decode
// can let lower-priority work run (on the board: a one-tick sleep).
void ftx_rx_set_yield(ftx_rx_t *rx, void (*yield)(void));

// Decode passes per slot (default FTX_DEFAULT_PASSES): each pass after the
// first decodes the audio with the earlier passes' signals subtracted. 1
// turns subtraction off.
#define FTX_DEFAULT_PASSES 3
void ftx_rx_set_passes(ftx_rx_t *rx, int passes);

// Time budget per slot (0, the default: none). A further pass starts only
// if one more as long as the last still fits, and a pass stops when the
// budget is spent, keeping what it decoded.
void ftx_rx_set_budget_ms(ftx_rx_t *rx, int ms);

// Decode n samples recorded from the start of a slot. Returns the number of
// decodes written to out (at most max_out). The callsign table, used to
// resolve hashed callsigns, carries over from slot to slot.
int ftx_rx_decode(ftx_rx_t *rx, ftx_proto_t proto, const float *audio, int n, ftx_decode_t *out, int max_out,
                  ftx_stats_t *stats);

// FT8/FT4 decoding of one recorded slot, on top of ft8_lib. Pure C.
//
// A slot's audio (starting at the slot boundary) goes into an ftx_stream,
// as it arrives or all at once: the stream scales it to a fixed level and
// builds ft8_lib's waterfall block by block, so on the board the first
// pass's waterfall is done when the capture ends. ftx_rx then decodes every
// candidate and estimates each signal's SNR the way WSJT-X reports it (in a
// 2500 Hz bandwidth).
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
    bool ap;       // decoded with a priori information (ftx_rx_set_ap)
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
    // Time spent, ms: the first pass's waterfall (built as the audio was
    // fed), the later passes' waterfalls, sync search, noise baseline,
    // LDPC + SNR + subtraction.
    int stream_ms, waterfall_ms, search_ms, noise_ms, decode_ms;
} ftx_stats_t;

// One slot's audio and its waterfall.
typedef struct ftx_stream ftx_stream_t;

// Waterfalls for both protocols and a slot of audio, with malloc.
ftx_stream_t *ftx_stream_create(int sample_rate);
void ftx_stream_free(ftx_stream_t *s);
// Start a slot. Its level is set from its first second (FTX_GAIN_S), so
// the waterfall waits for that much audio, then keeps up with the feed.
#define FTX_GAIN_S 1.0f
void ftx_stream_begin(ftx_stream_t *s, ftx_proto_t proto);
// Append audio (beyond a slot's worth it is ignored).
void ftx_stream_feed(ftx_stream_t *s, const float *x, int n);

// Called after each decode pass with every decode so far: out[0, n_out),
// of which [first_new, n_out) are this pass's. pass counts from 1.
typedef void (*ftx_pass_cb_t)(void *ctx, int pass, const ftx_decode_t *out, int first_new, int n_out);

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

// Fine demodulation (ftx_demod.h) of candidates: 0 off (the default), 1
// when the waterfall decode fails, 2 instead of it.
void ftx_rx_set_demod(ftx_rx_t *rx, int mode);

// A priori decoding (needs the fine demodulation on; off by default): the
// QSOs heard in the last few slots predict who sends next, to whom, and on
// what frequency. A candidate there that fails to decode is tried again
// with those callsigns taken as known.
void ftx_rx_set_ap(ftx_rx_t *rx, bool on);

// Time budget per slot (0, the default: none). A further pass starts only
// if one more as long as the last still fits, and a pass stops when the
// budget is spent, keeping what it decoded.
void ftx_rx_set_budget_ms(ftx_rx_t *rx, int ms);

// Decode n samples recorded from the start of a slot. Returns the number of
// decodes written to out (at most max_out). The callsign table, used to
// resolve hashed callsigns, carries over from slot to slot.
int ftx_rx_decode(ftx_rx_t *rx, ftx_proto_t proto, const float *audio, int n, ftx_decode_t *out, int max_out,
                  ftx_stats_t *stats);

// The same for a slot fed to s, which the decode uses up (later passes
// subtract signals from its audio). cb, if not NULL, sees each pass's
// decodes as soon as the pass ends.
int ftx_rx_decode_stream(ftx_rx_t *rx, ftx_stream_t *s, ftx_decode_t *out, int max_out, ftx_stats_t *stats,
                         ftx_pass_cb_t cb, void *ctx);

// The recent decodes, for the web page: a ring of entries numbered in
// arrival order, and their JSON. Pure C, no locking (the caller's job).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "ftx_rx.h"

typedef struct {
    uint32_t seq;      // 1, 2, ... in arrival order
    int64_t slot_utc;  // slot start, seconds since 1970
    uint32_t dial_hz;  // the radio's dial frequency
    float snr_db, dt_s, freq_hz;
    uint8_t proto;     // ftx_proto_t
    bool ap;
    char text[FTX_TEXT_LEN];
} ftx_log_entry_t;

typedef struct {
    ftx_log_entry_t *e; // cap entries
    int cap;
    uint32_t next_seq;  // the next entry's number (1 at first)
} ftx_log_t;

// Storage for cap entries comes from the caller.
void ftx_log_init(ftx_log_t *log, ftx_log_entry_t *storage, int cap);
void ftx_log_add(ftx_log_t *log, int64_t slot_utc, ftx_proto_t proto, uint32_t dial_hz, const ftx_decode_t *d);

// JSON of the entries after number `since`, oldest first, as many as fit
// in cap bytes:
//   {"last":N,"more":false,"decodes":[{"seq":..,"t":..,"proto":"FT8",
//    "dial":..,"snr":..,"dt":..,"freq":..,"ap":false,"text":".."},...]}
// "last" is the newest entry written (pass it as since next time); "more"
// says entries were left out for lack of room. Entries older than the
// ring holds are gone. Returns the length, or -1 if cap is too small for
// even an empty answer.
int ftx_log_json(const ftx_log_t *log, uint32_t since, char *buf, int cap);

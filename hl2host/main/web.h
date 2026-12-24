// The board's web page: the decode list (like WSJT-X's Band Activity) at
// http://hl2host.local/ (or the board's address), and its data at
// /api/decodes?since=N (the page polls it).
#pragma once

#include <stdint.h>

#include "esp_err.h"

typedef struct {
    uint32_t (*get_dial_hz)(void);
    const char *(*get_mode)(void); // "SSB", "FT8", "FT4"
} web_cfg_t;

// Start the HTTP server and announce it over mDNS. Call once the network
// is up.
esp_err_t web_start(const web_cfg_t *cfg);

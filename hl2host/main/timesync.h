// Wall-clock time from SNTP, needed to find FT8/FT4 slot boundaries.
#pragma once

#include <stdbool.h>

#include "esp_err.h"

// Start SNTP against CONFIG_HL2_NTP_SERVER; call once the network is up.
esp_err_t timesync_start(void);
// True once the clock has been set at least once.
bool timesync_ok(void);

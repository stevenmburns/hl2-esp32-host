#pragma once

// The 5 V buck's switching clock, driven from the ESP32 so its harmonics stay
// off the receive frequency (see buck_plan.h). Without CONFIG_HL2_BUCK_SYNC
// these do nothing and the buck runs from its own RT resistor.

#include <stdint.h>

#include "esp_err.h"
#include "sdkconfig.h"

#ifdef CONFIG_HL2_BUCK_SYNC
// Start the clock, placed for dial_hz. Call once, before anything else tunes.
esp_err_t buck_sync_start(uint32_t dial_hz);
// Move the clock if a harmonic has come too close to dial_hz. Call from one
// task (the one that tunes); cheap when nothing needs to change.
void buck_sync_follow(uint32_t dial_hz);
#else
static inline esp_err_t buck_sync_start(uint32_t dial_hz)
{
    (void)dial_hz;
    return ESP_OK;
}
static inline void buck_sync_follow(uint32_t dial_hz) { (void)dial_hz; }
#endif

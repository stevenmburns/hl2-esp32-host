// Round GC9A01 display: frequency readout and link status.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "tuning.h"

typedef enum {
    UI_LINK_WIFI,      // joining WiFi
    UI_LINK_SEARCHING, // no HL2 answering discovery
    UI_LINK_BUSY,      // HL2 streaming to another host
    UI_LINK_STREAMING,
} ui_link_t;

// Bring up the SPI bus, panel and LVGL (its task runs on core 0).
esp_err_t ui_init(void);

// All setters are safe to call from any task.
void ui_set_freq(uint32_t hz);
void ui_set_link(ui_link_t link);
// Tuning step, shown under the frequency.
void ui_set_step(uint32_t hz);
// Once-a-second stream figures; dbfs below -150 hides the level.
void ui_set_stream(float pkt_per_s, uint32_t lost_per_s, float dbfs);
// Operating mode: SSB shows the step and stream figures; FT8/FT4 show the
// mode and the latest decodes instead.
void ui_set_mode(radio_mode_t mode);
// Show text in place of the link line for FLASH_MS (volume, gain, band).
void ui_flash(const char *text);
// Audio muted: shown on the link line until unmuted.
void ui_set_muted(bool muted);
// FT8/FT4: a status line and the two strongest decodes of the last slot.
void ui_set_ftx(const char *status, const char *line1, const char *line2);

// Audio output settings shared by the firmware and the host tests. Pure C.
#pragma once

#define AUDIO_OUT_RATE 48000
#define AUDIO_OUT_TARGET_FILL 4800 // 100 ms: WiFi bunches packets by +-30 ms
// Drift loop: smooth the fill over 5 s, settle over about a minute, and
// never trim by more than 1000 ppm (crystals are within +-50 ppm).
#define AUDIO_DRIFT_AVG_S 5.0
#define AUDIO_DRIFT_SETTLE_S 60.0
#define AUDIO_DRIFT_LIMIT_PPM 1000.0

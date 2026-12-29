#include "buck_sync.h"

#ifdef CONFIG_HL2_BUCK_SYNC

#include "buck_plan.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_log.h"

static const char *TAG = "buck";

// The HL2 streams 48 kHz of I/Q centred on the dial, so a harmonic within
// 24 kHz of the dial lands in it. Keep one at least KEEP away; when it has to
// move, move it at least WANT away so small tuning steps don't move it again.
#define KEEP_HZ 30000u
#define WANT_HZ 100000u

#define MODE LEDC_LOW_SPEED_MODE
#define TIMER LEDC_TIMER_3   // clear of any other LEDC user
#define CHANNEL LEDC_CHANNEL_7

static int s_div = -1;

static void log_clock(uint32_t dial_hz)
{
    ESP_LOGI(TAG, "clock %.1f kHz (40 MHz / %d): nearest harmonic %lu kHz from %lu Hz",
             BUCK_SRC_HZ / 1000.0 / s_div, s_div,
             (unsigned long)(buck_harmonic_distance_hz(dial_hz, s_div) / 1000), (unsigned long)dial_hz);
}

esp_err_t buck_sync_start(uint32_t dial_hz)
{
    int div = buck_pick_div(dial_hz, -1, KEEP_HZ, WANT_HZ);
    // APB is the crystal-locked 80 MHz, and one-bit duty halves it, so the
    // driver's divider is the whole number div (see buck_clock_hz).
    const ledc_timer_config_t t = {
        .speed_mode = MODE,
        .duty_resolution = LEDC_TIMER_1_BIT,
        .timer_num = TIMER,
        .freq_hz = buck_clock_hz(div),
        .clk_cfg = LEDC_USE_APB_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&t), TAG, "timer");
    // 50% duty. The pin stays an input until here, and the buck runs from its
    // RT resistor meanwhile. Never leave it driven steadily: held low through
    // R9 it looks like a tiny RT and pushes the frequency far too high.
    const ledc_channel_config_t c = {
        .gpio_num = CONFIG_HL2_BUCK_SYNC_PIN,
        .speed_mode = MODE,
        .channel = CHANNEL,
        .timer_sel = TIMER,
        .duty = 1,
        .hpoint = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&c), TAG, "channel");
    s_div = div;
    log_clock(dial_hz);
    return ESP_OK;
}

void buck_sync_follow(uint32_t dial_hz)
{
    if (s_div < 0) {
        return;
    }
    int div = buck_pick_div(dial_hz, s_div, KEEP_HZ, WANT_HZ);
    if (div == s_div) {
        return;
    }
    // The buck's PLL relocks within 230 us; its output barely moves.
    if (ledc_set_freq(MODE, TIMER, buck_clock_hz(div)) != ESP_OK) {
        ESP_LOGW(TAG, "could not move the clock");
        return;
    }
    s_div = div;
    log_clock(dial_hz);
}

#endif

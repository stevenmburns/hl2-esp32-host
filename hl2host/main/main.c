// HL2 host: join WiFi, find the Hermes-Lite 2 by discovery, stream RX I/Q.

#include <inttypes.h>
#include <math.h>
#include <stdio.h>

#include "agc.h"
#include "audio_out.h"
#include "buck_sync.h"
#include "encoder.h"
#include "ftx_board_bench.h"
#include "ftx_task.h"
#include "iox.h"
#include "pins.h"
#include "web.h"
#include "esp_timer.h"
#include "resamp.h"
#include "ssb_rx.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hl2_discovery.h"
#include "hl2_stream.h"
#include "lwip/inet.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "timesync.h"
#include "tuning.h"
#include "ui.h"
#include "wifi.h"

static const char *TAG = "hl2host";

#define DEFAULT_FREQ_HZ 14200000 // 20 m; the fake HL2 puts a carrier at 14.201 MHz

static void log_radio(const hl2_radio_t *r)
{
    struct in_addr a = {.s_addr = r->ip};
    const hl2_info_t *i = &r->info;
    ESP_LOGI(TAG,
             "found %s at %s  mac %02x:%02x:%02x:%02x:%02x:%02x  gateware %u.%u  board rev %u  rx %u  %s",
             i->board_id == HL2_BOARD_HERMES_LITE ? "Hermes-Lite" : "HPSDR radio", inet_ntoa(a),
             i->mac[0], i->mac[1], i->mac[2], i->mac[3], i->mac[4], i->mac[5], i->gw_major, i->gw_minor,
             i->board_rev, i->n_rx, i->status == 0x03 ? "BUSY (streaming to another host)" : "idle");
    if (i->board_id != HL2_BOARD_HERMES_LITE) {
        ESP_LOGW(TAG, "board id 0x%02x is not a Hermes-Lite", i->board_id);
    }
}

static void radio_task(void *arg);

// VFO and mode: written by the encoder task (core 0), read by the radio
// task (core 1).
static portMUX_TYPE s_tune_mux = portMUX_INITIALIZER_UNLOCKED;
static tuning_t s_tune;
static band_mem_t s_bands;
static radio_mode_t s_mode = RADIO_SSB;

// Volume and receive gain: written by the encoder task, read by the radio
// task. Plain ints, so reads and writes are atomic.
#define VOL_STEP_DB 2
#define VOL_MIN_DB (-60)
#define GAIN_STEP_DB 2
static volatile int s_vol_db = CONFIG_HL2_VOLUME_DEFAULT_DB;
static volatile bool s_muted;
static volatile int s_lna_db = CONFIG_HL2_LNA_DEFAULT_DB;

static int get_lna_db(void) { return s_lna_db; }

static radio_mode_t get_mode(void)
{
    taskENTER_CRITICAL(&s_tune_mux);
    radio_mode_t m = s_mode;
    taskEXIT_CRITICAL(&s_tune_mux);
    return m;
}

static const char *get_mode_name(void) { return radio_mode_name(get_mode()); }

static uint32_t get_freq_hz(void)
{
    taskENTER_CRITICAL(&s_tune_mux);
    uint32_t hz = s_tune.freq_hz;
    taskEXIT_CRITICAL(&s_tune_mux);
    return hz;
}

// A new dial frequency, from the encoder task: show it, and keep the buck's
// harmonics off it.
static void freq_changed(uint32_t hz)
{
    ui_set_freq(hz);
    buck_sync_follow(hz);
}

// SSB: tune by the step. FT8/FT4: hop between the bands' dial frequencies.
static void on_turn(int32_t detents)
{
    taskENTER_CRITICAL(&s_tune_mux);
    bool changed;
    if (s_mode == RADIO_SSB) {
        changed = tuning_turn(&s_tune, detents);
        band_mem_note(&s_bands, s_tune.freq_hz);
    } else {
        uint32_t to = radio_dial_hop(s_mode, s_tune.freq_hz, detents);
        changed = to != s_tune.freq_hz;
        s_tune.freq_hz = to;
    }
    uint32_t hz = s_tune.freq_hz;
    taskEXIT_CRITICAL(&s_tune_mux);
    if (changed) {
        freq_changed(hz);
    }
}

static void on_click(void)
{
    if (get_mode() != RADIO_SSB) {
        return; // reserved for transmit actions
    }
    taskENTER_CRITICAL(&s_tune_mux);
    tuning_next_step(&s_tune);
    uint32_t step = tuning_step_hz(&s_tune);
    taskEXIT_CRITICAL(&s_tune_mux);
    ui_set_step(step);
    ESP_LOGI(TAG, "tuning step %lu Hz", (unsigned long)step);
}

// Long press: SSB -> FT8 -> FT4 -> SSB. Entering a digital mode moves to the
// nearest band's dial frequency.
static void on_long(void)
{
    taskENTER_CRITICAL(&s_tune_mux);
    s_mode = (radio_mode_t)((s_mode + 1) % RADIO_N_MODES);
    radio_mode_t m = s_mode;
    if (m != RADIO_SSB) {
        s_tune.freq_hz = radio_dial_hop(m, s_tune.freq_hz, 0);
    }
    uint32_t hz = s_tune.freq_hz;
    taskEXIT_CRITICAL(&s_tune_mux);
    ftx_set_mode(m);
    ui_set_mode(m);
    freq_changed(hz);
    ESP_LOGI(TAG, "mode %s at %lu Hz", radio_mode_name(m), (unsigned long)hz);
}

// ---- Volume, gain and band knobs ------------------------------------------------

static void on_vol_turn(int32_t detents)
{
    s_vol_db = tuning_knob(s_vol_db, detents, VOL_STEP_DB, VOL_MIN_DB, 0);
    s_muted = false;
    ui_set_muted(false);
    char t[24];
    snprintf(t, sizeof(t), "volume %d dB", s_vol_db);
    ui_flash(t);
}

static void on_vol_click(void)
{
    s_muted = !s_muted;
    ui_set_muted(s_muted);
}

#ifdef CONFIG_HL2_GAIN_ENC
static void show_gain(void)
{
    char t[24];
    snprintf(t, sizeof(t), "RF gain %+d dB", s_lna_db);
    ui_flash(t);
    ESP_LOGI(TAG, "HL2 receive gain %+d dB", s_lna_db);
}

static void on_gain_turn(int32_t detents)
{
    s_lna_db = tuning_knob(s_lna_db, detents, GAIN_STEP_DB, HL2_LNA_MIN_DB, HL2_LNA_MAX_DB);
    show_gain();
}

static void on_gain_click(void)
{
    s_lna_db = CONFIG_HL2_LNA_DEFAULT_DB;
    show_gain();
}
#endif

// SSB: to the frequency last used on the next band. FT8/FT4: to the next
// band's dial frequency (as the tuning knob does in those modes).
static void on_band_turn(int32_t detents)
{
    taskENTER_CRITICAL(&s_tune_mux);
    uint32_t from = s_tune.freq_hz, to;
    if (s_mode == RADIO_SSB) {
        to = band_mem_hop(&s_bands, from, detents);
    } else {
        to = radio_dial_hop(s_mode, from, detents);
    }
    s_tune.freq_hz = to;
    taskEXIT_CRITICAL(&s_tune_mux);
    if (to != from) {
        freq_changed(to);
        ui_flash(radio_band_name(radio_band_of(to)));
    }
}

// With nearly every GPIO in use, check the menuconfig pin plan at boot.
static void report_pin(const pin_use_t *a, const pin_use_t *b)
{
    if (b) {
        ESP_LOGE(TAG, "pin conflict: GPIO%d is both %s and %s", a->gpio, a->what, b->what);
    } else {
        ESP_LOGE(TAG, "GPIO%d (%s) is reserved on the ESP32-S3 N16R8", a->gpio, a->what);
    }
}

#ifndef CONFIG_HL2_IOX
#define CONFIG_HL2_IOX_PIN_INT (-1)
#endif
#ifndef CONFIG_HL2_AUDIO_SGTL5000
#define CONFIG_HL2_I2S_PIN_MCLK (-1)
#endif
#ifndef CONFIG_HL2_BUCK_SYNC
#define CONFIG_HL2_BUCK_SYNC_PIN (-1)
#endif
#define ENC_PINS(SYM, label)                                                                              \
    {CONFIG_HL2_##SYM##_ENC_PIN_A, label " encoder A"}, {CONFIG_HL2_##SYM##_ENC_PIN_B, label " encoder B"}, \
        {CONFIG_HL2_##SYM##_ENC_PIN_SW, label " encoder switch"}

static void check_pins(void)
{
    const pin_use_t uses[] = {
        {CONFIG_HL2_LCD_PIN_SCLK, "display SCLK"},
        {CONFIG_HL2_LCD_PIN_MOSI, "display MOSI"},
        {CONFIG_HL2_LCD_PIN_CS, "display CS"},
        {CONFIG_HL2_LCD_PIN_DC, "display DC"},
        {CONFIG_HL2_LCD_PIN_RST, "display RST"},
        {CONFIG_HL2_I2S_PIN_MCLK, "I2S MCLK"},
        {CONFIG_HL2_I2S_PIN_BCLK, "I2S BCLK"},
        {CONFIG_HL2_I2S_PIN_WS, "I2S WS"},
        {CONFIG_HL2_I2S_PIN_DOUT, "I2S data out"},
        {CONFIG_HL2_ENC_PIN_A, "tuning encoder A"},
        {CONFIG_HL2_ENC_PIN_B, "tuning encoder B"},
        {CONFIG_HL2_ENC_PIN_SW, "tuning encoder switch"},
#ifdef CONFIG_HL2_VOL_ENC
        ENC_PINS(VOL, "volume"),
#endif
#ifdef CONFIG_HL2_GAIN_ENC
        ENC_PINS(GAIN, "RF gain"),
#endif
#ifdef CONFIG_HL2_BAND_ENC
        ENC_PINS(BAND, "band"),
#endif
        {CONFIG_HL2_I2C_PIN_SDA, "I2C SDA"},
        {CONFIG_HL2_I2C_PIN_SCL, "I2C SCL"},
        {CONFIG_HL2_IOX_PIN_INT, "expander INT"},
        {CONFIG_HL2_BUCK_SYNC_PIN, "buck sync clock"},
    };
    int n = pins_check(uses, (int)(sizeof(uses) / sizeof(uses[0])), report_pin);
    if (n) {
        ESP_LOGE(TAG, "%d pin problem(s): fix them in menuconfig -> HL2 host hardware", n);
    }
}

static void start_encoders(void)
{
    const encoder_pins_t tune_pins = {
        .pin_a = CONFIG_HL2_ENC_PIN_A,
        .pin_b = CONFIG_HL2_ENC_PIN_B,
        .pin_sw = CONFIG_HL2_ENC_PIN_SW,
        .sw_iox_bit = IOX_IN_SW_TUNE,
#ifdef CONFIG_HL2_ENC_REVERSE
        .reverse = true,
#endif
        .name = "tuning",
    };
    const encoder_cb_t tune = {.on_turn = on_turn, .on_click = on_click, .on_long = on_long};
    if (encoder_add(&tune_pins, &tune) != ESP_OK) {
        ESP_LOGE(TAG, "tuning encoder init failed; tuning is fixed");
    }
#define ADD_ENC(SYM, label, ...)                                                                        \
    do {                                                                                              \
        const encoder_pins_t p = {.pin_a = CONFIG_HL2_##SYM##_ENC_PIN_A,                              \
                                  .pin_b = CONFIG_HL2_##SYM##_ENC_PIN_B,                              \
                                  .pin_sw = CONFIG_HL2_##SYM##_ENC_PIN_SW,                            \
                                  .sw_iox_bit = IOX_IN_SW_##SYM,                                      \
                                  .reverse = IS_REVERSE_##SYM,                                        \
                                  .name = label};                                                     \
        const encoder_cb_t c = {__VA_ARGS__};                                                         \
        if (encoder_add(&p, &c) != ESP_OK) {                                                          \
            ESP_LOGE(TAG, "%s encoder init failed", label);                                           \
        }                                                                                             \
    } while (0)
#ifdef CONFIG_HL2_VOL_ENC
#ifdef CONFIG_HL2_VOL_ENC_REVERSE
#define IS_REVERSE_VOL true
#else
#define IS_REVERSE_VOL false
#endif
    ADD_ENC(VOL, "volume", .on_turn = on_vol_turn, .on_click = on_vol_click);
#endif
#ifdef CONFIG_HL2_GAIN_ENC
#ifdef CONFIG_HL2_GAIN_ENC_REVERSE
#define IS_REVERSE_GAIN true
#else
#define IS_REVERSE_GAIN false
#endif
    ADD_ENC(GAIN, "RF gain", .on_turn = on_gain_turn, .on_click = on_gain_click);
#endif
#ifdef CONFIG_HL2_BAND_ENC
#ifdef CONFIG_HL2_BAND_ENC_REVERSE
#define IS_REVERSE_BAND true
#else
#define IS_REVERSE_BAND false
#endif
    ADD_ENC(BAND, "band", .on_turn = on_band_turn);
#endif
    if (encoder_start() != ESP_OK) {
        ESP_LOGE(TAG, "encoder task did not start");
    }
}

static void on_streaming(void)
{
    ui_set_link(UI_LINK_STREAMING);
}

// ---- Receive audio ----------------------------------------------------------
// I/Q 48k -> SSB demod 8k -> AGC -> resampler (trimmed to the I2S clock) -> I2S 48k

static ssb_rx_t s_ssb;
static agc_t s_agc;
static resamp_t s_rs;
static drift_ctl_t s_drift;
static bool s_audio_ok;
static struct {
    uint32_t samples, crossings;
    float last, peak;
    int64_t dsp_us, t_ctl;
    uint32_t blocks;
} s_audio;

static ssb_mode_t mode_for(uint32_t hz)
{
    return hz >= 10000000 ? SSB_USB : SSB_LSB; // amateur convention
}

static void on_iq(const int32_t *iq, int n)
{
    static float audio[2 * 63 / SSB_DECIM + 2];
    static float out[(2 * 63 / SSB_DECIM + 2) * (AUDIO_OUT_RATE / SSB_OUT_RATE) + 4];
    int64_t t0 = esp_timer_get_time();
    if (get_mode() == RADIO_SSB) {
        ssb_rx_set_mode(&s_ssb, mode_for(get_freq_hz()));
        ssb_rx_set_passband(&s_ssb, 300.0f, 2700.0f);
    } else {
        ssb_rx_set_mode(&s_ssb, SSB_USB); // FT8/FT4 use USB on every band
        ssb_rx_set_passband(&s_ssb, 100.0f, 3100.0f);
    }
    int m = ssb_rx_process(&s_ssb, iq, n, audio, sizeof(audio) / sizeof(audio[0]));
    ftx_feed(audio, m); // before the AGC: the decoder sets its own level per slot
    agc_process(&s_agc, audio, m);
    // Volume (and mute) after the AGC, eased in over ~10 ms to avoid clicks.
    static float vol_gain = 0.0f;
    float target = s_muted ? 0.0f : powf(10.0f, s_vol_db / 20.0f);
    for (int k = 0; k < m; k++) {
        vol_gain += (target - vol_gain) * 0.0125f;
        audio[k] *= vol_gain;
    }
    if (s_audio_ok) {
        int q = resamp_process(&s_rs, audio, m, out, sizeof(out) / sizeof(out[0]));
        audio_out_write(out, q);
        if (audio_out_playing()) {
            double dt = s_audio.t_ctl ? (t0 - s_audio.t_ctl) / 1e6 : 0.0;
            resamp_set_trim_ppm(&s_rs, drift_ctl_update(&s_drift, audio_out_fill(), dt));
        } else {
            // (Re)filling after start-up or an underrun: start the loop afresh.
            drift_ctl_init(&s_drift, AUDIO_OUT_RATE, AUDIO_OUT_TARGET_FILL, AUDIO_DRIFT_AVG_S, AUDIO_DRIFT_SETTLE_S,
                       AUDIO_DRIFT_LIMIT_PPM);
            resamp_set_trim_ppm(&s_rs, 0.0);
        }
        s_audio.t_ctl = t0;
    }
    s_audio.dsp_us += esp_timer_get_time() - t0;
    for (int k = 0; k < m; k++) {
        if (s_audio.last < 0.0f && audio[k] >= 0.0f) {
            s_audio.crossings++;
        }
        s_audio.last = audio[k];
        float a = audio[k] < 0 ? -audio[k] : audio[k];
        if (a > s_audio.peak) {
            s_audio.peak = a;
        }
    }
    s_audio.samples += m;
}

static void on_stats(const hl2_stream_stats_t *s)
{
    ui_set_stream(s->pkt_per_s, s->lost, s->dbfs);
    // Zero crossings per second over samples per second gives the tone
    // frequency for a single tone (the fake HL2's carrier).
    audio_out_stats_t ao = audio_out_stats();
    ESP_LOGI(TAG,
             "audio %s: %lu samp/s  ~%lu Hz  peak %.2f  AGC %+.0f dB  DSP %.1f%%  |  I2S fill %lu  trim %+.1f ppm  "
             "underruns %lu  overruns %lu  blocks %lu/s",
             s_ssb.mode == SSB_USB ? "USB" : "LSB", (unsigned long)s_audio.samples,
             (unsigned long)(s_audio.samples ? (uint64_t)s_audio.crossings * SSB_OUT_RATE / s_audio.samples : 0),
             s_audio.peak, agc_gain_db(&s_agc), s_audio.dsp_us / 1e4, (unsigned long)audio_out_fill(), s_drift.ppm,
             (unsigned long)ao.underruns, (unsigned long)ao.overruns, (unsigned long)(ao.blocks - s_audio.blocks));
    s_audio.blocks = ao.blocks;
    s_audio.samples = s_audio.crossings = 0;
    s_audio.peak = 0.0f;
    s_audio.dsp_us = 0;
}

void app_main(void)
{
    ftx_board_bench_run(); // only with CONFIG_HL2_FTX_BOARD_BENCH
    check_pins();
    // Expanders first: the display's reset line is on one of them.
    if (iox_init() != ESP_OK) {
        ESP_LOGE(TAG, "I2C bus init failed; no encoder switches, display uses its software reset");
    }
    // The display is optional: the radio keeps working without it.
    if (ui_init() != ESP_OK) {
        ESP_LOGE(TAG, "display init failed; continuing without it");
    }
    tuning_init(&s_tune, DEFAULT_FREQ_HZ, 1);
    band_mem_init(&s_bands);
#if defined(CONFIG_HL2_START_FT8)
    s_mode = RADIO_FT8;
#elif defined(CONFIG_HL2_START_FT4)
    s_mode = RADIO_FT4;
#endif
    if (s_mode != RADIO_SSB) {
        s_tune.freq_hz = radio_dial_hop(s_mode, s_tune.freq_hz, 0);
    }
    ui_set_freq(s_tune.freq_hz);
    if (buck_sync_start(s_tune.freq_hz) != ESP_OK) {
        ESP_LOGE(TAG, "buck sync clock did not start; the buck runs at 500 kHz");
    }
    ui_set_step(tuning_step_hz(&s_tune));
    ui_set_mode(s_mode);
    ssb_rx_init(&s_ssb, mode_for(s_tune.freq_hz), 300.0f, 2700.0f);
    agc_init(&s_agc, SSB_OUT_RATE, 0.5f, 70.0f, 250.0f, 20.0f);
    resamp_init(&s_rs, SSB_OUT_RATE, AUDIO_OUT_RATE);
    drift_ctl_init(&s_drift, AUDIO_OUT_RATE, AUDIO_OUT_TARGET_FILL, AUDIO_DRIFT_AVG_S, AUDIO_DRIFT_SETTLE_S,
                       AUDIO_DRIFT_LIMIT_PPM);
    s_audio_ok = audio_out_start() == ESP_OK;
#ifndef CONFIG_HL2_AUDIO_SGTL5000
    iox_set_output(IOX_OUT_AMP_EN, s_audio_ok); // the amplifier powers up on; off if there is no audio
#endif
    if (!s_audio_ok) {
        ESP_LOGE(TAG, "audio output init failed; continuing without it");
    }
    if (ftx_start(get_freq_hz) != ESP_OK) {
        ESP_LOGE(TAG, "FT8/FT4 decoder init failed; continuing without it");
    }
    ftx_set_mode(s_mode);
    start_encoders();

    // Network and DSP work runs pinned to core 1, away from the WiFi driver
    // on core 0.
    xTaskCreatePinnedToCore(radio_task, "radio", 8192, NULL, 10, NULL, 1);
}

static void radio_task(void *arg)
{
    esp_err_t err = nvs_flash_init(); // WiFi driver keeps calibration data in NVS
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    wifi_link_t link;
    if (wifi_connect(30000, &link) != ESP_OK) {
        ESP_LOGE(TAG, "WiFi did not connect within 30 s; restarting");
        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_restart();
    }
    uint32_t subnet_bcast = link.ip | ~link.netmask;
    const web_cfg_t web = {.get_dial_hz = get_freq_hz, .get_mode = get_mode_name};
    if (web_start(&web) != ESP_OK) {
        ESP_LOGE(TAG, "web page not available");
    }
    if (timesync_start() != ESP_OK) {
        ESP_LOGE(TAG, "SNTP did not start; FT8/FT4 will not decode");
    }

    const hl2_stream_cfg_t cfg = {
        .get_freq_hz = get_freq_hz,
        .get_lna_db = get_lna_db,
        .rate = HL2_RATE_48K,
        .on_streaming = on_streaming,
        .on_stats = on_stats,
        .on_iq = on_iq,
    };
    for (;;) {
        hl2_radio_t radio;
        err = hl2_discover(subnet_bcast, 1000, &radio);
        if (err != ESP_OK) {
            ui_set_link(UI_LINK_SEARCHING);
            ESP_LOGI(TAG, "no reply to discovery yet");
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }
        log_radio(&radio);
        if (radio.info.status == 0x03) {
            ui_set_link(UI_LINK_BUSY);
            ESP_LOGW(TAG, "radio is busy with another host; waiting");
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }
        err = hl2_stream_run(&radio, &cfg);
        ESP_LOGW(TAG, "stream ended (%s); rediscovering", esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

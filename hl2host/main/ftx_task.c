#include "ftx_task.h"

#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "ftx_rx.h"
#include "ftx_slot.h"
#include "sdkconfig.h"
#include "ssb_rx.h"
#include "timesync.h"
#include "ui.h"

static const char *TAG = "ftx";

#define RATE SSB_OUT_RATE
#define BUF_SECONDS 15
// Capture ends a second before the slot does, so the decodes are ready in
// time to answer in the next slot (FT8 signals end 13.1 s in, FT4 5.5 s).
#define CAPTURE_FT8_S 14.0
#define CAPTURE_FT4_S 6.5
#define BUDGET_FT8_MS 12500 // of a 15 s period
#define BUDGET_FT4_MS 6000  // of 7.5 s
// ft8_lib's FFT keeps two 2560-point arrays on the stack.
#define TASK_STACK 32768

static ftx_slot_t s_slot;
static ftx_rx_t *s_rx;
static TaskHandle_t s_task;
static bool s_ready;
static atomic_int s_req_mode = RADIO_SSB;
static radio_mode_t s_cur_mode = RADIO_SSB; // radio task only
// Written by the radio task at hand-over, read by the decode task after it
// is notified; the next hand-over cannot happen until the buffer is released.
static ftx_proto_t s_handed_proto;
static int s_handed_n;

static ftx_proto_t proto_of(radio_mode_t m) { return m == RADIO_FT4 ? FTX_FT4 : FTX_FT8; }

void ftx_set_mode(radio_mode_t mode) { atomic_store(&s_req_mode, mode); }

void ftx_feed(const float *audio, int n)
{
    if (!s_ready) {
        return;
    }
    radio_mode_t m = (radio_mode_t)atomic_load(&s_req_mode);
    if (m != s_cur_mode) {
        s_cur_mode = m;
        if (m != RADIO_SSB) {
            ftx_proto_t p = proto_of(m);
            ftx_slot_set_period(&s_slot, ftx_slot_seconds(p), p == FTX_FT4 ? CAPTURE_FT4_S : CAPTURE_FT8_S);
        }
    }
    if (s_cur_mode == RADIO_SSB || !timesync_ok()) {
        return;
    }
    struct timeval tv;
    gettimeofday(&tv, NULL);
    int64_t now_us = (int64_t)tv.tv_sec * 1000000 + tv.tv_usec;
    if (ftx_slot_push(&s_slot, audio, n, now_us)) {
        s_handed_proto = proto_of(s_cur_mode);
        s_handed_n = s_slot.capture_n;
        xTaskNotifyGive(s_task);
    }
}

// Between batches of candidates: let the idle task (and its watchdog) run.
static void decode_yield(void) { vTaskDelay(1); }

static int by_snr(const void *a, const void *b)
{
    float d = ((const ftx_decode_t *)b)->snr_db - ((const ftx_decode_t *)a)->snr_db;
    return (d > 0) - (d < 0);
}

static ftx_decode_t *s_dec; // FTX_MAX_DECODES, in PSRAM

static void decode_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        ftx_decode_t *dec = s_dec; // allocated after the task starts, before any slot
        int64_t slot;
        int b = ftx_slot_take(&s_slot, &slot);
        if (b < 0) {
            continue;
        }
        ftx_proto_t proto = s_handed_proto;
        int64_t t0 = esp_timer_get_time();
        ftx_stats_t st;
        // The next slot is handed over one slot period after this one: the
        // decode has to be done by then, with room to log and draw.
        ftx_rx_set_budget_ms(s_rx, proto == FTX_FT4 ? BUDGET_FT4_MS : BUDGET_FT8_MS);
        int n = ftx_rx_decode(s_rx, proto, s_slot.buf[b], s_handed_n, dec, FTX_MAX_DECODES, &st);
        ftx_slot_release(&s_slot);
        int ms = (int)((esp_timer_get_time() - t0) / 1000);

        // Slot start as UTC hhmmss, as WSJT-X shows it.
        int64_t start_us = slot * (int64_t)(ftx_slot_seconds(proto) * 1e6 + 0.5);
        time_t start = (time_t)(start_us / 1000000);
        struct tm tm;
        gmtime_r(&start, &tm);
        const char *name = proto == FTX_FT4 ? "FT4" : "FT8";
        ESP_LOGI(TAG,
                 "%s %02d%02d%02d: %d decodes from %d candidates (%d skipped) in %d passes%s, gain %+.0f dB, %d ms "
                 "(waterfall %d, search %d, noise %d, decode %d)  dropped %lu",
                 name, tm.tm_hour, tm.tm_min, tm.tm_sec, n, st.candidates, st.skipped, st.passes,
                 st.out_of_time ? " (out of time)" : "", st.gain_db, ms,
                 st.waterfall_ms,
                 st.search_ms, st.noise_ms, st.decode_ms, (unsigned long)s_slot.dropped);
        qsort(dec, (size_t)n, sizeof(dec[0]), by_snr);
        for (int i = 0; i < n; i++) {
            ESP_LOGI(TAG, "%02d%02d%02d %+4.0f %+4.1f %4.0f ~  %s", tm.tm_hour, tm.tm_min, tm.tm_sec, dec[i].snr_db,
                     dec[i].dt_s, dec[i].freq_hz, dec[i].text);
        }

        char status[32], l1[48] = "", l2[48] = "";
        snprintf(status, sizeof(status), "%02d:%02d:%02d  %d decoded", tm.tm_hour, tm.tm_min, tm.tm_sec, n);
        if (n > 0) {
            snprintf(l1, sizeof(l1), "%+d %s", (int)lroundf(dec[0].snr_db), dec[0].text);
        }
        if (n > 1) {
            snprintf(l2, sizeof(l2), "%+d %s", (int)lroundf(dec[1].snr_db), dec[1].text);
        }
        ui_set_ftx(status, l1, l2);
    }
}

esp_err_t ftx_start(void)
{
    // The task first: its stack wants one 32 KB block of internal RAM, and
    // the decoder's smaller buffers would otherwise split the large blocks.
    // It waits for a notification, so it is safe to start before the rest.
    BaseType_t ok = xTaskCreatePinnedToCore(decode_task, "ftx", TASK_STACK, NULL, 3, &s_task, 0);
    if (ok != pdPASS) {
        ok = xTaskCreatePinnedToCoreWithCaps(decode_task, "ftx", TASK_STACK, NULL, 3, &s_task, 0, MALLOC_CAP_SPIRAM);
        ESP_LOGW(TAG, "decode task stack in PSRAM (slower)");
    }
    if (ok != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    const size_t cap = (size_t)BUF_SECONDS * RATE;
    float *b0 = heap_caps_malloc(cap * sizeof(float), MALLOC_CAP_SPIRAM);
    float *b1 = heap_caps_malloc(cap * sizeof(float), MALLOC_CAP_SPIRAM);
    // ft8_lib allocates with malloc, which keeps blocks under
    // CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL in internal RAM: about 50 KB here,
    // which the WiFi driver needs. Send them to PSRAM for the duration.
    heap_caps_malloc_extmem_enable(0);
    s_rx = ftx_rx_create(RATE);
    s_dec = malloc(sizeof(ftx_decode_t) * FTX_MAX_DECODES);
    heap_caps_malloc_extmem_enable(CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL);
    if (!b0 || !b1 || !s_rx || !s_dec) {
        ESP_LOGE(TAG, "out of memory");
        return ESP_ERR_NO_MEM; // the task stays parked: nothing notifies it
    }
    ftx_rx_set_yield(s_rx, decode_yield);
    ftx_slot_init(&s_slot, b0, b1, (int)cap, RATE);
    s_ready = true;
    ESP_LOGI(TAG, "ready: internal RAM free %u (largest block %u), PSRAM free %u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    return ESP_OK;
}

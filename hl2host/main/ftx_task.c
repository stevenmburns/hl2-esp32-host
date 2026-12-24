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
#include "freertos/message_buffer.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "ftx_log.h"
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
// ft8_lib's FFT keeps two 2560-point arrays on the stack: both the capture
// task (first pass's waterfall) and the decode task (later passes') run it.
#define TASK_STACK 32768
// Audio goes from the radio task to the capture task in chunks of 16 ms,
// through a buffer of about 2 s.
#define CHUNK 128
#define MB_BYTES (64 * 1024)

typedef struct {
    int64_t now_us; // wall-clock time at which the last sample arrived
    float x[CHUNK];
} chunk_t;

// Capture task (core 1): cuts the audio into slots and builds each slot's
// first waterfall as it arrives, in the stream paired with its buffer.
// Decode task (core 0): decodes a slot once it is handed over.
static ftx_slot_t s_slot;
static ftx_stream_t *s_stream[2];  // one per slot buffer
static int64_t s_stream_slot[2];   // slot the stream holds, capture task only
static int s_fed[2];               // samples of the buffer fed to the stream
static ftx_rx_t *s_rx;
static TaskHandle_t s_capture, s_decode;
static MessageBufferHandle_t s_mb;
static bool s_ready;
static atomic_int s_req_mode = RADIO_SSB;
static radio_mode_t s_cur_mode = RADIO_SSB; // capture task only
// Written by the capture task at hand-over, read by the decode task after
// it is notified; the next hand-over cannot happen until the buffer is
// released.
static ftx_proto_t s_handed_proto;
static int64_t s_handed_at_us;
static uint32_t s_handed_dial_hz;
static uint32_t (*s_get_dial_hz)(void);

// The recent decodes, for the web page (ftx_json).
#define LOG_ENTRIES 1000
static ftx_log_t s_log;
static SemaphoreHandle_t s_log_lock;
// Radio task only.
static chunk_t s_stage;
static int s_stage_n;
static atomic_uint s_overflow; // chunks the capture task had no room for

static ftx_proto_t proto_of(radio_mode_t m) { return m == RADIO_FT4 ? FTX_FT4 : FTX_FT8; }

void ftx_set_mode(radio_mode_t mode) { atomic_store(&s_req_mode, mode); }

static int64_t wall_us(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000000 + tv.tv_usec;
}

void ftx_feed(const float *audio, int n)
{
    if (!s_ready) {
        return;
    }
    if (atomic_load(&s_req_mode) == RADIO_SSB || !timesync_ok()) {
        s_stage_n = 0;
        return;
    }
    const int64_t now = wall_us();
    while (n > 0) {
        int m = CHUNK - s_stage_n < n ? CHUNK - s_stage_n : n;
        memcpy(s_stage.x + s_stage_n, audio, sizeof(float) * (size_t)m);
        s_stage_n += m;
        audio += m;
        n -= m;
        if (s_stage_n == CHUNK) {
            s_stage.now_us = now;
            if (xMessageBufferSend(s_mb, &s_stage, sizeof(s_stage), 0) != sizeof(s_stage)) {
                atomic_fetch_add(&s_overflow, 1);
            }
            s_stage_n = 0;
        }
    }
}

static void feed_stream(int b, int upto)
{
    if (upto > s_fed[b]) {
        ftx_stream_feed(s_stream[b], s_slot.buf[b] + s_fed[b], upto - s_fed[b]);
        s_fed[b] = upto;
    }
}

static void capture_task(void *arg)
{
    (void)arg;
    static chunk_t c;
    for (;;) {
        size_t len = xMessageBufferReceive(s_mb, &c, sizeof(c), portMAX_DELAY);
        if (len != sizeof(c)) {
            continue;
        }
        radio_mode_t m = (radio_mode_t)atomic_load(&s_req_mode);
        if (m != s_cur_mode) {
            s_cur_mode = m;
            if (m != RADIO_SSB) {
                ftx_proto_t p = proto_of(m);
                ftx_slot_set_period(&s_slot, ftx_slot_seconds(p), p == FTX_FT4 ? CAPTURE_FT4_S : CAPTURE_FT8_S);
            }
            s_stream_slot[0] = s_stream_slot[1] = INT64_MIN;
        }
        if (s_cur_mode == RADIO_SSB) {
            continue;
        }
        const ftx_proto_t proto = proto_of(s_cur_mode);
        const int w0 = s_slot.w;
        const uint32_t captured = s_slot.captured;
        ftx_slot_push(&s_slot, c.x, CHUNK, c.now_us);
        if (s_slot.captured != captured) {
            // Buffer w0 was handed over (not dropped): its waterfall gets
            // the rest of the slot before the decode task is told.
            feed_stream(w0, s_slot.capture_n);
            s_handed_proto = proto;
            s_handed_at_us = wall_us();
            s_handed_dial_hz = s_get_dial_hz ? s_get_dial_hz() : 0;
            xTaskNotifyGive(s_decode);
        }
        if (!s_slot.idle) {
            const int w = s_slot.w; // never the buffer the decode task holds
            if (s_stream_slot[w] != s_slot.slot) {
                ftx_stream_begin(s_stream[w], proto);
                s_stream_slot[w] = s_slot.slot;
                s_fed[w] = 0;
            }
            feed_stream(w, s_slot.pos);
        }
    }
}

// Between batches of candidates: let the idle task (and its watchdog) run.
static void decode_yield(void) { vTaskDelay(1); }

static ftx_decode_t *s_dec; // FTX_MAX_DECODES, in PSRAM

typedef struct {
    struct tm tm;      // slot start, UTC
    int64_t start_us;  // slot start, wall clock
    int first_ms;      // pass 1's decodes shown, ms after the slot start
    ftx_proto_t proto;
    uint32_t dial_hz;
} slot_ctx_t;

static void show(const slot_ctx_t *sc, const ftx_decode_t *out, int n)
{
    // The two strongest so far.
    int a = -1, b = -1;
    for (int i = 0; i < n; i++) {
        if (a < 0 || out[i].snr_db > out[a].snr_db) {
            b = a;
            a = i;
        } else if (b < 0 || out[i].snr_db > out[b].snr_db) {
            b = i;
        }
    }
    char status[32], l1[48] = "", l2[48] = "";
    snprintf(status, sizeof(status), "%02d:%02d:%02d  %d decoded", sc->tm.tm_hour, sc->tm.tm_min, sc->tm.tm_sec, n);
    if (a >= 0) {
        snprintf(l1, sizeof(l1), "%+d %s", (int)lroundf(out[a].snr_db), out[a].text);
    }
    if (b >= 0) {
        snprintf(l2, sizeof(l2), "%+d %s", (int)lroundf(out[b].snr_db), out[b].text);
    }
    ui_set_ftx(status, l1, l2);
}

// Each pass's new decodes, logged and shown as soon as the pass ends.
static void on_pass(void *ctx, int pass, const ftx_decode_t *out, int first_new, int n_out)
{
    slot_ctx_t *sc = ctx;
    const struct tm *tm = &sc->tm;
    int at_ms = (int)((wall_us() - sc->start_us) / 1000);
    if (pass == 1) {
        sc->first_ms = at_ms;
    }
    ESP_LOGI(TAG, "pass %d: %d new, %d in all, %.1f s into the slot", pass, n_out - first_new, n_out, at_ms / 1000.0);
    for (int i = first_new; i < n_out; i++) {
        ESP_LOGI(TAG, "%02d%02d%02d %+4.0f %+4.1f %4.0f ~  %s", tm->tm_hour, tm->tm_min, tm->tm_sec, out[i].snr_db,
                 out[i].dt_s, out[i].freq_hz, out[i].text);
    }
    if (n_out > first_new || pass == 1) {
        show(sc, out, n_out);
    }
    if (n_out > first_new) {
        xSemaphoreTake(s_log_lock, portMAX_DELAY);
        for (int i = first_new; i < n_out; i++) {
            ftx_log_add(&s_log, sc->start_us / 1000000, sc->proto, sc->dial_hz, &out[i]);
        }
        xSemaphoreGive(s_log_lock);
    }
}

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
        const ftx_proto_t proto = s_handed_proto;
        const int handover_lag_ms = (int)((wall_us() - s_handed_at_us) / 1000);
        slot_ctx_t sc = {.proto = proto, .dial_hz = s_handed_dial_hz};
        sc.start_us = slot * (int64_t)(ftx_slot_seconds(proto) * 1e6 + 0.5);
        time_t start = (time_t)(sc.start_us / 1000000);
        gmtime_r(&start, &sc.tm);

        int64_t t0 = esp_timer_get_time();
        ftx_stats_t st;
        // The next slot is handed over one slot period after this one: the
        // decode has to be done by then, with room to log and draw.
        ftx_rx_set_budget_ms(s_rx, proto == FTX_FT4 ? BUDGET_FT4_MS : BUDGET_FT8_MS);
        int n = ftx_rx_decode_stream(s_rx, s_stream[b], dec, FTX_MAX_DECODES, &st, on_pass, &sc);
        ftx_slot_release(&s_slot);
        int ms = (int)((esp_timer_get_time() - t0) / 1000);

        ESP_LOGI(TAG,
                 "%s %02d%02d%02d: %d decodes from %d candidates (%d skipped) in %d passes%s, gain %+.0f dB, %d ms "
                 "(waterfall %d, search %d, noise %d, decode %d; first waterfall %d during capture)  first shown %.1f s "
                 "into the slot, all %.1f s  dropped %lu  late %d ms  overflow %u",
                 proto == FTX_FT4 ? "FT4" : "FT8", sc.tm.tm_hour, sc.tm.tm_min, sc.tm.tm_sec, n, st.candidates,
                 st.skipped, st.passes, st.out_of_time ? " (out of time)" : "", st.gain_db, ms, st.waterfall_ms,
                 st.search_ms, st.noise_ms, st.decode_ms, st.stream_ms, sc.first_ms / 1000.0,
                 (wall_us() - sc.start_us) / 1e6, (unsigned long)s_slot.dropped, handover_lag_ms,
                 (unsigned)atomic_load(&s_overflow));
    }
}

// A task with a 32 KB stack: in internal RAM if there is a block for it.
static BaseType_t start_task(TaskFunction_t fn, const char *name, UBaseType_t prio, TaskHandle_t *h, int core)
{
    BaseType_t ok = xTaskCreatePinnedToCore(fn, name, TASK_STACK, NULL, prio, h, core);
    if (ok != pdPASS) {
        ok = xTaskCreatePinnedToCoreWithCaps(fn, name, TASK_STACK, NULL, prio, h, core, MALLOC_CAP_SPIRAM);
        ESP_LOGW(TAG, "%s task stack in PSRAM (slower)", name);
    }
    return ok;
}

int ftx_json(uint32_t since, char *buf, int cap)
{
    if (!s_log_lock) {
        return -1;
    }
    xSemaphoreTake(s_log_lock, portMAX_DELAY);
    int n = ftx_log_json(&s_log, since, buf, cap);
    xSemaphoreGive(s_log_lock);
    return n;
}

esp_err_t ftx_start(uint32_t (*get_dial_hz)(void))
{
    s_get_dial_hz = get_dial_hz;
    // The tasks first: each stack wants one 32 KB block of internal RAM,
    // and the decoder's smaller buffers would otherwise split the large
    // blocks. They wait for audio or a notification, so it is safe to start
    // them before the rest. Decoding on core 0 (with the WiFi driver) at low
    // priority; capture on core 1 below the radio and audio tasks.
    s_mb = xMessageBufferCreateWithCaps(MB_BYTES, MALLOC_CAP_SPIRAM);
    if (!s_mb || start_task(decode_task, "ftx", 3, &s_decode, 0) != pdPASS ||
        start_task(capture_task, "ftx_cap", 4, &s_capture, 1) != pdPASS) {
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
    s_stream[0] = ftx_stream_create(RATE);
    s_stream[1] = ftx_stream_create(RATE);
    s_dec = malloc(sizeof(ftx_decode_t) * FTX_MAX_DECODES);
    heap_caps_malloc_extmem_enable(CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL);
    ftx_log_entry_t *log_store = heap_caps_malloc(sizeof(ftx_log_entry_t) * LOG_ENTRIES, MALLOC_CAP_SPIRAM);
    s_log_lock = xSemaphoreCreateMutex();
    if (!b0 || !b1 || !s_rx || !s_stream[0] || !s_stream[1] || !s_dec || !log_store || !s_log_lock) {
        ESP_LOGE(TAG, "out of memory");
        return ESP_ERR_NO_MEM; // the tasks stay parked: nothing feeds them
    }
    ftx_log_init(&s_log, log_store, LOG_ENTRIES);
    s_stream_slot[0] = s_stream_slot[1] = INT64_MIN;
    ftx_rx_set_yield(s_rx, decode_yield);
    ftx_slot_init(&s_slot, b0, b1, (int)cap, RATE);
    s_ready = true;
    ESP_LOGI(TAG, "ready: internal RAM free %u (largest block %u), PSRAM free %u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    return ESP_OK;
}

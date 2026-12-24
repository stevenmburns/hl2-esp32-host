// Boot-time benchmark of the fine demodulator, OSD and a priori decoding
// on the board (CONFIG_HL2_FTX_BOARD_BENCH): synthetic FT8 audio, timed
// per call and per stage, logged on the console. Not in normal builds.
#include "ftx_board_bench.h"

#include "sdkconfig.h"

#if CONFIG_HL2_FTX_BOARD_BENCH

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "ftx_demod.h"
#include "ftx_osd.h"
#include "ftx_rx.h"
#include "ftx_synth.h"

static const char *TAG = "bench";

#define RATE 8000
#define N_SAMPLES (14 * RATE)

typedef struct {
    synth_msg_t m;
    const char *kind;
} sig_t;

// Strong ones decode by belief propagation; weak ones fail it and go to
// OSD; "none" is a position with nothing there (the common failure).
static const sig_t s_sigs[] = {
    {{FTX_FT8, "CQ K1ABC FN42", 600.0, 0.1, -8.0}, "strong"},
    {{FTX_FT8, "K1ABC W9XYZ EN37", 900.0, -0.2, -10.0}, "strong"},
    {{FTX_FT8, "W9XYZ K1ABC -15", 1300.0, 0.3, -12.0}, "strong"},
    {{FTX_FT8, "CQ N7QQ DM43", 1700.0, 0.0, -22.0}, "weak"},
    {{FTX_FT8, "VE3AB K2XY -11", 2100.0, 0.2, -22.0}, "weak"},
    {{FTX_FT8, "K2XY VE3AB R-09", 2500.0, -0.1, -23.0}, "weak"},
};
#define N_SIGS (int)(sizeof(s_sigs) / sizeof(s_sigs[0]))
static const float s_empty_hz[] = {450.0f, 1100.0f, 1500.0f, 1900.0f, 2300.0f, 2700.0f};
#define N_EMPTY (int)(sizeof(s_empty_hz) / sizeof(s_empty_hz[0]))

static void prof_log(const char *what, int calls)
{
    const ftx_demod_prof_t *p = &ftx_demod_prof;
    ESP_LOGI(TAG, "%s, per call (%d calls), ms: baseband %.1f search %.1f llr %.1f bp %.1f osd %.1f", what, calls,
             p->baseband_us / 1e3 / calls, p->search_us / 1e3 / calls, p->llr_us / 1e3 / calls,
             p->bp_us / 1e3 / calls, p->osd_us / 1e3 / calls);
}

static void bench_task(void *arg)
{
    TaskHandle_t waiter = arg;
    float *audio = heap_caps_malloc(sizeof(float) * N_SAMPLES, MALLOC_CAP_SPIRAM);
    ftx_demod_t *d = ftx_demod_create(RATE, FT8_SLOT_TIME);
    if (!audio || !d) {
        ESP_LOGE(TAG, "out of memory");
        xTaskNotifyGive(waiter);
        vTaskDelete(NULL);
    }
    ESP_LOGI(TAG, "synthesising a slot (slow, not timed)");
    synth_rng_t r = {.s = 1};
    const double noise_pow = 1e-3, sd = sqrt(noise_pow);
    for (int i = 0; i < N_SAMPLES; i++) {
        audio[i] = (float)(sd * synth_gauss(&r));
    }
    for (int k = 0; k < N_SIGS; k++) {
        synth_add_audio(audio, N_SAMPLES, RATE, &s_sigs[k].m, noise_pow);
    }
#ifdef CONFIG_HL2_FTX_DEMOD_DOUBLE
    ESP_LOGI(TAG, "accumulators: double");
#else
    ESP_LOGI(TAG, "accumulators: float");
#endif

    int64_t t = esp_timer_get_time();
    ftx_demod_load(d, audio, N_SAMPLES);
    ESP_LOGI(TAG, "load (FFT of the slot, %d points): %.1f ms", 131072, (esp_timer_get_time() - t) / 1e3);

    ftx_message_t msg;
    float f0, t0;
    int err;
    // Candidates are off the signal by up to half a bin and half a step.
    const float df = 1.3f, dt = 0.03f;
    for (int run = 0; run < 3; run++) {
        // Full search with BP, then coarse-to-fine with BP and with OSD.
        const int osd = run == 2;
        ftx_demod_set_search(run == 0);
        ftx_demod_set_osd(osd ? 2 : 0, 20, 1.0f);
        const char *mode = run == 0 ? "full search, BP" : osd ? "BP + OSD" : "BP only";
        for (int pass = 0; pass < 3; pass++) {
            memset(&ftx_demod_prof, 0, sizeof(ftx_demod_prof));
            int calls = 0, ok = 0;
            t = esp_timer_get_time();
            const char *what = pass == 0 ? "strong" : pass == 1 ? "weak" : "none";
            if (pass < 2) {
                for (int k = 0; k < N_SIGS; k++) {
                    if (strcmp(s_sigs[k].kind, what) != 0) {
                        continue;
                    }
                    ok += ftx_demod_decode(d, FTX_FT8, (float)s_sigs[k].m.freq_hz + df,
                                           (float)(0.5 + s_sigs[k].m.dt_s) + dt, 25, &msg, &f0, &t0, &err);
                    calls++;
                }
            } else {
                for (int k = 0; k < N_EMPTY; k++) {
                    ok += ftx_demod_decode(d, FTX_FT8, s_empty_hz[k], 0.6f, 25, &msg, &f0, &t0, &err);
                    calls++;
                }
            }
            double ms = (esp_timer_get_time() - t) / 1e3 / calls;
            char label[64];
            snprintf(label, sizeof(label), "%s, %s: %d/%d decoded, %.1f ms a call", mode, what, ok, calls, ms);
            prof_log(label, calls);
        }
    }

    // A priori: three hypotheses at an empty position (all fail: the
    // worst case, each a BP + OSD).
    ftx_demod_set_osd(2, 20, 1.0f);
    ftx_ap_t ap[3];
    memset(ap, 0, sizeof(ap));
    for (int h = 0; h < 3; h++) {
        for (int i = 0; i < 58; i++) {
            ap[h].mask[i / 8] |= (uint8_t)(0x80 >> (i % 8));
        }
        ap[h].bits[h] = 0x5a;
    }
    memset(&ftx_demod_prof, 0, sizeof(ftx_demod_prof));
    t = esp_timer_get_time();
    int used;
    for (int k = 0; k < N_EMPTY; k++) {
        ftx_demod_decode_ap(d, FTX_FT8, s_empty_hz[k], 0.6f, 25, ap, 3, &msg, &f0, &t0, &err, &used);
    }
    char label[64];
    snprintf(label, sizeof(label), "a priori, 3 hypotheses, none: %.1f ms a call",
             (esp_timer_get_time() - t) / 1e3 / N_EMPTY);
    prof_log(label, N_EMPTY);

    // OSD alone, on random likelihoods.
    float llr[174];
    uint8_t plain[174];
    for (int i = 0; i < 174; i++) {
        llr[i] = (float)(3.0 * synth_gauss(&r));
    }
    t = esp_timer_get_time();
    for (int k = 0; k < 10; k++) {
        ftx_osd_decode(llr, 2, 20, plain);
    }
    ESP_LOGI(TAG, "OSD order 2 (20 pairs) alone: %.1f ms", (esp_timer_get_time() - t) / 1e3 / 10);
    ESP_LOGI(TAG, "done");
    ftx_demod_free(d);
    heap_caps_free(audio);
    xTaskNotifyGive(waiter);
    vTaskDelete(NULL);
}

void ftx_board_bench_run(void)
{
    // On core 1, where the decode would run, with nothing else started yet.
    xTaskCreatePinnedToCore(bench_task, "bench", 16384, xTaskGetCurrentTaskHandle(), 5, NULL, 1);
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
}

#else

void ftx_board_bench_run(void) {}

#endif

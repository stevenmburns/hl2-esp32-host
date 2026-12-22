// HL2 host: join WiFi, find the Hermes-Lite 2 by discovery, stream RX I/Q.

#include <inttypes.h>

#include "encoder.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hl2_discovery.h"
#include "hl2_stream.h"
#include "lwip/inet.h"
#include "nvs_flash.h"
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

// VFO: written by the encoder task (core 0), read by the radio task (core 1).
static portMUX_TYPE s_tune_mux = portMUX_INITIALIZER_UNLOCKED;
static tuning_t s_tune;

static uint32_t get_freq_hz(void)
{
    taskENTER_CRITICAL(&s_tune_mux);
    uint32_t hz = s_tune.freq_hz;
    taskEXIT_CRITICAL(&s_tune_mux);
    return hz;
}

static void on_turn(int32_t detents)
{
    taskENTER_CRITICAL(&s_tune_mux);
    bool changed = tuning_turn(&s_tune, detents);
    uint32_t hz = s_tune.freq_hz;
    taskEXIT_CRITICAL(&s_tune_mux);
    if (changed) {
        ui_set_freq(hz);
    }
}

static void on_click(void)
{
    taskENTER_CRITICAL(&s_tune_mux);
    tuning_next_step(&s_tune);
    uint32_t step = tuning_step_hz(&s_tune);
    taskEXIT_CRITICAL(&s_tune_mux);
    ui_set_step(step);
    ESP_LOGI(TAG, "tuning step %lu Hz", (unsigned long)step);
}

static void on_streaming(void)
{
    ui_set_link(UI_LINK_STREAMING);
}

static void on_stats(const hl2_stream_stats_t *s)
{
    ui_set_stream(s->pkt_per_s, s->lost, s->dbfs);
}

void app_main(void)
{
    // The display is optional: the radio keeps working without it.
    if (ui_init() != ESP_OK) {
        ESP_LOGE(TAG, "display init failed; continuing without it");
    }
    tuning_init(&s_tune, DEFAULT_FREQ_HZ, 1);
    ui_set_freq(s_tune.freq_hz);
    ui_set_step(tuning_step_hz(&s_tune));
    const encoder_cb_t enc = {.on_turn = on_turn, .on_click = on_click};
    if (encoder_start(&enc) != ESP_OK) {
        ESP_LOGE(TAG, "encoder init failed; tuning is fixed");
    }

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

    const hl2_stream_cfg_t cfg = {
        .get_freq_hz = get_freq_hz,
        .rate = HL2_RATE_48K,
        .on_streaming = on_streaming,
        .on_stats = on_stats,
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

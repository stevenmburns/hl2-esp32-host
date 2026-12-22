// HL2 host, step 1: join WiFi and find the Hermes-Lite 2 by HPSDR discovery.

#include <inttypes.h>

#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hl2_discovery.h"
#include "lwip/inet.h"
#include "nvs_flash.h"
#include "wifi.h"

static const char *TAG = "hl2host";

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

void app_main(void)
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

    // Keep looking, and keep reporting once found, so the log shows the HL2
    // appearing, going busy or disappearing.
    bool found = false;
    for (;;) {
        hl2_radio_t radio;
        err = hl2_discover(subnet_bcast, 1000, &radio);
        if (err == ESP_OK) {
            log_radio(&radio);
            found = true;
        } else if (found) {
            ESP_LOGW(TAG, "HL2 stopped answering discovery");
            found = false;
        } else {
            ESP_LOGI(TAG, "no reply to discovery yet");
        }
        vTaskDelay(pdMS_TO_TICKS(found ? 5000 : 2000));
    }
}

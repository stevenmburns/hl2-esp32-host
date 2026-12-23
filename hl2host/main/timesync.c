#include "timesync.h"

#include <stdatomic.h>
#include <sys/time.h>

#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "sdkconfig.h"

static const char *TAG = "time";
static atomic_bool s_ok;

static void on_sync(struct timeval *tv)
{
    bool first = !atomic_exchange(&s_ok, true);
    if (first) {
        ESP_LOGI(TAG, "clock set from %s: %lld", CONFIG_HL2_NTP_SERVER, (long long)tv->tv_sec);
    }
}

esp_err_t timesync_start(void)
{
    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG(CONFIG_HL2_NTP_SERVER);
    cfg.sync_cb = on_sync;
    return esp_netif_sntp_init(&cfg);
}

bool timesync_ok(void) { return atomic_load(&s_ok); }

#include "web.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "mdns.h"

#include "ftx_task.h"

static const char *TAG = "web";

#define HOSTNAME "hl2host"
#define JSON_CAP (24 * 1024) // ~150 decodes a response; the page asks again for more

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");

static web_cfg_t s_cfg;

static esp_err_t page_get(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    // EMBED_TXTFILES adds a terminating NUL, not part of the page.
    return httpd_resp_send(req, index_html_start, index_html_end - index_html_start - 1);
}

static esp_err_t decodes_get(httpd_req_t *req)
{
    uint32_t since = 0;
    char query[64], val[16];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
        httpd_query_key_value(query, "since", val, sizeof(val)) == ESP_OK) {
        since = (uint32_t)strtoul(val, NULL, 10);
    }
    char *buf = heap_caps_malloc(JSON_CAP, MALLOC_CAP_SPIRAM);
    if (!buf) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
    }
    // {"mode":"FT8","dial":14074000,"log":{...}}
    int n = snprintf(buf, JSON_CAP, "{\"mode\":\"%s\",\"dial\":%lu,\"log\":", s_cfg.get_mode(),
                     (unsigned long)s_cfg.get_dial_hz());
    int m = ftx_json(since, buf + n, JSON_CAP - n - 2);
    if (m < 0) {
        m = snprintf(buf + n, (size_t)(JSON_CAP - n), "null");
    }
    n += m;
    buf[n++] = '}';
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_send(req, buf, n);
    heap_caps_free(buf);
    return err;
}

esp_err_t web_start(const web_cfg_t *cfg)
{
    s_cfg = *cfg;
    httpd_handle_t server = NULL;
    httpd_config_t hc = HTTPD_DEFAULT_CONFIG();
    hc.core_id = 0; // with the network stack, away from the radio
    hc.max_open_sockets = 4;
    hc.lru_purge_enable = true;
    esp_err_t err = httpd_start(&server, &hc);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HTTP server did not start: %s", esp_err_to_name(err));
        return err;
    }
    const httpd_uri_t page = {.uri = "/", .method = HTTP_GET, .handler = page_get};
    const httpd_uri_t api = {.uri = "/api/decodes", .method = HTTP_GET, .handler = decodes_get};
    httpd_register_uri_handler(server, &page);
    httpd_register_uri_handler(server, &api);

    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(HOSTNAME);
        mdns_instance_name_set("HL2 host");
        mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
        ESP_LOGI(TAG, "decodes at http://" HOSTNAME ".local/");
    } else {
        ESP_LOGW(TAG, "mDNS did not start: use the board's address");
    }
    return ESP_OK;
}

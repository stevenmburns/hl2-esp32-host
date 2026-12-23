#pragma once

#include <stdint.h>

#include "esp_err.h"

typedef struct {
    uint32_t ip;      // network byte order
    uint32_t netmask; // network byte order
} wifi_link_t;

// Connect as a station using the credentials in wifi_secrets.h and block until
// an IP address is assigned or timeout_ms passes. Power saving is disabled to
// keep UDP latency low.
esp_err_t wifi_connect(int timeout_ms, wifi_link_t *link);

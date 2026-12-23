#pragma once

#include <stdint.h>

#include "esp_err.h"
#include "hl2_proto.h"

typedef struct {
    hl2_info_t info;
    uint32_t ip; // IPv4 address, network byte order
} hl2_radio_t;

// Broadcast a discovery request (limited and subnet-directed) and wait up to
// timeout_ms for the first reply. Returns ESP_ERR_TIMEOUT if nothing answered.
// subnet_bcast is the directed broadcast address in network byte order, or 0
// to skip it.
esp_err_t hl2_discover(uint32_t subnet_bcast, int timeout_ms, hl2_radio_t *out);

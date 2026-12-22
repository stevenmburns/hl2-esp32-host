// HPSDR Protocol 1 packet helpers for the Hermes-Lite 2.
//
// Pure functions with no ESP-IDF dependencies, so they can be unit-tested
// on the host (see ../test). Byte layout follows the openHPSDR Protocol 1
// document and the HL2 discovery extensions.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HL2_UDP_PORT 1024
#define HL2_DISCOVERY_REQUEST_LEN 63
#define HL2_DISCOVERY_REPLY_MIN_LEN 22 // enough for every field we decode

#define HL2_BOARD_HERMES_LITE 0x06

typedef struct {
    uint8_t status;     // 0x02 idle, 0x03 already streaming to a host
    uint8_t mac[6];
    uint8_t gw_major;   // gateware version, e.g. 73
    uint8_t gw_minor;   // byte 21
    uint8_t board_id;   // 0x06 = Hermes-Lite
    uint8_t board_rev;  // low 6 bits of byte 20
    uint8_t n_rx;       // receivers available (byte 19)
} hl2_info_t;

// Write the 63-byte discovery request into buf. Returns its length, or 0 if
// cap is too small.
size_t hl2_build_discovery_request(uint8_t *buf, size_t cap);

// Decode a discovery reply. Returns false (and leaves *out alone) if buf is
// not a discovery reply.
bool hl2_parse_discovery_reply(const uint8_t *buf, size_t len, hl2_info_t *out);

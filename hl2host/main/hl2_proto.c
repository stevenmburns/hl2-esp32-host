#include "hl2_proto.h"

#include <string.h>

size_t hl2_build_discovery_request(uint8_t *buf, size_t cap)
{
    if (cap < HL2_DISCOVERY_REQUEST_LEN) {
        return 0;
    }
    memset(buf, 0, HL2_DISCOVERY_REQUEST_LEN);
    buf[0] = 0xEF;
    buf[1] = 0xFE;
    buf[2] = 0x02;
    return HL2_DISCOVERY_REQUEST_LEN;
}

bool hl2_parse_discovery_reply(const uint8_t *buf, size_t len, hl2_info_t *out)
{
    if (len < HL2_DISCOVERY_REPLY_MIN_LEN || buf[0] != 0xEF || buf[1] != 0xFE) {
        return false;
    }
    // 0x02/0x03 are discovery replies; anything else (e.g. 0x01 data frames,
    // 0x04 flash "send more") is not.
    if (buf[2] != 0x02 && buf[2] != 0x03) {
        return false;
    }
    out->status = buf[2];
    memcpy(out->mac, &buf[3], 6);
    out->gw_major = buf[9];
    out->board_id = buf[10];
    out->n_rx = buf[19];
    out->board_rev = buf[20] & 0x3F;
    out->gw_minor = buf[21];
    return true;
}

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

size_t hl2_build_start(uint8_t *buf, size_t cap, bool run)
{
    if (cap < HL2_START_PACKET_LEN) {
        return 0;
    }
    memset(buf, 0, HL2_START_PACKET_LEN);
    buf[0] = 0xEF;
    buf[1] = 0xFE;
    buf[2] = 0x04;
    buf[3] = run ? 0x01 : 0x00;
    return HL2_START_PACKET_LEN;
}

uint32_t hl2_cc_config(hl2_rate_t rate, int n_rx, bool duplex)
{
    if (n_rx < 1) {
        n_rx = 1;
    } else if (n_rx > HL2_MAX_RX) {
        n_rx = HL2_MAX_RX;
    }
    return ((uint32_t)(rate & 0x3) << 24) | ((uint32_t)(n_rx - 1) << 3) | (duplex ? 1u << 2 : 0);
}

uint32_t hl2_cc_lna(int gain_db)
{
    gain_db = gain_db < HL2_LNA_MIN_DB ? HL2_LNA_MIN_DB : gain_db > HL2_LNA_MAX_DB ? HL2_LNA_MAX_DB : gain_db;
    return 0x40u | (uint32_t)(gain_db - HL2_LNA_MIN_DB);
}

void hl2_cc_encode(uint8_t out[5], hl2_cc_t cc, bool mox)
{
    out[0] = (uint8_t)(((cc.addr & 0x3F) << 1) | (mox ? 1 : 0));
    out[1] = (uint8_t)(cc.data >> 24);
    out[2] = (uint8_t)(cc.data >> 16);
    out[3] = (uint8_t)(cc.data >> 8);
    out[4] = (uint8_t)cc.data;
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

size_t hl2_build_ep2(uint8_t *buf, size_t cap, uint32_t seq, const hl2_cc_t cc[2], bool mox,
                     const int16_t *iq)
{
    if (cap < HL2_DATA_PACKET_LEN) {
        return 0;
    }
    buf[0] = 0xEF;
    buf[1] = 0xFE;
    buf[2] = 0x01;
    buf[3] = 0x02;
    put_be32(&buf[4], seq);
    for (int f = 0; f < 2; f++) {
        uint8_t *fr = &buf[8 + f * HL2_FRAME_LEN];
        fr[0] = fr[1] = fr[2] = 0x7F;
        hl2_cc_encode(&fr[3], cc[f], mox);
        uint8_t *s = &fr[8];
        for (int i = 0; i < HL2_EP2_SAMPLES / 2; i++, s += 8) {
            int16_t vi = 0, vq = 0;
            if (iq) {
                int k = f * (HL2_EP2_SAMPLES / 2) + i;
                vi = iq[2 * k];
                vq = iq[2 * k + 1];
            }
            s[0] = s[1] = s[2] = s[3] = 0; // L/R audio: unused by the HL2
            s[4] = (uint8_t)((uint16_t)vi >> 8);
            s[5] = (uint8_t)vi;
            s[6] = (uint8_t)((uint16_t)vq >> 8);
            s[7] = (uint8_t)vq;
        }
    }
    return HL2_DATA_PACKET_LEN;
}

int hl2_ep6_samples_per_frame(int n_rx)
{
    if (n_rx < 1 || n_rx > HL2_MAX_RX) {
        return 0;
    }
    return HL2_FRAME_PAYLOAD / (6 * n_rx + 2);
}

static int32_t get_s24(const uint8_t *p)
{
    uint32_t u = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
    return (int32_t)(u ^ 0x800000u) - 0x800000; // sign-extend 24 bits
}

bool hl2_parse_ep6(const uint8_t *buf, size_t len, int n_rx, hl2_ep6_t *hdr, int32_t *iq,
                   size_t iq_cap)
{
    int spf = hl2_ep6_samples_per_frame(n_rx);
    if (spf == 0 || len < HL2_DATA_PACKET_LEN || buf[0] != 0xEF || buf[1] != 0xFE || buf[2] != 0x01 ||
        buf[3] != 0x06) {
        return false;
    }
    if ((size_t)(2 * spf * n_rx * 2) > iq_cap) {
        return false;
    }
    for (int f = 0; f < 2; f++) {
        const uint8_t *fr = &buf[8 + f * HL2_FRAME_LEN];
        if (fr[0] != 0x7F || fr[1] != 0x7F || fr[2] != 0x7F) {
            return false;
        }
    }
    hdr->seq = ((uint32_t)buf[4] << 24) | ((uint32_t)buf[5] << 16) | ((uint32_t)buf[6] << 8) | buf[7];
    hdr->n_samples = 2 * spf;
    int32_t *out = iq;
    for (int f = 0; f < 2; f++) {
        const uint8_t *fr = &buf[8 + f * HL2_FRAME_LEN];
        memcpy(hdr->cc[f], &fr[3], 5);
        const uint8_t *p = &fr[8];
        for (int s = 0; s < spf; s++) {
            for (int r = 0; r < n_rx; r++, p += 6) {
                *out++ = get_s24(p);
                *out++ = get_s24(p + 3);
            }
            p += 2; // mic sample: unused
        }
    }
    return true;
}

void hl2_seq_update(hl2_seq_t *s, uint32_t seq)
{
    s->packets++;
    if (s->started) {
        uint32_t gap = (seq - s->next) & (HL2_SEQ_MODULUS - 1); // 20-bit wrap is gap 0
        if (gap != 0 && gap < HL2_SEQ_MODULUS / 2) {
            s->lost += gap;
        } else if (gap != 0 && HL2_SEQ_MODULUS - gap <= HL2_SEQ_REORDER_WINDOW) {
            // Behind by a little: a packet we already counted as lost has
            // turned up late. Keep expecting the same next packet.
            s->late++;
            if (s->lost > 0) {
                s->lost--;
            }
            return;
        } else if (gap != 0) {
            s->resets++; // far behind: radio restarted streaming
        }
    }
    s->started = true;
    s->next = (seq + 1) & (HL2_SEQ_MODULUS - 1);
}

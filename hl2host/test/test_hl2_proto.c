// Host-side unit tests for hl2_proto.c:  make -C hl2host/test
#include <stdio.h>
#include <string.h>

#include "../main/hl2_proto.h"

static int failures;
#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
            failures++;                                                \
        }                                                              \
    } while (0)

// A 60-byte reply laid out per the HL2 discovery format.
static void make_reply(uint8_t *r, uint8_t status)
{
    memset(r, 0, 60);
    r[0] = 0xEF;
    r[1] = 0xFE;
    r[2] = status;
    const uint8_t mac[6] = {0x00, 0x1c, 0xc0, 0xa2, 0x13, 0xdd};
    memcpy(&r[3], mac, 6);
    r[9] = 73;          // gateware major
    r[10] = 0x06;       // Hermes-Lite
    r[19] = 4;          // receivers
    r[20] = 0x40 | 5;   // {01, BOARD=5}
    r[21] = 2;          // gateware minor
}

// Same pattern as golden_samples() in tools/fake_hl2.py, written separately.
static void golden_expect(int n_rx, int packet, int k, int r, int32_t *i, int32_t *q)
{
    int spp = 2 * hl2_ep6_samples_per_frame(n_rx);
    int64_t n = (int64_t)packet * spp + k;
    int32_t vi = (int32_t)((n * 1103 + r * 7919) % (1 << 24)) - (1 << 23);
    int32_t vq;
    if (r % 2 == 0) {
        vq = -vi - 1;
    } else {
        vq = vi >= 0 ? vi / 8 : -((-vi + 7) / 8); // floor(vi / 8), as Python's >> 3
    }
    if (r == 0 && k == 0) {
        vi = (1 << 23) - 1;
        vq = -(1 << 23);
    } else if (r == 0 && k == 1) {
        vi = -1;
        vq = 0;
    }
    *i = vi;
    *q = vq;
}

static void test_golden(const char *path)
{
    FILE *f = fopen(path, "rb");
    CHECK(f != NULL);
    if (!f) {
        return;
    }
    static uint8_t pkt[3][HL2_DATA_PACKET_LEN];
    size_t got = fread(pkt, 1, sizeof(pkt), f);
    fclose(f);
    CHECK(got == sizeof(pkt));

    const int n_rx_of[3] = {1, 2, 4};
    const uint32_t seq_of[3] = {5, 0xFFFFF, 7};
    static int32_t iq[2 * 2 * 63 * HL2_MAX_RX];
    int mismatches = 0;
    for (int p = 0; p < 3; p++) {
        int n_rx = n_rx_of[p];
        hl2_ep6_t h;
        CHECK(hl2_parse_ep6(pkt[p], sizeof(pkt[p]), n_rx, &h, iq, sizeof(iq) / sizeof(iq[0])));
        CHECK(h.seq == seq_of[p]);
        CHECK(h.n_samples == 2 * hl2_ep6_samples_per_frame(n_rx));
        CHECK(h.cc[0][0] == 0x01 && h.cc[0][1] == 0x1E && h.cc[0][3] == 0x7F && h.cc[0][4] == 73);
        CHECK(h.cc[1][0] == 0x08);
        for (int k = 0; k < h.n_samples; k++) {
            for (int r = 0; r < n_rx; r++) {
                int32_t ei, eq;
                golden_expect(n_rx, p, k, r, &ei, &eq);
                if (iq[(k * n_rx + r) * 2] != ei || iq[(k * n_rx + r) * 2 + 1] != eq) {
                    if (mismatches++ < 5) {
                        printf("golden pkt %d sample %d rx %d: got (%ld,%ld) want (%ld,%ld)\n", p, k, r,
                               (long)iq[(k * n_rx + r) * 2], (long)iq[(k * n_rx + r) * 2 + 1], (long)ei,
                               (long)eq);
                    }
                }
            }
        }
    }
    CHECK(mismatches == 0);

    // Wrong receiver count must not read past the payload; a too-small output
    // buffer and corrupted sync must be rejected.
    hl2_ep6_t h;
    CHECK(!hl2_parse_ep6(pkt[0], sizeof(pkt[0]), 1, &h, iq, 2 * 2 * 63 - 1));
    CHECK(!hl2_parse_ep6(pkt[0], sizeof(pkt[0]), 0, &h, iq, sizeof(iq) / sizeof(iq[0])));
    CHECK(!hl2_parse_ep6(pkt[0], sizeof(pkt[0]) - 1, 1, &h, iq, sizeof(iq) / sizeof(iq[0])));
    pkt[0][8 + 512] = 0x7E;
    CHECK(!hl2_parse_ep6(pkt[0], sizeof(pkt[0]), 1, &h, iq, sizeof(iq) / sizeof(iq[0])));
}

static void test_streaming_packets(void)
{
    uint8_t b[HL2_DATA_PACKET_LEN + 1];
    CHECK(hl2_build_start(b, sizeof(b), true) == 64);
    CHECK(b[0] == 0xEF && b[1] == 0xFE && b[2] == 0x04 && b[3] == 0x01 && b[63] == 0);
    CHECK(hl2_build_start(b, sizeof(b), false) == 64 && b[3] == 0x00);
    CHECK(hl2_build_start(b, 63, true) == 0);

    // Register 0x00: rate bits 25:24, receivers-1 bits 6:3, duplex bit 2.
    CHECK(hl2_cc_config(HL2_RATE_48K, 1, false) == 0);
    CHECK(hl2_cc_config(HL2_RATE_384K, 1, true) == 0x03000004u);
    CHECK(hl2_cc_config(HL2_RATE_96K, 4, true) == 0x0100001Cu);
    CHECK(hl2_cc_config(HL2_RATE_48K, 99, false) == (11u << 3)); // clamped to 12

    // Register 0x0A: HL2 gain mode bit 6, gain + 12 in bits 5:0.
    CHECK(hl2_cc_lna(-12) == 0x40 && hl2_cc_lna(20) == 0x60 && hl2_cc_lna(48) == 0x7C);
    CHECK(hl2_cc_lna(-40) == 0x40 && hl2_cc_lna(99) == 0x7C);

    uint8_t cc[5];
    hl2_cc_encode(cc, (hl2_cc_t){HL2_REG_LNA, hl2_cc_lna(20)}, false);
    CHECK(cc[0] == 0x14 && cc[1] == 0 && cc[2] == 0 && cc[3] == 0 && cc[4] == 0x60);
    hl2_cc_encode(cc, (hl2_cc_t){HL2_REG_RX1_FREQ, 14200000}, false);
    CHECK(cc[0] == 0x04 && cc[1] == 0x00 && cc[2] == 0xD8 && cc[3] == 0xAC && cc[4] == 0xC0);
    hl2_cc_encode(cc, (hl2_cc_t){HL2_REG_TX_FREQ, 0}, true);
    CHECK(cc[0] == 0x03);

    int16_t iq[2 * HL2_EP2_SAMPLES];
    for (int k = 0; k < HL2_EP2_SAMPLES; k++) {
        iq[2 * k] = (int16_t)(k * 100 - 6000);
        iq[2 * k + 1] = (int16_t)(k == 0 ? -32768 : 32767 - k);
    }
    hl2_cc_t two[2] = {{HL2_REG_CONFIG, hl2_cc_config(HL2_RATE_48K, 1, true)}, {HL2_REG_RX1_FREQ, 7074000}};
    memset(b, 0xAA, sizeof(b));
    CHECK(hl2_build_ep2(b, sizeof(b), 0x01020304u, two, true, iq) == 1032);
    CHECK(b[1032] == 0xAA);
    CHECK(b[0] == 0xEF && b[1] == 0xFE && b[2] == 0x01 && b[3] == 0x02);
    CHECK(b[4] == 1 && b[5] == 2 && b[6] == 3 && b[7] == 4);
    CHECK(b[8] == 0x7F && b[10] == 0x7F && b[8 + 512] == 0x7F && b[10 + 512] == 0x7F);
    CHECK(b[11] == 0x01 && b[15] == 0x04);          // frame 0: config, MOX set
    CHECK(b[11 + 512] == 0x05);                     // frame 1: RX1 freq, MOX set
    int bad = 0;
    for (int k = 0; k < HL2_EP2_SAMPLES; k++) {
        const uint8_t *s = &b[8 + (k / 63) * 512 + 8 + (k % 63) * 8];
        int16_t gi = (int16_t)((s[4] << 8) | s[5]);
        int16_t gq = (int16_t)((s[6] << 8) | s[7]);
        bad += s[0] | s[1] | s[2] | s[3];
        bad += gi != iq[2 * k] || gq != iq[2 * k + 1];
    }
    CHECK(bad == 0);
    CHECK(hl2_build_ep2(b, sizeof(b), 0, two, false, NULL) == 1032);
    int nonzero = 0;
    for (int k = 0; k < HL2_EP2_SAMPLES; k++) {
        const uint8_t *s = &b[8 + (k / 63) * 512 + 8 + (k % 63) * 8];
        for (int j = 0; j < 8; j++) nonzero += s[j] != 0;
    }
    CHECK(nonzero == 0);
    CHECK(hl2_build_ep2(b, 1031, 0, two, false, NULL) == 0);

    CHECK(hl2_ep6_samples_per_frame(1) == 63);
    CHECK(hl2_ep6_samples_per_frame(2) == 36);
    CHECK(hl2_ep6_samples_per_frame(4) == 19);
    CHECK(hl2_ep6_samples_per_frame(0) == 0 && hl2_ep6_samples_per_frame(13) == 0);
}

static void test_seq(void)
{
    hl2_seq_t s = {0};
    hl2_seq_update(&s, 1000);
    hl2_seq_update(&s, 1001);
    CHECK(s.lost == 0 && s.resets == 0 && s.packets == 2);
    hl2_seq_update(&s, 1005); // 1002..1004 missing
    CHECK(s.lost == 3);
    hl2_seq_update(&s, 1003); // late arrival: not lost after all
    CHECK(s.late == 1 && s.lost == 2 && s.resets == 0);
    hl2_seq_update(&s, 1006); // still in order after the late one
    CHECK(s.lost == 2 && s.late == 1 && s.resets == 0);
    hl2_seq_update(&s, 0);    // far behind: radio restarted streaming
    CHECK(s.resets == 1 && s.lost == 2 && s.late == 1);
    hl2_seq_update(&s, 1);
    CHECK(s.resets == 1 && s.lost == 2);

    // Reordering as seen on WiFi: 3309 overtakes 3307 and 3308.
    hl2_seq_t o = {0};
    hl2_seq_update(&o, 3306);
    hl2_seq_update(&o, 3309);
    hl2_seq_update(&o, 3307);
    hl2_seq_update(&o, 3308);
    hl2_seq_update(&o, 3310);
    CHECK(o.lost == 0 && o.late == 2 && o.resets == 0 && o.packets == 5);

    // Late across the 20-bit wrap.
    hl2_seq_t ow = {0};
    hl2_seq_update(&ow, 0xFFFFE);
    hl2_seq_update(&ow, 0);
    hl2_seq_update(&ow, 0xFFFFF);
    hl2_seq_update(&ow, 1);
    CHECK(ow.lost == 0 && ow.late == 1 && ow.resets == 0);

    // Normal wrap, then a loss that spans the wrap.
    hl2_seq_t w = {0};
    hl2_seq_update(&w, 0xFFFFE);
    hl2_seq_update(&w, 0xFFFFF);
    hl2_seq_update(&w, 0);
    hl2_seq_update(&w, 1);
    CHECK(w.lost == 0 && w.resets == 0 && w.late == 0);
    hl2_seq_t w2 = {0};
    hl2_seq_update(&w2, 0xFFFFD);
    hl2_seq_update(&w2, 1); // 0xFFFFE, 0xFFFFF, 0 missing
    CHECK(w2.lost == 3 && w2.resets == 0);

    // The window is measured from the next expected packet (5001).
    hl2_seq_t r = {0};
    hl2_seq_update(&r, 5000);
    hl2_seq_update(&r, 5001 - HL2_SEQ_REORDER_WINDOW); // just inside: late
    CHECK(r.late == 1 && r.resets == 0);
    hl2_seq_t r2 = {0};
    hl2_seq_update(&r2, 5000);
    hl2_seq_update(&r2, 5001 - HL2_SEQ_REORDER_WINDOW - 1); // just outside: restart
    CHECK(r2.resets == 1 && r2.late == 0);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        printf("usage: %s GOLDEN_EP6_FILE\n", argv[0]);
        return 2;
    }
    test_streaming_packets();
    test_seq();
    test_golden(argv[1]);

    uint8_t req[HL2_DISCOVERY_REQUEST_LEN + 4];
    memset(req, 0xAA, sizeof(req));
    CHECK(hl2_build_discovery_request(req, sizeof(req)) == 63);
    CHECK(req[0] == 0xEF && req[1] == 0xFE && req[2] == 0x02);
    int zeros = 1;
    for (int i = 3; i < 63; i++) zeros &= req[i] == 0;
    CHECK(zeros);
    CHECK(req[63] == 0xAA); // nothing written past the packet
    CHECK(hl2_build_discovery_request(req, 62) == 0);

    uint8_t r[60];
    hl2_info_t info;
    make_reply(r, 0x02);
    CHECK(hl2_parse_discovery_reply(r, sizeof(r), &info));
    CHECK(info.status == 0x02);
    CHECK(info.mac[0] == 0x00 && info.mac[5] == 0xdd);
    CHECK(info.gw_major == 73 && info.gw_minor == 2);
    CHECK(info.board_id == HL2_BOARD_HERMES_LITE);
    CHECK(info.board_rev == 5);
    CHECK(info.n_rx == 4);

    make_reply(r, 0x03);
    CHECK(hl2_parse_discovery_reply(r, sizeof(r), &info) && info.status == 0x03);

    hl2_info_t untouched = {.gw_major = 99};
    make_reply(r, 0x04); // flash "send more", not discovery
    CHECK(!hl2_parse_discovery_reply(r, sizeof(r), &untouched) && untouched.gw_major == 99);
    make_reply(r, 0x01); // data frame
    CHECK(!hl2_parse_discovery_reply(r, sizeof(r), &untouched));
    make_reply(r, 0x02);
    r[1] = 0xFF; // bad sync
    CHECK(!hl2_parse_discovery_reply(r, sizeof(r), &untouched));
    make_reply(r, 0x02);
    CHECK(!hl2_parse_discovery_reply(r, HL2_DISCOVERY_REPLY_MIN_LEN - 1, &untouched));
    CHECK(hl2_parse_discovery_reply(r, HL2_DISCOVERY_REPLY_MIN_LEN, &info));
    CHECK(untouched.gw_major == 99);

    if (failures) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("all hl2_proto tests passed\n");
    return 0;
}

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

int main(void)
{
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

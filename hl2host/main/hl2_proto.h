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

// ---- Streaming (step 2) ----------------------------------------------------

#define HL2_START_PACKET_LEN 64
#define HL2_DATA_PACKET_LEN 1032 // EP2 (host->radio) and EP6 (radio->host)
#define HL2_FRAME_LEN 512
#define HL2_FRAME_PAYLOAD 504    // frame minus 3 sync + 5 C&C bytes
#define HL2_EP2_SAMPLES 126      // 2 frames x 63 (L,R,I,Q) samples
#define HL2_MAX_RX 12
#define HL2_SEQ_MODULUS (1u << 20) // HL2 sequence numbers are 20-bit
#define HL2_SEQ_REORDER_WINDOW 64  // a packet this far behind is late, not a restart

// C&C register addresses (C0 bits 6:1)
#define HL2_REG_CONFIG 0x00
#define HL2_REG_TX_FREQ 0x01
#define HL2_REG_RX1_FREQ 0x02
#define HL2_REG_LNA 0x0A // HL2 receive gain (LNA)

#define HL2_LNA_MIN_DB (-12)
#define HL2_LNA_MAX_DB 48

typedef enum {
    HL2_RATE_48K = 0,
    HL2_RATE_96K = 1,
    HL2_RATE_192K = 2,
    HL2_RATE_384K = 3,
} hl2_rate_t;

typedef struct {
    uint8_t addr;  // register address, 0..0x3F
    uint32_t data; // sent big-endian in C1..C4
} hl2_cc_t;

// Start (run=true) or stop streaming. Returns length, or 0 if cap too small.
size_t hl2_build_start(uint8_t *buf, size_t cap, bool run);

// Register 0x00 data: sample rate, receiver count (1..12), duplex.
uint32_t hl2_cc_config(hl2_rate_t rate, int n_rx, bool duplex);

// Register 0x0A data: the HL2's receive gain in dB, clamped to -12..+48.
// Bit 6 selects the HL2's gain mode (rather than the original Hermes
// attenuator); bits 5:0 hold gain + 12.
uint32_t hl2_cc_lna(int gain_db);

// Encode one C&C block into out[0..4]. mox sets C0 bit 0 (transmit).
void hl2_cc_encode(uint8_t out[5], hl2_cc_t cc, bool mox);

// Build an EP2 packet carrying two C&C blocks and 126 TX samples.
// iq holds 126 interleaved (I, Q) pairs, or NULL for silence. Returns
// HL2_DATA_PACKET_LEN, or 0 if cap is too small.
size_t hl2_build_ep2(uint8_t *buf, size_t cap, uint32_t seq, const hl2_cc_t cc[2], bool mox,
                     const int16_t *iq);

// I/Q samples per receiver in one 512-byte EP6 frame (63 for one receiver).
int hl2_ep6_samples_per_frame(int n_rx);

typedef struct {
    uint32_t seq;
    uint8_t cc[2][5];  // status C&C from each frame
    int n_samples;     // samples per receiver in the packet (both frames)
} hl2_ep6_t;

// Parse an EP6 packet for n_rx receivers. I/Q values (sign-extended 24-bit)
// are written interleaved: iq[(s * n_rx + r) * 2 + {0: I, 1: Q}].
// iq_cap is the number of int32 slots in iq. Returns false if the packet is
// not a valid EP6 packet or iq is too small.
bool hl2_parse_ep6(const uint8_t *buf, size_t len, int n_rx, hl2_ep6_t *hdr, int32_t *iq,
                   size_t iq_cap);

// Sequence tracking for received packets.
typedef struct {
    bool started;
    uint32_t next;
    uint32_t packets; // packets seen
    uint32_t lost;    // packets missing (late arrivals are taken back off)
    uint32_t late;    // packets that arrived after a later one (reordered)
    uint32_t resets;  // large backward jumps (radio restarted streaming)
} hl2_seq_t;

void hl2_seq_update(hl2_seq_t *s, uint32_t seq);

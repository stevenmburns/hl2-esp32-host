// Ordered-statistics decoding of the FT8/FT4 (174, 91) LDPC code. Pure C.
//
// When belief propagation fails: take the 91 most reliable independent
// bits as they were received, re-encode, and try flipping the least
// reliable few of them; the codeword closest to what was received (sum of
// |LLR| over the bits it disagrees with) wins. (Fossorier and Lin,
// "Soft-decision decoding of linear block codes based on ordered
// statistics", 1995.)
#pragma once

#include <stdint.h>

// llr[174]: > 0 means 1, as bp_decode. depth 1 tries every single flip,
// depth 2 also every pair among the least reliable `pairs` information bits.
// Writes the codeword to plain[174] and returns its distance from llr
// (lower is closer).
float ftx_osd_decode(const float llr[174], int depth, int pairs, uint8_t plain[174]);

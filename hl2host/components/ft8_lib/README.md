# ft8_lib (vendored)

FT8/FT4 encoder and decoder by Kārlis Goba, MIT licence (see `LICENSE`).
Upstream: https://github.com/kgoba/ft8_lib, commit
`9fec6ca39886edbf96f4f5e71edc76da5074e871` (2025-08-24).

Only the library is vendored: `ft8/`, `common/monitor.*`, `common/common.h`
and the bundled KISS FFT in `fft/` (Mark Borgerding, BSD-3-Clause; see
`fft/COPYING`). The demo programs, test recordings and the
`ft4_ft8_public/` reference files are left out.

The files are unmodified so upstream fixes can be merged by copying them in
again. Our changes live outside this directory: `hl2host/main/ftx_rx.c`
wraps the decoder, and `hl2host/main/ftx_ldpc.c` replaces `ft8/ldpc.c`
(which is not compiled) with a faster implementation of the same
interface.

# hl2host

Standalone ESP32-S3 host for a Hermes-Lite 2 over HPSDR Protocol 1 (an
MIT-licensed clean implementation; Quisk is only used as a behavioural
reference). Goal: SSB and FT8/FT4 receive and transmit with a small round
display and a knob, no PC.

Today it receives: it finds the HL2 by discovery, streams 48 kHz I/Q,
demodulates SSB to headphones through a Teensy audio board, and decodes FT8 or FT4 on the second
core. Transmit comes next.

## Build and flash

```
. ~/esp/esp-idf/export.sh          # ESP-IDF v6.1.1
cp main/wifi_secrets.example.h main/wifi_secrets.h   # then edit
idf.py build
idf.py -p /dev/ttyACM0 flash monitor                 # Ctrl+] exits monitor
```

The HL2 must be reachable from the ESP32's WiFi network (HL2 wired into the
same router). Discovery is sent to 255.255.255.255 and the subnet broadcast.

## Round display (GC9A01, 240x240, SPI)

Shows the frequency, link state, signal level (with an S-meter arc) and
packet rate. Default wiring (SPI2 IOMUX pins), changeable in
`idf.py menuconfig` -> HL2 host hardware:

| Display | GPIO |
|---|---|
| SCL (SPI clock) | 12 |
| SDA (SPI data) | 11 |
| CS | 10 |
| DC | 9 |
| RST | output expander P0 (or a GPIO set in menuconfig) |
| VCC / GND | 3V3 / GND |

If the picture is mirrored, colour-swapped or inverted, flip the matching
option in the same menu.

## Tuning encoder (EC11 with push switch)

Each detent steps the frequency; pressing the knob cycles the step
(10 Hz, 100 Hz, 1 kHz, 10 kHz, 100 kHz), shown under the frequency. The
internal pull-ups are used, so a bare encoder needs no resistors.

| Bare 5-pin encoder | KY-040 style module | GPIO |
|---|---|---|
| A | CLK | 4 |
| B | DT | 5 |
| C (middle pin of the three) | GND | GND |
| one switch pin | SW | input expander P0 |
| other switch pin | + | GND |

Use bare encoders: the firmware turns on the ESP32's internal pull-ups,
and a module's own pull-ups to 3V3 would not suit the expander inputs.

Options in `idf.py menuconfig` -> HL2 host hardware -> Tuning encoder: pins,
"Reverse direction" if clockwise tunes down, and counts per detent (use 2 if
one click moves two steps).

## Volume, RF gain and band encoders

Three more encoders, wired the same way as the tuning one (A, B, switch;
common and the other switch pin to ground):

| Knob | Turn | Push | A | B | SW |
|---|---|---|---|---|---|
| Volume | 2 dB per detent, 0 to -60 dB | mute / unmute | 1 | 2 | expander P1 |
| RF gain | HL2 receive gain, 2 dB per detent, -12 to +48 dB | back to the default (+20 dB) | 8 | 13 | expander P2 |
| Band | 160, 80, 40, 30, 20, 17, 15, 12, 10 m | (reserved) | 14 | 47 | expander P3 |

The new value shows briefly on the top line of the display; "MUTE" stays
there while muted. In SSB each band remembers the last frequency tuned in
it (the first visit lands on a phone frequency); in FT8/FT4 the band knob
steps the dial frequencies like the tuning knob. Volume comes after the
AGC and does not reach the decoder; RF gain does, so set it where the band
noise just lifts the S-meter. Each knob can be turned off or moved in
menuconfig -> HL2 host hardware, along with the power-up gain and volume.

## Audio: Teensy audio board (SGTL5000)

Headphones plug into PJRC's audio adaptor board (Rev C, D or D2). The
ESP32 drives all three of its clocks and sets it up over the shared I2C
bus at start-up:

| Signal | Rev D/D2 pin | Rev C pin | GPIO |
|---|---|---|---|
| MCLK (12.288 MHz) | 23 | 11 | 46 |
| BCLK | 21 | 9 | 40 |
| LRCLK | 20 | 23 | 41 |
| TX (audio into the board) | 7 | 22 | 42 |
| RX (microphone, not used yet) | 8 | 13 | 39 |
| SDA / SCL | 18 / 19 | 18 / 19 | 6 / 38 |
| 3.3V / GND | | | 3.3 V / ground |

The codec answers at 0x0A. Volume and mute are applied in software, with
the codec's headphone stage fixed at 0 dB. The headphone jack is capless:
its sleeve sits at about 1.6 V, so never connect it to ground or a metal
panel. For a speaker instead, turn off menuconfig -> HL2 host hardware ->
Audio output -> "Teensy audio board" and fit a MAX98357A on the same
BCLK, LRCLK and data pins.

## I/O expanders and the full pin plan

Nearly every free GPIO of the N16R8 is in use, so the slow signals go
through two PCA8574 (or PCF8574) I2C expanders, both on 3.3 V:

- input expander at 0x20 (A2-A0 = 000): the four push switches on P0-P3
  (tuning, volume, RF gain, band); P4-P7 spare
- output expander at 0x21 (A2-A0 = 001): P0 display reset, P1 W5500 reset,
  P2 amplifier enable (only with a MAX98357A instead of the codec board);
  P3-P7 spare
- SDA GPIO 6, SCL GPIO 38, both INT pins joined to GPIO 3

The knobs are interrupt driven: the encoder task sleeps until an edge on
an encoder pin, a switch pin or the expanders' INT line, polls every 5 ms
while anything is moving (for debounce and long-press timing), and goes
back to sleep 20 ms after everything stops. The expander is read over I2C
only when INT says a switch changed. With INT set to -1 the task polls
every 5 ms instead.

Without the expanders the radio still runs: the encoders turn but have
no switches, and the display uses its software reset. A switch can also
go straight to a GPIO by setting its pin in menuconfig.

**[docs/wiring.html](docs/wiring.html)** is the wiring diagram: every
header pin and every module's connections, including the parts wired for
but not yet used (W5500, second display, microphone input), and a PCA8574
pinout for each expander with what every pin connects to and notes on
breakout boards (address jumpers, 3.3 V power, INT). A printable copy is
in [docs/wiring.pdf](docs/wiring.pdf). It is generated
from the menuconfig defaults by `python3 -I tools/wiring_page.py`, and
`make -C test` fails if it is out of date. At boot the firmware also
checks the configured pins and logs any GPIO used twice.

**[docs/stripboard.html](docs/stripboard.html)** is a first stripboard
layout of the whole circuit: module placement, wire links, parts and strip
cuts, with a mirrored copper-side view for cutting. `tools/stripboard.py`
routes it and checks every connection against the netlist; `make -C test`
fails if the layout is stale or wrong. It assumes the most common modules
and the dev board's header rows 0.9" (22.86 mm) apart, per Espressif's PCB drawing.

`docs/pcb_placement.html` is a to-scale fit check for a 100 x 100 mm PCB: module
outlines, edge connectors, the antenna keepout and mounting holes, drawn by
`tools/pcb_placement.py`, which fails if parts overlap or miss their edge.

**[docs/power.html](docs/power.html)** is the power supply schematic: 13.8 V
through a polyfuse, SS34 reverse diode, SMBJ18A TVS and LC filter to an
LMR38020F buck (5 V) and an LD1117S33 (3.3 V), with the parts list and a
current budget. The buck is the forced-PWM version: it never skips pulses,
so its harmonics are steady narrow lines. The ESP32 clocks it from GPIO48
(menuconfig: HL2_BUCK_SYNC, off by default; on v1.0 dev boards remove the
RGB LED that shares that pin) at 40 MHz / N, crystal-exact,
and moves the clock as you tune so no harmonic lands within 30 kHz of the
dial (`main/buck_plan.c`, tested in `test/test_buck_plan.c`). Without the
clock the buck runs at 500 kHz from its RT resistor.
`tools/power_page.py` writes the page. The stripboard skips the 13.8 V
stage: it runs from the dev board's USB port, and its 5V pin feeds the
LD1117 for the 3.3 V rail.

## Modes: SSB, FT8, FT4

A long press on the knob (0.6 s) steps SSB -> FT8 -> FT4 -> SSB.

* **SSB**: the knob tunes by the step; LSB below 10 MHz, USB above.
* **FT8 / FT4**: the knob hops between the bands' standard dial frequencies
  (14.074 MHz and so on); the receiver switches to USB with a 100-3100 Hz
  passband. About a second after each slot ends the display shows the slot
  time, the number of decodes and the two strongest; later decode passes
  add to it over the next ~10 s. Every decode is logged on the serial
  console in WSJT-X's format, and listed on the web page (below).

**Web page.** Every decode is also listed on the board's web page, at
`http://hl2host.local/` (mDNS; or the board's IP address, logged on the
console at start-up), like WSJT-X's Band Activity window: UTC, SNR, DT,
audio frequency and message, slot by slot, newest at the bottom. CQs are
green; an "a" marks a decode made with the callsigns of a QSO heard in the
last few slots. A filter box (e.g. a callsign), "CQ only", and a "Watch"
box that highlights messages with your call (remembered by the browser).
The board keeps the last 1000 decodes, so a page opened later shows the
recent past. The page (`main/web/index.html`, built into the firmware) polls
`/api/decodes?since=N` (`main/web.c`, `main/ftx_log.c`) every 1.5 s; it
needs no internet connection.

Decoding needs the clock within about a second of UTC: the board sets it by
SNTP (`pool.ntp.org`; change it in `idf.py menuconfig` -> HL2 host
hardware -> FT8/FT4, which also sets the mode at power-up).

How it works: the radio task passes the audio (8 kHz, before the AGC) to a
capture task on core 1, which records each slot into PSRAM, lined up on the
UTC slot boundaries (`main/ftx_slot.c`), and builds the first pass's
waterfall as the audio arrives. 14 s into an FT8 slot (6.5 s for FT4) the
slot goes to a decode task on core 0, which runs [ft8_lib](https://github.com/kgoba/ft8_lib) (MIT,
vendored in `components/ft8_lib`) through `main/ftx_rx.c`: level
correction, a callsign hash table, DT and an SNR estimate in WSJT-X's 2500 Hz
convention. `main/ftx_ldpc.c` replaces ft8_lib's LDPC decoder with a faster
one (same results).

Decoding runs in up to three passes. After each pass the messages it
decoded are resynthesised and subtracted from the audio
(`main/ftx_subtract.c`: frequency and start time refined, amplitude and
phase followed through fading), and the next pass decodes what they were
covering. On a busy band most signals overlap a neighbour; without
subtraction those are mostly lost. A pass skips candidates that failed
before where nothing was subtracted since. A time budget (12.5 s of an FT8
slot's 15, 6 s of FT4's 7.5) stops early rather than miss the next slot:
a busy FT8 slot takes 10-12.5 s on the board, FT4 2.5-5 s. Each pass's
decodes are shown as it ends: on a busy band the first pass (about two
thirds of the decodes) is out 15.6-16.1 s into an FT8 slot, 7.7-8.5 s into
FT4's, i.e. under a second after the slot ends.

How well, against WSJT-X's own decodes (`jt9` at its deepest setting):

| Recordings | slots | 1 pass | 3 passes | laptop, deep | + a priori |
|---|---|---|---|---|---|
| ft8_lib's samples, FT8 | 22 | 71% | 82% | 91% | 92% |
| HL2, 15 m FT8 (busy: ~41 signals a slot) | 59 | 52% | 76% | 87% | 91% |
| HL2, 20 m FT8 (three recordings, 30-54 a slot) | 110 | 40-50% | 64-71% | 81-83% | 87-90% |
| HL2, 20 m FT4 (three recordings) | 224 | 66-74% | 75-81% | 85-93% | 87-95% |

False decodes stay under 1% of the total. The board matches the laptop on
the same audio played through the fake HL2 (15 m FT8: 70.9% vs 71.0% on
the same 15 slots; 69.8% vs 71.1% on 11 slots with the waterfall built
during capture; FT4 88.4% on 16 slots). The HL2 recordings are cwskim's (192 ksps), cut into
slots and decoded by `jt9` with its `ft8` module. In white noise every
message decodes down to -17 dB SNR, half at about -18.7 dB; WSJT-X's limit
is about -21 dB.

"Laptop, deep" is the same code with two more stages, on the laptop for
now (about 0.7 s a slot there, too slow for the board as written):

* `main/ftx_demod.c`: when a candidate fails, it is demodulated again on
  its own: its band is cut out of one FFT of the slot and brought to
  baseband, frequency and start time are found in fine steps on the sync
  tones, and each symbol's tones are measured over exactly that symbol.
  On a busy band most misses were signals with a neighbour of similar
  strength, which the waterfall's coarse grid mixes in.
* `main/ftx_osd.c`: ordered-statistics decoding when belief propagation
  fails (re-encode the 91 most reliable bits, try flipping the least
  reliable one or two). A result must also unpack to a valid message: of
  the codewords OSD finds with a good CRC by chance, most do not.

Its extra decodes (1-2% of the total) are nearly all stations jt9 decodes
in other slots of the same recording. `ftx_rx_set_demod`,
`ftx_demod_set_osd`; in ftx_bench `FTX_BENCH_DEMOD=1 FTX_BENCH_OSD=2,20,1`.

"+ a priori" adds decoding with known callsigns (`ftx_rx_set_ap`; in
ftx_bench `FTX_BENCH_AP=1`, about 20% more time). The receiver keeps the
QSOs heard in the last four slots: a station that called CQ is likely to
call again on its frequency, and in "A B ..." B is likely to send to A
again and A to answer B on A's frequency. A candidate near such a
frequency that fails is decoded again with those two callsigns' 58 bits
(and the message type) fixed, leaving the code far fewer bits to find.
WSJT-X does this only for its own QSO partner, so a priori decodes find
messages jt9 misses: a quarter of them (284 of 1106) are not in its list. They
look real rather than false: none has a callsign jt9 never decoded, and of
the 127 that carry a grid locator, 126 match the locator jt9 decoded for
that station in another slot (a false decode's would be random). Taking
only the first callsign as known (answers to a CQ, at any frequency) adds
under a point and lets in clear false decodes, so it is not done.

## Testing without the radio

`tools/fake_hl2.py` stands in for the HL2 on the LAN (run it on a machine on
the same network as the ESP32). It answers discovery, decodes the host's C&C,
and streams a carrier at 14.201 MHz, which the default 14.200 MHz tuning shows
as +1000 Hz. `--drop-every N` skips packets to check loss counting.

```
python3 tools/fake_hl2.py [--tone HZ] [--drop-every N]
```

For FT8 it can play recordings instead, one per UTC 15 s slot, at an RF
frequency (convert 12 kHz WAVs of one slot each with `test/ftx_mkiq`):

```
make -C test ftx_mkiq
test/ftx_mkiq rec.iq /path/to/ft8_lib/test/wav/*.wav
python3 tools/fake_hl2.py --iq-slots rec.iq --iq-freq 14074000
```

To work on the web page without the board, `tools/web_preview.py` serves
it on the laptop with the board's API, replaying decode files in WSJT-X's
format (one per slot, as `jt9` writes them) one slot per 15 s:

```
python3 -I tools/web_preview.py DIR [--ft4] [--port 8080]   # then http://localhost:8080/
```

## Tests

Host unit tests (C, with AddressSanitizer and UBSan) cover the protocol
packets (checked against packets from the independent Python fake), tuning,
the SSB chain and AGC, the resampler and clock-drift loop, and FT8/FT4:
synthetic signals through the real receive chain, slot capture timing, and
our LDPC decoder against ft8_lib's.

```
make -C test
```

FT8 decoder benchmark against WSJT-X, on ft8_lib's recordings (CI runs it
too, and fails below 78% recall):

```
git clone https://github.com/kgoba/ft8_lib /tmp/ft8_lib
make -C test bench FT8_WAV_DIR=/tmp/ft8_lib/test/wav MIN_RECALL=78
```

`test/ftx_bench recordings DIR` takes any directory of 12 kHz slot WAVs
with WSJT-X's decodes in a `.txt` beside each. `FTX_BENCH_FT4=1` for FT4
slots, `FTX_BENCH_PASSES=N` to compare pass counts.

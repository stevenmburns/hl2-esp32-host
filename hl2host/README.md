# hl2host

Standalone ESP32-S3 host for a Hermes-Lite 2 over HPSDR Protocol 1 (an
MIT-licensed clean implementation; Quisk is only used as a behavioural
reference). Goal: SSB receive and transmit with a frequency readout on I2C,
no PC.

Current step: join WiFi, find the HL2 by discovery, stream 48 kHz RX I/Q,
and log packet rate, loss, reordering and the measured signal level and
frequency once a second.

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
| RST | 14 |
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
| one switch pin | SW | 6 |
| other switch pin | + | GND (bare) / 3V3 (module, not 5 V) |

Options in `idf.py menuconfig` -> HL2 host hardware -> Tuning encoder: pins,
"Reverse direction" if clockwise tunes down, and counts per detent (use 2 if
one click moves two steps).

## Testing without the radio

`tools/fake_hl2.py` stands in for the HL2 on the LAN (run it on a machine on
the same network as the ESP32). It answers discovery, decodes the host's C&C,
and streams a carrier at 14.201 MHz, which the default 14.200 MHz tuning shows
as +1000 Hz. `--drop-every N` skips packets to check loss counting.

```
python3 tools/fake_hl2.py [--tone HZ] [--drop-every N]
```

## Tests

Protocol packet helpers (`main/hl2_proto.c`) have host unit tests, checked
against packets encoded by the independent Python fake, and the tuning logic
(`main/tuning.c`) has its own:

```
make -C test
```

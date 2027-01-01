# Bill of materials

Generated from the board's netlist by `tools/kicad_bom.py`; also as
[bom.csv](bom.csv). Two builds:

- **Prototype**: the power section is left off. USB into the dev board
  powers everything: the dev board's own 3.3 V regulator feeds our 3.3 V
  rail through a shunt on J16. 16 parts, 8 of them SMD.
- **Full**: 13.8 V in through the fuse, filter, buck (5 V) and LDO
  (3.3 V). 40 parts. **Take the shunt off J16**: with U6 fitted it would
  put two regulators on one rail.

Prototype limits: USB supplies about 450 mA at peak with the W5500 and
WiFi off, within a USB 2.0 port's 500 mA; with WiFi transmitting it can
peak near 700 mA, which many ports and powered hubs give but the spec
doesn't promise. The dev board's regulator is a 1117-type LDO.

JLCPCB assembly files are in jlcpcb/ (tools/kicad_jlc.py): a parts list
per build with LCSC numbers, and a placement file. Upload bom_prototype.csv
or bom_full.csv with cpl.csv. Check JLCPCB's placement preview: its
rotation for SOT-223, SOIC and the diodes can differ from KiCad's. Two
substitutes: PCF8574T for the PCA8574D (same pinout and addresses; the
PCA8574D had no stock) and a 1.1 A hold polyfuse for F1.

## Soldered to the board

| References | Qty | Part | Footprint | Mount | Prototype | Full |
|---|---|---|---|---|---|---|
| J1 | 1 | 2x13 shrouded IDC box header, 2.54 mm, vertical | IDC-Header_2x13_P2.54mm_Vertical | through-hole | ✅ | ✅ |
| J8 | 1 | terminal block 2-way, 5.08 mm (Phoenix MKDS 1,5/2-5,08) | TerminalBlock_Phoenix_MKDS-1,5-2-5.08_1x02_P5.08mm_Horizontal | through-hole | — | ✅ |
| J10 | 1 | JST XH B12B-XH-A, 12-way | JST_XH_B12B-XH-A_1x12_P2.50mm_Vertical | through-hole | ✅ | ✅ |
| J11, J12 | 2 | female header 1x22, 2.54 mm | PinSocket_1x22_P2.54mm_Vertical | through-hole | ✅ | ✅ |
| J13, J14 | 2 | female header 1x14, 2.54 mm | PinSocket_1x14_P2.54mm_Vertical | through-hole | ✅ | ✅ |
| J15 | 1 | female header 2x5, 2.54 mm | PinSocket_2x05_P2.54mm_Vertical | through-hole | ✅ | ✅ |
| J16 | 1 | male header 1x2, 2.54 mm, plus a shunt | PinHeader_1x02_P2.54mm_Vertical | through-hole | ✅ | — |
| U3, U4 | 2 | PCA8574D (or PCF8574T) I2C I/O expander, SOIC-16W | SOIC-16W_7.5x10.3mm_P1.27mm | SMD | ✅ | ✅ |
| U5 | 1 | TI LMR38020FDDAR buck, forced PWM, SO PowerPAD-8 | TI_SO-PowerPAD-8 | SMD | — | ✅ |
| U6 | 1 | LD1117S33 3.3 V LDO, SOT-223 | SOT-223-3_TabPin2 | SMD | — | ✅ |
| D1 | 1 | SS34 Schottky, 3 A 40 V, SMA | D_SMA | SMD | — | ✅ |
| D2 | 1 | SMBJ18A TVS, SMB | D_SMB | SMD | — | ✅ |
| D3 | 1 | SS14 Schottky, 1 A 40 V, SMA | D_SMA | SMD | — | ✅ |
| F1 | 1 | polyfuse, 1 A hold, 1812 | Fuse_1812_4532Metric | SMD | — | ✅ |
| L1 | 1 | 4.7 uH shielded, 4 x 4 mm (Taiyo Yuden MD-4040) | L_Taiyo-Yuden_MD-4040 | SMD | — | ✅ |
| L2 | 1 | ferrite bead 600 ohm at 100 MHz, 0805 | L_0805_2012Metric | SMD | ✅ | ✅ |
| L3 | 1 | 15 uH shielded, 6 x 6 mm (Bourns SRN6045TA) | L_Bourns_SRN6045TA | SMD | — | ✅ |
| C1 | 1 | 47 uF 35 V aluminium electrolytic, 6.3 x 7.7 mm SMD | CP_Elec_6.3x7.7 | SMD | — | ✅ |
| C2, C13, C14 | 3 | capacitor 22u 25V | C_1206_3216Metric | SMD | — | ✅ |
| C3, C7 | 2 | capacitor 10u | C_1206_3216Metric | SMD | — | ✅ |
| C4, C5 | 2 | capacitor 100n | C_0805_2012Metric | SMD | ✅ | ✅ |
| C6, C12 | 2 | capacitor 4.7u 50V | C_1206_3216Metric | SMD | — | ✅ |
| C8 | 1 | capacitor 10u | C_1206_3216Metric | SMD | ✅ | ✅ |
| C9 | 1 | capacitor 100n 50V | C_0805_2012Metric | SMD | — | ✅ |
| C10 | 1 | capacitor 100n | C_0603_1608Metric | SMD | — | ✅ |
| R1, R2 | 2 | resistor 4k7 | R_0805_2012Metric | SMD | ✅ | ✅ |
| R3, R5 | 2 | resistor 100k | R_0603_1608Metric | SMD | — | ✅ |
| R4 | 1 | resistor 24k9 | R_0603_1608Metric | SMD | — | ✅ |
| R6 | 1 | resistor 17k4 | R_0603_1608Metric | SMD | — | ✅ |
| R8 | 1 | resistor 52k3 | R_0603_1608Metric | SMD | — | ✅ |
| R9 | 1 | resistor 10k | R_0603_1608Metric | SMD | — | ✅ |

## Plugged in (not soldered)

| Ref | Part | Connects to |
|---|---|---|
| U1 | ESP32-S3-DevKitC-1 N16R8 dev board (or clone) | J11, J12 |
| U2 | PJRC Teensy Audio Adaptor Rev D (SGTL5000), with male headers | J13, J14 |
| U7 | W5500 Ethernet module with 2x5 header (DIYables-style) | plugs face down into J15 |
| DS1, DS2 | GC9A01 1.28 in round display module, 7-pin | front panel board |
| DS3 | 2.8 in 240x320 SPI display, ILI9341 with XPT2046 touch, 14-pin | front panel board |
| ENC1-3 | EC11 rotary encoder with push switch (tuning, volume, menu) | front panel board |
|  | Front panel board (to be designed), with its own 2x13 header | J1, 26-way ribbon |
|  | 26-way 1.27 mm ribbon cable with two 2x13 IDC sockets, under 20 cm | J1 |
|  | JST XH 12-way housing and crimped leads for J10 |  |
|  | M3 screws and standoffs, 4 (holes H1-H4) |  |

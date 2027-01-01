# Buck regulator layout

U5 (TI LMR38020F) turns the 13.8 V input into 5 V. This page compares the
recommended layout for this kind of buck with what `tools/kicad_gen.py`
draws on the trial board.

**Reference:** TI's LMR38020 datasheet, SNVSC40E (September 2023):
<https://www.ti.com/lit/ds/symlink/lmr38020.pdf>. Section 9.5.1 gives the
layout guidelines, 9.5.1.1 the ground and thermal rules, and Figure 9-16
an example layout for this package. TI's figure isn't copied here; the
sketch below is my own drawing of the same arrangement. The board is checked
rule by rule against the datasheet [below](#checked-against-the-datasheet).

## Recommended arrangement

![Recommended arrangement (sketch, not to scale)](renders/buck_recommended.svg)

What matters most comes first:

1. **Input loop.** The current from the input capacitor, through VIN (pin 3),
   the high-side switch and back to GND (pin 1), is chopped every cycle.
   It is the main source of noise. Put the small ceramic cap right against
   VIN and GND, the bulk caps just behind it, and keep the loop's area
   as small as possible.
2. **Switch node.** SW (pin 8) swings the full input voltage at the
   switching frequency. Keep its copper from SW to the inductor short, just
   wide enough for the current, and away from feedback and signals.
3. **Boot capacitor** directly across BOOT (pin 7) and SW, with no vias.
4. **Feedback.** Put the divider at FB (pin 5), on the side away from SW and
   the inductor. Run the sense trace from the output caps.
5. **Output caps** close to the inductor, with their ground joining the input
   caps' ground over plane, not a thin track.
6. **Ground.** Keep an unbroken plane under the block, and put vias from
   the thermal pad and the cap grounds down to it.
7. **RT and EN resistors** next to their pins. They're high-impedance, but
   carry little current.

## What the trial board does

Copper only, with the pours hidden. Red is the top layer, blue the bottom:

![Buck copper on the trial board](renders/buck_copper.svg)

Top view, as built (the ground pour covers the tracks):

![Buck close-up, top render](renders/buck_closeup.png)

U5 sits in the middle, unrotated, with pin 1 at the top left. Its parts are
placed pad by pad from `BUCK_PADS`, and the copper in `BUCK_TRACKS` and
`BUCK_VIAS` is drawn and locked before Freerouting runs. In pcbnew the whole
block is the group "Buck regulator".

| Guideline | On the board | Measured | Before (autoplaced) |
|---|---|---|---|
| Input loop | C9 (100 nF, 0805) beside pins 1 and 3, C6 and C12 (4.7 µF) right behind it; 0.6 mm tracks | 0.64 mm of track between C9's pads and the ends of the VIN and GND pins | C9 4.6 mm away; C6 and C12 10–13 mm away |
| Switch node | Straight line SW → C10 → L3 pad 1 | 4.5 mm, no vias | 16.4 mm |
| Boot cap | C10 across pins 7 and 8, 0.6 mm tracks | 2.2 mm, no vias | 11.4 mm, 2 vias |
| Feedback | R3/R4 under pin 5, on the side away from L3; 5 V sensed at C2 | FB 3.9 mm, no vias | 18.8 mm, 2 vias |
| Output caps | C2, C13, C14 under L3, on a 0.8 mm rail from L3 pad 2 | | about 13 mm from U5 |
| Ground | Two solid inner ground planes under the whole board. A bottom-layer rule area over the block bans routed tracks there too. Cap and U5 ground pads join the pours solidly; 7 stitching vias by the caps; 12 thermal vias under U5's pad, all into both inner planes | no tracks under the block on the inner or bottom layers | thermal spokes; tracks across the bottom plane; 8 thermal vias |
| RT | R8 (and R9 for sync) under pin 4 | 3.5 mm, no vias | 15.2 mm, 2 vias |
| EN | R5/R6 at the far end of the input rail, beyond C12. EN leaves pin 2 between the input-loop tracks and runs under C9, C6 and C12, between their pads (why C9 is an 0805: its 0.9 mm pad gap fits a 0.2 mm track) | 10.8 mm, top layer, no vias | 7.7 mm |
| VBUCK_IN | The 0.6 mm input rail, plus a 0.25 mm DC tap to R5 (0.1 mA, so its length hardly matters) | 11.9 mm in all, no vias | 22.6 mm, 2 vias |

## Checked against the datasheet

Each rule in SNVSC40E, paraphrased, with what the board does. ✅ met, ⚠️ met
in part, ❌ not met.

| Datasheet rule | Where | Board | |
|---|---|---|---|
| Input caps as close as possible to VIN and GND (adjacent pins 3 and 1); keep that loop small, with short, wide traces | 9.5.1, pin table | C9 0.64 mm from the pins' ends, C6 and C12 behind it, 0.6 mm tracks | ✅ |
| Vias around the input caps into the VIN and GND planes | 9.5.1 | GND vias at C9, C6, C12 and R6 into both inner ground planes; there's no VIN plane (both inner layers are ground) | ⚠️ |
| 100 nF boot cap close to the device, with short, wide traces to BOOT and SW | 9.5.1, pin table | 100 nF C10, 2.2 mm, 0.6 mm tracks | ✅ |
| Feedback divider close to FB, with short FB and GND connections; the VOUT connection can be longer but must stay clear of SW | 9.5.1 | R3/R4 under pin 5, on the far side from SW; the sense track comes from C2 and runs away from L3 | ✅ |
| At least one solid ground plane on an inner layer | 9.5.1, 9.5.1.1 | Two: In1 and In2 are both solid ground | ✅ |
| Thermal pad soldered to the ground plane | 9.5.1, pin table | 12 vias from the pad into both inner planes and the bottom pour | ✅ |
| Wide, direct paths for VIN, VOUT and GND | 9.5.1 | VIN 0.6 mm, VOUT 0.8 mm, GND pours | ✅ |
| Enough copper for heat; 2 oz copper top and bottom, never under 1 oz | 9.5.1 | 1 oz outer, the minimum. A deliberate choice: two inner planes spread the heat, and at our load (roughly 0.5 to 1 A at 5 V, an estimate) U5 dissipates a few hundred mW, far from the datasheet's 2 A case. 2 oz would add $36.40 | ⚠️ |
| Small SW area, short and wide to the inductor | 9.5.1 | 4.5 mm, 0.6 then 1.0 mm | ✅ |
| GND, VIN and SW traces on one side of the plane; sensitive routes on the other | 9.5.1.1 | All on top, and kept off the bottom under the block. Elsewhere the router uses both outer layers for signals, so this holds under the regulator, not board-wide | ⚠️ |
| At least a 4 × 3 array of 10-mil thermal vias, evenly spread under the pad | 9.5.1.1 | 3 × 4 at 0.8 mm pitch, 0.3 mm drills (the board's minimum hole) | ✅ |
| Four layers, 2/1/1/2 oz | 9.5.1.1 | Four layers, 1/0.5/0.5/1 oz | ⚠️ |
| EN: may tie to VIN; never leave it floating | pin table | R5/R6 divider | ✅ |
| RT/SYNC: never float it or short it to ground; 52.3 kΩ gives 500 kHz | 8.3.4, Table 8-1 | R8 52.3 kΩ. The firmware only drives GPIO7 as a clock or leaves it as an input, because held low it would act as a 10 kΩ RT (about 3 MHz, above the 2.2 MHz range) | ✅ |
| External clock: 300 kHz to 2.1 MHz; high at least 2.0 V, low at most 0.6 V; pulses over 50 ns. A high-impedance source drives the pin directly, with RT to ground | 8.3.4, electrical table | The firmware makes 400 kHz to 1 MHz. The pin is high impedance in sync mode, so the 3.3 V clock through R9 (10 kΩ) reaches about 3.3 × 52.3 / 62.3 = 2.8 V. 10 kΩ rather than 1 kΩ keeps any current into the still-unpowered ESP32 small at power-up | ✅ |
| Part: the F version is forced PWM with no spread spectrum | 5 | LMR38020FDDAR | ✅ |
| Don't use a snap-back (thyristor-type) TVS on the input | 9.4 | SMBJ18A, a clamping TVS | ✅ |
| Don't let VIN fall below VOUT, or the output caps discharge through the device | 9.4 | D1 is in series with the input, so a shorted supply can't pull VBUCK_IN down through it | ✅ |

**Compared with Figure 9-16:** TI's example uses the same arrangement:
- input caps and a small high-frequency cap on the VIN/GND side;
- the inductor off SW, with the boot cap beside BOOT and SW;
- RT by pin 4 and the feedback divider by pin 5;
- the VOUT sense brought back along its own route.

It differs in three details:
- TI takes EN out through a via; ours stays on top, between the caps' pads.
- TI runs the VOUT sense on the bottom layer; ours is on top, because our bottom layer is the plane.
- TI draws 6 thermal vias, against the text's minimum of 12; we follow the text.

## What is still wrong

- **Copper weight.** The datasheet wants 2/1/1/2 oz; the board is 1/0.5/0.5/1 oz,
  chosen on cost and load (see the table). If U5 runs hot at the real load,
  2 oz outer is the first thing to change. Copper weight and layer count
  come from the order form, not the files.
- **Stray ground tracks.** Freerouting routes ground too, since the pours are
  taken off while it runs, and it ran a few ground tracks through the block
  on top. One loops around L3, between its pads. They merge into the top
  pour, so they do no electrical harm, but a hand tidy-up would remove them.
- **C9 is an 0805**, not the usual 0603 or 0402 for the high-frequency input
  cap, so that EN can run between its pads. Its inductance (ESL) is a
  little higher. C6 and C12 carry the bulk of the input current.
- **Heat not calculated.** The datasheet leaves the effective RθJA to the
  board: copper area, vias, airflow. U5's temperature at the real load
  hasn't been estimated or measured.
- **Not built.** Nothing here has been tested on hardware.

## Moving or changing it

All coordinates in `tools/kicad_gen.py` are in mm from U5's centre.

- `BUCK_AT` moves the whole block.
- `BUCK_PADS` places each part by where its pad 1 and pad 2 centres go.
- `BUCK_TRACKS` and `BUCK_VIAS` are the locked copper.
- `BUCK_PLANE` is the bottom-layer no-tracks area.

`tools/pcb_placement.py` keeps a box for each of these parts, sized to its
courtyard, so the placement page's overlap check covers the block. Those
boxes have to be moved by hand when the block moves. After any change, run:

    /usr/bin/python3 -I tools/pcb_placement.py
    /usr/bin/python3 -I tools/kicad_gen.py
    /usr/bin/python3 -I tools/kicad_route.py
    cd hl2host/kicad && kicad-cli pcb drc --schematic-parity --severity-all hl2host.kicad_pcb

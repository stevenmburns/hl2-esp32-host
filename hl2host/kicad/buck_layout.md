# Buck regulator layout

U5 (TI LMR38020F) turns the 13.8 V input into 5 V. This page compares the
recommended layout for this kind of buck with what `tools/kicad_gen.py`
draws on the trial board.

**Reference:** TI's LMR38020 datasheet (literature number SNVSC40), section
*Layout*, which has the layout guidelines and an example layout figure:
<https://www.ti.com/lit/ds/symlink/lmr38020.pdf>. TI's figure isn't copied
here. The sketch below is my own drawing of the arrangement those
guidelines describe. This layout hasn't yet been checked against TI's
figure; do that before ordering a board.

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
| Input loop | C9 (100 nF, 0805) beside pins 1 and 3, C6 and C12 (4.7 µF) right behind it; 0.6 mm tracks | C9's pads about 2.2 mm (centre to centre) from VIN and GND | C9 4.6 mm away; C6 and C12 10–13 mm away |
| Switch node | Straight line SW → C10 → L3 pad 1 | 4.2 mm, no vias | 16.4 mm |
| Boot cap | C10 across pins 7 and 8 | 1.9 mm, no vias | 11.4 mm, 2 vias |
| Feedback | R3/R4 under pin 5, on the side away from L3; 5 V sensed at C2 | FB 3.9 mm, no vias | 18.8 mm, 2 vias |
| Output caps | C2, C13, C14 under L3, on a 0.8 mm rail from L3 pad 2 | | about 13 mm from U5 |
| Ground | A bottom-layer rule area over the block bans tracks (vias and the pour only), so the plane under it stays whole. Cap and U5 ground pads join the pours solidly; 6 stitching vias; U5's thermal-via footprint | no bottom-layer tracks under the block | thermal spokes; tracks across the bottom plane |
| RT | R8 (and R9 for sync) under pin 4 | 3.5 mm, no vias | 15.2 mm, 2 vias |
| EN | R5/R6 at the far end of the input rail, beyond C12. EN leaves pin 2 between the input-loop tracks and runs under C9, C6 and C12, between their pads (why C9 is an 0805: its 0.9 mm pad gap fits a 0.2 mm track) | 10.6 mm, top layer, no vias | 7.7 mm |
| VBUCK_IN | The 0.6 mm input rail, plus a 0.25 mm DC tap to R5 (0.1 mA, so its length hardly matters) | 11.6 mm in all, no vias | 22.6 mm, 2 vias |

## What is still wrong

- **Stray ground tracks.** Freerouting routes ground too, since the pours are
  taken off while it runs, and it ran a few ground tracks through the block
  on top. One loops around L3, between its pads. They merge into the top
  pour, so they do no electrical harm, but a hand tidy-up would remove them.
- **C9 is an 0805**, not the usual 0603 or 0402 for the high-frequency input
  cap, so that EN can run between its pads. Its inductance (ESL) is a
  little higher. C6 and C12 carry the bulk of the input current.
- **Two layers.** A 4-layer board, with an unbroken ground plane on
  layer 2, makes all of this easier. On two layers the bottom has to double
  as the plane, which is why the block has a no-tracks rule area there.
- **Not checked against TI's example layout**, and the regulator hasn't been
  built.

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

#!/usr/bin/env python3
"""To-scale placement sketch of the HL2 host on a 100 x 100 mm PCB: module
outlines, edge connectors, keepouts and mounting holes, checked for overlaps.
Writes hl2host/docs/pcb_placement.html.

    python3 -I tools/pcb_placement.py           # rewrite the page
    python3 -I tools/pcb_placement.py --check   # fail if stale or overlapping

Coordinates are millimetres from the board's top-left corner, component side
up. This is a fit check before KiCad, not a layout: sizes of the modules come
from the sources listed on the page and should be measured on the real parts.
"""

import argparse
import html
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT = ROOT / "hl2host" / "docs" / "pcb_placement.html"
BW = BH = 100.0
HOLE_R = 3.0  # M3 screw head clearance radius
HOLES = [(3.5, 3.5), (96.5, 3.5), (3.5, 96.5), (96.5, 96.5)]
CLEAR = 8.0  # height under a module on 8.5 mm female headers

# Dev board, from Espressif's v1.0 PCB drawing: 62.74 x 25.40 mm, header rows
# 1.27 mm in from each long edge (22.86 mm apart), pin 22 8.00 mm from the USB
# end, 2.54 mm pitch. The WROOM module overhangs the far end by about 7 mm
# (measured off the same drawing), 18 mm wide, 3.7 mm in from one edge.
DEV_X, DEV_Y = 0.0, 68.0  # USB end on the left edge, lying along the bottom
DEV_L, DEV_W = 62.74, 25.40


class Item:
    def __init__(self, ref, title, group, x, y, w, h, layer, height=1.0, edge=None, note=""):
        self.ref, self.title, self.group = ref, title, group
        self.x, self.y, self.w, self.h = x, y, w, h
        self.layer = layer  # "module": socketed board above the PCB; "pcb": soldered to it; "keepout"
        self.height = height  # mm above the PCB
        self.edge = edge  # which board edge this connector must reach
        self.note = note

    def box(self):
        return self.x, self.y, self.x + self.w, self.y + self.h


def overlap(a, b):
    ax0, ay0, ax1, ay1 = a.box()
    bx0, by0, bx1, by1 = b.box()
    return ax0 < bx1 and bx0 < ax1 and ay0 < by1 and by0 < ay1


def xh(n):  # JST-XH 2.5 mm through-hole header, n ways: length, depth
    return 2.5 * (n - 1) + 4.9, 5.75


def placement():
    it = []
    # --- modules (socketed, tall) ---
    it.append(Item("U1", "ESP32-S3-DevKitC-1", "dev", DEV_X - 1.0, DEV_Y, DEV_L + 1.0, DEV_W, "module", 14,
                   edge="left", note="USB connectors on the left edge (1 mm overhang)"))
    it.append(Item("U1a", "WROOM-1 antenna end", "dev", DEV_X + DEV_L, DEV_Y + 3.7, 7.1, 18.0, "module", 14))
    it.append(Item("U2", "Teensy audio board Rev D", "audio", 63.0, 7.0, 37.0, 35.6, "module", 14,
                   edge="right", note="rows vertical, component side up; the headphone jack sits at the GND/0/VIN end (top left) and points off the top edge"))
    # DIYables W5500 module, 53.34 x 26.67 mm (its Fritzing part), plugged face
    # down into J15. Its header sits 1.77 mm in from the far end and 1.78 mm up
    # from one long edge; the RJ45 jack (16.9 mm long, pointing down here) covers
    # the other end, which hangs fully off the left edge.
    it.append(Item("U7", "W5500 module with RJ45, face down", "eth", -16.9, 34.19, 53.34, 26.67, "module", 15,
                   edge="left", note="DIYables module, face down on J15; the jack end hangs off the left edge"))
    # --- keepout: no copper or parts under the WiFi antenna ---
    it.append(Item("KO", "Antenna keepout (no copper)", "keep", 63.0, 66.0, 17.0, 30.0, "keepout"))

    # --- sockets for the modules (may sit under their own module) ---
    for i, yy in enumerate((DEV_Y + 1.27 - 1.27, DEV_Y + DEV_W - 1.27 - 1.27)):
        it.append(Item("U1s%d" % (i + 1), "1x22 female header", "dev", DEV_X + 8.0 - 1.27, yy,
                       21 * 2.54 + 2.54, 2.54, "pcb", 8.5, note="under U1"))
    ax = 63.0 + (37.0 - 15.24) / 2
    for i, xx in enumerate((ax - 1.27, ax + 15.24 - 1.27)):
        it.append(Item("U2s%d" % (i + 1), "1x14 female header", "audio", xx, 7.0, 2.54, 35.56, "pcb", 8.5,
                       note="under U2"))
    it.append(Item("U7s", "2x5 female header", "eth", 30.86, 47.65, 5.08, 12.7, "pcb", 8.5, note="under U7"))

    # --- under the dev board, between its header rows (SMD, low) ---
    it.append(Item("U4", "PCA8574 in 0x20, SOIC-16", "iox", 12.0, 74.0, 10.0, 7.6, "pcb", 1.75))
    it.append(Item("U3", "PCA8574 out 0x21, SOIC-16", "iox", 28.0, 74.0, 10.0, 7.6, "pcb", 1.75))
    for i, (ref, val) in enumerate((("R1", "4k7 SDA"), ("R2", "4k7 SCL"), ("C4", "100n"), ("C5", "100n"))):
        it.append(Item(ref, val + ", 0805", "iox", 12.0 + i * 6.5, 85.0, 3.2, 1.8, "pcb", 0.6))

    # --- power, top left: 13.8 V comes in on the left edge ---
    it.append(Item("J8", "13.8 V in, 2-way 5.08 mm screw terminal", "pwr", 0.0, 11.0, 8.0, 10.2, "pcb", 10,
                   edge="left"))
    it.append(Item("F1", "1 A polyfuse, 1812", "pwr", 11.0, 12.0, 6.0, 4.0, "pcb", 1.5))
    it.append(Item("D1", "SS34 reverse protection, SMA", "pwr", 19.0, 12.0, 6.5, 3.0, "pcb", 2.3))
    it.append(Item("D2", "SMBJ18A TVS, SMB", "pwr", 19.0, 17.0, 7.0, 4.2, "pcb", 2.4))
    it.append(Item("C1", "47u 35V electrolytic, 6.3 mm", "pwr", 11.0, 19.0, 7.0, 7.0, "pcb", 7.7))
    # The buck (L1 to C2) is laid out pad by pad around U5 in kicad_gen.py (BUCK_AT,
    # BUCK_PADS): these boxes are its courtyards, kept in step by hand.
    it.append(Item("L1", "4.7uH shielded, 4 x 4 mm", "pwr", 26.7, 11.5, 4.6, 4.6, "pcb", 3.0))
    it.append(Item("C6", "2 x 4.7u 50V, 1206", "pwr", 24.55, 6.0, 4.8, 4.7, "pcb", 1.8))
    it.append(Item("C9", "100n 50V, 0805", "pwr", 29.35, 6.6, 2.05, 3.5, "pcb", 0.9))
    it.append(Item("R5", "EN divider, 2 x 0603", "pwr", 21.15, 6.0, 3.25, 4.7, "pcb", 0.6))
    it.append(Item("C7", "10u, 1206", "pwr", 41.0, 23.5, 4.5, 2.5, "pcb", 1.8))
    it.append(Item("C8", "10u for the audio board, 1206", "pwr", 57.0, 14.0, 4.5, 2.5, "pcb", 1.8))
    it.append(Item("U5", "LMR38020F buck, HSOIC-8 with pad", "pwr", 31.45, 6.25, 8.1, 5.5, "pcb", 1.7))
    it.append(Item("R8", "RT 52.3k, 0603", "pwr", 32.0, 11.9, 3.0, 1.55, "pcb", 0.6))
    it.append(Item("R9", "10k sync from GPIO7, 0603", "pwr", 32.0, 13.6, 3.0, 1.55, "pcb", 0.6))
    it.append(Item("C10", "100n boot, 0603", "pwr", 39.55, 6.2, 1.55, 3.05, "pcb", 0.9))
    it.append(Item("L3", "15uH shielded, 6 x 6 mm", "pwr", 41.2, 3.8, 7.1, 6.6, "pcb", 4.5))
    it.append(Item("R3", "FB divider, 2 x 0603", "pwr", 36.3, 11.9, 3.0, 3.25, "pcb", 0.6))
    it.append(Item("C2", "3 x 22u 25V, 1206", "pwr", 41.3, 10.45, 7.2, 4.7, "pcb", 1.8))
    it.append(Item("D3", "SS14 into 5V_DEV, SMA", "pwr", 40.0, 19.0, 6.5, 3.0, "pcb", 2.3))
    it.append(Item("U6", "LD1117-3.3, SOT-223", "pwr", 32.5, 18.2, 7.0, 7.5, "pcb", 1.8))
    it.append(Item("C3", "10u, 1206", "pwr", 26.9, 21.8, 4.5, 2.5, "pcb", 1.8))
    it.append(Item("L2", "Ferrite bead for the audio board, 0805", "pwr", 57.0, 10.0, 3.2, 1.8, "pcb", 1.0))
    it.append(Item("J16", "3V3 from dev board (prototype), 1x2 header + shunt", "pwr", 58.2, 60.8, 2.54, 5.08, "pcb", 8.5))

    # --- cables to the front panel (JST-XH), right side ---
    l7, d = xh(7)
    l4, _ = xh(4)
    it.append(Item("J1", "Display 1, XH 7-way", "disp", 64.0, 46.0, l7, d, "pcb", 7))
    it.append(Item("J2", "Display 2, XH 7-way", "disp", 64.0, 56.0, l7, d, "pcb", 7))
    for i, (ref, name) in enumerate((("J4", "Tuning"), ("J5", "Volume"), ("J6", "RF gain"), ("J7", "Band"))):
        it.append(Item(ref, name + " encoder, XH 4-way", "enc", 86.5 + (i % 2) * 7.0, 45.0 + (i // 2) * 15.0, d, l4, "pcb", 7))
    l12, _ = xh(12)
    it.append(Item("J10", "Spare expander I/O with 3.3 V and GND, XH 12-way", "iox", 12.0, 28.0, l12, d, "pcb", 7))
    return it


def check(items):
    errs = []
    on_pcb = [i for i in items if i.layer == "pcb"]
    modules = [i for i in items if i.layer == "module"]
    ko = [i for i in items if i.layer == "keepout"]
    for i in items:
        x0, y0, x1, y1 = i.box()
        sides = {"left": x0 < 0, "right": x1 > BW, "top": y0 < 0, "bottom": y1 > BH}
        for s, out in sides.items():
            if out and i.edge != s:
                errs.append("%s sticks out of the %s edge" % (i.ref, s))
        if i.edge and not {"left": x0 <= 0, "right": x1 >= BW, "top": y0 <= 0, "bottom": y1 >= BH}[i.edge]:
            errs.append("%s does not reach the %s edge" % (i.ref, i.edge))
    for n, a in enumerate(on_pcb):
        for b in on_pcb[n + 1:]:
            if overlap(a, b):
                errs.append("%s overlaps %s" % (a.ref, b.ref))
    for n, a in enumerate(modules):
        for b in modules[n + 1:]:
            if overlap(a, b) and a.ref[:2] != b.ref[:2]:
                errs.append("%s overlaps %s" % (a.ref, b.ref))
    for m in modules:
        for p in on_pcb:
            if overlap(m, p) and p.height > CLEAR and not p.ref.startswith(m.ref[:2]):
                errs.append("%s (%.1f mm tall) is under %s" % (p.ref, p.height, m.ref))
    for k in ko:
        for p in on_pcb + [m for m in modules if not m.ref.startswith("U1")]:
            if overlap(k, p):
                errs.append("%s is in the antenna keepout" % p.ref)
    for hx, hy in HOLES:
        hole = Item("H", "", "", hx - HOLE_R, hy - HOLE_R, 2 * HOLE_R, 2 * HOLE_R, "pcb")
        for p in on_pcb:
            if overlap(hole, p):
                errs.append("mounting hole at (%.1f, %.1f) hits %s" % (hx, hy, p.ref))
    return errs


COLORS = {"dev": "#1d6b45", "audio": "#c2410c", "eth": "#0a5cff", "pwr": "#7a4fd0", "iox": "#0e7490",
          "disp": "#b45309", "enc": "#be185d", "keep": "#e6261f"}
S = 6.0  # px per mm
PAD = 56


def e(s):
    return html.escape(str(s))


def svg(items):
    W = BW * S + 2 * PAD
    H = BH * S + 2 * PAD
    o = ['<svg viewBox="0 0 %d %d" xmlns="http://www.w3.org/2000/svg" role="img" '
         'aria-label="Parts placed to scale on a 100 by 100 mm board">' % (W, H)]
    X = lambda v: PAD + v * S  # noqa: E731
    o.append('<rect class="board" x="%g" y="%g" width="%g" height="%g" rx="6"/>' % (X(0), X(0), BW * S, BH * S))
    for g in range(10, 100, 10):
        o.append('<line class="grid" x1="%g" y1="%g" x2="%g" y2="%g"/>' % (X(g), X(0), X(g), X(BH)))
        o.append('<line class="grid" x1="%g" y1="%g" x2="%g" y2="%g"/>' % (X(0), X(g), X(BW), X(g)))
    for g in range(0, 101, 20):
        o.append('<text class="tick" x="%g" y="%g" text-anchor="middle">%d</text>' % (X(g), PAD - 10, g))
        o.append('<text class="tick" x="%g" y="%g" text-anchor="end">%d</text>' % (PAD - 8, X(g) + 4, g))
    order = {"keepout": 0, "pcb": 1, "module": 2}
    for i in sorted(items, key=lambda i: order[i.layer]):
        c = COLORS[i.group]
        cls = {"keepout": "ko", "pcb": "part", "module": "mod"}[i.layer]
        o.append('<rect class="%s" style="--c:%s" x="%g" y="%g" width="%g" height="%g"/>'
                 % (cls, c, X(i.x), X(i.y), i.w * S, i.h * S))
        if i.layer == "module" and i.ref in ("U1", "U2", "U7"):
            o.append('<text class="mlabel" style="--c:%s" x="%g" y="%g">%s %s</text>'
                     % (c, X(i.x) + 8 + (12 if i.x < 0 else 0), X(i.y) + 34, e(i.ref), e(i.title)))
        elif i.layer == "keepout":
            o.append('<text class="klabel" x="%g" y="%g" text-anchor="middle">antenna</text>'
                     '<text class="klabel" x="%g" y="%g" text-anchor="middle">keepout</text>'
                     % (X(i.x + i.w / 2), X(i.y + i.h) - 22, X(i.x + i.w / 2), X(i.y + i.h) - 8))
        elif i.layer == "pcb" and not i.ref[2:3] == "s":
            fs = 11 if min(i.w, i.h) >= 4 else 9
            vert = i.h > i.w * 1.5
            cx, cy = X(i.x + i.w / 2), X(i.y + i.h / 2)
            rot = ' transform="rotate(-90 %g %g)"' % (cx, cy) if vert else ""
            o.append('<text class="plabel" style="font-size:%dpx" x="%g" y="%g" text-anchor="middle"%s>%s</text>'
                     % (fs, cx, cy + fs / 3, rot, e(i.ref)))
    for hx, hy in HOLES:
        o.append('<circle class="hole" cx="%g" cy="%g" r="%g"/><circle class="drill" cx="%g" cy="%g" r="%g"/>'
                 % (X(hx), X(hy), HOLE_R * S, X(hx), X(hy), 1.6 * S))
    edges = [("Rear: power, Ethernet, USB", 14, X(50), -90),
             ("Front: headphones, panel cables", W - 14, X(50), 90)]
    for t, x, y, r in edges:
        o.append('<text class="edge" x="%g" y="%g" text-anchor="middle" transform="rotate(%d %g %g)">%s</text>'
                 % (x, y, r, x, y, e(t)))
    o.append("</svg>")
    return "\n".join(o)


def page(items, errs):
    mods = [i for i in items if i.layer == "module"]
    pcb = [i for i in items if i.layer == "pcb"]
    used = sum(max(0, min(i.x + i.w, BW) - max(i.x, 0)) * max(0, min(i.y + i.h, BH) - max(i.y, 0))
               for i in mods if i.ref != "U1a")
    smd_free = sum(i.w * i.h for i in pcb if not any(overlap(i, m) for m in mods))
    stats = [("Board", "100 x 100 mm (15.5 sq in)"),
             ("Under modules", "%.0f%% of the board" % (100 * used / (BW * BH))),
             ("Other parts", "%.0f%% more" % (100 * smd_free / (BW * BH))),
             ("Overlaps", str(len(errs)))]
    stat_html = "".join('<div class="stat"><b>%s</b><span>%s</span></div>' % (e(v), e(k)) for k, v in stats)
    warn = ""
    if errs:
        warn = '<div class="warn"><h2>Does not fit</h2><ul>%s</ul></div>' % "".join("<li>%s</li>" % e(x) for x in errs)
    rows = "".join("<tr><td>%s</td><td>%s</td><td>%.1f x %.1f</td><td>%.1f, %.1f</td><td>%s</td></tr>"
                   % (e(i.ref), e(i.title), i.w, i.h, i.x, i.y, e(i.note or (i.edge and i.edge + " edge") or ""))
                   for i in items if i.ref[2:3] != "s" and i.ref != "U1a")
    return f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>HL2 host PCB placement</title>
<meta name="claude:search" content="To-scale placement sketch of the ESP32-S3 Hermes-Lite 2 host on a 100 by 100 mm PCB: dev board, Teensy audio board, W5500 module, power and connectors, checked for overlaps and edge access.">
<link rel="preconnect" href="https://fonts.googleapis.com">
<link href="https://fonts.googleapis.com/css2?family=Figtree:wght@400;600;800&display=swap" rel="stylesheet">
<style>
:root{{color-scheme:light dark;--bg:light-dark(#fff,#0e1116);--ink:light-dark(#111,#e8eaee);--mute:light-dark(#5b6270,#9aa3b2);--line:light-dark(#d9dce2,#2a303a);--red:#e6261f}}
*{{box-sizing:border-box;min-width:0}}
body{{margin:0;background:var(--bg);color:var(--ink);font:16px/1.55 Figtree,system-ui,sans-serif;overflow-x:clip}}
main{{max-width:1100px;margin:0 auto}}
.band{{padding:clamp(24px,4vw,56px) max(5vw,16px)}}
.alt{{background:light-dark(#f3f4f6,#151a22)}}
h1{{font-size:clamp(32px,5vw,50px);line-height:1.05;font-weight:800;margin:0 0 10px}}
h2{{font-size:24px;margin:0 0 14px}}
p,li{{max-width:72ch}}
.lede{{color:var(--mute)}}
.stats{{display:flex;flex-wrap:wrap;gap:10px 40px;margin:18px 0}}
.stat{{display:flex;flex-direction:column}}.stat b{{font-size:30px;font-weight:800;line-height:1.1}}.stat span{{color:var(--mute);font-size:14px}}
.warn{{border:3px solid var(--red);padding:14px 18px;margin:16px 0}}
.scroll{{overflow-x:auto}}
figure{{margin:0}}
figure svg{{display:block;width:100%;max-width:720px;min-width:520px;height:auto;margin:0 auto}}
figcaption{{color:var(--mute);font-size:14px;margin-top:8px;text-align:center}}
.board{{fill:light-dark(#e9f3ec,#13261b);stroke:light-dark(#1d6b45,#3f9b6b);stroke-width:2}}
.grid{{stroke:light-dark(#cfe0d4,#1f3a2a);stroke-width:1}}
.tick{{fill:var(--mute);font-size:12px}}
.mod{{fill:color-mix(in srgb,var(--c) 14%,transparent);stroke:var(--c);stroke-width:2;stroke-dasharray:7 4}}
.part{{fill:color-mix(in srgb,var(--c) 70%,var(--bg));stroke:var(--c);stroke-width:1}}
.ko{{fill:url(#none);fill:color-mix(in srgb,var(--red) 10%,transparent);stroke:var(--red);stroke-width:1.5;stroke-dasharray:3 3}}
.mlabel{{fill:var(--c);font-size:14px;font-weight:800;stroke:light-dark(#e9f3ec,#13261b);stroke-width:5px;paint-order:stroke;stroke-linejoin:round}}
.plabel{{fill:light-dark(#fff,#0e1116);font-weight:600}}
.klabel{{fill:var(--red);font-size:12px;font-weight:600}}
.hole{{fill:none;stroke:var(--mute);stroke-width:1.5}}.drill{{fill:var(--mute)}}
.edge{{fill:var(--ink);font-size:13px;font-weight:600}}
table{{border-collapse:collapse;width:100%;font-size:14px}}
th,td{{text-align:left;padding:6px 10px;border-bottom:1px solid var(--line);vertical-align:top}}
th{{font-size:12px;text-transform:uppercase;letter-spacing:.05em;color:var(--mute)}}
td:nth-child(3),td:nth-child(4){{white-space:nowrap;font-variant-numeric:tabular-nums}}
@media print{{.band{{padding:12px 0}}figure svg{{min-width:0;max-height:6.5in}}.alt{{background:none}}}}
</style>
</head>
<body>
<main>
<section class="band">
<h1>HL2 host on a 100 x 100 mm PCB</h1>
<p class="lede">Every part drawn to scale, to check the fit before laying the board out in KiCad. Connectors to the outside world sit on the rear (left) edge; the cables to the front panel are on the right, and the headphone jack points off the top edge.</p>
<div class="stats">{stat_html}</div>
{warn}
</section>
<section class="band alt">
<div class="scroll"><figure>
{svg(items)}
<figcaption>Dashed outlines are socketed modules standing 8.5 mm above the board; solid blocks are soldered to it. The SMD expanders sit under the dev board, between its header rows. Grid: 10 mm. Holes: M3.</figcaption>
</figure></div>
</section>
<section class="band">
<h2>Parts</h2>
<div class="scroll"><table>
<thead><tr><th>Ref</th><th>Part</th><th>Size, mm</th><th>At, mm</th><th>Note</th></tr></thead>
<tbody>{rows}</tbody>
</table></div>
</section>
<section class="band alt">
<h2>Assumptions</h2>
<ul>
<li>Dev board: Espressif's v1.0 PCB drawing gives 62.74 x 25.40 mm, header rows 22.86 mm (0.9") apart, pin 22 8.00 mm from the USB end. The WROOM module overhangs the far end by about 7 mm, which puts its antenna mid-board, so there's a no-copper keepout under it.</li>
<li>Teensy audio board Rev D: about 37 x 35.6 mm (retailer figure), pins on the Teensy 4.0 footprint (two rows of 14, 0.6" apart). The headphone jack is at the GND / 0 / VIN end of the rows, past the 0-12 row, opening outward (PJRC's Rev D photos). Plugged in component side up, that end is at the top: the jack points off the top edge.</li>
<li>W5500 module: the common blue module with an RJ45 jack and a 2 x 5 header, about 55 x 28 mm (third-party figure). Measure yours.</li>
<li>Power parts follow docs/power.html. They and the passives are SMD where they're easy to hand-solder: SOIC-16, HSOIC-8, SOT-223, SMA, 0603 to 1210. U5's thermal pad needs a via or two to the ground plane: solder it with hot air, or through a hole drilled under it. Only the screw terminal and the headers are through-hole.</li>
<li>R9 carries the buck's sync clock from GPIO7 on the dev board to U5's RT/SYNC pin. Run that trace over unbroken ground and away from the audio board.</li>
<li>Displays and encoders sit on the front panel, on JST-XH cables. J10 brings out the spare expander pins, with 3.3 V and two grounds.</li>
</ul>
</section>
</main>
</body>
</html>
"""


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--check", action="store_true", help="fail if the page is stale or parts overlap")
    a = ap.parse_args()
    items = placement()
    errs = check(items)
    for x in errs:
        print("placement error:", x, file=sys.stderr)
    text = page(items, errs)
    if a.check:
        if not OUT.exists() or OUT.read_text() != text:
            print(f"{OUT.relative_to(ROOT)} is out of date: run python3 -I tools/pcb_placement.py", file=sys.stderr)
            return 1
        return 1 if errs else 0
    OUT.write_text(text)
    print(f"wrote {OUT.relative_to(ROOT)}: {len(items)} items, {len(errs)} errors")
    return 1 if errs else 0


if __name__ == "__main__":
    sys.exit(main())

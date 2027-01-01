#!/usr/bin/env python3
"""Schematic of the HL2 host's power supply: 13.8 V station supply to the
5 V and 3.3 V rails, with the parts list and a current budget.
Writes hl2host/docs/power.html.

    python3 -I tools/power_page.py           # rewrite the page
    python3 -I tools/power_page.py --check   # fail if the page is stale

The reference designators match tools/pcb_placement.py.
"""

import argparse
import html
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT = ROOT / "hl2host" / "docs" / "power.html"

# (ref, value, package, why)
PARTS = [
    ("J8", "2-way screw terminal, 5.08 mm", "through-hole", "13.8 V from the station supply."),
    ("F1", "Polyfuse, 1 A hold, 24 V or more", "1812", "Trips near 2 A. The board draws about 0.3 A at 13.8 V, so start-up surges don't trip it."),
    ("D1", "SS34 Schottky, 3 A 40 V", "SMA", "Reverse-polarity protection: a reversed supply sees an open circuit. Drops about 0.4 V."),
    ("D2", "SMBJ18A TVS, 600 W", "SMB", "Clamps spikes on the 13.8 V line. Stands off 18 V, so a supply running at 15 V never trips it; clamps at about 29 V, far below U5's 80 V rating, and below C1's 35 V."),
    ("C1", "47 uF 35 V aluminium electrolytic", "6.3 mm SMD can", "Bulk input cap. Its resistance damps the L1 filter and soaks up the spike when the supply is plugged in hot."),
    ("L1", "4.7 uH shielded, 1 A or more", "4 x 4 mm", "With C1 and C6, keeps the buck's switching noise off the station supply that the radio shares."),
    ("C6", "2 x 4.7 uF 50 V ceramic, X7R", "1206", "Buck input caps, rated twice the input as TI asks. Right at U5's VIN and GND pins: this loop carries the sharp switching edges, so keep it tiny."),
    ("C9", "100 nF 50 V ceramic, X7R", "0603", "High-frequency input bypass, closest of all to U5's pins."),
    ("R5, R6", "100 k / 17.4 k, 1%", "0603", "EN divider: U5 starts at 8.4 V and stops below 7.4 V, so a sagging supply shuts it down cleanly. Keeps EN under VIN, as the datasheet requires."),
    ("U5", "TI LMR38020FDDAR", "HSOIC-8 with thermal pad", "Synchronous buck, 4.2-80 V in, 2 A. The F version runs forced PWM down to no load (no pulse skipping, so its spectrum is one line and its harmonics) and has no spread spectrum. Its RT/SYNC pin locks to a clock from 300 kHz to 2.1 MHz, and falls back to R8's frequency if the clock stops. PG (pin 6) is left open."),
    ("R8", "52.3 k, 1%", "0603", "RT: 500 kHz when no clock arrives, from TI's table. The pin must never float or be grounded."),
    ("R9", "10 k", "0603", "Sync clock from GPIO7. The ESP32's pin is an input until the firmware starts the clock, so R8 alone sets the frequency through boot. In sync mode RT/SYNC is high impedance, so the clock reaches it at about 3.3 V x 52.3k / 62.3k = 2.8 V, above the 2.0 V threshold. 10 k (not 1 k) keeps any current into the ESP32 while it is still unpowered small. Leave R9 off to run at 500 kHz always."),
    ("C10", "100 nF 16 V ceramic", "0603", "Bootstrap cap, BOOT to SW."),
    ("L3", "15 uH shielded, 2 A saturation or more", "about 6 x 6 mm", "TI's value for 5 V out. Ripple about 0.42 A at 500 kHz and 0.53 A at the lowest clock the firmware uses (400 kHz). Shielded keeps its field off the board."),
    ("R3, R4", "100 k / 24.9 k, 1%", "0603", "Feedback divider from TI's table: 1.0 V x (1 + 100/24.9) = 5.02 V."),
    ("C2", "3 x 22 uF 25 V ceramic, X7R", "1206", "5 V output caps, as TI recommends for 5 V out. 25 V parts keep their capacitance at 5 V."),
    ("R7, C11", "2.2 ohm + 470 pF (fit only if needed)", "0603", "Optional snubber, SW to GND, to tame ringing on the switch node if a scope or the receiver shows it."),
    ("D3", "SS14 Schottky, 1 A 40 V", "SMA", "Feeds the dev board's 5V pin. When USB is plugged in, it stops the USB port's 5 V from back-feeding our rail, and the other way round."),
    ("C7", "10 uF 10 V ceramic", "1206", "LDO input cap."),
    ("U6", "LD1117S33 (or AP7361C-33E)", "SOT-223", "3.3 V for everything except the ESP32, which has its own regulator on the dev board. SOT-223 spreads the 0.5 W into the board's copper."),
    ("C3", "10 uF 10 V ceramic", "1206", "LDO output cap. The LD1117 needs at least 10 uF to stay stable."),
    ("L2", "Ferrite bead, 600 ohm at 100 MHz, 1 A", "0805", "Keeps display and Ethernet hash out of the audio board's supply."),
    ("C8", "10 uF 10 V ceramic", "1206", "Audio board supply cap, next to its 3.3V pin."),
]

# (load, rail, typical mA, peak mA)
BUDGET = [
    ("W5500 Ethernet, 100 Mbit link", "3.3 V", 130, 150),
    ("Two GC9A01 displays with backlights", "3.3 V", 50, 70),
    ("Teensy audio board, headphones", "3.3 V", 25, 60),
    ("Expanders and I2C pull-ups", "3.3 V", 3, 5),
    ("ESP32-S3 dev board (its own 3.3 V regulator)", "5 V", 120, 400),
]


def e(s):
    return html.escape(str(s))


class Svg:
    def __init__(self):
        self.o = []

    def add(self, s):
        self.o.append(s)

    def wire(self, *pts):
        self.add('<polyline class="w" points="%s"/>' % " ".join("%g,%g" % p for p in pts))

    def dot(self, x, y):
        self.add('<circle class="dot" cx="%g" cy="%g" r="4"/>' % (x, y))

    def text(self, x, y, s, cls="lbl", anchor="middle"):
        self.add('<text class="%s" x="%g" y="%g" text-anchor="%s">%s</text>' % (cls, x, y, anchor, e(s)))

    def ref(self, x, y, ref, val, anchor="middle"):
        self.text(x, y, ref, "ref", anchor)
        self.text(x, y + 16, val, "val", anchor)

    def gnd(self, x, y):
        self.add('<path class="w" d="M%g %gh-12M%g %gh-8M%g %gh-4" transform="translate(0 0)"/>'
                 % (x + 6, y, x + 4, y + 5, x + 2, y + 10))

    # Two-terminal parts, horizontal from (x, y) to (x + 60, y)
    def fuse_h(self, x, y):
        self.wire((x, y), (x + 14, y))
        self.add('<rect class="sym" x="%g" y="%g" width="32" height="14" rx="2"/>' % (x + 14, y - 7))
        self.wire((x + 14, y), (x + 46, y))
        self.wire((x + 46, y), (x + 60, y))

    def diode_h(self, x, y):  # anode left
        self.wire((x, y), (x + 20, y))
        self.add('<path class="sym fill" d="M%g %gL%g %gL%g %gZ"/>' % (x + 20, y - 10, x + 20, y + 10, x + 38, y))
        self.wire((x + 39, y - 10), (x + 39, y + 10))
        self.wire((x + 39, y), (x + 60, y))

    def coil_h(self, x, y):
        self.wire((x, y), (x + 10, y))
        d = "M%g %g" % (x + 10, y) + "".join("a5 5 0 0 1 10 0" for _ in range(4))
        self.add('<path class="w" d="%s"/>' % d)
        self.wire((x + 50, y), (x + 60, y))

    def res_h(self, x, y):
        self.wire((x, y), (x + 12, y))
        self.add('<rect class="sym" x="%g" y="%g" width="36" height="12" rx="2"/>' % (x + 12, y - 6))
        self.wire((x + 48, y), (x + 60, y))

    def bead_h(self, x, y):
        self.wire((x, y), (x + 16, y))
        self.add('<rect class="sym fill" x="%g" y="%g" width="28" height="12" rx="3"/>' % (x + 16, y - 6))
        self.wire((x + 44, y), (x + 60, y))

    # Vertical parts from (x, y) down to (x, y2), top lead to the rail
    def cap_v(self, x, y, y2, polar=False):
        m = (y + y2) / 2
        self.wire((x, y), (x, m - 4))
        self.wire((x - 14, m - 4), (x + 14, m - 4))
        if polar:
            self.add('<path class="w" d="M%g %gq14 8 28 0"/>' % (x - 14, m + 6))
            self.text(x + 20, m - 8, "+", "val")
        else:
            self.wire((x - 14, m + 4), (x + 14, m + 4))
        self.wire((x, m + 4 + (2 if polar else 0)), (x, y2))

    def res_v(self, x, y, y2):
        m = (y + y2) / 2
        self.wire((x, y), (x, m - 18))
        self.add('<rect class="sym" x="%g" y="%g" width="12" height="36" rx="2"/>' % (x - 6, m - 18))
        self.wire((x, m + 18), (x, y2))

    def tvs_v(self, x, y, y2):  # cathode up
        m = (y + y2) / 2
        self.wire((x, y), (x, m - 9))
        self.add('<path class="sym fill" d="M%g %gL%g %gL%g %gZ"/>' % (x - 10, m + 9, x + 10, m + 9, x, m - 9))
        self.add('<path class="w" d="M%g %gh-6v4M%g %gh6v-4"/>' % (x - 4, m - 9, x + 4, m - 9))
        self.wire((x - 4, m - 9), (x + 4, m - 9))
        self.wire((x, m + 9), (x, y2))

    def ic(self, x, y, w, h, name, pins):
        self.add('<rect class="sym ic" x="%g" y="%g" width="%g" height="%g" rx="4"/>' % (x, y, w, h))
        self.text(x + w / 2, y + h / 2 + 2, name, "ic")
        for px, py, label, anchor in pins:
            self.text(px, py, label, "pin", anchor)


def schematic():
    s = Svg()
    T, G = 150, 390  # main line, ground rail
    M = (T + G) / 2
    # J8
    s.add('<rect class="sym ic" x="20" y="%g" width="44" height="%g" rx="4"/>' % (T - 20, G - T + 40))
    s.text(42, T - 30, "J8", "ref")
    s.text(42, T + 5, "+", "pin")
    s.text(42, G + 5, "\u2212", "pin")
    s.text(42, M - 6, "13.8 V", "val")
    s.text(42, M + 10, "in", "val")
    s.wire((64, T), (100, T))
    s.wire((64, G), (1700, G))
    s.fuse_h(100, T)
    s.ref(130, T - 40, "F1", "1 A")
    s.wire((160, T), (190, T))
    s.diode_h(190, T)
    s.ref(220, T - 40, "D1", "SS34")
    s.wire((250, T), (400, T))
    s.text(325, T - 10, "VIN", "net")
    s.dot(290, T)
    s.tvs_v(290, T, G)
    s.ref(276, M + 30, "D2", "SMBJ18A", "end")
    s.dot(290, G)
    s.dot(360, T)
    s.cap_v(360, T, G, polar=True)
    s.ref(376, M - 64, "C1", "47\u00b5 35V", "start")
    s.dot(360, G)
    s.coil_h(400, T)
    s.ref(430, T - 40, "L1", "4.7\u00b5H")
    s.wire((460, T), (640, T))
    for x, ref, val in ((500, "C6", "2\u00d74.7\u00b5 50V"), (550, "C9", "100n")):
        s.dot(x, T)
        s.cap_v(x, T, G)
        s.dot(x, G)
    s.ref(482, M - 30, "C6", "2\u00d74.7\u00b5", "end")
    s.text(482, M + 2, "50V", "val", "end")
    s.ref(544, G - 36, "C9", "100n", "end")
    # EN divider
    s.dot(600, T)
    s.res_v(600, T, T + 100)
    s.ref(586, T + 40, "R5", "100k", "end")
    s.dot(600, T + 100)
    s.res_v(600, T + 100, G)
    s.ref(586, T + 170, "R6", "17.4k", "end")
    s.dot(600, G)
    s.wire((600, T + 100), (620, T + 100), (620, T + 60), (640, T + 60))
    # U5
    s.ic(640, T - 30, 130, 120, "LMR38020F", [(648, T + 5, "3 VIN", "start"), (648, T + 65, "2 EN", "start"),
                                             (762, T + 5, "SW 8", "end"), (762, T + 65, "FB 5", "end"),
                                             (668, T + 82, "GND 1", "middle"), (762, T + 82, "RT/SYNC 4", "end"),
                                             (740, T - 16, "BOOT 7", "middle")])
    s.text(705, T - 92, "U5  forced PWM, clocked by the ESP32", "ref")
    s.wire((668, T + 90), (668, G))
    s.dot(668, G)
    # RT resistor and the sync clock from GPIO7
    y = T + 130
    s.wire((745, T + 90), (745, y))
    s.dot(745, y)
    s.res_v(745, y, G)
    s.ref(731, y + 60, "R8", "52.3k", "end")
    s.dot(745, G)
    s.res_h(745, y)
    s.ref(775, y - 30, "R9", "10k")
    s.add('<circle class="sym" cx="%g" cy="%g" r="4"/>' % (809, y))
    s.text(818, y + 5, "GPIO7 sync", "out", "start")
    # bootstrap cap from CB (top) to SW
    s.wire((740, T - 30), (740, T - 50), (800, T - 50))
    s.wire((800, T - 50), (800, T - 39))
    s.wire((786, T - 39), (814, T - 39))
    s.wire((786, T - 31), (814, T - 31))
    s.wire((800, T - 31), (800, T))
    s.text(770, T - 58, "C10 100n", "val", "middle")
    s.wire((770, T), (830, T))
    s.dot(800, T)
    s.text(806, T + 16, "SW", "net", "start")
    s.coil_h(830, T)
    s.ref(860, T - 40, "L3", "15\u00b5H")
    s.wire((890, T), (1110, T))
    s.text(1000, T - 10, "5V", "net")
    # feedback divider
    s.dot(940, T)
    s.res_v(940, T, T + 60)
    s.ref(954, T + 30, "R3", "100k", "start")
    s.dot(940, T + 60)
    s.wire((770, T + 60), (940, T + 60))
    s.res_v(940, T + 60, G)
    s.ref(954, T + 170, "R4", "24.9k", "start")
    s.dot(940, G)
    s.dot(1020, T)
    s.cap_v(1020, T, G)
    s.ref(1038, M + 20, "C2", "3\u00d722\u00b5", "start")
    s.text(1038, M + 52, "25V", "val", "start")
    s.dot(1020, G)
    # D3 up to the dev board
    s.dot(1070, T)
    s.wire((1070, T), (1070, 46), (1100, 46))
    s.diode_h(1100, 46)
    s.ref(1130, 14, "D3", "SS14")
    s.wire((1160, 46), (1190, 46))
    s.text(1196, 50, "5V_DEV \u2192 dev board 5V pin", "out", "start")
    s.dot(1110, T)
    s.cap_v(1110, T, G)
    s.ref(1128, M - 30, "C7", "10\u00b5", "start")
    s.dot(1110, G)
    s.wire((1110, T), (1160, T))
    s.ic(1160, T - 30, 120, 100, "LD1117S33", [(1168, T + 5, "3 IN", "start"), (1272, T + 5, "OUT 2", "end"),
                                              (1220, T + 62, "1 GND", "middle")])
    s.text(1220, T - 40, "U6", "ref")
    s.wire((1220, T + 70), (1220, G))
    s.dot(1220, G)
    s.wire((1280, T), (1540, T))
    s.text(1500, T - 10, "3V3", "net")
    s.dot(1340, T)
    s.cap_v(1340, T, G)
    s.ref(1358, M - 30, "C3", "10\u00b5", "start")
    s.dot(1340, G)
    s.text(1546, T - 4, "\u2192 W5500, displays,", "out", "start")
    s.text(1546, T + 12, "expanders, I2C pull-ups", "out", "start")
    s.dot(1430, T)
    s.wire((1430, T), (1430, 80), (1460, 80))
    s.bead_h(1460, 80)
    s.ref(1490, 48, "L2", "600\u03a9 bead")
    s.wire((1520, 80), (1550, 80))
    s.dot(1550, 80)
    s.cap_v(1550, 80, 120)
    s.gnd(1550, 120)
    s.text(1564, 108, "C8 10\u00b5", "val", "start")
    s.wire((1550, 80), (1580, 80))
    s.text(1586, 84, "\u2192 audio board 3.3V", "out", "start")
    s.text(1706, G + 5, "GND", "net", "start")
    s.gnd(820, G + 18)
    s.wire((820, G), (820, G + 18))
    return ('<svg viewBox="0 0 1780 430" xmlns="http://www.w3.org/2000/svg" role="img" '
            'aria-label="Power supply schematic from 13.8 V in to the 5 V and 3.3 V rails">'
            + "\n".join(s.o) + "</svg>")


def page():
    parts = "".join("<tr><td>%s</td><td>%s</td><td>%s</td><td>%s</td></tr>" % tuple(map(e, p)) for p in PARTS)
    t33 = sum(b[2] for b in BUDGET if b[1] == "3.3 V")
    p33 = sum(b[3] for b in BUDGET if b[1] == "3.3 V")
    t5 = t33 + sum(b[2] for b in BUDGET if b[1] == "5 V")
    p5 = p33 + sum(b[3] for b in BUDGET if b[1] == "5 V")
    vin = 13.8 - 0.4
    i_in = 5.0 * p5 / 0.88 / vin
    ldo_w = (5.0 - 3.3) * p33 / 1000
    budget = "".join("<tr><td>%s</td><td>%s</td><td>%d</td><td>%d</td></tr>" % (e(a), e(b), c, d)
                     for a, b, c, d in BUDGET)
    budget += ("<tr class='sum'><td>3.3 V rail, through U6</td><td>3.3 V</td><td>%d</td><td>%d</td></tr>"
               "<tr class='sum'><td>5 V rail, from U5 (includes the 3.3 V rail)</td><td>5 V</td><td>%d</td><td>%d</td></tr>"
               % (t33, p33, t5, p5))
    stats = [("%d mA" % p5, "5 V peak, of U5's 2000"), ("%d mA" % p33, "3.3 V peak, of U6's 800"),
             ("%.1f W" % ldo_w, "heat in U6 at peak"), ("%.2f A" % (i_in / 1000), "from 13.8 V at peak")]
    stat_html = "".join('<div class="stat"><b>%s</b><span>%s</span></div>' % (e(v), e(k)) for v, k in stats)
    return f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>HL2 host power supply</title>
<meta name="claude:search" content="Power supply schematic for the ESP32-S3 Hermes-Lite 2 host: 13.8 V station supply through fuse, reverse protection, TVS and LC filter to an LMR38020 forced-PWM 5 V buck clocked by the ESP32 and an LD1117 3.3 V regulator, with the parts list and current budget.">
<link rel="preconnect" href="https://fonts.googleapis.com">
<link href="https://fonts.googleapis.com/css2?family=Figtree:wght@400;600;800&display=swap" rel="stylesheet">
<style>
:root{{color-scheme:light dark;--bg:light-dark(#fff,#0e1116);--ink:light-dark(#111,#e8eaee);--mute:light-dark(#5b6270,#9aa3b2);--line:light-dark(#d9dce2,#2a303a);
--wire:light-dark(#1f2937,#cbd5e1);--acc:#7a4fd0;--net:light-dark(#0a5cff,#6ea0ff)}}
*{{box-sizing:border-box;min-width:0}}
body{{margin:0;background:var(--bg);color:var(--ink);font:16px/1.55 Figtree,system-ui,sans-serif;overflow-x:clip}}
main{{max-width:1240px;margin:0 auto}}
.wide{{width:min(1760px,100vw);margin-left:calc(50% - min(880px,50vw))}}
.band{{padding:clamp(24px,4vw,56px) max(5vw,16px)}}
.alt{{background:light-dark(#f3f4f6,#151a22)}}
h1{{font-size:clamp(32px,5vw,50px);line-height:1.05;font-weight:800;margin:0 0 10px}}
h2{{font-size:24px;margin:0 0 14px}}
p,li{{max-width:72ch}}
.lede{{color:var(--mute)}}
.stats{{display:flex;flex-wrap:wrap;gap:10px 40px;margin:18px 0}}
.stat{{display:flex;flex-direction:column}}.stat b{{font-size:30px;font-weight:800;line-height:1.1}}.stat span{{color:var(--mute);font-size:14px}}
.scroll{{overflow-x:auto}}
figure{{margin:0}}
figure svg{{display:block;width:100%;min-width:900px;height:auto}}
figcaption{{color:var(--mute);font-size:14px;margin-top:8px}}
.w{{fill:none;stroke:var(--wire);stroke-width:2;stroke-linejoin:round;stroke-linecap:round}}
.sym{{fill:var(--bg);stroke:var(--wire);stroke-width:2}}.sym.fill{{fill:var(--wire)}}
.ic{{fill:color-mix(in srgb,var(--acc) 10%,var(--bg));stroke:var(--acc)}}
.dot{{fill:var(--wire)}}
text{{font-family:Figtree,system-ui,sans-serif}}
.ref{{fill:var(--ink);font-size:18px;font-weight:800}}
.val{{fill:var(--mute);font-size:15px}}
.pin{{fill:var(--mute);font-size:13px}}
.ic{{font-size:15px;font-weight:600}}text.ic{{fill:var(--acc);stroke:none}}
.net{{fill:var(--net);font-size:15px;font-weight:600}}
.out{{fill:var(--ink);font-size:16px;font-weight:600}}
table{{border-collapse:collapse;width:100%;font-size:14px}}
th,td{{text-align:left;padding:6px 10px;border-bottom:1px solid var(--line);vertical-align:top}}
th{{font-size:12px;text-transform:uppercase;letter-spacing:.05em;color:var(--mute)}}
td:first-child{{font-weight:600;white-space:nowrap}}
tr.sum td{{font-weight:800}}
.num td:nth-child(3),.num td:nth-child(4),.num th:nth-child(3),.num th:nth-child(4){{text-align:right;font-variant-numeric:tabular-nums}}
@media print{{.band{{padding:12px 0}}figure svg{{min-width:0}}.alt{{background:none}}}}
</style>
</head>
<body>
<main>
<section class="band">
<h1>Power supply</h1>
<p class="lede">From the 13.8 V station supply to a 5 V rail for the dev board and a separate 3.3 V rail for everything else. All grounds are common.</p>
<div class="stats">{stat_html}</div>
</section>
<section class="band alt wide">
<div class="scroll"><figure>
{schematic()}
<figcaption>Protection first (fuse, reverse diode, TVS), then an LC filter so the buck's noise stays off the shared station supply, then the forced-PWM 5 V buck, clocked from GPIO7 so its harmonics stay off the dial, and the 3.3 V LDO. The audio board gets its 3.3 V through its own ferrite bead.</figcaption>
</figure></div>
</section>
<section class="band">
<h2>Parts</h2>
<div class="scroll"><table>
<thead><tr><th>Ref</th><th>Part</th><th>Package</th><th>Why</th></tr></thead>
<tbody>{parts}</tbody>
</table></div>
</section>
<section class="band alt">
<h2>Current budget</h2>
<p>Estimates from datasheet typicals. The peaks don't all happen at once, so the totals are a ceiling.</p>
<div class="scroll"><table class="num">
<thead><tr><th>Load</th><th>Rail</th><th>Typical mA</th><th>Peak mA</th></tr></thead>
<tbody>{budget}</tbody>
</table></div>
</section>
<section class="band">
<h2>Notes</h2>
<ul>
<li>The dev board's own 3V3 pins reach our 3.3 V rail only through a shunt on J16, for the prototype build with the power section unfitted: USB then powers everything, the dev board's regulator feeding our rail. Never fit that shunt with U6 fitted: two regulators driving one rail fight each other.</li>
<li>With only USB plugged in, the ESP32 runs but our 3.3 V rail is off. Its pins can then feed the unpowered chips through their protection diodes. Flashing alone is fine (the firmware isn't driving the pins yet), but run the firmware with 13.8 V connected.</li>
<li>Never ground the headphone jack's sleeve: the audio board's output is capless and its sleeve sits at about 1.6 V.</li>
<li>The ESP32 clocks U5 at 40 MHz / N, N from 40 to 100 (1 MHz down to 400 kHz). The LEDC makes it from the crystal-locked 80 MHz with a whole-number divider, so there is no jitter: each harmonic is one exact line, at a frequency the firmware knows.</li>
<li>As you tune, the firmware keeps the nearest harmonic at least 30 kHz from the dial, outside the HL2's 48 kHz receive window. When it has to move the clock it picks one that puts the nearest harmonic 100 kHz clear, as close to 500 kHz as it can, so small tuning steps don't move it again. Across 20 m it changes once. Turn it on with HL2_BUCK_SYNC in menuconfig (buck_sync.c, buck_plan.c).</li>
<li>One spot can't be cleared: every 40 MHz / N has a harmonic at 40 MHz, where the ESP32's crystal already sits. That's outside the HL2's bands.</li>
<li>Without the clock (option off, ESP32 in reset or being flashed) R8 sets about 500 kHz: 430 to 650 kHz across parts and temperature, per the datasheet. The firmware only ever runs the pin as the clock or as an input; held steadily low through R9 it would act as a 10 k RT and push U5 to about 3 MHz (8.4 k for RT in TI's equation 2), above its 2.2 MHz range.</li>
<li>Keep U5, L3 and the caps in one corner, on a solid ground plane, away from the antenna and the audio board. Most of a buck's noise comes from layout, not the chip.</li>
<li>D1 costs 0.4 V and about 0.1 W. A P-channel MOSFET in its place drops almost nothing, at the cost of one more part (a gate resistor and zener).</li>
<li>U5 isn't a heat problem: at the 685 mA peak it loses about 0.3 W. Solder its thermal pad to ground with a few vias. U6 burns {ldo_w:.1f} W at peak; give its tab a few square centimetres of copper.</li>
</ul>
</section>
</main>
</body>
</html>
"""


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--check", action="store_true", help="fail if the page is stale")
    a = ap.parse_args()
    text = page()
    if a.check:
        if not OUT.exists() or OUT.read_text() != text:
            print(f"{OUT.relative_to(ROOT)} is out of date: run python3 -I tools/power_page.py", file=sys.stderr)
            return 1
        return 0
    OUT.write_text(text)
    print(f"wrote {OUT.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

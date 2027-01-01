#!/usr/bin/env python3
"""Bill of materials for hl2host.kicad_pcb, from the same netlist as the board.

Writes hl2host/kicad/bom.csv and hl2host/kicad/BOM.md. Each line is marked for
the two builds:

  full       13.8 V in, through the buck and LDO (the finished radio)
  prototype  the power section left off: USB powers the dev board, and a
             shunt on J16 lets its regulator feed our 3.3 V rail

    python3 tools/kicad_bom.py
"""

import csv
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).parent))
import kicad_gen  # noqa: E402

OUT = pathlib.Path(__file__).resolve().parent.parent / "hl2host" / "kicad"

# What each part is, in words a buyer can search for.
WHAT = {
    "J11": "female header 1x22, 2.54 mm", "J12": "female header 1x22, 2.54 mm",
    "J13": "female header 1x14, 2.54 mm", "J14": "female header 1x14, 2.54 mm",
    "J15": "female header 2x5, 2.54 mm",
    "J16": "male header 1x2, 2.54 mm, plus a shunt",
    "J1": "2x13 shrouded IDC box header, 2.54 mm, vertical",
    "J10": "JST XH B12B-XH-A, 12-way",
    "J8": "terminal block 2-way, 5.08 mm (Phoenix MKDS 1,5/2-5,08)",
    "U3": "PCA8574D (or PCF8574T) I2C I/O expander, SOIC-16W", "U4": "PCA8574D (or PCF8574T) I2C I/O expander, SOIC-16W",
    "U5": "TI LMR38020FDDAR buck, forced PWM, SO PowerPAD-8",
    "U6": "LD1117S33 3.3 V LDO, SOT-223",
    "F1": "polyfuse, 1 A hold, 1812", "D1": "SS34 Schottky, 3 A 40 V, SMA",
    "D2": "SMBJ18A TVS, SMB", "D3": "SS14 Schottky, 1 A 40 V, SMA",
    "L1": "4.7 uH shielded, 4 x 4 mm (Taiyo Yuden MD-4040)",
    "L2": "ferrite bead 600 ohm at 100 MHz, 0805",
    "L3": "15 uH shielded, 6 x 6 mm (Bourns SRN6045TA)",
    "C1": "47 uF 35 V aluminium electrolytic, 6.3 x 7.7 mm SMD",
}

# Fitted in the prototype build; everything else is the power section.
PROTOTYPE = {"J1", "J10", "J11", "J12", "J13", "J14", "J15", "J16",
             "U3", "U4", "R1", "R2", "C4", "C5", "L2", "C8"}
PROTOTYPE_ONLY = {"J16"}  # not needed in the full build (a fitted header is harmless; a fitted shunt is not)

# Bought and plugged in, not soldered to the board.
OFF_BOARD = [
    ("U1", "ESP32-S3-DevKitC-1 N16R8 dev board (or clone)", "J11, J12"),
    ("U2", "PJRC Teensy Audio Adaptor Rev D (SGTL5000), with male headers", "J13, J14"),
    ("U7", "W5500 Ethernet module with 2x5 header (DIYables-style)", "plugs face down into J15"),
    ("DS1, DS2", "GC9A01 1.28 in round display module, 7-pin", "front panel board"),
    ("DS3", "2.8 in 240x320 SPI display, ILI9341 with XPT2046 touch, 14-pin", "front panel board"),
    ("ENC1-3", "EC11 rotary encoder with push switch (tuning, volume, menu)", "front panel board"),
    ("", "Front panel board (to be designed), with its own 2x13 header", "J1, 26-way ribbon"),
    ("", "26-way 1.27 mm ribbon cable with two 2x13 IDC sockets, under 20 cm", "J1"),
    ("", "JST XH 12-way housing and crimped leads for J10", ""),
    ("", "M3 screws and standoffs, 4 (holes H1-H4)", ""),
]


def kind(ref):
    if ref[0] == "J":
        return "through-hole"
    return "SMD"


def rows():
    out = []
    for p in kicad_gen.netlist():
        if p.ref.startswith("H"):
            continue
        fp = p.fp.split(":")[-1]
        out.append({
            "ref": p.ref,
            "value": p.value,
            "part": WHAT.get(p.ref, "%s %s" % ({"R": "resistor", "C": "capacitor"}.get(p.ref[0], ""), p.value)).strip(),
            "footprint": fp,
            "mount": kind(p.ref),
            "full": "no" if p.ref in PROTOTYPE_ONLY else "yes",
            "prototype": "yes" if p.ref in PROTOTYPE else "no",
        })
    order = {"J": 0, "U": 1, "D": 2, "F": 3, "L": 4, "C": 5, "R": 6}
    out.sort(key=lambda r: (order.get(r["ref"][0], 9), int("".join(c for c in r["ref"] if c.isdigit()) or 0)))
    return out


def grouped(rs):
    g = {}
    for r in rs:
        k = (r["part"], r["footprint"], r["mount"], r["full"], r["prototype"])
        g.setdefault(k, []).append(r["ref"])
    return [(refs, *k) for k, refs in g.items()]


def main():
    rs = rows()
    with open(OUT / "bom.csv", "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["References", "Qty", "Part", "Footprint", "Mount", "Full build", "Prototype"])
        for refs, part, fp, mount, full, proto in grouped(rs):
            w.writerow([" ".join(refs), len(refs), part, fp, mount, full, proto])

    proto = [r for r in rs if r["prototype"] == "yes"]
    lines = [
        "# Bill of materials",
        "",
        "Generated from the board's netlist by `tools/kicad_bom.py`; also as",
        "[bom.csv](bom.csv). Two builds:",
        "",
        "- **Prototype**: the power section is left off. USB into the dev board",
        "  powers everything: the dev board's own 3.3 V regulator feeds our 3.3 V",
        "  rail through a shunt on J16. %d parts, %d of them SMD." % (len(proto), sum(r["mount"] == "SMD" for r in proto)),
        "- **Full**: 13.8 V in through the fuse, filter, buck (5 V) and LDO",
        "  (3.3 V). %d parts. **Take the shunt off J16**: with U6 fitted it would" % sum(r["full"] == "yes" for r in rs),
        "  put two regulators on one rail.",
        "",
        "Prototype limits: USB supplies about 450 mA at peak with the W5500 and",
        "WiFi off, within a USB 2.0 port's 500 mA; with WiFi transmitting it can",
        "peak near 700 mA, which many ports and powered hubs give but the spec",
        "doesn't promise. The dev board's regulator is a 1117-type LDO.",
        "",
        "JLCPCB assembly files are in jlcpcb/ (tools/kicad_jlc.py): a parts list",
        "per build with LCSC numbers, and a placement file. Upload bom_prototype.csv",
        "or bom_full.csv with cpl.csv. Check JLCPCB's placement preview: its",
        "rotation for SOT-223, SOIC and the diodes can differ from KiCad's. Two",
        "substitutes: PCF8574T for the PCA8574D (same pinout and addresses; the",
        "PCA8574D had no stock) and a 1.1 A hold polyfuse for F1.",
        "",
        "## Soldered to the board",
        "",
        "| References | Qty | Part | Footprint | Mount | Prototype | Full |",
        "|---|---|---|---|---|---|---|",
    ]
    for refs, part, fp, mount, full, p in grouped(rs):
        lines.append("| %s | %d | %s | %s | %s | %s | %s |" % (
            ", ".join(refs), len(refs), part, fp, mount, "✅" if p == "yes" else "—", "✅" if full == "yes" else "—"))
    lines += ["", "## Plugged in (not soldered)", "", "| Ref | Part | Connects to |", "|---|---|---|"]
    for ref, part, to in OFF_BOARD:
        lines.append("| %s | %s | %s |" % (ref, part, to))
    lines.append("")
    (OUT / "BOM.md").write_text("\n".join(lines))
    print("wrote %s and %s: %d parts (%d in the prototype)" % (OUT / "bom.csv", OUT / "BOM.md", len(rs), len(proto)))


if __name__ == "__main__":
    main()

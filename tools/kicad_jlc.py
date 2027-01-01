#!/usr/bin/env python3
"""JLCPCB assembly files for hl2host.kicad_pcb: a parts list (BOM) and a
placement list (CPL) for the SMD parts, for the two builds in BOM.md.

Writes hl2host/kicad/jlcpcb/:
  bom_prototype.csv   SMD parts of the prototype build (power section off)
  bom_full.csv        every SMD part
  cpl.csv             placement of every SMD part (JLCPCB ignores lines
                      whose parts aren't in the BOM you upload with it)

Through-hole connectors are left out: solder those by hand.

The LCSC column comes from LCSC below. A part without a number is still
listed (JLCPCB then asks you to pick one, or leaves it unplaced), and the
script says which parts lack one.

    python3 tools/kicad_jlc.py
"""

import csv
import pathlib
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).parent))
import kicad_bom  # noqa: E402

ROOT = pathlib.Path(__file__).resolve().parent.parent
PCB = ROOT / "hl2host" / "kicad" / "hl2host.kicad_pcb"
OUT = ROOT / "hl2host" / "kicad" / "jlcpcb"

# LCSC part numbers and the part they order, keyed by reference. Every one
# was read off its LCSC page (value, package, rating, stock) on 2026-12-31.
# "Basic" parts carry no JLCPCB setup fee; each distinct Extended part costs
# about $3. Stock changes: JLCPCB's upload shows its own stock per line.
_B = {  # SMT Basic
    "C49678": "CC0805KRX7R9BB104",   # 100 nF 50 V X7R 0805
    "C13585": "CL31A106KBHNNNE",     # 10 uF 50 V X5R 1206 (LCSC out of stock 2026-12-31)
    "C12891": "CL31A226KAHNNNE",     # 22 uF 25 V X5R 1206
    "C29823": "1206B475K500NT",      # 4.7 uF 50 V X7R 1206
    "C14663": "CC0603KRX7R9BB104",   # 100 nF 50 V X7R 0603
    "C17673": "0805W8F4701T5E",      # 4.7 k 1% 0805
    "C25803": "0603WAF1003T5E",      # 100 k 1% 0603
    "C25804": "0603WAF1002T5E",      # 10 k 1% 0603
    "C8678": "SS34",                 # 40 V 3 A Schottky, SMA
    "C2480": "SS14",                 # 40 V 1 A Schottky, SMA
}
_E = {  # SMT Extended
    "C7605": "PCF8574T/3,518",       # NXP, SO-16 300 mil; the PCA8574D (C2669737) had no stock.
                                     # Same pinout and 0x20-0x27 addresses.
    "C5149193": "LMR38020FDDAR",     # TI
    "C86781": "LD1117S33TR",         # ST, SOT-223
    "C151256": "SMBJ18A",            # Littelfuse, SMB
    "C142747": "1812L110/33MR",      # Littelfuse polyfuse, 1.1 A hold 33 V, 1812
    "C167874": "FNR4030S4R7MT",      # 4.7 uH 2.3 A shielded, 4 x 4 mm (MD-4040 substitute)
    "C41556732": "BLM21PG601SN1D",   # Murata 600 ohm at 100 MHz, 0805
    "C1330797": "SRN6045TA-150M",    # Bourns 15 uH 2.8 A
    "C47023116": "RVT35V47M6X8",     # 47 uF 35 V, 6.3 x 7.7 mm SMD can
    "C25962": "0603WAF2492T5E",      # 24.9 k 1% 0603
    "C22819": "0603WAF1742T5E",      # 17.4 k 1% 0603
    "C23198": "0603WAF5232T5E",      # 52.3 k 1% 0603
}
_REFS = {
    "U3": "C7605", "U4": "C7605", "U5": "C5149193", "U6": "C86781",
    "D1": "C8678", "D2": "C151256", "D3": "C2480", "F1": "C142747",
    "L1": "C167874", "L2": "C41556732", "L3": "C1330797", "C1": "C47023116",
    "C2": "C12891", "C13": "C12891", "C14": "C12891",
    "C3": "C13585", "C7": "C13585", "C8": "C13585",
    "C4": "C49678", "C5": "C49678", "C9": "C49678",
    "C6": "C29823", "C12": "C29823", "C10": "C14663",
    "R1": "C17673", "R2": "C17673", "R3": "C25803", "R5": "C25803",
    "R4": "C25962", "R6": "C22819", "R8": "C23198", "R9": "C25804",
}
LCSC = {ref: (c, {**_B, **_E}[c]) for ref, c in _REFS.items()}

# Rotation corrections, degrees counterclockwise (the CPL's sense), for parts
# whose JLCPCB library footprint is drawn turned against KiCad's. Found in
# JLCPCB's placement preview, 2026-12-31: U5 needed 90 degrees clockwise,
# U6 180 degrees, U3 and U4 90 degrees clockwise.
ROT_FIX = {"U5": -90, "U6": 180, "U3": -90, "U4": -90}


def placements():
    with tempfile.TemporaryDirectory() as d:
        pos = pathlib.Path(d) / "pos.csv"
        r = subprocess.run(["kicad-cli", "pcb", "export", "pos", "--format", "csv", "--units", "mm",
                            "--side", "front", "--smd-only", "-o", str(pos), str(PCB)],
                           capture_output=True, text=True)
        if r.returncode != 0:
            sys.exit("kicad-cli pcb export pos failed:\n" + r.stdout + r.stderr)
        with open(pos) as f:
            return {row["Ref"]: row for row in csv.DictReader(f)}


def main():
    OUT.mkdir(exist_ok=True)
    rows = [r for r in kicad_bom.rows() if r["mount"] == "SMD"]
    pos = placements()
    missing = sorted(set(r["ref"] for r in rows) - set(pos))
    if missing:
        sys.exit("SMD parts with no placement (on the back, or not SMD in KiCad?): " + ", ".join(missing))

    with open(OUT / "cpl.csv", "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["Designator", "Mid X", "Mid Y", "Layer", "Rotation"])
        for r in rows:
            p = pos[r["ref"]]
            w.writerow([r["ref"], "%.3fmm" % float(p["PosX"]), "%.3fmm" % float(p["PosY"]), "Top",
                        "%g" % ((float(p["Rot"]) + ROT_FIX.get(r["ref"], 0)) % 360)])

    for name, pick in (("prototype", lambda r: r["prototype"] == "yes"), ("full", lambda r: r["full"] == "yes")):
        groups = {}
        for r in rows:
            if pick(r):
                lcsc, mpn = LCSC.get(r["ref"], ("", r["value"].split(" (")[0]))
                k = (mpn, r["footprint"], lcsc)
                groups.setdefault(k, []).append(r["ref"])
        with open(OUT / ("bom_%s.csv" % name), "w", newline="") as f:
            w = csv.writer(f)
            w.writerow(["Comment", "Designator", "Footprint", "LCSC Part #"])
            for (value, fp, lcsc), refs in groups.items():
                w.writerow([value, ",".join(refs), fp, lcsc])
        print("bom_%s.csv: %d parts in %d lines" % (name, sum(len(v) for v in groups.values()), len(groups)))

    lacking = [r["ref"] for r in rows if r["ref"] not in LCSC]
    print("cpl.csv: %d placements" % len(rows))
    if lacking:
        print("no LCSC number yet: " + " ".join(lacking))
    for name, d in (("basic", _B), ("extended", _E)):
        used = sorted(set(c for c, _ in LCSC.values() if c in d))
        print("%s parts: %d" % (name, len(used)))


if __name__ == "__main__":
    main()

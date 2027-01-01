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

# LCSC part numbers, keyed by reference. Every number here was checked on
# LCSC or JLCPCB's parts library (value, package, rating) before going in.
LCSC = {
}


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
                        "%g" % (float(p["Rot"]) % 360)])

    for name, pick in (("prototype", lambda r: r["prototype"] == "yes"), ("full", lambda r: r["full"] == "yes")):
        groups = {}
        for r in rows:
            if pick(r):
                k = (r["value"].split(" (")[0], r["footprint"], LCSC.get(r["ref"], ""))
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


if __name__ == "__main__":
    main()

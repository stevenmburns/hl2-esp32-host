#!/usr/bin/env python3
"""PCBWay assembly files for hl2host.kicad_pcb: a parts list (BOM) per build
and a placement (centroid) file for the SMD parts.

Writes hl2host/kicad/pcbway/:
  bom_prototype.csv   SMD parts of the prototype build (power section off)
  bom_full.csv        every SMD part
  centroid.csv        placement of every SMD part

PCBWay buys parts by manufacturer part number, so each line names the
maker and MPN; the LCSC number is there as a source they can use too. The
parts are the ones chosen in kicad_jlc.py. Upload with hl2host/kicad/
jlcpcb/gerbers.zip (the Gerbers are the same for both makers).

Rotations are KiCad's, as the board has them: the fixes in kicad_jlc.py
(ROT_FIX) are for JLCPCB's own footprint library and don't apply here.
PCBWay's engineers check each placement against their library before
building; look over their preview the same way.

Through-hole connectors are left out: solder those by hand.

    python3 tools/kicad_pcbway.py
"""

import csv
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).parent))
import kicad_bom  # noqa: E402
import kicad_jlc  # noqa: E402

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT = ROOT / "hl2host" / "kicad" / "pcbway"

# Maker of each part, by LCSC number, as LCSC's product pages name them
# (checked 2026-12-31 and 2027-01-01).
MAKER = {
    "C49678": "YAGEO", "C14663": "YAGEO",
    "C13585": "Samsung Electro-Mechanics", "C12891": "Samsung Electro-Mechanics",
    "C29823": "FH (Guangdong Fenghua)",
    "C17673": "UNI-ROYAL", "C25803": "UNI-ROYAL", "C25804": "UNI-ROYAL",
    "C25962": "UNI-ROYAL", "C22819": "UNI-ROYAL", "C23198": "UNI-ROYAL",
    "C8678": "MDD (Microdiode Semiconductor)", "C2480": "MDD (Microdiode Semiconductor)",
    "C7605": "NXP", "C5149193": "Texas Instruments", "C86781": "STMicroelectronics",
    "C151256": "Littelfuse", "C142747": "Littelfuse",
    "C167874": "Changjiang (cjiang)", "C41556732": "Murata", "C1330797": "Bourns",
    "C47023116": "JIERR",
}


def main():
    OUT.mkdir(exist_ok=True)
    rows = [r for r in kicad_bom.rows() if r["mount"] == "SMD"]
    missing = sorted(r["ref"] for r in rows if r["ref"] not in kicad_jlc.LCSC
                     or kicad_jlc.LCSC[r["ref"]][0] not in MAKER)
    if missing:
        sys.exit("no part chosen (kicad_jlc.LCSC) or no maker (MAKER) for: " + " ".join(missing))
    pos = kicad_jlc.placements()

    with open(OUT / "centroid.csv", "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["Designator", "Mid X (mm)", "Mid Y (mm)", "Layer", "Rotation"])
        for r in rows:
            p = pos[r["ref"]]
            w.writerow([r["ref"], "%.3f" % float(p["PosX"]), "%.3f" % float(p["PosY"]), "Top",
                        "%g" % (float(p["Rot"]) % 360)])

    for name, pick in (("prototype", lambda r: r["prototype"] == "yes"), ("full", lambda r: r["full"] == "yes")):
        groups = {}
        for r in rows:
            if pick(r):
                lcsc, mpn = kicad_jlc.LCSC[r["ref"]]
                k = (MAKER[lcsc], mpn, lcsc)
                g = groups.setdefault(k, {"refs": [], "desc": r["part"], "fp": r["footprint"]})
                g["refs"].append(r["ref"])
        with open(OUT / ("bom_%s.csv" % name), "w", newline="") as f:
            w = csv.writer(f)
            w.writerow(["Item #", "Designator", "Qty", "Manufacturer", "Mfg Part #", "Description / Value",
                        "Package / Footprint", "Type", "LCSC Part # (alternative source)"])
            for i, ((maker, mpn, lcsc), g) in enumerate(groups.items(), 1):
                w.writerow([i, ",".join(g["refs"]), len(g["refs"]), maker, mpn, g["desc"], g["fp"], "SMD", lcsc])
        print("bom_%s.csv: %d parts in %d lines" % (name, sum(len(g["refs"]) for g in groups.values()), len(groups)))
    print("centroid.csv: %d placements" % len(rows))


if __name__ == "__main__":
    main()

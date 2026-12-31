#!/usr/bin/python3
"""Autoroute hl2host/kicad/hl2host.kicad_pcb with Freerouting, in place.

    /usr/bin/python3 -I tools/kicad_route.py [--passes N]

Exports the board without its ground pours to Specctra DSN (the buck's
locked tracks go with it, as wiring the router keeps), runs the
Freerouting CLI (native Linux build, no Java) with analytics disabled,
imports the routed session and refills the pours. Run kicad_gen.py first:
it writes the unrouted board this starts from.

Freerouting is looked for at $FREEROUTING, then
~/.local/share/freerouting/cli/freerouting-cli
(freerouting-cli-<version>-linux-x64.tar.gz from its GitHub releases).
"""

import argparse
import json
import os
import pathlib
import subprocess
import sys
import tempfile

import pcbnew as pn

ROOT = pathlib.Path(__file__).resolve().parent.parent
PCB = ROOT / "hl2host" / "kicad" / "hl2host.kicad_pcb"
PRO = PCB.with_suffix(".kicad_pro")
FR = pathlib.Path(os.environ.get("FREEROUTING", pathlib.Path.home() / ".local/share/freerouting/cli/freerouting-cli"))


def apply_netclasses(b):
    """The project file's net classes, set through the API: a board loaded by a
    script does not pick them up from the .kicad_pro, and the DSN export (so
    the router's track widths) comes from the board's own settings."""
    cfg = json.loads(PRO.read_text())["net_settings"]
    ns = b.GetDesignSettings().m_NetSettings
    keep = []  # the board shares these, but Python frees them when the last reference goes
    for c in cfg["classes"]:
        if c["name"] == "Default":
            nc = ns.GetDefaultNetclass()
        else:
            nc = pn.NETCLASS(c["name"])
            keep.append(nc)
        nc.SetTrackWidth(pn.FromMM(c["track_width"]))
        nc.SetClearance(pn.FromMM(c["clearance"]))
        nc.SetViaDiameter(pn.FromMM(c["via_diameter"]))
        nc.SetViaDrill(pn.FromMM(c["via_drill"]))
        if c["name"] != "Default":
            ns.SetNetclass(c["name"], nc)
    for a in cfg["netclass_patterns"]:
        ns.SetNetclassPatternAssignment(a["pattern"], a["netclass"])
    ns.ClearAllCaches()
    b.SynchronizeNetsAndNetClasses(True)
    apply_netclasses.keep = keep
    return {n: b.FindNet(n).GetNetClassName() for n in ("/BUCK_SW", "/GND", "/I2C_SDA")}


def key(t):
    """A track or via by where it is, so the locked ones can be found again after the import."""
    if t.GetClass() == "PCB_VIA":
        return ("via", t.GetNetname(), t.GetPosition().x, t.GetPosition().y)
    return ("track", t.GetNetname(), t.GetStart().x, t.GetStart().y, t.GetEnd().x, t.GetEnd().y, t.GetWidth())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--passes", type=int, default=30)
    args = ap.parse_args()
    if not FR.is_file():
        sys.exit("Freerouting CLI not found at %s (set FREEROUTING)" % FR)
    with tempfile.TemporaryDirectory() as tmp:
        dsn, ses, log = (pathlib.Path(tmp) / n for n in ("board.dsn", "board.ses", "freerouting.log"))
        b = pn.LoadBoard(str(PCB))
        if any(not t.IsLocked() for t in b.GetTracks()):
            sys.exit("board already has tracks: regenerate it with kicad_gen.py first")
        fixed = {key(t) for t in b.GetTracks()}  # kicad_gen.py's locked buck copper
        print("net classes:", apply_netclasses(b))
        pours = [z for z in b.Zones() if not z.GetIsRuleArea()]
        for z in pours:
            b.Remove(z)  # put back after the import; the antenna rule area stays
        if not pn.ExportSpecctraDSN(b, str(dsn)):
            sys.exit("DSN export failed")
        with open(log, "w") as f:
            rc = subprocess.run([str(FR), "-de", str(dsn), "-do", str(ses), "-mp", str(args.passes),
                                 "--usage_and_diagnostic_data.disable_analytics=true", "--gui.enabled=false"],
                                stdout=f, stderr=subprocess.STDOUT).returncode
        summary = [ln for ln in log.read_text().splitlines() if "Auto-routing stage completed" in ln]
        if rc != 0 or not ses.is_file():
            sys.exit("Freerouting failed (exit %d):\n%s" % (rc, log.read_text()[-2000:]))
        if not pn.ImportSpecctraSES(b, str(ses)):
            sys.exit("SES import failed")
        lost = fixed - {key(t) for t in b.GetTracks()}
        if lost:
            sys.exit("the import dropped %d of the %d locked tracks and vias" % (len(lost), len(fixed)))
        for z in pours:  # same board object: a second LoadBoard in one process returns an unusable pointer
            b.Add(z)
        pn.ZONE_FILLER(b).Fill(b.Zones())
        pn.SaveBoard(str(PCB), b)
    tracks = [t for t in b.GetTracks()]
    vias = sum(1 for t in tracks if t.GetClass() == "PCB_VIA")
    length = sum(t.GetLength() for t in tracks if t.GetClass() == "PCB_TRACK") / 1e6
    print("routed: %d segments, %d vias, %.0f mm of track" % (len(tracks) - vias, vias, length))
    # Freerouting narrows a net to 150 um when it cannot fit at its class width
    # ("necked retry"): fine for a signal, not for a supply.
    width = {c["name"]: pn.FromMM(c["track_width"]) for c in json.loads(PRO.read_text())["net_settings"]["classes"]}
    thin = sorted({t.GetNetname() for t in tracks if t.GetClass() == "PCB_TRACK" and not t.IsLocked()
                   and t.GetWidth() < width.get(t.GetNetClassName(), 0)})  # locked: kicad_gen.py chose the width
    if thin:
        print("narrowed below their class width: " + ", ".join(thin))
    for ln in summary:
        print(ln.split("] ", 1)[-1])


if __name__ == "__main__":
    main()

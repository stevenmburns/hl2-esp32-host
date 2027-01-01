#!/usr/bin/python3
"""Autoroute hl2host/kicad/hl2host.kicad_pcb with Freerouting, in place.

    /usr/bin/python3 -I tools/kicad_route.py [--passes N] [--pcb FILE]

--pcb routes another board the same way (the front panel board:
hl2host/kicad/panel/hl2panel.kicad_pcb); its project file sits beside it.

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
    return {n: b.FindNet(n).GetNetClassName() for n in ("/BUCK_SW", "/GND", "/I2C_SDA", "/LCD_SCLK")
            if b.FindNet(n)}


def strip_inner_layers(dsn, names):
    """Remove the inner copper layers from a DSN file, so Freerouting routes a
    two-layer board: it routes on layers typed as power planes too. The vias
    keep their through-hole padstack names ("Via[0-3]_..."), so the import puts
    back through vias, and the inner planes come back with the pours."""
    text = dsn.read_text()
    openers = ("(layer ", "(shape ", "(keepout ", "(wire_keepout ", "(via_keepout ")
    for name in names:
        while True:
            m = text.find(" " + name + " ")
            if m < 0:
                m = text.find(" " + name + "\n")
            if m < 0:
                break
            start = max(text.rfind(o, 0, m + 1) for o in openers)
            depth, i = 0, start
            while True:  # the list that opens at start and closes after m
                c = text[i]
                depth += c == "("
                depth -= c == ")"
                if depth == 0:
                    break
                i += 1
            if i < m:
                sys.exit("could not place %s in the DSN at offset %d" % (name, m))
            j = i + 1
            while j < len(text) and text[j] in " \t":
                j += 1
            if j < len(text) and text[j] == "\n":
                j += 1
            text = text[:start].rstrip(" \t") + text[j:] if text[start - 1] != "\n" else text[:start] + text[j:]
    dsn.write_text(text)


def key(t):
    """A track or via by where it is, so the locked ones can be found again after the import."""
    if t.GetClass() == "PCB_VIA":
        return ("via", t.GetNetname(), t.GetPosition().x, t.GetPosition().y)
    return ("track", t.GetNetname(), t.GetStart().x, t.GetStart().y, t.GetEnd().x, t.GetEnd().y, t.GetWidth())


def main():
    global PCB, PRO
    ap = argparse.ArgumentParser()
    ap.add_argument("--passes", type=int, default=30)
    ap.add_argument("--pcb", type=pathlib.Path, default=PCB)
    args = ap.parse_args()
    PCB = args.pcb.resolve()
    PRO = PCB.with_suffix(".kicad_pro")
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
        inner = [b.GetLayerName(lay) for lay in b.GetEnabledLayers().CuStack() if lay not in (pn.F_Cu, pn.B_Cu)]
        strip_inner_layers(dsn, inner)  # the inner layers are ground planes
        with open(log, "w") as f:
            rc = subprocess.run([str(FR), "-de", str(dsn), "-do", str(ses), "-mp", str(args.passes),
                                 "--usage_and_diagnostic_data.disable_analytics=true", "--gui.enabled=false"],
                                stdout=f, stderr=subprocess.STDOUT).returncode
        summary = [ln for ln in log.read_text().splitlines() if "Auto-routing stage completed" in ln]
        if rc != 0 or not ses.is_file():
            sys.exit("Freerouting failed (exit %d):\n%s" % (rc, log.read_text()[-2000:]))
        if not pn.ImportSpecctraSES(b, str(ses)):
            sys.exit("SES import failed")
        for v in b.GetTracks():  # the router saw two layers, so its vias came back as "blind" F.Cu-B.Cu
            if v.GetClass() == "PCB_VIA" and v.TopLayer() == pn.F_Cu and v.BottomLayer() == pn.B_Cu:
                v.SetViaType(pn.VIATYPE_THROUGH)
        lost = fixed - {key(t) for t in b.GetTracks()}
        if lost:
            sys.exit("the import dropped %d of the %d locked tracks and vias" % (len(lost), len(fixed)))
        for z in pours:  # same board object: a second LoadBoard in one process returns an unusable pointer
            b.Add(z)
        pn.ZONE_FILLER(b).Fill(b.Zones())
        pn.SaveBoard(str(PCB), b)
    tracks = [t for t in b.GetTracks()]
    inner = sorted({t.GetNetname() for t in tracks if t.GetClass() == "PCB_TRACK" and t.GetLayer() not in (pn.F_Cu, pn.B_Cu)})
    if inner:
        sys.exit("tracks on the inner ground planes: " + ", ".join(inner))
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

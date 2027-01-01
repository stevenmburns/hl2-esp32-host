#!/usr/bin/python3
"""Front panel board for the HL2 host: 100 x 100 mm, 2 layers, through-hole
only. Writes hl2host/kicad/panel/ (hl2panel.kicad_pro, .kicad_sch,
.kicad_pcb, BOM.md), reusing kicad_gen.py's schematic writer, label placer
and design rules.

    /usr/bin/python3 -I tools/kicad_panel.py
    /usr/bin/python3 -I tools/kicad_route.py --pcb hl2host/kicad/panel/hl2panel.kicad_pcb

Layout, front view, top to bottom:
  - the 2.8 in 240x320 module (MSP2807 drawing: 50 x 86 mm PCB, 14-pin
    header 2.00 mm from its end, pin 1 8.49 mm from its side, M3 holes 44.00
    x 76.08 mm apart, 3.00 mm in) in landscape, its header on the left. Four
    M3 holes under its own let nylon standoffs (11 mm) take the push of the
    touchscreen.
  - two GC9A01 round displays (38 mm discs with a 7.5 mm header tab, 38 x
    45.5 mm overall per AZ-Delivery's datasheet), tabs pointing outward so
    the pair is only 38 mm tall. The firmware turns their image 90 degrees.
  - three EC11 encoders along the bottom edge, 40 mm apart: volume, tuning,
    menu.
J1 (the ribbon from the main board's J1, pin n to pin n), JP1 (the 2.8 in
module's supply: 5 V, or 3.3 V for the prototype build with the module's J1
closed) and JP2 (its backlight: 3.3 V, or GPIO19 for dimming) are on the back.

The round module's header position on its tab is estimated (one pitch in
from the tab's edge): measure a module before ordering. It moves where the
discs sit, not the wiring.
"""

import math
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import kicad_gen as kg  # noqa: E402

kg.OUT = ROOT / "hl2host" / "kicad" / "panel"
kg.NAME = "hl2panel"
kg.LAYERS = 2
kg.GROUPS = [
    ("conn", "Ribbon from the main board (J1 there: pin n to pin n)", 15, 30, 120),
    ("disp", "Display sockets", 150, 30, 240),
    ("enc", "Encoders", 150, 120, 240),
    ("mech", "Mounting", 15, 130, 120),
]
kg.NETCLASS_PATTERNS = [("Supply", n) for n in ("/GND", "/+3V3", "/+5V", "/DISP3_VCC")]
kg.STACKUP = """\t\t(stackup
\t\t\t(layer "F.SilkS" (type "Top Silk Screen"))
\t\t\t(layer "F.Paste" (type "Top Solder Paste"))
\t\t\t(layer "F.Mask" (type "Top Solder Mask") (thickness 0.01))
\t\t\t(layer "F.Cu" (type "copper") (thickness 0.035))
\t\t\t(layer "dielectric 1" (type "core") (thickness 1.51) (material "FR4") (epsilon_r 4.5) (loss_tangent 0.02))
\t\t\t(layer "B.Cu" (type "copper") (thickness 0.035))
\t\t\t(layer "B.Mask" (type "Bottom Solder Mask") (thickness 0.01))
\t\t\t(layer "B.Paste" (type "Bottom Solder Paste"))
\t\t\t(layer "B.SilkS" (type "Bottom Silk Screen"))
\t\t\t(copper_finish "HAL SnPb")
\t\t\t(dielectric_constraints no)
\t\t)
"""
Part = kg.Part

# ---------------------------------------------------------------- geometry, mm from the top-left corner

ROUND_R = 19.0                    # disc radius
ROUND_TAB = 7.5                   # tab beyond the disc (45.5 - 38)
ROUND_PINS_IN = ROUND_R + ROUND_TAB - 2.54  # disc centre to header row: estimated, measure
# 2.8 in module, landscape, across the top: x, y, w, h. 2 mm left of centre
# so its standoff holes (11.92, 88) clear the corner holes; its screen, off
# centre on the module, then sits almost centred (x 24.1 to 81.7).
RECT = (5.0, 1.0, 86.0, 50.0)
ROUND_Y = 72.0                    # disc centres: discs y 53 to 91, 2 mm under the 2.8 in module
ROUND_X = (30.0, 70.0)            # 2 mm between the discs; tabs reach 3.5 and 96.5
ENC_Y = 92.5                      # encoder shafts: lugs 0.9 mm in from the bottom edge
# 40 mm apart: the outer two sit beyond the discs and the middle one in the
# gap between them, so knobs up to 24 mm cover no screen (the outer knob is
# 28.6 mm from a disc centre, whose screen has a 16.2 mm radius).
ENC_X = (10.0, 50.0, 90.0)
HOLES = [(3.5, 3.5), (96.5, 3.5), (30.0, 96.5), (70.0, 96.5)]  # bottom two between the encoders


def rect_pt(px, py):
    """A point of the 2.8 in module's drawing (portrait, front, header at the
    bottom, mm from its top-left) on this board: turned clockwise, so the
    header is on the left and pin 1 at the top."""
    x, y, w, h = RECT
    return x + (86.0 - py), y + px


RECT_HOLES = [rect_pt(px, py) for px in (3.0, 47.0) for py in (3.0, 79.08)]
RECT_PIN1, RECT_PIN14 = rect_pt(8.49, 84.0), rect_pt(8.49 + 13 * 2.54, 84.0)

# Round module header, face up with the tab down: RST CS DC SDA SCL GND VCC,
# left to right. The left module is turned clockwise (tab left: RST at the
# top), the right one anticlockwise (tab right: RST at the bottom).
ROUND_ORDER = ["LCD_RST", "{cs}", "LCD_DC", "LCD_MOSI", "LCD_SCLK", "GND", "+3V3"]


def netlist():
    parts = []
    add = lambda *a, **kw: parts.append(Part(*a, **kw))  # noqa: E731
    panel = ["+5V", "+3V3", "GND", "LCD_SCLK", "GND", "LCD_MOSI", "LCD_MISO", "LCD_DC", "LCD_RST",
             "LCD1_CS", "LCD2_CS", "LCD3_CS", "TOUCH_CS", "TOUCH_IRQ", "GND",
             "ENC_TUNE_A", "ENC_TUNE_B", "SW_TUNE", "ENC_VOL_A", "ENC_VOL_B", "SW_VOL",
             "ENC_MENU_A", "ENC_MENU_B", "SW_MENU", "PANEL_SPARE", "GND"]
    main_j1 = kg.netlist()  # the main board's J1, so the two ends can't drift apart
    want = next(p for p in main_j1 if p.ref == "J1").nets
    if want != {str(i + 1): n for i, n in enumerate(panel)}:
        sys.exit("panel ribbon pinout differs from the main board's J1")
    add("J1", "Connector_Generic:Conn_02x13_Odd_Even", "Ribbon to main board", "Connector_IDC:IDC-Header_2x13_P2.54mm_Vertical",
        dict(want), "conn", place=("J1",))
    add("JP1", "Connector_Generic:Conn_01x03", "2.8in VCC: 5V | 3V3", "Connector_PinHeader_2.54mm:PinHeader_1x03_P2.54mm_Vertical",
        {"1": "+5V", "2": "DISP3_VCC", "3": "+3V3"}, "conn", place=("JP1",))
    add("JP2", "Connector_Generic:Conn_01x03", "2.8in LED: 3V3 | GPIO19", "Connector_PinHeader_2.54mm:PinHeader_1x03_P2.54mm_Vertical",
        {"1": "+3V3", "2": "DISP3_LED", "3": "PANEL_SPARE"}, "conn", place=("JP2",))
    left = [n.format(cs="LCD1_CS") for n in ROUND_ORDER]
    right = [n.format(cs="LCD2_CS") for n in ROUND_ORDER][::-1]  # socket pin 1 at the top either way
    add("J2", "Connector_Generic:Conn_01x07", "Round display 1 (GC9A01)", "Connector_PinSocket_2.54mm:PinSocket_1x07_P2.54mm_Vertical",
        {str(i + 1): n for i, n in enumerate(left)}, "disp", place=("J2",))
    add("J3", "Connector_Generic:Conn_01x07", "Round display 2 (GC9A01)", "Connector_PinSocket_2.54mm:PinSocket_1x07_P2.54mm_Vertical",
        {str(i + 1): n for i, n in enumerate(right)}, "disp", place=("J3",))
    # MSP2807 header: VCC GND CS RESET DC SDI SCK LED SDO T_CLK T_CS T_DIN T_DO T_IRQ.
    # LED (the backlight transistor's input) through JP2: 3.3 V (always on,
    # as fitted) or GPIO19 (PANEL_SPARE) for PWM dimming later. SDO stays
    # open: only the touch controller drives MISO.
    rect = {"1": "DISP3_VCC", "2": "GND", "3": "LCD3_CS", "4": "LCD_RST", "5": "LCD_DC", "6": "LCD_MOSI",
            "7": "LCD_SCLK", "8": "DISP3_LED", "10": "LCD_SCLK", "11": "TOUCH_CS", "12": "LCD_MOSI",
            "13": "LCD_MISO", "14": "TOUCH_IRQ"}
    add("J4", "Connector_Generic:Conn_01x14", "2.8in display with touch", "Connector_PinSocket_2.54mm:PinSocket_1x14_P2.54mm_Vertical",
        rect, "disp", place=("J4",))
    for i, (short, name) in enumerate((("VOL", "Volume"), ("TUNE", "Tuning"), ("MENU", "Menu"))):
        add("SW%d" % (i + 1), "Device:RotaryEncoder_Switch_MP", name, "Rotary_Encoder:RotaryEncoder_Alps_EC11E-Switch_Vertical_H20mm",
            {"A": "ENC_%s_A" % short, "B": "ENC_%s_B" % short, "C": "GND", "S1": "SW_" + short, "S2": "GND", "MP": "GND"},
            "enc", place=("enc", ENC_X[i]))
    for i, (hx, hy) in enumerate(HOLES + RECT_HOLES):
        add("H%d" % (i + 1), "Mechanical:MountingHole", "M3" if i < 4 else "M3, 2.8in standoff",
            "MountingHole:MountingHole_3.2mm_M3", {}, "mech", place=("hole", hx, hy))
    return parts


def board(parts, root):
    pn = kg.pn if hasattr(kg, "pn") else __import__("pcbnew")
    mm = lambda x, y: pn.VECTOR2I(pn.FromMM(kg.OX + x), pn.FromMM(kg.OY + y))  # noqa: E731
    b = pn.CreateEmptyBoard()
    b.SetCopperLayerCount(2)
    nets = {}

    def net(name):
        if name not in nets:
            n = pn.NETINFO_ITEM(b, "/" + name)
            b.Add(n)
            nets[name] = n
        return nets[name]

    for p in parts:
        if p.ref.startswith("#"):
            continue
        lib, name = p.fp.split(":")
        fp = pn.FootprintLoad(str(kg.KLIB / "footprints" / (lib + ".pretty")), name)
        fp.SetFPID(pn.LIB_ID(lib, name))
        fp.SetReference(p.ref)
        fp.SetValue(p.value)
        fp.SetPath(pn.KIID_PATH("/" + p.uuid))
        fp.SetSheetname("Root")
        fp.SetSheetfile(kg.NAME + ".kicad_sch")
        b.Add(fp)
        for pad in fp.Pads():
            n = pad.GetNumber()
            if n in p.nets:
                pad.SetNet(net(p.nets[n]))
            elif n in p.pin_names:
                nn = "unconnected-(%s-%s-Pad%s)" % (p.ref, p.pin_names[n], n)
                if nn not in nets:
                    nets[nn] = pn.NETINFO_ITEM(b, nn)
                    b.Add(nets[nn])
                pad.SetNet(nets[nn])
        kind = p.place[0]
        if kind == "hole":
            fp.SetPosition(mm(p.place[1], p.place[2]))
        elif kind == "enc":  # shaft at (x, ENC_Y); pad A is 7.5 mm left of it and 2.5 mm up
            sx = p.place[1]
            fp.SetOrientationDegrees(0)  # A, C, B down the left, switch on the right
            a, want = fp.FindPadByNumber("A").GetPosition(), mm(sx - 7.5, ENC_Y - 2.5)
            fp.Move(pn.VECTOR2I(want.x - a.x, want.y - a.y))
        elif kind in ("J2", "J3"):
            hx = ROUND_X[0] - ROUND_PINS_IN if kind == "J2" else ROUND_X[1] + ROUND_PINS_IN
            kg.place_by_pads(pn, fp, "7", mm(hx, ROUND_Y - 3 * 2.54), mm(hx, ROUND_Y + 3 * 2.54))
        elif kind == "J4":
            kg.place_by_pads(pn, fp, "14", mm(*RECT_PIN1), mm(*RECT_PIN14))
        elif kind == "J1":  # on the back, under the 2.8 in module
            fp.Flip(fp.GetPosition(), pn.FLIP_DIRECTION_LEFT_RIGHT)
            kg.place_by_pads(pn, fp, "25", mm(50.0 - 6 * 2.54, 20.0), mm(50.0 + 6 * 2.54, 20.0))
        elif kind in ("JP1", "JP2"):
            fp.Flip(fp.GetPosition(), pn.FLIP_DIRECTION_LEFT_RIGHT)
            jy = 30.0 if kind == "JP1" else 37.5
            kg.place_by_pads(pn, fp, "3", mm(47.46, jy), mm(52.54, jy))

    # outline
    for (x0, y0), (x1, y1) in (((0, 0), (100, 0)), ((100, 0), (100, 100)), ((100, 100), (0, 100)), ((0, 100), (0, 0))):
        s = pn.PCB_SHAPE(b)
        s.SetShape(pn.SHAPE_T_SEGMENT)
        s.SetStart(mm(x0, y0))
        s.SetEnd(mm(x1, y1))
        s.SetLayer(pn.Edge_Cuts)
        s.SetWidth(pn.FromMM(0.1))
        b.Add(s)

    def draw(shape, a, c, layer=pn.Dwgs_User, width=0.15):
        s = pn.PCB_SHAPE(b)
        s.SetShape(shape)
        if shape == pn.SHAPE_T_CIRCLE:
            s.SetCenter(mm(*a))
            s.SetEnd(mm(a[0] + c, a[1]))
        else:
            s.SetStart(mm(*a))
            s.SetEnd(mm(*c))
        s.SetLayer(layer)
        s.SetWidth(pn.FromMM(width))
        b.Add(s)

    def text(t, at, layer=pn.Dwgs_User, size=1.5):
        x = pn.PCB_TEXT(b)
        x.SetText(t)
        x.SetLayer(layer)
        x.SetPosition(mm(*at))
        x.SetTextSize(pn.VECTOR2I_MM(size, size))
        if layer in (pn.F_SilkS, pn.B_SilkS):
            x.SetTextThickness(pn.FromMM(0.15))
        if layer == pn.B_SilkS:
            x.SetMirrored(True)
        b.Add(x)

    # the modules and knobs, for the eye (Dwgs.User): what sits 11 mm above the board
    for i, cx in enumerate(ROUND_X):
        draw(pn.SHAPE_T_CIRCLE, (cx, ROUND_Y), ROUND_R)
        draw(pn.SHAPE_T_CIRCLE, (cx, ROUND_Y), 16.2)  # active area, 32.4 mm
        tx = cx - ROUND_R - ROUND_TAB if i == 0 else cx + ROUND_R
        draw(pn.SHAPE_T_RECT, (tx, ROUND_Y - 10), (tx + ROUND_TAB, ROUND_Y + 10))
        text("GC9A01 %d" % (i + 1), (cx, ROUND_Y))
    x, y, w, h = RECT
    draw(pn.SHAPE_T_RECT, (x, y), (x + w, y + h))
    ax, ay = rect_pt(3.4, 66.9)  # active area 43.2 x 57.6 from the drawing
    bx, by = rect_pt(46.6, 9.3)
    draw(pn.SHAPE_T_RECT, (min(ax, bx), min(ay, by)), (max(ax, bx), max(ay, by)))
    text("2.8in 320x240, touch", (x + w / 2, y + h / 2))
    for ex in ENC_X:
        draw(pn.SHAPE_T_CIRCLE, (ex, ENC_Y), 3.5)  # M7 bushing
    # what the user needs to see on the board itself
    text("VCC: 5V | 3V3 (module J1 closed)", (50.0, 32.6), pn.B_SilkS, 1.0)
    text("LED: 3V3 | GPIO19", (50.0, 40.1), pn.B_SilkS, 1.0)
    for ex, name in zip(ENC_X, ("VOL", "TUNE", "MENU")):
        text(name, (ex, ENC_Y - 8.4), pn.F_SilkS, 1.0)

    kg.place_refs(pn, b, mm)

    def zone(layer, name):
        z = pn.ZONE(b)
        z.SetLayer(layer)
        z.SetNet(net("GND"))
        z.SetLocalClearance(pn.FromMM(0.3))
        z.SetMinThickness(pn.FromMM(0.25))
        z.SetPadConnection(pn.ZONE_CONNECTION_THERMAL)
        z.SetZoneName(name)
        o = z.Outline()
        o.NewOutline()
        for px, py in ((0.5, 0.5), (99.5, 0.5), (99.5, 99.5), (0.5, 99.5)):
            o.Append(mm(px, py))
        b.Add(z)

    # A 1 mm no-track strip inside the edge: Freerouting does not see the
    # board's edge clearance and otherwise squeezes tracks past the encoder
    # lugs, 0.9 mm from the bottom edge. Pours may still fill it.
    for name, pts in (("top", ((0, 0), (100, 0), (100, 1), (0, 1))), ("bottom", ((0, 99), (100, 99), (100, 100), (0, 100))),
                      ("left", ((0, 0), (1, 0), (1, 100), (0, 100))), ("right", ((99, 0), (100, 0), (100, 100), (99, 100)))):
        z = pn.ZONE(b)
        ls = pn.LSET()
        ls.AddLayer(pn.F_Cu)
        ls.AddLayer(pn.B_Cu)
        z.SetLayerSet(ls)
        z.SetIsRuleArea(True)
        z.SetDoNotAllowCopperPour(False)
        z.SetDoNotAllowTracks(True)
        z.SetDoNotAllowVias(True)
        z.SetDoNotAllowPads(False)
        z.SetDoNotAllowFootprints(False)
        z.SetZoneName("edge strip " + name)
        o = z.Outline()
        o.NewOutline()
        for px, py in pts:
            o.Append(mm(px, py))
        b.Add(z)
    zone(pn.F_Cu, "GND top")
    zone(pn.B_Cu, "GND bottom")
    ds = b.GetDesignSettings()
    ds.SetCopperLayerCount(2)
    kg.jlc_rules(pn, ds)
    b.BuildConnectivity()
    path = kg.OUT / (kg.NAME + ".kicad_pcb")
    pn.SaveBoard(str(path), b)
    b = pn.LoadBoard(str(path))
    pn.ZONE_FILLER(b).Fill(b.Zones())
    pn.SaveBoard(str(path), b)
    kg.add_stackup(path)
    return len(nets)


def bom(parts):
    rows = [
        ("J1", "1", "2x13 shrouded IDC box header, 2.54 mm, vertical (fitted on the back)", "the ribbon to the main board"),
        ("JP1", "1", "1x3 pin header, 2.54 mm, with a shunt (on the back)", "shunt on 5V; on 3V3 only with the 2.8 in module's J1 closed"),
        ("JP2", "1", "1x3 pin header, 2.54 mm, with a shunt (on the back)", "the 2.8 in backlight: shunt on 3V3 (always on); GPIO19 for PWM dimming"),
        ("J2, J3", "2", "1x7 female header, 2.54 mm, 8.5 mm tall", "round displays"),
        ("J4", "1", "1x14 female header, 2.54 mm, 8.5 mm tall", "2.8 in display"),
        ("SW1-SW3", "3", "EC11 encoder with switch, vertical, 20 mm shaft (Alps EC11E or clone)", "volume, tuning, menu"),
        ("H5-H8", "4", "M3 nylon standoff 11 mm, with screws", "hold the 2.8 in module against touches"),
        ("DS1, DS2", "2", "GC9A01 1.28 in round display module, 7-pin", "plug into J2, J3"),
        ("DS3", "1", "2.8 in 240x320 SPI module with XPT2046 touch (MSP2807-style, V1.2)", "plugs into J4"),
        ("", "1", "26-way 1.27 mm ribbon cable, under 20 cm, with two 2x13 IDC sockets", "main board J1 to this J1"),
    ]
    out = ["# Front panel board: parts", "",
           "Generated by tools/kicad_panel.py. Everything is through-hole and hand-soldered;",
           "order the bare board (2 layers, 100 x 100 mm, gerbers.zip here).", "",
           "| Ref | Qty | Part | Note |", "|---|---|---|---|"]
    out += ["| %s | %s | %s | %s |" % r for r in rows]
    (kg.OUT / "BOM.md").write_text("\n".join(out) + "\n")


def front_svg():
    """renders/panel_front.svg: the front as you will see it, drawn from the
    numbers above (board, module outlines, active areas, 24 mm knobs)."""
    k = 6  # px per mm
    o = 30  # margin, px (the round discs overhang the top edge by 4 mm)
    X = lambda v: o + v * k  # noqa: E731
    e = []
    e.append('<rect x="%g" y="%g" width="%g" height="%g" fill="#2f6b3a" rx="3"/>' % (X(0), X(0), 100 * k, 100 * k))
    for hx, hy in HOLES:
        e.append('<circle cx="%g" cy="%g" r="%g" fill="#fff"/>' % (X(hx), X(hy), 1.6 * k))
    for i, cx in enumerate(ROUND_X):
        tx = cx - ROUND_R - ROUND_TAB if i == 0 else cx + ROUND_R
        e.append('<rect x="%g" y="%g" width="%g" height="%g" fill="#1d4ed8"/>' % (X(tx), X(ROUND_Y - 10), ROUND_TAB * k + k, 20 * k))
        e.append('<circle cx="%g" cy="%g" r="%g" fill="#1d4ed8"/>' % (X(cx), X(ROUND_Y), ROUND_R * k))
        e.append('<circle cx="%g" cy="%g" r="%g" fill="#111"/>' % (X(cx), X(ROUND_Y), 16.2 * k))
    x, y, w, h = RECT
    e.append('<rect x="%g" y="%g" width="%g" height="%g" fill="#dc2626"/>' % (X(x), X(y), w * k, h * k))
    ax, ay = rect_pt(3.4, 66.9)
    bx, by = rect_pt(46.6, 9.3)
    e.append('<rect x="%g" y="%g" width="%g" height="%g" fill="#111"/>' % (X(min(ax, bx)), X(min(ay, by)), abs(bx - ax) * k, abs(by - ay) * k))
    for ex, name in zip(ENC_X, ("Volume", "Tuning", "Menu")):
        e.append('<circle cx="%g" cy="%g" r="%g" fill="#444" stroke="#999"/>' % (X(ex), X(ENC_Y), 12 * k))
        e.append('<text x="%g" y="%g" fill="#fff" font-size="13" text-anchor="middle" font-family="sans-serif">%s</text>' % (X(ex), X(ENC_Y) + 4, name))
    W = 100 * k + 2 * o
    svg = ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 %d %d" width="%d" height="%d">'
           '<rect width="100%%" height="100%%" fill="#fff"/>%s</svg>\n' % (W, W, W, W, "".join(e)))
    (kg.OUT / "renders").mkdir(exist_ok=True)
    (kg.OUT / "renders" / "panel_front.svg").write_text(svg)


def main():
    kg.OUT.mkdir(parents=True, exist_ok=True)
    kg.netlist_panel = netlist
    parts = netlist()
    # library tables for this project
    syms = sorted({p.lib_id.split(":")[0] for p in parts} | {"power"})
    fps = sorted({p.fp.split(":")[0] for p in parts})
    rows = ['\t(lib (name "%s")(type "KiCad")(uri "${KICAD9_SYMBOL_DIR}/%s.kicad_sym")(options "")(descr ""))' % (n, n) for n in syms]
    (kg.OUT / "sym-lib-table").write_text("(sym_lib_table\n\t(version 7)\n" + "\n".join(rows) + "\n)\n")
    rows = ['\t(lib (name "%s")(type "KiCad")(uri "${KICAD9_FOOTPRINT_DIR}/%s.pretty")(options "")(descr ""))' % (n, n) for n in fps]
    (kg.OUT / "fp-lib-table").write_text("(fp_lib_table\n\t(version 7)\n" + "\n".join(rows) + "\n)\n")
    root, flags = kg.schematic(parts)
    sch = kg.OUT / (kg.NAME + ".kicad_sch")
    sch.write_text(sch.read_text()
                   .replace('"HL2 host (trial)"', '"HL2 host front panel"')
                   .replace("Generated by tools/kicad_gen.py", "Generated by tools/kicad_panel.py")
                   .replace('"Module pin orders (audio board, W5500, displays) are unverified"',
                            '"Round display header position on its tab is estimated: measure"'))
    n = board(parts, root)
    kg.project()
    bom(parts)
    front_svg()
    real = [p for p in parts if not p.ref.startswith("#")]
    print("panel: %d parts, %d nets%s -> %s" % (len(real), n, (", PWR_FLAG on " + ", ".join(flags)) if flags else "",
                                                 kg.OUT.relative_to(ROOT)))


if __name__ == "__main__":
    main()

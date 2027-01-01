#!/usr/bin/python3
"""Trial KiCad 9 project for the HL2 host PCB, generated from the same data
as the other pages: GPIOs from hl2host/main/Kconfig.projbuild (through
wiring_page.py), part positions from pcb_placement.py, the power chain from
power_page.py. Writes hl2host/kicad/:

    hl2host.kicad_pro, hl2host.kicad_sch   one-sheet schematic, net labels on every pin
    hl2host.kicad_pcb                      parts placed per pcb_placement.py, unrouted,
                                           ground pours, antenna keepout
    hl2host.kicad_sym, sym-lib-table       the one symbol KiCad lacks (LMR38020F)

    /usr/bin/python3 -I tools/kicad_gen.py

Needs KiCad 9's own Python module (pcbnew), so run it with the system
Python, not a venv. Then check it with kicad-cli (see hl2host/kicad/README.md).
This is a trial: pin orders of the plug-in modules (audio board, W5500,
displays) must be checked against the real parts before anything is ordered.
"""

import json
import pathlib
import re
import sys
import uuid

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import pcb_placement  # noqa: E402
import wiring_page  # noqa: E402

OUT = ROOT / "hl2host" / "kicad"
KLIB = pathlib.Path("/usr/share/kicad")
NAME = "hl2host"
NS = uuid.UUID("6b1c7c1e-3f0d-4c55-9a43-0d6f1f2a9e10")  # stable uuids: re-running gives the same files


def uid(*parts):
    return str(uuid.uuid5(NS, "/".join(map(str, parts))))


# ---------------------------------------------------------------- s-expressions

class Q(str):
    """A quoted string atom (kept with its escapes, as in the file)."""


def parse(text):
    toks = re.findall(r'\(|\)|"(?:[^"\\]|\\.)*"|[^\s()"]+', text)
    stack = [[]]
    for t in toks:
        if t == "(":
            stack.append([])
        elif t == ")":
            done = stack.pop()
            stack[-1].append(done)
        elif t[0] == '"':
            stack[-1].append(Q(t[1:-1]))
        else:
            stack[-1].append(t)
    return stack[0][0]


def q(s):
    return Q(str(s).replace("\\", "\\\\").replace('"', '\\"'))


def dump(x, ind=0):
    if not isinstance(x, list):
        return '"%s"' % x if isinstance(x, Q) else str(x)
    if all(not isinstance(c, list) for c in x):
        return "(" + " ".join(dump(c) for c in x) + ")"
    pad = "\t" * (ind + 1)
    head = []
    rest = list(x)
    while rest and not isinstance(rest[0], list):
        head.append(dump(rest.pop(0)))
    return "(" + " ".join(head) + "".join("\n" + pad + dump(c, ind + 1) for c in rest) + "\n" + "\t" * ind + ")"


def find(x, key):
    return [c for c in x if isinstance(c, list) and c and c[0] == key]


def num(v):
    return ("%.4f" % v).rstrip("0").rstrip(".") if v != int(v) else str(int(v))


def font(hide=False):
    e = ["effects", ["font", ["size", "1.27", "1.27"]]]
    if hide:
        e.append(["hide", "yes"])
    return e


# ---------------------------------------------------------------- symbol libraries

_libs = {}


def lib_file(lib):
    if lib not in _libs:
        p = OUT / (NAME + ".kicad_sym") if lib == NAME else KLIB / "symbols" / (lib + ".kicad_sym")
        _libs[lib] = {c[1]: c for c in find(parse(p.read_text()), "symbol")}
    return _libs[lib]


def flat_symbol(lib, name):
    """A library symbol with any 'extends' resolved, as a schematic caches it."""
    sym = lib_file(lib)[name]
    ext = find(sym, "extends")
    if not ext:
        return parse(dump(sym))
    parent = flat_symbol(lib, ext[0][1])
    pname = parent[1]
    out = [c for c in parent if not (isinstance(c, list) and c[0] == "property")]
    out[1] = Q(name)
    props = {p[1]: p for p in find(parent, "property")}
    props.update({p[1]: p for p in find(sym, "property")})
    for i, c in enumerate(out):
        if isinstance(c, list) and c[0] == "symbol":
            out[i] = [c[0], Q(c[1].replace(pname, name, 1))] + c[2:]
    first_sub = next(i for i, c in enumerate(out) if isinstance(c, list) and c[0] == "symbol")
    return parse(dump(out[:first_sub] + list(props.values()) + out[first_sub:]))


def pins_of(sym):
    """[(number, name, type, x, y, angle)] in library coordinates (y up)."""
    out = []
    for sub in find(sym, "symbol"):
        for p in find(sub, "pin"):
            at = find(p, "at")[0]
            out.append((find(p, "number")[0][1], find(p, "name")[0][1], p[1],
                        float(at[1]), float(at[2]), int(float(at[3]) if len(at) > 3 else 0)))
    return out


def write_custom_lib():
    """LMR38020F: TI's pin numbers (SNVSC40E), body 15.24 x 12.7 mm."""
    def pin(typ, x, y, ang, name, n):
        return ["pin", typ, "line", ["at", num(x), num(y), str(ang)], ["length", "2.54"],
                ["name", q(name), font()], ["number", q(n), font()]]
    def prop(k, v, y, hide=False):
        return ["property", q(k), q(v), ["at", "0", num(y), "0"], font(hide)]
    body = ["symbol", q("LMR38020F_0_1"),
            ["rectangle", ["start", "-7.62", "7.62"], ["end", "7.62", "-7.62"],
             ["stroke", ["width", "0.254"], ["type", "default"]], ["fill", ["type", "background"]]]]
    pins = ["symbol", q("LMR38020F_1_1"),
            pin("power_in", -10.16, 5.08, 0, "VIN", "3"),
            pin("input", -10.16, 0, 0, "EN", "2"),
            pin("input", -10.16, -5.08, 0, "RT/SYNC", "4"),
            pin("output", 10.16, 5.08, 180, "SW", "8"),
            pin("passive", 10.16, 2.54, 180, "BOOT", "7"),
            pin("input", 10.16, -2.54, 180, "FB", "5"),
            pin("open_collector", 10.16, -5.08, 180, "PG", "6"),
            pin("power_in", -1.27, -10.16, 90, "GND", "1"),
            pin("passive", 1.27, -10.16, 90, "EP", "9")]
    sym = ["symbol", q("LMR38020F"), ["exclude_from_sim", "no"], ["in_bom", "yes"], ["on_board", "yes"],
           prop("Reference", "U", 8.89), prop("Value", "LMR38020F", -12.7),
           prop("Footprint", "Package_SO:TI_SO-PowerPAD-8", -15.24, True),
           prop("Datasheet", "https://www.ti.com/lit/ds/symlink/lmr38020.pdf", -17.78, True),
           prop("Description", "80 V 2 A synchronous buck, forced PWM, RT/SYNC pin", -20.32, True),
           body, pins]
    lib = ["kicad_symbol_lib", ["version", "20241209"], ["generator", q("kicad_gen.py")],
           ["generator_version", q("9.0")], sym]
    (OUT / (NAME + ".kicad_sym")).write_text(dump(lib) + "\n")
    # The project's own library tables, with the KiCad libraries this design
    # uses, so it opens and checks the same before the global tables are set up.
    syms = sorted(({p.lib_id.split(":")[0] for p in netlist()} | {"power"}) - {NAME})
    fps = sorted({p.fp.split(":")[0] for p in netlist()})
    rows = ['\t(lib (name "%s")(type "KiCad")(uri "${KIPRJMOD}/%s.kicad_sym")(options "")(descr "HL2 host parts KiCad lacks"))'
            % (NAME, NAME)]
    rows += ['\t(lib (name "%s")(type "KiCad")(uri "${KICAD9_SYMBOL_DIR}/%s.kicad_sym")(options "")(descr ""))' % (n, n)
             for n in syms]
    (OUT / "sym-lib-table").write_text("(sym_lib_table\n\t(version 7)\n" + "\n".join(rows) + "\n)\n")
    rows = ['\t(lib (name "%s")(type "KiCad")(uri "${KICAD9_FOOTPRINT_DIR}/%s.pretty")(options "")(descr ""))' % (n, n)
            for n in fps]
    (OUT / "fp-lib-table").write_text("(fp_lib_table\n\t(version 7)\n" + "\n".join(rows) + "\n)\n")


# ---------------------------------------------------------------- the netlist

class Part:
    def __init__(self, ref, lib_id, value, fp, nets, group, place=None, desc=""):
        self.ref, self.lib_id, self.value, self.fp = ref, lib_id, value, fp
        self.nets = nets  # pin number -> net name; pins not listed get a no-connect
        self.group = group
        self.place = place  # (placement box ref, dx, dy, angle) or a callable
        self.desc = desc


R0603, R0805 = "Resistor_SMD:R_0603_1608Metric", "Resistor_SMD:R_0805_2012Metric"
C0603, C1206 = "Capacitor_SMD:C_0603_1608Metric", "Capacitor_SMD:C_1206_3216Metric"


# The PCB's three encoders: tuning, volume, and menu on the band encoder's
# pins (the firmware turns it as the band knob until the menu is written).
# The RF gain encoder is off in the firmware's defaults: its pins went to the
# 2.8 in display.
ENCODERS = (("ENC", "TUNE"), ("VOL_ENC", "VOL"), ("BAND_ENC", "MENU"))


def gpio_nets():
    """Net name for every GPIO the design uses, cross-checked with the wiring page."""
    k, x, _, pins = wiring_page.plan()
    g = lambda s: k["HL2_" + s]  # noqa: E731
    P = wiring_page.PLANNED
    nets = {
        "LCD_SCLK": g("LCD_PIN_SCLK"), "LCD_MOSI": g("LCD_PIN_MOSI"), "LCD1_CS": g("LCD_PIN_CS"),
        "LCD_DC": g("LCD_PIN_DC"), "LCD2_CS": P["LCD2_CS"], "LCD3_CS": P["LCD3_CS"],
        "LCD_MISO": P["LCD_MISO"], "TOUCH_CS": P["TOUCH_CS"], "PANEL_SPARE": P["PANEL_SPARE"],
        "I2S_MCLK": g("I2S_PIN_MCLK"), "I2S_BCLK": g("I2S_PIN_BCLK"), "I2S_LRCLK": g("I2S_PIN_WS"),
        "I2S_TX": g("I2S_PIN_DOUT"), "I2S_RX": P["CODEC_RX"],
        "ETH_SCLK": P["W5500_SCLK"], "ETH_MOSI": P["W5500_MOSI"], "ETH_MISO": P["W5500_MISO"],
        "ETH_CS": P["W5500_CS"], "ETH_INT": P["W5500_INT"],
        "I2C_SDA": g("I2C_PIN_SDA"), "I2C_SCL": g("I2C_PIN_SCL"), "IOX_INT": g("IOX_PIN_INT"),
        "BUCK_SYNC": g("BUCK_SYNC_PIN"),
    }
    for sym, short in ENCODERS:
        nets["ENC_%s_A" % short] = g(sym + "_PIN_A")
        nets["ENC_%s_B" % short] = g(sym + "_PIN_B")
        assert g(sym + "_PIN_SW") < 0, "a switch moved to a GPIO: add it here"
    assert g("LCD_PIN_RST") < 0, "display reset moved to a GPIO: add it here"
    used = {p[0] for p in pins}
    mine = set(nets.values())
    if used != mine:
        sys.exit("GPIO plan differs from wiring_page.py: %s" % sorted(used ^ mine))
    return {v: n for n, v in nets.items()}, k, x


def netlist():
    by_gpio, k, x = gpio_nets()
    parts = []
    add = lambda *a, **kw: parts.append(Part(*a, **kw))  # noqa: E731

    # --- dev board headers (the DevKitC-1 plugs into these) ---
    def header(col):
        m = {}
        for i, name in enumerate(col):
            n = str(i + 1)
            if name == "GND":
                m[n] = "GND"
            elif name == "5V":
                m[n] = "5V_DEV"
            elif name == "3V3":
                m[n] = "3V3_DEV"  # only to J16: the prototype's link to our 3.3 V rail
            elif isinstance(name, int) and name in by_gpio:
                m[n] = by_gpio[name]
        return m  # RST stays unconnected; its 3V3 reaches our rail only through J16's shunt
    add("J11", "Connector_Generic:Conn_01x22", "DevKitC-1 left header", "Connector_PinSocket_2.54mm:PinSocket_1x22_P2.54mm_Vertical",
        header(wiring_page.LEFT), "mcu", place=("U1s1", "row", 22, 0))
    add("J12", "Connector_Generic:Conn_01x22", "DevKitC-1 right header", "Connector_PinSocket_2.54mm:PinSocket_1x22_P2.54mm_Vertical",
        header(wiring_page.RIGHT), "mcu", place=("U1s2", "row", 22, 0))

    # --- Teensy audio board Rev D: Teensy 4 pin rows, USB end at the top ---
    left = ["GND"] + list(range(0, 13))
    right = ["VIN", "GND", "3V3"] + list(range(23, 12, -1))
    audio = {7: "I2S_TX", 8: "I2S_RX", 18: "I2C_SDA", 19: "I2C_SCL", 20: "I2S_LRCLK", 21: "I2S_BCLK",
             23: "I2S_MCLK", "GND": "GND", "3V3": "3V3_AUDIO"}
    for ref, col, box in (("J13", left, "U2s1"), ("J14", right, "U2s2")):
        add(ref, "Connector_Generic:Conn_01x14", "Audio board " + ("GND,0-12" if col is left else "VIN,GND,3V3,23-13"),
            "Connector_PinSocket_2.54mm:PinSocket_1x14_P2.54mm_Vertical",
            {str(i + 1): audio[c] for i, c in enumerate(col) if c in audio}, "audio", place=(box, "col", 14, 0))

    # --- W5500 module (DIYables-style), 2x5 header, confirmed by the user 2026-12-31.
    # The module numbers its header by column: 1-5 down one side (NC, INT, RST,
    # GND, 5V), 6-10 down the other (SCLK, SCS, MOSI, MISO, 3.3V). J15 numbers
    # across the rows (odd/even), so J15 pin 2r-1 is module pin r and J15 pin 2r
    # is module pin 5+r. The module plugs in face down (its header points up
    # from its component side), jack toward the left board edge: turned over
    # like a page, its 1-5 column lands on J15's odd (right-hand) column with
    # pin 1 at the top, which is this mapping. The module runs from our 3.3 V;
    # its 5V input (to its own regulator) stays unconnected so that regulator
    # isn't fed from both ends.
    add("J15", "Connector_Generic:Conn_02x05_Odd_Even", "W5500 module", "Connector_PinSocket_2.54mm:PinSocket_2x05_P2.54mm_Vertical",
        {"2": "ETH_SCLK", "3": "ETH_INT", "4": "ETH_CS", "5": "ETH_RST", "6": "ETH_MOSI",
         "7": "GND", "8": "ETH_MISO", "10": "+3V3"}, "eth", place=("U7s", "box", 0, 0))

    # --- expanders ---
    def iox(addr, p):
        m = {"8": "GND", "16": "+3V3", "15": "I2C_SDA", "14": "I2C_SCL", "13": "IOX_INT"}
        for i in range(3):
            m[str(i + 1)] = "+3V3" if addr >> i & 1 else "GND"
        for bit, net in p.items():
            m[str(bit + 4 if bit < 4 else bit + 5)] = net  # P0-P3 on 4-7, P4-P7 on 9-12
        return m
    spare_in = {b: "IN_P%d" % b for b in range(4, 8)}
    assert k.get("HL2_GAIN_ENC") != "y", "the RF gain encoder's pins are the 2.8 in display's"
    # T_IRQ (open drain) on the RF gain switch's old input: the PCF8574's weak
    # pull-up holds it high between touches.
    sw = {x["IN_SW_TUNE"]: "SW_TUNE", x["IN_SW_VOL"]: "SW_VOL", x["IN_SW_GAIN"]: "TOUCH_IRQ", x["IN_SW_BAND"]: "SW_MENU"}
    spare_out = {b: "OUT_P%d" % b for b in range(3, 8)}  # P2 (amplifier enable) unused with the codec
    outs = {x["OUT_LCD_RST"]: "LCD_RST", x["OUT_ETH_RST"]: "ETH_RST", **spare_out}
    add("U4", "Interface_Expansion:PCF8574T", "PCA8574D (in, 0x%02X)" % k["HL2_IOX_IN_ADDR"],
        "Package_SO:SOIC-16W_7.5x10.3mm_P1.27mm", iox(k["HL2_IOX_IN_ADDR"], {**sw, **spare_in}), "iox", place=("U4", 0, 0, 90))
    add("U3", "Interface_Expansion:PCF8574T", "PCA8574D (out, 0x%02X)" % k["HL2_IOX_OUT_ADDR"],
        "Package_SO:SOIC-16W_7.5x10.3mm_P1.27mm", iox(k["HL2_IOX_OUT_ADDR"], outs), "iox", place=("U3", 0, 0, 90))
    add("R1", "Device:R", "4k7", R0805, {"1": "+3V3", "2": "I2C_SDA"}, "iox", place=("R1", 0, 0, 0))
    add("R2", "Device:R", "4k7", R0805, {"1": "+3V3", "2": "I2C_SCL"}, "iox", place=("R2", 0, 0, 0))
    add("C4", "Device:C", "100n", "Capacitor_SMD:C_0805_2012Metric", {"1": "+3V3", "2": "GND"}, "iox", place=("C4", 0, 0, 0))
    add("C5", "Device:C", "100n", "Capacitor_SMD:C_0805_2012Metric", {"1": "+3V3", "2": "GND"}, "iox", place=("C5", 0, 0, 0))
    # GND and 3.3 V at the start and GND at the end, so a harness can wire a
    # switch (input pin to GND) or an LED (3.3 V through a resistor to an output
    # pin, driven low) to any signal pin.
    j10 = ["GND", "+3V3", "IN_P4", "IN_P5", "IN_P6", "IN_P7", "OUT_P3", "OUT_P4", "OUT_P5", "OUT_P6", "OUT_P7", "GND"]
    add("J10", "Connector_Generic:Conn_01x12", "Spare expander I/O", "Connector_JST:JST_XH_B12B-XH-A_1x12_P2.50mm_Vertical",
        {str(i + 1): n for i, n in enumerate(j10)}, "iox", place=("J10", 0, 0, 0))

    # --- front panel cables ---
    # One 26-way ribbon to the front panel board: three displays (two GC9A01
    # round, one 2.8 in ILI9341 with XPT2046 touch) and three encoders. Ribbon
    # conductor n is pin n. The clock has a ground on each side, and a ground
    # splits the display bus from the encoder lines. 5 V is for the 2.8 in
    # module's VCC (its own regulator); everything else on the panel runs
    # from 3.3 V.
    panel = ["+5V", "+3V3", "GND", "LCD_SCLK", "GND", "LCD_MOSI", "LCD_MISO", "LCD_DC", "LCD_RST",
             "LCD1_CS", "LCD2_CS", "LCD3_CS", "TOUCH_CS", "TOUCH_IRQ", "GND",
             "ENC_TUNE_A", "ENC_TUNE_B", "SW_TUNE", "ENC_VOL_A", "ENC_VOL_B", "SW_VOL",
             "ENC_MENU_A", "ENC_MENU_B", "SW_MENU", "PANEL_SPARE", "GND"]
    assert len(panel) == 26
    add("J1", "Connector_Generic:Conn_02x13_Odd_Even", "Front panel", "Connector_IDC:IDC-Header_2x13_P2.54mm_Vertical",
        {str(i + 1): n for i, n in enumerate(panel)}, "disp", place=("J1", 0, 0, 0))

    # --- power (power_page.py) ---
    pw = "pwr"
    add("J8", "Connector_Generic:Conn_01x02", "13.8 V in", "TerminalBlock_Phoenix:TerminalBlock_Phoenix_MKDS-1,5-2-5.08_1x02_P5.08mm_Horizontal",
        {"1": "VIN_RAW", "2": "GND"}, pw, place=("J8", 0, 0, 90))
    add("F1", "Device:Polyfuse", "1A hold", "Fuse:Fuse_1812_4532Metric", {"1": "VIN_RAW", "2": "VIN_F"}, pw, place=("F1", 0, 0, 0))
    add("D1", "Device:D_Schottky", "SS34", "Diode_SMD:D_SMA", {"2": "VIN_F", "1": "VIN_P"}, pw, place=("D1", 0, 0, 180))
    add("D2", "Device:D_TVS", "SMBJ18A", "Diode_SMD:D_SMB", {"1": "VIN_P", "2": "GND"}, pw, place=("D2", 0, 0, 0))
    add("C1", "Device:C_Polarized", "47u 35V", "Capacitor_SMD:CP_Elec_6.3x7.7", {"1": "VIN_P", "2": "GND"}, pw, place=("C1", 0, 0, 0))
    add("L1", "Device:L", "4.7u", "Inductor_SMD:L_Taiyo-Yuden_MD-4040", {"1": "VIN_P", "2": "VBUCK_IN"}, pw, place=("buck",))
    add("C6", "Device:C", "4.7u 50V", C1206, {"1": "VBUCK_IN", "2": "GND"}, pw, place=("buck",))
    add("C12", "Device:C", "4.7u 50V", C1206, {"1": "VBUCK_IN", "2": "GND"}, pw, place=("buck",))
    add("C9", "Device:C", "100n 50V", "Capacitor_SMD:C_0805_2012Metric", {"1": "VBUCK_IN", "2": "GND"}, pw,
        place=("buck",))  # 0805: EN runs between its pads
    add("R5", "Device:R", "100k", R0603, {"1": "VBUCK_IN", "2": "BUCK_EN"}, pw, place=("buck",))
    add("R6", "Device:R", "17k4", R0603, {"1": "BUCK_EN", "2": "GND"}, pw, place=("buck",))
    add("U5", NAME + ":LMR38020F", "LMR38020FDDAR", "Package_SO:TI_SO-PowerPAD-8",  # thermal vias: BUCK_VIAS
        {"1": "GND", "2": "BUCK_EN", "3": "VBUCK_IN", "4": "BUCK_RT", "5": "BUCK_FB", "7": "BUCK_BOOT",
         "8": "BUCK_SW", "9": "GND"}, pw, place=("buck",))
    add("R8", "Device:R", "52k3", R0603, {"1": "BUCK_RT", "2": "GND"}, pw, place=("buck",))
    add("R9", "Device:R", "10k", R0603, {"1": "BUCK_SYNC", "2": "BUCK_RT"}, pw, place=("buck",))
    add("C10", "Device:C", "100n", C0603, {"1": "BUCK_BOOT", "2": "BUCK_SW"}, pw, place=("buck",))
    add("L3", "Device:L", "15u", "Inductor_SMD:L_Bourns_SRN6045TA", {"1": "BUCK_SW", "2": "+5V"}, pw, place=("buck",))
    add("R3", "Device:R", "100k", R0603, {"1": "+5V", "2": "BUCK_FB"}, pw, place=("buck",))
    add("R4", "Device:R", "24k9", R0603, {"1": "BUCK_FB", "2": "GND"}, pw, place=("buck",))
    for i, ref in enumerate(("C2", "C13", "C14")):
        add(ref, "Device:C", "22u 25V", C1206, {"1": "+5V", "2": "GND"}, pw, place=("buck",))
    add("D3", "Device:D_Schottky", "SS14", "Diode_SMD:D_SMA", {"2": "+5V", "1": "5V_DEV"}, pw, place=("D3", 0.8, 0, 180))
    add("U6", "Regulator_Linear:LD1117S33TR_SOT223", "LD1117S33", "Package_TO_SOT_SMD:SOT-223-3_TabPin2",
        {"1": "GND", "2": "+3V3", "3": "+5V"}, pw, place=("U6", 0, 0, 0))
    add("C7", "Device:C", "10u", C1206, {"1": "+5V", "2": "GND"}, pw, place=("C7", 0, 0, 0))
    # Prototype power: with the power section unfitted, USB powers the dev board
    # and a shunt on J16 lets its own 3.3 V regulator feed our +3V3 rail. Never
    # fit the shunt with U6 fitted: two regulators would drive one rail.
    add("J16", "Connector_Generic:Conn_01x02", "3V3 from dev board", "Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical",
        {"1": "3V3_DEV", "2": "+3V3"}, pw, place=("J16", 0, 0, 0))
    add("C3", "Device:C", "10u", C1206, {"1": "+3V3", "2": "GND"}, pw, place=("C3", 0, 0, 0))
    add("L2", "Device:FerriteBead_Small", "600R@100MHz", "Inductor_SMD:L_0805_2012Metric", {"1": "+3V3", "2": "3V3_AUDIO"}, pw,
        place=("L2", 0, 0, 0))
    add("C8", "Device:C", "10u", C1206, {"1": "3V3_AUDIO", "2": "GND"}, pw, place=("C8", 0, 0, 0))
    for i, (hx, hy) in enumerate(pcb_placement.HOLES):
        add("H%d" % (i + 1), "Mechanical:MountingHole", "M3", "MountingHole:MountingHole_3.2mm_M3", {}, "mech",
            place=("hole", hx, hy, 0))
    return parts


# ---------------------------------------------------------------- schematic

GROUPS = [  # (group, title, origin x, origin y, row width), mm on an A3 sheet
    ("pwr", "Power: 13.8 V in, 5 V buck clocked by the ESP32, 3.3 V LDO", 15, 25, 390),
    ("mcu", "ESP32-S3-DevKitC-1 headers", 15, 130, 110),
    ("iox", "I/O expanders and I2C", 130, 130, 170),
    ("audio", "Teensy audio board (SGTL5000)", 305, 130, 105),
    ("eth", "W5500 Ethernet module", 305, 200, 105),
    ("disp", "Front panel: displays, touch, encoders", 130, 205, 170),
    ("mech", "Mounting", 15, 245, 100),
]
GRID = 2.54
STUB = 2.54


def snap(v, g=GRID):
    return round(v / g) * g


def label_len(net):
    return 1.0 * len(net) + 3


def sym_extent(pins, nets):
    """Box around the pins plus the labels hung on them, in schematic coords."""
    xs, ys = [0.0], [0.0]
    for n, _, _, x, y, a in pins:
        sx, sy = x, -y
        d = {0: (-1, 0), 180: (1, 0), 90: (0, 1), 270: (0, -1)}[a]
        L = STUB + (label_len(nets[n]) if n in nets else 1)
        xs += [sx, sx + d[0] * L]
        ys += [sy, sy + d[1] * L]
    return min(xs) - 2, min(ys) - 4, max(xs) + 2, max(ys) + 4


def schematic(parts):
    root = uid("root")
    libsyms, items, pin_types = {}, [], {}
    for p in parts + [Part("#FLG", "power:PWR_FLAG", "PWR_FLAG", "", {}, "")]:
        if p.lib_id not in libsyms:
            lib, name = p.lib_id.split(":")
            s = flat_symbol(lib, name)
            s[1] = Q(p.lib_id)
            libsyms[p.lib_id] = s
    # Nets fed only by passive parts need a PWR_FLAG for ERC: those with a
    # power input pin and no power output pin on them.
    for p in parts:
        for n, _, typ, *_ in pins_of(libsyms[p.lib_id]):
            if n in p.nets:
                pin_types.setdefault(p.nets[n], set()).add(typ)
    flags = sorted(net for net, t in pin_types.items() if "power_in" in t and "power_out" not in t)
    for i, net in enumerate(flags):
        parts.append(Part("#FLG%02d" % (i + 1), "power:PWR_FLAG", "PWR_FLAG", "", {"1": net}, "pwr"))

    def wire(a, b, key):
        items.append(["wire", ["pts", ["xy", num(a[0]), num(a[1])], ["xy", num(b[0]), num(b[1])]],
                      ["stroke", ["width", "0"], ["type", "default"]], ["uuid", q(uid("w", key))]])

    for g, title, gx, gy, gw in GROUPS:
        members = [p for p in parts if p.group == g]
        items.append(["text", q(title), ["exclude_from_sim", "no"], ["at", num(gx), num(gy - 8), "0"],
                      ["effects", ["font", ["size", "2.54", "2.54"], ["bold", "yes"]], ["justify", "left", "bottom"]],
                      ["uuid", q(uid("title", g))]])
        cx, cy, row_h = gx, gy, 0.0
        for p in members:
            pins = pins_of(libsyms[p.lib_id])
            p.pin_names = {n: nm for n, nm, *_ in pins}
            x0, y0, x1, y1 = sym_extent(pins, p.nets)
            w, h = x1 - x0, y1 - y0
            if cx + w > gx + gw and cx > gx:
                cx, cy, row_h = gx, cy + row_h + 6, 0.0
            ox, oy = snap(cx - x0), snap(cy - y0)
            cx += w + 4
            row_h = max(row_h, h)
            su = uid("sym", p.ref)
            p.uuid = su
            hidden_ref = p.ref.startswith("#")
            inst = ["symbol", ["lib_id", q(p.lib_id)], ["at", num(ox), num(oy), "0"], ["unit", "1"],
                    ["exclude_from_sim", "no"], ["in_bom", "no" if hidden_ref or p.group == "mech" else "yes"],
                    ["on_board", "no" if hidden_ref else "yes"], ["dnp", "no"], ["uuid", q(su)],
                    ["property", q("Reference"), q(p.ref), ["at", num(ox), num(oy + y0 + 1.5), "0"], font(hidden_ref)],
                    ["property", q("Value"), q(p.value), ["at", num(ox), num(oy + y1 - 1.5), "0"], font(hidden_ref)],
                    ["property", q("Footprint"), q(p.fp), ["at", num(ox), num(oy), "0"], font(True)],
                    ["property", q("Datasheet"), q("~"), ["at", num(ox), num(oy), "0"], font(True)]]
            for n, *_ in pins:
                inst.append(["pin", q(n), ["uuid", q(uid("pin", p.ref, n))]])
            inst.append(["instances", ["project", q(NAME), ["path", q("/" + root), ["reference", q(p.ref)], ["unit", "1"]]]])
            items.append(inst)
            for n, _, _, x, y, a in pins:
                px, py = ox + x, oy - y
                if n not in p.nets:
                    items.append(["no_connect", ["at", num(px), num(py)], ["uuid", q(uid("nc", p.ref, n))]])
                    continue
                d = {0: (-1, 0), 180: (1, 0), 90: (0, 1), 270: (0, -1)}[a]
                ex, ey = px + d[0] * STUB, py + d[1] * STUB
                wire((px, py), (ex, ey), (p.ref, n))
                ang, just = {(-1, 0): (180, "right"), (1, 0): (0, "left"), (0, 1): (270, "right"), (0, -1): (90, "left")}[d]
                items.append(["label", q(p.nets[n]), ["at", num(ex), num(ey), str(ang)], ["fields_autoplaced", "yes"],
                              ["effects", ["font", ["size", "1.27", "1.27"]], ["justify", just, "bottom"]],
                              ["uuid", q(uid("lbl", p.ref, n))]])
    sch = ["kicad_sch", ["version", "20250114"], ["generator", q("eeschema")], ["generator_version", q("9.0")],
           ["uuid", q(root)], ["paper", q("A3")],
           ["title_block", ["title", q("HL2 host (trial)")], ["comment", "1", q("Generated by tools/kicad_gen.py: edit the script, not this file")],
            ["comment", "2", q("Module pin orders (audio board, W5500, displays) are unverified")]],
           ["lib_symbols"] + list(libsyms.values())] + items + [
           ["sheet_instances", ["path", q("/"), ["page", q("1")]]], ["embedded_fonts", "no"]]
    (OUT / (NAME + ".kicad_sch")).write_text(dump(sch) + "\n")
    return root, flags


# ---------------------------------------------------------------- board

DEBUG = "-v" in sys.argv
OX, OY = 50.0, 50.0  # board's top-left corner on the KiCad page


# The buck regulator is laid out pad by pad around U5 instead of from the
# placement boxes, and its critical copper is drawn here, locked, before the
# autorouter sees the board. What decides how noisy a buck is:
#   - the input loop, C9 then C6/C12 to VIN (pin 3) and GND (pin 1): its
#     current is chopped every cycle, so it is kept to a few mm;
#   - the switch node, SW (pin 8) to C10 and L3: a 13.8 V square wave, kept
#     small and on the side away from the feedback;
#   - the boot cap C10 on BOOT/SW with no vias;
#   - the feedback divider R3/R4 at FB (pin 5), sensing 5 V at the output caps.
# Coordinates are mm from U5's centre, U5 unrotated (pins 1-4 down its left
# side, 5-8 up its right). BUCK_AT moves the whole block; pcb_placement.py's
# boxes for these parts are their courtyards and follow it by hand.
BUCK_AT = (35.5, 9.0)
BUCK_PADS = {  # ref: where its pad 1 and pad 2 centres go (U5: pads 1 and 8)
    "U5": ((-2.78, -1.905), (2.78, -1.905)),
    "C9": ((-5.1, 0.315), (-5.1, -1.585)),  # 100n hard against VIN (pin 3) and GND (pin 1)
    "C6": ((-7.35, 0.84), (-7.35, -2.11)),
    "C12": ((-9.75, 0.84), (-9.75, -2.11)),
    "L1": ((-6.5, 6.2), (-6.5, 3.4)),  # input filter, feeding the caps from below
    "R5": ((-11.85, 1.015), (-11.85, -0.635)),  # EN divider on the input rail, beyond C12
    "R6": ((-13.55, -0.635), (-13.55, -2.285)),
    "R8": ((-2.825, 3.7), (-1.175, 3.7)),  # RT under pin 4
    "R9": ((-1.175, 5.4), (-2.825, 5.4)),
    "C10": ((4.85, -0.495), (4.85, -2.045)),  # BOOT, SW
    "L3": ((7.175, -1.905), (11.325, -1.905)),  # pad 1 in line with SW
    "C2": ((7.0, 2.325), (7.0, 5.275)),
    "C13": ((9.4, 2.325), (9.4, 5.275)),
    "C14": ((11.8, 2.325), (11.8, 5.275)),
    "R4": ((1.475, 3.7), (3.125, 3.7)),  # FB divider under pin 5, away from L3
    "R3": ((3.125, 5.4), (1.475, 5.4)),
}
BUCK_TRACKS = [  # (net, width, points), all on F.Cu
    ("VBUCK_IN", 0.6, [(-9.75, 0.84), (-7.35, 0.84), (-5.1, 0.315), (-2.7, 0.635)]),
    ("VBUCK_IN", 0.6, [(-6.5, 3.4), (-7.35, 0.84)]),
    ("VBUCK_IN", 0.25, [(-9.75, 0.84), (-11.85, 1.015)]),  # R5's DC tap
    ("GND", 0.6, [(-9.75, -2.11), (-7.35, -2.11), (-5.1, -1.585), (-2.7, -1.905)]),
    ("GND", 0.6, [(-9.75, -2.11), (-9.75, -3.6)]),
    ("GND", 0.6, [(-7.35, -2.11), (-7.35, -3.6)]),
    ("GND", 0.25, [(-13.55, -2.285), (-13.55, -3.5)]),
    ("GND", 0.6, [(-5.1, -1.585), (-5.1, -2.9)]),  # C9 to its via
    # EN leaves pin 2 between the input-loop tracks, under C9, C6 and C12
    # (between their pads) to R5/R6: top layer, no via
    ("BUCK_EN", 0.2, [(-2.7, -0.635), (-11.85, -0.635), (-13.55, -0.635)]),
    ("BUCK_SW", 0.6, [(2.7, -1.905), (4.85, -2.045)]),
    ("BUCK_SW", 1.0, [(4.85, -2.045), (7.175, -1.905)]),
    ("BUCK_BOOT", 0.6, [(2.7, -0.635), (4.85, -0.495)]),
    ("+5V", 0.8, [(11.325, -1.905), (11.8, 2.325), (9.4, 2.325), (7.0, 2.325)]),
    ("+5V", 0.25, [(3.125, 5.4), (4.9, 5.4), (4.9, 2.325), (7.0, 2.325)]),  # FB sense from the output caps
    ("BUCK_FB", 0.25, [(2.7, 1.905), (1.475, 3.7), (1.475, 5.4)]),
    ("BUCK_RT", 0.25, [(-2.7, 1.905), (-2.825, 3.7), (-2.825, 5.4)]),
] + [("GND", 0.6, [(x, 5.275), (x, 6.6)]) for x in (7.0, 9.4, 11.8)]
BUCK_VIAS = [  # (net, x, y, diameter, drill): GND stitching by the caps, then the thermal pad's
    ("GND", -9.75, -3.6, 0.7, 0.35), ("GND", -7.35, -3.6, 0.7, 0.35), ("GND", -13.55, -3.5, 0.7, 0.35),
    ("GND", -5.1, -2.9, 0.7, 0.35),
    ("GND", 7.0, 6.6, 0.7, 0.35), ("GND", 9.4, 6.6, 0.7, 0.35), ("GND", 11.8, 6.6, 0.7, 0.35),
]
# The thermal pad: TI (SNVSC40E, 9.5.1.1) asks for at least a 4 x 3 array of
# 10-mil vias spread evenly under it. Pad 2.41 x 3.1 mm: 3 x 4 at 0.8 mm,
# 0.3 mm drills (the board's minimum hole; more copper, not less).
BUCK_VIAS += [("GND", x, y, 0.6, 0.3) for x in (-0.8, 0.0, 0.8) for y in (-1.2, -0.4, 0.4, 1.2)]
# Bottom-layer rule area over the block: no tracks (vias and the ground pour
# only). The inner planes are whole anyway; this keeps routed signals off
# the far face of the regulator too, so its noisy copper stays on top (TI:
# GND, VIN and SW on one side of the planes, sensitive routes on the other).
BUCK_PLANE = ((-14.7, -5.4), (13.2, 7.3))


def buck_copper(pn, b, net, mm):
    """BUCK_TRACKS and BUCK_VIAS, locked (the autorouter keeps off them), and BUCK_PLANE."""
    bx, by = BUCK_AT
    items = []
    for name, w, pts in BUCK_TRACKS:
        for (x0, y0), (x1, y1) in zip(pts, pts[1:]):
            t = pn.PCB_TRACK(b)
            t.SetStart(mm(bx + x0, by + y0))
            t.SetEnd(mm(bx + x1, by + y1))
            t.SetWidth(pn.FromMM(w))
            t.SetLayer(pn.F_Cu)
            t.SetNet(net(name))
            t.SetLocked(True)
            b.Add(t)
            items.append(t)
    for name, x, y, d, drill in BUCK_VIAS:
        v = pn.PCB_VIA(b)
        v.SetViaType(pn.VIATYPE_THROUGH)
        v.SetPosition(mm(bx + x, by + y))
        v.SetLayerPair(pn.F_Cu, pn.B_Cu)
        v.SetWidth(pn.FromMM(d))
        v.SetDrill(pn.FromMM(drill))
        v.SetNet(net(name))
        v.SetLocked(True)
        b.Add(v)
        items.append(v)
    (x0, y0), (x1, y1) = BUCK_PLANE
    z = pn.ZONE(b)
    z.SetLayer(pn.B_Cu)
    z.SetIsRuleArea(True)
    z.SetDoNotAllowTracks(True)
    z.SetDoNotAllowVias(False)
    z.SetDoNotAllowPads(False)
    z.SetDoNotAllowCopperPour(False)
    z.SetDoNotAllowFootprints(False)
    z.SetZoneName("buck plane: no tracks")
    o = z.Outline()
    o.NewOutline()
    for x, y in ((x0, y0), (x1, y0), (x1, y1), (x0, y1)):
        o.Append(mm(bx + x, by + y))
    b.Add(z)
    items.append(z)
    return items


def board(parts, root):
    import pcbnew as pn
    mm = lambda x, y: pn.VECTOR2I_MM(OX + x, OY + y)  # noqa: E731
    b = pn.CreateEmptyBoard()
    b.SetCopperLayerCount(LAYERS)
    for inner in (pn.In1_Cu, pn.In2_Cu):  # ground planes, not routing layers
        b.SetLayerType(inner, pn.LT_POWER)
    boxes = {i.ref: i for i in pcb_placement.placement()}
    nets = {}

    def net(name):
        if name not in nets:
            n = pn.NETINFO_ITEM(b, "/" + name)  # local labels name their nets from the root sheet
            b.Add(n)
            nets[name] = n
        return nets[name]

    buck = []
    for p in parts:
        if p.ref.startswith("#"):
            continue
        lib, name = p.fp.split(":")
        print("fp", p.ref, flush=True) if DEBUG else None
        fp = pn.FootprintLoad(str(KLIB / "footprints" / (lib + ".pretty")), name)
        if fp is None:
            sys.exit("footprint not found: " + p.fp)
        fp.SetFPID(pn.LIB_ID(lib, name))
        fp.SetReference(p.ref)
        fp.SetValue(p.value)
        fp.SetPath(pn.KIID_PATH("/" + p.uuid))
        fp.SetSheetname("Root")
        fp.SetSheetfile(NAME + ".kicad_sch")
        b.Add(fp)
        for pad in fp.Pads():
            n = pad.GetNumber()
            if n in p.nets:
                pad.SetNet(net(p.nets[n]))
            elif n in p.pin_names:  # what "Update PCB from Schematic" would call a no-connect pin's net
                nn = "unconnected-(%s-%s-Pad%s)" % (p.ref, p.pin_names[n], n)
                if nn not in nets:
                    nets[nn] = pn.NETINFO_ITEM(b, nn)
                    b.Add(nets[nn])
                pad.SetNet(nets[nn])
        if p.place[0] == "buck":
            (x1, y1), (x2, y2) = BUCK_PADS[p.ref]
            bx, by = BUCK_AT
            place_by_pads(pn, fp, "8" if p.ref == "U5" else "2", mm(bx + x1, by + y1), mm(bx + x2, by + y2))
            for pad in fp.Pads():  # solid to the pours: no thermal spokes in the current loops
                if pad.GetNetname() == "/GND":
                    pad.SetLocalZoneConnection(pn.ZONE_CONNECTION_FULL)
            buck.append(fp)
            continue
        box, a1, a2, a3 = p.place
        if box == "hole":
            fp.SetPosition(mm(a1, a2))
            continue
        it = boxes[box]
        if a1 in ("row", "col"):  # a pin header under a module: pin 1 and pin n where the module needs them
            n = a2
            if a1 == "row":  # dev board, lying with USB to the left: pin 1 at the far (right) end
                y = it.y + it.h / 2
                p1, pn_ = (it.x + 1.27 + (n - 1) * 2.54, y), (it.x + 1.27, y)
            else:  # audio board rows run top to bottom, pin 1 at the top
                xx = it.x + it.w / 2
                p1, pn_ = (xx, it.y + 1.27), (xx, it.y + 1.27 + (n - 1) * 2.54)
            place_by_pads(pn, fp, str(n), mm(*p1), mm(*pn_))
            continue
        if a1 == "box":
            fp.SetOrientationDegrees(0)
        else:
            fp.SetOrientationDegrees(a3)
        bb = None
        for pad in fp.Pads():  # centre on the pads: text and courtyard would skew it
            pb = pad.GetBoundingBox()
            if bb is None:
                bb = pb
            else:
                bb.Merge(pb)  # in place: its return value is a non-owning alias, never keep it
        c = bb.GetCenter()
        want = mm(it.x + it.w / 2 + (a1 if a1 != "box" else 0), it.y + it.h / 2 + (a2 if a1 != "box" else 0))
        fp.Move(pn.VECTOR2I(want.x - c.x, want.y - c.y))

    # the buck block moves as one in pcbnew: select any part of it and drag
    g = pn.PCB_GROUP(b)
    g.SetName("Buck regulator")
    b.Add(g)
    for it in buck + buck_copper(pn, b, net, mm):
        g.AddItem(it)

    # outline
    for (x0, y0), (x1, y1) in (((0, 0), (100, 0)), ((100, 0), (100, 100)), ((100, 100), (0, 100)), ((0, 100), (0, 0))):
        s = pn.PCB_SHAPE(b)
        s.SetShape(pn.SHAPE_T_SEGMENT)
        s.SetStart(mm(x0, y0))
        s.SetEnd(mm(x1, y1))
        s.SetLayer(pn.Edge_Cuts)
        s.SetWidth(pn.FromMM(0.1))
        b.Add(s)
    # module outlines, for the eye
    for it in boxes.values():
        if it.layer != "module":
            continue
        s = pn.PCB_SHAPE(b)
        s.SetShape(pn.SHAPE_T_RECT)
        s.SetStart(mm(it.x, it.y))
        s.SetEnd(mm(it.x + it.w, it.y + it.h))
        s.SetLayer(pn.Dwgs_User)
        s.SetWidth(pn.FromMM(0.15))
        b.Add(s)
        t = pn.PCB_TEXT(b)
        t.SetText(it.title)
        t.SetLayer(pn.Dwgs_User)
        t.SetPosition(mm(it.x + it.w / 2, it.y + 3))
        t.SetTextSize(pn.VECTOR2I_MM(1.5, 1.5))
        b.Add(t)

    j16 = boxes["J16"]  # the warning goes on the board itself
    for i, line in enumerate(("DEV 3V3", "NOT WITH U6")):
        t = pn.PCB_TEXT(b)
        t.SetText(line)
        t.SetLayer(pn.F_SilkS)
        t.SetTextSize(pn.VECTOR2I_MM(1.0, 1.0))
        t.SetTextThickness(pn.FromMM(0.15))
        t.SetPosition(mm(j16.x - 6.0, j16.y + 1.6 + i * 1.8))
        b.Add(t)

    place_refs(pn, b, mm)

    def zone(layer, pts, netname=None, keepout=False, name=""):
        z = pn.ZONE(b)
        z.SetLayer(layer)
        if keepout:
            ls = pn.LSET()
            for lay in (pn.F_Cu, pn.In1_Cu, pn.In2_Cu, pn.B_Cu):
                ls.AddLayer(lay)
            z.SetLayerSet(ls)
            z.SetIsRuleArea(True)
            z.SetDoNotAllowCopperPour(True)
            z.SetDoNotAllowTracks(True)
            z.SetDoNotAllowVias(True)
            z.SetDoNotAllowPads(True)
            z.SetDoNotAllowFootprints(False)
        else:
            z.SetNet(net(netname))
            z.SetLocalClearance(pn.FromMM(0.3))
            z.SetMinThickness(pn.FromMM(0.25))
            z.SetPadConnection(pn.ZONE_CONNECTION_THERMAL)
        z.SetZoneName(name)
        o = z.Outline()
        o.NewOutline()
        for x, y in pts:
            o.Append(mm(x, y))
        b.Add(z)
        return z

    ko = boxes["KO"]
    zone(pn.F_Cu, [(ko.x, ko.y), (ko.x + ko.w, ko.y), (ko.x + ko.w, 100), (ko.x, 100)], keepout=True, name="antenna keepout")
    edge = [(0.5, 0.5), (99.5, 0.5), (99.5, 99.5), (0.5, 99.5)]
    zone(pn.B_Cu, edge, "GND", name="GND bottom")
    zone(pn.F_Cu, edge, "GND", name="GND top")
    zone(pn.In1_Cu, edge, "GND", name="GND plane 1")
    zone(pn.In2_Cu, edge, "GND", name="GND plane 2")
    # The inner layers stay whole: they are typed as power planes (above), so
    # the router keeps tracks off them. (A no-tracks rule area there would reach
    # Freerouting as a keepout that blocks vias too.)

    ds = b.GetDesignSettings()
    ds.SetCopperLayerCount(LAYERS)
    jlc_rules(pn, ds)
    b.BuildConnectivity()
    path = OUT / (NAME + ".kicad_pcb")
    pn.SaveBoard(str(path), b)
    # ZONE_FILLER crashes on a board built in memory; on one loaded from its
    # file (which sets up the project around it) it works.
    b = pn.LoadBoard(str(path))
    pn.ZONE_FILLER(b).Fill(b.Zones())
    pn.SaveBoard(str(path), b)
    add_stackup(path)
    return len(nets)


# JLCPCB's published limits for a 4-layer FR-4 board, 1 oz outer and 0.5 oz
# inner copper (jlcpcb.com/capabilities/pcb-capabilities), mm. Track and gap
# 0.10 (the smallest without a surcharge; the net classes stay far wider).
# Vias stay at or above 0.2 mm holes and 0.45 mm pads, the smallest that costs
# nothing extra. Copper to the routed edge is kept at 0.5 (JLCPCB: 0.2,
# routing +-0.2).
LAYERS = 4
JLC = {"track": 0.10, "clearance": 0.10, "via": 0.45, "hole": 0.2, "via_ring": 0.075,
       "hole_to_hole": 0.2, "hole_clearance": 0.2, "edge": 0.5, "silk_text": 1.0, "silk_line": 0.15}
# The limits that differ for component (PTH) pads, as custom DRC rules.
JLC_DRU = """(version 1)
# JLCPCB, 4-layer, 1 oz outer / 0.5 oz inner: limits for plated component holes.
(rule "JLCPCB: PTH annular ring"
  (constraint annular_width (min 0.2mm))
  (condition "A.Type == 'Pad'"))
(rule "JLCPCB: PTH hole to copper"
  (constraint hole_clearance (min 0.28mm))
  (condition "A.Type == 'Pad'"))
(rule "JLCPCB: PTH hole to inner-layer copper"
  (layer inner)
  (constraint hole_clearance (min 0.3mm))
  (condition "A.Type == 'Pad'"))
(rule "JLCPCB: pad hole to pad hole"
  (constraint hole_to_hole (min 0.45mm))
  (condition "A.Type == 'Pad' && B.Type == 'Pad'"))
"""
# 1.6 mm, 4 layers: signal / GND / GND / signal, 1 oz (35 um) outer and
# 0.5 oz inner copper, leaded HASL. Dielectric thicknesses are nominal (7628
# prepreg either side of a core), close to JLCPCB's standard 4-layer build;
# nothing here depends on them. The API can't reach the stackup, so it goes
# into the file.
STACKUP = """\t\t(stackup
\t\t\t(layer "F.SilkS" (type "Top Silk Screen"))
\t\t\t(layer "F.Paste" (type "Top Solder Paste"))
\t\t\t(layer "F.Mask" (type "Top Solder Mask") (thickness 0.01))
\t\t\t(layer "F.Cu" (type "copper") (thickness 0.035))
\t\t\t(layer "dielectric 1" (type "prepreg") (thickness 0.21) (material "FR4") (epsilon_r 4.4) (loss_tangent 0.02))
\t\t\t(layer "In1.Cu" (type "copper") (thickness 0.0175))
\t\t\t(layer "dielectric 2" (type "core") (thickness 1.065) (material "FR4") (epsilon_r 4.6) (loss_tangent 0.02))
\t\t\t(layer "In2.Cu" (type "copper") (thickness 0.0175))
\t\t\t(layer "dielectric 3" (type "prepreg") (thickness 0.21) (material "FR4") (epsilon_r 4.4) (loss_tangent 0.02))
\t\t\t(layer "B.Cu" (type "copper") (thickness 0.035))
\t\t\t(layer "B.Mask" (type "Bottom Solder Mask") (thickness 0.01))
\t\t\t(layer "B.Paste" (type "Bottom Solder Paste"))
\t\t\t(layer "B.SilkS" (type "Bottom Silk Screen"))
\t\t\t(copper_finish "HAL SnPb")
\t\t\t(dielectric_constraints no)
\t\t)
"""


def jlc_rules(pn, ds):
    ds.m_TrackMinWidth = pn.FromMM(JLC["track"])
    ds.m_MinClearance = pn.FromMM(JLC["clearance"])
    ds.m_ViasMinSize = pn.FromMM(JLC["via"])
    ds.m_MinThroughDrill = pn.FromMM(JLC["hole"])
    ds.m_ViasMinAnnularWidth = pn.FromMM(JLC["via_ring"])
    ds.m_HoleToHoleMin = pn.FromMM(JLC["hole_to_hole"])
    ds.m_HoleClearance = pn.FromMM(JLC["hole_clearance"])
    ds.m_CopperEdgeClearance = pn.FromMM(JLC["edge"])
    ds.m_MinSilkTextHeight = pn.FromMM(JLC["silk_text"])
    ds.m_MinSilkTextThickness = pn.FromMM(JLC["silk_line"])
    (OUT / (NAME + ".kicad_dru")).write_text(JLC_DRU)


def add_stackup(path):
    text = path.read_text()
    if "(stackup" in text:
        return
    i = text.index("\t(setup\n") + len("\t(setup\n")
    path.write_text(text[:i] + STACKUP + text[i:])


def place_refs(pn, b, mm):
    """Move each footprint's reference text to the first clear spot: its
    library position if nothing is in the way, else beside its body (above,
    below, left, right, then further out). Clear means off every pad, every
    silkscreen line and every reference already placed, and inside the board.
    The text stays 1.0 mm high (JLCPCB's minimum), horizontal first."""
    M = pn.FromMM(0.2)  # silk to pad / silk to silk

    def grow(bb, d):
        return pn.BOX2I(pn.VECTOR2I(bb.GetX() - d, bb.GetY() - d),
                        pn.VECTOR2I(bb.GetWidth() + 2 * d, bb.GetHeight() + 2 * d))

    fixed = []  # boxes text must avoid
    for fp in b.GetFootprints():
        fixed += [grow(p.GetBoundingBox(), M) for p in fp.Pads()]
        for g in fp.GraphicalItems():
            if g.GetLayer() != pn.F_SilkS or g.GetClass() != "PCB_SHAPE":
                continue
            if g.GetShape() == pn.SHAPE_T_RECT:  # its four edges, not the inside
                x0, y0, x1, y1 = g.GetStart().x, g.GetStart().y, g.GetEnd().x, g.GetEnd().y
                for a, c in (((x0, y0), (x1, y0)), ((x1, y0), (x1, y1)), ((x1, y1), (x0, y1)), ((x0, y1), (x0, y0))):
                    bb = pn.BOX2I(pn.VECTOR2I(min(a[0], c[0]), min(a[1], c[1])),
                                  pn.VECTOR2I(abs(a[0] - c[0]) + 1, abs(a[1] - c[1]) + 1))
                    fixed.append(grow(bb, M))
            else:
                fixed.append(grow(g.GetBoundingBox(), M))
    for d in b.GetDrawings():
        if d.GetLayer() == pn.F_SilkS:
            fixed.append(grow(d.GetBoundingBox(), M))
    edge = pn.FromMM(0.5)
    o = mm(0, 0)
    inside = pn.BOX2I(pn.VECTOR2I(o.x + edge, o.y + edge), pn.VECTOR2I(pn.FromMM(100) - 2 * edge, pn.FromMM(100) - 2 * edge))

    def clear(t):
        bb = t.GetBoundingBox()
        if not inside.Contains(bb):
            return False
        return not any(bb.Intersects(o) for o in fixed)

    moved, hidden = [], []
    for fp in sorted(b.GetFootprints(), key=lambda f: f.GetReference()):
        t = fp.Reference()
        if not t.IsVisible():
            continue
        t.SetTextSize(pn.VECTOR2I_MM(1.0, 1.0))
        t.SetTextThickness(pn.FromMM(0.15))
        if clear(t):
            fixed.append(grow(t.GetBoundingBox(), M))
            continue
        body = None  # pads plus the footprint's own silk
        for p in fp.Pads():
            if body is None:
                pb = p.GetBoundingBox()
                body = pn.BOX2I(pn.VECTOR2I(pb.GetX(), pb.GetY()), pn.VECTOR2I(pb.GetWidth(), pb.GetHeight()))
            else:
                body.Merge(p.GetBoundingBox())  # in place; never keep its return value
        for g in fp.GraphicalItems():
            if g.GetLayer() == pn.F_SilkS:
                body.Merge(g.GetBoundingBox())
        cx, cy = body.GetCenter().x, body.GetCenter().y
        hw, hh = body.GetWidth() // 2, body.GetHeight() // 2
        spot = None
        if fp.GetReference().startswith("U"):  # an IC's own middle, between its pad rows, when clear
            t.SetTextAngleDegrees(0)
            t.SetPosition(pn.VECTOR2I(int(cx), int(cy)))
            if clear(t):
                spot = (cx, cy)
        for gap in () if spot else (0.35, 0.8, 1.5, 2.5, 3.5):
            g_ = pn.FromMM(gap)
            for ang in (0, 90):
                t.SetTextAngleDegrees(ang)
                tw, th = t.GetBoundingBox().GetWidth(), t.GetBoundingBox().GetHeight()
                for x, y in ((cx, cy - hh - g_ - th // 2), (cx, cy + hh + g_ + th // 2),
                             (cx - hw - g_ - tw // 2, cy), (cx + hw + g_ + tw // 2, cy),
                             (cx - hw - g_ - tw // 2, cy - hh - g_ - th // 2), (cx + hw + g_ + tw // 2, cy - hh - g_ - th // 2),
                             (cx - hw - g_ - tw // 2, cy + hh + g_ + th // 2), (cx + hw + g_ + tw // 2, cy + hh + g_ + th // 2)):
                    t.SetPosition(pn.VECTOR2I(int(x), int(y)))
                    if clear(t):
                        spot = (x, y)
                        break
                if spot:
                    break
            if spot:
                break
        if spot is None:  # too crowded (the buck's small parts): no label on the silkscreen;
            t.SetVisible(False)  # the fab layer still names it, and JLCPCB places by the CPL
            hidden.append(fp.GetReference())
            continue
        fixed.append(grow(t.GetBoundingBox(), M))
        moved.append(fp.GetReference())
    print("references moved clear: " + " ".join(moved))
    print("references hidden, no room: " + " ".join(hidden))


def place_by_pads(pn, fp, last, p1, pn_):
    """Turn and move fp so pad 1 lands on p1 and pad `last` on pn_."""
    import math
    fp.SetOrientationDegrees(0)
    a, z = fp.FindPadByNumber("1").GetPosition(), fp.FindPadByNumber(last).GetPosition()
    have = math.degrees(math.atan2(-(z.y - a.y), z.x - a.x))  # KiCad angles turn anticlockwise on screen
    want = math.degrees(math.atan2(-(pn_.y - p1.y), pn_.x - p1.x))
    fp.SetOrientationDegrees((want - have) % 360)
    a = fp.FindPadByNumber("1").GetPosition()
    fp.Move(pn.VECTOR2I(p1.x - a.x, p1.y - a.y))


# Wide tracks where the current is: the 13.8 V input and the buck (2 A switch
# node), then the 5 V and 3.3 V rails. (name, track, clearance, via, drill) mm.
NETCLASSES = [("Default", 0.25, 0.2, 0.6, 0.3), ("Power", 0.6, 0.2, 0.8, 0.4), ("Supply", 0.5, 0.2, 0.7, 0.35)]
NETCLASS_PATTERNS = [("Power", n) for n in ("/VIN_*", "/VBUCK_IN", "/BUCK_SW", "/+5V", "/5V_DEV")] + \
                    [("Supply", n) for n in ("/GND", "/+3V3", "/3V3_AUDIO")]  # full net names, root sheet's slash included


def project():
    """Merge the net classes into the project file pcbnew wrote with the board
    (it rewrites the whole file on every save, so this must come after)."""
    path = OUT / (NAME + ".kicad_pro")
    pro = json.loads(path.read_text()) if path.exists() else {"meta": {"filename": path.name, "version": 3}}
    net = pro.setdefault("net_settings", {})
    template = next((c for c in net.get("classes", []) if c.get("name") == "Default"), {})
    classes = []
    for i, (name, track, clear, via, drill) in enumerate(NETCLASSES):
        c = dict(template)
        c.update({"name": name, "track_width": track, "clearance": clear, "via_diameter": via, "via_drill": drill,
                  "priority": 2147483647 if name == "Default" else i})
        classes.append(c)
    net["classes"] = classes
    net["netclass_patterns"] = [{"netclass": c, "pattern": p} for c, p in NETCLASS_PATTERNS]
    path.write_text(json.dumps(pro, indent=2) + "\n")


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    write_custom_lib()
    parts = netlist()
    root, flags = schematic(parts)
    n = board(parts, root)
    project()
    real = [p for p in parts if not p.ref.startswith("#")]
    print("kicad: %d parts, %d nets, PWR_FLAG on %s -> %s" % (len(real), n, ", ".join(flags), OUT.relative_to(ROOT)))


if __name__ == "__main__":
    main()

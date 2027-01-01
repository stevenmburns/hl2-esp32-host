#!/usr/bin/env python3
"""Write hl2host/docs/wiring.html, the wiring diagram, from the firmware's
own pin plan: the defaults in hl2host/main/Kconfig.projbuild and the
expander bits in hl2host/main/iox.h. Parts the firmware does not drive yet
(W5500, second and third displays, touch, microphone input) come from
PLANNED below.

    python3 -I tools/wiring_page.py           # rewrite the page
    python3 -I tools/wiring_page.py --check   # fail if the page is stale

Standard library only.
"""

import argparse
import html
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
KCONFIG = ROOT / "hl2host/main/Kconfig.projbuild"
IOX_H = ROOT / "hl2host/main/iox.h"
OUT = ROOT / "hl2host/docs/wiring.html"

# ESP32-S3-DevKitC-1 header order, top (USB end away) to bottom. Most N16R8
# clones copy it; check yours against its silkscreen.
LEFT = ["3V3", "3V3", "RST", 4, 5, 6, 7, 15, 16, 17, 18, 8, 3, 46, 9, 10, 11, 12, 13, 14, "5V", "GND"]
RIGHT = ["GND", 43, 44, 1, 2, 42, 41, 40, 39, 38, 37, 36, 35, 0, 45, 48, 47, 21, 20, 19, "GND", "GND"]

RESERVED = {
    43: "console TX (CH343)",
    44: "console RX (CH343)",
    35: "PSRAM",
    36: "PSRAM",
    37: "PSRAM",
    45: "strap: flash voltage",
    46: "strap: boot mode",
    0: "strap: BOOT button",
    19: "native USB D-",
    20: "native USB D+",
}

# Not driven by the firmware yet: wired now so the board is ready.
PLANNED = {
    "W5500_SCLK": 18,
    "W5500_MOSI": 17,
    "W5500_MISO": 16,
    "W5500_CS": 15,
    # GPIO48 also drives the dev board's RGB LED (v1.0 layout, and most N16R8
    # clones). The W5500 interrupt changes far too slowly to make it light, so
    # it goes there and the buck sync clock takes GPIO7.
    "W5500_INT": 48,
    "LCD2_CS": 21,
    # The 2.8 in ILI9341 display with XPT2046 touch shares the display bus.
    # GPIO8 and GPIO13 were the RF gain encoder's (three encoders now); 13 is
    # the bus's IOMUX MISO, so the bus keeps its fast native pins. Only the
    # touch controller drives MISO: the display's SDO stays unconnected.
    "LCD3_CS": 8,
    "LCD_MISO": 13,
    # GPIO19/20 are native USB, unused (the console is on the CH343). GPIO20
    # idles high at reset, which keeps the touch controller deselected.
    "TOUCH_CS": 20,
    "PANEL_SPARE": 19,  # to the front panel header, e.g. a backlight PWM later
    "CODEC_RX": 39,  # codec DOUT (microphone) into the ESP32
}

GROUPS = {  # name: (colour token, label)
    "disp": ("red", "Displays"),
    "eth": ("blue", "W5500 Ethernet"),
    "audio": ("amber", "Audio"),
    "enc": ("green", "Encoders"),
    "i2c": ("ink", "I2C bus"),
    "power": ("purple", "Power"),
}


def kconfig_defaults(text):
    """First 'default' of every config symbol (enough for plain int/hex/bool)."""
    out = {}
    for m in re.finditer(r"^\s*config (\w+)\n(.*?)(?=^\s*(?:config|menu|endmenu|choice|endchoice)\b)", text, re.M | re.S):
        d = re.search(r"^\s*default (\S+)", m.group(2), re.M)
        if d:
            v = d.group(1)
            out[m.group(1)] = int(v, 0) if re.fullmatch(r"-?(0x[0-9a-fA-F]+|\d+)", v) else v
    return out


def iox_bits(text):
    return {m.group(1): int(m.group(2)) for m in re.finditer(r"#define IOX_((?:IN|OUT)_\w+) (\d+)", text)}


def plan():
    k = kconfig_defaults(KCONFIG.read_text())
    x = iox_bits(IOX_H.read_text())
    g = lambda s: k["HL2_" + s]
    pins = []  # (gpio, group, label, planned)

    def add(gpio, group, label, planned=False):
        if isinstance(gpio, int) and gpio >= 0:
            pins.append((gpio, group, label, planned))

    add(g("LCD_PIN_SCLK"), "disp", "Display SCL (all)")
    add(g("LCD_PIN_MOSI"), "disp", "Display SDA (all)")
    add(g("LCD_PIN_CS"), "disp", "Display 1 CS")
    add(g("LCD_PIN_DC"), "disp", "Display DC (all)")
    add(g("LCD_PIN_RST"), "disp", "Display RST")
    add(PLANNED["LCD2_CS"], "disp", "Display 2 CS", True)
    add(PLANNED["LCD3_CS"], "disp", "Display 3 CS (2.8 in)", True)
    add(PLANNED["LCD_MISO"], "disp", "Touch data out (MISO)", True)
    add(PLANNED["TOUCH_CS"], "disp", "Touch CS", True)
    add(PLANNED["PANEL_SPARE"], "disp", "Front panel spare", True)
    codec = k.get("HL2_AUDIO_SGTL5000") == "y"
    if codec:
        add(g("I2S_PIN_MCLK"), "audio", "Codec MCLK")
        add(g("I2S_PIN_BCLK"), "audio", "Codec BCLK")
        add(g("I2S_PIN_WS"), "audio", "Codec LRCLK")
        add(g("I2S_PIN_DOUT"), "audio", "Codec DIN (TX)")
        add(PLANNED["CODEC_RX"], "audio", "Codec DOUT (RX, mic)", True)
    else:
        add(g("I2S_PIN_BCLK"), "audio", "I2S BCLK (amp + mic)")
        add(g("I2S_PIN_WS"), "audio", "I2S WS (amp + mic)")
        add(g("I2S_PIN_DOUT"), "audio", "Amp DIN")
        add(PLANNED["CODEC_RX"], "audio", "Mic SD", True)
    for s in ("SCLK", "MOSI", "MISO", "CS", "INT"):
        add(PLANNED["W5500_" + s], "eth", "W5500 " + s, True)
    encs = [("ENC", "Tuning", "IN_SW_TUNE"), ("VOL_ENC", "Volume", "IN_SW_VOL"),
            ("GAIN_ENC", "RF gain", "IN_SW_GAIN"), ("BAND_ENC", "Menu (band for now)", "IN_SW_BAND")]
    encs = [e for e in encs if e[0] == "ENC" or k.get("HL2_" + e[0]) == "y"]  # fitted ones only
    for sym, name, bit in encs:
        add(g(sym + "_PIN_A"), "enc", name + " A")
        add(g(sym + "_PIN_B"), "enc", name + " B")
        add(g(sym + "_PIN_SW"), "enc", name + " switch")
    if k.get("HL2_IOX") == "y" or codec:
        add(g("I2C_PIN_SDA"), "i2c", "I2C SDA")
        add(g("I2C_PIN_SCL"), "i2c", "I2C SCL")
    if k.get("HL2_IOX") == "y":
        add(g("IOX_PIN_INT"), "i2c", "Expander INT (both)")
    # PCB only, and off in menuconfig by default: the stripboard has no buck.
    add(g("BUCK_SYNC_PIN"), "power", "Buck sync clock (PCB)", k.get("HL2_BUCK_SYNC") != "y")
    return k, x, encs, pins


def problems(pins):
    seen, out = {}, []
    for gpio, _, label, _ in pins:
        if gpio in seen:
            out.append(f"GPIO{gpio} is both {seen[gpio]} and {label}")
        seen[gpio] = label
        if gpio in RESERVED and gpio not in (0, 3, 19, 20, 46):
            out.append(f"GPIO{gpio} ({label}) is reserved: {RESERVED[gpio]}")
    return out


def e(s):
    return html.escape(str(s), quote=True)


def svg_board(pins):
    by = {p[0]: p for p in pins}
    pitch, top, bw = 26, 104, 150
    tag_w, gap = 196, 14
    lx = tag_w + gap + 18  # left header x
    bx = lx - 18
    rx = bx + bw - 18
    w = bx + bw + gap + tag_w + 18
    h = top + pitch * len(LEFT) + 62
    out = [f'<svg viewBox="0 0 {w} {h}" role="img" aria-label="ESP32-S3 dev board pinout with each header pin labelled by what it connects to">']
    # board, module can and USB end
    out.append(f'<rect class="pcb" x="{bx}" y="10" width="{bw}" height="{h - 20}" rx="10"/>')
    out.append(f'<rect class="can" x="{bx + 28}" y="22" width="{bw - 56}" height="70" rx="4"/>')
    out.append(f'<text class="can-t" x="{bx + bw / 2}" y="54" text-anchor="middle">ESP32-S3</text>')
    out.append(f'<text class="can-t small" x="{bx + bw / 2}" y="72" text-anchor="middle">N16R8</text>')
    for i, usb in enumerate(("UART", "USB")):
        ux = bx + 30 + i * 58
        out.append(f'<rect class="usb" x="{ux}" y="{h - 26}" width="34" height="20" rx="3"/>')
        out.append(f'<text class="pin-n" x="{ux + 17}" y="{h - 32}" text-anchor="middle">{usb}</text>')
    for side, col, px in (("L", LEFT, lx), ("R", RIGHT, rx)):
        for i, name in enumerate(col):
            y = top + 20 + i * pitch
            label = name if isinstance(name, str) else str(name)
            used = by.get(name)
            out.append(f'<circle class="hole" cx="{px}" cy="{y}" r="6"/>')
            tx = px + 12 if side == "L" else px - 12
            anchor = "start" if side == "L" else "end"
            out.append(f'<text class="pin-n" x="{tx}" y="{y + 4}" text-anchor="{anchor}">{e(label)}</text>')
            # the tag outside the board
            if used:
                gpio, group, text, planned = used
                cls = f"tag {GROUPS[group][0]}" + (" planned" if planned else "")
                txt = text + (" *" if planned else "")
            elif isinstance(name, str):
                cls, txt = "tag rail", {"3V3": "3.3 V", "5V": "5 V in", "GND": "ground", "RST": "reset (EN)"}[name]
            elif name in RESERVED:
                cls, txt = "tag res", RESERVED[name]
            else:
                cls, txt = "tag free", "free"
            if side == "L":
                x0 = bx - gap - tag_w
            else:
                x0 = bx + bw + gap
            out.append(f'<line class="lead" x1="{px}" y1="{y}" x2="{x0 + (tag_w if side == "L" else 0)}" y2="{y}"/>')
            out.append(f'<rect class="{cls}" x="{x0}" y="{y - 10}" width="{tag_w}" height="20" rx="10"/>')
            out.append(f'<text class="{cls} t" x="{x0 + tag_w / 2}" y="{y + 4}" text-anchor="middle">{e(txt)}</text>')
    out.append("</svg>")
    return "\n".join(out)

# PCA8574 / PCF8574, DIP-16 and SO-16 (same pin numbers on both).
CHIP_LEFT = [(1, "A0"), (2, "A1"), (3, "A2"), (4, "P0"), (5, "P1"), (6, "P2"), (7, "P3"), (8, "VSS")]
CHIP_RIGHT = [(16, "VDD"), (15, "SDA"), (14, "SCL"), (13, "INT"), (12, "P7"), (11, "P6"), (10, "P5"), (9, "P4")]


def expander_pins(k, x, addr, out):
    """Chip pin name -> (tag class, text) for one expander."""
    rail = "tag rail"
    m = {"VDD": (rail, "3.3 V"), "VSS": (rail, "ground"),
         "SDA": ("tag ink", f"GPIO{k['HL2_I2C_PIN_SDA']} (SDA)"),
         "SCL": ("tag ink", f"GPIO{k['HL2_I2C_PIN_SCL']} (SCL)"),
         "INT": (("tag ink", f"GPIO{k['HL2_IOX_PIN_INT']} (both INT)") if k['HL2_IOX_PIN_INT'] >= 0
                 else ("tag free", "not connected (polled)"))}
    for i in range(3):
        m[f"A{i}"] = (rail, "3.3 V" if addr >> i & 1 else "ground")
    for i in range(8):
        m[f"P{i}"] = ("tag free", "spare output" if out else "spare input")
    if out:
        m[f"P{x['OUT_LCD_RST']}"] = ("tag red", "display RST (all)")
        m[f"P{x['OUT_ETH_RST']}"] = ("tag blue planned", "W5500 RST *")
        if k.get("HL2_AUDIO_SGTL5000") != "y":
            m[f"P{x['OUT_AMP_EN']}"] = ("tag amber", "amplifier SD")
    else:
        for bit, name in (("IN_SW_TUNE", "tuning"), ("IN_SW_VOL", "volume"),
                          ("IN_SW_GAIN", "RF gain"), ("IN_SW_BAND", "menu")):
            if bit != "IN_SW_GAIN" or k.get("HL2_GAIN_ENC") == "y":
                m[f"P{x[bit]}"] = ("tag green", f"{name} switch")
        if k.get("HL2_GAIN_ENC") != "y":
            m[f"P{x['IN_SW_GAIN']}"] = ("tag red planned", "touch IRQ *")
    return m


def svg_expander(title, conn):
    pitch, top, cw, tag_w, gap, leg = 26, 50, 132, 150, 10, 14
    cx = tag_w + gap + leg
    w = cx + cw + leg + gap + tag_w
    h = top + pitch * 8 + 14
    out = [f'<svg class="chip-svg" viewBox="0 0 {w} {h}" role="img" aria-label="{e(title)}: PCA8574 pinout with each pin labelled by what it connects to">']
    out.append(f'<text class="chip-h" x="{w / 2}" y="20" text-anchor="middle">{e(title)}</text>')
    out.append(f'<rect class="chip" x="{cx}" y="{top - 8}" width="{cw}" height="{pitch * 8 + 4}" rx="4"/>')
    out.append(f'<path class="notch" d="M{cx + cw / 2 - 10} {top - 8} a10 10 0 0 0 20 0"/>')
    for side, col in (("L", CHIP_LEFT), ("R", CHIP_RIGHT)):
        for i, (num, name) in enumerate(col):
            y = top + 10 + i * pitch
            cls, txt = conn[name]
            if side == "L":
                lx, x0, tx, ta = cx - leg, cx - leg - gap - tag_w, cx + 8, "start"
                nx, na = cx - leg - 3, "end"
            else:
                lx, x0, tx, ta = cx + cw, cx + cw + leg + gap, cx + cw - 8, "end"
                nx, na = cx + cw + leg + 3, "start"
            out.append(f'<rect class="leg" x="{lx}" y="{y - 4}" width="{leg}" height="8"/>')
            out.append(f'<text class="chip-n" x="{tx}" y="{y + 4}" text-anchor="{ta}">{e(name)}</text>')
            out.append(f'<text class="chip-num" x="{nx}" y="{y - 7}" text-anchor="{na}">{num}</text>')
            lead_x = x0 + tag_w if side == "L" else x0
            out.append(f'<line class="lead" x1="{lead_x}" y1="{y}" x2="{lx + (0 if side == "L" else leg)}" y2="{y}"/>')
            out.append(f'<rect class="{cls}" x="{x0}" y="{y - 10}" width="{tag_w}" height="20" rx="10"/>')
            out.append(f'<text class="{cls} t" x="{x0 + tag_w / 2}" y="{y + 4}" text-anchor="middle">{e(txt)}</text>')
    out.append("</svg>")
    return "\n".join(out)


def expander_figures(k, x):
    if k.get("HL2_IOX") != "y":
        return ""
    figs = []
    for addr, out, name in ((k["HL2_IOX_IN_ADDR"], False, "Input"), (k["HL2_IOX_OUT_ADDR"], True, "Output")):
        figs.append(f"<figure>{svg_expander(f'{name} expander at 0x{addr:02X}', expander_pins(k, x, addr, out))}</figure>")
    return "".join(figs)


def module_cards(k, x, encs):
    sw = lambda bit: f"input expander P{x[bit]}"
    in_addr, out_addr = k["HL2_IOX_IN_ADDR"], k["HL2_IOX_OUT_ADDR"]
    a_bits = lambda a: format(a & 7, "03b")
    rst = (f"GPIO{k['HL2_LCD_PIN_RST']}" if k["HL2_LCD_PIN_RST"] >= 0
           else f"output expander P{x['OUT_LCD_RST']}")
    cards = [
        ("disp", "Display 1: GC9A01 240x240 round", [
            ("VCC / GND", "3.3 V / ground"), ("SCL", f"GPIO{k['HL2_LCD_PIN_SCLK']}"),
            ("SDA", f"GPIO{k['HL2_LCD_PIN_MOSI']}"), ("CS", f"GPIO{k['HL2_LCD_PIN_CS']}"),
            ("DC", f"GPIO{k['HL2_LCD_PIN_DC']}"), ("RST", rst), ("BLK (if fitted)", "3.3 V, or leave open")]),
        ("disp", "Display 2: GC9A01 round (planned)", [
            ("VCC / GND", "3.3 V / ground"), ("SCL, SDA, DC, RST", "shared with display 1"),
            ("CS", f"GPIO{PLANNED['LCD2_CS']}")]),
        ("disp", "Display 3: 2.8 in ILI9341 320x240 with XPT2046 touch (planned)", [
            ("VCC / GND", "5 V (the module's own regulator; its J1 open) / ground"),
            ("SCK, SDI(MOSI), DC, RESET", "shared with display 1"),
            ("CS", f"GPIO{PLANNED['LCD3_CS']}"), ("LED", "3.3 V (backlight always on)"),
            ("SDO(MISO)", "not connected"),
            ("T_CLK, T_DIN", "shared SCL, SDA"), ("T_DO", f"GPIO{PLANNED['LCD_MISO']}"),
            ("T_CS", f"GPIO{PLANNED['TOUCH_CS']}"), ("T_IRQ", f"input expander P{x['IN_SW_GAIN']}"),
            ("SD_CS, SD_MOSI, SD_MISO, SD_SCK", "not connected")]),
        ("eth", "W5500 Ethernet (planned)", [
            ("3.3V / GND", "3.3 V / ground (not the 5 V pin)"), ("SCLK", f"GPIO{PLANNED['W5500_SCLK']}"),
            ("MOSI", f"GPIO{PLANNED['W5500_MOSI']}"), ("MISO", f"GPIO{PLANNED['W5500_MISO']}"),
            ("CS", f"GPIO{PLANNED['W5500_CS']}"), ("INT", f"GPIO{PLANNED['W5500_INT']}"),
            ("RST", f"output expander P{x['OUT_ETH_RST']}")]),
    ]
    if k.get("HL2_AUDIO_SGTL5000") == "y":
        # Teensy pin numbers as printed on the board: Rev D/D2 (Teensy 4), Rev C (Teensy 3).
        cards.append(("audio", f"Teensy audio board (SGTL5000) at 0x{k['HL2_SGTL5000_ADDR']:02X}", [
            ("Signal (Rev D pin, Rev C pin)", "ESP32"),
            ("3.3V, GND", "3.3 V, ground"),
            ("MCLK (23, 11)", f"GPIO{k['HL2_I2S_PIN_MCLK']}"),
            ("BCLK (21, 9)", f"GPIO{k['HL2_I2S_PIN_BCLK']}"),
            ("LRCLK (20, 23)", f"GPIO{k['HL2_I2S_PIN_WS']}"),
            ("TX, data in (7, 22)", f"GPIO{k['HL2_I2S_PIN_DOUT']}"),
            ("RX, data out (8, 13)", f"GPIO{PLANNED['CODEC_RX']} (planned, mic)"),
            ("SDA, SCL (18, 19)", f"GPIO{k['HL2_I2C_PIN_SDA']}, GPIO{k['HL2_I2C_PIN_SCL']}"),
            ("Headphone jack", "on the board; its sleeve is not ground"),
            ("MIC pads", "electret microphone (planned)")]))
    else:
        cards += [
            ("audio", "MAX98357A amplifier", [
                ("VIN / GND", "5 V / ground"), ("BCLK", f"GPIO{k['HL2_I2S_PIN_BCLK']}"),
                ("LRC", f"GPIO{k['HL2_I2S_PIN_WS']}"), ("DIN", f"GPIO{k['HL2_I2S_PIN_DOUT']}"),
                ("SD", f"output expander P{x['OUT_AMP_EN']} (high = on)"), ("GAIN", "open (9 dB)"),
                ("+ / -", "speaker, 4-8 ohm")]),
            ("audio", "INMP441 microphone (planned)", [
                ("VDD / GND", "3.3 V / ground"), ("SCK", f"GPIO{k['HL2_I2S_PIN_BCLK']} (shared)"),
                ("WS", f"GPIO{k['HL2_I2S_PIN_WS']} (shared)"), ("SD", f"GPIO{PLANNED['CODEC_RX']}"),
                ("L/R", "ground (left channel)")]),
        ]
    for sym, name, bit in encs:
        swpin = k[f"HL2_{sym}_PIN_SW"]
        cards.append(("enc", f"{name} encoder (EC11)", [
            ("A", f"GPIO{k[f'HL2_{sym}_PIN_A']}"), ("B", f"GPIO{k[f'HL2_{sym}_PIN_B']}"),
            ("C (middle of three)", "ground"),
            ("switch, one pin", f"GPIO{swpin}" if swpin >= 0 else sw(bit)),
            ("switch, other pin", "ground")]))
    cards += [
        ("i2c", f"Input expander: PCA8574 at 0x{in_addr:02X}", [
            ("VCC / GND", "3.3 V / ground"), ("SDA / SCL", f"GPIO{k['HL2_I2C_PIN_SDA']} / GPIO{k['HL2_I2C_PIN_SCL']}"),
            ("INT", f"GPIO{k['HL2_IOX_PIN_INT']} (joined with the other INT)" if k['HL2_IOX_PIN_INT'] >= 0
             else "not connected: the firmware reads the switches every 5 ms"),
            ("A2 A1 A0", a_bits(in_addr) + " (0 = ground, 1 = 3.3 V)"),
            *([(f"P{x['IN_SW_TUNE']}-P{x['IN_SW_BAND']}", "tuning, volume, RF gain, band switches")]
              if k.get("HL2_GAIN_ENC") == "y" else
              [(f"P{x['IN_SW_TUNE']}, P{x['IN_SW_VOL']}, P{x['IN_SW_BAND']}", "tuning, volume, menu switches"),
               (f"P{x['IN_SW_GAIN']}", "touch IRQ (2.8 in display)")]),
            ("P4-P7", "spare inputs")]),
        ("i2c", f"Output expander: PCA8574 at 0x{out_addr:02X}", [
            ("VCC / GND", "3.3 V / ground"), ("SDA / SCL, INT", "same as the input expander"),
            ("A2 A1 A0", a_bits(out_addr)),
            (f"P{x['OUT_LCD_RST']}", "display RST (all)"), (f"P{x['OUT_ETH_RST']}", "W5500 RST"),
            *([(f"P{x['OUT_AMP_EN']}", "amplifier SD")] if k.get("HL2_AUDIO_SGTL5000") != "y" else []),
            (f"P{x['OUT_AMP_EN'] + 1 if k.get('HL2_AUDIO_SGTL5000') != 'y' else x['OUT_AMP_EN']}-P7",
             "spare outputs (LEDs: from 3.3 V, low = on)")]),
    ]
    out = []
    for group, title, rows in cards:
        trs = "".join(f"<tr><td>{e(a)}</td><td>{e(b)}</td></tr>" for a, b in rows)
        out.append(f'<section class="card {GROUPS[group][0]}"><h3>{e(title)}</h3><table>{trs}</table></section>')
    return "\n".join(out)


POWER = [
    ("13.8 V in", "station supply"),
    ("Fuse 1 A", "polyfuse"),
    ("Reverse protect", "SS34 Schottky"),
    ("TVS", "SMBJ18A"),
    ("LC filter", "47 uF, 4.7 uH, 10 uF: keeps buck noise off the station supply"),
    ("Buck to 5 V", "LMR38020F, forced PWM; the ESP32 clocks it on GPIO7 to keep its harmonics off the dial (500 kHz on its own)"),
    ("5 V rail", "SS14 Schottky to the dev board's 5V pin"),
    ("LDO 3.3 V", "LD1117S33: displays, W5500, expanders; audio board through a ferrite bead"),
]


def page(k, x, encs, pins):
    probs = problems(pins)
    warn = ("".join(f"<li>{e(p)}</li>" for p in probs))
    warn_html = f'<div class="warn"><h2>Pin problems</h2><ul>{warn}</ul></div>' if probs else ""
    legend = "".join(f'<span class="key {c}">{e(t)}</span>' for c, t in GROUPS.values())
    power = "".join(f'<li><b>{e(a)}</b><span>{e(b)}</span></li>' for a, b in POWER)
    used = len({p[0] for p in pins})
    return f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>HL2 host wiring</title>
<meta name="claude:search" content="Wiring diagram for an ESP32-S3 Hermes-Lite 2 host: a pinout of the dev board with every header pin labelled by the module it connects to, colour coded like a transit map. Below it, one card per module lists its pins and where each goes, plus the 13.8 V power chain. Also called a pinout, pin map or hookup guide.">
<link rel="preconnect" href="https://fonts.googleapis.com">
<link href="https://fonts.googleapis.com/css2?family=Figtree:wght@400;600;800&display=swap" rel="stylesheet">
<style>
:root{{color-scheme:light dark;--bg:light-dark(#fff,#0e1116);--ink:light-dark(#111,#e8eaee);--mute:light-dark(#5b6270,#9aa3b2);--line:light-dark(#d9dce2,#2a303a);
--red:#e6261f;--blue:#0a5cff;--amber:#ffb400;--green:#00a05a;--purple:#7a4fd0;--pcb:light-dark(#1d6b45,#174d34)}}
:root[data-theme=light]{{color-scheme:light}}:root[data-theme=dark]{{color-scheme:dark}}
*{{box-sizing:border-box;min-width:0}}
body{{margin:0;background:var(--bg);color:var(--ink);font:16px/1.55 Figtree,system-ui,sans-serif;overflow-x:clip}}
.band{{padding:clamp(24px,4vw,56px) max(5vw,16px)}}
main{{max-width:1240px;margin:0 auto}}
h1{{font-size:clamp(32px,5vw,50px);line-height:1.05;font-weight:800;margin:0 0 10px}}
h2{{font-size:24px;margin:0 0 14px}}
h3{{font-size:17px;margin:0 0 8px}}
p{{max-width:70ch;margin:0 0 12px}}
.lede{{color:var(--mute)}}
.keys{{display:flex;flex-wrap:wrap;gap:8px 16px;margin:16px 0 8px}}
.key{{display:inline-flex;align-items:center;gap:8px;font-weight:600}}
.key::before{{content:"";width:26px;height:8px;border-radius:4px;background:var(--c)}}
.red{{--c:var(--red)}}.blue{{--c:var(--blue)}}.amber{{--c:var(--amber)}}.green{{--c:var(--green)}}.purple{{--c:var(--purple)}}.ink{{--c:var(--ink)}}
.scroll{{overflow-x:auto}}
figure{{margin:8px 0 0}}
figure svg{{display:block;width:100%;min-width:660px;max-width:980px;height:auto;margin:0 auto}}
figcaption{{color:var(--mute);font-size:14px;margin-top:8px;text-align:center}}
svg text{{font-family:Figtree,system-ui,sans-serif;font-size:12px}}
.pcb{{fill:var(--pcb)}}.can{{fill:#c9ccd1;stroke:#8d939c}}.can-t{{fill:#2b2f36;font-weight:800;font-size:14px}}.can-t.small{{font-size:11px;font-weight:600}}
.usb{{fill:#b8bcc3;stroke:#7d838c}}
.hole{{fill:#d4b45c;stroke:#8a6d1e}}.pin-n{{fill:#f2f4f7;font-size:11px;font-weight:600}}
.lead{{stroke:var(--line);stroke-width:2}}
rect.tag{{fill:var(--c);stroke:var(--c);stroke-width:1.5}}
text.tag.t{{fill:#fff;font-weight:600}}
.amber text.tag.t,text.tag.amber.t{{fill:#1a1300}}
rect.tag.ink{{fill:var(--ink)}}text.tag.ink.t{{fill:var(--bg)}}
rect.tag.planned{{fill:var(--bg)}}text.tag.planned.t{{fill:var(--ink)}}
rect.tag.rail{{fill:none;stroke:var(--mute)}}text.tag.rail.t{{fill:var(--ink)}}
rect.tag.res{{fill:none;stroke:var(--line);stroke-dasharray:3 3}}text.tag.res.t{{fill:var(--mute)}}
rect.tag.free{{fill:none;stroke:var(--line)}}text.tag.free.t{{fill:var(--mute)}}
.chips{{display:flex;flex-wrap:wrap;gap:12px 32px;justify-content:center}}.chips figure{{flex:1 1 440px;max-width:560px}}
figure svg.chip-svg{{min-width:500px;max-width:560px}}.chips figure{{overflow-x:auto}}
.chip{{fill:#23272e;stroke:#4a505a}}.notch{{fill:var(--bg);stroke:#4a505a}}.leg{{fill:#b9bec6}}
.chip-n{{fill:#f2f4f7;font-weight:600}}.chip-num{{fill:var(--mute);font-size:10px}}.chip-h{{fill:var(--ink);font-weight:800;font-size:14px}}
.cards{{display:grid;grid-template-columns:repeat(auto-fill,minmax(min(100%,300px),1fr));gap:18px}}
.card{{border-top:6px solid var(--c);padding-top:10px}}
.card table{{width:100%;border-collapse:collapse;font-size:15px}}
.card td{{padding:5px 0;border-bottom:1px solid var(--line);vertical-align:top}}
.card td:first-child{{font-weight:600;width:42%;padding-right:10px}}
.power{{list-style:none;padding:0;margin:0;display:flex;flex-wrap:wrap;gap:0}}
.power li{{flex:1 1 140px;display:flex;flex-direction:column;padding:12px 18px 12px 0;border-top:6px solid var(--ink);position:relative}}
.power li:not(:last-child)::after{{content:"";position:absolute;top:-11px;right:4px;border:8px solid transparent;border-left:10px solid var(--ink)}}
.power span{{color:var(--mute);font-size:14px}}
.warn{{border:3px solid var(--red);padding:14px 18px;margin:16px 0}}
.notes li{{margin-bottom:6px;max-width:75ch}}
.alt{{background:light-dark(#f3f4f6,#151a22)}}
@media print{{:root{{color-scheme:light}}body{{font-size:11px}}.band{{padding:10px 0}}.alt{{background:none}}
h1{{font-size:24px}}figure svg{{min-width:0;max-width:100%;max-height:8.2in;width:auto}}.card,.power li,figure,.chips{{break-inside:avoid}}figure svg.chip-svg{{min-width:0;max-height:3.2in}}.newpage{{break-before:page}}.chips{{flex-wrap:nowrap;gap:12px}}.chips figure{{flex:1 1 0}}
.cards{{grid-template-columns:repeat(3,minmax(0,1fr));gap:8px}}.card{{padding-top:4px}}.card h3{{font-size:12px;margin:0 0 2px}}
.card table{{font-size:9.5px}}.card td{{padding:1px 0}}h2{{font-size:16px;margin:0 0 6px}}.band:first-child{{break-after:page}}
.power li{{padding:6px 10px 6px 0;flex-basis:90px}}.power span,.notes{{font-size:9.5px}}.notes li{{margin-bottom:2px}}.band+.band{{padding-top:6px}}}}
@page{{size:letter;margin:0.4in}}
</style>
</head>
<body>
<main>
<section class="band">
<h1>HL2 host wiring</h1>
<p class="lede">Every header pin of the ESP32-S3 dev board and what it connects to: {used} GPIOs in use, from the firmware's own defaults. Parts marked * are wired for the board but not yet driven by the firmware.</p>
{warn_html}
<div class="keys">{legend}<span class="key" style="--c:transparent;outline:1.5px solid var(--ink);outline-offset:-1px;border-radius:4px;padding:0 6px">* planned</span></div>
<div class="scroll"><figure>
{svg_board(pins)}
<figcaption>Header order of the ESP32-S3-DevKitC-1, which most N16R8 clones copy: check it against your board's silkscreen.</figcaption>
</figure></div>
</section>
<section class="band alt">
<h2>Module by module</h2>
<div class="cards">
{module_cards(k, x, encs)}
</div>
</section>
<section class="band newpage">
<h2>I/O expanders: PCA8574 pinout</h2>
<p>Chip pin numbers are the same on the DIP-16 and SO-16 packages, and the PCF8574 matches the PCA8574. A breakout board brings the same names out to its headers, usually VCC, GND, SDA, SCL and INT at each end and P0 to P7 along one side, with A0 to A2 as jumpers or solder pads. Wire by the silkscreen labels, not by position.</p>
<div class="chips">{expander_figures(k, x)}</div>
<ul class="notes">
<li>Set the address jumpers before fitting: many boards ship with all three high (0x27). A PCF8574A answers at 0x38 to 0x3F instead; change the addresses in menuconfig to match.</li>
<li>Power both boards from 3.3 V: their SDA, SCL and INT pull-ups go to whatever VCC is.</li>
<li>The INT pin must reach a header. LCD backpack boards (PCF8574 soldered to a 1602 display adapter) usually leave it unconnected; with one of those, set the INT GPIO to -1 in menuconfig and the firmware reads the switches every 5 ms instead.</li>
<li>An output set high only sources about 0.1 mA, but low sinks 25 mA. Wire any LED from 3.3 V through a resistor to the pin, so low turns it on.</li>
</ul>
</section>
<section class="band">
<h2>Power from the station supply</h2>
<ol class="power">{power}</ol>
<ul class="notes">
<li>Power every module, both expanders and the audio board from 3.3 V, so no pin ever sees 5 V. The one exception is the 2.8 in display's VCC, which takes 5 V: its own regulator runs the display and touch chips at 3.3 V, so its signal pins stay at 3.3 V.</li>
<li>The audio board's headphone jack is capless: its sleeve sits at about 1.6 V, not ground. Use the jack on the board, or an insulated panel jack wired only to the board. Never connect that sleeve to ground or a metal panel.</li>
<li>The Schottky diode into the dev board's 5V pin stops the 5 V rail from back-feeding the PC when USB is plugged in.</li>
<li>Encoders need no resistors: the firmware turns on the ESP32's internal pull-ups. Use bare EC11s, not modules with their own pull-ups.</li>
<li>I2C needs one set of 4.7 k pull-ups to 3.3 V; most expander modules already carry them.</li>
<li>GPIO7 carries the buck's sync clock on the PCB, through 10 k (R9) to the LMR38020's RT/SYNC pin. The clock is off unless HL2_BUCK_SYNC is turned on in menuconfig; on the stripboard (no buck) leave it off.</li>
<li>GPIO48 also drives the dev board's RGB LED on v1.0 DevKitC-1 boards and most N16R8 clones (v1.1 moved it to GPIO38). It carries the W5500's interrupt, which changes far too rarely to form the LED's 24-bit data bursts, so the LED stays dark and can stay on the board.</li>
<li>GPIO 0, 19, 20 and 45 are left free on purpose: they affect boot or the native USB port. GPIO 46 is a boot strap too, but it is safe as the codec's MCLK output: nothing pulls it at reset.</li>
</ul>
</section>
</main>
</body>
</html>
"""


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--check", action="store_true", help="fail if the page is out of date or the plan has problems")
    a = ap.parse_args()
    k, x, encs, pins = plan()
    text = page(k, x, encs, pins)
    probs = problems(pins)
    for p in probs:
        print("pin problem:", p, file=sys.stderr)
    if a.check:
        if not OUT.exists() or OUT.read_text() != text:
            print(f"{OUT.relative_to(ROOT)} is out of date: run python3 -I tools/wiring_page.py", file=sys.stderr)
            return 1
        return 1 if probs else 0
    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text(text)
    print(f"wrote {OUT.relative_to(ROOT)}: {len({p[0] for p in pins})} GPIOs, {len(probs)} problem(s)")
    return 1 if probs else 0


if __name__ == "__main__":
    sys.exit(main())

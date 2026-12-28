#!/usr/bin/env python3
"""Stripboard layout for the HL2 host: places the modules, routes wire links
and parts, works out the strip cuts, checks every connection against the
netlist, and writes hl2host/docs/stripboard.html.

    python3 -I tools/stripboard.py           # rewrite the page
    python3 -I tools/stripboard.py --check   # fail if stale or not connected right

Strips run left to right. Strips are lettered from the top (A, B, ...),
holes numbered from the left (1, 2, ...), as seen from the component side.

Assumed modules (the most common versions): ESP32-S3-DevKitC-1 (2 x 22),
Teensy audio board Rev D (2 x 14, Teensy 4.0 footprint), PCA8574 as DIP-16
chips, displays, encoders and the W5500 on 0.1" headers wired with Dupont
leads. Standard library only.
"""

import argparse
import html
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT = ROOT / "hl2host/docs/stripboard.html"

W, H = 60, 44  # holes along a strip, strips
DEV_SPAN = 9  # holes between the dev board header rows: 22.86 mm (0.9") per Espressif drawing
R0 = 7  # dev board pin 1 strip
RAILS = {0: "3V3", 1: "GND", H - 2: "3V3", H - 1: "GND"}  # full-length bus strips

DEV_LEFT = ["NC", "NC", "NC", "TUNE_A", "TUNE_B", "SDA", "ETH_INT", "ETH_CS", "ETH_MISO", "ETH_MOSI",
            "ETH_SCLK", "GAIN_A", "IOX_INT", "MCLK", "LCD_DC", "LCD_CS1", "LCD_MOSI", "LCD_SCLK", "GAIN_B",
            "BAND_A", "5V_DEV", "GND"]
DEV_LEFT_LBL = ["3V3", "3V3", "RST", "4", "5", "6", "7", "15", "16", "17", "18", "8", "3", "46", "9", "10",
                "11", "12", "13", "14", "5V", "GND"]
DEV_RIGHT = ["GND", "NC", "NC", "VOL_A", "VOL_B", "I2S_DOUT", "LRCLK", "BCLK", "CODEC_RX", "SCL", "NC", "NC",
             "NC", "NC", "NC", "NC", "BAND_B", "LCD_CS2", "NC", "NC", "GND", "GND"]
DEV_RIGHT_LBL = ["GND", "43", "44", "1", "2", "42", "41", "40", "39", "38", "37", "36", "35", "0", "45", "48",
                 "47", "21", "20", "19", "GND", "GND"]

# Teensy 4.0 footprint, USB end at the top: left column, then right column.
AUD_LEFT = [("GND", "GND")] + [(str(i), "NC") for i in range(13)]
AUD_LEFT[8] = ("7 TX", "I2S_DOUT")
AUD_LEFT[9] = ("8 RX", "CODEC_RX")
AUD_RIGHT = [("VIN", "NC"), ("GND", "GND"), ("3.3V", "3V3"), ("23 MCLK", "MCLK"), ("22", "NC"),
             ("21 BCLK", "BCLK"), ("20 LRCLK", "LRCLK"), ("19 SCL", "SCL"), ("18 SDA", "SDA"),
             ("17", "NC"), ("16", "NC"), ("15", "NC"), ("14", "NC"), ("13", "NC")]


def pca8574(addr_bits, ports):
    """Pins 1..16 as (label, net)."""
    a = [("A%d" % i, "3V3" if addr_bits >> i & 1 else "GND") for i in range(3)]
    p = [("P%d" % i, ports.get(i, "NC")) for i in range(8)]
    return a + p[:4] + [("VSS", "GND")] + p[4:] + [("INT", "IOX_INT"), ("SCL", "SCL"), ("SDA", "SDA"),
                                                   ("VDD", "3V3")]


IOX_IN = pca8574(0b000, {0: "SW_TUNE", 1: "SW_VOL", 2: "SW_GAIN", 3: "SW_BAND"})
IOX_OUT = pca8574(0b001, {0: "LCD_RST", 1: "ETH_RST"})


class Part:
    def __init__(self, name, kind, title, group):
        self.name, self.kind, self.title, self.group = name, kind, title, group
        self.pins = []  # (r, c, net, label)
        self.body = None  # (r0, c0, r1, c1) inclusive keep-out for links

    def column(self, r0, c, pins, pitch=1):
        for i, (label, net) in enumerate(pins):
            self.pins.append((r0 + i * pitch, c, net, label))
        return self


def header(name, title, group, r0, c, pins):
    p = Part(name, "header", title, group).column(r0, c, pins)
    p.body = (r0, c, r0 + len(pins) - 1, c)
    return p


def dip16(name, title, r0, c, pins):
    p = Part(name, "dip", title, "i2c")
    for i in range(8):
        p.pins.append((r0 + i, c, pins[i][1], "%d %s" % (i + 1, pins[i][0])))
        j = 15 - i
        p.pins.append((r0 + i, c + 3, pins[j][1], "%d %s" % (j + 1, pins[j][0])))
    p.body = (r0, c, r0 + 7, c + 3)
    return p


def placement():
    parts = []
    dev = Part("U1", "dev", "ESP32-S3-DevKitC-1", "dev")
    cl = 25
    cr = cl + DEV_SPAN
    for i in range(22):
        dev.pins.append((R0 + i, cl, DEV_LEFT[i], DEV_LEFT_LBL[i]))
        dev.pins.append((R0 + i, cr, DEV_RIGHT[i], DEV_RIGHT_LBL[i]))
    dev.body = (R0 - 2, cl, R0 + 23, cr)
    parts.append(dev)

    # Right of the dev board: the audio board (Teensy pin 7 on GPIO42's strip),
    # volume and band encoders.
    ac = cr + 10
    ar = R0 - 3
    aud = Part("U2", "teensy", "Teensy audio board Rev D", "audio")
    for i in range(14):
        aud.pins.append((ar + i, ac, AUD_LEFT[i][1], AUD_LEFT[i][0]))
        aud.pins.append((ar + i, ac + 6, AUD_RIGHT[i][1], AUD_RIGHT[i][0]))
    aud.body = (ar - 1, ac - 1, ar + 14, ac + 7)
    parts.append(aud)
    rh = cr + 5
    parts.append(header("J5", "Volume enc", "enc", R0 - 1, rh,
                        [("SW", "SW_VOL"), ("GND", "GND"), ("A", "VOL_A"), ("B", "VOL_B")]))
    parts.append(header("J7", "Band enc", "enc", R0 + 13, rh,
                        [("SW", "SW_BAND"), ("GND", "GND"), ("A", "BAND_A"), ("B", "BAND_B")]))

    # Left: both expanders (SDA, INT, switches and resets are all this side),
    # W5500 and both display headers (display 2 shares display 1's strips).
    parts.append(dip16("U3", "PCA8574 out 0x21", R0 - 1, 4, IOX_OUT))
    parts.append(dip16("U4", "PCA8574 in 0x20", R0 + 9, 4, IOX_IN))
    lh = cl - 7
    parts.append(header("J3", "W5500", "eth", R0 + 6, lh,
                        [("INT", "ETH_INT"), ("CS", "ETH_CS"), ("MISO", "ETH_MISO"), ("MOSI", "ETH_MOSI"),
                         ("SCLK", "ETH_SCLK"), ("RST", "ETH_RST")]))
    parts.append(header("J9", "W5500 power", "eth", 3, lh, [("3.3V", "3V3"), ("GND", "GND")]))
    parts.append(header("J1", "Display 1", "disp", R0 + 14, lh,
                        [("DC", "LCD_DC"), ("CS", "LCD_CS1"), ("SDA", "LCD_MOSI"), ("SCL", "LCD_SCLK"),
                         ("RST", "LCD_RST"), ("VCC", "3V3"), ("GND", "GND")]))
    parts.append(header("J2", "Display 2", "disp", R0 + 14, lh - 3,
                        [("DC", "LCD_DC"), ("CS", "LCD_CS2"), ("SDA", "LCD_MOSI"), ("SCL", "LCD_SCLK"),
                         ("RST", "LCD_RST"), ("VCC", "3V3"), ("GND", "GND")]))
    parts.append(header("J4", "Tuning enc", "enc", R0 + 3, lh - 6,
                        [("A", "TUNE_A"), ("B", "TUNE_B"), ("SW", "SW_TUNE"), ("GND", "GND")]))
    parts.append(header("J6", "RF gain enc", "enc", R0 + 23, lh - 6,
                        [("A", "GAIN_A"), ("B", "GAIN_B"), ("SW", "SW_GAIN"), ("GND", "GND")]))

    # Power, bottom right: 13.8 V in at the edge.
    pr = H - 9
    t = Part("J8", "screw", "13.8 V in", "pwr").column(pr, W - 3, [("+", "VRAW"), ("-", "GND")], pitch=2)
    t.body = (pr - 1, W - 4, pr + 3, W - 2)
    parts.append(t)
    b = Part("U5", "sip", "TSR 2-2450", "pwr").column(pr - 1, W - 12, [("+Vin", "VIN"), ("GND", "GND"), ("+5V", "5V")])
    b.body = (pr - 1, W - 12, pr + 1, W - 11)
    parts.append(b)
    ldo = Part("U6", "to220", "LD1117V33", "pwr").column(pr - 1, W - 22, [("GND", "GND"), ("OUT", "3V3"), ("IN", "5V")])
    ldo.body = (pr - 1, W - 22, pr + 1, W - 21)
    parts.append(ldo)
    return parts, (cl, cr)


# Two-lead parts placed by the router, standing across strips:
# (name, kind, value, net of lead 1, net of lead 2, min span, max span, near part)
LEADED = [
    ("F1", "fuse", "1 A polyfuse", "VRAW", "VF", 2, 2, "J8"),
    ("D1", "diode", "1N5819", "VF", "VIN", 4, 6, "J8"),
    ("D2", "diode", "P6KE18A", "GND", "VIN", 4, 6, "U5"),  # TVS: cathode to VIN
    ("C1", "ecap", "10u 35V", "VIN", "GND", 1, 1, "U5"),
    ("C2", "ecap", "22u", "5V", "GND", 1, 1, "U5"),
    ("D3", "diode", "1N5819", "5V", "5V_DEV", 4, 6, "U5"),
    ("C3", "ecap", "10u", "3V3", "GND", 1, 1, "U6"),
    ("C4", "cap", "100n", "3V3", "GND", 2, 3, "U3"),
    ("C5", "cap", "100n", "3V3", "GND", 2, 3, "U4"),
    ("R1", "res", "4k7", "SDA", "3V3", 3, 5, "U3"),
    ("R2", "res", "4k7", "SCL", "3V3", 3, 5, "U3"),
]

POWER_NETS = ("GND", "3V3", "5V", "VIN", "VF", "VRAW", "5V_DEV")


class Board:
    def __init__(self, parts):
        self.claim = {}  # (r, c) -> net: copper that must carry this net
        self.occ = set()  # holes with a lead in them
        self.cover = set()  # holes under a wire or part body
        self.keep = set()  # holes under a module
        self.soft = set()  # holes under an IC socket: wire links may go there, parts may not
        self.links = []  # (kind, name, value, (r1, c1), (r2, c2), net1, net2)
        self._rows = {}
        for r, net in RAILS.items():
            self.set_claim((r, 0), net)
            self.set_claim((r, W - 1), net)
            self.occ.update(((r, 0), (r, W - 1)))
        for p in parts:
            if p.body:
                r0, c0, r1, c1 = p.body
                for r in range(max(r0, 0), min(r1, H - 1) + 1):
                    for c in range(max(c0, 0), min(c1, W - 1) + 1):
                        (self.soft if p.kind == "dip" else self.keep).add((r, c))
            for i, (r, c, net, label) in enumerate(p.pins):
                if net == "NC":
                    net = "NC:%s.%d" % (p.name, i)
                    p.pins[i] = (r, c, net, label)
                if not self.claim_ok(r, c, net):
                    raise SystemExit("placement: %s pin %s at %s clashes" % (p.name, label, hole_name(r, c)))
                self.set_claim((r, c), net)
                self.occ.add((r, c))

    def row_claims(self, r):
        if r not in self._rows:
            self._rows[r] = sorted((c, n) for (rr, c), n in self.claim.items() if rr == r)
        return self._rows[r]

    def set_claim(self, h, net):
        self.claim[h] = net
        self._rows.pop(h[0], None)

    def neighbours(self, r, c):
        left = right = None
        for cc, n in self.row_claims(r):
            if cc < c:
                left = (cc, n)
            elif cc > c and right is None:
                right = (cc, n)
        return left, right

    def claim_ok(self, r, c, net):
        if not (0 <= r < H and 0 <= c < W):
            return False
        have = self.claim.get((r, c))
        if have is not None:
            return have == net
        left, right = self.neighbours(r, c)
        for nb in (left, right):
            if nb and nb[1] != net and abs(nb[0] - c) < 2:
                return False  # no hole left between them for a cut
        if left and right and left[1] == right[1] != net:
            return False  # would split that net's copper
        return True

    def islands(self, net):
        """Groups of claimed holes of net joined by copper or wires."""
        holes = [h for h, n in self.claim.items() if n == net]
        parent = {h: h for h in holes}

        def find(h):
            while parent[h] != h:
                parent[h] = parent[parent[h]]
                h = parent[h]
            return h

        def join(a, b):
            parent[find(a)] = find(b)

        rows = {}
        for (r, c) in holes:
            rows.setdefault(r, []).append(c)
        for r in rows:
            seq = self.row_claims(r)
            for (c1, n1), (c2, n2) in zip(seq, seq[1:]):
                if n1 == n2 == net:
                    join((r, c1), (r, c2))
        for kind, _, _, a, b, n1, n2 in self.links:
            if kind == "wire" and n1 == net:
                join(a, b)
        groups = {}
        for h in holes:
            groups.setdefault(find(h), set()).add(h)
        return list(groups.values())

    def free(self, h):
        return h not in self.occ and h not in self.cover and h not in self.keep

    def endpoint_island(self, r, c, net, islands):
        """Index of the island a new lead at (r, c) would join, -1 for a new
        island, None if it cannot go there."""
        if not self.free((r, c)) or not self.claim_ok(r, c, net):
            return None
        left, right = self.neighbours(r, c)
        for nb in (left, right):
            if nb and nb[1] == net:
                for i, isl in enumerate(islands):
                    if (r, nb[0]) in isl:
                        return i
        return -1

    def path(self, a, b):
        (r1, c1), (r2, c2) = a, b
        if c1 == c2:
            return [(r, c1) for r in range(min(r1, r2) + 1, max(r1, r2))]
        return [(r1, c) for c in range(min(c1, c2) + 1, max(c1, c2))]

    def path_ok(self, a, b):
        return all(h not in self.occ and h not in self.cover and h not in self.keep for h in self.path(a, b))

    def add_link(self, kind, name, value, a, b, n1, n2):
        self.set_claim(a, n1)
        self.set_claim(b, n2)
        self.occ.update((a, b))
        self.cover.update(self.path(a, b))
        self.links.append((kind, name, value, a, b, n1, n2))

    def endpoints(self, net, isl, allow_new=False):
        """Column -> [(row, island)] for every hole a lead of net could use."""
        cols = {}
        for r in range(H):
            for c in range(W):
                i = self.endpoint_island(r, c, net, isl)
                if i is None or (i < 0 and not allow_new):
                    continue
                cols.setdefault(c, []).append((r, i))
        return cols

    def route_net(self, net):
        """Join the net's islands one at a time with the cheapest path of
        strip runs and wire links (Dijkstra over holes)."""
        while True:
            isl = self.islands(net)
            if len(isl) <= 1:
                return True
            rails = [i for i in isl if any(h[0] in RAILS for h in i)]
            main = rails[0] if rails else max(isl, key=len) if net in POWER_NETS else isl[0]
            others = set().union(*[i for i in isl if i is not main])
            path = self.search(net, main, others)
            if path is None:
                return False
            for a, b in path:
                self.add_link("wire", "", "", a, b, net, net)

    def search(self, net, sources, targets):
        import heapq
        dist, prev, heap = {}, {}, []
        for h in sources:
            dist[h] = 0.0
            heap.append((0.0, h))
        heapq.heapify(heap)
        ok_cache = {}

        def ok(h):
            if h not in ok_cache:
                ok_cache[h] = self.claim_ok(h[0], h[1], net)
            return ok_cache[h]

        while heap:
            d, h = heapq.heappop(heap)
            if d > dist.get(h, 1e9):
                continue
            if h in targets:
                wires, cur = [], h
                while cur in prev:
                    p, how = prev[cur]
                    if how == "wire":
                        wires.append((p, cur))
                    cur = p
                return wires
            r, c = h
            steps = []
            for dc in (-1, 1):
                n = (r, c + dc)
                if 0 <= n[1] < W and ok(n):
                    steps.append((n, 0.1, "strip"))
            if self.free(h) and ok(h) and self.claim.get(h) is None:
                for r2 in range(H):
                    n = (r2, c)
                    if r2 != r and self.free(n) and ok(n) and self.claim.get(n) is None and self.path_ok(h, n):
                        steps.append((n, 3.0 + abs(r2 - r), "wire"))
            for n, cost, how in steps:
                nd = d + cost
                if nd < dist.get(n, 1e9):
                    dist[n] = nd
                    prev[n] = (h, how)
                    heapq.heappush(heap, (nd, n))
        return None

    @staticmethod
    def reach(r, c, island):
        return min(abs(cc - c) for (rr, cc) in island if rr == r)

    def place_leaded(self, name, kind, value, n1, n2, lo, hi, near):
        i1, i2 = self.islands(n1), self.islands(n2)
        e1 = self.endpoints(n1, i1, allow_new=True)
        e2 = self.endpoints(n2, i2, allow_new=True)
        best = None
        for c, ents in e1.items():
            other = dict(e2.get(c, []))
            for (r, a) in ents:
                for span in range(lo, hi + 1):
                    for r2 in (r - span, r + span):
                        if r2 not in other:
                            continue
                        b = other[r2]
                        cost = span + abs(r - near[0]) + abs(c - near[1])
                        cost += 0.5 * ((self.reach(r, c, i1[a]) if a >= 0 else 0) +
                                       (self.reach(r2, c, i2[b]) if b >= 0 else 0))
                        cost += (6 if a < 0 and i1 else 0) + (6 if b < 0 and i2 else 0)
                        if (r, c) in self.soft or (r2, c) in self.soft:
                            continue
                        if (best is None or cost < best[0]) and self.path_ok((r, c), (r2, c)) and \
                                not any(h in self.soft for h in self.path((r, c), (r2, c))):
                            best = (cost, (r, c), (r2, c))
        if best is None:
            return False
        self.add_link(kind, name, value, best[1], best[2], n1, n2)
        return True

    def cuts(self):
        out = []
        for r in range(H):
            seq = self.row_claims(r)
            for (c1, n1), (c2, n2) in zip(seq, seq[1:]):
                if n1 != n2:
                    # cut next to the busier side's last hole, outside module bodies if possible
                    opts = [c for c in range(c1 + 1, c2) if (r, c) not in self.occ]
                    outside = [c for c in opts if (r, c) not in self.keep]
                    out.append((r, (outside or opts)[0]))
        return out


def hole_name(r, c):
    s = ""
    r += 1
    while r:
        r, m = divmod(r - 1, 26)
        s = chr(65 + m) + s
    return "%s%d" % (s, c + 1)


def build(first=()):
    parts, _ = placement()
    by = {p.name: p for p in parts}
    bd = Board(parts)
    nets = {}
    for p in parts:
        for (r, c, net, label) in p.pins:
            nets.setdefault(net, []).append((p.name, label))
    signal = sorted((n for n in nets if not n.startswith("NC:") and n not in POWER_NETS),
                    key=lambda n: (n not in first, len(nets[n])))
    failed = []
    for n in list(dict.fromkeys([n for n in first if n in nets and not n.startswith("NC:")] + signal)):
        if not bd.route_net(n):
            failed.append(n)
    for name, kind, value, n1, n2, lo, hi, near in LEADED:
        rs = [r for (r, c, _, _) in by[near].pins]
        cs = [c for (r, c, _, _) in by[near].pins]
        centre = (sum(rs) / len(rs), sum(cs) / len(cs))
        if not bd.place_leaded(name, kind, value, n1, n2, lo, hi, centre):
            failed.append(name)
    for n in [n for n in signal if n not in failed] + ["VRAW", "VF", "VIN", "5V", "5V_DEV", "3V3", "GND"]:
        if not bd.route_net(n) and n not in failed:
            failed.append(n)
    failed = [n for n in failed if len(bd.islands(n)) > 1 or n in [x[0] for x in LEADED]
              and n not in [l[1] for l in bd.links]]
    return parts, bd, nets, failed


# A routing order known to work (found by build_best's search); tried first.
ORDER = ('SDA', '3V3', 'SCL', 'GND')


def build_best(tries=40):
    """Route in the stored order; failing that, reroute with the failed nets
    first, then in seeded random orders. Returns the best result."""
    import random
    rng = random.Random(1)
    best = None
    first = list(ORDER)
    for k in range(tries):
        res = build(tuple(first))
        if best is None or len(res[3]) < len(best[3]):
            best = res + (tuple(first),)
        if not res[3]:
            break
        if k < 6:
            first = list(dict.fromkeys(list(res[3]) + first))
        else:
            nets = sorted(n for n in res[2] if not n.startswith("NC:"))
            rng.shuffle(nets)
            first = list(dict.fromkeys(["GND"] + nets))
    if best[4] != tuple(ORDER) and not best[3]:
        print("found a working order: ORDER =", best[4], file=sys.stderr)
    return best[:4]


def verify(parts, bd, cuts):
    """Independent check: copper between cuts plus wires must join exactly
    the pins of each net."""
    parent = {}

    def find(h):
        parent.setdefault(h, h)
        while parent[h] != h:
            parent[h] = parent[parent[h]]
            h = parent[h]
        return h

    cutset = set(cuts)
    for r in range(H):
        for c in range(W - 1):
            if (r, c) not in cutset and (r, c + 1) not in cutset:
                parent[find((r, c))] = find((r, c + 1))
    for kind, _, _, a, b, _, _ in bd.links:
        if kind == "wire":
            parent[find(a)] = find(b)
    errors = []
    owner = {}
    for p in parts:
        for (r, c, net, label) in p.pins:
            g = find((r, c))
            if g in owner and owner[g][0] != net:
                errors.append("short: %s.%s (%s) and %s (%s)" % (p.name, label, net, owner[g][1], owner[g][0]))
            owner.setdefault(g, (net, "%s.%s" % (p.name, label)))
    for kind, name, _, a, b, n1, n2 in bd.links:
        if kind != "wire":
            for h, n in ((a, n1), (b, n2)):
                g = find(h)
                if g in owner and owner[g][0] != n:
                    errors.append("short: %s lead on %s touches %s" % (name, n, owner[g][0]))
                owner.setdefault(g, (n, name))
    groups = {}
    for p in parts:
        for (r, c, net, label) in p.pins:
            groups.setdefault(net, set()).add(find((r, c)))
    for kind, name, _, a, b, n1, n2 in bd.links:
        if kind != "wire":
            groups.setdefault(n1, set()).add(find(a))
            groups.setdefault(n2, set()).add(find(b))
    for net, gs in groups.items():
        if not net.startswith("NC:") and len(gs) > 1:
            errors.append("open: %s is in %d pieces" % (net, len(gs)))
    return errors


# ---- drawing ------------------------------------------------------------

P = 15  # pixels per hole
M = 34  # margin for labels
GROUP_CLASS = {"dev": "dev", "audio": "amber", "i2c": "ink", "disp": "red", "eth": "blue", "enc": "green",
               "pwr": "pwr"}


def xy(r, c):
    return M + c * P + P / 2, M + r * P + P / 2


def net_class(n):
    if n == "GND":
        return "w-gnd"
    if n in ("3V3",):
        return "w-3v3"
    if n in ("5V", "5V_DEV", "VIN", "VF", "VRAW"):
        return "w-5v"
    return "w-sig"


def e(s):
    return html.escape(str(s), quote=True)


def svg(parts, bd, cuts):
    w, h = M * 2 + W * P, M * 2 + H * P
    o = ['<svg viewBox="0 0 %d %d" role="img" aria-label="Stripboard layout seen from the component side">' % (w, h)]
    o.append('<rect class="board" x="%d" y="%d" width="%d" height="%d" rx="4"/>' % (M - 4, M - 4, W * P + 8, H * P + 8))
    for r in range(H):
        o.append('<rect class="strip" x="%d" y="%.1f" width="%d" height="%.1f"/>' % (M, M + r * P + 2, W * P, P - 4))
        o.append('<text class="axis" x="%d" y="%.1f" text-anchor="end">%s</text>' % (M - 8, M + r * P + P / 2 + 3, hole_name(r, 0)[:-1]))
    for r, net in RAILS.items():
        o.append('<rect class="rail %s" x="%d" y="%.1f" width="%d" height="%.1f"/>' % (net_class(net), M, M + r * P + 2, W * P, P - 4))
    for c in range(0, W, 5):
        o.append('<text class="axis" x="%.1f" y="%d" text-anchor="middle">%d</text>' % (M + c * P + P / 2, M - 10, c + 1))
    for r in range(H):
        for c in range(W):
            x, y = xy(r, c)
            o.append('<circle class="hole" cx="%.1f" cy="%.1f" r="2"/>' % (x, y))
    # module bodies
    for p in parts:
        if not p.body:
            continue
        r0, c0, r1, c1 = p.body
        x0, y0 = M + c0 * P + 1, M + r0 * P + 1
        cls = GROUP_CLASS[p.group]
        o.append('<rect class="body %s" x="%.1f" y="%.1f" width="%.1f" height="%.1f" rx="5"/>' % (cls, x0, y0, (c1 - c0 + 1) * P - 2, (r1 - r0 + 1) * P - 2))
        if p.kind in ("dev", "teensy", "dip"):
            o.append('<text class="ptitle" x="%.1f" y="%.1f" text-anchor="middle">%s</text>' % (x0 + (c1 - c0 + 1) * P / 2, y0 + (r1 - r0 + 1) * P / 2, e(p.name)))
    # cuts
    for (r, c) in cuts:
        x, y = xy(r, c)
        o.append('<path class="cut" d="M%.1f %.1fl8 8m0 -8l-8 8"/>' % (x - 4, y - 4))
    # links
    for kind, name, value, a, b, n1, n2 in bd.links:
        (x1, y1), (x2, y2) = xy(*a), xy(*b)
        if kind == "wire":
            o.append('<line class="wire %s" x1="%.1f" y1="%.1f" x2="%.1f" y2="%.1f"/>' % (net_class(n1), x1, y1, x2, y2))
        else:
            o.append('<line class="lead" x1="%.1f" y1="%.1f" x2="%.1f" y2="%.1f"/>' % (x1, y1, x2, y2))
            my = (y1 + y2) / 2
            bh = min(abs(y2 - y1) - 6, 22)
            if kind in ("res", "fuse", "diode", "cap"):
                o.append('<rect class="pbody %s" x="%.1f" y="%.1f" width="9" height="%.1f" rx="3"/>' % (kind, x1 - 4.5, my - bh / 2, bh))
            else:
                o.append('<circle class="pbody ecap" cx="%.1f" cy="%.1f" r="7"/>' % (x1, my))
            o.append('<text class="plabel" x="%.1f" y="%.1f">%s</text>' % (x1 + 8, my + 3, e(name)))
        for (x, y) in ((x1, y1), (x2, y2)):
            o.append('<circle class="joint" cx="%.1f" cy="%.1f" r="3"/>' % (x, y))
    # pins
    for p in parts:
        cls = GROUP_CLASS[p.group]
        for (r, c, net, label) in p.pins:
            x, y = xy(r, c)
            nc = net.startswith("NC:")
            o.append('<rect class="pin %s%s" x="%.1f" y="%.1f" width="9" height="9" rx="1.5"/>' % (cls, " nc" if nc else "", x - 4.5, y - 4.5))
        if p.kind in ("header", "screw", "sip", "to220"):
            r0 = min(r for r, _, _, _ in p.pins)
            c0 = p.pins[0][1]
            x, y = xy(r0, c0)
            o.append('<text class="ptitle" x="%.1f" y="%.1f" text-anchor="middle">%s</text>' % (x, y - 11, e(p.name)))
    o.append("</svg>")
    return "\n".join(o)


def svg_copper(parts, bd, cuts):
    """Copper side: mirrored left to right, strips, cuts and solder joints only."""
    w, h = M * 2 + W * P, M * 2 + H * P

    def mxy(r, c):
        return xy(r, W - 1 - c)

    o = ['<svg viewBox="0 0 %d %d" role="img" aria-label="Copper side of the stripboard, mirrored, with the strip cuts marked">' % (w, h)]
    o.append('<rect class="board" x="%d" y="%d" width="%d" height="%d" rx="4"/>' % (M - 4, M - 4, W * P + 8, H * P + 8))
    for r in range(H):
        o.append('<rect class="strip cu" x="%d" y="%.1f" width="%d" height="%.1f"/>' % (M, M + r * P + 1, W * P, P - 2))
        o.append('<text class="axis" x="%d" y="%.1f" text-anchor="start">%s</text>' % (M + W * P + 8, M + r * P + P / 2 + 3, hole_name(r, 0)[:-1]))
    for c in range(0, W, 5):
        x, _ = mxy(0, c)
        o.append('<text class="axis" x="%.1f" y="%d" text-anchor="middle">%d</text>' % (x, M - 10, c + 1))
    solder = {(r, c) for p in parts for (r, c, _, _) in p.pins}
    for _, _, _, a, b, _, _ in bd.links:
        solder.update((a, b))
    for r in range(H):
        for c in range(W):
            x, y = mxy(r, c)
            if (r, c) in solder:
                o.append('<circle class="solder" cx="%.1f" cy="%.1f" r="4"/>' % (x, y))
            else:
                o.append('<circle class="hole" cx="%.1f" cy="%.1f" r="2"/>' % (x, y))
    for (r, c) in cuts:
        x, y = mxy(r, c)
        o.append('<rect class="cutcu" x="%.1f" y="%.1f" width="9" height="%.1f" rx="2"/>' % (x - 4.5, y - P / 2 + 1, P - 2))
    o.append("</svg>")
    return "\n".join(o)


def legend_tables(parts, bd):
    rows = []
    for p in parts:
        pins = ", ".join("%s %s" % (hole_name(r, c), e(lbl)) for (r, c, net, lbl) in p.pins
                         if not net.startswith("NC:")) if p.kind in ("header", "screw", "sip", "to220") else ""
        first = min(p.pins)
        rows.append("<tr><td>%s</td><td>%s</td><td>%s</td><td>%s</td></tr>" % (
            e(p.name), e(p.title), hole_name(*first[:2]), pins))
    for kind, name, value, a, b, n1, n2 in bd.links:
        if kind != "wire":
            rows.append("<tr><td>%s</td><td>%s</td><td>%s to %s</td><td>%s to %s</td></tr>" % (
                e(name), e(value), hole_name(*a), hole_name(*b), e(n1), e(n2)))
    return "".join(rows)


def page(parts, bd, cuts, failed, errors):
    wires = [l for l in bd.links if l[0] == "wire"]
    leaded = [l for l in bd.links if l[0] != "wire"]
    joints = sum(len(p.pins) for p in parts) + 2 * len(bd.links)
    wire_len = sum(abs(a[0] - b[0]) + abs(a[1] - b[1]) for _, _, _, a, b, _, _ in wires) / 10
    area = W * H / 100
    stats = [("Board", "%d x %d holes, %.1f x %.1f in (%.0f sq in)" % (W, H, W / 10, H / 10, area)),
             ("Strip cuts", str(len(cuts))), ("Wire links", "%d (%.0f in of wire)" % (len(wires), wire_len)),
             ("Leaded parts", str(len(leaded))), ("Solder joints", str(joints))]
    stat_html = "".join('<div class="stat"><b>%s</b><span>%s</span></div>' % (v, e(k)) for k, v in stats)
    status = ""
    if failed or errors:
        items = "".join("<li>%s</li>" % e(x) for x in ["could not route: " + f for f in failed] + errors)
        status = '<div class="warn"><h2>Not finished</h2><ul>%s</ul></div>' % items
    wire_rows = "".join("<tr><td>%s</td><td>%s</td><td>%s</td></tr>" % (hole_name(*a), hole_name(*b), e(n1))
                        for _, _, _, a, b, n1, _ in sorted(wires, key=lambda l: (l[5], l[3])))
    cut_list = ", ".join(hole_name(r, c) for r, c in sorted(cuts))
    return f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>HL2 host stripboard</title>
<meta name="claude:search" content="Stripboard (Veroboard) layout for the ESP32-S3 Hermes-Lite 2 host: module placement, strip cuts, wire links and parts, generated and checked against the netlist, with counts of cuts, wires and solder joints to judge how much work the build is.">
<link rel="preconnect" href="https://fonts.googleapis.com">
<link href="https://fonts.googleapis.com/css2?family=Figtree:wght@400;600;800&display=swap" rel="stylesheet">
<style>
:root{{color-scheme:light dark;--bg:light-dark(#fff,#0e1116);--ink:light-dark(#111,#e8eaee);--mute:light-dark(#5b6270,#9aa3b2);--line:light-dark(#d9dce2,#2a303a);
--red:#e6261f;--blue:#0a5cff;--amber:#ffb400;--green:#00a05a}}
*{{box-sizing:border-box;min-width:0}}
body{{margin:0;background:var(--bg);color:var(--ink);font:16px/1.55 Figtree,system-ui,sans-serif;overflow-x:clip}}
main{{max-width:1240px;margin:0 auto}}
.band{{padding:clamp(24px,4vw,56px) max(5vw,16px)}}
.alt{{background:light-dark(#f3f4f6,#151a22)}}
h1{{font-size:clamp(32px,5vw,50px);line-height:1.05;font-weight:800;margin:0 0 10px}}
h2{{font-size:24px;margin:0 0 14px}}
p{{max-width:72ch;margin:0 0 12px}}
.lede{{color:var(--mute)}}
.stats{{display:flex;flex-wrap:wrap;gap:10px 40px;margin:18px 0}}
.stat{{display:flex;flex-direction:column}}.stat b{{font-size:30px;font-weight:800;line-height:1.1}}.stat span{{color:var(--mute);font-size:14px}}
.warn{{border:3px solid var(--red);padding:14px 18px;margin:16px 0}}
.scroll{{overflow-x:auto}}
figure{{margin:0}}
figure svg{{display:block;width:100%;min-width:760px;height:auto}}
figcaption{{color:var(--mute);font-size:14px;margin-top:8px}}
svg text{{font-family:Figtree,system-ui,sans-serif}}
.board{{fill:light-dark(#efe3c8,#3a3224)}}
.strip{{fill:light-dark(#e2c48f,#6b5530);opacity:.55}}
.hole{{fill:light-dark(#8a7350,#1d1810)}}
.axis{{fill:var(--mute);font-size:10px}}
.rail{{opacity:.35}}.rail.w-3v3{{fill:var(--red)}}.rail.w-gnd{{fill:light-dark(#222,#cfd3da)}}
.strip.cu{{fill:light-dark(#d9a65b,#8a6a35);opacity:1}}.solder{{fill:light-dark(#b7bcc4,#8d939c);stroke:light-dark(#6b7078,#c9ccd1)}}.cutcu{{fill:var(--bg);stroke:var(--red);stroke-width:2}}
.cut{{stroke:var(--red);stroke-width:2.5;fill:none;stroke-linecap:round}}
.body{{fill:var(--c);fill-opacity:.10;stroke:var(--c);stroke-width:1.5}}
.body.dev,.pin.dev{{--c:#1d6b45}}.body.pwr,.pin.pwr{{--c:#7a4fd0}}
.red{{--c:var(--red)}}.blue{{--c:var(--blue)}}.amber{{--c:var(--amber)}}.green{{--c:var(--green)}}.ink{{--c:var(--ink)}}
.pin{{fill:var(--c);stroke:var(--bg);stroke-width:1}}.pin.nc{{fill:var(--bg);stroke:var(--c);stroke-width:1.5}}
.ptitle{{fill:var(--ink);font-size:11px;font-weight:800}}
.wire{{stroke-width:3.5;stroke-linecap:round}}.w-gnd{{stroke:light-dark(#222,#cfd3da)}}.w-3v3{{stroke:var(--red)}}.w-5v{{stroke:#f07800}}.w-sig{{stroke:var(--blue)}}
.joint{{fill:var(--bg);stroke:var(--ink);stroke-width:1.2}}
.lead{{stroke:var(--mute);stroke-width:2}}
.pbody{{stroke:var(--ink);stroke-width:1.2}}.pbody.res{{fill:#d9b98a}}.pbody.cap{{fill:#f0c419}}.pbody.ecap{{fill:#3b5bdb}}.pbody.diode{{fill:#444}}.pbody.fuse{{fill:#e8e0a0}}
.plabel{{fill:var(--ink);font-size:10px;font-weight:600}}
.keys{{display:flex;flex-wrap:wrap;gap:8px 18px;margin:10px 0;font-size:14px}}
.k{{display:inline-flex;align-items:center;gap:6px}}.k i{{display:inline-block;width:22px;height:4px;border-radius:2px;background:var(--c)}}
table{{border-collapse:collapse;font-size:14px;width:100%}}
td,th{{text-align:left;padding:4px 10px 4px 0;border-bottom:1px solid var(--line);vertical-align:top}}
.cols{{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,340px),1fr));gap:24px}}
.cutlist{{font-family:ui-monospace,monospace;font-size:13px;line-height:1.8}}
.notes li{{margin-bottom:6px;max-width:78ch}}
@media print{{:root{{color-scheme:light}}body{{font-size:10px}}.band{{padding:8px 0}}.alt{{background:none}}figure svg{{min-width:0}}
h1{{font-size:22px}}h2{{font-size:15px}}.stat b{{font-size:18px}}table{{font-size:9px}}.band:first-child{{break-after:page}}}}
@page{{size:letter landscape;margin:0.35in}}
</style>
</head>
<body>
<main>
<section class="band">
<h1>HL2 host stripboard</h1>
<p class="lede">A first try at the whole circuit on one piece of stripboard, to see how much work it is. Generated by <code>tools/stripboard.py</code>, which places the modules, routes the wire links, works out the strip cuts and checks every connection against the netlist.</p>
{status}
<div class="stats">{stat_html}</div>
<div class="keys"><span class="k" style="--c:var(--blue)"><i></i>signal wire</span><span class="k" style="--c:var(--red)"><i></i>3.3 V wire</span><span class="k" style="--c:#f07800"><i></i>5 V / input wire</span><span class="k" style="--c:light-dark(#222,#cfd3da)"><i></i>ground wire</span><span class="k" style="--c:var(--red)"><b style="color:var(--red)">&#x2715;</b>&nbsp;strip cut</span><span class="k">hollow pin: not connected</span><span class="k">strips A and AQ: 3.3 V rail; B and AR: ground rail</span></div>
<div class="scroll"><figure>
{svg(parts, bd, cuts)}
<figcaption>Component side. Strips run left to right; cuts are made from the copper side, so mirror left and right when drilling. Shaded boxes are module outlines, as far as the layout knows them.</figcaption>
</figure></div>
</section>
<section class="band alt">
<h2>Copper side, for the cuts</h2>
<p>The same board turned over, so left and right are swapped: hole 1 is now on the right. Each red box is a cut: drill the hole with a 3-4 mm bit by hand, or cut the copper between two holes with a knife. Grey dots are solder joints.</p>
<div class="scroll"><figure>
{svg_copper(parts, bd, cuts)}
</figure></div>
</section>
<section class="band">
<div class="cols">
<div><h2>Parts</h2><table><tr><th>Ref</th><th>What</th><th>At</th><th>Pins</th></tr>{legend_tables(parts, bd)}</table></div>
<div><h2>Wire links</h2><table><tr><th>From</th><th>To</th><th>Net</th></tr>{wire_rows}</table>
<h2 style="margin-top:24px">Strip cuts</h2><p class="cutlist">{cut_list}</p></div>
</div>
</section>
<section class="band">
<h2>Assumptions</h2>
<ul class="notes">
<li>Dev board: ESP32-S3-DevKitC-1, its two header rows {DEV_SPAN / 10:.1f}" apart. From Espressif's v1.0 PCB drawing (25.40 x 62.74 mm board, rows 1.27 mm in from each edge). Clones can differ, so check yours.</li>
<li>Audio board: Teensy audio board Rev D, on its Teensy 4.0 footprint (two rows of 14, 0.6" apart). Only its 3.3V, GND, MCLK, BCLK, LRCLK, TX, RX, SDA and SCL pins are used.</li>
<li>Expanders: PCA8574 (or PCF8574) DIP-16 chips in sockets, with 4.7 k I2C pull-ups R1 and R2. Breakout modules would take more room and a 5-wire lead each.</li>
<li>Displays, encoders and the W5500 module plug into 0.1" headers with Dupont leads; header pins are ordered to line up with the dev board where possible, so follow the labels, not the usual module order.</li>
<li>All modules sit in socket strips, so the dev board and audio board can come out for programming and testing.</li>
<li>Power: polyfuse, series 1N5819 for reverse protection, P6KE18A TVS, TSR 2-2450 to 5 V, 1N5819 into the dev board's 5V pin, LD1117V33 for the 3.3 V rail. The LC filters from the wiring page are left off here.</li>
</ul>
</section>
</main>
</body>
</html>
"""


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--check", action="store_true", help="fail if the page is stale or the layout is wrong")
    a = ap.parse_args()
    parts, bd, nets, failed = build_best()
    cuts = bd.cuts()
    errors = verify(parts, bd, cuts)
    for x in failed:
        print("could not route:", x, file=sys.stderr)
    for x in errors:
        print("layout error:", x, file=sys.stderr)
    text = page(parts, bd, cuts, failed, errors)
    bad = 1 if failed or errors else 0
    if a.check:
        if not OUT.exists() or OUT.read_text() != text:
            print(f"{OUT.relative_to(ROOT)} is out of date: run python3 -I tools/stripboard.py", file=sys.stderr)
            return 1
        return bad
    OUT.write_text(text)
    wires = sum(1 for l in bd.links if l[0] == "wire")
    print(f"wrote {OUT.relative_to(ROOT)}: {len(cuts)} cuts, {wires} wires, {len(bd.links) - wires} parts, "
          f"{len(failed)} unrouted, {len(errors)} errors")
    return bad


if __name__ == "__main__":
    sys.exit(main())

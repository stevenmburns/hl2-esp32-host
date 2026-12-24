#!/usr/bin/env python3
"""Preview hl2host's decode web page on the laptop, without the board.

Serves hl2host/main/web/index.html at / and answers /api/decodes?since=N
the way the board does (hl2host/main/web.c and ftx_log.c), from decodes
replayed out of WSJT-X-style text files: one file per slot, in name order,
each released when its slot ends (as on the board, about a second after),
with the slot's time set to the current UTC slot. Lines look like

    214515  -8  0.2 1234 ~  CQ K1ABC FN42

('~' FT8, '+' FT4), as jt9 writes them; any other line is ignored. After
the last file it starts again from the first.

    python3 -I tools/web_preview.py DIR [--port 8080] [--ft4] [--dial 14074000]

then open http://localhost:8080/ in a browser.
"""

import argparse
import glob
import http.server
import json
import os
import re
import threading
import time
import urllib.parse

PAGE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "hl2host", "main", "web", "index.html")
RING = 1000  # entries kept, as LOG_ENTRIES in ftx_task.c
PER_RESPONSE = 150  # roughly what fits in the board's 24 KB response
LINE = re.compile(r"^\s*\d{4,6}\s+(-?\d+)\s+(-?[\d.]+)\s+(\d+)\s+[~+]\s+(.*?)\s*$")


def load_slots(directory):
    slots = []
    for path in sorted(glob.glob(os.path.join(directory, "*.txt"))):
        decodes = []
        with open(path, encoding="utf-8", errors="replace") as f:
            for line in f:
                m = LINE.match(line)
                if m:
                    snr, dt, freq, text = m.groups()
                    # After a run of spaces jt9 may add a marker ("a1": a priori,
                    # "?") or, after a CQ, a country name.
                    parts = re.split(r"\s{2,}", text)
                    ap = any(re.fullmatch(r"a\d", p) for p in parts[1:])
                    decodes.append((int(snr), float(dt), int(freq), parts[0], ap))
        if decodes:
            slots.append(decodes)
    return slots


class Log:
    def __init__(self):
        self.lock = threading.Lock()
        self.entries = []  # newest last, at most RING
        self.next_seq = 1

    def add(self, slot_utc, proto, dial, snr, dt, freq, text, ap=False):
        with self.lock:
            self.entries.append(
                {"seq": self.next_seq, "t": slot_utc, "proto": proto, "dial": dial, "snr": snr,
                 "dt": round(dt, 1), "freq": freq, "ap": ap, "text": text})
            self.next_seq += 1
            del self.entries[:-RING]

    def since(self, since):
        with self.lock:
            newest = self.next_seq - 1
            newer = [e for e in self.entries if e["seq"] > since]
            out = newer[:PER_RESPONSE]
            last = out[-1]["seq"] if out else min(since, newest)
            return {"decodes": out, "last": last, "more": len(newer) > len(out)}


def replay(log, slots, proto, dial, period):
    i = 0
    while True:
        now = time.time()
        slot_start = int(now // period) * period
        # The board shows a slot about a second after it ends.
        release = slot_start + period + 1.0
        time.sleep(max(0.0, release - time.time()))
        for snr, dt, freq, text, a in slots[i % len(slots)]:
            log.add(int(slot_start), proto, dial, snr, dt, freq, text, a)
        i += 1


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dir", help="directory of WSJT-X-style decode files, one per slot")
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--ft4", action="store_true", help="7.5 s slots, shown as FT4")
    ap.add_argument("--dial", type=int, default=14074000, help="dial frequency to report, Hz")
    ap.add_argument("--backlog", type=int, default=3, help="slots already in the log at start")
    args = ap.parse_args()

    slots = load_slots(args.dir)
    if not slots:
        raise SystemExit(f"no decodes found in {args.dir}/*.txt")
    proto, period = ("FT4", 7.5) if args.ft4 else ("FT8", 15.0)
    log = Log()
    # A few slots already decoded, as if the page opened mid-session.
    first = int(time.time() // period) * period - period * args.backlog
    for k in range(min(args.backlog, len(slots))):
        for snr, dt, freq, text, a in slots[k]:
            log.add(int(first + k * period), proto, args.dial, snr, dt, freq, text, a)
    rest = slots[args.backlog:] + slots[:args.backlog]
    threading.Thread(target=replay, args=(log, rest, proto, args.dial, period), daemon=True).start()

    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            url = urllib.parse.urlparse(self.path)
            if url.path == "/":
                with open(PAGE, "rb") as f:
                    body, ctype = f.read(), "text/html; charset=utf-8"
            elif url.path == "/api/decodes":
                q = urllib.parse.parse_qs(url.query)
                try:
                    since = int(q.get("since", ["0"])[0])
                except ValueError:
                    since = 0
                body = json.dumps({"mode": proto, "dial": args.dial, "log": log.since(since)},
                                  separators=(",", ":")).encode()
                ctype = "application/json"
            else:
                self.send_error(404)
                return
            self.send_response(200)
            self.send_header("Content-Type", ctype)
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, fmt, *a):
            pass

    print(f"{len(slots)} slots from {args.dir}; open http://localhost:{args.port}/")
    http.server.ThreadingHTTPServer(("127.0.0.1", args.port), Handler).serve_forever()


if __name__ == "__main__":
    main()

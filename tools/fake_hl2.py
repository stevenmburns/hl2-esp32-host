#!/usr/bin/env python3
"""Fake Hermes-Lite 2 for testing hl2host without the radio.

Speaks enough HPSDR Protocol 1 to stand in for an HL2 on the LAN:
  * answers discovery (EF FE 02) with an HL2-style 60-byte reply
  * starts/stops streaming on EF FE 04
  * decodes the host's EP2 C&C (sample rate, receivers, duplex, RX/TX
    frequency, MOX) and logs every change
  * streams EP6 I/Q at the configured sample rate: a carrier at an absolute
    RF frequency (--tone) plus noise, so tuning moves it in the baseband
  * stops streaming if the host goes quiet (watchdog), like the real radio
  * optionally plays recorded slots of I/Q (--iq-slots, 48 kHz complex
    float32, 15 s per slot, e.g. FT8 from hl2host/test/ftx_mkiq) at an RF
    frequency (--iq-freq), one slot per UTC 15 s period, in place of the
    carrier

Independent of the C code in hl2host/ on purpose: it is written from the
protocol description, so the two can check each other.

    python3 tools/fake_hl2.py                    # listen on UDP 1024
    python3 tools/fake_hl2.py --tone 14201000 --drop-every 50
    python3 tools/fake_hl2.py --write-golden FILE   # packets for C unit tests
    python3 tools/fake_hl2.py --iq-slots rec.iq --iq-freq 14074000
"""

import argparse
import array
import cmath
import math
import random
import socket
import struct
import sys
import threading
import time

PORT = 1024
RATES = [48000, 96000, 192000, 384000]
SEQ_MOD = 1 << 20
FULL_SCALE = (1 << 23) - 1
GW_MAJOR, GW_MINOR = 73, 2
WATCHDOG_S = 2.0
IQ_RATE = 48000
IQ_SLOT_S = 15
IQ_SLOT_SAMPLES = IQ_RATE * IQ_SLOT_S


def log(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


def samples_per_frame(n_rx):
    return 504 // (6 * n_rx + 2)


def discovery_reply(mac, running, n_rx_avail=4):
    r = bytearray(60)
    r[0:3] = b"\xef\xfe" + bytes([0x03 if running else 0x02])
    r[3:9] = mac
    r[9] = GW_MAJOR
    r[10] = 0x06
    r[19] = n_rx_avail
    r[20] = 0x40 | 5
    r[21] = GW_MINOR
    return bytes(r)


def s24(v):
    v = max(-(1 << 23), min(FULL_SCALE, int(v)))
    return (v & 0xFFFFFF).to_bytes(3, "big")


def encode_ep6(seq, n_rx, samples, status_cc):
    """samples: list (per sample) of list (per receiver) of (i, q) ints.
    Must hold exactly 2 * samples_per_frame(n_rx) entries."""
    spf = samples_per_frame(n_rx)
    assert len(samples) == 2 * spf
    out = bytearray(b"\xef\xfe\x01\x06" + struct.pack(">I", seq))
    for f in range(2):
        fr = bytearray(b"\x7f\x7f\x7f" + bytes(status_cc[f]))
        for s in samples[f * spf:(f + 1) * spf]:
            for i, q in s:
                fr += s24(i) + s24(q)
            fr += b"\x00\x00"
        fr += bytes(512 - len(fr))
        out += fr
    assert len(out) == 1032
    return bytes(out)


class Radio:
    def __init__(self, args):
        self.args = args
        self.mac = bytes.fromhex(args.mac.replace(":", ""))
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind((args.bind, args.port))
        self.lock = threading.Lock()
        self.host = None
        self.running = False
        self.rate_code = 0
        self.n_rx = 1
        self.duplex = False
        self.rx_freq = [0] * 12
        self.tx_freq = 0
        self.mox = False
        self.last_ep2 = 0.0
        self.ep2_count = 0
        self.ep2_bad = 0
        self.phase = [0.0] * 12
        self.slot = 0
        self.seq = 0
        self.iq = None
        if args.iq_slots:
            self.iq = array.array("f")
            with open(args.iq_slots, "rb") as f:
                self.iq.frombytes(f.read())
            self.iq_slots = len(self.iq) // (2 * IQ_SLOT_SAMPLES)
            log("loaded %d slots of I/Q from %s" % (self.iq_slots, args.iq_slots))
        self.t_sample0 = None  # wall-clock time of the stream's first sample
        self.n_sent = 0        # samples generated since then

    # ---- host -> radio ----
    def handle(self, data, addr):
        if len(data) < 3 or data[0] != 0xEF or data[1] != 0xFE:
            return
        cmd = data[2]
        if cmd == 0x02:
            log("discovery from %s:%d" % addr)
            self.sock.sendto(discovery_reply(self.mac, self.running), addr)
        elif cmd == 0x04 and len(data) >= 4:
            run = bool(data[3] & 1)
            with self.lock:
                if run and not self.running:
                    self.host, self.running = addr, True
                    self.last_ep2 = time.monotonic()
                    self.seq = 0
                    log("START from %s:%d" % addr)
                elif not run and self.running:
                    self.running = False
                    log("STOP from %s:%d" % addr)
        elif cmd == 0x01 and len(data) >= 1032 and data[3] == 0x02:
            self.handle_ep2(data, addr)

    def handle_ep2(self, data, addr):
        with self.lock:
            self.ep2_count += 1
            self.last_ep2 = time.monotonic()
            for f in range(2):
                fr = data[8 + 512 * f: 8 + 512 * (f + 1)]
                if fr[0:3] != b"\x7f\x7f\x7f":
                    self.ep2_bad += 1
                    continue
                self.apply_cc(fr[3:8])

    def apply_cc(self, cc):
        addr = (cc[0] >> 1) & 0x3F
        mox = bool(cc[0] & 1)
        data = int.from_bytes(cc[1:5], "big")
        if mox != self.mox:
            self.mox = mox
            log("MOX", "ON" if mox else "off")
        if addr == 0x00:
            rate = (data >> 24) & 3
            n_rx = ((data >> 3) & 0xF) + 1
            duplex = bool(data & 4)
            if (rate, n_rx, duplex) != (self.rate_code, self.n_rx, self.duplex):
                self.rate_code, self.n_rx, self.duplex = rate, n_rx, duplex
                log("config: rate %d Hz, %d rx, duplex %s" % (RATES[rate], n_rx, duplex))
        elif addr == 0x01:
            if data != self.tx_freq:
                self.tx_freq = data
                log("TX freq %d Hz" % data)
        elif 0x02 <= addr <= 0x08:
            i = addr - 0x02
            if data != self.rx_freq[i]:
                self.rx_freq[i] = data
                log("RX%d freq %d Hz" % (i + 1, data))

    # ---- radio -> host ----
    def status_cc(self):
        s = self.slot
        self.slot = (self.slot + 1) % 4
        c0 = (s << 3) | (1 if self.mox else 0)
        if s == 0:
            return [c0, 0x1E, 0, 0, GW_MAJOR]
        return [c0, 0, 0, 0, 0]

    def iq_sample(self, t):
        """Recorded I/Q at wall-clock time t: slot (t // 15) mod the slot count."""
        k = int(t // IQ_SLOT_S)
        pos = int((t - k * IQ_SLOT_S) * IQ_RATE)
        if pos >= IQ_SLOT_SAMPLES:
            return 0j
        i = 2 * ((k % self.iq_slots) * IQ_SLOT_SAMPLES + pos)
        return complex(self.iq[i], self.iq[i + 1])

    def make_samples(self, n, n_rx, rate):
        a = self.args
        if self.iq is not None:
            return self.make_iq_samples(n, n_rx, rate)
        amp = FULL_SCALE * 10 ** (a.level / 20)
        noise = FULL_SCALE * 10 ** (a.noise / 20)
        out = [[None] * n_rx for _ in range(n)]
        for r in range(n_rx):
            # Duplex off: RX1 follows the TX frequency, as on the HL2.
            lo = self.rx_freq[r] if (self.duplex or r > 0) else self.tx_freq
            offset = a.tone - lo
            step = 2 * math.pi * offset / rate
            ph = self.phase[r]
            in_band = abs(offset) < rate / 2
            for k in range(n):
                v = cmath.rect(amp, ph) if in_band else 0
                out[k][r] = (v.real + random.gauss(0, noise), v.imag + random.gauss(0, noise))
                ph += step
            self.phase[r] = math.fmod(ph, 2 * math.pi)
        return out

    def make_iq_samples(self, n, n_rx, rate):
        a = self.args
        noise = FULL_SCALE * 10 ** (a.noise / 20)
        if self.t_sample0 is None:
            self.t_sample0, self.n_sent = time.time(), 0
        out = [[None] * n_rx for _ in range(n)]
        for r in range(n_rx):
            lo = self.rx_freq[r] if (self.duplex or r > 0) else self.tx_freq
            offset = a.iq_freq - lo
            usable = rate == IQ_RATE and abs(offset) < rate / 2 - 4000
            for k in range(n):
                t = self.t_sample0 + (self.n_sent + k) / rate
                v = self.iq_sample(t) * FULL_SCALE if usable else 0j
                if usable and offset:
                    v *= cmath.exp(2j * math.pi * offset * t)
                out[k][r] = (v.real + random.gauss(0, noise), v.imag + random.gauss(0, noise))
        self.n_sent += n
        return out

    def stream(self):
        t_next = None
        sent = dropped = 0
        t_report = time.monotonic()
        while True:
            with self.lock:
                running, host = self.running, self.host
                if running and time.monotonic() - self.last_ep2 > WATCHDOG_S:
                    self.running = running = False
                    log("watchdog: no EP2 for %.1f s, stopping" % WATCHDOG_S)
                n_rx, rate = self.n_rx, RATES[self.rate_code]
            if not running:
                t_next = None
                self.t_sample0 = None
                time.sleep(0.01)
                continue
            spp = 2 * samples_per_frame(n_rx)
            now = time.monotonic()
            if t_next is None:
                t_next = now
            if now < t_next:
                time.sleep(min(t_next - now, 0.005))
                continue
            with self.lock:
                samples = self.make_samples(spp, n_rx, rate)
                cc = [self.status_cc(), self.status_cc()]
                seq = self.seq
                self.seq = (self.seq + 1) % SEQ_MOD
            de = self.args.drop_every
            if de and seq % de == de - 1:
                dropped += 1
            else:
                self.sock.sendto(encode_ep6(seq, n_rx, samples, cc), host)
                sent += 1
            t_next += spp / rate
            if now - t_next > 0.5:  # fell far behind (e.g. laptop stalled)
                t_next = now
            if now - t_report >= 5:
                with self.lock:
                    ep2, bad = self.ep2_count, self.ep2_bad
                    self.ep2_count = 0
                dt = now - t_report
                log("EP6 sent %.0f/s (dropped %d on purpose)  EP2 received %.0f/s%s"
                    % (sent / dt, dropped, ep2 / dt, ("  BAD FRAMES %d" % bad) if bad else ""))
                sent = dropped = 0
                t_report = now

    def serve(self):
        threading.Thread(target=self.stream, daemon=True).start()
        what = ("%d recorded slots at %d Hz" % (self.iq_slots, self.args.iq_freq) if self.iq is not None
                else "carrier at %d Hz" % self.args.tone)
        log("fake HL2 %s listening on %s:%d, %s" % (self.args.mac, self.args.bind or "*", self.args.port, what))
        while True:
            data, addr = self.sock.recvfrom(2048)
            self.handle(data, addr)


def golden_samples(n_rx, packet):
    """Deterministic test pattern shared with hl2host/test (see test_hl2_proto.c)."""
    spp = 2 * samples_per_frame(n_rx)
    out = []
    for k in range(spp):
        row = []
        for r in range(n_rx):
            n = packet * spp + k
            i = ((n * 1103 + r * 7919) % (1 << 24)) - (1 << 23)
            q = -i - 1 if r % 2 == 0 else (i >> 3)
            row.append((i, q))
        out.append(row)
    return out


def write_golden(path):
    """Packets: (n_rx=1, seq 5), (n_rx=2, seq 0xFFFFF), (n_rx=4, seq 7), with
    extreme values patched into the first samples."""
    blobs = []
    for idx, (n_rx, seq) in enumerate([(1, 5), (2, 0xFFFFF), (4, 7)]):
        s = golden_samples(n_rx, idx)
        s[0][0] = (FULL_SCALE, -(1 << 23))
        s[1][0] = (-1, 0)
        cc = [[0x01, 0x1E, 0x00, 0x7F, GW_MAJOR], [0x08, 0, 0, 0, 0]]
        blobs.append(encode_ep6(seq, n_rx, s, cc))
    with open(path, "wb") as f:
        f.write(b"".join(blobs))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--port", type=int, default=PORT)
    p.add_argument("--bind", default="", help="address to bind (default all)")
    p.add_argument("--mac", default="00:1c:c0:fa:ce:01")
    p.add_argument("--tone", type=int, default=14_201_000, help="carrier RF frequency in Hz")
    p.add_argument("--level", type=float, default=-20.0, help="carrier level, dBFS")
    p.add_argument("--noise", type=float, default=-80.0, help="noise level per component, dBFS")
    p.add_argument("--drop-every", type=int, default=0, help="skip sending every Nth EP6 packet")
    p.add_argument("--write-golden", metavar="FILE", help="write test packets and exit")
    p.add_argument("--iq-slots", metavar="FILE", help="play recorded 15 s slots of 48 kHz I/Q (float32 pairs)")
    p.add_argument("--iq-freq", type=int, default=14_074_000, help="RF frequency of the recorded I/Q (dial)")
    a = p.parse_args()
    if a.write_golden:
        write_golden(a.write_golden)
        return
    try:
        Radio(a).serve()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    sys.exit(main())

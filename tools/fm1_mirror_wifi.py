#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (C) 2026 Patrick Kellogg
"""Save an FM-1's screen as a PNG, over Wi-Fi: an fm1-base firmware built with mirror = true and the Wi-Fi remote
(fm1.toml wifi_remote = true, wifi = true, wifi_stack = "own"; device/wifi_remote.c, mirror_wifi.c). The same
protocol as over USB (tools/fm1_mirror.py, whose decoder this uses), carried in UDP datagrams to port 5959.

    python3 tools/fm1_mirror_wifi.py screen.png [--ip 192.168.4.1] [--code NNNN] [--scale N] [--watch SECONDS]

192.168.4.1 is the FM-1 as its own network (wifi_ap = true): join it first. The first time this computer talks to
the FM-1 (until it powers off), the FM-1 shows a code on its screen: give it with --code, or type it when asked.
Asks for the whole screen, waits until it has arrived, turns the mirror off and writes the PNG. --watch keeps it on that long first (keep-alives every 2 s),
printing the frames and bytes a second. No packages needed. Exit codes: 0 done, 4 no screen came.
"""
import argparse
import os
import socket
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import fm1_backup as B  # noqa: E402
import fm1_mirror as M  # noqa: E402

PORT = 5959
MR_REMOTE = 0x54
WR_PAIR = 0x58          # the pairing: FM-1 -> 1 byte (0 send the code shown, 1 paired, 2 wrong); computer -> the code, u16


def pair_answer(d):
    """a datagram that is a pairing answer (the only datagrams the FM-1 sends a computer not paired) -> its status"""
    f = B.parse_frame(d) if d[:1] == b"\xF0" else None
    return f[1][0] if f and f[0] == WR_PAIR and len(f[1]) == 1 else None


class Stream:
    """datagrams (a 16-bit number, then the stream) -> whole F0..F7 messages (a message may span two datagrams); a
    gap in the numbers: what was being put together is dropped and .lost counts it (the viewer asks for a refresh)"""

    def __init__(self):
        self.buf, self.bytes, self.dgrams, self.lost, self.next, self.dups = bytearray(), 0, 0, 0, None, 0

    def feed(self, d):
        self.bytes += len(d)
        self.dgrams += 1
        if len(d) < 2:
            return []
        n = d[0] | d[1] << 8
        if self.next is not None and ((n - self.next) & 0xFFFF) >= 0x8000:
            self.dups += 1                           # (one already had: the radio sent it again, its ACK missed)
            return []
        if self.next is not None and n != self.next:
            self.lost += (n - self.next) & 0xFFFF
            self.buf.clear()
        self.next = (n + 1) & 0xFFFF
        self.buf += d[2:]
        out = []
        while True:
            s = self.buf.find(0xF0)
            if s < 0:
                self.buf.clear()
                break
            e = self.buf.find(0xF7, s)
            if e < 0:
                del self.buf[:s]
                break
            out.append(bytes(self.buf[s:e + 1]))
            del self.buf[:e + 1]
        return out


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("png")
    p.add_argument("--ip", default="192.168.4.1")
    p.add_argument("--code", type=int, default=None, help="the code the FM-1's screen shows (else asked for)")
    p.add_argument("--scale", type=int, default=2)
    p.add_argument("--watch", type=float, default=0.0)
    p.add_argument("--wake", type=float, default=0.2, help="a 1-byte datagram this often (s, 0 none): keeps the computer's Wi-Fi from dozing (a Mac misses the answers without it)")
    p.add_argument("--press", type=int, default=-1, help="a button (B_*) pressed by the remote once the screen came, and again at the end")
    a = p.parse_args()
    sk = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sk.bind(("", 0))
    sk.settimeout(0.05)
    dst = (a.ip, PORT)
    st, scr = Stream(), M.Screen()
    sk.sendto(B.frame(M.MR_REQ, b"\x02"), dst)       # on, the whole screen
    t0 = last_ka = last = time.monotonic()
    got = hello = False
    seen_b = seen_f = 0
    ka_sent, rtts, seq, pressed, peak = None, [], 1, False, 0.0

    answered, resends = set(), 0
    code = a.code

    def pair(status):
        """the FM-1 asks for the code on its screen (0), refused one (2) or took it (1)"""
        nonlocal code, t0
        if status == 1:
            print("paired")
            sk.sendto(B.frame(M.MR_REQ, b"\x02"), dst)
            t0 = time.monotonic()
            return
        if status == 2:
            print("wrong code (after three, the FM-1 shows a new one)")
            code = None
        if code is None:
            code = int(input("hold PLAY on the FM-1 for 2 seconds (then just Return), or type the code it shows: ") or -1)
            if code < 0:
                return                                   # (PLAY pressed: the FM-1 answers 1 by itself)
            t0 = time.monotonic()
        time.sleep(1.0)                                  # (one try a second)
        sk.sendto(B.frame(WR_PAIR, bytes([code & 0xFF, code >> 8 & 0xFF])), dst)

    def take():
        """what came: the screen, the hellos (round trips), the remote's answers"""
        nonlocal hello, ka_sent, got, last
        try:
            d, _ = sk.recvfrom(2048)
        except socket.timeout:
            return
        ps = pair_answer(d)
        if ps is not None:
            pair(ps)
            return
        for m in st.feed(d):
            cmd = scr.frame(m)
            if cmd == M.MR_REQ:
                hello = True
                if ka_sent is not None:
                    rtts.append((time.monotonic() - ka_sent) * 1000)
                    ka_sent = None
            elif cmd == MR_REMOTE:
                f = B.parse_frame(m)
                if f and f[1]:
                    answered.add(f[1][0])
            if cmd in (M.MR_RECT, M.MR_FILL):
                got, last = True, time.monotonic()

    def press(b):
        """down, then up: each sent again until the FM-1 answers it (its seq: never done twice)"""
        nonlocal seq, resends
        for v in (1, 0):
            q = seq & 0x7F
            seq += 1
            for tries in range(12):
                sk.sendto(B.frame(MR_REMOTE, bytes([q, 1, b, v, 0])), dst)
                resends += tries > 0
                t = time.monotonic()
                while q not in answered and time.monotonic() - t < 0.25:
                    take()
                if q in answered:
                    break
            else:
                print(f"the remote's {'down' if v else 'up'} was never answered")
    last_wake = t0
    lost_seen = last_refresh = 0
    while True:
        take()
        now = time.monotonic()
        if st.lost != lost_seen and now - last_refresh > 0.5:   # a datagram lost: the whole screen again
            lost_seen, last_refresh = st.lost, now
            sk.sendto(B.frame(M.MR_REQ, b"\x02"), dst)
        if a.wake and now - last_wake > a.wake:
            sk.sendto(b"\x00", dst)                    # (a byte the FM-1 ignores: the computer's Wi-Fi kept awake)
            last_wake = now
        if now - last_ka > 2.0:
            sk.sendto(B.frame(M.MR_REQ, b"\x01"), dst)   # the keep-alive (answered with a hello: the round trip)
            ka_sent = last_ka = now
            if got and a.press >= 0 and not pressed:
                press(a.press)
                pressed = True
            if a.watch:
                kbs = (st.bytes - seen_b) / 2.0 / 1024
                peak = max(peak, kbs)
                print(f"{now - t0:5.1f} s  frames {scr.frames - seen_f:4d}  {kbs:6.1f} KB/s"
                      f"  bad {scr.bad}  lost {st.lost}  dup {st.dups}  rtt {rtts[-1] if rtts else 0:5.0f} ms", flush=True)
                seen_b, seen_f = st.bytes, scr.frames
        if not got and now - t0 > 6.0:
            print("no screen came" + (" (a hello did)" if hello else " (no answer at all: on the FM-1's network?)"))
            return 4
        if got and now - t0 > a.watch and (now - last > 1.0 or a.watch):
            break   # (--watch: that long, a screen that never rests too)
    if pressed:
        press(a.press)
        time.sleep(0.5)
    sk.sendto(B.frame(M.MR_REQ, b"\x00"), dst)
    if rtts:
        r = sorted(rtts)
        print(f"round trips: {len(r)}, median {r[len(r) // 2]:.0f} ms, worst {r[-1]:.0f} ms; peak {peak:.1f} KB/s;"
              f" remote presses sent again: {resends}")
    scr.png(a.png, a.scale)
    print(f"{a.png}: {scr.frames} frames ({scr.bad} bad), {st.bytes} bytes in {st.dgrams} datagrams, "
          f"{last - t0:.1f} s")
    return 0


if __name__ == "__main__":
    sys.exit(main())

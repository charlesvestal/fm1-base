#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR MPL-2.0
"""Find where Bluetooth audio drops out: bt_stats.py SECONDS [LOG], on a build made with FM1B_BT_STATS=1.

Reads the counters four times a second and writes each stage's worst time since the last read, in ms:
  feed  between two blocks of audio handed to the encoder (the render)
  wait  a packet in the queue before the radio took it (the buffer, the air, or the device refusing)
  load  between two packets given to the radio (8.7 when all is well)
  ans   between two good answers from the device
  poll  between two passes of the main loop
With fm1.toml's bt_audio_buffer: its packets, the most blocks owed at once, how long it ran dry (ms), its refills, and the longest
packet the device takes (slots: 5, 3 or 1).
A line is marked <<< when a stage took longer than LIMIT. Every 30 s: the answers on each channel."""
import datetime
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fm1_remote as fr  # noqa: E402

LA = [0x7D, 0x4C, 0x41, 0x10]
LIMIT = {"feed": 20, "wait": 200, "load": 50, "ans": 50}


def main():
    dur = float(sys.argv[1]) if len(sys.argv) > 1 else 60
    out = open(sys.argv[2], "w") if len(sys.argv) > 2 else None
    d = fr.FM1()

    def say(t, always=True):
        line = f"{datetime.datetime.now().strftime('%H:%M:%S.%f')[:-4]} {t}"
        if always:
            print(line, flush=True)
        if out:
            print(line, file=out, flush=True)

    t0 = time.time()
    ask = chan = 0.0
    base, prev, w, row, hexes = {}, {}, [], {}, []
    worst = dict.fromkeys(("feed", "wait", "load", "ans", "poll", "deep"), 0)
    marks = reads = 0
    pace = []
    while time.time() - t0 < dur:
        now = time.time()
        if now - ask >= 0.25:
            ask = now
            d.sysex([0x7D, 0x4C, 0x41, 11])
        if now - chan >= 30:
            chan = now
            d.sysex([0x7D, 0x4C, 0x41, 12])
        for m in d.inp.iter_pending():
            if m.type != "sysex" or list(m.data[:4]) != LA:
                continue
            t = bytes(x for x in m.data[4:] if 31 < x < 127).decode()
            p = t.split()
            if p and p[0] == "P" and len(p) in (5, 6):
                pace = [int(x) for x in p[1:]]
                continue
            if p and p[0] in "WABC" and len(p) > 4:
                v = [int(x) for x in p[1:]]
                if p[0] == "W":
                    w = v
                elif p[0] == "A":
                    row.update(zip(("sent", "drop", "good", "nobuf"), v))
                elif p[0] == "B":
                    row.update(zip(("repeat", "header", "other", "ring"), v))
                else:
                    row.update(zip(("used", "switch", "lmp", "op", "busy", "inline", "rssi", "caught"), v))
                    if not w:
                        continue
                    base = base or dict(row)
                    dl = {k: row[k] - prev.get(k, row[k]) for k in row}
                    prev = dict(row)
                    st = dict(zip(("feed", "wait", "load", "ans", "poll", "deep"), w))
                    reads += 1
                    if reads > 1:                  # (the first read: the worst since the build started)
                        worst = {k: max(worst[k], st[k]) for k in st}
                    bad = reads > 1 and any(st[k] > n for k, n in LIMIT.items()) or dl["drop"] or dl["ring"] or \
                        (reads > 1 and pace and pace[0] and pace[2] > 4)
                    marks += bool(bad)
                    say(" ".join(f"{k} {n}" for k, n in st.items()) + " | " +
                        " ".join(f"{k} +{dl[k]}" for k in ("sent", "drop", "good", "repeat", "header", "other", "ring",
                                                            "lmp", "inline", "caught") if k in dl) +
                        f" | channels {row['used']} switches {row['switch']} op {row['op']} rssi {row['rssi']}" +
                        (f" | buffer {pace[0]} owed {pace[1]} dry {pace[2]} refills {pace[3]}" +
                         (f" slots {pace[4]}" if len(pace) > 4 else "") if pace else "") +
                        (" <<<" if bad else ""), always=bool(bad))
            elif len(t) == 40 and all(c in "0123456789ABCDEF" for c in t):
                hexes.append(t)
                if len(hexes) == 4:
                    n = [int("".join(hexes)[2 * i:2 * i + 2], 16) for i in range(80)]
                    hexes = []
                    say("answers a channel, the last 30 s: " + " ".join(map(str, n[:79])))
        time.sleep(0.004)
    tot = {k: row.get(k, 0) - base.get(k, 0) for k in row}
    say(f"{reads} reads, {marks} marked; worst, ms: {worst}")
    say("in all: " + " ".join(f"{k} {tot[k]}" for k in tot if k not in ("used", "op", "rssi")))


if __name__ == "__main__":
    main()

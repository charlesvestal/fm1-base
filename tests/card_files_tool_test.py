#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (C) 2026 Charles Vestal
"""tools/fm1_files.py against the simulator's device/files.c (examples/sd built with FM1B_CARD_FILES=1, --serve, on a
card image): folders made, a file written and read back, written again over itself, a folder listed through its pages,
sync (only what is missing or changed), a request answered lost (sent again: written once), a rename sent twice
(the file kept), a file and a folder deleted.
    python3 tests/card_files_tool_test.py SIM CARD.img"""
import os
import subprocess
import time
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import fm1_files as F  # noqa: E402


class ServeLink:
    """the simulator as an FM-1 over USB: a frame in, its answer read back (--serve's sx lines)"""

    def __init__(self, sim, img):
        env = dict(os.environ, FM1B_SD_IMAGE=img)
        self.p = subprocess.Popen([sim, "--serve"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, env=env)
        self.lost, self.got, self.drop = False, [], 0
        self.cmd("run 600")
        while not self.p.stdout.readline().startswith("ok "):   # (the card started)
            pass

    def cmd(self, line):
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()

    def send(self, pkt):
        self.cmd("sx " + pkt.hex().upper())
        self.cmd("run 1")
        while True:
            line = self.p.stdout.readline()
            if not line:
                self.lost = True
                return True
            if line.startswith("sx "):
                if self.drop:                     # (an answer lost on the way)
                    self.drop -= 1
                else:
                    self.got.append(bytes.fromhex(line[3:].strip()))
            elif line.startswith("ok "):
                return True

    def read(self, timeout):
        return self.got.pop(0) if self.got else None

    def close(self):
        self.cmd("quit")
        self.p.wait(timeout=10)


def main(sim, img):
    link = ServeLink(sim, img)
    card = F.Card(link, timeout=0.2)
    fails = 0

    def check(ok, what):
        nonlocal fails
        print(("  ok " if ok else "FAIL ") + what)
        fails += not ok

    card.probe()
    check(True, "probe: the simulator answers")

    class Quiet:                                  # a firmware without card files: never an answer
        lost = False
        def send(self, pkt): pass
        def read(self, timeout): return None
    t0 = time.monotonic()
    try:
        F.Card(Quiet(), timeout=0.5).probe()
        check(False, "probe: a firmware that never answers is an error")
    except F.FilesError:
        check(time.monotonic() - t0 < 2.0, f"probe: a firmware that never answers, an error in {time.monotonic() - t0:.1f} s (not STAT_WAIT's)")
    card.mkdir("/FM1/TOOL/A")
    data = bytes((i * 7 + 3) & 0xFF for i in range(5000))
    card.write("/FM1/TOOL/A/one.bin", data)
    check(card.read("/FM1/TOOL/A/one.bin") == data, "a 5000-byte file written and read back")
    card.write("/FM1/TOOL/A/one.bin", data[:777])
    check(card.read("/FM1/TOOL/A/one.bin") == data[:777], "written again over itself, shorter")
    check([e[0] for e in card.ls("/FM1/TOOL/A")] == ["one.bin"], "no .part left")
    files = [(f"file_with_a_long_name_{i:02}.bin", bytes([i]) * (100 + i)) for i in range(20)]
    check(len(card.sync(files, "/FM1/TOOL/B")) == 20, "sync: 20 files written")
    files[3] = (files[3][0], b"changed")
    check(card.sync(files, "/FM1/TOOL/B") == [files[3][0]], "sync again: only the changed one")
    check(sorted(e[0] for e in card.ls("/FM1/TOOL/B")) == sorted(n for n, _ in files), "20 entries over several pages")
    check(card.stat("/FM1/TOOL/B/" + files[3][0])[1] == 7, "stat: its size")
    link.drop = 1                                 # (the next answer lost: the write sent again)
    card.write("/FM1/TOOL/A/two.bin", data[:1200])
    check(card.read("/FM1/TOOL/A/two.bin") == data[:1200], "an answer lost: written once")
    card.write("/FM1/TOOL/A/three.bin.part", data[:900])     # (a rename sent again, the first one's answer late:
    ren = F.z("/FM1/TOOL/A/three.bin.part") + F.z("/FM1/TOOL/A/three.bin")   # the file it made stays)
    check(card.ask(F.RENAME, ren)[0] == F.OK and card.ask(F.RENAME, ren)[0] == F.OK
          and card.read("/FM1/TOOL/A/three.bin") == data[:900], "a rename sent twice: the file kept")
    card.delete("/FM1/TOOL/A/three.bin")
    check(card.ask(F.RENAME, ren)[0] == F.E_NONE, "a rename of a missing file, nothing there: E_NONE")
    check(card.stat("/FM1/TOOL/A/none.bin") is None, "stat of a missing file: None")
    try:
        card.read("/FM1/TOOL/A/none.bin")
        check(False, "reading a missing file fails")
    except F.FilesError as e:
        check(e.status == F.E_NONE, "reading a missing file fails")
    card.delete("/FM1/TOOL/A/one.bin")
    card.delete("/FM1/TOOL/A/two.bin")
    card.delete("/FM1/TOOL/A")
    check(all(e[0] != "A" for e in card.ls("/FM1/TOOL")), "a file and its folder deleted")
    link.close()
    print("card files tool: " + ("ok" if not fails else f"{fails} failed"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:3]))

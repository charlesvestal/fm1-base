#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (C) 2026 Henri David
"""The companion services (device/companion.c, docs/COMPANION.md) in the host simulator, through tools/fm1_companion.py:
tests/companion_app built --host, driven over --serve as an FM-1 over USB. Checked: the capability query's answer (the
services, the identity, the app's name, version and tags), the app's own SysEx still the app's, a frame in the update's
framing with another cmd or a damaged one unanswered; then the same query in a script ("sysex", "expect_sysex": the
path the simulator's scripts and the browser take).
    python3 tests/companion_test.py [OUTDIR]"""
import io
import random
import struct
import subprocess
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
C = __import__("fm1_companion")
INST = C.INST

APP = ROOT / "tests" / "companion_app"
HOST = APP / "build" / "host" / "cptest_host"
HOOKS_APP = ROOT / "tests" / "companion_hooks_app"   # (the same app with the parameters' optional hooks)
HOOKS_HOST = HOOKS_APP / "build" / "host" / "cphooks_host"
NOCOUNT_APP = ROOT / "tests" / "companion_nocount_app"   # (and with the epoch alone: no count, no find)
NOCOUNT_HOST = NOCOUNT_APP / "build" / "host" / "cpnocount_host"
fails = 0


def check(what, ok, got=""):
    global fails
    print(f"  {'ok  ' if ok else 'FAIL'} {what}" + (f": {got}" if not ok and got != "" else ""))
    fails += not ok


def serve(out, host=HOST):
    link = C.ServeLink([str(host), "--serve", str(out)])
    link.run(300)
    return link, C.Client(link, tries=1)


def test_hello(out):
    link, c = serve(out)
    h = c.hello()
    check("protocol version 3", h["version"] == 3, h["version"])
    check("the commands' versions", h["commands"] == {0x61: 1, 0x62: 1}, h["commands"])
    check("the backup format", h["backup"] == {"magic": "CPTB", "version": 2, "ext": "cpb"}, h["backup"])
    check("identity FM-1_1400", h["identity"] == "FM-1_1400", h["identity"])
    check("name and version", (h["name"], h["app_version"]) == ("CPTEST", "1.2"), (h["name"], h["app_version"]))
    check("the app's tags", h["extras"] == {"editor": "cptest/1", "site": "https://example.invalid/cptest"},
          h["extras"])
    want = {"capability query", "files", "parameters", "screen reader", "backup", "the app's own SysEx", "USB audio in",
            "USB audio out"}
    check("services", set(h["services"]) == want, h["services"])
    old = c.request(0x60)                         # a version 1 reader: the same fields up to the extras, the end unread
    (ident, name, ver, extras), tail = C.cstrings(old[13:], 4)
    check("a version 1 reader's fields", (ident, name, ver) == (h["identity"], "CPTEST", "1.2") and extras.startswith("editor="), (ident, name, ver, extras))
    check("the backup format, then the commands' versions", tail == b"CPTB" + bytes([2, 0]) + b"cpb\0" +
          bytes([2, 0x61, 1, 0x62, 1]), tail)
    check("chunks", (h["read_max"], h["write_max"]) == (256, 512), (h["read_max"], h["write_max"]))
    # the app's own SysEx: the app's, not the companion's (no answer)
    link.send(bytes([0xF0, 0x7D, 0x43, 0x50, 0x01, 0xF7]))
    link.run(5)
    check("the app's frame reached the app", link.cmd("expect own 1")[-1].startswith("  ok"))
    check("and nothing came back", not link.q, link.q)
    # another cmd in the update's framing, and a damaged hello: no answer
    link.send(INST.frame(0x6F))
    bad = bytearray(INST.frame(0x60, b"\x01"))
    bad[-2] ^= 1
    link.send(bytes(bad))
    link.run(20)
    check("cmd 0x6F and a damaged frame unanswered", not link.q, link.q)
    link.send(INST.frame(0x63, b"\x00"))
    link.run(20)
    check("cmd 0x63 (the companion's range, not a service yet): unanswered, not the app's",
          not link.q and link.cmd("expect own 1")[-1].startswith("  ok"), link.q)
    link.close()


def raw_op(c, op, i, body=b""):
    return c.file_op(op, i, body)


def test_files(out):
    link, c = serve(out)
    h = c.hello()
    check("files in the services, 4 of them", "files" in h["services"] and h["files"] == 4, (h["services"], h["files"]))
    fs = c.files()
    check("the list", [(f["name"], f["kind"], f["size"], f["room"], f["flags"]) for f in fs] ==
          [("data.bin", "bank", 0, 2048, 7), ("notes.txt", "text", 0, 4064, 15), ("sample.raw", "sample", 0, 65504, 7),
           ("info", "settings", 300, 300, 1)],
          fs)
    st, b = raw_op(c, C.OP_LIST, 4)
    check("past the last: no such file, the count", st == C.ST_NONE and b[:2] == b"\x04\x00", (st, b))
    info = c.read(3)
    check("a file the app makes, read whole and checked", info == bytes((k * 7 + 3) & 255 for k in range(300)))
    st, b = raw_op(c, C.OP_READ, 3, struct.pack("<IH", 290, 256))
    check("a read at the end: the rest only", st == 0 and b[4:] == info[290:], (st, len(b)))
    st, _ = raw_op(c, C.OP_READ, 3, struct.pack("<IH", 301, 4))
    check("a read past the end: out of range", st == 4, st)
    st, _ = raw_op(c, C.OP_BEGIN, 3, struct.pack("<II", 4, 0))
    check("writing a read-only file: not allowed", st == 3, st)
    st, _ = raw_op(c, C.OP_DELETE, 3)
    check("deleting it: not allowed", st == 3, st)
    st, _ = raw_op(c, C.OP_BEGIN, 1, struct.pack("<II", 5000, 0))
    check("more than its room: out of range", st == 4, st)
    # a write, another (the other copy), a delete
    c.write(1, b"first notes\n" * 8)
    check("notes.txt written, read back", c.read(1) == b"first notes\n" * 8)
    c.write(1, b"second")
    check("written again (the other copy), read back", c.read(1) == b"second" and c.files()[1]["size"] == 6)
    c.delete(1)
    check("deleted: empty", c.files()[1]["size"] == 0 and c.read(1) == b"")
    # a sample, cut short after 10 KB and resumed by another client (the cable out and in, the FM-1 on)
    sample = bytes(random.Random(7).randrange(256) for _ in range(40000))
    c.write(2, sample, stop_after=10000)
    check("cut short: nothing current yet", c.files()[2]["size"] == 0)
    resumed = C.Client(link, tries=1).write(2, sample)
    check("resumed where it stopped", 10000 <= resumed < 40000, resumed)
    check("the sample read back whole", c.read(2) == sample)
    # a write abandoned by another begin: the old file stays
    other = bytes(reversed(sample))
    c.write(2, other, stop_after=20000)
    c.write(1, b"notes meanwhile")
    check("abandoned: the old sample current still", c.read(2) == sample)
    # a CRC-32 that does not match: refused at commit, the old one stays
    st, _ = raw_op(c, C.OP_BEGIN, 1, struct.pack("<II", 4, 0x12345678))
    st2, b = raw_op(c, C.OP_DATA, 1, struct.pack("<I", 0) + b"abcd")
    st3, _ = raw_op(c, C.OP_COMMIT, 1)
    check("a wrong CRC-32: refused at commit", (st, st2, st3) == (0, 0, 5), (st, st2, st3))
    check("and the old notes current", c.read(1) == b"notes meanwhile")
    # out of order, and a frame again
    raw_op(c, C.OP_BEGIN, 1, struct.pack("<II", 8, zlib.crc32(b"abcdefgh")))
    st, b = raw_op(c, C.OP_DATA, 1, struct.pack("<I", 4) + b"efgh")
    check("data past next: out of order, with next", st == 7 and b[:4] == b"\0\0\0\0", (st, b))
    raw_op(c, C.OP_DATA, 1, struct.pack("<I", 0) + b"abcd")
    st, b = raw_op(c, C.OP_DATA, 1, struct.pack("<I", 0) + b"abcd")
    check("the same frame again: answered, not written twice", st == 0 and b[:4] == b"\x04\0\0\0", (st, b))
    raw_op(c, C.OP_DATA, 1, struct.pack("<I", 2) + b"cdefgh")
    st, _ = raw_op(c, C.OP_COMMIT, 1)
    check("overlapping the end of what came: the rest taken", st == 0 and c.read(1) == b"abcdefgh", st)
    # busy: the app plays
    link.send(bytes([0xF0, 0x7D, 0x43, 0x50, 0x02, 0xF7]))
    link.run(5)
    try:
        c.write(2, b"x" * 100)
        busy = None
    except C.CompanionError as e:
        busy = e.code
    check("playing: a sample refused (busy)", busy == "busy", busy)
    try:
        c.delete(2)
        busy = None
    except C.CompanionError as e:
        busy = e.code
    check("playing: its delete refused", busy == "busy", busy)
    c.write(1, b"while playing")
    check("playing: notes.txt (written while playing too) taken", c.read(1) == b"while playing")
    check("playing: reads go on", c.read(2) == sample)
    st, _ = c.file_op(C.OP_READ, 3, struct.pack("<IH", 0, 16))   # (info: app_file_read's 1 while it plays)
    check("playing: a read the app fails with 1, no APP_FILE_READ_BUSY: the flash refused, as ever", st == 6, st)
    link.send(bytes([0xF0, 0x7D, 0x43, 0x50, 0x03, 0xF7]))
    link.run(5)
    c.write(2, b"stopped")
    check("stopped: the sample taken", c.read(2) == b"stopped")
    check("commits counted by the app", link.cmd("expect commits 7")[-1].startswith("  ok"))
    link.close()


def test_store_files(out):
    """a store object as a file (APP_FILE_OBJS: data.bin, OBJ_DATA): written whole and checked, read back, the app told
    (app_file_changed), refused while it plays, too big, with a wrong CRC-32; emptied by a delete"""
    link, c = serve(out)
    data = bytes(random.Random(3).randrange(256) for _ in range(1500))
    c.write(0, data)
    check("data.bin written: the store's object, read back", c.read(0) == data and c.files()[0]["size"] == 1500)
    check("its sum: the FM-1's CRC-32 of it", c.sum(0) == (1500, zlib.crc32(data)), c.sum(0))
    check("the app told once", link.cmd("expect changed 1")[-1].startswith("  ok"))
    st, _ = raw_op(c, C.OP_BEGIN, 0, struct.pack("<II", 2049, 0))
    check("more than APP_FILE_OBJ_MAX: out of range", st == 4, st)
    st, _ = raw_op(c, C.OP_BEGIN, 0, struct.pack("<II", 4, 0x12345678))
    raw_op(c, C.OP_DATA, 0, struct.pack("<I", 0) + b"abcd")
    st3, _ = raw_op(c, C.OP_COMMIT, 0)
    check("a wrong CRC-32: refused, the object as it was", st == 0 and st3 == 5 and c.read(0) == data, (st, st3))
    link.send(bytes([0xF0, 0x7D, 0x43, 0x50, 0x02, 0xF7]))
    link.run(5)
    try:
        c.write(0, b"while playing")
        busy = None
    except C.CompanionError as e:
        busy = e.code
    check("playing: refused (busy)", busy == "busy" and c.read(0) == data, busy)
    link.send(bytes([0xF0, 0x7D, 0x43, 0x50, 0x03, 0xF7]))
    link.run(5)
    c.write(0, b"short")
    check("stopped: a shorter one replaces it whole", c.read(0) == b"short")
    c.delete(0)
    check("deleted: empty, the app told", c.files()[0]["size"] == 0 and c.read(0) == b"" and
          link.cmd("expect changed 3")[-1].startswith("  ok"))
    check("the app's own files after it, as they were", c.files()[1]["name"] == "notes.txt")
    link.close()


def test_file_read_busy(out):
    """APP_FILE_READ_BUSY (tests/companion_busy_app): the info file's app_file_read answers 1 while the app plays, and
    a read or a sum of it answers busy, as a write does; stopped, it reads again"""
    app = ROOT / "tests" / "companion_busy_app"
    r = subprocess.run([sys.executable, str(ROOT / "tools" / "build.py"), str(app), "--host"], capture_output=True,
                       text=True)
    if r.returncode:
        check("tests/companion_busy_app builds", False, r.stdout[-2000:] + r.stderr[-2000:])
        return
    link, c = serve(out, app / "build" / "host" / "cpbusy_host")
    link.send(bytes([0xF0, 0x7D, 0x43, 0x50, 0x02, 0xF7]))   # (it plays)
    link.run(5)
    for what, op, body in (("read", C.OP_READ, struct.pack("<IH", 0, 16)), ("sum", C.OP_SUM, b"")):
        st, _ = c.file_op(op, 3, body)
        check(f"playing, the app says not now (1): its {what} busy", st == C.ST_BUSY, st)
    link.send(bytes([0xF0, 0x7D, 0x43, 0x50, 0x03, 0xF7]))   # (it stops)
    link.run(5)
    check("stopped: read whole again", c.read(3) == bytes((k * 7 + 3) & 255 for k in range(300)))
    link.close()


def test_tool(out):
    """the command line: ls, put, get, rm on a simulator"""
    serve_cmd = f"{HOST} --serve {out}"
    src, back = out / "notes-in.txt", out / "notes-back.txt"
    src.write_bytes(b"from the tool\n" * 50)
    def t(*a):
        return C.main([*a, "--serve-cmd", serve_cmd], out=io.StringIO())
    check("put", t("put", str(src), "notes.txt") == 0)
    check("get of a file not written in this run: none there (a new simulator each run)",
          t("get", "notes.txt", str(back)) == 0 and back.read_bytes() == b"")
    check("rm of a read-only file: refused", t("rm", "info") == 1)
    check("get of no such file", t("get", "nothing") == 6)


def app_tempo(link, v):
    """the app's own change (its panel would make it): TEMPO = v (cmd 4, v - 40)"""
    link.send(bytes([0xF0, 0x7D, 0x43, 0x50, 0x04, v - 40, 0xF7]))


def test_params(out):
    link, c = serve(out)
    h = c.hello()
    check("parameters in the services, 6 of them", "parameters" in h["services"] and h["params"] == 6,
          (h["services"], h["params"]))
    check("the groups", c.groups() == ["GLOBAL", "SOUND", "INFO"], c.groups())
    ps = c.params()
    check("the descriptions", [(p["id"], p["name"], p["type"], p["group"], p["min"], p["max"], p["default"], p["unit"])
                               for p in ps] ==
          [(10, "TEMPO", "number", "GLOBAL", 40, 240, 120, "BPM"), (11, "SWING", "number", "GLOBAL", 0, 100, 0, "%"),
           (20, "WAVE", "enum", "SOUND", 0, 3, 0, ""), (21, "CUTOFF", "number", "SOUND", 0, 127, 100, ""),
           (30, "LOAD", "number", "INFO", 0, 100, 0, "%"), (40, "MODE", "enum", "SOUND", -20, 19, 0, "")], ps)
    check("an enum's labels", ps[2]["labels"] == ["SAW", "SQR", "TRI", "SIN"], ps[2]["labels"])
    check("40 labels, asked for in parts", ps[5]["labels"] == [f"MODE {k:02}" for k in range(40)], ps[5]["labels"])
    check("read only flagged", ps[4]["flags"] == 1 and all(p["flags"] == 0 for p in ps if p["id"] != 30))
    st, b = c.param_op(C.PQ_LABELS, struct.pack("<HH", 5, 0))
    check("a labels answer holds 200 bytes of names at most", st == 0 and 0 < b[4] < 40 and len(b) - 5 <= 200,
          (st, b[4], len(b)))
    check("get", c.get([10, 11, 20, 21, 30, 40]) == {10: 120, 11: 0, 20: 0, 21: 100, 30: 37, 40: 0})
    st, b = c.param_op(C.PQ_GET, struct.pack("<HH", 10, 99))
    check("get with an id the app has not: the others, status 2", st == 2 and b[0] == 1, (st, b))
    check("set", c.set(11, 33) == 33 and c.get([11]) == {11: 33})
    check("set above max: clamped", c.set(10, 999) == 240)
    check("set below min: clamped", c.set(40, -100) == -20)
    check("set as the app takes it (CUTOFF even)", c.set(21, 77) == 76)
    for pid, code in ((30, "failed"), (99, "nofile")):
        try:
            c.set(pid, 1)
            got = None
        except C.CompanionError as e:
            got = e.code
        check(f"set {pid}: refused", got == code, got)
    # watching: the app's own changes come, the computer's own sets do not come back
    check("watch on", c.watch(True))
    app_tempo(link, 100)
    link.run(120)
    notes = c.poll()
    check("the app changed TEMPO: told", (10, 100) in notes, notes)
    c.set(11, 5)
    link.run(120)
    check("the computer's own set: not sent back", c.poll() == [], c.notes)
    app_tempo(link, 101)
    st, _ = c.file_op(C.OP_LIST, 0)                   # (a change arriving while another answer is awaited: kept)
    link.run(120)
    check("a change while waiting for another answer: kept", (10, 101) in c.poll())
    for v in range(60, 80):                           # (more changes than a frame: all of them, in order)
        app_tempo(link, v)
        link.run(2)
    link.run(200)
    notes = c.poll()
    check("many changes: the last value reaches the computer", notes and notes[-1] == (10, 79), notes[-3:])
    check("watch off", not c.watch(False))
    app_tempo(link, 90)
    link.run(120)
    check("off: nothing comes", c.poll() == [])
    c.watch(True)
    link.run(10500)                                    # (no request for 10.5 s: the watch lapses)
    app_tempo(link, 91)
    link.run(120)
    check("10 s without a request: the watch lapsed", c.poll() == [])
    link.close()


def app_cmd(link, *b):
    """the app's own SysEx cmd b[0] with its bytes (tests/companion_hooks_app: 5 v WAVE, 6 i v parameter i)"""
    link.send(bytes([0xF0, 0x7D, 0x43, 0x50, *b, 0xF7]))


def test_param_epoch(out):
    """APP_PARAM_EPOCH (tests/companion_hooks_app): WAVE picks an engine, which gives the parameters from CUTOFF on
    other values (a new epoch). Watched, what changed the table comes as any change and none of the new table's values
    does; a set from the computer that changed it sends nothing back; and the watch goes on after it"""
    link, c = serve(out, HOOKS_HOST)
    ps = c.params()
    check("hooks app: 40 parameters, X06 .. X39 after the six", [p["id"] for p in ps][5:] == [40, *range(106, 140)],
          [p["id"] for p in ps])
    check("watch on", c.watch(True))
    app_cmd(link, 5, 2)                               # (WAVE 2 from the panel: another engine)
    link.run(200)
    notes = c.poll()
    check("WAVE from the panel: told, and none of the new engine's values", notes == [(20, 2)], notes)
    check("the new engine's values, as get gives them", c.get([21, 106, 139]) == {21: 70, 106: 46, 139: 59})
    check("set WAVE from the computer: another engine", c.set(20, 1) == 1 and c.get([21]) == {21: 60})
    link.run(200)
    notes = c.poll()
    check("the computer's own set: nothing comes back, none of the new engine's either", notes == [], notes)
    app_cmd(link, 6, 39, 5)                           # (X39 from the panel: the table's last)
    app_cmd(link, 6, 3, 90)                           # (CUTOFF, the epoch's first)
    link.run(200)
    notes = c.poll()
    check("after a new epoch the watch goes on: the panel's changes come", sorted(notes) == [(21, 90), (139, 5)],
          notes)
    link.close()


def param_calls(link, c, ask):
    """ask(c), -> what it answered and the line the simulator gives for app_param's calls meanwhile (the test app's
    count, from SysEx cmd 7: expect param_calls)"""
    app_cmd(link, 7)
    link.run(5)
    got = ask(c)
    return got, link.cmd("expect param_calls 0")[-1]


def test_param_find(out):
    """APP_PARAM_COUNT and APP_PARAM_FIND (tests/companion_hooks_app): info, get and set answer as without them, and
    a get or the count asks app_param nothing; without them (tests/companion_app) a get walks the table"""
    link, c = serve(out)
    got, calls = param_calls(link, c, lambda c: c.get([40, 10]))
    check("without the hooks: a get walks the table (app_param asked)", got == {40: 0, 10: 120} and
          calls.startswith("FAIL"), calls)
    link.close()
    link, c = serve(out, HOOKS_HOST)
    h, calls = param_calls(link, c, lambda c: c.hello())
    check("the count (app_param_count): 40, app_param asked nothing", h["params"] == 40 and calls.startswith("  ok"),
          (h["params"], calls))
    ps = c.params()
    check("info: the descriptions as without the hooks", [(p["index"], p["id"], p["name"]) for p in ps][4:7] ==
          [(4, 30, "LOAD"), (5, 40, "MODE"), (6, 106, "X06")] and ps[2]["labels"] == ["SAW", "SQR", "TRI", "SIN"],
          ps[4:7])
    ids = [10, 11, 20, 21, 30, 40, *range(106, 132)]
    got, calls = param_calls(link, c, lambda c: c.get(ids))
    check("a get of 32 ids (app_param_find): all of them, app_param asked nothing",
          len(got) == 32 and got[10] == 120 and got[21] == 100 and calls.startswith("  ok"), (len(got), calls))
    st, b = c.param_op(C.PQ_GET, struct.pack("<HHH", 10, 99, 107))
    check("get with an id the app has not: the others, status 2", st == 2 and b[0] == 2, (st, b))
    check("set as without the hooks: clamped, taken the app's way", c.set(10, 999) == 240 and c.set(21, 77) == 76)
    try:
        c.set(99, 1)
        got = None
    except C.CompanionError as e:
        got = e.code
    check("set of an id the app has not: refused", got == "nofile", got)
    link.close()


def test_watch_slices(out):
    """the watch on a table longer than a pass's 32 (40 parameters). With the count (tests/companion_hooks_app) a look
    with nothing changed asks app_param nothing (the values first); without it (tests/companion_nocount_app) each
    parameter is described once a look, as before slices, the table never walked again a pass. More changes than a pass
    and a frame all come, once each, either way"""
    for host, what in ((HOOKS_HOST, "with the count"), (NOCOUNT_HOST, "without the count")):
        link, c = serve(out, host)
        check(f"{what}: watch on", c.watch(True))
        link.run(100)
        if host == HOOKS_HOST:
            _, calls = param_calls(link, c, lambda c: link.run(500))
            check(f"{what}: watched, nothing changed, ten looks ask app_param nothing", calls.startswith("  ok"),
                  calls)
        else:                                         # (41 a look: 40 and the end; walking the table each pass, 82)
            app_cmd(link, 7)
            link.run(500)
            calls = link.cmd("expect param_calls <500")[-1]
            check(f"{what}: watched, nothing changed, ten looks: 41 app_param a look at most", calls.startswith("  ok"),
                  calls)
        for k in range(6, 40):                        # (34 changes from the panel: past 32 and past 16)
            app_cmd(link, 6, k, 100 + k % 20)
        link.run(300)
        notes = c.poll()
        check(f"{what}: 34 changes, all of them, once each",
              sorted(notes) == [(100 + k, 100 + k % 20) for k in range(6, 40)], notes)
        link.close()


def test_watch_script(out):
    """a watch as the device's ring sees it (a script: "usb stall", "usb unplug" / "plug"): changes held once the ring
    is full while the computer does not read, the last value sent once it does (never waiting), a new connection ends
    the watch"""
    w = INST.frame(C.PARAMS, bytes([C.PQ_WATCH, 1]))
    def t(v):
        return "sysex F0 7D 43 50 04 %02X F7" % (v - 40)

    def changed(v):
        return INST.frame(C.PARAMS, bytes([C.PQ_CHANGED, 0, 1]) + struct.pack("<Hi", 10, v)).hex(" ").upper()

    lines = ["wait 300", f"sysex {w.hex(' ').upper()}", "sysex_out",
             t(100), "wait 120", f"expect_sysex {changed(100)}", "sysex_out",
             "usb stall", *[s for v in range(110, 140) for s in (t(v), "wait 60")], "echo --stalled--\n", "sysex_out",
             "echo --held--\n", "usb read", "wait 200", f"expect_sysex {changed(139)}", "sysex_out",
             "usb unplug", "usb plug", t(102), "wait 120", "echo --replugged--\n", "sysex_out"]
    script = out / "watch.txt"
    script.write_text("\n".join(lines) + "\n")
    r = subprocess.run([str(HOST), str(script), str(out)], capture_output=True, text=True)
    stalled = r.stdout.split("--stalled--")[-1].split("--held--")[0].count("sysex<") if "--held--" in r.stdout else -1
    check("changes sent, the last one once the computer read again", r.returncode == 0, r.stdout[-600:])
    check("the computer not reading: the ring full, changes held (never waiting)", 0 < stalled < 30, stalled)
    check("a new USB connection: the watch ended", "sysex<" not in r.stdout.split("--replugged--")[-1],
          r.stdout[-300:])


def test_script(out):
    """the script's "sysex" (hsx_in): the same answer, as expect_sysex sees it"""
    link, c = serve(out)
    c.hello()
    link.drain()
    link.send(INST.frame(C.HELLO))
    link.run(5)
    answer = link.q[0]
    link.close()
    script = out / "hello.txt"
    script.write_text(f"wait 300\nsysex {INST.frame(C.HELLO).hex(' ').upper()}\nexpect_sysex {answer.hex(' ').upper()}\n"
                      "sysex F0 7D 43 50 02 F7\nexpect own 1\n")
    r = subprocess.run([str(HOST), str(script), str(out)], capture_output=True, text=True)
    check("a script's sysex: answered the same", r.returncode == 0, r.stdout[-400:])


def main():
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else APP / "build" / "tests"
    out.mkdir(parents=True, exist_ok=True)
    r = subprocess.run([sys.executable, str(ROOT / "tools" / "build.py"), str(APP), "--host"], capture_output=True,
                       text=True)
    if r.returncode:
        print(r.stdout[-2000:], r.stderr[-2000:])
        return 1
    for app in (HOOKS_APP, NOCOUNT_APP):
        r = subprocess.run([sys.executable, str(ROOT / "tools" / "build.py"), str(app), "--host"], capture_output=True,
                           text=True)
        if r.returncode:
            print(r.stdout[-2000:], r.stderr[-2000:])
            return 1
    test_hello(out)
    test_files(out)
    test_store_files(out)
    test_file_read_busy(out)
    test_tool(out)
    test_params(out)
    test_param_epoch(out)
    test_param_find(out)
    test_watch_slices(out)
    test_watch_script(out)
    test_script(out)
    print("companion: " + ("all ok" if not fails else f"{fails} FAILED"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())

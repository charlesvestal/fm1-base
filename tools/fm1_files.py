#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (C) 2026 Charles Vestal
"""The files on an FM-1's microSD card, over USB-MIDI: any fm1-base firmware built with card_files = true (fm1.toml;
device/files.c).

    python3 tools/fm1_files.py ls [PATH]                 a folder's files and folders (/ by default)
    python3 tools/fm1_files.py get PATH [LOCAL]          a file from the card (LOCAL: its name here by default), at the
                                                         FM-1's full pace (--slow: a request a piece), its speed said
    python3 tools/fm1_files.py put LOCAL PATH            a file to the card (a folder PATH ending in /: the same name)
    python3 tools/fm1_files.py sync LOCALDIR PATH        each file in LOCALDIR to the card's folder PATH, when it is
                                                         missing there or different (size, CRC-32)
    python3 tools/fm1_files.py rm PATH | mkdir PATH      a file (or an empty folder) deleted; folders made
    each with [--port NAME]

A file written goes to NAME.part first, is checked (its size and CRC-32 as the FM-1 reads them from the card) and only
then renamed over NAME: a cable pulled leaves the old file. Copy files while the FM-1 is stopped: its card samples
wait while it reads or writes.

As a library: Card(link) (link: send(frame), read(timeout) -> frame or None, as fm1_install's) with ls, stat, read,
write, delete, rename, mkdir, sync.

Needs mido with python-rtmidi (as tools/fm1_install.py). Exit codes: 0 done, 1 failed, 2 bad arguments, 3 FM-1 not
found, 4 the FM-1 stopped answering, 5 no card in the FM-1, 6 no such file.
"""
import argparse
import os
import struct
import sys
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fm1_install as I  # noqa: E402
import fm1_backup as B  # noqa: E402

LIST, STAT, READ, WRITE, DELETE, RENAME, MKDIR, SREAD, SDATA = range(0x70, 0x79)
STAT_WAIT = 300.0                         # (a stat's CRC: ~1.5 s a MB on the card; a 100 MB file ~150 s)
OK, E_CARD, E_NONE, E_IO, E_BAD, E_OFFSET, E_EXISTS = range(7)
WHY = {E_CARD: "no card in the FM-1", E_NONE: "no such file or folder", E_IO: "the card could not be read or written",
       E_BAD: "the FM-1 did not understand the request (a firmware without card_files?)", E_OFFSET: "out of order",
       E_EXISTS: "it is in the way (a folder not empty, or a name taken)"}
WRITE_MAX = 500                                   # (a write's bytes at most)
BODY_MAX = 540                                    # (a request's body: its SysEx within the FM-1's 648 bytes, usb.c
                                                  # FELUCCA_SX_IN; a longer one is dropped unanswered: fm1files.js)


class FilesError(Exception):
    def __init__(self, status, what):
        super().__init__(what)
        self.status = status


def z(path):
    return path.encode("utf-8") + b"\0"


class Card:
    def __init__(self, link, timeout=5.0):
        self.link, self.timeout = link, timeout

    def ask(self, cmd, body, wait=None):
        """one request -> its answer's body (status first); the request again once when no answer comes. A stat
        reads the whole file for its CRC (~1.5 s a MB): it waits STAT_WAIT and is never sent again, so no second
        stat holds up the requests after it (a rename sent twice behind one deleted the file it had just made).
        wait: how long to wait for the answer instead (probe's)"""
        once = cmd == STAT
        for t in range(1 if once else 2):
            self.link.send(B.frame(cmd, body))
            end = time.monotonic() + (wait if wait is not None else max(self.timeout, STAT_WAIT) if once else self.timeout)
            while time.monotonic() < end:
                pkt = self.link.read(0.05)
                if pkt is None:
                    if getattr(self.link, "lost", False):
                        raise FilesError(-1, "the FM-1 was disconnected")
                    continue
                f = B.parse_frame(pkt)
                if f and f[0] == cmd and f[1]:
                    end = time.monotonic() + (0.3 if t else 0)   # (asked again, so answered again: not the next
                    while time.monotonic() < end:                 # request's)
                        self.link.read(0.05)
                    return bytes(f[1])
        raise FilesError(-1, "the FM-1 does not answer (a firmware without card_files?)")

    def probe(self):
        """the FM-1 answers card requests, a card in or not (the root's stat: no CRC to read, so the usual wait, not
        STAT_WAIT's: a firmware without card files never answers)"""
        self.ask(STAT, z("/"), self.timeout)

    def check(self, a, path):
        if a[0] != OK:
            raise FilesError(a[0], f"{path}: {WHY.get(a[0], f'status {a[0]}')}")
        return a

    def ls(self, path="/"):
        """[(name, is_folder, size, date)]"""
        out, skip = [], 0
        while True:
            a = self.check(self.ask(LIST, struct.pack("<H", skip) + z(path)), path)
            nxt, k = struct.unpack_from("<H", a, 1)[0], 3
            while k + 9 < len(a):
                flags, size, date = struct.unpack_from("<BII", a, k)
                end = a.index(0, k + 9)
                out.append((a[k + 9:end].decode("utf-8", "replace"), bool(flags & 1), size, date))
                k = end + 1
            if nxt == 0xFFFF:
                return out
            skip = nxt

    def stat(self, path):
        """(is_folder, size, date, CRC-32), or None when it is not there"""
        a = self.ask(STAT, z(path))
        if a[0] == E_NONE:
            return None
        self.check(a, path)
        flags, size, date, crc = struct.unpack_from("<BIII", a, 1)
        return bool(flags & 1), size, date, crc

    def read(self, path, progress=None):
        st = self.stat(path)
        if not st or st[0]:
            raise FilesError(E_NONE, f"{path}: not a file on the card")
        got = bytearray()
        while True:
            a = self.check(self.ask(READ, struct.pack("<I", len(got)) + z(path)), path)
            off = struct.unpack_from("<I", a, 1)[0]
            if off != len(got):
                raise FilesError(-1, f"{path}: a piece went missing")
            got += a[5:]
            if progress:
                progress(len(got), st[1])
            if len(a) - 5 < 120:
                break
        if len(got) != st[1] or zlib.crc32(got) != st[3]:
            raise FilesError(-1, f"{path}: it arrived damaged (run this again)")
        return bytes(got)

    def read_fast(self, path, size=None, progress=None):
        """a file at the FM-1's full pace (its streamed read, 0x77: device/files.c), the pieces lost on the way asked
        for again; a firmware without it: read()"""
        if size is None:
            folder, name = path.rsplit("/", 1)
            hit = [e for e in self.ls(folder or "/") if e[0] == name and not e[1]]
            if not hit:
                raise FilesError(E_NONE, f"{path}: not a file on the card")
            size = hit[0][2]
        out, have = bytearray(size), bytearray((size + 511) // 512)
        frm, tries, got = 0, 0, 0
        while frm < size:
            self.link.send(B.frame(SREAD, struct.pack("<II", frm, 0) + z(path)))
            done, last = None, time.monotonic()
            while done is None and time.monotonic() - last < (2.0 if got else self.timeout):
                pkt = self.link.read(0.05)
                if pkt is None:
                    continue
                f = B.parse_frame(pkt)
                if not f:
                    continue
                if f[0] == SDATA and len(f[1]) > 4:
                    at = struct.unpack_from("<I", f[1], 0)[0]
                    d = f[1][4:]
                    if at % 512 or at + len(d) > size:
                        continue
                    out[at:at + len(d)] = d
                    if not have[at // 512]:
                        have[at // 512] = 1
                        got += len(d)
                        if progress:
                            progress(got, size)
                    last = time.monotonic()
                elif f[0] == SREAD:
                    done = bytes(f[1])
            if done is None and not got:
                return self.read(path, progress)  # (an older firmware: never answers 0x77)
            if done is not None:
                self.check(done, path)
            nxt = have.find(0)
            if nxt < 0:
                break
            tries = tries + 1 if nxt * 512 == frm else 0
            if tries > 3:
                raise FilesError(-1, f"{path}: a piece went missing")
            frm = nxt * 512
        return bytes(out)

    def write(self, path, data, progress=None):
        """data as the card's file path: as path.part, checked, renamed"""
        part = path + ".part"
        p = part.encode("utf-8")
        if len(p) > 250:
            raise FilesError(E_BAD, f"{path}: the name is too long")
        off = 0
        while True:
            chunk = data[off:off + min(WRITE_MAX, BODY_MAX - 5 - len(p))]   # (a long path: shorter pieces)
            a = self.ask(WRITE, struct.pack("<IB", off, len(p)) + p + chunk)
            if a[0] == E_OFFSET and len(a) >= 5 and struct.unpack_from("<I", a, 1)[0] == off + len(chunk):
                pass                              # (the answer was lost and the request sent again: it was written)
            else:
                self.check(a, path)
            off += len(chunk)
            if progress:
                progress(off, len(data))
            if off >= len(data):
                break
        st = self.stat(part)
        if not st or st[1] != len(data) or st[3] != zlib.crc32(data):
            raise FilesError(-1, f"{path}: the copy on the card is not what was sent (run this again)")
        self.rename(part, path)

    def delete(self, path):
        self.check(self.ask(DELETE, z(path)), path)

    def rename(self, src, dst):
        self.check(self.ask(RENAME, z(src) + z(dst)), dst)

    def mkdir(self, path):
        self.check(self.ask(MKDIR, z(path)), path)

    def sync(self, files, folder, out=None):
        """files [(name, bytes)] into the card's folder when missing or different: the names written"""
        self.mkdir(folder)
        done = []
        for name, data in files:
            path = folder.rstrip("/") + "/" + name
            st = self.stat(path)
            if st and not st[0] and st[1] == len(data) and st[3] == zlib.crc32(data):
                continue
            if out:
                print(f"writing {path}", file=out, flush=True)
            self.write(path, data)
            done.append(name)
        return done


def connect(backend, port):
    up = I.Updater(backend, port)
    dev = up.find(only_port=bool(port))
    if not dev:
        raise I.not_found(up)
    return dev


def main(argv=None, backend=None, out=sys.stdout):
    ap = argparse.ArgumentParser(description="The files on an FM-1's microSD card, over USB")
    ap.add_argument("cmd", choices=["ls", "get", "put", "sync", "rm", "mkdir"])
    ap.add_argument("args", nargs="*")
    ap.add_argument("--port")
    ap.add_argument("--slow", action="store_true", help="get: a request a piece (firmwares before the streamed read)")
    a = ap.parse_args(argv)
    need = {"ls": (0, 1), "get": (1, 2), "put": (2, 2), "sync": (2, 2), "rm": (1, 1), "mkdir": (1, 1)}[a.cmd]
    if not need[0] <= len(a.args) <= need[1]:
        ap.print_usage(sys.stderr)
        return 2
    try:
        dev = connect(backend or I.MidoBackend(), a.port)
    except I.InstallError as e:
        print(e, file=sys.stderr)
        return 3
    card = Card(dev.link)
    try:
        card.probe()
    except FilesError as e:
        print(e, file=sys.stderr)
        return 3

    def bar(n, total):
        print(f"\r{n} of {total} bytes\033[K", end="", file=out, flush=True)
    try:
        if a.cmd == "ls":
            for name, folder, size, _ in card.ls(a.args[0] if a.args else "/"):
                print(f"{name}/" if folder else f"{name}  {size}", file=out)
        elif a.cmd == "get":
            t0 = time.monotonic()
            data = card.read(a.args[0], bar) if a.slow else card.read_fast(a.args[0], None, bar)
            dt = time.monotonic() - t0
            print(f"\n{len(data)} bytes in {dt:.2f} s: {len(data) / 1024 / max(dt, 1e-6):.0f} KB/s", file=out)
            with open(a.args[1] if len(a.args) > 1 else os.path.basename(a.args[0]), "wb") as f:
                f.write(data)
        elif a.cmd == "put":
            with open(a.args[0], "rb") as f:
                data = f.read()
            dst = a.args[1] + os.path.basename(a.args[0]) if a.args[1].endswith("/") else a.args[1]
            folder = dst.rsplit("/", 1)[0]
            if folder:
                card.mkdir(folder)                # (its folders made first)
            card.write(dst, data, bar)
            print(file=out)
        elif a.cmd == "sync":
            names = sorted(n for n in os.listdir(a.args[0]) if os.path.isfile(os.path.join(a.args[0], n))
                           and not n.startswith("."))
            files = [(n, open(os.path.join(a.args[0], n), "rb").read()) for n in names]
            done = card.sync(files, a.args[1], out)
            print(f"{len(done)} written, {len(files) - len(done)} already there", file=out)
        elif a.cmd == "rm":
            card.delete(a.args[0])
        else:
            card.mkdir(a.args[0])
    except FilesError as e:
        print(f"\n{e}", file=sys.stderr)
        return {E_CARD: 5, E_NONE: 6, -1: 4}.get(e.status, 1)
    finally:
        dev.link.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())

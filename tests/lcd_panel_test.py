#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (C) 2026 Henri David
"""fm1.toml lcd_panel and device/lcd.c's LCD_SEQ as lcd_init walks it (command, count, that many bytes; command 0 a
wait of one byte): with and without FM1B_LCD_PANEL the walk ends exactly at the table's end, every count fits
lcd_small, a wait has one byte; without it the table holds no panel register (the init as before); with it, M-VAVE's
own sequence in its firmware's order (zvenson/dinghy docs/NEWER-FM1-SCREEN.md: SWRESET, DISPOFF, SLPOUT, the panel's
registers once each, MADCTL, COLMOD, SPI2EN, WRDISBV, INVON, NORON), at the values device/lcd.c names (VCOMS 0x18,
GCTRL 0x56, VRHS 0x1F, FRCTRL2 0x0F, both gammas 14 bytes). tools/build.py's opt_flags gives FM1B_LCD_PANEL=1 unless
fm1.toml says lcd_panel = false (on by default since 2026-11-29), and FM1B_LCD_PANEL=0 in the environment wins. The
newer FM-1s' clock (lcd.c LCD_BAUD_NEWER, set by main_fm1.c from the flash's JEDEC id 0xB36014) is the fast one
unless fm1.toml says lcd_slow_newer = true (12 MHz), checked in the source and opt_flags. What the panel shows with them is only seen on an FM-1. Run from the repo root:
  python3 tests/lcd_panel_test.py"""
import importlib
import os
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
build = importlib.import_module("build")
SRC = (ROOT / "device" / "lcd.c").read_text()
PANEL = {0xB2, 0xB7, 0xBB, 0xC0, 0xC2, 0xC3, 0xC4, 0xC6, 0xD0, 0xE0, 0xE1}

failed = 0


def ok(cond, what):
    global failed
    print(("  ok   " if cond else "  FAIL ") + what)
    failed += not cond


def table(panel):
    """-> LCD_SEQ's bytes as the C preprocessor leaves them with FM1B_LCD_PANEL = panel"""
    body = re.search(r"static const uint8_t LCD_SEQ\[\] = \{(.*?)\n\};", SRC, re.S).group(1)
    out, keep, conds = [], [True], []
    for line in body.split("\n"):
        s = line.strip()
        if s.startswith("#if"):
            want = {"#if FM1B_LCD_PANEL": panel, "#if !FM1B_LCD_PANEL": not panel}.get(s)
            if want is None:
                raise SystemExit(f"lcd_panel_test: an #if it does not know in LCD_SEQ: {s}")
            keep.append(keep[-1] and want)
            conds.append(want)
        elif s.startswith("#else"):
            keep[-1] = keep[-2] and not conds[-1]
        elif s.startswith("#endif"):
            conds.pop()
            keep.pop()
        elif keep[-1]:
            out.append(line)
    text = re.sub(r"/\*.*?\*/", " ", "\n".join(out), flags=re.S)
    return [int(t, 0) for t in re.findall(r"0x[0-9A-Fa-f]+|\d+", text)]


def walk(seq):
    """-> the records (command, data) as lcd_init reads them, or None when the walk does not end at the table's end"""
    recs, r = [], 0
    while r < len(seq):
        if r + 1 >= len(seq) or r + 2 + seq[r + 1] > len(seq):
            return None
        recs.append((seq[r], seq[r + 2:r + 2 + seq[r + 1]]))
        r += 2 + seq[r + 1]
    return recs


small = int(re.search(r"static uint8_t lcd_small\[(\d+)\];", SRC).group(1))
for panel in (False, True):
    what = "with lcd_panel" if panel else "without lcd_panel"
    recs = walk(table(panel))
    ok(recs is not None, f"{what}: the walk ends exactly at the table's end")
    recs = recs or []
    ok(all(len(d) <= small for _, d in recs), f"{what}: every count fits lcd_small ({small} B)")
    ok(all(len(d) == 1 for c, d in recs if c == 0), f"{what}: every wait has its one byte")
    cmds = [c for c, _ in recs]
    if not panel:
        off = cmds
        ok(not PANEL & set(cmds), f"{what}: no panel register (the init as before)")
    else:
        regs = dict(recs)
        mvave = [0x01, 0, 0x28, 0, 0x11, 0, 0xB2, 0xB7, 0xBB, 0xC0, 0xC2, 0xC3, 0xC4, 0xC6, 0xD0, 0xE0, 0xE1,
                 0x36, 0x3A, 0xE7, 0x51, 0x21, 0x13]
        ok(cmds == mvave, f"{what}: M-VAVE's sequence in its order (DISPOFF, SLPOUT, the panel's registers, "
                          f"MADCTL, COLMOD, SPI2EN, WRDISBV, INVON, NORON)")
        ok([d for c, d in recs if c == 0] == [[150], [100], [120]], f"{what}: waits 150, 100, 120 ms")
        ok(regs.get(0x36) == [0x00] and regs.get(0x3A) == [0x55] and regs.get(0xE7) == [0x00] and
           regs.get(0x51) == [0xFF], f"{what}: MADCTL 0, COLMOD 0x55, SPI2EN 0, WRDISBV 0xFF")
        ok(regs.get(0xBB) == [0x18] and regs.get(0xB7) == [0x56] and regs.get(0xC3) == [0x1F] and
           regs.get(0xC6) == [0x0F], f"{what}: VCOMS 0x18, GCTRL 0x56, VRHS 0x1F, FRCTRL2 0x0F (60 Hz)")
        ok(len(regs.get(0xE0, [])) == 14 and len(regs.get(0xE1, [])) == 14 and len(regs.get(0xB2, [])) == 5 and
           len(regs.get(0xD0, [])) == 2, f"{what}: both gammas 14 bytes, PORCTRL 5, PWCTRL1 2")

for conf, env, want in (({"lcd_panel": True}, None, True), ({}, None, True), ({"lcd_panel": False}, None, False),
                        ({"lcd_panel": True}, "0", False), ({}, "0", False), ({"lcd_panel": False}, "1", True)):
    build.CONF = conf
    saved = os.environ.pop("FM1B_LCD_PANEL", None)
    if env is not None:
        os.environ["FM1B_LCD_PANEL"] = env
    got = "-DFM1B_LCD_PANEL=1" in build.opt_flags()
    os.environ.pop("FM1B_LCD_PANEL", None)
    if saved is not None:
        os.environ["FM1B_LCD_PANEL"] = saved
    ok(got == want, f"opt_flags with {conf or 'no lcd_panel'}{f', FM1B_LCD_PANEL={env}' if env else ''}: "
                    f"FM1B_LCD_PANEL {'on' if want else 'off'}")

# the SMK-37 (board = "smk37"): off unless fm1.toml says lcd_panel = true (its panel keeps the bare init)
for conf, want in (({}, False), ({"lcd_panel": True}, True), ({"lcd_panel": False}, False)):
    build.CONF = conf
    build.BOARD = "smk37"
    saved = os.environ.pop("FM1B_LCD_PANEL", None)
    got = "-DFM1B_LCD_PANEL=1" in build.opt_flags()
    if saved is not None:
        os.environ["FM1B_LCD_PANEL"] = saved
    build.BOARD = "fm1"
    ok(got == want, f"opt_flags on the SMK-37 with {conf or 'no lcd_panel'}: FM1B_LCD_PANEL {'on' if want else 'off'}")

# the newer FM-1s' clock: the fast one (LCD_BAUD) unless fm1.toml lcd_slow_newer gives FM1B_LCD_SLOW_NEWER (12 MHz,
# baud 4); set from the flash's JEDEC id with lcd_panel only, and only when it differs, before lcd_init, which leaves the
# panel at it; the SD card gives SPI1 back at it
MAIN = (ROOT / "device" / "main_fm1.c").read_text()
SD = (ROOT / "device" / "sd.c").read_text()
m = re.search(r"#ifndef LCD_BAUD_NEWER.*?\n#if FM1B_LCD_SLOW_NEWER\s*\n#define LCD_BAUD_NEWER 4u.*?\n#else.*?\n"
              r"#define LCD_BAUD_NEWER LCD_BAUD\b", SRC, re.S)
ok(m is not None, "LCD_BAUD_NEWER: LCD_BAUD (fast) by default, 4 (12 MHz) with FM1B_LCD_SLOW_NEWER")
m = re.search(r"#if FM1B_LCD_PANEL && LCD_BAUD_NEWER != LCD_BAUD\s*\n\s*if \(id == 0xB36014u\)[^\n]*\n\s*"
              r"lcd_baud_run = LCD_BAUD_NEWER;", MAIN)
ok(m is not None and m.start() < MAIN.index("lcd_init();"), "main_fm1.c: 0xB36014 with lcd_panel -> LCD_BAUD_NEWER "
                                                            "when it differs, before lcd_init")
ok("fm1_lcd_baud(lcd_baud_run);" in SRC and "fm1_sd_close(lcd_baud_run)" in SD,
   "lcd_init and sd_end leave the panel at lcd_baud_run")
for conf, want in (({}, False), ({"lcd_slow_newer": False}, False), ({"lcd_slow_newer": True}, True)):
    build.CONF = conf
    ok(("-DFM1B_LCD_SLOW_NEWER=1" in build.opt_flags()) == want,
       f"opt_flags with {conf or 'no lcd_slow_newer'}: FM1B_LCD_SLOW_NEWER {'on' if want else 'off'}")

print("lcd-panel: " + ("FAILED" if failed else "all passed"))
sys.exit(1 if failed else 0)

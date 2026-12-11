#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (C) 2026 Julius Vitkauskas
"""tools/build.py mul64_near_loads, the note on 64-bit multiplies beside loads (felucca-bsp docs/CPU.md), on made-up
disassembly: a load within the window is noted, a load after the product's first use is not, and the use counts however
the instruction names the product: a register alone, or a pair (r1_r0 >>= 24). Run from the repo root:
  python3 tests/mul64_note_test.py"""
import importlib
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
build = importlib.import_module("build")

MUL = "r1_r0 = r2 * r3 (s)"
LOAD = "r4 = h[r5+-380] (u)"
CASES = (                                          # (what, the function's instructions, noted)
    ("a load right after the multiply", [MUL, LOAD, "r0 += r4"], True),
    ("a load right before it", [LOAD, MUL, "r0 += r6"], True),
    ("the product read by register, then a load", [MUL, "r6 = r0 + r7", LOAD], False),
    ("the product shifted as a pair, then a load", [MUL, "r1_r0 >>= 24", LOAD], False),
    ("another register whose name begins the same", [MUL, "r10 = r11 + r12", LOAD], True),
    ("another pair whose names begin the same", [MUL, "r11_r10 >>= 24", LOAD], True),
    ("r10's pair used as a pair", ["r11_r10 = r2 * r3 (s)", "r11_r10 >>= 7", LOAD], False),
)

failed = 0
for what, body, want in CASES:
    build.CONF = {}
    dis = "f:\n" + "".join(f" {0x2000000 + 4 * i:x}:    00 00 00 00 \t{ins}\n" for i, ins in enumerate(body))
    good = build.mul64_near_loads(dis) == (["f"] if want else [])
    print(("  ok   " if good else "  FAIL ") + what)
    failed += not good
print(f"mul64 note: {failed} FAILED" if failed else "mul64 note: all passed")
sys.exit(1 if failed else 0)

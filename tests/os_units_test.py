#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""fm1.toml os as tools/build.py reads it (os_files, o2_level): without it every o2 unit keeps -O2, as before; a glob
picks, of the o2 units, those the firmware compiles at -Os; a glob that names no o2 unit stops the build; the host and
browser builds (o2_objects) never ask for it. Run from the repo root:
  python3 tests/os_units_test.py"""
import importlib
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
build = importlib.import_module("build")

failed = 0


def ok(cond, what):
    global failed
    print(("  ok   " if cond else "  FAIL ") + what)
    failed += not cond


with tempfile.TemporaryDirectory() as d:
    app = Path(d)
    for f in ("dsp/engine.c", "ui/view.c", "ui/menu.c", "logic/a.c", "logic/b.c", "notes.c"):
        (app / f).parent.mkdir(parents=True, exist_ok=True)
        (app / f).write_text("int x;\n")
    build.APP = app
    o2 = ["-mcpu=r3", "-O2", "-ffunction-sections", "-DX=1"]
    ir = ["-mcpu=r3", "-Os", "-ffunction-sections"]          # the unity's level, as the ir_pass codegen sees it

    build.CONF = {"o2": ["dsp/engine.c", "ui/*.c", "logic/*.c"]}
    picked = build.os_files()
    ok(picked == set(), "no os: no unit at -Os")
    ok(all(build.o2_level(o2, f, picked) == o2 for f in build.o2_files()), "no os: every o2 unit's flags as before")
    ok(build.o2_level(ir, app / "ui/view.c", picked) == ["-mcpu=r3", "-O2", "-ffunction-sections"],
       "no os, ir_pass: the o2 unit's codegen at -O2, as before")
    ok(build.o2_level(["-Oz"], app / "ui/view.c", picked) == ["-O2"], "no os, unity_opt z: the o2 unit at -O2")

    build.CONF = {"o2": ["dsp/engine.c", "ui/*.c", "logic/*.c"], "os": ["ui/*.c", "logic/b.c"]}
    picked = build.os_files()
    ok(picked == {app / "ui/view.c", app / "ui/menu.c", app / "logic/b.c"}, "os globs and names: those o2 units")
    ok(build.o2_level(o2, app / "ui/menu.c", picked) == ["-mcpu=r3", "-Os", "-ffunction-sections", "-DX=1"],
       "a picked unit: -Os, its other flags kept")
    ok(build.o2_level(o2, app / "logic/a.c", picked) == o2, "an o2 unit not picked: -O2")
    ok(build.o2_level(o2, app / "dsp/engine.c", picked) == o2, "the DSP unit: -O2")
    ok(build.o2_level(ir, app / "logic/b.c", picked) == ir, "ir_pass: a picked unit's codegen at -Os")
    ok(build.o2_level(ir, app / "dsp/engine.c", picked) == ["-mcpu=r3", "-O2", "-ffunction-sections"],
       "ir_pass: an o2 unit not picked, codegen at -O2")

    for bad in ("notes.c", "missing/*.c", "ui/none.c"):
        build.CONF = {"o2": ["dsp/engine.c", "ui/*.c"], "os": [bad]}
        try:
            build.os_files()
            got = None
        except SystemExit as e:
            got = str(e)
        ok(got is not None and "names no o2 unit" in got, f"os = [{bad!r}] (no o2 unit): the build stops")

    # the host and the browser: o2_objects compiles every o2 unit with the flags it is given, never os's
    build.CONF = {"o2": ["ui/*.c"], "os": ["ui/*.c"]}
    seen = []
    real_run = build.subprocess.run

    def fake_run(cmd, **kw):
        seen.append(cmd)
        return real_run(["true"], **kw)
    build.subprocess.run = fake_run
    try:
        build.o2_objects("cc", ["-O2"], app / "out")
    finally:
        build.subprocess.run = real_run
    ok(len(seen) == 2 and all("-O2" in c and "-Os" not in c for c in seen), "host/browser o2 units: -O2, os or not")

print("os_units_test: " + ("FAILED" if failed else "all ok"))
sys.exit(1 if failed else 0)

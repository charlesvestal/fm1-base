# SPDX-License-Identifier: MPL-2.0
# Copyright (C) 2026 Charles Vestal
"""tools/fm1_remote.py 'turn': encoder names to the role numbers device/main_fm1.c remote_frame op 3 takes, for the
FM-1's layout (NE 7) and an SMK-37 with app_smk_8enc (NE 8, include/plat.h EN_K1..EN_K8), and the layout question
(op 5) the tool asks, answered with NE."""
import importlib
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
fm1_remote = importlib.import_module("fm1_remote")

FAILS = 0


def check(ok: bool, what: str) -> None:
    global FAILS
    if not ok:
        FAILS += 1
        print("FAIL:", what)


def refused(name: str, ne: int) -> bool:
    try:
        fm1_remote.enc_role(name, ne)
        return False
    except SystemExit:
        return True


r = fm1_remote.enc_role
# the FM-1 (plat.h: EN_SELECT, EN_ALGO, EN_PRESET, EN_K1..EN_K4)
check([r(n, 7) for n in ("SELECT", "ALGO", "PRESET", "K1", "K2", "K3", "K4")] == list(range(7)), "FM-1 roles 0..6")
check(r("k1", 7) == 3, "names in any case")
check(all(refused(n, 7) for n in ("K5", "K6", "K7", "K8", "X")), "FM-1: K5..K8 refused, not sent as roles 7..10")
# an SMK-37 with app_smk_8enc: K1 is role 0, K8 role 7; SELECT ALGO PRESET are K6 K7 K8
check([r(f"K{i}", 8) for i in range(1, 9)] == list(range(8)), "8 encoders: K1..K8 roles 0..7")
check((r("SELECT", 8), r("ALGO", 8), r("PRESET", 8)) == (5, 6, 7), "8 encoders: SELECT ALGO PRESET = K6 K7 K8")
check(refused("K9", 8), "8 encoders: K9 refused")

# the device's side: op 5 answers NE; op 3 takes roles below NE (so role 7 on an 8-encoder build)
src = (ROOT / "device/main_fm1.c").read_text()
body = src[src.index("static int remote_frame("):]
body = body[:body.index("\n}\n")]
check(re.search(r"case 5:.*\{0xF0, 0x7D, 0x4C, 0x43, 5, NE, 0xF7\}", body, re.S) is not None, "op 5 answers NE")
check("p[4] < NE" in body, "op 3 takes roles below NE")
plat = (ROOT / "include/plat.h").read_text()
check(re.search(r"enum \{ EN_K1, EN_K2, EN_K3, EN_K4, EN_K5, EN_K6, EN_K7, EN_K8, NE \};", plat) is not None,
      "plat.h's 8-encoder enum as the tool's ENC8")
check("#define EN_SELECT EN_K6" in plat and "#define EN_ALGO EN_K7" in plat and "#define EN_PRESET EN_K8" in plat,
      "plat.h's aliases as the tool's ENC8_ALIAS")
check(re.search(r"enum \{ EN_SELECT, EN_ALGO, EN_PRESET, EN_K1, EN_K2, EN_K3, EN_K4, NE \};", plat) is not None,
      "plat.h's FM-1 enum as the tool's ENC")
print("remote_enc:", "ok" if not FAILS else f"{FAILS} failed")
sys.exit(FAILS)

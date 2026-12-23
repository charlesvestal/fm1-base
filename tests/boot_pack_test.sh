#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# The boot's load images: tools/boot_pack.py packs real section images (an app's build/ ramtext.bin and data.bin if
# given, else made-up ones), the device decoder unpacks them on the host (tests/boot_pack_test.c).
#   tests/boot_pack_test.sh [BUILD_DIR]
set -e
cd "$(dirname "$0")/.."
CC="${CC:-cc}"
PY="${PYTHON:-python3}"
T=build/tests/boot_pack
mkdir -p "$T"
if [ -n "${1:-}" ] && [ -f "$1/ramtext.bin" ]; then
    cp "$1/ramtext.bin" "$1/data.bin" "$T/"
else                                   # code-like bytes: repeats and noise, and a small .data
    "$PY" -c "import random; r=random.Random(7); open('$T/ramtext.bin','wb').write(bytes(r.choice([0,1,2,0x24,0x80,r.randrange(256)]) for _ in range(20000)))"
    "$PY" -c "open('$T/data.bin','wb').write(bytes(range(256))*12)"
fi
# An empty section still needs a record. The real packers and the boot decoders must agree on it.
: > "$T/empty.bin"
test_codec() {
    "$PY" - "$T" "$1" <<'PYTHON'
import sys
from pathlib import Path
sys.path.insert(0, 'tools')
import boot_pack
d = Path(sys.argv[1])
raw = [(d / name).read_bytes() for name in (*boot_pack.SECTIONS, 'empty.bin')]
(d / 'packed.bin').write_bytes(boot_pack.pack_images(raw, upkr=sys.argv[2] == '1'))
PYTHON
    $CC -O2 -std=c99 -Wall -Wextra -Werror -DFM1B_BOOT_UPKR="$1" -o "$T/boot_pack_test" tests/boot_pack_test.c
    "$T/boot_pack_test" "$T/packed.bin" "$T/ramtext.bin" "$T/data.bin" "$T/empty.bin"
}
test_codec 0
if [ -n "${UPKR:-}" ] || command -v upkr >/dev/null 2>&1; then
    test_codec 1
    if [ -f bsp/chip/ble_rf_tables_v15.h ]; then
        "$PY" - "$T" <<'PYTHON'
import re, sys
from pathlib import Path
sys.path.insert(0, 'tools')
import boot_pack
d = Path(sys.argv[1])
text = Path('bsp/chip/ble_rf_tables_v15.h').read_text()
m = re.search(r'static const uint8_t ble_rf_prog\[(\d+)\]\s*=\s*\{([^}]+)\};', text, re.S)
assert m, 'ble_rf_prog not found'
raw = bytes(int(x, 0) for x in re.findall(r'0x[0-9a-fA-F]+|\d+', m.group(2)))
assert len(raw) == int(m.group(1))
(d / 'ble_rf_raw.bin').write_bytes(raw)
(d / 'ble_rf_packed.bin').write_bytes(boot_pack.pack_images([raw], upkr=True))
print(f"ble_rf_prog UPKR round-trip input: {len(raw)} B -> {len((d / 'ble_rf_packed.bin').read_bytes())} B (incl. 16 B header)")
PYTHON
        "$T/boot_pack_test" "$T/ble_rf_packed.bin" "$T/ble_rf_raw.bin"
    fi
else
    echo "skip UPKR (install upkr or set UPKR to its path)"
fi

#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (C) 2026 Charles Vestal
"""The computer's USB audio as the app's input (APP_USB_ROUTE, plat_usb_audio_route) in the host simulator, with
tests/route_app: the app plays plat_usb_audio_in back inverted at half level, times MASTER. As on the device
(main_fm1.c render_block, device/uac_mix.h), the input comes during app_render at full level and nothing of the
computer's is mixed after it, so the output (the script's wav) is the app's alone, -signal x MASTER^2 / 2, every frame;
the USB recording takes the app's render, so it is the same; plat_usb_audio_in is 0 outside a render.

  tests/host_usb_route_test.py HOST_EXE OUTDIR"""
import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from host_usb_audio_test import run, wav_read, wav_write  # noqa: E402


def main() -> int:
    exe, out = Path(sys.argv[1]), Path(sys.argv[2])
    out.mkdir(parents=True, exist_ok=True)
    n = 44100
    sig = [(round(12000 * math.sin(2 * math.pi * 997 * i / 44100)), (i * 7) % 65536 - 32768) for i in range(n)]
    wav_write(out / "usb_in.wav", sig)
    for master in (4096, 2048):
        run(exe, out, f"master {master}\nwait 100\nwav out.wav\nusb_rec rec.wav\n"
                      f"usb_play usb_in.wav\nwait 1200\nexpect usb_play_frames {n}\nexpect app_renders_in >0\n"
                      f"expect app_outside_in 0\nusb_recstop\nwavstop\n")
        g = -0.5 * (master * master >> 12) / 4096.0
        for name in ("out.wav", "rec.wav"):
            nch, bits, got = wav_read(out / name)
            assert nch == 2 and bits == 16, (name, nch, bits)
            start = next(i for i, f in enumerate(got) if f != (0, 0))   # (the first render after usb_play)
            assert start + n <= len(got), (name, start, len(got))
            err = max(abs(got[start + i][c] - sig[i][c] * g) for i in range(n) for c in (0, 1))
            assert err <= 2.0, (name, err)
            assert all(f == (0, 0) for f in got[start + n:]), f"{name}: silence after the computer's audio"
            print(f"  ok host USB route, MASTER {master}, {name}: the app's input x {g:.3f} (from frame {start}, "
                  f"within {err:.1f}), nothing of the computer's added, silence after")
    return 0


if __name__ == "__main__":
    sys.exit(main())

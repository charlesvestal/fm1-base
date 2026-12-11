#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""An FM-1's Bluetooth MIDI as a pair of virtual MIDI ports on this computer, for the tools that drive an FM-1
(tools/fm1_remote.py --port "FM-1 BLE", an app's own) while its USB port is busy: a firmware built with ble_remote
(device/ble_remote.h) takes SysEx from its Bluetooth link as it takes USB's and answers over it.

  tools/fm1_ble_bridge.py [--name PART] [--port NAME]      runs until stopped (Ctrl-C)

It connects to the first FM-1 found advertising Bluetooth MIDI (--name: one whose name has PART in it), then makes
the virtual ports NAME (default "FM-1 BLE"): what a program sends to NAME goes to the FM-1, what the FM-1 sends
comes out of NAME. No pairing in Audio MIDI Setup needed: it connects itself (bleak, CoreBluetooth on macOS; the
terminal needs Bluetooth permission once). Needs bleak, mido and python-rtmidi.

The link's packets are BLE-MIDI's: a header byte (the timestamp's high bits), a timestamp byte before each status
and before a SysEx's F7, data bytes as they are; a SysEx goes on over the next packets after their header."""
import argparse
import asyncio
import sys

try:
    import mido
    from bleak import BleakClient, BleakScanner
except ImportError as e:                       # (said plainly: the two packages)
    sys.exit(f"fm1_ble_bridge.py needs bleak, mido and python-rtmidi ({e.name} is missing): pip install bleak mido python-rtmidi")

MIDI_SVC = "03b80e5a-ede8-4b33-a751-6ce34ec4c700"
MIDI_IO = "7772e5db-3868-4112-a1a9-f2669d106bf3"


def ble_packets(msg, mtu, now_ms):
    """a MIDI message's bytes (a SysEx F0 .. F7 too) -> BLE-MIDI packets of at most mtu bytes"""
    ts = now_ms & 0x1FFF
    hdr, tsb = 0x80 | (ts >> 7), 0x80 | (ts & 0x7F)
    out, cur = [], [hdr, tsb]
    for i, b in enumerate(msg):
        if b == 0xF7 and i:                    # a SysEx's end: its own timestamp first
            if len(cur) + 2 > mtu:
                out.append(bytes(cur))
                cur = [hdr]
            cur += [tsb, 0xF7]
            continue
        if len(cur) + 1 > mtu:
            out.append(bytes(cur))
            cur = [hdr]                        # (a SysEx goes on: the header alone, then its bytes)
        cur.append(b)
    out.append(bytes(cur))
    return out


class Decoder:
    """BLE-MIDI notifications -> whole MIDI messages (running status, SysEx over several packets)"""
    def __init__(self):
        self.sx, self.status, self.data = None, 0, []

    def feed(self, pkt):
        msgs = []
        i = 1                                  # (the header)
        while i < len(pkt):
            b = pkt[i]
            if self.sx is not None:            # within a SysEx: data, or a timestamp then F7 / a real-time byte
                if b < 0x80:
                    self.sx.append(b)
                    i += 1
                    continue
                if i + 1 < len(pkt) and pkt[i + 1] >= 0x80:
                    s = pkt[i + 1]
                    i += 2
                    if s == 0xF7:
                        msgs.append(self.sx + [0xF7])
                        self.sx = None
                    elif s >= 0xF8:
                        msgs.append([s])
                    else:
                        self.sx = None         # (another status: the SysEx cut short)
                        i -= 1
                    continue
                i += 1
                continue
            if b >= 0x80:                      # a timestamp, then a status (or running status's data)
                i += 1
                if i < len(pkt) and pkt[i] >= 0x80:
                    s = pkt[i]
                    i += 1
                    if s == 0xF0:
                        self.sx = [0xF0]
                        continue
                    if s >= 0xF8:
                        msgs.append([s])
                        continue
                    self.status, self.data = s, []
                continue
            if self.status:                    # data of the current status
                self.data.append(b)
                need = 1 if (self.status & 0xF0) in (0xC0, 0xD0) or self.status in (0xF1, 0xF3) else 2
                if self.status == 0xF6:
                    need = 0
                if len(self.data) >= need:
                    msgs.append([self.status] + self.data)
                    self.data = []
            i += 1
        return msgs


async def find(name):
    print("looking for an FM-1 on Bluetooth...", flush=True)
    found = await BleakScanner.discover(timeout=10, return_adv=True)
    for addr, (d, adv) in found.items():
        uu = [u.lower() for u in (adv.service_uuids or [])]
        if MIDI_SVC in uu and (not name or (d.name and name.lower() in d.name.lower())):
            return d
    return None


async def run(args):
    dev = await find(args.name)
    if not dev:
        sys.exit("no FM-1 advertising Bluetooth MIDI found (is Bluetooth on in its Setup, and no computer connected to it?)")
    print(f"connecting to {dev.name} ({dev.address})", flush=True)
    loop = asyncio.get_running_loop()
    out_port = mido.open_output(args.port, virtual=True)
    dec = Decoder()
    to_fm1: asyncio.Queue = asyncio.Queue()

    def notified(_, data):
        for m in dec.feed(bytes(data)):
            try:
                out_port.send(mido.Message.from_bytes(m))
            except ValueError:
                pass

    def from_program(msg):                     # (rtmidi's thread)
        loop.call_soon_threadsafe(to_fm1.put_nowait, msg.bytes())

    async with BleakClient(dev) as client:
        await client.start_notify(MIDI_IO, notified)
        mtu = max(20, (client.mtu_size or 23) - 3)
        in_port = mido.open_input(args.port, virtual=True, callback=from_program)
        print(f"ready: the ports \"{args.port}\" (packets of {mtu} bytes); Ctrl-C to stop", flush=True)
        t0 = loop.time()
        try:
            while client.is_connected:
                try:
                    msg = await asyncio.wait_for(to_fm1.get(), 1.0)
                except asyncio.TimeoutError:
                    continue
                for p in ble_packets(msg, mtu, int((loop.time() - t0) * 1000)):
                    await client.write_gatt_char(MIDI_IO, p, response=False)
        finally:
            in_port.close()
            out_port.close()
    print("the FM-1 went away", flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--name", default="", help="part of the FM-1's Bluetooth name")
    ap.add_argument("--port", default="FM-1 BLE", help="the virtual ports' name")
    args = ap.parse_args()
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()

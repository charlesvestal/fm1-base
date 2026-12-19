<!-- SPDX-License-Identifier: MPL-2.0 -->
# The screen mirror over Wi-Fi

`wifi_mirror = true`, with `mirror = true` and the own Wi-Fi stack (`wifi = true`, `wifi_stack = "own"`, which needs
`ble_stack = "own"`), mirrors the FM-1 over Wi-Fi as well as over USB: the same viewer protocol as on the cable (`device/mirror.c`),
carried in UDP (`device/mirror_wifi.c`). With `wifi_ap = true` the FM-1 is its own network, so a tablet, a phone or a
laptop joins it and watches and plays the FM-1 with no cable and no router. On a network the FM-1 has joined, it
works the same at the FM-1's address there.

Status: a beta, tested on one FM-1 (2026-12-11) with FM-1 Big Screen for Mac and Android (their `wifi-bigscreen-test`
branches) and `tools/fm1_mirror_wifi.py`.

## Turning it on

```toml
# fm1.toml
mirror = true
ble_stack = "own"
wifi = true
wifi_stack = "own"
wifi_mirror = true       # off by default: ~1.7 KB of flash, ~4.7 KB of RAM
wifi_ap = true           # the FM-1 its own network (192.168.4.1); leave it out to use a network the FM-1 joins
```

```c
/* app.h */
#define APP_REDRAW                        /* or APP_MIRROR_ROW: a new viewer gets the whole screen */
enum { OBJ_SETTINGS, /* ... */ OBJ_WIFI, OBJ_NOBJ };   /* the networks kept (or APP_WIFI_STORE: plat.h) */

/* app.c, at start: the FM-1 its own network */
plat_wifi_mode(WIFI_MODE_AP);
```

The network's name and password: `plat_wifi_ap_name`, `plat_wifi_ap_default_key` (show them on the screen once
`plat_wifi_ap_state()` is `WIFI_AP_UP`). The radio is shared with Bluetooth; the tests ran with Bluetooth off
(`APP_BLE_AT_BOOT 0`).

An app may pick a faster rate for the data it sends to its clients (`device/wifi_own_tune.c`):
`#define WT_FAST_W0 FM1_WIFI_TXWI(1, 4)` and `#define WT_FAST_KBPS 24000u` (OFDM 24 Mb/s) in app.h. The default stays
2 Mb/s CCK.

## On the wire

UDP port 5959 (`MW_PORT`) at the FM-1.

| Direction | Datagram |
| --- | --- |
| to the FM-1 | one request in the update's framing, as on USB: `F0 pack7(00 59 cmd len24 body ~sum) F7`, cmd 0x50 (the mirror: 0 off, 1 on / keep-alive, 2 the whole screen) or 0x54 (the remote). Its address and port are a viewer's from then on |
| to the FM-1 | MIDI channel messages (status 0x80..0xEF first, running status allowed; nothing else): played as if from USB |
| to the FM-1 | one byte (any): ignored. A computer sends one every 0.2 s to keep its own Wi-Fi awake (below) |
| from the FM-1 | a 16-bit sequence number (little-endian, one more each datagram), then the mirror's stream of `F0 .. F7` frames, cut where the datagram is full (512 bytes at most: a frame may span two) |

A viewer puts the stream back together. A gap in the numbers: it drops the frame it was building and asks for the
whole screen (0x50 op 2) at most every 0.5 s, since the rows lost are never sent again otherwise. A number it has
already had: dropped (the FM-1 sends a datagram again to every viewer when one send failed).

## Viewers

- Up to three on Wi-Fi at once (`MW_VIEWERS`), each sent every datagram. A viewer that hasn't asked for 12 s
  (`2 * MR_TIMEOUT_MS`) is forgotten. A new one is another link: the whole screen again, for all.
- While viewers on Wi-Fi watch, one on USB is served too: its frames go into USB's own ring as well and its hellos
  out on the wire; its OFF stops only its copy. With no viewer on Wi-Fi, USB alone, as before.
- One socket a viewer: a computer that first checks the FM-1 answers should keep that socket for the link, or it is
  counted twice.

## Notes, knobs and buttons

- MIDI from a viewer goes into `midi_in_q` (`bsp/chip/usb.c`) as USB-MIDI packets from USB, with 16 of the queue's 64
  places always left for USB and the jack. A full queue sets `midi_in_overflow`, and nothing clears it: MIDI in stays
  off until a restart (felucca-bsp; seen with a flood of messages over Wi-Fi, worth a fix there).
- A lost release leaves a note sounding or a key held. The viewers send every release (note off, note on at 0, CC 120
  / 123) and every short SysEx (the mirror's requests, the remote's presses: the FM-1 does a remote seq once) twice.
- A viewer quiet for 3 s: the app's panic (`app_panic`) if it had played notes, and the remote's keys and buttons let
  go.

## The access point's power save

A phone or a laptop dozes between beacons whenever its link is quiet, and misses what is sent meanwhile. MODE AP
holds a dozing client's frames (6 at most, together), sets its bit in the beacon's TIM, and sends them when it asks
(PS-Poll: one, More Data while more wait) or wakes (Power Management 0: all) (`device/wifi_own_ap.c`, `wifi/wifi_ap.c`).
(This part is a separate change, `wifi-ap-power-save`.) A Mac still misses answers unless it keeps sending: the
viewer sends a byte every 0.2 s.

## Measured (one FM-1, 2026-12-11)

| What | Result |
| --- | --- |
| a busy screen (every row changing) | about 108 KB/s, carried at 24 Mb/s |
| round trip from an Android tablet (K6m) | about 3 ms (2 Mb/s), 4 ms (24 Mb/s) |
| a Mac on the FM-1's network, ping | slow and lossy (0.2 to 1.5 s) while it dozes; with the wake byte the screen comes whole |
| two viewers on Wi-Fi and one on USB | all three follow the notes played |

## Trying it

```sh
python3 tools/fm1_mirror_wifi.py screen.png            # join the FM-1's network first; --watch 10 keeps it on
```

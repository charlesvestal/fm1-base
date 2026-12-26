<!-- SPDX-License-Identifier: MPL-2.0 -->
# The Wi-Fi remote

`wifi_remote = true`, with the own Wi-Fi stack (`wifi = true`, `wifi_stack = "own"`, which needs `ble_stack = "own"`),
carries over Wi-Fi what a computer sends the FM-1 over USB-MIDI, on one UDP link (`device/wifi_remote.c`):

- the screen mirror, with `mirror = true`: the same viewer protocol as on the cable (`device/mirror.c`), its frames back
  to the viewers (`device/mirror_wifi.c`), USB's viewer beside them;
- the app's SysEx, for an app with `APP_SYSEX`: a frame the platform does not take goes to `app_sysex`, its replies and
  streams back to the peer that asked (`device/net_sysex.c`, by w0ts);
- MIDI channel messages, played as a computer's on the cable.

With `wifi_ap = true` the FM-1 is its own network, so a tablet, a phone or a laptop joins it and works the FM-1 with no
cable and no router. On a network the FM-1 has joined, it works the same at the FM-1's address there. A device is taken
only once it has sent the code the FM-1's screen shows (below). Off by default: a firmware without it builds byte for
byte as without this code.

Status: a beta. The mirror tested on one FM-1 (2026-12-11) with FM-1 Big Screen for Mac and Android (their
`wifi-bigscreen-test` branches) and `tools/fm1_mirror_wifi.py`; the app's SysEx on an FM-1 with a client on the
network (w0ts, before the two were combined); the pairing on the host (`tests/wifi_remote_test.c`).

## Turning it on

```toml
# fm1.toml
mirror = true
ble_stack = "own"
wifi = true
wifi_stack = "own"
wifi_remote = true       # off by default (sizes below)
wifi_ap = true           # the FM-1 its own network (192.168.4.1); leave it out to use a network the FM-1 joins
```

```c
/* app.h */
#define APP_REDRAW                        /* or APP_MIRROR_ROW: a new viewer gets the whole screen */
enum { OBJ_SETTINGS, /* ... */ OBJ_WIFI, OBJ_NOBJ };   /* the networks kept (or APP_WIFI_STORE: plat.h) */

/* app.c, at start: the FM-1 its own network */
plat_wifi_mode(WIFI_MODE_AP);
```

The network's name and password: `plat_wifi_ap_name`, `plat_wifi_ap_default_key`. With `wifi_remote = true` the FM-1
shows them itself when asked, so a new player can join: **WI-FI** and the name, **PASSWORD** and the password, at the
bottom of the screen for 30 s when PLAY is held 2 s with no device waiting, or when the app calls
`plat_wifi_remote_show_join()` (from its own Wi-Fi page, say). Only while the FM-1 is the access point (never when it
has joined another network), never at power-on, never over a paired device's screen, and off once a device is let in
(a typed password is never shown: "THE ONE YOU SET"). A build without `wifi_ap` shows nothing. `wifi_ap_digits = true` (`FM1B_WIFI_AP_DIGITS`) makes the password the FM-1 makes for itself 8 digits, easy to
type on a tablet, instead of 12 letters and digits. The radio is shared with Bluetooth; the tests ran with Bluetooth off
(`APP_BLE_AT_BOOT 0`).

An app may pick a faster rate for the data it sends to its clients (`device/wifi_own_tune.c`):
`#define WT_FAST_W0 FM1_WIFI_TXWI(1, 4)` and `#define WT_FAST_KBPS 24000u` (OFDM 24 Mb/s) in app.h. The default stays
2 Mb/s CCK.

Sizes, the Link example (`examples/link` with `wifi_ap = true`, open toolchain 23.1.7-2):

| Build | Flash | RAM (.data + .bss) |
| --- | --- | --- |
| `wifi_remote = true`, no mirror | +1,100 B | +128 B |
| with `mirror = true` | +2,928 B | +4,800 B (most of it the mirror's ring) |
| with `mirror = true` and an app with `APP_SYSEX` | +3,908 B | +5,648 B |
| `wifi_remote` off | 0: the image is byte for byte main's | 0 |

## Pairing

A datagram from an address the FM-1 has not paired is not used. Instead the FM-1 shows **WI-FI: HOLD PLAY** at the
bottom of its screen for a minute, with `OR CODE nnnn` under it (four digits, new each time; drawn over the app's
screen until then, and the app asked to draw again after, `APP_REDRAW`), and answers with a pairing frame (status 0).
There are two ways in, and both need someone at the FM-1:

- **Hold PLAY on the FM-1 for 2 seconds.** No reading needed (for players who don't see the small screen well). Only the
  panel's own PLAY counts, never a remote's, so a device can't let itself in. A shorter press is the app's as always
  (`wr_play`, from `plat_buttons`, only watches): a stray datagram (a broadcast, a second viewer on a club's Wi-Fi) can't
  take the transport mid-set, and nobody is let in by a press made for the music. The 2 seconds start once the device is
  waiting: a hold begun before it asked lets nobody in, however long (let go and hold again), and after letting a device
  in PLAY must be let go before it lets in another. The device gets status 1.
- **Send the code back** (cmd 0x58). One try a second; three wrong codes give a new one.

An app whose PLAY held already means something (Optimist: the TEMPO page) owns the first way in: it defines
`APP_WIFI_ADMIT` in app.h, PLAY is then never watched for pairing, the FM-1 shows **WI-FI: DEVICE WAITING** instead, and
the app lets the device in from its own UI, say a Wi-Fi page: `plat_wifi_remote_waiting()` says a device waits,
`plat_wifi_remote_admit()` lets it in (plat.h). Any app may call them; without the option they say none waits.

A paired address stays paired until the FM-1 powers off (up to four; a fifth takes the place of the one heard longest
ago). One pairing at a time: another address waits until the first is let in or its minute is up.

## On the wire

UDP port 5959 (`WR_PORT`) at the FM-1. Frames are in the update's framing, as on USB: `F0 pack7(00 59 cmd len24 body
~sum) F7`.

| Direction | Datagram |
| --- | --- |
| to the FM-1, from any address | the pairing: cmd 0x58, body 2 bytes, the code (little-endian) |
| from the FM-1 | the pairing's answer: cmd 0x58, body 1 byte: 0 a code is shown, send it; 1 paired; 2 wrong code. The only datagrams an address not paired gets |
| to the FM-1, paired | cmd 0x50 (the mirror: 0 off, 1 on / keep-alive, 2 the whole screen) or 0x54 (the remote): the mirror's; the sender is a viewer from then on |
| to the FM-1, paired | any other `F0 .. F7` frame: the app's (`app_sysex`, one at a time, when no USB frame waits; one that comes while one waits is lost) |
| to the FM-1, paired | MIDI channel messages (status 0x80..0xEF first, running status allowed; nothing else): played as if from USB |
| to the FM-1, paired | one byte (any): ignored, the peer still heard. A computer sends one every 0.2 s to keep its own Wi-Fi awake (below) |
| from the FM-1, to a viewer | a 16-bit sequence number (little-endian, one more each datagram), then the mirror's stream of `F0 .. F7` frames, cut where the datagram is full (512 bytes at most: a frame may span two) |
| from the FM-1, to the app's peer | the app's replies and streams, a byte stream in datagrams of up to 512 bytes (a frame may span several: the peer joins them and cuts at F0 / F7) |

The mirror's datagrams and the app's go to the port the peer sent from: a peer that uses both keeps one socket for
each (both paired, as they share the address) or tells them apart by the mirror's number.

## When USB takes over

Each answer goes back over the link its question came on, as the Bluetooth remote's (`device/ble_remote.h`):

- the app's replies go to whichever asked last, USB or a peer heard within 12 s (`WR_PEER_MS`); `plat_usb_session` is
  then the peer's session (`0x80000000 | n`), so the app's editor starts again when the link changes;
- the mirror goes to the viewers that asked, and USB's viewer beside them (below).

A viewer puts the stream back together. A gap in the numbers: it drops the frame it was building and asks for the
whole screen (0x50 op 2) at most every 0.5 s, since the rows lost are never sent again otherwise. A number it has
already had: dropped (the FM-1 sends a datagram again to every viewer when one send failed).

## Viewers

- Any paired peer that asked for the screen in the last 12 s (`2 * MR_TIMEOUT_MS`), up to four, each sent every
  datagram. A new one is another link: the whole screen again, for all.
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
- Every peer quiet for 3 s: the app's panic (`app_panic`) if one had played notes. The viewers quiet for 3 s: the
  remote's keys and buttons let go.

## The access point's power save

A phone or a laptop dozes between beacons whenever its link is quiet, and misses what is sent meanwhile. MODE AP
holds a dozing client's frames (6 at most, together), sets its bit in the beacon's TIM, and sends them when it asks
(PS-Poll: one, More Data while more wait) or wakes (Power Management 0: all) (`device/wifi_own_ap.c`, `wifi/wifi_ap.c`).
(This part is its own option, `wifi_ap_power_save`, #126.) A Mac still misses answers unless it keeps sending: the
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
python3 tools/fm1_mirror_wifi.py screen.png            # join the FM-1's network first; it asks for the code shown
python3 tools/fm1_mirror_wifi.py screen.png --code 1234 --watch 10
```

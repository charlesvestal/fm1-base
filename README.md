# fm1-base

A base for M-VAVE FM-1 firmware, on [felucca-bsp](https://github.com/hugelton/felucca-bsp): the platform layer
above the hardware (screen, drawing and fonts, panel, LEDs, audio, MIDI over USB and TRS, storage, the screen reader),
a host simulator and a browser emulator that run the same app, and the tools to build, package and install it.
MPL-2.0: an app built on it may use any licence. A firmware built with Ableton Link (`link = true`) is GPL-3.0-only
as a whole; the build refuses it unless fm1.toml says `licence = "GPL-3.0-only"`. See [DESIGN.md](DESIGN.md), [LICENSING.md](LICENSING.md) and
[CREDITS.md](CREDITS.md).

**Status: beta.** Two firmwares are built on it so far, and they are its proof points:
[CTL-1](https://github.com/charlesvestal/fm1-ctl) (with Bluetooth MIDI) and
[Radio](https://github.com/charlesvestal/fm1-radio) (with WiFi). Expect the platform interface (`include/plat.h`)
and `fm1.toml`'s settings to change before 1.0.

The template (`template/`) runs on an FM-1: screen, keys and their LEDs, sound, MASTER, encoders, settings kept
across a power cycle, USB-MIDI both ways, the screen reader, and an update started from the template itself. The same
app runs on the computer in the host simulator and in the browser: try the template's at
<https://charlesvestal.github.io/fm1-base/emu/>.

    git clone --recursive https://github.com/charlesvestal/fm1-base

To build for the FM-1 you need JieLi's Linux toolchain and three files of the AC79 SDK. `tools/get_toolchain.sh`
fetches the latest toolchain into `~/.jieli` (the quick way; set `JIELI_TOOLCHAIN` and `AC79_SDK`). Or pin
everything: `tools/setup_toolchain.sh` fetches the toolchain, the SDK's three files, Node, osv-scanner and
fm1-reader into `.toolchain/` in the repository, each checked against the SHA-256 or commit in
`tools/toolchain.lock` before it is unpacked, and `tools/build.py` finds them there when the variables are unset;
its `python` step makes `.venv` from `uv.lock` (Pillow pinned, every package by hash: `pyproject.toml`), so
`.venv/bin/python tools/build.py ...` rasterises the fonts the same on every machine. Any `python3` with Pillow
still works.
On macOS the toolchain runs in a container (Docker or podman): the image pinned in the lock (distroless's `cc`,
glibc and libstdc++, and busybox for its keep-alive), one long-lived container a tree, as you, with no network and
no capabilities. `FM1B_ISOLATE=1` gives each tool a container of its own instead, with the tree read-only and only
the build directory writable, for about twice the build time. `tools/osv_scan.sh build-image` scans the image. On
Linux x86-64 the toolchain runs natively.

## Optional parts

A firmware has only what its fm1.toml asks for (and its app.h, for velocity and pressure); every build prints the
parts it has.

| Part | How to include it | What the app calls |
| --- | --- | --- |
| Bluetooth MIDI with a computer or tablet | `ble = true` (`tools/build.py --no-ble` leaves it out of one build) | `TO_BLE`, `PORT_BLE`; `plat_ble_state`, `plat_ble_connected`; `plat_ble_enable`; with `ble_stack = "own"` a stream of SysEx frames read by the radio at the link's rate (`plat_ble_stream`: a screen mirrored) and the link as agreed (`plat_ble_link_info`) |
| Bluetooth MIDI devices (the FM-1 connects to a keyboard or controller) | `ble_central = true`, with `ble` | `plat_ble_scan`, `plat_ble_found`, `plat_ble_connect`, `plat_ble_disconnect`, `plat_ble_device`; `TO_BLE_HOST`, `TO_BLE_DEV`, `plat_midi_in_from` (one link at a time); `plat_ble_passkey` on the own stack |
| Bluetooth on fm1-base's own stack instead of JieLi's libraries (below) | `ble_stack = "own"`, with `ble` | the same calls |
| Pairing on the own stack (LE legacy pairing, the bond kept) | `ble_pairing = true`, with `ble_stack = "own"` | nothing |
| Bluetooth MIDI in by the sender's time (for an app that follows a clock by time) | `ble_midi_time = true`, with `ble_stack = "own"` | `plat_midi_in_t24` after `plat_midi_in` |
| Bluetooth audio to headphones and speakers (A2DP) | `bt_audio = true`, with `ble_stack = "own"`; `bt_log = true` puts its set-up on the radio's log | `plat_bta_on`, `plat_bta_scan`, `plat_bta_found`, `plat_bta_known`, `plat_bta_pick`, `plat_bta_reconnect`, `plat_bta_forget`, `plat_bta_hangup`, `plat_bta_state` |
| USB audio: the FM-1 recorded over the cable | on unless `usb_audio_in = false` | nothing: the app's output at MASTER, without the computer's audio (taken before it is mixed in) |
| USB audio: a computer plays through the FM-1 | on unless `usb_audio_out = false` (needs the input too) | nothing: mixed after the app and after the recording's tap, at MASTER; `plat_usb_play_gain` (0 muted .. 4096, the default) for the app's own setting |
| USB MIDI after the USB audio interfaces, so macOS 13-15 show the audio device | on with the USB audio input, unless `usb_midi_last = false` | nothing |
| Velocity and pressure from the keys | `#define APP_TOUCH` in app.h | `touch_on`, `touch_poll`, `touch_keys`, `touch_vel`, `touch_pressure` (lib/touch.h) |
| WiFi: a station on the networks around, with lwIP's sockets | `wifi = true` (not with `ble`, yet), and `net = [...]` for the app's network code | `plat_wifi_on`, `plat_wifi_state`, `plat_wifi_scan`, `plat_wifi_found`, `plat_wifi_join`, `plat_wifi_saved`, `plat_wifi_forget`, `plat_net_task` |
| WiFi on fm1-base's own stack, beside Bluetooth: a WPA2 station, UDP (below) | `wifi_stack = "own"`, with `wifi` and `ble_stack = "own"` | the calls above but `plat_net_task`, and `plat_wifi_mode`, `plat_wifi_step`, `plat_wifi_found_ap`, `plat_wifi_join_ssid`, `plat_wifi_leave`; `plat_net_udp_open`, `plat_net_udp_send`, `plat_net_udp_close`, `plat_net_join` |
| The FM-1 as a Wi-Fi access point (MODE AP): a phone or a laptop joins it, gets an address, and Link and the app's UDP run over it | `wifi_ap = true`, with `wifi_stack = "own"` | `plat_wifi_mode(WIFI_MODE_AP)` / `WIFI_MODE_AP_MAN`, `plat_wifi_ap_set`, `plat_wifi_ap_set_channel`, `plat_wifi_ap_run`, `plat_wifi_ap_forget`, `plat_wifi_ap_state`, `plat_wifi_ap_name`, `plat_wifi_ap_channel`, `plat_wifi_ap_clients`, `plat_wifi_ap_client`, `plat_wifi_ap_start`, `plat_wifi_ap_stop` |
| Ableton Link: tempo, beat, start / stop with Live and the apps (**GPL-3.0-only**: LICENSING.md) | `link = true`, with `wifi_stack = "own"`, and `licence = "GPL-3.0-only"` | `plat_link_enable`, `plat_link_peers`, `plat_link_mpb`, `plat_link_beat_at`, `plat_link_time_at`, `plat_link_phase`, `plat_link_playing`, `plat_link_set_tempo`, `plat_link_set_playing`, `plat_link_now`, `plat_link_t24` |
| A USB network: the computer sees an Ethernet adapter on the cable, and Link and the app's UDP run over it while the Wi-Fi is OFF; in MODE JANK the computer joins the group's air | `usb_net = true`, with `wifi_stack = "own"` (with `usb_console` it takes the console's place when the app asks) | `plat_usb_net`, `plat_usb_net_addr`, `plat_usb_net_shared`, `plat_usb_net_present` |
| A page for Bluetooth MIDI devices: the scan while it's up, the list, SAVE to connect or let go, and what happened in words | `#define APP_BTDEV` in app.h, with `ble_central` | `btdev_page`, `btdev_event`, `btdev_word`, `btdev_found`, `btdev_choose`, `btdev_save`, `btdev_title` (lib/btdev.h) |
| USB audio at full level, MASTER for the speaker and headphones only | with the USB audio input | `plat_usb_audio_full` (the app's setting) |
| USB audio input of the app's own channels (stems: tracks, a bus), 2, 4 or 8 channels (24-bit up to 4, 16-bit at 8) | `usb_audio_in_channels = 4`; `#define APP_USB_CAPTURE` in app.h | `app_usb_capture` (the frames, while the computer records), `plat_usb_audio_rec` (it records: make the stems) |
| USB audio input on the computer's clock (resampled to its 44.1 kHz): one clock for a computer that monitors the input to its output | `usb_audio_in_host_clock = true` | nothing |
| USB audio output played as the computer sends it, nothing resampled: asynchronous, the computer sends at the FM-1's rate (explicit feedback) | `usb_audio_out_feedback = true` (not with the USB console, `FM1B_CDC`) | nothing |
| USB audio output in 24-bit too (the computer's 24 bits played whole) | `usb_audio_out_24bit = true` | nothing |
| USB audio input and output as two named devices on the computer (each on its own clock; MIDI apart), the input's channels named | `usb_audio_split = true`, `usb_audio_in_name`, `usb_audio_out_name`, `usb_audio_in_channel_names` (not with `FM1B_CDC`) | nothing |
| A new device to Windows when the USB audio descriptors change (it binds a device to its serial; the same 1209:0001 keeps the old binding) | `usb_serial = true` with any USB audio option or `usb_midi_last` / `usb_iad` off its default: the serial mixes in a digest of the configuration and `id_prefix` (still 24 hex digits, one per chip). With every option at its default the serial is the chip's alone, as before. Only with `usb_serial = true`: a firmware that turns on an option without it still shows Windows the same device, and `tools/build.py` prints a note saying so (no flag, nothing in the image changes) | nothing |
| The computer's USB audio as the app's input (a synth's external input), not mixed after it | `#define APP_USB_ROUTE` in app.h, with `usb_audio_out` | `plat_usb_audio_route` (on / off), `plat_usb_audio_in` (the frames, during `app_render`; the simulator's `usb_play FILE`) |
| USB audio's counters (packets, rings run dry or full, the feedback, the streams chosen) for the app's own page | `#define APP_USB_STATS` in app.h | `plat_usb_audio_stats` |
| The USB audio in the host simulator: a computer's recording and playing as WAV files (one clock) | nothing | the script's `usb_rec FILE`, `usb_recstop`, `usb_play FILE`, `usb_play off`; `expect usb_rec_frames` / `usb_play_frames` |
| Screen mirroring: the screen and panel live on a computer (web/mirror, a PNG with `tools/fm1_mirror.py`), the panel played from it | `mirror = true` | nothing; `APP_REDRAW` (what a slow link dropped, drawn again) or `APP_MIRROR_ROW` (sent again from the app's framebuffer), `APP_MIRROR_TEST` (a test session from the remote) |
| A microSD card and its files (a card mod: the [m-card](https://github.com/jvitkauskas/m-card) board on the FM-1; [docs/SD.md](docs/SD.md)) | `sd = true` | `plat_sd_start`, `plat_sd_state`, `plat_sd_what`, `plat_sd_info`; FatFs's `f_open`, `f_read`, `f_write`, `f_lseek`, `f_opendir` ... (`#include "fatfs/ff.h"`); raw sectors `plat_sd_read`, `plat_sd_write`; with `msc = true`, the card as a USB drive: `plat_sd_disk`, `plat_sd_disk_poll` |
| Backup and restore of the app's saved objects over USB, all or nothing (web/backup, `tools/fm1_backup.py`) | `backup = true` | app.h: `APP_BACKUP_OBJS`, `APP_BACKUP_MAGIC`, `APP_BACKUP_VERSION`, `APP_BACKUP_WHAT`; `app_backup_playing`, `_flush`, `_hold`, `_restored` |
| The companion services over USB: what the firmware is and has, the app's files and parameters, for a generic page or tool (docs/COMPANION.md, `tools/fm1_companion.py`) | `companion = true` | app.h: `APP_COMPANION_EXTRAS` (optional); files: `APP_FILES`, `app_file`, `app_file_read`, `_begin`, `_write`, `_commit`, `_delete`, `_busy` (`plat_file_*`: a file kept in the data area, A / B); parameters: `APP_PARAMS`, `app_param`, `app_param_group`, `app_param_get`, `_set` |
| The app's own commands over USB, in the update's framing, data pulled from the host | `#define APP_USB_CMD` in app.h | `app_usb_cmd`; `plat_host_read`, `plat_host_patience` |
| The USB host's device by name (its product string), for the app's own page | `#define APP_USB_HOST_NAME` in app.h, with `usb_host` | `plat_usb_host_name` |
| The second core: a worker for part of the render (how to use it: [docs/SECOND-CORE.md](docs/SECOND-CORE.md)) | `cpu2 = true`; `cpu2_fallback = true` for one core after a failure instead of a restart; `cpu2_stack` | `plat_cpu2_set(1)` in `app_init`; `plat_cpu2_run`, `plat_cpu2_wait` in the render; `plat_cpu2_sync`, `plat_core`; `plat_cpu2_gave_up`, `plat_cpu2_barred` |
| Lower case in the big fonts | `font_full = ["L"]` | the fonts as ever |
| The firmware as an `.rfm1` for host apps (RemoteFM1 for iOS), below | `tools/build.py APP_DIR --rfm1` | nothing |
| The browser emulator's own parts (`tools/build.py --web`): web/emu/parts, each file saying what it does; without any, the page and app.wasm are as before. One is on without asking: `resample`, the FM-1's 44.1 kHz played at the browser's rate (many computers run audio at 48 kHz), where the page takes parts (fm1-base's page and worklet) | `emu = ["name", ...]`, `"-resample"` to leave it out (or `FM1B_EMU="name ..."` for one build: those parts only) | nothing, unless a part says so |

Every firmware also counts each port's MIDI messages, in and out: `plat_midi_count(PORT_*, out)` for counters,
`plat_midi_ago` for activity lights.
And: `plat_midi_out_room(to)` (room in the out queues, each Bluetooth link's its own, for a sequencer's note-offs),
`plat_midi_in_from()` (where the last message in came from, as an out: for MIDI thru) and `plat_midi_out_link()` (a new
USB connection); `plat_store_size` and `plat_store_head` (an object whole or not at all; its header only); big data in
flash beyond the store with `plat_data*`, in the data area and two more windows (`PLAT_XDATA0`, `PLAT_XDATA1`), and a
third on request (`xdata2 = true`: `PLAT_XDATA2`, 0xFC000..0xFEFFF).

## Boards: the FM-1 and the SMK-37

A firmware builds for the M-VAVE FM-1 by default. `board = "smk37"` in fm1.toml, with `model = "pro"`, `"elite"` or
`"mke"`, builds the same app for the M-VAVE SMK-37 Pro, Elite or MKE-P37 (the same hardware under three names) on
felucca-bsp's `boards/smk37/` layer: 37 velocity keys, 16 pads, 8 encoders, 4 faders, two wheels, a sustain pedal,
the FM-1's screen, a 1 MiB flash with the stock firmware's protected windows kept, and the TRS jack as MIDI OUT.
`FM1B_BOARD=smk37 FM1B_MODEL=elite` in the environment do the same without editing fm1.toml. The outputs are
`NAME-smk37.fwsc` (Pro), `NAME-smk37-elite.fwsc` and `NAME-smk37-mke.fwsc`, their identities `SMK-37 Pro_`,
`SMK-37 Elite_` and `MKE-P37_` with id_prefix's digits (the FM-1's scheme: the stock updater takes each unit's own),
and the USB product string gets ` SMK-37` after it; firmware.json goes beside the FM-1's as
`firmware-smk37[-elite|-mke].json`, with the model's name and the board's flash parts. The installers take a package
for exactly the connected model (the identity's model: an FM-1 package is refused on an SMK-37, an Elite's on a Pro).
The FM-1 build is unchanged, byte for byte.

In the app, plat.h's FM-1 controls work as on the FM-1 (the middle 27 keys, the 14 functions on the SMK's buttons,
the seven knob roles on K1..K4 and K6..K8, a virtual MASTER on K5), and behind `PLAT_SMK37` it adds `B_KBANK`,
`B_FBANK`, `B_LEFT`, `B_RIGHT`, `plat_keys37` / `plat_key_vel`, `plat_pads` / `plat_pad_vel` / `plat_pad_press` /
`plat_pad_rgb`, `plat_fader`, `plat_wheel`, `plat_pedal`, `plat_master_set` and `TO_TRS`; the store's windows move
(`PLAT_DATA_*`, `PLAT_XDATA*`, `PLAT_GLOB`: an app's `APP_STORE_MAP` picks its offsets per board, as the template
does; `xdata2 = true` is the SMK's settings pair, 0xEB000..0xEDFFF), and so does the update's staging, where the
crash history and the debug stats live (`PLAT_STAGE_*`: 0xBB000..0xBFFFF). The host
simulator has the same, with script words for the keys, pads, faders, wheels and pedal (host/plat_host.c,
template/tests/smk37.txt).

**Status: blind.** The SMK layer is written from M. Geisler's analysis of the stock firmware
([fm1-to-smk37](https://github.com/genkigenki/fm1-to-smk37)) and follows Melodee's own SMK-37 port, which runs on an
Elite ([keremimo/melodee](https://github.com/keremimo/melodee)); this layer has not been confirmed on a unit yet.
Here the packages build, the flash map is checked against the protected windows (`tests/smk37_flash_test.c`) and the
simulator runs (`template/tests/smk37.txt`); the Pro and MKE-P37 packages are the same firmware under their model's
names. Not there yet: the
power-on LED sweep, WiFi's linker script (`wifi = true` is refused), the headphone switch (`headphones = true` is
refused), the dim lights at any brightness (`APP_DIM_LEVELS`), the codec measured.

## Bluetooth and WiFi

On JieLi's libraries a firmware has Bluetooth or WiFi, not both: each fills most of what the FM-1 has (the chip has
no external RAM), and together they don't fit. On fm1-base's own stacks it has both (below). WiFi, and Bluetooth on JieLi's stack, need JieLi's AC79 SDK (`$AC79_SDK`) for its
libraries. Bluetooth on fm1-base's own stack (`ble_stack = "own"`) links nothing of JieLi's, and neither does a
build without a radio. Every build still takes the three SDK files a package needs (LICENSING.md).

### Two Bluetooth stacks

By default (`ble = true`), Bluetooth runs on JieLi's binary libraries from the SDK, through a shim (`ble/`). With
`ble_stack = "own"` it runs instead on Henri David's stack from [Optimist](https://github.com/w0ts/optimist),
in `bt/` under MPL-2.0, with felucca-bsp's radio drivers. Nothing of JieLi's is linked, there is no shim and no
task, and the build checks it. The radio calibrates itself at every start, so an FM-1 whose stock calibration was
overwritten works the same. The own stack is smaller and does more:

- Bluetooth MIDI with a computer or a phone, as on JieLi's.
- With `ble_pairing = true` it pairs and encrypts the link (LE legacy pairing), and keeps the bond in `OBJ_BLE`.
  Without it a pairing is refused; macOS and iOS connect anyway.
- `ble_diag = false` leaves out the link layer's diagnostics (its counters and event rings: about 2.4 KB of RAM
  and some code; the radio log's `BT ll` line). They are kept by default.
- With `ble_midi_time = true` each message from Bluetooth comes with the time it was sent, from its BLE-MIDI
  timestamp (`plat_midi_in_t24`): the connection's bunching taken out, for an app that times a clock it follows
  itself. Without it the clock and transport are held to the sender's time (spaced as sent, up to 0.12 s later).
- With `ble_central = true` the FM-1 connects to Bluetooth MIDI devices, as on JieLi's. A device that asks for a
  code gets one on the FM-1's screen (`plat_ble_passkey`).
- With `bt_audio = true` it sends its sound to headphones and speakers (A2DP, SBC), beside Bluetooth MIDI on the
  one radio. While it streams, the FM-1's own output is muted. Four devices are remembered, the last one first, and
  `plat_bta_reconnect(0)` at power-on connects it again. `bt_log = true` adds the audio set-up's steps to the
  radio's log.

It was tried on one FM-1 with a Mac, an iPhone (GarageBand; Cubasis as host and as a peripheral with the code),
headphones (AIAIAI TMA-2) and a speaker (Anker SoundCore 2), MIDI and audio at once. Its limits:

- One Bluetooth MIDI link at a time: while the FM-1 is connected to a device, a computer can't connect to it
  (JieLi's keeps both).
- Audio reaches the ear 150-300 ms after a key (the device's own buffer): for listening, not for playing in time.
- After an abrupt drop, a speaker may not answer for a minute or two.
- Each firmware keeps its own keys. After switching firmware, forget the FM-1 on the phone or speaker and pair
  again.

`examples/ble_own` is the template on the own stack with every option. For how the stack works, see
[docs/bt/README.md](docs/bt/README.md).

### Turning Bluetooth on

1. In fm1.toml, `ble = true`. Add `ble_central = true` for the FM-1 to connect to MIDI devices too (a keyboard,
   a controller), beside a computer. For the own stack, add `ble_stack = "own"` and its options (above).
2. In app.h, give it a store object: `OBJ_BLE` in the app's object enum, and its offset in `APP_STORE_MAP` (the
   radio's address and pairing are kept there). On the own stack an app may keep them in its own saved data instead
   (a settings record of its own): `#define APP_BLE_STORE` and `app_ble_load` / `app_ble_save` (plat.h `struct
   plat_ble_rec`), and no `OBJ_BLE`.
3. In the app: MIDI goes out with `TO_BLE` and comes in on `PORT_BLE`, as USB's does. For a page of devices, add
   `#define APP_BTDEV` to app.h and use lib/btdev.h (the template's REC does).
4. With devices there are two links, the computer's and the device's. `TO_BLE` goes to both; `TO_BLE_HOST` or
   `TO_BLE_DEV` goes to one, each with its own queue, so a slow device never holds up the computer. Both come in on
   `PORT_BLE`, and `plat_midi_in_from()` says which. MIDI thru, with nothing sent back where it came from (a keyboard
   played through to a phone): after each `plat_midi_in`,
   `plat_midi_send(pkt, (TO_USB | TO_BLE) & ~plat_midi_in_from())`.

Bluetooth starts at every power-on, as on M-VAVE's firmware, unless the last Bluetooth run crashed. A firmware
that lets the player turn it off keeps that as a setting, calls `plat_ble_enable(0)` / `plat_ble_enable(1)` when it
changes, and tells the platform whether to start it at power-on with `APP_BLE_AT_BOOT` in app.h (an expression,
e.g. `(set.bluetooth != 0)`). Off ends every link and stops advertising and scanning: the radio is quiet. Its manual
should say where the setting is (the template's: for details, see template/docs/MANUAL.md).
`tools/build.py --no-ble` builds the same firmware without Bluetooth (NAME-usb.fwsc).

### Turning WiFi on

1. In fm1.toml, `wifi = true` (and not `ble`). Leave USB audio out (`usb_audio_in = false`, `usb_audio_out =
   false`): WiFi needs its RAM.
2. In app.h, two store objects: `OBJ_BLE` (the radio's address and calibration) and `OBJ_WIFI` (the networks
   kept), with their offsets in `APP_STORE_MAP`; and a smaller canvas, `#define APP_CANVAS_PX (240u * 48u)` (draw
   the screen in strips 48 rows high or less).
3. The app's network code goes in its own files, listed in fm1.toml's `net = [...]`: they're built as the SDK
   builds code that talks lwIP, and include `lwip/sockets.h`. That code runs in a task of its own
   (`plat_net_task`): a socket call waits, and the main loop must not.
4. In the app: `plat_wifi_on(1)` turns it on; it joins the networks it joined before (six, the most recent first).
   `plat_wifi_scan` and `plat_wifi_found` list the networks around, `plat_wifi_join` joins one (kept once joined),
   `plat_wifi_state` and `plat_wifi_ip` say how far it got. Passwords come over USB:
   `tools/fm1_remote.py wifi join SSID PASSWORD` (or typed on the keys: Radio has a page for it).

For a working example, see `examples/wifi`; for a whole firmware, fm1-radio.

### WiFi on the own stack, and Ableton Link

With `wifi_stack = "own"` (and `ble = true`, `ble_stack = "own"`) WiFi runs on fm1-base's own stack (`wifi/`,
`device/wifi_own.c`, from Optimist), beside Bluetooth, on the radio the own Bluetooth stack starts: nothing of JieLi's
linked, no lwIP, no task. It is a WPA2-PSK station (CCMP, the MAC's) with a small IP layer: ARP, DHCP, IGMP and UDP
(up to four ports, one multicast group), no TCP and no DNS. Everything runs from the main loop, a small step a pass.

1. In fm1.toml: `ble = true`, `ble_stack = "own"`, `wifi = true`, `wifi_stack = "own"`; `link = true` for Ableton
   Link (and then `licence = "GPL-3.0-only"`).
2. In app.h: `OBJ_BLE` and `OBJ_WIFI` (the networks kept: four, their SSID and the WPA2 key made from the password,
   never the password; the mode), or the app's own record of them (`APP_WIFI_STORE`, plat.h).
3. In the app: `plat_wifi_mode(WIFI_MODE_AUTO)` (or `plat_wifi_on(1)`) joins the best network kept that it hears,
   at the start and whenever none is joined; `WIFI_MODE_MAN` joins when asked (`plat_wifi_join`,
   `plat_wifi_join_ssid`). `plat_wifi_step` and `plat_wifi_fail` say how far it got and why not, `plat_wifi_found_ap`
   lists what a scan heard (`plat_wifi_scan`, or `plat_wifi_scanning` while a list is on screen). A network that goes
   (nothing heard for 8 s) is NETWORK LOST, and AUTO looks again. Passwords come over USB as for JieLi's WiFi
   (`tools/fm1_remote.py wifi join SSID PASSWORD`) or from the app's own page.
4. The app's datagrams: `plat_net_udp_open(port, rx, ctx)`, `plat_net_udp_send`, `plat_net_join(group)`; each one
   arrives with its time (`plat_wifi_us`).
5. Link (`link = true`): `plat_link_enable(1)`, then the session's tempo, beat and start / stop at any time (Link's
   clock, `plat_link_now`; `plat_link_t24` turns a time into a `plat_ticks24` value for the tick or the render).
6. MODE AP (`wifi_ap = true`): the FM-1 is the access point, where there is no router (on stage, a phone with Ableton
   Note). `plat_wifi_ap_set(name, len, password)` makes the WPA2 key (len 0: the name FM1- and the last four digits
   of the radio's address) and keeps it with the networks. With none typed, the access point uses a password made
   for that FM-1 at random and kept, which the app shows (`plat_wifi_ap_default_key`).
   `plat_wifi_mode(WIFI_MODE_AP)` runs the access point from power-on, `WIFI_MODE_AP_MAN` only once
   `plat_wifi_ap_run(1)` starts it. Up to four
   clients (WPA2-PSK, CCMP at their own key in the MAC), DHCP on 192.168.4.0/24 (the FM-1 is 192.168.4.1, which
   answers a ping), Link and the app's ports as on a network joined; `plat_wifi_ap_clients` counts the clients. The
   station rests meanwhile. No web server, no internet behind it.

For a working example, see `examples/link` (GPL-3.0-only: it uses Link); its host test runs it on the simulator's
own network (`host/wifi_air.c`: an access point, DHCP, a Link peer, all in the process; with `wifi_ap` a client of
the FM-1's own access point, `host/wifi_air_client.c`, as in `tests/wifi/link_ap`). On an FM-1 the station has
joined a network, got its address and synced with Live in Optimist's firmware, and MODE AP has had an iPhone with
Ableton Note join it (the 4-way handshake, DHCP, data both ways, one Link peer) (docs/wifi/README.md).

### What each costs

The FM-1 has a 581 KB app slot in the flash, 96 KB of RAM for `.data` and `.bss` (128 KB in a WiFi build), and a
336 KB pool of RAM for big buffers (304 KB in a WiFi build). With `ram_layout = "packed"` in fm1.toml
(`device/app_packed.ld`) the RAM code, `.data` and `.bss` and the pool share one budget of 464 KB instead, packed from
its bottom, 8 KB kept spare (and `main_stack` / `irq_stack` may give it the stacks' unused part). Measured on the
template (October 2026), in KB:

| | Flash | RAM | Pool |
| --- | --- | --- | --- |
| The template without a radio (`--no-ble`) | 77 | 27 | 68 |
| Bluetooth MIDI with a computer (`ble`) | + 124 | + 45 | + 24 |
| Bluetooth MIDI devices too (`ble_central`) | + 8 | + 1 | 0 |
| Bluetooth MIDI with a computer on the own stack (`ble_stack = "own"`) | + 41 to 46 | + 10 | + 1 |
| Pairing, devices and Bluetooth audio too (`ble_pairing`, `ble_central`, `bt_audio`) | + 57 to 62 | + 8 | + 30 |
| WiFi (`wifi`, from fm1-radio's measurements) | + about 300 | + about 100 | + about 276 |
| WiFi on the own stack (`wifi_stack = "own"`: the station, the IP layer, the manager), on the own Bluetooth stack | + 18.6 | + 3.8 | 0 |
| Ableton Link too (`link`) | + 8.8 | + 1.8 | 0 |
| MODE AP too (`wifi_ap`: the access point, its authenticator and DHCP server) | + 6.4 | 0 | + 1.7 |

- Bluetooth: JieLi's BT controller and stack (the flash), its 24 KB heap and their tables (the RAM), three task
  stacks of 8 KB (the pool). The template with Bluetooth and devices is 214 KB of flash, 75 of 96 KB of RAM: room
  for a big app (CTL-1, with a General MIDI synth, is 491 KB).
- The own stack: the template with Bluetooth MIDI alone is 118 to 123 KB of flash, 37 KB of RAM and 69 KB of pool;
  with pairing, devices and audio, 180 KB, 45 KB and 99 KB. On a big app the
  difference shows: LOOM-8 on JieLi's stack is 506 KB of flash, 88 KB of RAM and 327 KB of pool; on the own stack
  with MIDI alone, 454 KB, 68 KB and 318 KB; with pairing, devices, audio and its pages for them, 512 KB, 91 KB and
  328 KB.
- WiFi: JieLi's driver (146 KB), the WPA supplicant (77 KB), lwIP (51 KB), the radio layer, crypto and the shim
  (25 KB) in the flash; the driver's buffers, lwIP, the shim's task table and 24 KB of the heap (about 100 KB) in
  the RAM; the rest of the heap (248 KB) and lwIP's packet buffers (28 KB) in the pool. The heap, 272 KB, holds the
  WiFi library's own buffers (about 60 KB) and its tasks' stacks (4 to 8 KB each, by task, as a task starts: about
  6), and what is left is the app's (`malloc`; fm1-radio's HE-AAC player and HTTPS stream peak at 256 KB of it).
  That leaves an app about 170 KB of flash and a few KB of RAM.
  WiFi calibrates its radio at every start (a kept calibration was Bluetooth's, which the access point could not
  hear). `examples/wifi` is 420 KB of
  flash, 119 of 128 KB of RAM and 299 of 304 KB of pool; fm1-radio (MP3 and HE-AAC decoders, HTTPS) is
  576 KB, 127 KB and 300 KB.
- The own WiFi stack (measured on `examples/link`, October 2026): the example with Link is 139 KB of flash and
  29 KB of RAM; it keeps the RAM layout of a build without WiFi, its two frame buffers (1.6 KB) in main RAM below
  0x01C20000 (the build checks: the radio's DMA does not reach above).
- In a WiFi build, fm1-base's large font (the splash's name, the panel's screens) can go too:
  `#define APP_BIG_FONT FONT_M` in app.h saves 20 KB of flash.
- An app with fonts of its own can give them to fm1-base's screens (crash, safe mode, update, restore,
  calibration, the splash): `#define APP_SYS_TEXT` in app.h and its `app_sys_h`, `app_sys_w`, `app_sys_text`
  (`device/sys_text.c`); fm1-base's faces are then left out (LOOM-8: 18 KB).

### A bigger app slot

When 581 KB isn't enough, give the app area a later end with `app_end` in fm1.toml (a 4 KiB boundary from 0x93000 up
to 0xE0000). The app area is then [0x4000, app_end) and app.bin may be app_end − 0x5044 bytes long: 0xCE000 gives
823,228 B. What lies above the app area moves with it:

- The data area starts at app_end when that is above 0x97000 (`PLAT_DATA_LO`). `PLAT_XDATA0` is what is left of
  [0x93000, 0x97000) above app_end, and it is gone from 0x97000 on.
- The store's objects (`APP_STORE_MAP`), its pool (`APP_STORE_POOL_BASE`) and the resource region (`APP_RES_BASE`)
  must lie at or above `PLAT_DATA_LO`, or at Felucca's pairs at 0xFC000 and 0xE5000. The build stops when they don't.
- The package's update loader writes the whole bigger area.

Changing app_end from one release to the next moves these too. An install of the bigger slot writes code over what
the app kept below the new end (saves, `PLAT_XDATA0`, its data), before the new app runs, so it can't carry them
over: give them places above the new end, and expect saves that were below it to start from their defaults.

Another firmware may have kept data where your app now keeps its own. Use `app_clear_end` (above app_end) to erase
[app_end, app_clear_end) whenever your package is installed over an app with a smaller area. The store's records
tell its own objects apart without it, but raw data in `plat_data*` sectors doesn't.

Going the other way, every fm1-base update loader compares the installed app's area with its own before it writes,
and erases the old app's code above its own end. Loaders from fm1-base before this, Felucca's and M-VAVE's don't, so
after them that code stays in the next app's `PLAT_XDATA0` and data area until it is overwritten.

m-bootloader's MIDI mode (its recovery menu, or by itself when a firmware won't start) installs a package without
running the package's loader: it writes flash.bin's whole length, [0x4000, app_end), so a bigger slot installs that
way too. It doesn't compare slots or erase up to `app_clear_end`, so after it, the old code above a smaller app's end
stays as it does after the loaders above. It doesn't write the resource region either; the installer sends that to
the running firmware afterwards.

## Development over USB

`tools/fm1_remote.py` drives an FM-1 running any fm1-base firmware as a player would: buttons, keys, encoders,
MASTER, and reads back what the screen says (the screen reader's channel), the last crash and the radio's log; with
WiFi, it turns it on and off, joins networks and reads its state (`wifi ...`).
For example, `tools/fm1_remote.py listen tap REC wait 3000 screen log`.
It finds the FM-1 as the web pages do (`tools/fm1ports.py`, the same rules as `web/fm1ports.js`): a port with an
FM-1's usual name, or else one that answers the screen reader's HELLO, whatever it is called; `--port NAME` picks one.
`tools/fm1_install.py`, `fm1_backup.py`, `fm1_mirror.py` and `fm1_debug.py` find it the same way.

The site's installer page (`tools/make_site.py`, from `web/installer.html`) reads the same crash record and log in
Chrome or Edge: "Report a problem" shows them, ready to copy, so a player can send them without Python. The record
survives a restart, not switching off.

The pages find the FM-1 with `web/fm1ports.js`, under any port name: a port with one of the FM-1's usual names, one
the player picked (Try), or one that answers the screen reader's HELLO, which every fm1-base firmware does. Only the
HELLO goes to other ports, three times: its ID, 7D, is the one for non-commercial use, which other gear ignores.
The [FM-1 Screen Reader](https://github.com/charlesvestal/fm1-reader)'s page uses the same file, as a copy.

The screen reader's firmware side lives here too: `device/announce.c` and `tools/gen_words.py` (MPL-2.0, like the
rest; see LICENSING.md) are the one copy. fm1-reader keeps the page, the voice, the protocol (its PROTOCOL.md), the audit and the skill, and its
`tools/sync_announce.sh` copies these two files into the firmwares not on fm1-base.

## .rfm1: your firmware in host apps

An `.rfm1` file is your firmware built to run inside an app instead of on the FM-1: RemoteFM1 for iOS first, as
an instrument or an AUv3. It is the host simulator compiled to WebAssembly, the same app as on the FM-1, with a
manifest (name, version, licence, the source at its commit), your credits and the licence texts. Users download it
from your release and put it in the app's firmware folder. The format is RemoteFM1IOS's
[docs/RFM1-FORMAT.md](https://github.com/Quixotic7/RemoteFM1IOS/blob/main/docs/RFM1-FORMAT.md).

    tools/build.py APP_DIR --rfm1                    # APP_DIR/build/rfm1/ID-dev+COMMIT.rfm1 (emcc, as --web)
    tools/build.py APP_DIR --rfm1 --release X.Y      # APP_DIR/build/NAME-X.Y.rfm1, beside NAME-X.Y.fwsc

The ID is fm1.toml's `name` in lower case. Without `--release` the version is `dev+` and the app repository's commit.
The template's release workflow builds the release's `.rfm1` and attests it with the package.
The manifest's `source_url` is fm1.toml's `repo` at that commit, so commit (and push) what you build. Its `license`
is fm1.toml's `licence`, and its authors are `authors = ["..."]` or the repository's first author. The memory is fixed
at 8 MiB (`rfm1_memory_mib`, at most 32). The build checks the module against the format before it writes the file.

In the app, the panel, screen, LEDs, sound, MIDI both ways, velocity and pressure (`APP_TOUCH`) and the screen
reader (over SysEx) work as in the browser emulator. Saved objects and the data area are kept by the app with its
state. There is no radio, no USB host and no environment (`getenv` returns nothing). `tests/rfm1_test.mjs FILE`
drives a file as a host app does.

## firmware.json: your firmware in hubs

Every build writes `firmware.json`, a description of the firmware for the places that list and install FM-1
firmwares (The Firmware Hub, RemoteFM1, M-Flasher): its name, author, licence, a paragraph on it, tags, the install
page, and the hardware it needs (the flash parts it saves to, the parts the build has, such as Bluetooth MIDI or USB
audio). It comes from fm1.toml (`author`, `description`, `tags`, `install`, `site`, with the site's `tagline`, `repo`,
`licence` and `credits`) and lands in `APP_DIR/build/` and, for an app in `app/`, at the repository's root, to commit.
The format, its fields and its vocabularies are in [docs/FIRMWARE-JSON.md](docs/FIRMWARE-JSON.md).

## Moving a Felucca-based firmware here

A Felucca-based firmware (GPL-3.0) can move onto fm1-base and felucca-bsp and keep its licence: their MPL-2.0 files
may be part of a GPL work, and stay MPL-2.0 file by file. It then has the platform's parts and fixes with every other
firmware, instead of its own copy of Felucca. `skill/felucca-to-fm1-base/` is a Claude skill that walks through the
move: the inventory (what is platform, what is the app), what fm1-base needs, the port, the checks (the app's
scenarios compared byte for byte with the old simulator's, then the FM-1), and the licensing files. It never changes
the firmware's licence: it asks. Relicensing to MPL-2.0 is needed only to link JieLi's Bluetooth or WiFi libraries;
`skill/felucca-to-fm1-base/RULES.md` has what it takes (`tools/provenance.py` finds Felucca's lines and whose they
are). To move a firmware with Claude Code, run this from inside its repository (Node.js's `npx` fetches the skill
into the project):

    npx degit --force charlesvestal/fm1-base/skill/felucca-to-fm1-base .claude/skills/felucca-to-fm1-base && claude "Move this firmware onto fm1-base with the felucca-to-fm1-base skill"

Claude starts with the inventory and shows it before changing anything. To have the skill in every project instead,
fetch it to `~/.claude/skills/felucca-to-fm1-base`. It reads as plain instructions too, without Claude.

#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (C) 2026 Charles Vestal
# Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments
# Copyright (C) 2026 Henri David
"""Build an fm1-base firmware: the app, the update loader (felucca-bsp's) and an installable .fwsc package.

  tools/build.py APP_DIR [--release X.Y[.Z][-suffix]] [--no-ble]
  tools/build.py APP_DIR --host        the host simulator instead: APP_DIR/build/host/NAME_host (cc, no toolchain)
  tools/build.py APP_DIR --web         the browser emulator instead: APP_DIR/build/emu/ (zig cc, the Zig
                                       tools/setup_toolchain.sh pins); the page is the simulator alone (panel, screen, sound, screen reader), for a site to link or frame;
                                       an app may bring its own (APP_DIR/web/emu/index.html, worklet.js)
  tools/build.py APP_DIR --rfm1        the app as an .rfm1 instead: APP_DIR/build/rfm1/ID-dev+COMMIT.rfm1 (zig cc), the
                                       host simulator in WebAssembly for host apps (RemoteFM1 for iOS: RemoteFM1IOS's
                                       docs/RFM1-FORMAT.md); host/rfm1.c, tools/rfm1_pack.py. With --release X.Y:
                                       APP_DIR/build/NAME-X.Y.rfm1, beside the release's package

APP_DIR holds the app (app.h, app.c, its sources) and its fm1.toml:
  name = "TEMPLATE"          the build's file names (lower case)
  id_prefix = "FM-1_0"       package identity: dev builds are the prefix + "00", releases the prefix + XXYYZZ
  usb_manufacturer = "..."   the USB names (felucca-bsp FELUCCA_USB_MANUFACTURER / FELUCCA_USB_PRODUCT)
  usb_product = "..."
  usb_serial = true          a USB serial number from the FM-1's chip ID (felucca-bsp FELUCCA_USB_SERIAL_FN): a computer then tells
                             FM-1s apart whichever port they are in (without one, macOS's MIDI setup names a device by its port).
                             With any USB audio option (usb_audio_*, usb_midi_last, usb_iad) off its default, a digest of the
                             configuration and id_prefix is mixed into it (FM1B_USB_SERIAL_MIX; usb_serial_mix below), so Windows
                             sees a new device when the descriptors change; with all at their defaults, the chip's alone as before
                             That is only with usb_serial = true: a firmware that turns on a USB audio option without it still
                             shows Windows the same device (build.py prints a note for it, usb_serial_note, and changes nothing)
  usb_name_fn = "fn"         the name of the app's function `const char *fn(void)` the USB product name is asked of each time a
                             host reads it (FELUCCA_USB_NAME_FN; usb_product is the fallback, the audio devices' names follow it
                             unless usb_audio_in_name / usb_audio_out_name are set): a name with something of this FM-1 in it
                             (plat.h plat_dev_id, plat_dev_name: "FM1-XXXX"); the manufacturer stays usb_manufacturer's
  o2 = ["dsp/engine.c"]      separate units compiled at -O2 (the app's DSP), relative to APP_DIR (globs too); each with
                             its own directory on the include path
  unity_opt = "z"            the unity build (the platform, the app but its o2 units) at -Oz instead of -Os: smaller,
                             a little slower (what runs in the audio interrupt outside the o2 units, too)
  os = ["ui/*.c"]            of the o2 units, those the firmware compiles at -Os instead (globs too; each must name
                             some o2 unit): code off the audio path, smaller in flash. The host and browser builds
                             keep them at -O2
  o2_cflags = ["-DX=1"]      more flags for those; o2_include = ["lib/prefix.h"]: a header included first in each
  include = ["dsp/lib"]      more include directories, relative to APP_DIR
  device_include = ["inc"]   include directories for the firmware only (headers the toolchain lacks)
  mmio_skip = ["dsp/lib/"]   paths whose numbers are not addresses (a library's tables): the register check skips
                             its address literals there (still checks casts, asm and register macros)
  rom_check_skip = ["pv_log2"]   functions whose constants only look like ROM addresses (0xFFC00000..): the check
                             that nothing calls or loads the chip ROM skips them
  mul64_check_skip = ["mul_f256"]   functions the note on inlined 64-bit multiplies beside loads leaves out
                             (felucca-bsp docs/CPU.md; the compiler runtime's __* are left out anyway)
  web_cflags = ["-mX"]       more zig cc flags for the emulator, compiling and linking (wasm32-wasi: Lua's setjmp,
                             for one, is wasm exception handling, -mllvm -wasm-enable-sjlj)
  web = ["build/web/*.c"]    units for the browser's emulator only (relative to APP_DIR, globs too): what the device
                             loads at run time, linked in (fm1-ripple's currents)
  web_link = ["build/web/*.a"]   archives linked into the browser's emulator as they are (relative to APP_DIR, globs
                             too): what a firmware builds for it itself, for wasm32-wasi (zig cc or zig c++)
  vendored = ["third_party/"]   other people's libraries, compiled for the FM-1 with their machine-specific code off
                             by flags: the register check skips them entirely (it reads the text: x86 asm behind
                             an #if would fail it)
  rfm1_memory_mib = 8        the .rfm1's fixed memory (MiB, 1..32; default 8)
  authors = ["Name"]         the .rfm1 manifest's authors (default: author, below, else the app repository's first
                             commit's author)
  words = "words.tsv"        the screen reader's words (fm1-reader), relative to APP_DIR
  font_full = ["L"]          font roles with lower case too (by default M and L have capitals and digits only)
  font_trim = true           each glyph stored as its lit box only (tools/gen_font.py FM1_FONT_TRIM): the same
                             pixels drawn, the fonts about 55 % smaller in flash
  font_pack = true           (with font_trim) each glyph's alphas Huffman-coded too (FM1_FONT_PACK), decoded as
                             device/gfx.c draws: the same pixels, Barlow's faces about a third smaller again; text
                             then costs about 3x the instructions, which app.h's APP_FONT_CACHE gives back: that many
                             bytes of RAM (e.g. 6144u, at least the header's FONT_BOX_MAX) keep the glyphs drawn lately
                             decoded, APP_FONT_CACHE_BITS (default 7) the log2 of its slots, 6 B each
  ble_stack_kb = 6           the Bluetooth tasks' stacks, KB each (default 8: three of them, in the pool; radio.c
                             logs each one's deepest, "stacks", 10 s after Bluetooth is ready and as they grow)
  ble_heap_kb = 16           its heap, KB (default 24, in RAM; the same log line's "heap": its most ever)
  ble_trim = true            Bluetooth as a MIDI peripheral only: JieLi's central, classic and test code cut (flash and
                             RAM: Melodee's measure ~18 KB and ~4 KB); not with ble_central
  ble_no_pairing = true      with ble_trim: no pairing or encryption either (~19 KB more flash; iOS and macOS connect)
  ble_central = true         and the FM-1 connects to Bluetooth MIDI devices too (FM1B_BLE_CENTRAL), beside a computer;
                             with ble_stack = "own", 3: without pairing (no bonds, no passkey: smaller)
  bt_audio_mem = "app"       with bt_audio: its audio packets' queue and the receptions' ring (17.7 KB) lent by the app
                             while an AUDIO mode is on, not static RAM (FM1B_BTA_MEM; plat.h plat_bta_mem): an app
                             whose arena gets them back while Bluetooth audio is off. Default "static"
  bt_audio_jobs = true       with bt_audio and cpu2: the app runs the stream's SBC frames as render jobs (plat.h plat_bta_job*,
                             FM1B_BTA_JOBS): 1,280 B more pool for the two kept frames. Off by default: the feed
                             encodes them, and the calls do nothing. Not with cpu2_fallback
  bt_audio_buffer = 12       with bt_audio: packets (8.7 ms each, 24 at most) held back when the stream starts, then sent
                             evenly, so a render that falls behind for a moment leaves no gap in the headphones (FM1B_BTA_BUFFER,
                             bt/br/bt_pace.c). It adds that much latency and no RAM. Off (0) by default
  bt_audio_sim = true        with bt_audio: the host simulator and the browser emulator built with FM1B_BT_AUDIO, on
                             fm1-base's stand-in for plat_bta_* (the script's "bta add NAME"); off by default, so an
                             app keeps its own stand-in there (without FM1B_BT_AUDIO)
  usb_audio_in = true        the FM-1 recordable over USB (FM1B_UAC; the default: true)
  usb_audio_mem = "app"      the USB audio rings (in and out, 16 KB) lent by the app only while the computer streams, not
                             static RAM (FM1B_UAC_MEM; plat.h plat_usb_audio_mem); "static" (the default)
  usb_audio_out = true       a computer plays through the FM-1 over USB (FM1B_UAC_OUT; the default: true)
  usb_audio_channels = 10    the USB audio input's channels, 4, 6, 8 or 10 (the default 2: the master alone): the master on 1 and
                             2, the app's own on 3..N (FM1B_UAC_CH: plat_usb_ch in plat.h; felucca-bsp FELUCCA_UAC_CH).
                             44.1 kHz only; the ring takes 2 N bytes a frame (768 frames with FM1B_UAC_DEEP: 15 KB at 10)
  usb_audio_first = true     the USB audio streaming interfaces listed first in the audio control collection
                             (felucca-bsp FELUCCA_UAC_AS_FIRST, from Felucca 1.5.1): macOS then shows the FM-1 as an audio
                             device beside its MIDI; bcdDevice +0.08 (a changed device to the computer). Not enough
                             for macOS 13-15 (fm1-loom#7, Felucca #67): usb_midi_last is; with it this changes nothing
  usb_midi_last = false      the USB MIDI interface after the audio streaming ones (felucca-bsp FELUCCA_UAC_MIDI_LAST;
                             the default: true with usb_audio_in, false with usb_audio_split, which has its own interface order): audio control, audio in, audio out, MIDI, and the
                             audio control collection in that order. macOS 13-15 show no USB audio device while MIDI is
                             interface 1, between audio control and audio streaming (bisected by darosh on macOS 15.8.1);
                             bcdDevice +0.80 (felucca-bsp's FELUCCA_UAC_MIDI_LAST=1; 2: +1.00). false: the order of fm1-base before 2026-10-31 (MIDI interface 1).
                             2: MIDI left out of the collection too (a test build: no USB MIDI on Linux)
  usb_iad = true             without the USB console, an interface association descriptor over the audio function, the
                             device then misc / IAD (felucca-bsp FELUCCA_UAC_IAD; the default: false; not with usb_audio_split); bcdDevice +2.00
  usb_audio_in_channels = 4  the USB audio input's channels, 2, 4 or 8, the app filling every one (FM1B_UAC_CH, FM1B_UAC_CAPTURE:
                             app.h APP_USB_CAPTURE, plat.h); 24-bit up to 4, 16-bit at 8 (6 is not offered: the bsp refuses capture with 6). bcdDevice
                             +10.00 (2 channels), +20.00 (4) or +30.00 (8), +80.00 with 24-bit. Not with usb_audio_channels
  usb_audio_in_host_clock = true   the USB audio input on the computer's clock (FM1B_UAC_HOST_CLOCK: felucca-bsp's
                             FELUCCA_UAC_HOST_CLOCK): resampled to exactly 44.1 kHz, the plain packet pattern, a
                             synchronous endpoint, for a computer that monitors the input to its output (one clock)
  usb_audio_out_feedback = true   the USB audio output asynchronous (FM1B_UAC_OUT_FEEDBACK: felucca-bsp's
                             FELUCCA_UAC_OUT_FEEDBACK): the computer sends at the FM-1's own rate, which an explicit
                             feedback endpoint (EP3 IN) tells it, and the FM-1 plays the samples as sent, none
                             resampled (adaptive otherwise: resampled to the FM-1's clock); not with FM1B_CDC (EP3)
  usb_audio_out_24bit = true the USB audio output in 24-bit too (FM1B_UAC_OUT_24: a second alt setting, 16-bit stays):
                             the computer's 24 bits reach the app's render whole
  usb_audio_split = true     the USB audio input and output as two audio functions of their own (FM1B_UAC_SPLIT:
                             felucca-bsp's FELUCCA_UAC_SPLIT): a computer lists two devices, each on its own clock, and
                             MIDI's audio control holds MIDI alone; not with FM1B_CDC; bcdDevice +0.02 (and +0.08). With
                             it, their names:
  usb_audio_in_name = "..."  (FELUCCA_UAC_IN_NAME, default the usb_product + " In"), usb_audio_out_name (" Out"), and
  usb_audio_in_channel_names = ["CH1", ...]   the input's channels', one a channel (FELUCCA_UAC_CH_NAMES); ASCII, 31
                             characters at most each
  usb_console = true         a USB serial console beside USB MIDI (FM1B_CDC: felucca-bsp's CDC-ACM function, device/
                             console.c): the app's text over plat_console_* (plat.h); FM1B_CDC=0 / 1 in the
                             environment over it
  midi_stamp = true          MIDI in from USB and the TRS jack stamped where it lands (FM1B_MIDI_STAMP: felucca-bsp's
                             FELUCCA_MIDI_STAMP, usb_midi_peek and midi_uart.c's uart_midi_peek from TIMER5's 10 kHz
                             tick, the render's ticks too): plat_midi_in_t24 within 0.05 ms of the arrival (half a
                             TIMER5 tick: input_hz) instead of when the app read it; off by default; FM1B_MIDI_STAMP=0 /
                             1 in the environment over it
  crash_history = true       the crash records kept in flash across power-offs (FM1B_CRASHLOG: device/crashlog.c, the
                             update's staging area's 0xE2000..0xE3FFF, which an install erases; read with F0 7D 4C 48 F7,
                             tools/fm1_remote.py crashes), and each stack's room at a crash (stacks.c: plat_stack_left;
                             the stacks painted at every start); off by default
  debug_stats = true         and the debug stats (FM1B_DBGSTATS: device/dbgstats.c, a snapshot every 5 minutes while the
                             app has plat_stats_enable on, and one at each crash, in the staging's last sector
                             0xE4000..0xE4EFF; F0 7D 4C 53 F7, fm1_remote.py stats); with the crash history
  usb_host = true            the USB port as a MIDI host when the app asks (FM1B_USB_HOST: felucca-bsp's
                             FELUCCA_USB_HOST, docs/USB_HOST.md; plat_usb_host in plat.h): a USB-MIDI controller or
                             synth, directly or behind one powered hub (the FM-1 gives no power). Boot is a device
  conf_gen = "x.py args"     a script of the app (cwd APP_DIR) whose output, fm1.toml lines (ble = false), replaces the
                             file's own before the build: a setting the app's configuration chooses
  app_end = 0xCE000          a bigger app slot (FM1B_APP_END; FM1B_APP_END=0x... in the environment for one build): the
                             app area [0x4000, app_end) instead of [0x4000, 0x93000), on a 4 KiB boundary up to 0xE0000
                             (app.bin up to app_end - 0x5044 B); the code may then reach past the old end, plat.h's data
                             area starts at app_end when that is above 0x97000 (PLAT_DATA_LO), XDATA0 is what is left of
                             [0x93000, 0x97000) above it, the store (APP_STORE_MAP, the pool) and APP_RES_BASE stay at
                             or above PLAT_DATA_LO (checked here), and the update loader (felucca-bsp's, FL_APP_END)
                             writes the bigger area. Every loader, with app_end or without, compares slots before an
                             install (LDR_SLOT_SWITCH): over an app whose area ends higher, that app's code above this
                             one's end is erased first (it would read as this app's data). An app whose app_end grows
                             loses what it kept below the new end (the install writes code there): README.md, "A bigger
                             app slot", also for m-bootloader's MIDI mode, which writes the area without the loader
  app_clear_end = 0xDA000    with app_end only: what an install over an app with a smaller slot erases first, [app_end,
                             app_clear_end) (the data the other app kept where this one keeps its own)
  app_steps = [[0x93000, 0, 0x93000], [0xB5000, 3, 0xD8000], [0xCE000, 1, 0xDA000]]
                             with app_end: every end the app may have been installed with, each [end, step, R] (R: the
                             top of what that step keeps elsewhere than the first, normal one); the loader then uses one
                             rule for every pair instead of app_clear_end: another step's app before, [app_end, max(R_old,
                             R)) erased; another build of its own step, only its longer code's tail; an end not listed,
                             [app_end, app_clear_top) (felucca-bsp ldr_core.c LDR_STEPS)
  app_clear_top = 0xDA000    with app_steps: no switch clears at or past it
  mirror = true              the screen and panel mirrored over USB (FM1B_MIRROR: device/mirror.c; web/mirror/,
                             tools/fm1_mirror.py), the panel played from the host; FM1B_MIRROR=1 in the environment
                             builds it in whatever fm1.toml says (an app's demo build), FM1B_POOL_SPARE=N the
                             spare the build insists on (8192 B of the pool; of the SRAM with ram_layout =
                             "packed"; 2048 B of the pool with WiFi; a demo build may spend it)
  pool_spare = 2048          the spare this app's builds insist on (8192 B, of the SRAM with ram_layout = "packed": the
                             margin for what comes next; an app that spent it on purpose says how much it keeps)
  msc = true                 disk mode: the FM-1 as a USB drive of the app's blocks (FM1B_MSC: device/msc.c, plat_disk_* in
                             plat.h; felucca-bsp usb.c FELUCCA_MSC), no USB MIDI or audio meanwhile
  sd = true                  a microSD card and its files (FM1B_SD: device/sd.c, lib/sd_fs.c, FatFs in lib/fatfs; plat_sd_* in
                             plat.h; felucca-bsp's fm1_sd_hw.h): a card mod, the m-card board on the FM-1 (docs/SD.md)
  usb_drive = true           with sd: a USB stick or card reader as the card when the app selects it (FM1B_USB_DRIVE:
                             device/usbdisk.c, device/drive.c, plat_drive_* in plat.h; felucca-bsp's mass-storage host,
                             FELUCCA_USB_HOST_MSC); brings usb_host
  card_samples = true        with sd: card samples (FM1B_CARDS: lib/cards, docs/CARD-SAMPLES.md): every WAV in a folder
                             on the card by name, a table of which file each number holds, each number's start in the
                             app's flash windows, the rest streamed; long files packed in the background. Its own files
                             in /FM1/ and id_prefix on the card
  card_bg = true             with card_samples: a sample taken while others play, in steps (CS_BG: cse_load_bg); off by
                             default until its stalls are measured
  card_samples_dir = "/x"    with card_samples: the user's folder (CS_SAMPLES; "/samples" by default, which every
                             firmware keeping it shares)
  card_slots = 64            with card_samples: numbers a table (1..255; 32 by default; ~13 B of RAM each)
  card_fixed = 17            with card_samples: numbers after card_slots that are the app's own (CS_NFIX): no table holds
                             them and no pick gives one out; the app loads its own files into them (cse_load), and base
                             frees their starts like any number's when the app doesn't use them (0 by default)
  card_lean = 48             with card_fixed: the last N of the app's own numbers lean (CS_NLEAN): only their start in
                             flash, never kept whole, no copies at lower rates (an SFZ region's sample; 0 by default)
  card_lower_rates = true    with card_samples: copies at half and a quarter of the rate, for samples pitched far up
                             (CS_LOWER_RATES)
  sd_read_ahead = 16         with sd: an app's read stream (plat_sd_read_open) read ahead in SPI1's interrupt, up to this many
                             blocks (FM1B_SD_AHEAD: device/sd_ahead.h; ~544 B of the pool each), so the card streams on
                             while the render holds the main loop up. 0 (the default): read as plat_sd_read_next asks
  sd_wake = true             without sd: an SD card on the panel's wires (the m-card) put in SPI mode at the start
                             (FM1B_SD_WAKE: device/sd_wake.c), so the panel's traffic doesn't leave it unreadable for a
                             firmware installed after this one. With no card, a few ms
  sd_clock_fine = true       with sd: the start's clock search (and the steps down after errors) through every clock SPI1
                             has between 20 and 5 MHz (20 15 12 10 8.57 7.5 6.67 6 5; FM1B_SD_FINE), not 20 15 10 5: a
                             board whose ceiling falls between them runs nearer it; the start tries more steps on it
  sd_sck_hd = true           with sd: SCK driven hard during the card's sessions (felucca-bsp FM1_SD_SCK_HD; the panel
                             keeps its drive): one FM-1 with an earlier board read right at 10 MHz with it, 8.57 without
  lcd_panel = false          on by default: the M-VAVE panel's own ST7789V setup in its firmware's order (FM1B_LCD_PANEL: porch,
                             gate voltages, VCOM 0x18, supplies, 60 Hz, gammas; device/lcd.c LCD_SEQ). The newer FM-1s
                             (flash JEDEC 0xB36014) show washed-out colours, no reds or a blank screen without it; the first
                             FM-1s look the same. false: the bare init as before 2026-11-29 (reset, colour format, scan,
                             inversion). Either way the panel runs at the fast clock (LCD_BAUD, 60 MHz) on every FM-1
  lcd_slow_newer = true      with lcd_panel: the newer FM-1s' panel (flash JEDEC 0xB36014) at M-VAVE's own 12 MHz
                             (FM1B_LCD_SLOW_NEWER: device/lcd.c LCD_BAUD_NEWER 4), for a panel that shows noise at the fast
                             clock; a busy screen takes ~3x as long to send. Other FM-1s keep the fast clock
  backup = true              backup and restore of the app's saved objects over USB (FM1B_BACKUP: device/backup.c;
                             tools/fm1_backup.py); app.h gives APP_BACKUP_OBJS, _MAGIC, _VERSION and the app_backup_* hooks
  resources = "FILE"         the resource region (FM1B_RES: device/res.c, plat_res in plat.h; with backup): FILE (relative
                             to APP_DIR, {gen} the generated headers' directory: an app's gen step may make it) kept out
                             of the image in app.h's APP_RES_BASE (a number), APP_RES_SECTORS. The package carries it and
                             the update loader writes it after the app, from any host; build/NAME-res.bin beside the
                             package is for the host's own write (tools/fm1_resources.py, fm1_install.py and the
                             installer page: a region there already answers at once); the host and web builds have it
                             compiled in. resources_base = 0x...: the address when app.h has more than one APP_RES_BASE
                             (one for a build: device/res.c checks the two agree). resources_what (and
                             resources_what_ja): what it holds, in the installer's words ("the 909 cymbals")
  extras = ["FILE@ADDR"]     extra regions the package carries for the update loader to write after the app and the
                             resource region (felucca-bsp loader/ldr_core.c ldr_xres; tools/fm1pkg_make.py --extra):
                             each FILE's raw bytes (relative to APP_DIR, {gen} as for resources) at ADDR, whole sectors
                             of PLAT_XDATA0 [0x93000, 0x97000) or PLAT_XDATA1 [0xE5000, 0xFC000), at most four, in the
                             order written, each one's first sector last. The loader keeps no record there: the app
                             checks its own header and CRC (put the region that holds them last); keep bytes 0xF06..0xF07
                             of every sector off "AT" (an update record's mark: the loader stops that region there).
                             Any host that installs the package brings them, as the resource region. An empty
                             FILE is left out (a build with nothing there)
  companion = true           the companion services over USB (FM1B_COMPANION: device/companion.c, docs/COMPANION.md;
                             tools/fm1_companion.py): what the firmware is and has, its files and its parameters, for
                             the site's companion/ page or a tool; the browser emulator gets its part "port" with it
  cpu2 = true                the second core (FM1B_CPU2: device/cpu2.c, plat_cpu2_* in plat.h, on felucca-bsp's
                             chip/fm1_cpu1.*): a worker for a part of the render. A failure of it (a misread, a
                             fault, a late job) restarts the FM-1, the reason in the crash record (Melodee's releases)
  cpu2_fallback = true       instead, one core after a failure, until power-off (FM1_CPU1_FALLBACK); FM1B_BUILD, a
                             hash of the sources, lifts that bar for a new build
  cpu2_stack = 4096          its jobs' stack, bytes (FM1_CPU1_USTACK_BYTES: default 2816, the lowest 256 a guard the
                             core's stack limit traps in), a multiple of 8, 1024..16384: an app whose jobs go deeper
                             (plat_cpu2_stack reads how deep they went)
  cache_ram_ways = 2         2, 4, 6 or 7 of the data cache's 8 ways of 4 KiB used as RAM at 0x01F28000 (FM1B_CACHE_RAM:
                             felucca-bsp's chip/fm1_cache_ram.h, plat_cache_ram in plat.h): set and tested at the start,
                             before anything uses them; a failed test puts the cache back and gives 0 bytes. The ways
                             kept are the flash's data cache: fewer of them make big flash reads slower (7 as RAM: 57x
                             over 16 KiB on an FM-1; 2 in daily use there). The host: a buffer of that size stands in.
                             An app's own objects in section .cache_ram come first (the build checks they fit)
  ram_layout = "packed"      one SRAM budget (device/app_packed.ld): the RAM code, .data/.bss and the pool packed from
                             the SRAM's bottom up to the stacks, 8 KiB kept spare, the rest free above _pool_end (the
                             default, "fixed", is device/app.ld: RAM code 32 KiB, .data/.bss 96 KiB, pool 336 KiB, each
                             region checked on its own). Not with wifi_stack = "jieli" (app_wifi.ld's fixed map)
  main_stack = 9216          the main loop's stack (crt0's sp), bytes above its 256-byte guard band, a multiple of 256,
  irq_stack = 6400           2048..24320 (default 24320); the interrupts' (ssp), the same, 2048..7936 (default 7936):
                             device/app_packed.ld's SRAM ends that much lower or higher (its free RAM, an app's arena),
                             the reset-kept record and the stacks' tops stay. Only with ram_layout = "packed"
  stack_check = true         the stacks' static worst (tools/stack_depth.py: the deepest call path's frames, the
                             interrupts nested at their worst, the fault path on top) checked against those: a stack
                             whose worst is over its size fails the build; one within it but under its margin (25 % or
                             1 KiB, the larger) is said. Each unit's optimised IR is written beside its code
                             (OUT/*.opt.ll: the indirect calls' targets, stack_ir.py). stack_bounds: an app's
                             function that calls itself at most N levels deep (its source's own bound): ["f=N", ..]
  emu = ["midi", "data"]     the browser emulator's optional parts (--web): web/emu/parts/NAME.js on the page and
                             NAME_worklet.js in the worklet, each file saying what it does; a part's own needs come
                             with it; FM1B_EMU_NAME=1 for the C. "resample" (the device's 44.1 kHz to the browser's
                             rate) is on without asking, where the page takes parts (fm1-base's page and worklet, or
                             an app's own that load app_worklet.js and call fm1App); "-resample" leaves it out.
                             FM1B_EMU="midi data" in the environment instead: those parts and no others ("" for
                             none). Without any, the page, the worklet and app.wasm are what they were
  xdata2 = true              a fourth plat_data window, PLAT_XDATA2 0xFC000..0xFEFFF (FM1B_XDATA2: plat.h; Felucca's
                             globals' sectors, for an app that was a Felucca firmware); the store's objects there are
                             refused to plat_data_erase / plat_data_write
  headphones = true          the headphone jack read every main-loop pass, debounced (FM1B_HEADPHONES: device/plat_hp.c,
                             felucca-bsp's boards/fm1/fm1_jack.h, PB5): plat_headphones 1 / 0; without it -1 on the
                             device, nothing read (the host simulator's script jack in / jack out either way)
  backlight = true           the screen's brightness, plat_backlight (FM1B_BACKLIGHT: device/plat_fm1.c, PA2 from the
                             10 kHz tick); without it the screen is always full, plat_backlight does nothing, and
                             none of its code is built (~180 B of flash and a little of every tick)
  card_files = true          the card's files over USB (FM1B_CARD_FILES: device/files.c; needs sd and backup): list,
                             read, write, delete, rename (tools/fm1_files.py, web/fm1files.js); about 2 KB of flash
  mapps = true               an m-app opened from the firmware, and its answer (FM1B_MAPPS: lib/mapp.h, docs/MAPPS.md;
                             needs sd): the FM-1 restarts into a RAM app of the m-card (a sampler) and back
  audio_aside = true         each audio half rendered into a buffer of its own and copied into the DMA's half only
                             while that half is still free (FM1B_AUDIO_ASIDE, device/audio_commit.c, Henri David's): a
                             late render leaves the half playing whole instead of tearing it. 2 KiB of RAM; off by default
  cpu_clock = 396            the CPU at 396 MHz instead of the stock 360 (FM1B_CPU_396: PLL1's multiplier 297, felucca-bsp
                             fm1_clock_pll1; set after safe mode's choice, so two hung starts fall back to 360; fm1-base
                             puts the stock clock back before its resets and updates). JieLi's top, not for mass
                             production: try it on several FM-1s before a release. Off by default (360). An app may
                             choose it at each start instead (its own setting: plat.h APP_CPU_396)
  audio_ahead = true         audio_aside a block ahead (FM1B_AUDIO_AHEAD): the block rendered last time copied in first,
                             then the next rendered, so a render may run up to two halves long without a dropout (a
                             spike at a chord's start); a half is dropped only when one missed anyway, so a run of late
                             renders that catches up plays whole and the main loop waits (at most ~0.6 s, at a load of
                             99 %). One block (5.8 ms) more latency; implies audio_aside. Off by default
  audio_behind               no longer used (2026-11-27: the count of late renders before a dropped half; a half is now
                             dropped only when one missed anyway); still accepted, ignored
  input_hz = 5000            the input scan's rate: keys, buttons, knobs and LEDs, one of the 11 columns a tick
                             (FM1B_INPUT_HZ: device/unity.c, felucca-bsp's boards/fm1/fm1_input.h FM1_INPUT_HZ, which
                             derives every count of ticks or frames from it: times stay times). 10000 (the default, as
                             before), 5000, 2000 or 1000. The scan's GPIO work is ~7.5 % of core 0 at 10000, and goes
                             with the rate; what it costs (a frame = 11 ticks; core 0 freed estimated, not measured:
                             the scan's share, and ~1 us for each timer interrupt no longer taken):
                               rate   frame   key press      release  knob: every step  LEDs (refresh; flicker)    freed
                               10000  1.1 ms  1.1-2.2 ms     8.8 ms   to ~225 clicks/s  909 Hz                     -
                                5000  2.2 ms  2.2-4.4 ms     8.8 ms   to ~110 clicks/s  455 Hz; none               ~4 %
                                2000  5.5 ms  0-5.5 ms (1)   11 ms    to ~45 clicks/s   182 Hz; breath, sweep's    ~6.5 %
                                                                                        tail, mid level (DIM LO)
                                1000  11 ms   0-11 ms (1)    22 ms    to ~23 clicks/s   91 Hz; breath, sweep's     ~7 %
                                                                                        tail, mid level, trails
                             (1): one closed sample presses (two at 10000 and 5000: a stray one plays nothing). A
                             knob turned faster than that loses steps (a flick, once moving: about twice it); faster
                             still, from 3/4 of a click a frame, they can count backwards (felucca-bsp
                             tests/input_rate_test.c measures each rate). The glow is dimmer below
                             10000 (~1/50 of lit at 5000, ~1/250 at 1000: its pulse stops where the tick would wait);
                             the mid level brighter (fm1_input.h). USB is never polled slower: TIMER5 stays at 2 kHz
                             or more (1000: the scan on every other tick of 2 kHz), so USB MIDI and USB audio work as
                             at 10000; with usb_audio_channels TIMER5 stays at 10 kHz (the stream serviced every
                             0.1 ms) and only the scan's work is freed. midi_stamp's stamps are within half a TIMER5
                             tick (0.1 ms at 5000, 0.25 at 2000 and 1000). Velocity and pressure (lib/touch) read each
                             key every two frames (4.4 ms at 5000 instead of 2.2): a note's velocity comes that much
                             later, and the readings were measured at 10000 only. Below 5000 the build warns
Optional parts: only what an fm1.toml asks for is built in (Bluetooth, USB audio; an app's lib/touch by APP_TOUCH in
app.h); the build prints what it has.
  boot_pack = true           .ram_text and .data stored LZMA-packed (tools/boot_pack.py, Melodee's; device/boot_lzma.h): the
                             boot unpacks them, the decoder's tables in the pool before it is cleared (about 9 KB of
                             flash back on a large app)
  boot_pack = "upkr"         instead use UPKR with a CRC16 per section (device/boot_upkr.h). Needs upkr on PATH or
                             UPKR=/path/to/upkr for device builds. Install the tested revision with:
                             cargo install --locked --git https://github.com/exoticorn/upkr --rev a9e56d9d50d1f64cab7590f2c584a12b173e7715 upkr
  ble_stack = "own"          with ble: Optimist's own Bluetooth stack (bt/: Henri David's, docs/bt/BLE-STACK.md;
                             FM1B_BLE_OWN) instead of JieLi's libraries: nothing of the SDK's linked, no shim
  ble_pairing = true         with ble_stack = "own": pairing and an encrypted link (LE legacy pairing, Just Works),
                             the bond kept in OBJ_BLE; without it a pairing is refused (macOS and iOS connect anyway)
  ble_remote = true          with ble_stack = "own": the remote over Bluetooth (FM1B_BLE_REMOTE, device/ble_remote.h;
                             FM1B_BLE_REMOTE=1 in the environment for one build): the computer's SysEx on its Bluetooth
                             MIDI link taken as USB's (fm1_remote.py, the screen reader, APP_SYSEX's tools), the answers
                             back over it; for a test while the USB port is a host (usb_drive). ~650 B of RAM
  ble_diag = false           with ble_stack = "own": the link layer's diagnostics left out (bt/ble/ble_diag.h BLE_DIAG 0:
                             its counters and event rings, ~2.4 KB of RAM, and the radio log's "BT ll" line); kept by default
  ble_midi_time = true       with ble_stack = "own": Bluetooth MIDI in by the sender's time (FM1B_BLE_MIDI_TIME): each
                             message's time sent, from its BLE-MIDI timestamp (bt/ble/ble_time.c), for plat_midi_in_t24;
                             the transport then comes at once instead of held to the sender's time
  ble = true                 Bluetooth MIDI (FM1B_BLE): ble/ on JieLi's BT libraries, from the AC79 SDK ($AC79_SDK);
                             --no-ble builds without it (NAME-usb.fwsc), and the build checks nothing of JieLi's is in
  wifi = true                WiFi (FM1B_WIFI): a station on JieLi's WiFi libraries and the SDK's lwIP (built from its
                             sources), on the same shim (ble/shim, ble/wifi) with fm1-radio's RAM split (device/
                             app_wifi.ld). Not with ble (yet)
  net = ["net/stream.c"]     with wifi: the app's network code (lwIP's sockets), compiled as the SDK builds code that
                             talks lwIP (its flags and headers), relative to APP_DIR (globs too: "tls/src/**/*.c"); it
                             calls the platform through plat.h, runs in a task of its own (plat_net_task)
  net_include = ["tls/inc"]  more include directories for those, relative to APP_DIR
  net_cflags = ["-DX=0"]     more flags for those
  wifi_stack = "own"         with wifi, and ble with ble_stack = "own": fm1-base's own Wi-Fi stack instead (wifi/ and
                             device/wifi_own.c, Henri David's from Optimist; FM1B_WIFI_OWN): a WPA2-PSK station, a small
                             IP layer (ARP, DHCP, IGMP, UDP: plat_net_udp_*), on the radio the own Bluetooth stack
                             starts, Bluetooth and WiFi together; nothing of the SDK's linked, no shim, no lwIP, no task
                             (net is not built). The radio's buffers are checked to sit below 0x01C20000 (the frame DMA)
  link = true                with wifi_stack = "own": Ableton Link (link/: GPL-3.0-only, an opt-in part: FM1B_LINK,
                             plat_link_*); the build refuses it unless licence = "GPL-3.0-only" (or "-or-later") says
                             the firmware as a whole is GPL-3.0 (LICENSING.md)
  wifi_ap = true             with wifi_stack = "own": MODE AP, the FM-1 as the access point (device/wifi_own_ap.c,
                             wifi/wifi_ap.c, wifi_ap_dhcp.c; FM1B_WIFI_AP, plat_wifi_ap_*): WPA2-PSK, up to 4 clients,
                             DHCP on 192.168.4.0/24, Link (with link) over it; WIFI_MODE_AP / WIFI_MODE_AP_MAN. With no
                             typed password, one made for the FM-1 at random and kept (plat_wifi_ap_default_key)
  wifi_ap_power_save = 2     with wifi_ap = true: power save for dozing clients (FM1B_WIFI_AP_PSQ): up to that many frames
                             (1..8, 576 B each, in the access point's memory) held for a phone or laptop that dozes
                             between beacons, the beacon's TIM, PS-Poll. Off by default (true: 2)
  wifi_ap_digits = true      with wifi_ap: the password made for the FM-1's own network is 8 digits, easy to type on a
                             phone or tablet (FM1B_WIFI_AP_DIGITS), instead of 12 letters and digits
  wifi_remote = true         with wifi_stack = "own": what a computer sends over USB-MIDI, over Wi-Fi too, on one UDP
                             link (FM1B_WIFI_REMOTE, device/wifi_remote.c, docs/wifi/REMOTE.md; port 5959): the screen
                             mirror (with mirror = true: mirror_wifi.c, viewers beside USB's), the app's SysEx (an app
                             with APP_SYSEX: net_sysex.c) and MIDI. A device is taken only once it sends the code the
                             FM-1's screen shows. Off by default: with the mirror, its ring is ~4.7 KB of RAM
  wifi_jank = true           with wifi_stack = "own": MODE JANK (FM1B_WIFI_JANK, wifi/wifi_jank.h), the FM-1s of a group on
                             one channel with no access point. Its frames are open (no keys): anyone in range can read
                             them and send into the group, so it is off by default
  usb_net = true             with wifi_stack = "own": a USB network adapter (FM1B_USB_NET: felucca-bsp's CDC-NCM
                             function; wifi/wifi_usbnet.h): the IP layer and Link on the cable while the Wi-Fi is OFF or
                             in MODE JANK, and in MODE JANK the computer on the group's air. It takes the console's
                             endpoints and the audio output's feedback's: with usb_console or usb_audio_out_feedback it is
                             presented only when the app asks (plat_usb_net_present), in their place
  wifi_mem = "app"          with wifi_stack = "own": Link's node (1.8 KB) and the access point's state (1.7 KB) lent by
                             the app while they may run, not static RAM (FM1B_WIFI_MEM; plat.h plat_link_mem,
                             plat_wifi_ap_mem): an app whose arena gets them back while Wi-Fi is off. Default "static"
  gen = ["tools/places.py --out {gen}/places.h"]   the app's generators, run before the build (relative to APP_DIR;
                             {gen} is the generated headers' directory, on the include path)
  asm = ["cpu1/entry.S"]     the app's own assembly units (relative to APP_DIR), assembled as felucca-bsp's are; an
                             app's hardware code outside the BSP (its own second core, say) is the app's to keep
                             apart (vendored, so the register check leaves it)
  ir_pass = "tools/size_fns.py"   a pass over the LLVM IR of each unit before its code is made (relative to APP_DIR):
                             the build compiles unity.c and each o2 unit to IR without the optimiser, runs
                             `ir_pass IN.ll OUT.ll [UNIT]` (UNIT: an o2 unit's path relative to APP_DIR; none for
                             unity.c), then compiles OUT.ll at the unit's level (an app marking its cold code
                             minsize: Melodee's idea). Without changes the round trip makes the same code
The app's own code that runs from RAM (out of the XIP cache's way: an audio path) goes in section .app_ram (plat.h
PLAT_RAM_CODE): copied at boot with .ram_text, inside the guard's RAM code window (between _ar_start and _ar_end). It
may call only RAM code, to any depth, and nothing through a pointer (tools/ramcode.py, over the disassembly). XIP code
calls it through a pointer (PLAT_FAR: a direct call does not reach); a call from it into XIP, direct or through a
pointer, the check refuses, unless:
  ram_code_allow = ["fn"]    the app's RAM functions whose calls out of RAM or through a pointer it vouches for (a cold
                             path; a pointer that only holds RAM code); printed by every build
The second core's code that runs from RAM goes in section .c1_text: in .ram_text (copied at boot, inside the guard's
RAM code window), between _c1_start and _c1_end; the check that RAM code calls nothing in the flash leaves it out
(core 1 runs only while core 0 waits for it in the audio interrupt, and core 0 turns the flash off only with
interrupts off).
The firmware described for firmware hubs (firmware.json, docs/FIRMWARE-JSON.md; tools/firmware_json.py): these keys, and
the site's (tools/make_site.py). A key left out is left out of the file.
  tagline = "..."            a line: what the firmware is ("A MIDI controller for the FM-1")
  repo = "https://..."       its source
  licence = "MPL-2.0"        its licence, an SPDX expression
  credits = "..."            a sentence: what it is built from (the installer's footer too)
  author = "Name"            who made it (else authors, above, joined)
  description = "..."        one paragraph, at most 600 characters
  tags = ["synth", "fm"]     what it is, from a fixed list (tools/firmware_json.py TAGS; the build refuses another)
  install = "https://..."    the page that installs it
  site = "https://..."       its site
  title = "..."              the name people see, when it is not usb_manufacturer (Radio's is fm1-radio)
  screenshot = "docs/img/x.png"  a picture for the hubs' cards: a square PNG, at least 240 x 240, at most 2 MiB,
                             relative to the repository's root (the parent of an APP_DIR named app), / between
                             folders, no ".."; the build checks it (a host simulator's screenshot fits as it is)
The name is title (else usb_manufacturer, else app.h's APP_NAME), the id fm1.toml's name in lower case; the hardware's features
are the parts this build has (printed as "parts"). A --release build of the firmware refuses without author (or
authors), licence, tagline, description, tags, install, repo and a screenshot that passes the checks; any other
build warns and writes the file without them.
Outputs in APP_DIR/build/: NAME.bin (app), loader/ota.bin (update loader), NAME.fwsc (package), firmware.json
(firmware-usb.json from --no-ble; every build writes it, --host, --web and --rfm1 too). An app in a firmware's
repository (APP_DIR named app) also has the repository's firmware.json written, when it changes.

The JieLi toolchain is Linux x86-64 only. JIELI_TOOLCHAIN points at it, or tools/setup_toolchain.sh puts the pinned
one in .toolchain/ (tools/toolchain.lock), where this looks when JIELI_TOOLCHAIN is unset; on macOS (or with
JIELI_DOCKER=1) the tools run in a linux/amd64 container (Docker or podman, the first that answers): the image
pinned by digest in the lock (distroless's cc, JIELI_DOCKER_IMAGE overrides it), as the user, with no network and no
capabilities. One long-lived container serves every build of the tree; FM1B_ISOLATE=1 gives each tool a run of its
own instead, with the tree read-only (tc). The package's three SDK files come from $AC79_SDK or from
.toolchain/ac79-sdk (the same script).

  toolchain = "open"         (or FM1B_TOOLCHAIN=open in the environment; "jieli", the default, over fm1.toml's) the open
                             pi32v2 LLVM toolchain instead (github.com/jvitkauskas/pi32v2-llvm: clang, ld.lld,
                             llvm-objcopy, llvm-objdump), run natively, no container: FM1B_OPEN_TC its bin/ (default
                             ~/.pi32v2-llvm/current/bin). JieLi's -mfprev1 is left out (open_tool); llvm-objdump's text
                             is rewritten as JieLi's objdump's for the checks (open_dis). FM1B_OPEN_CFLAGS: more flags for
                             every unit, FM1B_OPEN_UNITY_CFLAGS for the unity build only (an experiment's: "-mllvm
                             -enable-machine-outliner"); FM1B_OPEN_LDFLAGS for ld.lld. Not yet with JieLi's Bluetooth or
                             WiFi libraries (ble_stack = "own" only). An experiment (2026-11-26, LOOM-8): not tried on an FM-1
"""
import argparse
import functools
import hashlib
import json
import os
import platform
import re
import struct
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

SRC = Path(__file__).resolve().parents[1]        # fm1-base
BSP = SRC / "bsp"                                 # felucca-bsp (git submodule)
APP = OUT = GEN = LDR = ROOT = None               # set by main() from APP_DIR
CONF = {}
LAYOUT = {}                                       # the linked script's MEMORY regions: {name: (origin, length)}
sys.path.insert(0, str(SRC / "tools"))
import fm1pkg_make  # noqa: E402
import boot_pack  # noqa: E402
import firmware_json  # noqa: E402
import lz4blk  # noqa: E402

APP_XIP = 0x02000120                # app.bin offset 0 in the XIP map; the SPL jumps here
APP_SLOT = fm1pkg_make.APP_SLOT
LOADER_LOAD = 0x01C0A800
LOADER_NAME = b"usb_hid_ota.bin"    # the file name the SPL looks for
def locked_image():
    """the container the JieLi tools run in, pinned by digest in tools/toolchain.lock beside every other pin: distroless's
    cc image, which has what the tools need (glibc, libstdc++, libgcc), busybox for the long-lived container's
    keep-alive (its debug variant), and no package manager.
    JIELI_DOCKER_IMAGE overrides it; a checkout without the lock line falls back to Debian's tag, as before"""
    try:
        for line in (SRC / "tools" / "toolchain.lock").read_text().splitlines():
            f = line.split()
            if f and f[0] == "build-image":
                return f"{f[4]}@sha256:{f[3]}"
    except OSError:
        pass
    return "debian:bookworm-slim"


DOCKER_IMAGE = os.environ.get("JIELI_DOCKER_IMAGE") or locked_image()
CFLAGS = ["-Os", "-ffunction-sections", "-fno-builtin", "-Wall", "-Wno-unused-function"]
# the AC79's single-precision FPU (the SDK's own flags); no fused multiply-add, so the host
# build (-ffp-contract=off) computes the same samples
CPU = "r3"                          # the core: the compiler, the LTO plugin and objdump (to decode its FPU instructions)
FPU = [f"-mcpu={CPU}", "-mfprev1", "-ffp-contract=off"]
LINE = re.compile(r"^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2} )+)\s*\t(.*)$")

# SDK files of AC79NN_SDK_V1.2.1_2023-12-13 (the tested version)
SDK_SHA256 = {
    "uboot.boot": "4e3b4c220dc96641cb5a723f41e68ce41d5261ae9434bb33fbd7f2c59976ded4",
    "cfg_tool.bin": "276579954f076886a6a7694f65dc71c034a63a2c204b76749065c0ac7b010d1b",
    "cfg/eq_cfg_hw.bin": "41167491bffed4651750719c973d2758adeb9021a5670d02d6a53c85ed80ea7d",
}

PRODUCT = None                      # package identity (fm1.toml id_prefix; see main)
VERSION = None                      # APP_VERSION for release builds (default: "DEV", device/unity.c)
RELEASE = None                      # --release X.Y as given: the release's file names (NAME-X.Y.fwsc, NAME-X.Y.rfm1)
BLE = False                         # fm1.toml ble = true, unless --no-ble
OWN = False                         # with BLE: fm1.toml ble_stack = "own" (bt/, no JieLi library)
WIFI = False                        # fm1.toml wifi = true (JieLi's WiFi libraries and lwIP)
WIFI_OWN = False                    # fm1.toml wifi = true, wifi_stack = "own" (wifi/, device/wifi_own.c)
LINK = False                        # fm1.toml link = true (link/, with WIFI_OWN)
WIFI_AP = False                     # fm1.toml wifi_ap = true (MODE AP: device/wifi_own_ap.c, with WIFI_OWN)
WIFI_AP_PSQ = 0                     # fm1.toml wifi_ap_power_save = N: frames held for dozing clients (0: off)
CPU2 = False                        # fm1.toml cpu2 = true (FM1B_CPU2=0 / 1 in the environment: without / with)
STEM = None                         # the build's file names: NAME, or NAME-usb (--no-ble)
BT_SYMS = ("btstack_init", "bt_ble_init", "bt_max_pwr_set", "le_controller_set_mac", "lmp_set_sniff_disable",
           "shim_os_init", "ble_midi_send_many")


def read_conf(path):
    return parse_conf(path.read_text(), path)


def parse_conf(text, path):
    """fm1.toml: key = "string" | number | true | false | ["string", ...] | [[number, ...], ...] (a list may go on over
    several lines),
    # comments (the little TOML a firmware needs)"""
    conf = {}
    pending, start = "", 0
    for no, line in enumerate(text.splitlines(), 1):
        line = re.sub(r"\s+#.*$", "", line).strip()
        if not line or line.startswith("#"):
            continue
        if pending:                                  # a list's next line
            line, no = pending + " " + line, start
        if re.match(r"[A-Za-z_][A-Za-z0-9_]*\s*=\s*\[", line) and line.count("[") > line.count("]"):
            pending, start = line, no
            continue
        pending = ""
        m = re.fullmatch(r"([A-Za-z_][A-Za-z0-9_]*)\s*=\s*(.+)", line)
        if not m:
            raise SystemExit(f"{path}:{no}: not key = value")
        v = m.group(2)
        if v.startswith("[["):                       # a list of number lists (app_steps)
            conf[m.group(1)] = [[int(x, 0) for x in row.split(",") if x.strip()]
                                for row in re.findall(r"\[([^\[\]]*)\]", v[1:-1])]
        elif v.startswith("["):
            conf[m.group(1)] = re.findall(r'"([^"]*)"', v)
        elif v.startswith('"'):
            conf[m.group(1)] = v.strip('"')
        elif v in ("true", "false"):
            conf[m.group(1)] = v == "true"
        else:
            conf[m.group(1)] = int(v, 0)
    if pending:
        raise SystemExit(f"{path}:{start}: a list without its ]")
    return conf


def toolchain():
    """JIELI_TOOLCHAIN, else the pinned one tools/setup_toolchain.sh put in .toolchain/, else tools/get_toolchain.sh's"""
    tc = os.environ.get("JIELI_TOOLCHAIN")
    for d in ([Path(tc)] if tc else [SRC / ".toolchain" / "jieli" / "toolchain", Path.home() / ".jieli" / "toolchain"]):
        if (d / "pi32v2" / "bin" / "clang").exists():
            return d.resolve()
    raise SystemExit("JIELI_TOOLCHAIN must point at the JieLi Linux toolchain (the directory with pi32v2/ and common/; "
                     "tools/setup_toolchain.sh pins one in .toolchain/, tools/get_toolchain.sh fetches the latest)")


def open_tc():
    """the open toolchain's bin/ (FM1B_TOOLCHAIN=open or fm1.toml toolchain = "open"): pi32v2-llvm's clang, ld.lld and
    binary tools (github.com/jvitkauskas/pi32v2-llvm), run natively; FM1B_OPEN_TC, else ~/.pi32v2-llvm/current/bin"""
    d = Path(os.environ.get("FM1B_OPEN_TC") or Path.home() / ".pi32v2-llvm" / "current" / "bin").expanduser()
    if not (d / "clang").exists() or not (d / "ld.lld").exists():
        raise SystemExit(f"build: the open toolchain is not at {d} (FM1B_OPEN_TC: its bin/, with clang and ld.lld; "
                         "github.com/jvitkauskas/pi32v2-llvm releases)")
    return d.resolve()


OPEN = False                        # the open toolchain (open_tc): FM1B_TOOLCHAIN=open, or fm1.toml toolchain = "open"
# JieLi's compiler flags the open clang has no use for: -mfprev1 (its FPU revision: the open one has r3's), the assembler
# choice (the open clang's is integrated)
OPEN_DROP = {"-mfprev1", "-integrated-as"}


def open_dis(text, syms):
    """llvm-objdump -d's text as JieLi's objdump prints it, for the checks that read it (ramcode.py, romref.py,
    stack_depth.py, boot_pack.py, mul64_near_loads): a function's label "name:" alone on its line (llvm-objdump:
    "02000120 <name>:"), the address without leading zeros, and the annotations JieLi's gives:
      - a branch "call N <name+0x4 : 2000124 >" (llvm-objdump: "<name+0x4>"; the target is the instruction's address +
        its length + N, as JieLi's: checked against every branch to a symbol of one name in LOOM-8, 23,078 of them);
      - a constant loaded by a long form (4 or 6 bytes) "r1 = 29392640 <name+0x2418 : 1c07f00 >": the nearest symbol at
        or below it (llvm-objdump gives none; romref.py reads a load by its "<").
    The compiler's local labels inside a function (.LBB*: a jump table's targets, .Ljta*: the table, ".L0 ": an if
    block's) are no function's start: their label lines go, and a branch to one is named by the function it is in (as
    JieLi's text: "<fn+0x5e8 : ...>"); a table's words then read as stack_depth.py reads them (word_table_end)"""
    import bisect
    tab = sorted({(int(m[1], 16), m[2]) for m in re.finditer(r"^([0-9a-f]+) [^\n]*?\t[0-9a-f]+ ([^\s]+)$", syms, re.M)
                  if not m[2].startswith(".L")})
    at = [a for a, _ in tab]
    fns = sorted((int(m[1], 16), int(m[2], 16)) for m in re.finditer(r"^([0-9a-f]+) .{6}F \S+\t([0-9a-f]+) ", syms, re.M))
    fn_at = [a for a, _ in fns]

    def inside(a):                               # (strictly inside a function: not its start)
        i = bisect.bisect_right(fn_at, a) - 1
        return i >= 0 and fns[i][0] < a < fns[i][0] + fns[i][1]

    def near(v):
        i = bisect.bisect_right(at, v) - 1
        if i < 0:
            return f"0 : {v:x}"
        return f"{tab[i][1]}+{v - tab[i][0]:#X} : {v:x}".replace("0X", "0x").replace("+0x0 :", " :")
    out = []
    label = re.compile(r"^([0-9a-f]+) <([^>]+)>:$")
    line = re.compile(r"^\s*([0-9a-f]+):\s((?:[0-9a-f]{2} )+)\s*\t+(.*)$")
    branch = re.compile(r"\b(?:call|goto) (-?\d+) <([^<>]+)>$")
    load = re.compile(r"^(\w+) = (-?\d+)$")
    for ln in text.splitlines():
        m = label.match(ln)
        if m:
            if not (m[2].startswith(".L") and inside(int(m[1], 16))):
                out += ["", f"{m[2]}:"]
            continue
        m = line.match(ln)
        if not m:
            out.append(ln)
            continue
        addr, raw, ins = int(m[1], 16), m[2], m[3]
        size = len(raw.split())
        b, ld = branch.search(ins), load.match(ins)
        if b:
            to = (addr + size + int(b[1])) & 0xFFFFFFFF
            ins = ins[:b.start(2) - 1] + f"<{near(to)} >"
        elif ld and size >= 4:
            ins += f" <{near(int(ld[2]) & 0xFFFFFFFF)} >"
        out.append(f" {addr:x}:    {raw:<18}\t{ins}")
    return "\n".join(out) + "\n"


def open_tool(tool, rel):
    """JieLi's tool and arguments -> the open toolchain's command (open_tc): clang, ld.lld, llvm-objcopy, llvm-objdump"""
    b = open_tc()
    name = tool.rsplit("/", 1)[-1]
    if tool == "cc":
        extra = os.environ.get("FM1B_OPEN_CFLAGS", "").split()   # (an experiment's flags, e.g. the machine outliner)
        if any(str(a).endswith(("unity.c", "unity.ll", "unity.pass.ll")) for a in rel):   # (the unity build alone: the
            extra += os.environ.get("FM1B_OPEN_UNITY_CFLAGS", "").split()                # main loop's -Oz / minsize code)
        return [str(b / "clang"), "-target", "pi32v2", *[a for a in rel if a not in OPEN_DROP], *extra]
    if name == "ld":
        out, skip = [], False
        for a in rel:
            if skip:
                skip = False
            elif a == "--plugin":                 # (LTO is the linker's own: no plugin; --plugin-opt=... it takes)
                skip = True
            else:
                out.append(a)
        return [str(b / "ld.lld"), *out, *os.environ.get("FM1B_OPEN_LDFLAGS", "").split()]
    if name == "objcopy":
        return [str(b / "llvm-objcopy"), *rel]
    if name == "objdump":
        return [str(b / "llvm-objdump"), *[("--" + a[1:]) if a.startswith("-mcpu=") else a for a in rel]]
    if name in ("llvm-ar", "ar"):
        return [str(b / "llvm-ar"), *rel]
    raise SystemExit(f"build: the open toolchain has no stand-in for JieLi's {tool}")


def use_docker():
    if OPEN:                        # (the open toolchain runs natively)
        return False
    native = platform.system() == "Linux" and platform.machine() in ("x86_64", "AMD64")
    return os.environ.get("JIELI_DOCKER", "0" if native else "1") == "1"


# Both containers run as the user, not root, with no network, no capabilities, no privilege gain, a process limit, a
# read-only root and a scratch /tmp. Rootless podman applies the process limit only where systemd delegates the pids
# controller to the user; with cgroupfs it leaves it unset, and says nothing.
DOCKER_HARDEN = ["--platform", "linux/amd64", "--network", "none", "--cap-drop", "ALL",
                 "--security-opt", "no-new-privileges", "--read-only", "--tmpfs", "/tmp"]
_BUILDER = None
_BUILDER_LOCK = __import__("threading").Lock()
_CTR = None
_CTR_LOCK = __import__("threading").Lock()


def ctr():
    """the container tool: Docker or podman, the first whose info answers (asked once a build), so podman needs no
    docker alias and a docker installed with no daemon running doesn't hide a working podman. With neither, the
    build stops with what each said (no daemon, no permission on its socket)"""
    global _CTR
    with _CTR_LOCK:
        if not _CTR:
            said = []
            for c in ("docker", "podman"):
                try:
                    r = subprocess.run([c, "info"], capture_output=True, text=True)
                except OSError:             # not installed, which is expected of one of the two: try the other
                    said.append(f"  {c}: not installed")
                    continue
                if not r.returncode:
                    _CTR = c
                    break
                said.append(f"  {c} info: " + (r.stderr.strip().splitlines() or ["failed"])[-1])
            else:
                raise SystemExit("build: the JieLi tools need a container here, and neither Docker nor podman answers\n"
                                 + "\n".join(said))
        return _CTR


@functools.cache
def userns():
    """--userns=keep-id under rootless podman. There the user is root in the container's user namespace, so --user's
    uid is one of the user's subuids, which can't write the user's build directory; keep-id maps the user to their
    own uid. Docker and rootful podman need nothing"""
    if ctr() != "podman":
        return []
    r = subprocess.run(["podman", "info", "--format", "{{.Host.Security.Rootless}}"], capture_output=True, text=True)
    if r.returncode:
        raise SystemExit("build: podman info cannot say whether podman is rootless\n" + r.stderr)
    return ["--userns=keep-id"] if r.stdout.strip() == "true" else []


def builder():
    """one long-lived toolchain container per source tree (starting a container per tool call cost most of the build);
    it stops by itself after an hour without a build. Its name hashes how it is started, so a container started with
    other flags, another image or another toolchain is never reused"""
    global _BUILDER
    with _BUILDER_LOCK:            # the loader and the app build in parallel: start it once
        if _BUILDER:
            return _BUILDER
        args = [*DOCKER_HARDEN, *userns(), "--pids-limit", "512", "--user", f"{os.getuid()}:{os.getgid()}",
                "-v", f"{ROOT}:/work", "-v", f"{toolchain()}:/opt/jieli:ro", "-w", "/work",
                "--entrypoint", "sh", DOCKER_IMAGE, "-c",
                # the keep-alive, in the image's shell (busybox, in distroless's debug variant); each build touches it.
                "touch /tmp/alive; while [ $(( $(date +%s) - $(stat -c %Y /tmp/alive) )) -lt 3600 ]; do sleep 30; done"]
        name = "jieli-" + hashlib.sha1(repr(args).encode()).hexdigest()[:10]
        st = subprocess.run([ctr(), "inspect", "-f", "{{.State.Running}}", name], capture_output=True, text=True)
        if st.stdout.strip() == "true":
            r = subprocess.run([ctr(), "exec", name, "touch", "/tmp/alive"], capture_output=True, text=True)
        else:
            subprocess.run([ctr(), "rm", "-f", name], capture_output=True)
            r = subprocess.run([ctr(), "run", "-d", "--rm", "--name", name, *args], capture_output=True, text=True)
        if r.returncode:
            sys.stderr.write(r.stderr)
            raise SystemExit("build: cannot start the toolchain container")
        _BUILDER = name
        return name


def isolated():
    """FM1B_ISOLATE=1: a container of its own for each tool, with the tree read-only and only the build directory
    writable, in place of the long-lived container (which takes the tree read-write). It costs a container start a
    tool: about twice the build's time"""
    return os.environ.get("FM1B_ISOLATE", "0") == "1"


def tc(tool, *args, cwd=None):
    """run a toolchain binary (pi32v2/bin/..., common/bin/...) with cwd ROOT (or cwd, under ROOT); paths relative to it.
    In a container: the long-lived one (builder), or with FM1B_ISOLATE=1 a run of its own (isolated)"""
    cwd = (cwd or ROOT).resolve()
    rel = [os.path.relpath(Path(a).resolve(), cwd) if isinstance(a, Path) else a for a in args]   # (may go up: the trim's archive)
    if tool == "cc" and not OPEN:   # the toolchain's cc wrapper needs python3; call clang directly
        tool, rel = "pi32v2/bin/clang", ["-target", "pi32v2", *rel]
    work = Path("/work") / cwd.relative_to(ROOT)
    if OPEN:                        # (the open toolchain's own tools, natively: open_tool)
        cmd = open_tool(tool, rel)
    elif not use_docker():
        cmd = [str(toolchain() / tool), *rel]
    elif isolated():
        cmd = [ctr(), "run", "--rm", *DOCKER_HARDEN, *userns(), "--pids-limit", "64",
               "--user", f"{os.getuid()}:{os.getgid()}", "-v", f"{ROOT}:/work:ro",
               "-v", f"{OUT}:/work/{OUT.relative_to(ROOT)}", "-v", f"{toolchain()}:/opt/jieli:ro",
               "-w", str(work), "--entrypoint", f"/opt/jieli/{tool}", DOCKER_IMAGE, *rel]
    else:
        cmd = [ctr(), "exec", "-w", str(work), builder(), f"/opt/jieli/{tool}", *rel]
    r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    if r.returncode:
        sys.stderr.write(r.stdout + r.stderr)
        raise SystemExit(f"build: {tool} failed")
    if r.stderr.strip():
        sys.stderr.write(r.stderr)
    return r.stdout


def tc_all(*cmds):
    # at most 4 at once: a podman machine drops concurrent container connections (ssh EOF)
    with ThreadPoolExecutor(min(len(cmds), int(os.environ.get("FM1B_JOBS", "4")))) as ex:
        return list(ex.map(lambda c: tc(*c), cmds))


def generate():
    """generated headers: the fonts, the screen reader's words link (fm1-reader)"""
    GEN.mkdir(parents=True, exist_ok=True)
    tools = SRC / "tools"
    for c in [[tools / "gen_font.py", GEN / "felucca_font.h"],
              [tools / "gen_words.py", APP / CONF.get("words", "words.tsv"), APP / "web" / "words", GEN / "ann_words.h"]]:
        env = {**os.environ, "FM1_FONT_FULL": " ".join(CONF.get("font_full", [])),
               "FM1_FONT_TRIM": "1" if CONF.get("font_trim") else "",
               "FM1_FONT_PACK": "1" if CONF.get("font_pack") else ""}
        if platform.system() == "Darwin":         # Pillow's raqm loads FriBiDi at run time, and uv's own Pythons
            env["DYLD_FALLBACK_LIBRARY_PATH"] = ":".join(   # don't look in Homebrew's lib (Homebrew's Python does)
                filter(None, [env.get("DYLD_FALLBACK_LIBRARY_PATH"), "/opt/homebrew/lib", "/usr/local/lib", "/usr/lib"]))
        r = subprocess.run([sys.executable, *map(str, c)], capture_output=True, text=True, env=env)
        sys.stdout.write(r.stdout)
        if r.returncode:
            sys.stderr.write(r.stderr)
            raise SystemExit(f"build: {c[0].name} failed")
    for line in CONF.get("gen", []):          # the app's own generators: a script (relative to APP_DIR) and its arguments
        c = [a.replace("{gen}", str(GEN)) for a in line.split()]
        r = subprocess.run([sys.executable, str(APP / c[0]), *c[1:]], cwd=APP, capture_output=True, text=True)
        sys.stdout.write(r.stdout)
        if r.returncode:
            sys.stderr.write(r.stderr)
            raise SystemExit(f"build: {c[0]} failed")
    if CONF.get("resources"):
        gen_resources()


RES_MAGIC = 0x31534552                        # "RES1" (device/res.c)


def res_payload():
    """the resource region's payload: fm1.toml resources = FILE"""
    f = APP / CONF["resources"].replace("{gen}", str(GEN))
    if not f.is_file():
        raise SystemExit(f"build: fm1.toml resources {CONF['resources']!r}: no such file ({f})")
    return f.read_bytes()


def res_base():
    """app.h's APP_RES_BASE: where the update loader writes the region from the package (device/res.c checks that
    it is the address the app reads)"""
    m = re.search(r"^\s*#\s*define\s+APP_RES_BASE\s+(0[xX][0-9A-Fa-f]+|\d+)[uU]?\b", (APP / "app.h").read_text(),
                  re.M)
    if CONF.get("resources_base") is not None:   # (an app.h with two, one a build's: device/res.c checks it is app.h's)
        m = [None, str(CONF["resources_base"])]
    if not m:
        raise SystemExit("build: fm1.toml resources needs app.h's APP_RES_BASE as a number (#define APP_RES_BASE "
                         "0xAB000u)")
    base, end = int(m[1], 0), app_end() or APP_END
    lo = max(end, 0x97000)            # the data area's start (plat.h PLAT_DATA_LO, felucca-bsp's LDR_DATA_LO)
    if base < lo:     # (the update loader refuses it at run time: felucca-bsp ldr_res, base < LDR_DATA_LO; and so
                      # does fm1pkg_make.py ufw below 0x97000)
        raise SystemExit(f"build: app.h's APP_RES_BASE {base:#x} is below the data area, which starts at {lo:#x}"
                         + (" (fm1.toml app_end)" if lo > 0x97000 else f" (the app area ends at {end:#x}, XDATA0 "
                            "up to 0x97000)") + ": the update loader would not write the resources; put the region at or "
                         "above it")
    return base


STORE_PROBE = """/* tools/build.py store_probe: app.h's store places as the device's compiler sees them (store_values) */
#include <stdint.h>
#include "plat.h"
#include "app.h"
#ifdef APP_STORE_MAP
const uint32_t fm1b_probe_map[] = APP_STORE_MAP;
#endif
const uint32_t fm1b_probe_area[] = {PLAT_DATA_LO, PLAT_DATA_HI,
#ifdef APP_STORE_POOL
    1u, APP_STORE_POOL_BASE, APP_STORE_POOL_N, APP_STORE_POOL_OLD, APP_STORE_POOL_OBJ0, APP_STORE_POOL_OBJN};
#else
    0u, 0u, 0u, 0u, 0u, 0u};
#endif
"""
STORE_GLOB = (0xFC000, 0xFF000)     # felucca-bsp's FL_STORE_OK beside the data area: Felucca's globals, its AUTO pair
STORE_AUTO = (0xE5000, 0xE7000)


def store_probe():
    """the probe's source (STORE_PROBE), compiled beside unity.c with its flags to LLVM IR"""
    GEN.mkdir(parents=True, exist_ok=True)
    f = GEN / "store_probe.c"
    if not f.exists() or f.read_text() != STORE_PROBE:
        f.write_text(STORE_PROBE)
    return f


def store_values(ir):
    """the probe's IR -> (APP_STORE_MAP as a list, or None; (data_lo, data_hi, pool?, base, n, old, obj0, objn))"""
    def arr(name):                # (an array, or a packed struct when it ends in zeros: "[2 x i32] zeroinitializer")
        m = re.search(rf"^@fm1b_probe_{name} = .*$", ir, re.M)
        if not m:
            return None
        return [v & 0xFFFFFFFF for t in re.finditer(r"\[(\d+) x i32\] zeroinitializer|\bi32 (-?\d+)", m[0])
                for v in ([0] * int(t[1]) if t[1] else [int(t[2])])]
    area = arr("area")
    if not area:
        raise SystemExit("build: the store probe (store_probe.ll) has no fm1b_probe_area")
    return arr("map"), tuple(area)


def store_errors(store_map, area):
    """what app.h places in the flash for the store against where the store may be (felucca-bsp FL_STORE_OK, the
    store's st_erase and st_prog): each A/B pair of APP_STORE_MAP (a pooled object's entry is not used) and the pool's
    sectors, the old pairs it moves too, whole 4 KiB sectors in the data area [PLAT_DATA_LO, PLAT_DATA_HI) (above the
    app area: app_end's, or 0x97000), at 0xFC000..0xFEFFF or at 0xE5000..0xE6FFF (a pair, or a pool that fits: JV's
    settings and calibration share three sectors at 0xFC000). A list of what is not"""
    data_lo, data_hi, pooled, base, n, old, obj0, objn = area
    def inside(lo, hi, regions):
        return any(a <= lo and hi <= b for a, b in regions)
    errors = []
    store = [(data_lo, data_hi), STORE_GLOB, STORE_AUTO]
    for i, at in enumerate(store_map or []):
        if pooled and obj0 <= i < obj0 + objn:
            continue
        if at % 0x1000 or not inside(at, at + 0x2000, store):
            errors.append(f"APP_STORE_MAP object {i} at {at:#x} (its pair [{at:#x}, {at + 0x2000:#x})): the store "
                          f"keeps to [{data_lo:#x}, {data_hi:#x})" + (" (above the app area, fm1.toml app_end)"
                          if data_lo > 0x97000 else "") + ", 0xfc000..0xfefff or 0xe5000..0xe6fff")
    if pooled:
        hi = base + max(n, old) * 0x1000
        if base % 0x1000 or not inside(base, hi, store):
            errors.append(f"APP_STORE_POOL_BASE {base:#x} (the pool and the pairs it moves, [{base:#x}, {hi:#x})): "
                          f"the pool keeps to the data area [{data_lo:#x}, {data_hi:#x})"
                          + (" (above the app area, fm1.toml app_end)" if data_lo > 0x97000 else "")
                          + ", 0xfc000..0xfefff or 0xe5000..0xe6fff")
    return errors


def res_file(payload):
    """NAME-res.bin: the region as the FM-1 holds it, its header (the commit record) then the payload"""
    import zlib
    crc = zlib.crc32(payload)
    head = struct.pack("<7I", RES_MAGIC, len(payload), crc, 0, 0, 0, 0)
    return head + struct.pack("<I", zlib.crc32(head)) + payload


def gen_resources():
    """fm1_res.h (the payload's length and CRC-32: device/res.c checks the region against them) and fm1_res_data.h
    (the payload itself, for the host and web builds)"""
    import zlib
    if not CONF.get("backup"):
        raise SystemExit("build: fm1.toml resources needs backup = true (the transfer is the restore's)")
    p = res_payload()
    if not p:
        raise SystemExit("build: fm1.toml resources: an empty file")
    (GEN / "fm1_res.h").write_text("/* generated by tools/build.py from fm1.toml resources: device/res.c */\n#pragma once\n"
                                   f"#define FM1B_RES_LEN {len(p)}u\n#define FM1B_RES_CRC {zlib.crc32(p):#010x}u\n"
                                   f"#define FM1B_RES_BASE {res_base():#x}u\n")
    rows = ",\n".join(",".join(str(b) for b in p[i:i + 32]) for i in range(0, len(p), 32))
    (GEN / "fm1_res_data.h").write_text("/* generated by tools/build.py from fm1.toml resources: host/plat_host.c */\n"
                                        "#pragma once\nstatic const uint8_t fm1b_res_data[] = {\n" + rows + "};\n")


# ---- update loader

def crc16(d, c=0):
    for b in d:
        c ^= b << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x1021) if c & 0x8000 else c << 1
        c &= 0xFFFF
    return c


def ldr_head(dcrc, a, b, attr, name):
    body = struct.pack("<HIIBBH16s", dcrc, a, b, attr, 0, 0, name)
    return struct.pack("<H", crc16(body)) + body


def ldr_wrap(image):
    """ota.bin = outer JLFS head (32 B) + inner head (32 B, load address) +
    blocks [clen u32][dlen u32][LZ4 block], dlen 4096 except the last"""
    blocks = bytearray()
    for i in range(0, len(image), 4096):
        raw = image[i:i + 4096]
        c = lz4blk.compress(raw)
        if len(c) > 4096 or lz4blk.decompress(c) != raw:
            raise SystemExit(f"loader: block {i // 4096} does not compress below 4096 B")
        blocks += struct.pack("<II", len(c), len(raw)) + c
    inner = ldr_head(crc16(image), len(image), LOADER_LOAD, 0, LOADER_NAME)
    body = inner + bytes(blocks)
    return ldr_head(crc16(body), 0x20, len(body), 0x41, LOADER_NAME) + body


def build_loader():
    LDR.mkdir(parents=True, exist_ok=True)
    src = BSP / "loader"
    flags = [*CFLAGS, *inc(BSP / "chip", BSP / "boards" / "fm1")]
    flags.append("-DLDR_SLOT_SWITCH=1")   # every loader compares the installed app's slot with this one's: after an
                                          # app with a bigger slot, its code above this one's end is erased
    if app_end():                 # the app's slot: the loader writes it
        flags += [f"-DFL_APP_END={app_end():#x}u",
                  *([f"-DLDR_CLEAR_END={CONF['app_clear_end']:#x}u"] if CONF.get("app_clear_end") else []),
                  *ldr_step_flags()]
    tc_all(("cc", "-c", src / "crt0_ldr.S", "-o", LDR / "crt0_ldr.o"),
           ("cc", *flags, "-c", src / "loader.c", "-o", LDR / "loader.o"))
    elf = LDR / "loader.elf"
    tc("pi32v2/bin/ld", "--gc-sections", "-e", "_start", "-T", src / "loader.ld",
       LDR / "crt0_ldr.o", LDR / "loader.o", "-o", elf)
    _, dis, hdr, syms = tc_all(("common/bin/objcopy", "-O", "binary", "-j", ".text", elf, LDR / "loader.bin"),
                               ("common/bin/objdump", "-d", f"-mcpu={CPU}", elf),
                               ("common/bin/objdump", "-h", elf),
                               ("common/bin/objdump", "-t", elf))
    if OPEN:
        dis = open_dis(dis, syms)
    (LDR / "loader.dis").write_text(dis)
    for ln in hdr.splitlines():     # the loader rewrites the flash: nothing may run from XIP
        p = ln.split()
        if len(p) > 4 and p[1].startswith(".") and int(p[3], 16) >= 0x02000000 and int(p[2], 16):
            raise SystemExit(f"loader: section {p[1]} at {p[3]} is outside RAM")
    image = (LDR / "loader.bin").read_bytes()
    if not image or len(image) > 0x14000:
        raise SystemExit("loader: image empty or too big")
    ota = ldr_wrap(image)
    (LDR / "ota.bin").write_bytes(ota)
    bss = [int(ln.split()[0], 16) for ln in syms.splitlines() if ln.rstrip().endswith("_bss_end")]
    print(f"loader: image {len(image)} B at {LOADER_LOAD:#x}" + (f", bss end {bss[0]:#x}" if bss else ""))
    print(f"loader: ota.bin {len(ota)} B")
    return ota


# ---- app

def inc(*dirs):
    return [f"-I{Path(d).resolve().relative_to(ROOT)}" for d in dirs]


# ---- Bluetooth: JieLi's BT libraries (Apache-2.0, binary only; never in git) and a few SDK sources, on the shim
# (ble/shim) and the MIDI service (ble/midi)
BLE_LIBS = ["btctrler.a", "btstack.a", "crypto_toolbox_Osize.a", "lib_ccm_aes.a", "wl_rf_common.a"]
BLE_SDK_SRC = ["apps/common/config/bt_profile_config.c",
               "apps/common/config/log_config/lib_btctrler_config.c",
               "apps/common/config/log_config/lib_btstack_config.c"]
BLE_INC = ["include_lib", "include_lib/driver", "include_lib/driver/device", "include_lib/driver/cpu/wl82",
           "include_lib/system", "include_lib/system/generic", "include_lib/btctrler",
           "include_lib/btctrler/port/wl82", "include_lib/update", "include_lib/btstack/third_party/common",
           "include_lib/btstack/third_party/rcsp", "include_lib/utils", "include_lib/utils/syscfg",
           "include_lib/utils/event", "include_lib/media", "include_lib/media/cpu/wl82", "apps",
           "apps/demo/demo_ble/include", "apps/common", "apps/common/include", "apps/common/config/include",
           "include_lib/btstack", "include_lib/net", "apps/common/ble/include", "include_lib/newlib/include"]
# ble_trim = true: what Bluetooth MIDI as a peripheral never runs, cut from JieLi's libraries (after Melodee's
# ble-spike). They are LLVM 4.0 bitcode linked with LTO, so a function's body replaced (the toolchain's llvm-link
# -override) lets the optimizer drop everything only it reached ({(library, member): the replacements' C source}); and
# the SDK's library configuration (compiled here as LTO bitcode: its constants fold into JieLi's code) cut to LE only,
# one link as a peripheral. Not with ble_central: a central needs the scan, connecting and the GATT client
BLE_TRIM = {
    ("btctrler.a", "bredr_link.c.o"): "int link_conn_tx_bulk_avaiable(void) { return 0; }",     # classic's ACL transmit
    ("btstack.a", "ancs_client.c.o"): "void ancs_client_btstack_init_for_check(void) {}",       # Apple's notifications
    ("btctrler.a", "ll_scan.c.o"): "int ll_scan_open(void) { return -1; }",                     # the central's scan
    ("btstack.a", "gatt_client.c.o"):                                       # the GATT client's reads and writes (the
        "int gatt_client_read_value_of_characteristic_using_value_handle(void) { return 1; }\n"   # server's
        "int gatt_client_read_long_value_of_characteristic_using_value_handle(void) { return 1; }\n"  # notifications
        "int gatt_client_write_value_of_characteristic_extend(void) { return 1; }\n"               # stay)
        "int gatt_client_write_value_of_characteristic_without_response(void) { return 1; }\n"
        "int gatt_client_discover_characteristic_descriptors_by_handle(void) { return 1; }",
}
# Not, as Melodee's spike had them (2026-10-25, on an FM-1): avctp_user.c.o's classic connection bookkeeping
# (stubbed, the controller never says it is ready: "still starting after 3 s", no Bluetooth), nor link_layer.c.o's
# ll_create_conn_link (a peripheral makes its link with it too: stubbed, a Mac's connecting crashed the FM-1 in
# ble_hw_tx, r0 = 0, from ble_event_irq_handler)
BLE_CONFIG = {"apps/common/config/log_config/lib_btctrler_config.c": [
    (r"(const int config_btctler_le_roles\s*=\s*)\([^)]*\)", r"\1(LE_ADV | LE_SLAVE)"),
    (r"(const int config_le_gatt_client_num\s*=\s*)[^;]+", r"\g<1>0"),
    (r"(const int CONFIG_TEST_DUT_CODE\s*=\s*)1", r"\g<1>0"),
    (r"(const int CONFIG_TEST_FCC_CODE\s*=\s*)1", r"\g<1>0"),
    (r"(const int CONFIG_LMP_NAME_REQ_ENABLE\s*=\s*)1", r"\g<1>0"),
    (r"(const int CONFIG_LMP_PASSKEY_ENABLE\s*=\s*)1", r"\g<1>0"),
    (r"(const int CONFIG_LMP_MASTER_ESCO_ENABLE\s*=\s*)1", r"\g<1>0"),
    (r"(const int CONFIG_BREDR_INQUIRY\s*=\s*)1", r"\g<1>0"),
    (r"(const int config_btctler_dual_a2dp\s*=\s*)1", r"\g<1>0"),
    (r"(const int config_btctler_le_master_multilink\s*=\s*)1", r"\g<1>0"),
    (r"(const int config_multilink_support_esco_enalbe\s*=\s*)1", r"\g<1>0")]}
# ble_no_pairing = true (with ble_trim): no pairing or encryption either (the security manager). Bluetooth MIDI needs
# neither: an iPhone and a Mac connect, MIDI both ways (LOOM-8, 2026-10-25)
BLE_CONFIG_NO_SM = {"apps/common/config/log_config/lib_btctrler_config.c": [
    (r"(const int config_le_sm_support_enable\s*=\s*)1", r"\g<1>0"),
    (r"(const uint64_t config_btctler_le_features\s*=\s*)\(LE_ENCRYPTION\)", r"\g<1>(0)")]}


def ble_config(sdk, dst):
    """the SDK's configuration sources into dst, as BLE_CONFIG cuts them (ble_trim); written only when changed"""
    import re as _re
    import shutil
    cuts = {}
    if BLE and CONF.get("ble_trim"):
        for d in (BLE_CONFIG, BLE_CONFIG_NO_SM if CONF.get("ble_no_pairing") else {}):
            for f, rs in d.items():
                cuts.setdefault(f, []).extend(rs)
    for f in BLE_SDK_SRC:
        text = (sdk / f).read_text(errors="ignore")
        for rx, rep in cuts.get(f, []):
            text, n = _re.subn(rx, rep, text)
            if not n:
                raise SystemExit(f"build: {f} in the SDK has changed: no {rx!r}")
        if not (dst / f).exists() or (dst / f).read_text(errors="ignore") != text:
            (dst / f).parent.mkdir(parents=True, exist_ok=True)
            (dst / f).write_text(text)


def ble_trim(dst):
    """OUT/ble/trim/LIB: the libraries with BLE_TRIM's functions replaced (cached by their stubs); {LIB: path}"""
    import shutil
    trim = OUT / "ble" / "trim"
    pick = os.environ.get("FM1B_STUBS")           # (a bisection: only these members' stubs, e.g. "ll_scan,gatt_client")
    items = {k: v for k, v in BLE_TRIM.items() if not pick or k[1].replace(".c.o", "") in pick.split(",")}
    key = repr(sorted(items.items()))
    libs = {lib: trim / lib for lib, _ in items}
    if (trim / "key").exists() and (trim / "key").read_text() == key:
        return libs
    if trim.exists():
        shutil.rmtree(trim)
    trim.mkdir(parents=True)
    for (lib, member), src in items.items():
        if not (trim / lib).exists():
            shutil.copy(dst / "lib" / lib, trim / lib)
        w = trim / member.replace(".c.o", "")
        w.mkdir()
        (w / "stub.c").write_text(src + "\n")
        tc("common/bin/llvm-ar", "x", trim / lib, member, cwd=w)   # (into w: the tree is read-only in the container)
        tc("cc", "-mcpu=r3", "-mfprev1", "-Oz", "-flto", "-c", w / "stub.c", "-o", w / "stub.bc")
        tc("common/bin/llvm-link", w / member, f"-override={(w / 'stub.bc').resolve().relative_to(ROOT)}",
           "-o", w / "out.bc")
        shutil.copy(w / "out.bc", w / member)
        tc("common/bin/llvm-ar", "r", trim / lib, w / member)
    (trim / "key").write_text(key)
    return libs


# WiFi: the SDK's no-SDRAM builds (demo_audio) link the _sfc variants: smaller buffers, code from flash (fm1-radio's)
WIFI_LIBS = ["wl_wifi_sta_sfc.a", "wpasupplicant.a", "hsm.a"]
RADIO_LIBS = ["crypto_toolbox_Osize.a", "lib_ccm_aes.a", "wl_rf_common.a"]   # (either radio's)
# lwIP from the SDK's sources (its _sfc project's files and flags), with ble/lwip/lwipopts_sfc.h: a wider TCP window
LWIP_DIRS = ["src/api", "src/core", "src/core/ipv4", "src/netif", "port", "apps/sock_api", "apps/dhcp_srv", "apps/ntp"]
LWIP_SKIP = {"bridgeif.c", "bridgeif_fdb.c", "lowpan6.c", "lowpan6_ble.c", "lowpan6_common.c", "slipif.c", "zepif.c",
             "bt_ethernetif.c", "lte_ethernetif.c", "wired_ethernetif.c", "ext_wireless_ethernetif.c",
             "wifi_raw_ethernetif.c", "ethernetif.c"}
LWIP_CF = ["-D_POSIX_SOURCE", "-D_SYS_SELECT_H", "-DUSE_RTOS", "-DLIWP_USE_SMALL_MEMORY", "-Wno-unused-value"]
LWIP_INC = ["include_lib/net/device", "include_lib/net/device/eth", "include_lib/net/lwip_2_1_3/lwip/app",
            "include_lib/net/lwip_2_1_3/lwip/app/sock_api", "include_lib/net/lwip_2_1_3/lwip/app/dhcp_srv",
            "include_lib/net/lwip_2_1_3/lwip/port/arch", "include_lib/net/lwip_2_1_3/lwip/src/include/lwip",
            "include_lib/system/device", "include_lib/system/os/FreeRTOS/pi32_lto"]
WIFI_INC = ["include_lib/net/wifi", "include_lib/net/lwip_2_1_3/lwip/src/include",
            "include_lib/net/lwip_2_1_3/lwip/src/include/lwip", "include_lib/net/lwip_2_1_3/lwip/src/include/netif",
            "include_lib/net/lwip_2_1_3/lwip/port", "include_lib/net/lwip_2_1_3/lwip/port/arch", "include_lib/net/HSM"]
BLE_CF = ["-integrated-as", f"-mcpu={CPU}", "-mfprev1", "-fno-common", "-Oz", "-flto", "-fallow-pointer-null",
          "-fprefer-gnu-section", "-femulated-tls", "-fms-extensions", "-w", "-DSUPPORT_MS_EXTENSIONS",
          "-DCONFIG_RELEASE_ENABLE", "-DCONFIG_CPU_WL82", "-DCONFIG_FREE_RTOS_ENABLE", "-DCONFIG_THREAD_ENABLE",
          "-D__GCC_PI32V2__", "-DCONFIG_NEW_ECC_ENABLE", "-DCONFIG_SFC_ENABLE", "-DCONFIG_NO_SDRAM_ENABLE",
          "-DCONFIG_BT_ENABLE=1", "-mllvm", "-pi32v2-large-program=true"]


def bta_sim():
    """fm1.toml bt_audio_sim = true (with bt_audio, ble_stack = "own"): the host simulator and the browser emulator build
    with FM1B_BT_AUDIO, fm1-base's stand-in for Bluetooth audio (host/plat_host.c: the script's devices). Off by default:
    an app with Bluetooth audio keeps its own stand-in there (LOOM-8's and Polly's bt.c: without FM1B_BT_AUDIO)"""
    return bool(BLE and OWN and CONF.get("bt_audio") and CONF.get("bt_audio_sim"))


def bta_mem_flags():
    """fm1.toml bt_audio_mem -> flags: "app" lends Bluetooth audio's buffers (plat.h plat_bta_mem), "static" (the default)"""
    v = CONF.get("bt_audio_mem", "static")
    if v not in ("app", "static"):
        raise SystemExit(f'build: fm1.toml bt_audio_mem = "{v}": "app" or "static"')
    return ["-DFM1B_BTA_MEM=1"] if v == "app" and CONF.get("bt_audio") else []


def bta_buffer_flags():
    """fm1.toml bt_audio_buffer = N (with bt_audio): N packets of the stream held back, then sent evenly (bt/br/bt_pace.c)"""
    v = CONF.get("bt_audio_buffer", 0)
    if not isinstance(v, int) or isinstance(v, bool) or not 0 <= v <= 24:
        raise SystemExit(f"build: fm1.toml bt_audio_buffer = {v!r}: 0 to 24 packets (8.7 ms each)")
    return [f"-DFM1B_BTA_BUFFER={v}"] if v else []


def bta_jobs_flags():
    """fm1.toml bt_audio_jobs = true (with bt_audio): the app runs the stream's SBC frames as render jobs (plat.h
    plat_bta_job*, FM1B_BTA_JOBS). It needs cpu2 (the jobs' lock is the two cores'), and not cpu2_fallback: a second core
    retired in the middle of a job leaves its frame in flight and the lock's flag set, and the feed's flush would wait
    for it in the audio interrupt until the watchdog restarts"""
    if not CONF.get("bt_audio_jobs"):
        return []
    if not CONF.get("cpu2"):
        raise SystemExit("build: fm1.toml bt_audio_jobs = true needs cpu2 = true (the jobs' lock is the two cores')")
    if CONF.get("cpu2_fallback"):
        raise SystemExit("build: fm1.toml bt_audio_jobs = true does not go with cpu2_fallback = true (a second core retired "
                         "in the middle of a job leaves its frame in flight, and the feed would wait for it in the audio "
                         "interrupt until the watchdog restarts): leave cpu2_fallback off, a failure then restarts the FM-1")
    return ["-DFM1B_BTA_JOBS=1"]


def radio_units():
    """copy what the Bluetooth or WiFi build needs from the SDK into build/ble (the container sees only this tree);
    return the compile commands, the objects and the link's libraries"""
    import shutil
    sdk = Path(os.environ.get("AC79_SDK", Path.home() / "fw-AC79_AIoT_SDK"))
    dst = OUT / "ble" / "sdk"
    if not (dst / ".copied").exists():
        for d in ("include_lib", "apps/common/include", "apps/common/config/include", "apps/common/ble/include",
                  "apps/demo/demo_ble/include"):
            shutil.copytree(sdk / d, dst / d, dirs_exist_ok=True,
                            ignore=lambda dd, names: [n for n in names if (Path(dd) / n).is_file()
                                                      and not n.endswith((".h", ".hpp"))])
        (dst / "lib").mkdir(exist_ok=True)
        for f in BLE_LIBS:
            shutil.copy(sdk / "cpu/wl82/liba" / f, dst / "lib" / f)
        shutil.copy(sdk / "include_lib/newlib/pi32v2-lib/libcompiler_rt.a", dst / "lib")
        (dst / ".copied").write_text("")
    ble_config(sdk, dst)
    if WIFI and not (dst / ".copied_wifi").exists():
        for d in LWIP_DIRS:                       # lwIP's sources
            for c in (sdk / "lib/net/lwip_2_1_3" / d).glob("*.c"):
                if c.name not in LWIP_SKIP:
                    (dst / "lwip" / d).mkdir(parents=True, exist_ok=True)
                    shutil.copy(c, dst / "lwip" / d / c.name)
        for f in WIFI_LIBS:
            shutil.copy(sdk / "cpu/wl82/liba" / f, dst / "lib" / f)
        (dst / ".copied_wifi").write_text("")
    flags = [*inc(*(dst / d for d in BLE_INC + WIFI_INC * WIFI)), *inc(SRC / "ble" / "shim")]
    if WIFI:
        flags += ["-DSHIM_WIFI=1"]
    if CONF.get("ble_stack_kb"):                  # the Bluetooth tasks' stacks, KB each (default 8)
        flags.append(f"-DSHIM_STACK_WORDS={int(CONF['ble_stack_kb']) * 256}")
    if CONF.get("ble_heap_kb") and not WIFI:      # its heap, KB (default 24, in RAM)
        flags.append(f"-DSHIM_BLE_HEAP_KB={int(CONF['ble_heap_kb'])}u")
    o = OUT / "ble" / "o"
    o.mkdir(parents=True, exist_ok=True)
    units = [("cc", "-c", SRC / "ble" / "shim" / "ctx.S", "-o", o / "ctx.o")]
    objs = [o / "ctx.o"]
    # the SDK demo's app_config.h picks its BLE demo with #defines (a -D cannot override them): the peripheral alone
    # (TRANS_DATA_EN), or with ble_central one link as a peripheral and one as a central (TRANS_MULTI_BLE_EN: the
    # controller's link count, the multi-link stack). Written from the SDK's each build, as this one wants it
    cfg = "apps/demo/demo_ble/include/app_config.h"
    text = (sdk / cfg).read_text(errors="ignore")
    if BLE and CONF.get("ble_central"):
        flags.append("-DBLE_MIDI_CENTRAL=1")
        for old, new in (("#define TRANS_DATA_EN                             1",
                          "#define TRANS_DATA_EN                             0"),
                         ("#define TRANS_MULTI_BLE_EN                        0",
                          "#define TRANS_MULTI_BLE_EN                        1"),
                         ("#define TRANS_MULTI_BLE_SLAVE_NUMS                2",
                          "#define TRANS_MULTI_BLE_SLAVE_NUMS                1"),
                         ("#define TRANS_MULTI_BLE_MASTER_NUMS               2",
                          "#define TRANS_MULTI_BLE_MASTER_NUMS               1")):
            if old not in text:
                raise SystemExit(f"build: {cfg} in the SDK has changed: no {old!r}")
            text = text.replace(old, new)
    if (dst / cfg).read_text(errors="ignore") != text:
        (dst / cfg).write_text(text)
        for f in o.glob("*.o"):
            f.unlink()                            # (built for the other configuration)
    ble_only = [*(SRC / "ble" / "midi").glob("*.c"), *[dst / s for s in BLE_SDK_SRC]] if BLE else []
    for f in [*(SRC / "ble" / "shim").glob("*.c"), *ble_only]:
        units.append(("cc", *BLE_CF, *flags, "-c", f, "-o", o / (f.stem + ".o")))
        objs.append(o / (f.stem + ".o"))
    if WIFI:
        lwip_inc = [*inc(SRC / "ble" / "lwip"), *flags, *inc(*(dst / d for d in LWIP_INC))]
        for d in LWIP_DIRS:
            for f in sorted((dst / "lwip" / d).glob("*.c")):
                units.append(("cc", *BLE_CF, *LWIP_CF, *lwip_inc, "-c", f, "-o", o / ("lwip_" + f.stem + ".o")))
                objs.append(o / ("lwip_" + f.stem + ".o"))
        for f in (SRC / "ble" / "wifi").glob("*.c"):
            units.append(("cc", *BLE_CF, *LWIP_CF, *lwip_inc, "-c", f, "-o", o / ("wifi_" + f.stem + ".o")))
            objs.append(o / ("wifi_" + f.stem + ".o"))
        app_inc = inc(APP, SRC / "include", GEN, *(APP / d for d in CONF.get("include", []) + CONF.get("device_include", [])
                                                     + CONF.get("net_include", [])))
        for u in CONF.get("net", []):            # the app's network code: as the SDK builds code that talks lwIP
            for f in (sorted(APP.glob(u)) if any(ch in u for ch in "*?[") else [APP / u]):
                name = "net_" + "_".join(f.relative_to(APP).with_suffix("").parts) + ".o"
                units.append(("cc", *BLE_CF, *LWIP_CF, *CONF.get("net_cflags", []), *lwip_inc, *app_inc, "-c", f,
                              "-o", o / name))
                objs.append(o / name)
    linked = (BLE_LIBS if BLE else RADIO_LIBS) + WIFI_LIBS * WIFI
    if BLE and CONF.get("ble_trim") and CONF.get("ble_central"):
        raise SystemExit("build: ble_trim cuts the central's scan, connecting and GATT client: not with ble_central")
    trimmed = ble_trim(dst) if BLE and CONF.get("ble_trim") else {}
    libs = ["--start-group", *[trimmed.get(f, dst / "lib" / f) for f in linked], dst / "lib" / "libcompiler_rt.a",
            "--end-group"]
    return units, objs, libs


def usb_audio_flags():
    """fm1.toml's USB audio settings -> flags (the device's build, and the host simulator's: its USB audio model)"""
    flags = []
    for key, flag in (("usb_audio_in", "FM1B_UAC"), ("usb_audio_out", "FM1B_UAC_OUT")):
        if key in CONF and flag not in os.environ:
            flags.append(f"-D{flag}={int(bool(CONF[key]))}")
    if "usb_audio_in_channels" in CONF:
        ch = CONF["usb_audio_in_channels"]
        if "usb_audio_channels" in CONF:
            raise SystemExit("build: usb_audio_in_channels (the app fills every channel) or usb_audio_channels (the master "
                             "and the app's on 3..N): one way to fill the channels, not both")
        if "usb_audio_in_24bit" in CONF:
            raise SystemExit("build: usb_audio_in_24bit is gone: the depth follows usb_audio_in_channels")
        if ch not in (2, 4, 8) or isinstance(ch, bool):
            raise SystemExit(f"build: usb_audio_in_channels is 2, 4 or 8, not {ch!r}")
        flags += [f"-DFM1B_UAC_CH={ch}", "-DFM1B_UAC_CAPTURE=1", f"-DFM1B_UAC_24={int(ch <= 4)}"]   # (24-bit up to 4 channels: 8 fills a packet at 16)
    if "usb_audio_in_host_clock" in CONF:
        flags.append(f"-DFM1B_UAC_HOST_CLOCK={int(bool(CONF['usb_audio_in_host_clock']))}")
    if "usb_audio_out_feedback" in CONF:
        flags.append(f"-DFM1B_UAC_OUT_FEEDBACK={int(bool(CONF['usb_audio_out_feedback']))}")
    if "usb_audio_out_24bit" in CONF:
        flags.append(f"-DFM1B_UAC_OUT_24={int(bool(CONF['usb_audio_out_24bit']))}")
    v = CONF.get("usb_audio_mem", "static")
    if v not in ("app", "static"):
        raise SystemExit(f'build: fm1.toml usb_audio_mem = "{v}": "app" or "static"')
    if v == "app":                                  # the rings lent by the app while the computer streams (plat_usb_audio_mem)
        flags.append("-DFM1B_UAC_MEM=1")
    flags += usb_audio_names()
    return flags


def usb_audio_names():
    """fm1.toml usb_audio_split and the names it gives the two audio functions and the input's channels -> flags"""
    keys = ("usb_audio_in_name", "usb_audio_out_name", "usb_audio_in_channel_names")
    split = bool(CONF.get("usb_audio_split"))
    if not split:
        if any(k in CONF for k in keys):
            raise SystemExit(f"build: {', '.join(k for k in keys if k in CONF)} need usb_audio_split = true")
        return ["-DFM1B_UAC_SPLIT=0"] if "usb_audio_split" in CONF else []

    def name(v, key):
        if not isinstance(v, str) or not v or len(v) > 31 or not all(" " <= c <= "~" and c not in '"\\' for c in v):
            raise SystemExit(f"build: {key} {v!r}: 1..31 ASCII characters, no quote or backslash")
        return v
    flags = ["-DFM1B_UAC_SPLIT=1"]
    for key, macro in (("usb_audio_in_name", "FELUCCA_UAC_IN_NAME"), ("usb_audio_out_name", "FELUCCA_UAC_OUT_NAME")):
        if key in CONF:
            flags.append(f'-D{macro}="{name(CONF[key], key)}"')
    if "usb_audio_in_channel_names" in CONF:
        names, ch = CONF["usb_audio_in_channel_names"], CONF.get("usb_audio_in_channels", 2)
        if not isinstance(names, list) or len(names) != ch:
            raise SystemExit(f"build: usb_audio_in_channel_names: {ch} names, one a channel (usb_audio_in_channels)")
        flags.append("-DFELUCCA_UAC_CH_NAMES=" + ",".join(f'"{name(n, "usb_audio_in_channel_names")}"' for n in names))
    return flags


USB_DESCRIPTOR_KEYS = {      # fm1.toml keys that change the USB descriptors -> the value that leaves them as before
    "usb_audio_in": True, "usb_audio_out": True, "usb_audio_first": False, "usb_iad": False, "usb_audio_channels": 2,
    "usb_audio_in_channels": None, "usb_audio_in_host_clock": False, "usb_audio_out_feedback": False,
    "usb_audio_out_24bit": False, "usb_audio_split": False, "usb_audio_in_name": None, "usb_audio_out_name": None,
    "usb_audio_in_channel_names": None}


def usb_serial_mix(conf):
    """the digest of fm1.toml's USB audio configuration and id_prefix for the USB serial number: 24 hex digits (the
    12 bytes device/usb_serial_mix.h mixes into the chip's ID), or None when every option is at its default (the serial
    is then the chip's alone, as before). The same for the same configuration and id_prefix, whatever the order of the
    keys; a key set to its default counts as not set (usb_midi_last's default is true, false with usb_audio_split)"""
    on = {}
    for key, default in USB_DESCRIPTOR_KEYS.items():
        if key in conf and conf[key] != default:
            on[key] = list(conf[key]) if isinstance(conf[key], (list, tuple)) else conf[key]
    split_default = int(not conf.get("usb_audio_split"))
    if "usb_midi_last" in conf and int(conf["usb_midi_last"]) != split_default:
        on["usb_midi_last"] = int(conf["usb_midi_last"])
    on = {k: (int(v) if isinstance(v, bool) else v) for k, v in on.items()}
    if not on:
        return None
    text = json.dumps({"id_prefix": conf.get("id_prefix", "FM-1_0"), "usb": on}, sort_keys=True, separators=(",", ":"))
    return hashlib.sha256(("fm1-usb-serial-1:" + text).encode()).hexdigest()[:24].upper()


def usb_serial_flags():
    """fm1.toml usb_serial -> flags: the bsp's serial function, and with USB audio options set the digest of the
    configuration it mixes in (usb_serial_mix; none: the flag of the firmwares out there, alone)"""
    if not CONF.get("usb_serial"):
        return []
    flags = ["-DFELUCCA_USB_SERIAL_FN=fm1_usb_serial"]
    digest = usb_serial_mix(CONF)
    if digest:
        flags.append(f'-DFM1B_USB_SERIAL_MIX="{digest}"')
    return flags


def usb_serial_note(conf):
    """the note build_app prints (stderr, no flag, nothing in the image) when a USB audio option is on without
    usb_serial = true: the digest of usb_serial_mix is part of the serial only with it, so a computer would keep taking
    this firmware for the same device as before; None otherwise"""
    if conf.get("usb_serial") or usb_serial_mix(conf) is None:
        return None
    return ("note: fm1.toml turns on USB audio options without usb_serial = true: a computer keeps treating this firmware "
            "as the same device as before (Windows binds drivers by VID/PID/serial); set usb_serial = true so the "
            "configuration is part of the serial")


def cache_ram_ways():
    """fm1.toml cache_ram_ways: the data cache's ways used as RAM, 0 (none: off), 2, 4, 6 or 7 (FM1B_CACHE_RAM=N in the
    environment over it)"""
    v = os.environ.get("FM1B_CACHE_RAM")
    n = int(v) if v is not None and v.isdigit() else CONF.get("cache_ram_ways", 0)
    if not isinstance(n, int) or isinstance(n, bool) or n not in (0, 2, 4, 6, 7):
        raise SystemExit(f"fm1.toml cache_ram_ways {n!r}: 0, 2, 4, 6 or 7 (of the data cache's 8 ways)")
    return n


BOOT_PACKED = None                                # (raw, packed) bytes of the boot-packed load images, or None
def cpu2_stack_flags():
    """fm1.toml cpu2_stack: the second core's job stack, for its entry's unit and the platform's (none: felucca-bsp's
    2816 B, the build as before)"""
    n = CONF.get("cpu2_stack")
    if n is None:
        return []
    if not isinstance(n, int) or isinstance(n, bool) or n % 8 or not 1024 <= n <= 16384:
        raise SystemExit(f"fm1.toml cpu2_stack {n!r}: bytes, a multiple of 8, 1024..16384")
    return [f"-DFM1_CPU1_USTACK_BYTES={n}"]


def write_sizes(img, syms):
    """OUT/sizes.json: this build's budgets, whether or not it fits (a caller that sizes configurations reads it, as
    a configuration builder does): flash = the app image against the app slot, ram = .data+.bss, pool, ramtext = the RAM code"""
    def sym(name):
        mm = re.search(r"^([0-9a-f]+) .*\s" + name + r"$", syms, re.M)
        return int(mm.group(1), 16) if mm else 0
    sizes = {"flash": len(img), "ram": sym("_bss_end") - sym("_data_start"), "pool": sym("_pool_end") - sym("_pool_start"),
             "ramtext": sym("_rt_end") - sym("_rt_start"), "app_slot": app_slot()}
    (OUT / "sizes.json").write_text(json.dumps(sizes, indent=1) + "\n")


def pack_ble_rf_tables(tables_bytes):
    """UPKR-pack ble_rf_prog inside generated ble_rf_tables.h (reuses boot_upkr + cv_px at radio start)."""
    import binascii
    text = tables_bytes.decode("utf-8")
    m = re.search(r"static const uint8_t ble_rf_prog\[(\d+)\]\s*=\s*\{([^}]+)\};", text, re.S)
    if not m:
        return tables_bytes
    raw = bytes(int(x, 0) for x in re.findall(r"0x[0-9a-fA-F]+|\d+", m.group(2)))
    if len(raw) != int(m.group(1)):
        raise SystemExit(f"build: ble_rf_prog length mismatch ({len(raw)} vs {m.group(1)})")
    packed = boot_pack.pack_upkr(raw)
    if len(packed) >= len(raw):
        return tables_bytes
    crc = binascii.crc_hqx(raw, 0)
    rows = [
        "    " + ", ".join(f"0x{b:02X}" for b in packed[i:i + 24])
        for i in range(0, len(packed), 24)
    ]
    repl = (
        "#define BLE_RF_PROG_PACKED 1\n"
        f"#define BLE_RF_PROG_RAW_LEN {len(raw)}u\n"
        f"#define BLE_RF_PROG_CRC16 0x{crc:04x}u\n"
        f"static const uint8_t ble_rf_prog_pk[{len(packed)}] = {{\n"
        + ",\n".join(rows)
        + "\n};\n"
        "static uint8_t (*ble_rf_prog_ptr)[BLE_RF_PROG_RAW_LEN];\n"
        "#define ble_rf_prog (*ble_rf_prog_ptr)"
    )
    return (text[:m.start()] + repl + text[m.end():]).encode("utf-8")


def wifi_own_flags(host=False):
    """the own Wi-Fi stack's switches and include directories (the host's: its simulated radio, host/wifi_air.c)"""
    if not WIFI_OWN:
        return []
    I = (lambda *d: [f"-I{Path(x).resolve()}" for x in d]) if host else inc   # (the host's compiler: absolute paths)
    f = ["-DFM1B_WIFI=1", "-DFM1B_WIFI_OWN=1", *I(SRC / "wifi")]
    if host:
        f = [*I(SRC / "host" / "wifi_fake"), *f]
    else:                                           # felucca-bsp fm1_ble_rf.h: the radio's start keeps the Wi-Fi IQ entries
        f.append("-DFM1_RF_WIFI_IQ=1")              # (the tuning's stored calibration); Bluetooth-only builds keep none
    if LINK:
        f += ["-DFM1B_LINK=1", *I(SRC / "link")]
    if WIFI_AP:
        f.append("-DFM1B_WIFI_AP=1")
        if WIFI_AP_PSQ:                             # power save: frames held for dozing clients (device/wifi_own_ap.c)
            f.append(f"-DFM1B_WIFI_AP_PSQ={WIFI_AP_PSQ}")
    if CONF.get("wifi_remote"):                     # the Wi-Fi remote: mirror, the app's SysEx, MIDI (device/wifi_remote.c)
        f.append("-DFM1B_WIFI_REMOTE=1")
    if CONF.get("wifi_ap_digits"):                  # the password made for the FM-1's own network: 8 digits (wifi/wifi_nets.h)
        f.append("-DFM1B_WIFI_AP_DIGITS=1")
    if CONF.get("wifi_jank"):                       # MODE JANK: open frames, no keys (plat.h FM1B_WIFI_JANK)
        f.append("-DFM1B_WIFI_JANK=1")
    if CONF.get("usb_net"):                         # the USB network adapter (plat.h plat_usb_net_*)
        f.append("-DFM1B_USB_NET=1")
    v = CONF.get("wifi_mem", "static")
    if v not in ("app", "static"):
        raise SystemExit(f'build: fm1.toml wifi_mem = "{v}": "app" or "static"')
    if v == "app":                                  # Link's node and the access point's state lent (plat.h plat_link_mem)
        f.append("-DFM1B_WIFI_MEM=1")
    return f


def build_app():
    flags = [*CFLAGS, *FPU, *inc(BSP / "chip", BSP / "boards" / "fm1", SRC / "device", SRC / "include", SRC / "lib", APP, GEN,
                                 *(APP / d for d in CONF.get("include", []) + CONF.get("device_include", [])))]
    if CONF.get("boot_pack") == "upkr":
        flags.append("-DFM1B_BOOT_UPKR=1")
    if BLE and OWN:                               # the own stack: its units in the unity build (device/bt_own.c)
        flags += ["-DFM1B_BLE=1", "-DFM1B_BLE_OWN=1", *inc(SRC / "bt" / "ble", SRC / "bt" / "br")]
        if CONF.get("ble_central"):
            flags.append("-DFM1B_BLE_CENTRAL=1")
            if CONF.get("ble_central") == 3:      # the central without pairing (bt/ble/ble_cfg.h BLE_CENTRAL 3)
                flags.append("-DBLE_CENTRAL=3")
        if CONF.get("bt_audio"):                   # Bluetooth audio out (A2DP source, bt/br)
            flags += ["-DFM1B_BT_AUDIO=1", *bta_mem_flags()]
            flags += bta_buffer_flags()            # the stream's buffer (bt_pace.c)
            flags += bta_jobs_flags()              # the app's render jobs encode the SBC frames (plat_bta_job*)
            if CONF.get("bt_log"):                 # its step-by-step lines on the radio's log (fm1_remote.py log)
                flags.append("-DFM1B_BT_LOG=1")
        if CONF.get("ble_midi_time"):              # BLE MIDI in by the sender's time (plat_midi_in_t24), transport not held
            flags.append("-DFM1B_BLE_MIDI_TIME=1")
        if CONF.get("ble_pairing"):                # pairing and an encrypted link (LE legacy, Just Works; the bond kept)
            flags += ["-DBLE_LL_ENC=1", "-DBLE_SMP_LEGACY=1"]
        if CONF.get("ble_remote") or os.environ.get("FM1B_BLE_REMOTE") == "1":   # the remote over Bluetooth (test builds)
            flags.append("-DFM1B_BLE_REMOTE=1")
        if CONF.get("ble_diag") is False:          # the link layer's diagnostics left out (bt/ble/ble_diag.h)
            flags.append("-DBLE_DIAG=0")
        GEN.mkdir(parents=True, exist_ok=True)    # the radio's start-up program (fm1_ble_rf.h includes it)
        tables = (BSP / "chip" / "ble_rf_tables_v15.h").read_bytes()   # (Apache-2.0: JieLi's rf_init, from V15)
        if CONF.get("boot_pack") == "upkr" and CONF.get("ble_rf_pack", True):
            tables = pack_ble_rf_tables(tables)
        if not (GEN / "ble_rf_tables.h").exists() or (GEN / "ble_rf_tables.h").read_bytes() != tables:
            (GEN / "ble_rf_tables.h").write_bytes(tables)
    elif BLE:
        flags += ["-DFM1B_BLE=1", *inc(SRC / "ble" / "shim")]
        if CONF.get("ble_central"):
            flags.append("-DFM1B_BLE_CENTRAL=1")
    if WIFI:
        flags += ["-DFM1B_WIFI=1", "-DSHIM_WIFI=1", *inc(SRC / "ble" / "shim")]
    flags += wifi_own_flags()
    flags += opt_flags()
    flags += usb_audio_flags()
    if CONF.get("usb_audio_first"):
        flags.append("-DFELUCCA_UAC_AS_FIRST=1")
    if CONF.get("usb_console") and "FM1B_CDC" not in os.environ:
        if CONF.get("usb_audio_out_feedback") or CONF.get("usb_audio_split"):
            raise SystemExit("build: usb_console's endpoint (EP3) is usb_audio_out_feedback's and usb_audio_split's: "
                             "not with them")
        flags.append("-DFM1B_CDC=1")              # the USB serial console (device/console.c)
    midi_last = CONF.get("usb_midi_last", not CONF.get("usb_audio_split"))   # (the bsp leaves it out without the USB audio input)
    if midi_last not in (True, False, 0, 1, 2):
        raise SystemExit(f"fm1.toml: usb_midi_last is true, false or 2, not {midi_last!r}")
    if CONF.get("usb_audio_split") and (midi_last or CONF.get("usb_iad")):
        raise SystemExit("build: usb_audio_split has its own interface order and IADs: not with usb_midi_last or usb_iad")
    flags.append(f"-DFELUCCA_UAC_MIDI_LAST={int(midi_last)}")
    if CONF.get("usb_iad"):
        flags.append("-DFELUCCA_UAC_IAD=1")
    if CONF.get("crash_history") or CONF.get("debug_stats"):
        flags.append("-DFM1B_CRASHLOG=1")         # the crash history in flash (device/crashlog.c, stacks.c)
    if CONF.get("debug_stats"):
        flags.append("-DFM1B_DBGSTATS=1")         # the debug stats in flash (device/dbgstats.c)
    if CONF.get("midi_stamp") and "FM1B_MIDI_STAMP" not in os.environ:
        flags.append("-DFM1B_MIDI_STAMP=1")       # MIDI in stamped where it lands (plat_midi_in_t24; unity.c)
    for flag in ("FM1B_CDC", "FM1B_UAC", "FM1B_UAC_OUT", "FM1B_TRS", "FM1B_MIDI_STAMP", "FM1B_ERASE_SLICED", "FM1B_BT_STATS"):
        v = os.environ.get(flag)    # unset: fm1.toml's, the app's (app.h) or the platform's default (device/unity.c)
        if v in ("0", "1"):
            flags.append(f"-D{flag}={v}")
    flags.append(f'-DFELUCCA_ID="{PRODUCT}"')
    for key, macro in (("usb_manufacturer", "FELUCCA_USB_MANUFACTURER"), ("usb_product", "FELUCCA_USB_PRODUCT")):
        if CONF.get(key):
            flags.append(f'-D{macro}="{CONF[key]}"')
    flags += usb_serial_flags()                   # a serial number from the chip's ID (device/plat_fm1.c)
    note = usb_serial_note(CONF)                  # USB audio options without usb_serial: a text only, the flags as they were
    if note:
        print(note, file=sys.stderr)
    if CONF.get("usb_name_fn"):                   # the product name asked of the app at run time (felucca-bsp chip/usb.c)
        fn = CONF["usb_name_fn"]
        if not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", fn):
            raise SystemExit(f"build: usb_name_fn = {fn!r}: a C function name")
        flags.append(f"-DFELUCCA_USB_NAME_FN={fn}")
    if VERSION:
        flags.append(f'-DAPP_VERSION="{VERSION}"')
    flags.append(f"-DFM1B_BUILD={build_id():#010x}u")   # (the crash history's records carry it: device/crashlog.c)
    if CONF.get("audio_aside") or CONF.get("audio_ahead"):   # each half rendered aside, copied in while the DMA's half is free
        flags.append("-DFM1B_AUDIO_ASIDE=1")
    if CONF.get("audio_ahead"):                  # and a block ahead
        flags.append("-DFM1B_AUDIO_AHEAD=1")
    clk = CONF.get("cpu_clock", 360)
    if clk not in (360, 396):
        raise SystemExit(f"fm1.toml: cpu_clock is 360 or 396, not {clk!r}")
    if clk == 396:
        flags.append("-DFM1B_CPU_396=1")
        print("WARNING: cpu_clock = 396 runs the CPU past the FM-1's stock 360 MHz (JieLi's top, not for mass production).\n"
              "         Tried on one FM-1 only: a unit that can't take it falls back to 360 after two hung starts.\n"
              "         Try it on several FM-1s before a release, and say so in the release notes.", file=sys.stderr)
        if RELEASE:
            print(f"WARNING: release {RELEASE} is built with cpu_clock = 396.", file=sys.stderr)
    hz = input_hz()
    if hz != 10000:
        flags.append(f"-DFM1B_INPUT_HZ={hz}")    # the input scan's rate (device/unity.c, fm1_input.h FM1_INPUT_HZ)
        input_hz_warn(hz)
    if CPU2:
        flags += ["-DFM1_CPU1=1", f"-DFM1_CPU1_FALLBACK={int(bool(CONF.get('cpu2_fallback')))}"]
        flags += cpu2_stack_flags()
    o2 = [f if f != "-Os" else "-O2" for f in flags]
    os_units = os_files()                         # those o2 units at -Os (fm1.toml os)
    unity_opt = CONF.get("unity_opt", "s")        # the unity build's level: -Os, or -Oz (the o2 units stay -O2)
    if unity_opt not in ("s", "z"):
        raise SystemExit(f"fm1.toml: unity_opt is \"s\" or \"z\", not {unity_opt!r}")
    flags = [f"-O{unity_opt}" if f == "-Os" else f for f in flags]
    ir = CONF.get("ir_pass")                      # the app's pass over the IR (see the top)
    ir_out = ["-S", "-emit-llvm", "-Xclang", "-disable-llvm-optzns"] if ir else ["-c"]   # (IR: -S, so no -c: clang warns "-c unused")
    units = [("cc", "-c", BSP / "chip" / "crt0.S", "-o", OUT / "crt0.o"),
             ("cc", "-c", BSP / "chip" / "fm1_vec.S", "-o", OUT / "fm1_vec.o"),
             ("cc", "-c", BSP / "chip" / "fm1_isr.S", "-o", OUT / "fm1_isr.o"),
             ("cc", *flags, *ir_out, SRC / "device" / "unity.c", "-o", OUT / ("unity.ll" if ir else "unity.o")),
             ("cc", *flags, "-S", "-emit-llvm", store_probe(), "-o", OUT / "store_probe.ll")]
    objs = [OUT / "crt0.o", OUT / "fm1_vec.o", OUT / "fm1_isr.o", OUT / "unity.o"]
    if CPU2:                                      # the second core's entry and stacks
        units.append(("cc", *cpu2_stack_flags(), "-c", BSP / "chip" / "fm1_cpu1.S", "-o", OUT / "fm1_cpu1.o"))
        objs.append(OUT / "fm1_cpu1.o")
    for a in CONF.get("asm", []):                 # the app's own assembly units
        o = OUT / ("asm_" + "_".join((APP / a).relative_to(APP).with_suffix("").parts) + ".o")
        units.append(("cc", "-c", APP / a, "-o", o))
        objs.append(o)
    (OUT / "o2").mkdir(parents=True, exist_ok=True)
    o2_more = [*CONF.get("o2_cflags", []),
               *[a for h in CONF.get("o2_include", []) for a in ("-include", str((APP / h).resolve().relative_to(ROOT)))]]
    o2_units = []
    for f in o2_files():
        o = OUT / "o2" / (unit_name(f) + ".o")
        units.append(("cc", *o2_level(o2, f, os_units), *o2_more, *inc(f.parent), *ir_out, f, "-o",
                      o.with_suffix(".ll") if ir else o))
        objs.append(o)
        o2_units.append((f, o))
    jieli = (BLE and not OWN) or WIFI             # JieLi's libraries linked (the shim, LTO)
    b_units, b_objs, b_libs = radio_units() if jieli else ([], [], [])
    tc_all(*units, *b_units)
    errors = store_errors(*store_values((OUT / "store_probe.ll").read_text()))
    if errors:                                    # (the store refuses those sectors at run time: st_erase -8)
        raise SystemExit("build: app.h's store is not where the store may be:\n  " + "\n  ".join(errors))
    if ir:                                        # the pass, then each unit's code from its IR at its own level
        def ir_pass(src, dst, unit=None):
            r = subprocess.run([sys.executable, str(APP / ir), str(src), str(dst), *([unit] if unit else [])],
                               capture_output=True, text=True)
            sys.stdout.write(r.stdout)
            if r.returncode:
                sys.stderr.write(r.stderr)
                raise SystemExit(f"build: {ir} failed")
        ir_pass(OUT / "unity.ll", OUT / "unity.pass.ll")
        for f, o in o2_units:
            ir_pass(o.with_suffix(".ll"), o.with_suffix(".pass.ll"), os.path.relpath(f, APP))
        opt = [f for f in flags if not f.startswith(("-I", "-D", "-W"))]
        cg = [("cc", *opt, "-c", OUT / "unity.pass.ll", "-o", OUT / "unity.o"),
              *[("cc", *o2_level(opt, f, os_units), "-c", o.with_suffix(".pass.ll"), "-o", o)
                for f, o in o2_units]]
        if os.environ.get("FM1B_OPT_IR") == "1" or CONF.get("stack_check"):   # each unit's IR as its code is made from it (the optimiser's
            # output, the backend's input: tools/stack_depth.py resolves the indirect calls on it)
            cg += [(*c[:-4], "-S", "-emit-llvm", c[-3], "-o", Path(str(c[-1])).with_suffix(".opt.ll")) for c in cg]
        tc_all(*cg)
    elf = OUT / (NAME + ".elf")
    # unreferenced functions (each in its own section: -ffunction-sections) are dropped: the DSP keeps
    # mono reference paths for the host tests that the firmware no longer calls. The BT libraries are LTO
    # bitcode: the linker needs the toolchain's LLVM plugin
    lto = ["--plugin", "/opt/jieli/pi32v2/bin/LLVMgold.so" if use_docker() else str(toolchain() / "pi32v2/bin/LLVMgold.so"),
           f"--plugin-opt=mcpu={CPU}", "--plugin-opt=-pi32v2-large-program=true"] if jieli else []
    global LAYOUT
    ld = SRC / "device" / ("app_wifi.ld" if WIFI else "app_packed.ld" if ram_packed() else "app.ld")
    if app_slot() != APP_SLOT:    # a bigger slot (app_end): the script with XIP that long
        text = ld.read_text()
        room = 0x10000 if "_app_xip_end" in text else 0   # (app.ld: the slot and 64 KB, the image before boot_pack packs it)
        text, n = re.subn(r"(XIP\s*\(rx\)\s*:\s*ORIGIN = 0x02000120, LENGTH = )0x[0-9A-Fa-f]+",
                          rf"\g<1>{app_slot() + room:#X}".replace("0X", "0x"), text)
        if n != 1:
            raise SystemExit(f"build: {ld.name}: no XIP line to give the slot")
        text = text.replace("ORIGIN(XIP) + 0x8DFBC;", f"ORIGIN(XIP) + {app_slot():#x};")
        ld = OUT / ld.name
        ld.write_text(text)
    if not WIFI and stacks() != STACKS:          # (other stack sizes: the SRAM's end and the bands moved)
        ld = stack_script(ld)
    LAYOUT = memory_regions(ld.read_text())
    tc("pi32v2/bin/ld", *lto, "--gc-sections", "-e", "_start", "-T", ld, *objs, *b_objs,
       *b_libs, "-o", elf)
    for sect in ("text.bin", "data.bin", "ramtext.bin"):
        (OUT / sect).unlink(missing_ok=True)
    *_, syms, dis, rt = tc_all(("common/bin/objcopy", "-O", "binary", "-j", ".text", elf, OUT / "text.bin"),
                               ("common/bin/objcopy", "-O", "binary", "-j", ".data", elf, OUT / "data.bin"),
                               ("common/bin/objcopy", "-O", "binary", "-j", ".ram_text", elf, OUT / "ramtext.bin"),
                               ("common/bin/objdump", "-t", elf),
                               ("common/bin/objdump", "-d", f"-mcpu={CPU}", elf),
                               ("common/bin/objdump", "-d", f"-mcpu={CPU}", "-j", ".ram_text", elf))
    if OPEN:                                      # (JieLi's objdump's text, for the checks)
        dis, rt = open_dis(dis, syms), open_dis(rt, syms)
    (OUT / (NAME + ".dis")).write_text(dis)

    def symv(name):
        return int(re.search(r"^([0-9a-f]+) .*\s" + name + r"$", syms, re.M).group(1), 16)
    img = bytearray((OUT / "text.bin").read_bytes())
    if CONF.get("boot_pack"):                     # .ram_text and .data packed from _rt_load
        global BOOT_PACKED                        # (tools/boot_pack.py, Melodee's), main_fm1.c unpacks them
        raw = [(OUT / sect).read_bytes() if (OUT / sect).exists() else b"" for sect in boot_pack.SECTIONS]
        load = symv("_rt_load")
        if load % 4 or load - APP_XIP < len(img):
            raise SystemExit(f"_rt_load {load:#x}: not word aligned, or over the image")
        img += b"\xff" * (load - APP_XIP - len(img))
        packed = boot_pack.pack_images(raw, upkr=CONF["boot_pack"] == "upkr")
        img += packed
        BOOT_PACKED = (sum(map(len, raw)), len(packed))
        img += b"\xff" * (-len(img) % 4)
        (OUT / (NAME + ".bin")).write_bytes(img)
        return bytes(img), syms, dis, rt
    # .ram_text and .data follow .text at their load addresses; crt0 copies them by words
    for sect, lname in (("ramtext.bin", "_rt_load"), ("data.bin", "_data_load")):
        load = symv(lname)
        if load % 4:
            raise SystemExit(f"{lname} {load:#x} is not word aligned")
        blob = (OUT / sect).read_bytes() if (OUT / sect).exists() else b""
        if blob:
            if load - APP_XIP < len(img):
                raise SystemExit(f"{lname} overlaps the image")
            img += b"\xff" * (load - APP_XIP - len(img))
            img += blob
    img += b"\xff" * (-len(img) % 4)
    (OUT / (NAME + ".bin")).write_bytes(img)
    return bytes(img), syms, dis, rt


STACKS = (24320, 7936)          # device/app.ld's main and interrupt stacks, each above a 256-byte guard band
STACK_TOP = 0x01C7C000          # (the interrupts' top: the reset-kept record, NOINIT, is above it)


def ram_packed():
    """fm1.toml ram_layout: "fixed" (the default: device/app.ld's three regions) or "packed" (device/app_packed.ld,
    one SRAM budget) -> True for packed"""
    v = CONF.get("ram_layout", "fixed")
    if v not in ("fixed", "packed"):
        raise SystemExit(f"build: fm1.toml ram_layout = {v!r}: \"fixed\" or \"packed\"")
    if v == "packed" and WIFI:
        raise SystemExit("build: fm1.toml ram_layout = \"packed\": not with JieLi's Wi-Fi (app_wifi.ld's fixed map)")
    return v == "packed"


def stacks():
    """fm1.toml main_stack / irq_stack -> (main, irq) bytes"""
    out = []
    for key, dflt, lo in (("main_stack", STACKS[0], 2048), ("irq_stack", STACKS[1], 2048)):
        n = CONF.get(key, dflt)
        if not isinstance(n, int) or n % 256 or not lo <= n <= dflt:
            raise SystemExit(f"build: fm1.toml {key} = {n}: a multiple of 256, {lo}..{dflt}")
        out.append(n)
    if WIFI and tuple(out) != STACKS:
        raise SystemExit("build: fm1.toml main_stack / irq_stack: not with JieLi's Wi-Fi (app_wifi.ld's fixed map)")
    if tuple(out) != STACKS and not ram_packed():
        raise SystemExit("build: fm1.toml main_stack / irq_stack: only with ram_layout = \"packed\" (device/app_packed.ld)")
    return tuple(out)


def stack_script(ld):
    """-> OUT/app_packed.ld with the stacks of fm1.toml (stacks()): each above its guard band, under the interrupts' top
    (STACK_TOP); SRAM up to the first band (the ASSERT keeps them together)"""
    main, irq = stacks()
    g1 = STACK_TOP - irq - 256
    g0 = g1 - main - 256
    text = ld.read_text()
    text, n1 = re.subn(r"(SRAM\s*\(rwx\)\s*:\s*ORIGIN = 0x01C00000, LENGTH = )0x74000", rf"\g<1>{g0 - 0x01C00000:#x}", text)
    text, n2 = re.subn(r"_guard0 = 0x01C74000; _ustack_lo = 0x01C74100; _ustack_top = 0x01C7A000;",
                       f"_guard0 = {g0:#010x}; _ustack_lo = {g0 + 256:#010x}; _ustack_top = {g1:#010x};", text)
    text, n3 = re.subn(r"_guard1 = 0x01C7A000; _sstack_lo = 0x01C7A100; _sstack_top = 0x01C7C000;",
                       f"_guard1 = {g1:#010x}; _sstack_lo = {g1 + 256:#010x}; _sstack_top = {STACK_TOP:#010x};", text)
    if (n1, n2, n3) != (1, 1, 1):
        raise SystemExit(f"build: {ld.name}: the stacks' lines not found (main_stack / irq_stack)")
    out = OUT / ld.name
    out.write_text(text)
    return out


def stack_check(dis):
    """fm1.toml stack_check: (errors, notes) of the stacks' static worst (tools/stack_depth.py) against their sizes"""
    import stack_depth
    irs = [p.read_text(errors="replace") for p in sorted(OUT.rglob("*.opt.ll"))]
    if not irs:
        return ["stack_check: no optimised IR (OUT/*.opt.ll)"], []
    words = stack_depth.elf_words(OUT / (NAME + ".elf"))
    bounds = {k: int(v) for k, v in (b.split("=") for b in CONF.get("stack_bounds", []))}
    r = stack_depth.analyse(dis, words, irs, bounds)
    errors, notes = [], []
    bad = {k: v for k, v in r["notes"].items() if v and k in ("recursion", "var", "indirect, all taken")}
    if stack_depth.STRADDLE:
        bad["tables' ends"] = stack_depth.STRADDLE[:8]
    for k, v in bad.items():
        errors.append(f"stack_check: {k}: {', '.join(v[:8])} (not bounded: tools/stack_depth.py)")
    main, irq = stacks()
    for what, d, path, size in (("main", r["main"][0], r["main"][1], main),
                                ("interrupt", r["irq_total"], [p[2][-1] for p in r["irq"] if p[2]], irq)):
        line = f"{what} stack: {d:,} B at most (static) of {size:,} ({' > '.join(path[-4:])})"
        if d > size:
            errors.append(f"{line}: over (fm1.toml {'main' if what == 'main' else 'irq'}_stack)")
        elif stack_depth.need(d) > size:
            notes.append(f"{line}: under its margin, {stack_depth.need(d):,} B wanted")
        else:
            notes.append(line)
    return errors, notes


def memory_regions(script):
    """a linker script's MEMORY regions: {name: (origin, length)} (lengths in hex, decimal or K)"""
    block = re.search(r"\bMEMORY\s*\{(.*?)\}", script, re.S)
    if not block:
        raise SystemExit("build: the linker script has no MEMORY block")

    def num(v):
        return int(v[:-1]) * 1024 if v.endswith("K") else int(v, 0)
    return {m.group(1): (num(m.group(2)), num(m.group(3))) for m in re.finditer(
        r"^\s*(\w+)\s*\([a-z]+\)\s*:\s*ORIGIN\s*=\s*(\w+)\s*,\s*LENGTH\s*=\s*(\w+)", block.group(1), re.M)}


def mul64_near_loads(dis, window=4):
    """functions with a load in flight beside a 32x32->64-bit multiply (rN_rM = rA * rB): one up to two instructions
    before it, or one after it before its product is used (using it waits for the multiply). On the FM-1 such code
    now and then leaves a register a bit off, most of all beside 16-bit loads (felucca-bsp docs/CPU.md); a
    multiply in a helper of its own (noinline) is clear of it"""
    # vsnprintf (ble/wifi): its 64-bit digits are a divide and a multiply a few times a log line, not a hot loop
    found, fn, body, skip = [], "", [], set(CONF.get("mul64_check_skip", [])) | {"vsnprintf"}

    def scan():
        for i, ins in enumerate(body):
            m = re.match(r"(r\d+)_(r\d+) [+-]?= r\d+ \* r\d+", ins)
            if not m:
                continue
            dst = {m.group(1), m.group(2)}
            before = [b for b in body[max(0, i - 2):i] if not re.search(r"\bcall\b", b)]
            if any(re.search(r"= [hbd]?\[", b) for b in before):
                return True
            for b in body[i + 1:i + 1 + window]:
                # (as half of a pair too, r1_r0 >>= 24: "_" is a word character, so \b does not end a name there)
                if any(re.search(r"(?<![A-Za-z0-9])" + r + r"(?![0-9])", b) for r in dst):
                    break                       # the product used: the multiply has finished
                if re.search(r"= [hbd]?\[", b):
                    return True
        return False

    for ln in dis.splitlines() + ["end:"]:
        mm = LINE.match(ln)
        if not mm:
            m2 = re.match(r"^([A-Za-z_.$][\w.$]*):$", ln.strip())
            if m2 and not m2.group(1).startswith(".GJT"):   # (a jump table's piece: still the function before it)
                if fn and not fn.startswith("__") and fn.split(".")[0] not in skip and scan() and fn not in found:
                    found.append(fn)
                fn, body = m2.group(1), []
            continue
        body.append(mm.group(3))
    return found


def check(img, syms, dis, rt):
    import ramcode                                # (tools/, on the path above)
    errors, notes = [], []
    m = re.search(r"^([0-9a-f]+) .*\s_start$", syms, re.M)
    if not m or int(m.group(1), 16) != APP_XIP:
        errors.append(f"_start is not at {APP_XIP:#x}")
    if img[:4] != bytes.fromhex("04818000"):
        errors.append(f"image starts with {img[:4].hex()}, not the entry stub")
    c1 = [int(m2.group(1), 16) for n in ("_c1_start", "_c1_end")
          for m2 in [re.search(r"^([0-9a-f]+) .*\s" + n + r"$", syms, re.M)] if m2]
    in_c1 = (lambda ln: (mm2 := LINE.match(ln)) is not None and c1[0] <= int(mm2.group(1), 16) < c1[1]) \
        if len(c1) == 2 else (lambda ln: False)   # (the second core's loop: it may call into the flash, see the top)
    ar = [symv for n in ("_ar_start", "_ar_end") for symv in [ramcode.symbol(syms, n)] if symv is not None]
    in_ar = (lambda ln: (mm2 := LINE.match(ln)) is not None and ar[0] <= int(mm2.group(1), 16) < ar[1]) \
        if len(ar) == 2 else (lambda ln: False)   # (the app's RAM code: checked apart, tools/ramcode.py)
    rt_calls = [ln for ln in rt.splitlines() if re.search(r"\bcall\b", ln) and not in_c1(ln) and not in_ar(ln)]
    jieli = (BLE and not OWN) or WIFI
    if rt_calls and jieli:          # JieLi's .volatile_ram_code calls out; it runs with the flash on
        notes.append(f"the radio: .ram_text contains calls (JieLi's .volatile_ram_code): {rt_calls[:3]}")
    elif rt_calls:                  # RAM code runs with the flash off: no calls into XIP
        errors.append(f".ram_text contains calls: {rt_calls[:3]}")
    else:
        insns = [ln for ln in rt.splitlines() if LINE.match(ln) and not in_ar(ln)]
        notes.append(f".ram_text: {len(insns)} insns, no calls")
    if CONF.get("stack_check"):
        st_errors, st_notes = stack_check(dis)
        errors += st_errors
        notes += st_notes
    ar_errors, ar_notes = ramcode.check(syms, dis, CONF.get("ram_code_allow", []))
    errors += ar_errors
    notes += ar_notes
    import romref                                 # nothing may call the chip ROM or use its addresses (tools/romref.py;
    for val in romref.rom_refs(dis, set(CONF.get("rom_check_skip", []))):   # rom_check_skip: a vendored function whose
        errors.append(f"reference to ROM address {val:#010x}")              # constant only looks like a ROM address)
    mul64 = mul64_near_loads(dis)       # the CPU fault of bsp docs/CPU.md: a note, the code may be fine
    if mul64:
        notes.append(f"64-bit multiplies inlined beside loads (felucca-bsp docs/CPU.md: may corrupt a "
                     f"register; move them out of line): {', '.join(mul64[:8])}" + (" ..." if len(mul64) > 8 else ""))
    else:
        notes.append("no 64-bit multiply inlined beside a load")
    bt = [n for n in BT_SYMS if re.search(r"\s" + n + r"$", syms, re.M)]
    if BLE and OWN:                 # the own stack: nothing of JieLi's, and the radio's ramp in RAM (docs/bt/BLE-STACK.md §8.1)
        bt = [n for n in bt if n != "ble_midi_send_many"]   # (radio.c's name, which bt_own.c gives too)
        if bt:
            errors.append(f"ble_stack = own links JieLi's Bluetooth code: {bt}")
        import ram_run              # (tools/: the RAM code run is _rt_start.._rt_end, wherever app.ld puts it)
        if not ram_run.in_ram_text(syms, "fm1_rf_burst_run"):
            errors.append("fm1_rf_burst_run is not in .ram_text (the radio's crystal ramp must run from RAM)")
        else:
            notes.append("own Bluetooth stack: nothing of JieLi's linked, the radio's ramp in RAM")
    if CONF.get("ble") and not BLE:
        if bt:
            errors.append(f"--no-ble build links Bluetooth code: {bt}")
        else:
            notes.append("--no-ble: no Bluetooth code linked")
    if len(img) > app_slot():
        errors.append(f"image {len(img)} B exceeds the app slot ({app_slot()} B)")
    # the FPU is single precision; a soft-double routine in the image means a double crept in
    soft = sorted(set(re.findall(r"\s(__(?:add|sub|mul|div|neg|cmp|eq|ne|lt|le|gt|ge|un|extendsf|truncdf|fixdf|fixunsdf|floatsidf|floatunsidf|floatdidf)\w*df\w*)$", syms, re.M)))
    if soft and jieli:
        notes.append(f"soft-double routines linked (JieLi's radio setup): {soft[:6]}")
    elif soft:
        errors.append(f"soft-double routines linked: {soft[:6]} (a double in the code)")
    else:
        notes.append("no soft-double routines (single-precision FPU only)")

    def sym(name):
        mm = re.search(r"^([0-9a-f]+) .*\s" + name + r"$", syms, re.M)
        return int(mm.group(1), 16) if mm else 0
    rt, bss, pool = (sym("_rt_end") - sym("_rt_start"), sym("_bss_end") - sym("_data_start"),
                     sym("_pool_end") - sym("_pool_start"))
    spare = 2048 if WIFI else 8192
    if isinstance(CONF.get("pool_spare"), int) and not isinstance(CONF.get("pool_spare"), bool):   # an app that has spent the margin knowingly (fm1.toml)
        spare = CONF["pool_spare"]
    cr_ways, cr_used = cache_ram_ways(), sym("_cr_end") - sym("_cr_start")   # the cache RAM's own objects (.cache_ram)
    if cr_used > cr_ways * 4096:
        errors.append(f".cache_ram {cr_used} B in {cr_ways} cache ways ({cr_ways * 4096} B; fm1.toml cache_ram_ways)")
    elif cr_ways:
        notes.append(f"cache RAM: {cr_ways} data-cache ways ({cr_ways * 4096} B), {cr_used} B of objects in .cache_ram, "
                     f"{cr_ways * 4096 - cr_used} B for the app (plat_cache_ram, after its test at the start)")
    if WIFI_OWN:                    # the own Wi-Fi stack: nothing of JieLi's WiFi, the frame DMA's buffers below 0x01C20000
        jl = [n for n in ("wifi_on", "wifi_enter_sta_mode", "lwip_init", "wpa_supplicant_init", "wl_wifi_sta_init")
              if re.search(r"\s" + n + r"$", syms, re.M)]
        if jl:
            errors.append(f"wifi_stack = own links JieLi's WiFi code: {jl}")
        def sym_size(name):         # (objdump -t: ... SECTION<TAB>SIZE NAME)
            mm = re.search(r"^[0-9a-f]+ .*\s([0-9a-f]{8})\s+" + name + r"$", syms, re.M)
            return int(mm.group(1), 16) if mm else 0
        # each buffer whole in main RAM below the frame DMA's top (either compiler may move them: the 10-28 fix, TX in
        # main RAM, not the pool), and in .bss / .data, never the pool's section
        bad = [n for n in ("wifi_txb", "wifi_rxb") if not 0x01C00000 <= sym(n) or not sym_size(n) or
               sym(n) + sym_size(n) > 0x01C20000 or
               not re.search(r"^[0-9a-f]+ .*\s\.(bss|data)\s+[0-9a-f]{8}\s+" + n + r"$", syms, re.M)]
        if bad:
            errors.append(f"the Wi-Fi frame DMA's buffers must sit below 0x01C20000 (main RAM): {bad} at "
                          f"{', '.join(hex(sym(n)) for n in bad)}")
        else:
            notes.append("own WiFi stack: nothing of JieLi's linked, the frame DMA's buffers at "
                         f"{sym('wifi_txb'):#x} / {sym('wifi_rxb'):#x} (below 0x01C20000)" + (", Ableton Link (GPL-3.0-only)" if LINK else ""))
    if os.environ.get("FM1B_POOL_SPARE", "").isdigit():   # an app's own build for itself (a demo build with mirror)
        spare = int(os.environ["FM1B_POOL_SPARE"])
    if BOOT_PACKED:                               # the boot decoder runs from the flash alone (tools/boot_pack.py)
        upkr = CONF.get("boot_pack") == "upkr"
        errors += boot_pack.check_decoder(syms, dis, APP_XIP, APP_XIP + app_slot(), upkr=upkr)
        codec = "UPKR" if upkr else "LZMA"
        notes.append(f"boot_pack: .ram_text + .data {BOOT_PACKED[0]} B stored as {BOOT_PACKED[1]} B ({codec}, unpacked at boot)")
    if "SRAM" in LAYOUT:                          # device/app_packed.ld: one packed region, one budget
        org, size = LAYOUT["SRAM"]
        used = sym("_pool_end") - org
        notes.append(f"image {len(img)} B; SRAM {used} B of {size}: RAM code {rt} B, .data+.bss {bss} B, pool {pool} B; "
                     f"free {size - used} B ({spare} kept spare)")
        if size - used < spare:                   # keep some of the SRAM spare
            errors.append(f"SRAM headroom {size - used} B < {spare} B")
        return errors, notes
    (_, rt_max), (_, ram), (_, pool_max) = LAYOUT["RAMTEXT"], LAYOUT["RAM"], LAYOUT["POOL"]   # (app.ld, app_wifi.ld)
    notes.append(f"image {len(img)} B; RAM code .ram_text {rt} B of {rt_max}; RAM .data+.bss {bss} B of {ram}; "
                 f"pool {pool} B of {pool_max}")
    if bss > ram:
        errors.append("RAM region overflow")
    if pool_max - pool < spare:                   # keep some of the pool spare
        errors.append(f"pool headroom {pool_max - pool} B < {spare} B")
    return errors, notes


# Every hardware register access lives in felucca-bsp's chip/ and boards/. In device/, include/ and the app
# (comments stripped):
#  - no volatile pointer cast, except of a C object's address (`*(volatile T *)&x`: a read-once
#    of a RAM flag shared with an ISR, e.g. usb.c ota_wire_send);
#  - no literal in a register or reserved window (core SFRs 0x10000-0x13FFF, SFC 0x40000-0x43FFF,
#    GPIO/IOMAP 0x50000-0x51FFF, CPU 0x1EE0000-0x1EEFFFF, RAM top 0x01C7F000- (boot info,
#    mailbox, vectors), XIP 0x02000000-0x020FFFFF);
#  - no inline asm, except the empty compiler barrier RING_PUBLISH() (emits no instruction);
#  - no HAL register macro (a hal/ #define that is, or expands to, a volatile access).
# Linker symbols (_bss_start[], _rt_load[], ...) are plain C objects and pass.
MMIO_LIT = re.compile(r"\b0x0*(1[0-3][0-9a-f]{3}|4[0-3][0-9a-f]{3}|5[01][0-9a-f]{3}|1ee[0-9a-f]{4}|"
                      r"1c7f[0-9a-f]{3}|20[0-9a-f]{5})u?l?\b", re.I)
MMIO_CAST = re.compile(r"\(\s*(?:const\s+)?volatile\b[^()]*\*\s*\)(?!\s*&)")
MMIO_ASM = re.compile(r"\b(?:__asm__|asm)\b(?!\s+volatile\s*\(\s*\"\"\s*:::\s*\"memory\"\s*\))")


def mmio_check():
    def strip(s):
        s = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), s, flags=re.S)
        return re.sub(r"//[^\n]*", "", s)
    defs = {}
    for h in sorted([*(BSP / "chip").glob("*.h"), *(BSP / "boards" / "fm1").glob("*.h")]):
        for m in re.finditer(r"^#define\s+(\w+)(?:\([^)]*\))?\s+(.*)$", strip(h.read_text()), re.M):
            defs[m.group(1)] = m.group(2)
    regs = {n for n, b in defs.items() if re.search(r"\bvolatile\b", b)}
    while True:                                   # macros built on register macros (FM1_WR_LIMIT_H -> FM1_X2)
        more = {n for n, b in defs.items() if n not in regs and set(re.findall(r"\w+", b)) & regs}
        if not more:
            break
        regs |= more
    errors = []
    skip = CONF.get("mmio_skip", [])
    files = [*(SRC / "device").glob("*.[ch]"), *(SRC / "include").glob("*.h"), *(SRC / "lib").glob("*.[ch]"),
             *((SRC / "wifi").glob("*.[ch]") if WIFI_OWN else []), *((SRC / "link").glob("*.[ch]") if LINK else []),
             *[f for f in APP.rglob("*.[ch]") if "build" not in f.relative_to(APP).parts
               and not any(str(f.relative_to(APP)).startswith(v) for v in CONF.get("vendored", []))]]
    for f in sorted(files):
        for no, ln in enumerate(strip(f.read_text()).splitlines(), 1):
            where = f"{f.relative_to(ROOT)}:{no}"
            for rx, what in ((MMIO_LIT, "register/window address"), (MMIO_CAST, "volatile pointer cast"),
                             (MMIO_ASM, "inline asm")):
                if rx is MMIO_LIT and any(str(f.relative_to(APP)).startswith(s) for s in skip if APP in f.parents):
                    continue
                m = rx.search(ln)
                if m:
                    errors.append(f"{where}: {what} outside the BSP ({m.group(0).strip()}); add a BSP helper")
            used = set(re.findall(r"\b[A-Z_][A-Z0-9_]*\b", ln)) & regs
            if used:
                errors.append(f"{where}: BSP register macro {sorted(used)[0]} outside the BSP; use a BSP helper")
    return errors


def card_flags():
    """fm1.toml card_samples and its settings (lib/cards/cards.h)"""
    if not CONF.get("card_samples"):
        return []
    if not CONF.get("sd"):
        raise SystemExit("fm1.toml card_samples needs sd = true")
    slots, fixed = int(CONF.get("card_slots", 32)), int(CONF.get("card_fixed", 0))
    if not 1 <= slots or not 0 <= fixed or slots + fixed > 255:
        raise SystemExit("fm1.toml card_slots + card_fixed: 1 to 255")
    lean = int(CONF.get("card_lean", 0))
    if not 0 <= lean <= fixed:
        raise SystemExit("fm1.toml card_lean: 0 to card_fixed (the last of the app's own numbers)")
    folder = CONF.get("card_samples_dir", "/samples")
    if not re.fullmatch(r"/[A-Za-z0-9_\-/]{1,30}", folder) or folder.endswith("/"):
        raise SystemExit("fm1.toml card_samples_dir: a folder from the card's root, as \"/samples\"")
    ident = re.sub(r"[^A-Za-z0-9_\-]", "_", CONF.get("id_prefix", NAME))
    return ["-DFM1B_CARDS=1", f"-DCS_NSLOT={slots + fixed}", f"-DCS_NFIX={fixed}", f"-DCS_NLEAN={lean}", f'-DCS_SAMPLES="{folder}"', f'-DCS_DIR="/FM1/{ident}"',
            *(["-DCS_LOWER_RATES=1"] if CONF.get("card_lower_rates") else []),
            *(["-DCS_BG=1"] if CONF.get("card_bg") else [])]


def o2_files():
    """the o2 units, their globs expanded; card samples' own (lib/cards) with card_samples"""
    return [*(f for u in CONF.get("o2", []) for f in (sorted(APP.glob(u)) if any(ch in u for ch in "*?[") else [APP / u])),
            *((SRC / "lib" / "cards" / "cstream.c", SRC / "lib" / "cards" / "dd4enc.c") if CONF.get("card_samples") else ())]


def unit_name(f):
    """an o2 unit's object name: its path under the app (fm1-base's own: base_ and its path under fm1-base)"""
    return "_".join(f.relative_to(APP).with_suffix("").parts) if APP in f.parents else \
        "base_" + "_".join(f.relative_to(SRC).with_suffix("").parts)


def os_files():
    """the o2 units fm1.toml's os puts at -Os, their globs expanded; a glob naming no o2 unit stops the build"""
    o2s = set(o2_files())
    picked = set()
    for u in CONF.get("os", []):
        fs = set(sorted(APP.glob(u)) if any(ch in u for ch in "*?[") else [APP / u]) & o2s
        if not fs:
            raise SystemExit(f"fm1.toml: os = {u!r} names no o2 unit (os picks, of the o2 units, those at -Os)")
        picked |= fs
    return picked


def o2_level(flags, f, os_units):
    """an o2 unit's flags for the firmware: its optimisation level -Os if fm1.toml os picks it, else -O2"""
    return [a if a not in ("-O2", "-Os", "-Oz") else "-Os" if f in os_units else "-O2" for a in flags]


def o2_objects(cc, base_flags, out, env=None):
    """the o2 units compiled apart (each with its own flags: o2_cflags, o2_include, its directory) for the host or the
    browser; their objects. cc: the compiler command, a name or a list (zig cc and its target)"""
    cc = [cc] if isinstance(cc, str) else list(cc)
    extra = [*CONF.get("o2_cflags", []), *[a for h in CONF.get("o2_include", []) for a in ("-include", str(APP / h))],
             *slot_flags()]
    out.mkdir(parents=True, exist_ok=True)
    jobs = [(f, out / (unit_name(f) + ".o")) for f in o2_files()]

    def one(job):
        f, o = job
        r = subprocess.run([*cc, *base_flags, *extra, f"-I{f.parent}", "-c", str(f), "-o", str(o)],
                           capture_output=True, text=True, env=env)
        return r.stderr if r.returncode else ""
    with ThreadPoolExecutor(8) as ex:
        errs = [e for e in ex.map(one, jobs) if e]
    if errs:
        sys.stderr.write(errs[0])
        raise SystemExit("build: an o2 unit failed")
    return [str(o) for _, o in jobs]


def web_objects(cc, base_flags, out, env=None):
    """fm1.toml web = [...]: units compiled into the browser's emulator only (a firmware's plug-ins, linked in where
    the device loads them at run time), relative to APP_DIR (globs too); their objects"""
    files = [f for u in CONF.get("web", []) for f in (sorted(APP.glob(u)) if any(ch in u for ch in "*?[") else [APP / u])]
    out.mkdir(parents=True, exist_ok=True)
    jobs = [(f, out / ("web_" + "_".join(f.relative_to(APP).with_suffix("").parts) + ".o")) for f in files]

    def one(job):
        f, o = job
        r = subprocess.run([*cc, *base_flags, f"-I{f.parent}", "-c", str(f), "-o", str(o)], capture_output=True, text=True, env=env)
        return r.stderr if r.returncode else ""
    with ThreadPoolExecutor(8) as ex:
        errs = [e for e in ex.map(one, jobs) if e]
    if errs:
        sys.stderr.write(errs[0])
        raise SystemExit("build: a web unit failed")
    return [str(o) for _, o in jobs]


@functools.cache
def build_id():
    """this build's sources (the app's, fm1-base's, felucca-bsp's chip/) and version, hashed: the second core's bar
    (fm1_cpu1_bar_build) is lifted for a new build, and each crash record in the flash history names the build that
    kept it (device/crashlog.c; printed by every build: tools/fm1_remote.py crashes shows it)"""
    h = hashlib.sha1((VERSION or "").encode())
    for d in (APP, SRC / "device", SRC / "include", BSP / "chip"):
        for f in sorted(d.rglob("*")):
            if f.suffix in (".c", ".h", ".S", ".toml", ".ld") and "build" not in f.relative_to(d).parts:
                h.update(str(f.relative_to(d)).encode())
                h.update(f.read_bytes())
    return int.from_bytes(h.digest()[:4], "little")


APP_END = 0x93000                   # the normal app area's end (felucca-bsp's FL_APP_END)


def app_end():
    """the app area's end: fm1.toml app_end, or FM1B_APP_END in the environment; None when neither sets it (0x93000)"""
    v = os.environ.get("FM1B_APP_END") or CONF.get("app_end")
    if v in (None, ""):
        if CONF.get("app_clear_end") is not None:
            raise SystemExit("fm1.toml app_clear_end needs app_end (it is what an install of this app's bigger slot "
                             "erases above it)")
        return None
    end = int(v, 0) if isinstance(v, str) else int(v)
    if end % 0x1000 or not APP_END <= end <= 0xE0000:
        raise SystemExit(f"app_end {end:#x}: a 4 KiB boundary from {APP_END:#x} up to 0xe0000")
    clear = CONF.get("app_clear_end")
    if clear is not None and (clear % 0x1000 or not end < clear <= 0xE0000):
        raise SystemExit(f"app_clear_end {clear:#x}: a 4 KiB boundary above app_end ({end:#x}), up to 0xe0000")
    return end


def app_steps():
    """fm1.toml app_steps: [[end, step, R], ...] every app end the app may have been installed with (its own builds and
    others' of the same app), each its step (a number the app chooses) and R (the top of what that step keeps elsewhere
    than the first, normal, step); [] without. app_end must be one of the ends; app_clear_top (no switch clears past
    it) goes with it"""
    steps = CONF.get("app_steps") or []
    if not steps:
        return []
    if app_end() is None:
        raise SystemExit("fm1.toml app_steps needs app_end (the steps are what an install of this app's slot compares)")
    out = []
    for row in steps:
        if len(row) != 3:
            raise SystemExit(f"app_steps: {row}: [end, step, R]")
        end, step, reloc = (int(v, 0) if isinstance(v, str) else int(v) for v in row)
        if end % 0x1000 or reloc % 0x1000 or not APP_END <= end <= reloc <= 0xE0000:
            raise SystemExit(f"app_steps: [{end:#x}, {step}, {reloc:#x}]: 4 KiB boundaries, {APP_END:#x} <= end <= R <= 0xe0000")
        out.append((end, step, reloc))
    if len({e for e, _, _ in out}) != len(out):
        raise SystemExit("app_steps: one end twice")
    top = CONF.get("app_clear_top")
    if top is None or top % 0x1000 or not max(r for _, _, r in out) <= top <= 0xE0000:
        raise SystemExit("app_steps needs app_clear_top: a 4 KiB boundary at or above every step's R, up to 0xe0000")
    if app_end() not in {e for e, _, _ in out}:
        raise SystemExit(f"app_end {app_end():#x} is none of app_steps' ends")
    return out


def ldr_step_flags():
    """the update loader's steps (felucca-bsp ldr_core.c LDR_STEPS): the app's one switch rule for every pair"""
    steps = app_steps()
    if not steps:
        return []
    end = app_end()
    step, reloc = next((s, r) for e, s, r in steps if e == end)
    lst = " ".join(f"X({e:#x}u,{s},{r:#x}u)" for e, s, r in steps)
    return [f"-DLDR_STEPS(X)={lst}", f"-DLDR_STEP={step}", f"-DLDR_RELOC_HI={reloc:#x}u",
            f"-DLDR_CLEAR_TOP={CONF['app_clear_top']:#x}u"]


def app_slot():
    """app.bin's room: the app area less its head and tail (fm1pkg_make.py)"""
    return fm1pkg_make.app_slot(app_end() or APP_END)


def slot_flags():
    """the app area's end for every unit (plat.h PLAT_DATA_LO, felucca-bsp's FL_APP_END): only when an app sets it"""
    end = app_end()
    return [f"-DFM1B_APP_END={end:#x}u", f"-DFL_APP_END={end:#x}u"] if end and end != APP_END else []


OPT_ON = ("lcd_panel",)   # the optional parts on unless fm1.toml says false


def opt_flags():
    """the optional parts an fm1.toml turns on that need no SDK: the same on the device, the host and the web"""
    flags = [f"-D{flag}=1" for key, flag in (("mirror", "FM1B_MIRROR"), ("backup", "FM1B_BACKUP"), ("cpu2", "FM1B_CPU2"), ("usb_host", "FM1B_USB_HOST"), ("msc", "FM1B_MSC"), ("sd", "FM1B_SD"),
                                           ("resources", "FM1B_RES"), ("lcd_panel", "FM1B_LCD_PANEL"), ("xdata2", "FM1B_XDATA2"),
                                           ("headphones", "FM1B_HEADPHONES"), ("companion", "FM1B_COMPANION"),
                                           ("backlight", "FM1B_BACKLIGHT"), ("card_files", "FM1B_CARD_FILES"),
                                           ("mapps", "FM1B_MAPPS"))
            if (CONF.get(key, key in OPT_ON) and os.environ.get(flag) != "0") or os.environ.get(flag) == "1"]   # (FM1B_MIRROR=1: a build with it, fm1.toml as it is; FM1B_BACKUP=0: without)
    if "-DFM1B_MAPPS=1" in flags and "-DFM1B_SD=1" not in flags:
        raise SystemExit("fm1.toml mapps needs sd = true")
    if CONF.get("usb_drive"):
        if not CONF.get("sd"):
            raise SystemExit("fm1.toml usb_drive needs sd = true")
        flags.append("-DFM1B_USB_DRIVE=1")
        if "-DFM1B_USB_HOST=1" not in flags:
            flags.append("-DFM1B_USB_HOST=1")
    if cache_ram_ways():
        flags.append(f"-DFM1B_CACHE_RAM={cache_ram_ways()}")   # (the host and the web: plat_cache_ram's stand-in)
    ahead = int(CONF.get("sd_read_ahead", 0))
    if CONF.get("sd") and ahead:
        if not 2 <= ahead <= 64:
            raise SystemExit("fm1.toml sd_read_ahead: 2 to 64 blocks (0: none)")
        flags.append(f"-DFM1B_SD_AHEAD={ahead}")
    if CONF.get("sd") and os.environ.get("FM1B_SD_PROF") == "1":    # (a test: plat_sd_bench, the card's reads timed)
        flags.append("-DFM1B_SD_PROF=1")
    if CONF.get("sd") and os.environ.get("FM1B_UD_PROF") == "1":    # (the USB drive's counters alone)
        flags.append("-DFM1B_UD_PROF=1")
    if CONF.get("sd") and os.environ.get("FM1B_SD_CHECK") == "2":   # (the check on while samples play too)
        flags.append("-DFM1B_SD_CHECK=2")
    elif CONF.get("sd") and os.environ.get("FM1B_SD_CHECK") == "1":   # (a test build: every block a read stream gives
        flags.append("-DFM1B_SD_CHECK=1")                            # that starts SDCK + its number checked)
    if CONF.get("sd_wake") and not CONF.get("sd"):   # (sd = true does it itself)
        flags.append("-DFM1B_SD_WAKE=1")
    if CONF.get("sd") and CONF.get("sd_clock_fine"):
        flags.append("-DFM1B_SD_FINE=1")
    if CONF.get("sd") and CONF.get("sd_sck_hd"):
        flags.append("-DFM1_SD_SCK_HD=1")
    flags += card_flags()
    if CONF.get("lcd_slow_newer"):
        flags.append("-DFM1B_LCD_SLOW_NEWER=1")   # (lcd.c LCD_BAUD_NEWER 4: 12 MHz on a newer FM-1, with lcd_panel)
    if usb_audio_channels() > 2:
        flags.append(f"-DFM1B_UAC_CH={usb_audio_channels()}")  # (the host and the web: plat_usb_ch's stand-in)
    if "-DFM1B_COMPANION=1" in flags and PRODUCT:
        flags.append(f'-DFELUCCA_ID="{PRODUCT}"')   # (the capability query's identity in the simulator and the browser too:
                                                 # the device's build passes it anyway: the same define twice)
    if "-DFM1B_COMPANION=1" in flags and "-DFM1B_BACKUP=1" in flags:
        flags.append(f'-DFM1B_BACKUP_EXT="{CONF.get("backup_ext", "bak")}"')   # (the capability query tells the backup's extension)
    return flags + slot_flags()


INPUT_HZ = (10000, 5000, 2000, 1000)


def input_hz():
    """fm1.toml input_hz: the input scan's rate, 10000 (the default), 5000, 2000 or 1000 (see the top)"""
    hz = CONF.get("input_hz", 10000)
    if isinstance(hz, bool) or not isinstance(hz, int) or hz not in INPUT_HZ:
        raise SystemExit(f"fm1.toml input_hz {hz!r}: 10000, 5000, 2000 or 1000 (a whole number of the input's ticks "
                         "in the app's 1 ms tick)")
    return hz


def input_hz_warn(hz):
    """what a slower input scan costs, said by every build below 5000 (and a build with velocity below 10000)"""
    frame = 11 * 1000 / hz                        # ms
    if hz < 5000:
        print(f"WARNING: input_hz = {hz}: the keys, knobs and LEDs scanned every {frame:g} ms (1.1 at 10000).\n"
              f"         A key press takes up to {frame:g} ms to count, a release {max(round(8.8 / frame), 2) * frame:g} ms.\n"
              f"         A knob turned faster than ~{hz / 44:.0f} clicks a second loses steps (~225 at 10000).\n"
              f"         The LEDs refresh at {1000 / frame:.0f} Hz: the breath flickers, its low end and the power-on "
              "sweep's tail blink,\n         " + ("the mid level flickers, and lit LEDs leave a trail when the eye moves."
                                               if hz < 2000 else "the mid level flickers a little with DIM LO (61 Hz).")
              + " The glow is dimmer.", file=sys.stderr)
    if touch_app() and hz < 10000:
        print(f"WARNING: input_hz = {hz} with velocity and pressure (APP_TOUCH): each key read every {2 * frame:g} ms "
              "(2.2 at 10000),\n         so a note's velocity comes later, and lib/touch's readings were measured "
              "at 10000 only.", file=sys.stderr)


def touch_app():
    """the app has velocity and pressure from the keys (APP_TOUCH in its app.h)"""
    return any(re.search(r"^#define APP_TOUCH\b", f.read_text(errors="ignore"), re.M) for f in APP.glob("*.h"))


def usb_audio_channels():
    """fm1.toml usb_audio_channels: the USB audio input's channels, 2 (the default: the master) or 4, 6, 8, 10 (the app's own
    on 3..N: plat_usb_ch; felucca-bsp FELUCCA_UAC_CH, 44.1 kHz only)"""
    n = CONF.get("usb_audio_channels", 2)
    if isinstance(n, bool) or not isinstance(n, int) or n not in (2, 4, 6, 8, 10):
        raise SystemExit(f"fm1.toml usb_audio_channels {n!r}: 2, 4, 6, 8 or 10")
    if n > 2 and CONF.get("usb_audio_in") is False:
        raise SystemExit("fm1.toml usb_audio_channels: needs usb_audio_in")
    return n


def build_host():
    """the app against a simulated FM-1 (host/plat_host.c), with this machine's compiler; -ffp-contract=off like the
    device (no fused multiply-add), so the samples match"""
    out = OUT / "host"
    out.mkdir(parents=True, exist_ok=True)
    exe = out / (STEM + "_host")                  # NAME_host; NAME-usb_host with --no-ble
    inc_dirs = [f"-I{d}" for d in (SRC / "device", SRC / "include", SRC / "lib", APP, GEN, *(APP / d for d in CONF.get("include", [])))]
    o2_objs = o2_objects(os.environ.get("CC", "cc"), ["-O2", "-ffp-contract=off", "-std=c99", "-w", "-DPLAT_HOST", *opt_flags(), *inc_dirs],
                         out / "o2")
    uac = [*usb_audio_flags(), *(f"-D{f}={os.environ[f]}" for f in ("FM1B_UAC", "FM1B_UAC_OUT") if os.environ.get(f) in ("0", "1"))]
    cmd = [os.environ.get("CC", "cc"), "-O2", "-ffp-contract=off", "-std=c99", "-Wall", "-Wextra",
           "-Wno-unused-function", "-Wno-unused-parameter", "-DPLAT_HOST", *opt_flags(), f"-DFM1B_BUILD={build_id():#010x}u", *["-DFM1B_BLE=1"] * BLE, *["-DFM1B_BLE_CENTRAL=1"] * (BLE and bool(CONF.get("ble_central"))), *["-DFM1B_BT_AUDIO=1"] * bta_sim(), *(bta_mem_flags() if bta_sim() else []), *["-DFM1B_WIFI=1"] * WIFI,
           *wifi_own_flags(host=True),
           *uac,
           *(f"-I{d}" for d in (SRC / "device", SRC / "include", SRC / "lib", APP, GEN, *(APP / d for d in CONF.get("include", [])))),
           "-o", str(exe), str(SRC / "host" / "plat_host.c"), *o2_objs, "-lm"]
    r = subprocess.run(cmd, capture_output=True, text=True)
    sys.stderr.write(r.stderr)
    if r.returncode:
        raise SystemExit("build: the host simulator did not compile")
    print(f"host     {exe}")
    return 0


EMU_PARTS = SRC / "web" / "emu" / "parts"
# the parts every emulator build has unless its fm1.toml says "-NAME" (emu = ["-resample"]): resample, as many
# computers run audio at 48 kHz, where the page would play the FM-1 off pitch (at 44.1 kHz it does nothing)
EMU_DEFAULT = ["resample"]


def emu_takes_parts():
    """whether the page loads the parts: fm1-base's page and worklet do; an app's own (APP_DIR/web/emu/index.html,
    worklet.js) only if its page loads app_worklet.js and its worklet calls fm1App (as fm1-base's)"""
    own = APP / "web" / "emu"
    return ((not (own / "index.html").exists() or "app_worklet.js" in (own / "index.html").read_text())
            and (not (own / "worklet.js").exists() or "fm1App" in (own / "worklet.js").read_text()))


def emu_parts():
    """the browser emulator's optional parts: EMU_DEFAULT and fm1.toml emu = [...] ("-NAME" leaves a part out), or
    FM1B_EMU="a b" in the environment (those and no others), each one web/emu/parts/NAME.js (the page's) and / or
    NAME_worklet.js (the worklet's); a part's file may start with a line "// emu-needs: a b", parts it needs, which
    come before it. Names are lower-case letters and digits ("parts" is the mechanism, web/emu/parts/parts.js and
    parts_worklet.js); NAME_*.js are a part's other files. The defaults only where the page takes parts"""
    env = os.environ.get("FM1B_EMU")
    if env is not None:
        asked = re.split(r"[,\s]+", env.strip())
    else:
        asked = list(CONF.get("emu", []))
        if emu_takes_parts():
            asked = EMU_DEFAULT + ["port"] * bool(CONF.get("companion")) + asked   # (the companion page reaches the
                                                                                  # emulator through its port part)
        else:
            print(f"emu      not on: {' '.join(EMU_DEFAULT)} (the app's own page or worklet, APP_DIR/web/emu, takes no "
                  "parts: its page loads no app_worklet.js, or its worklet calls no fm1App)")
    asked = [p for p in asked if p]
    known = sorted({m[1] for f in EMU_PARTS.glob("*.js") if (m := re.fullmatch(r"([a-z0-9]+)(_worklet)?\.js", f.name))}
                   - {"parts"}) if EMU_PARTS.is_dir() else []
    for p in asked:
        if p.startswith("-") and p[1:] not in known:
            raise SystemExit(f"fm1.toml emu: no part {p[1:]!r} to leave out (web/emu/parts has: {', '.join(known) or 'none'})")
    off = {p[1:] for p in asked if p.startswith("-")}
    asked = [p for p in asked if not p.startswith("-") and p not in off]
    out = []

    def needs(p):
        got = []
        for f in (EMU_PARTS / f"{p}.js", EMU_PARTS / f"{p}_worklet.js"):
            if f.exists():
                m = re.match(r"(?://[^\n]*\n){0,4}//\s*emu-needs:([^\n]*)", f.read_text())
                got += m[1].split() if m else []
        return got

    def add(p, chain):
        if p not in known:
            raise SystemExit(f"fm1.toml emu: no part {p!r} (web/emu/parts has: {', '.join(known) or 'none'})")
        if p in chain:
            raise SystemExit(f"web/emu/parts: {' -> '.join(chain + [p])} need each other")
        if p not in out:
            for n in needs(p):
                add(n, chain + [p])
            out.append(p)
    for p in asked:
        add(p, [])
    return out


def emu_parts_out(emu, parts):
    """the app's own part of the page and of the worklet (APP_DIR/web/emu/app.js, app_worklet.js) as they are; with
    parts, app.js and app_worklet.js are made to load the parts (web/emu/parts/parts.js, parts_worklet.js) and the app's
    own files under new names (app_own.js, app_own_worklet.js). What an earlier build with other parts left goes"""
    import json
    import shutil
    own = {f: APP / "web" / "emu" / f for f in ("app.js", "app_worklet.js") if (APP / "web" / "emu" / f).exists()}
    for f in ("app.js", "app_worklet.js", "app_own.js", "app_own_worklet.js"):
        if (emu / f).exists():
            (emu / f).unlink()
    if (emu / "parts").exists():
        shutil.rmtree(emu / "parts")
    if not parts:
        for f, src in own.items():
            shutil.copy(src, emu / f)
        return
    (emu / "parts").mkdir()
    for p in ["parts", *parts]:
        for f in sorted(EMU_PARTS.glob(f"{p}*.js")):
            if re.fullmatch(rf"{p}(_[a-z0-9_]+)?\.js", f.name):
                shutil.copy(f, emu / "parts" / f.name)
    if "app.js" in own:
        shutil.copy(own["app.js"], emu / "app_own.js")
    if "app_worklet.js" in own:
        shutil.copy(own["app_worklet.js"], emu / "app_own_worklet.js")
    page = [p for p in parts if (EMU_PARTS / f"{p}.js").exists()]
    (emu / "app.js").write_text(
        "// made by tools/build.py: the emulator's parts (fm1.toml emu) and the app's own part of the page\n"
        'import { compose } from "./parts/parts.js";\n'
        + "".join(f'import * as {p} from "./parts/{p}.js";\n' for p in page)
        + ('import * as own from "./app_own.js";\n' if "app.js" in own else "const own = {};\n")
        + f"export const {{ attach, message }} = compose({{ {', '.join(page)} }}, own, "
        + f"{{ id: {json.dumps(NAME)}, name: {json.dumps(CONF.get('name', NAME))}, "
        + f"backupExt: {json.dumps(CONF.get('backup_ext', 'bak'))} }});\n")
    (emu / "app_worklet.js").write_text(
        "// made by tools/build.py: the app's own part of the worklet, then the emulator's parts (fm1.toml emu)\n"
        + ('import "./app_own_worklet.js";\n' if "app_worklet.js" in own else "")
        + 'import "./parts/parts_worklet.js";\n'
        + "".join(f'import "./parts/{p}_worklet.js";\n' for p in parts if (EMU_PARTS / f"{p}_worklet.js").exists()))
    print(f"emu      parts: {' '.join(parts)}")


def web_cc():
    """the browser builds' compiler (--web, --rfm1), and the environment to run it in: zig cc for wasm32-wasi, a
    reactor (clang with a wasi-libc it builds from the source it ships: one signed archive, no package tree): ZIG,
    else the Zig tools/setup_toolchain.sh pinned in .toolchain/ (fm1-base's, or the app repository's with fm1-base
    a submodule), else zig on the PATH; its caches inside the repository, not in the user's home"""
    pinned = [d / "zig" / "zig" for d in (SRC / ".toolchain", APP.parent.parent / ".toolchain") if (d / "zig" / "zig").exists()]
    zig = os.environ.get("ZIG") or (str(pinned[0]) if pinned else "zig")
    cache = pinned[0].parent.parent if pinned else OUT
    env = {**os.environ, "ZIG_GLOBAL_CACHE_DIR": str(cache / "zig-cache"), "ZIG_LOCAL_CACHE_DIR": str(OUT / "zig-cache")}
    return [zig, "cc", "-target", "wasm32-wasi", "-mexec-model=reactor"], env


def radio_note(what):
    """what a browser build does with the app's radios (fm1.toml ble, wifi): fm1-base's stand-ins (host/plat_host.c;
    the own Wi-Fi stack's radio, host/wifi_fake), never a radio stack's own code, JieLi's or the own one; the device
    build keeps them as they are"""
    radios = [n for n, on in (("Bluetooth", BLE), ("Wi-Fi", WIFI or WIFI_OWN)) if on]
    if radios:
        one = len(radios) == 1
        print(f"{what}: {' and '.join(radios)} as fm1-base's stand-in{'' if one else 's'} (host/), no radio; the device "
              f"build has the real {'one' if one else 'ones'}")


def build_web():
    """the host simulator in WebAssembly (web/emu/emu_web.c) and its page, in OUT/emu; the screen reader's voice
    (eSpeak NG, GPL: a separate program the page loads) from an fm1-reader checkout next to fm1-base, if there"""
    import shutil
    emu = OUT / "emu"
    emu.mkdir(parents=True, exist_ok=True)
    cc, env = web_cc()
    radio_note("emu")
    web_inc = [f"-I{d}" for d in (SRC / "host", SRC / "device", SRC / "include", SRC / "lib", APP, GEN, *(APP / d for d in CONF.get("include", [])))]
    wf = CONF.get("web_cflags", [])
    if CONF.get("sd"):                       # (the card in memory, emu_web.c web_card_new: FatFs formats it; a card's
        wf = [*wf, "-DFF_USE_MKFS=1"]        # files can be big: wasm-ld lets the memory grow by default)
    o2_objs = o2_objects(cc, ["-O2", "-ffp-contract=off", "-std=gnu99", "-w", "-DPLAT_HOST", "-DPLAT_WEB", *wf, *opt_flags(), *web_inc],
                         emu / "o2", env)
    o2_objs += web_objects(cc, ["-O2", "-ffp-contract=off", "-std=gnu99", "-w", "-DPLAT_HOST", "-DPLAT_WEB", *wf, *opt_flags(), *web_inc],
                           emu / "web", env)
    parts = emu_parts()
    # a WASI reactor with the exports the worklet calls, a 1 MiB stack, 32 MiB of memory
    link = ["-g0", "-Wl,--export-dynamic", "-Wl,--strip-all", "-Wl,-z,stack-size=1048576", "-Wl,--initial-memory=33554432"]
    cmd = [*cc, "-O2", "-ffp-contract=off", "-std=gnu99", "-Wall", "-Wno-unused-function", "-Wno-unused-parameter",
           "-Wno-unused-variable", "-DPLAT_HOST", "-DPLAT_WEB", *opt_flags(), *(f"-DFM1B_EMU_{p.upper()}=1" for p in parts), *["-DFM1B_BLE=1"] * BLE, *["-DFM1B_BLE_CENTRAL=1"] * (BLE and bool(CONF.get("ble_central"))), *["-DFM1B_BT_AUDIO=1"] * bta_sim(), *(bta_mem_flags() if bta_sim() else []), *["-DFM1B_WIFI=1"] * WIFI, *wifi_own_flags(host=True), *(f'-DAPP_VERSION="{VERSION}"',) * bool(VERSION),
           *(f"-I{d}" for d in (SRC / "host", SRC / "device", SRC / "include", SRC / "lib", APP, GEN, *(APP / d for d in CONF.get("include", [])))),
           *wf, *link,
           "-o", str(emu / "app.wasm"), str(SRC / "web" / "emu" / "emu_web.c"), *o2_objs,
           *[str(f) for u in CONF.get("web_link", []) for f in (sorted(APP.glob(u)) if any(ch in u for ch in "*?[")
                                                               else [APP / u])], "-lm"]
    r = subprocess.run(cmd, capture_output=True, text=True, env=env)
    sys.stderr.write(r.stderr)
    if r.returncode:
        raise SystemExit("build: the emulator did not compile (zig cc: tools/setup_toolchain.sh, or ZIG)")
    # the page: the app's own (APP_DIR/web/emu/index.html, worklet.js), or fm1-base's
    web = {f: (APP / "web" / "emu" / f if (APP / "web" / "emu" / f).exists() else SRC / "web" / "emu" / f)
           for f in ("index.html", "worklet.js")}
    page = web["index.html"].read_text()
    page = page.replace("{{NAME}}", CONF.get("name", NAME)).replace("{{ID}}", NAME)
    page = page.replace("{{PANEL_JS}}", re.sub(r"^export\s+", "", (SRC / "web" / "fm1panel.js").read_text(), flags=re.M))
    (emu / "index.html").write_text(page)
    shutil.copy(web["worklet.js"], emu / "worklet.js")
    emu_parts_out(emu, parts)
    if re.search(r"^\s*#define\s+APP_MIRROR_STATE\b", (APP / "app.h").read_text(), re.M):
        # the live mirror (device/mirror.c's events mode): this build of the app, fed by an FM-1's events
        live = (SRC / "web" / "emu" / "live.html").read_text().replace("{{NAME}}", CONF.get("name", NAME))
        (emu / "live.html").write_text(live)
        shutil.copy(SRC / "web" / "fm1ports.js", emu / "fm1ports.js")
    shutil.copytree(SRC / "web" / "fonts", emu.parent / "fonts", dirs_exist_ok=True)   # the pages' fonts (../fonts/fonts.css), no outside host
    # next to fm1-base, or next to the app's repository (fm1-base a submodule in it)
    found = [p / "fm1-reader" / "web" for base in (SRC.parent, APP.parent.parent) for p in (base, base / "fm1-parent")
             if (p / "fm1-reader" / "web").is_dir()]
    found += [p for p in (SRC / ".toolchain" / "fm1-reader" / "web", APP.parent.parent / ".toolchain" / "fm1-reader" / "web")
              if p.is_dir()]                                   # the pinned one (tools/setup_toolchain.sh)
    reader = Path(os.environ.get("FM1_READER", found[0] if found else SRC.parent / "fm1-reader" / "web"))
    if (reader / "words.js").exists() and (reader / "espeak" / "espeak.wasm").exists():
        (emu / "reader" / "espeak").mkdir(parents=True, exist_ok=True)
        for f in ("words.js", "tts.js", "tts_worker.js"):
            shutil.copy(reader / f, emu / "reader" / f)
        for f in ("espeak.js", "espeak.wasm", "LICENSE", "README.md"):
            shutil.copy(reader / "espeak" / f, emu / "reader" / "espeak" / f)
        (emu / "reader" / "FROM.txt").write_text(f"From fm1-reader (https://github.com/charlesvestal/fm1-reader) web/, "
                                                 f"copied by fm1-base's tools/build.py --web.\n")
    else:
        print(f"emu: no fm1-reader at {reader}: the screen is read as plain text, without its voice (set FM1_READER)")
    print(f"emu      {emu}  ({(emu / 'app.wasm').stat().st_size} B wasm)")
    return 0


def git(*args, cwd=None):
    r = subprocess.run(["git", *args], cwd=cwd or APP, capture_output=True, text=True)
    return r.stdout.strip() if r.returncode == 0 else ""


def c_str(s):
    """a C string literal (split by line, so a long text stays readable in the header)"""
    def esc(t):
        return t.replace("\\", "\\\\").replace('"', '\\"').replace("\t", "\\t").replace("?", "\\?")
    lines = s.split("\n")
    return " \\\n".join('"' + esc(ln) + ("\\n" if i < len(lines) - 1 else "") + '"' for i, ln in enumerate(lines))


def build_rfm1():
    """the host simulator in WebAssembly with host/rfm1.c's exports, packed as an .rfm1 (tools/rfm1_pack.py): the
    manifest from fm1.toml, app.h and git; the credits and licence texts of the app, fm1-base, felucca-bsp and
    wasi-libc (zig cc's C library, compiled in)"""
    import shutil
    out = OUT / "rfm1"
    out.mkdir(parents=True, exist_ok=True)
    repo = Path(git("rev-parse", "--show-toplevel") or APP.parent)
    head = git("rev-parse", "HEAD")
    if git("status", "--porcelain", "--untracked-files=no"):
        print("rfm1: the app's repository has changes not committed: source_url names HEAD, which is not what was built")
    app_name = next((m[1] for h in sorted(APP.glob("*.h"))
                     for m in [re.search(r'^#define APP_NAME "([^"]*)"', h.read_text(errors="ignore"), re.M)] if m),
                    CONF.get("name", NAME))
    rid = re.sub(r"[^a-z0-9_]", "_", NAME)[:31]
    version = VERSION or "dev+" + (head[:7] or "local")
    url = CONF.get("repo") or re.sub(r"^git@github\.com:", "https://github.com/", git("remote", "get-url", "origin"))
    url = re.sub(r"\.git$", "", url)
    source_url = f"{url}@{head}" if head else url
    base_head = git("rev-parse", "HEAD", cwd=SRC)
    cc, env = web_cc()
    radio_note("rfm1")
    zig_version = subprocess.run([cc[0], "version"], capture_output=True, text=True, env=env).stdout.strip() or "?"
    authors = CONF.get("authors") or ([CONF["author"]] if CONF.get("author") else None)
    authors = authors or [a for a in [git("log", "--reverse", "--format=%an", cwd=repo).split("\n")[0]] if a]
    mem = int(CONF.get("rfm1_memory_mib", 8))
    if not 1 <= mem <= 32:
        raise SystemExit(f"fm1.toml rfm1_memory_mib {mem}: 1 .. 32")
    # credits: the app's (CREDITS.md, or fm1.toml credits), then fm1-base's
    credits = []
    if (repo / "CREDITS.md").exists():
        credits.append((repo / "CREDITS.md").read_text().strip())
    elif CONF.get("credits"):
        credits.append(f"{app_name}: {CONF['credits']}")
    credits.append((SRC / "CREDITS.md").read_text().strip())
    credits = "\n\n".join(credits) + "\n"
    (out / "credits.txt").write_text(credits)
    licence = CONF.get("licence", "MPL-2.0")
    (GEN / "rfm1_info.h").write_text(
        "/* tools/build.py --rfm1: the descriptor's strings (the manifest's) */\n"
        f"#define RFM1_ID {c_str(rid)}\n#define RFM1_NAME {c_str(app_name)}\n#define RFM1_VERSION {c_str(version)}\n"
        f"#define RFM1_SOURCE_URL {c_str(source_url)}\n#define RFM1_LICENSE {c_str(licence)}\n"
        f"#define RFM1_CREDITS \\\n{c_str(credits)}\n")
    # the licence texts: the app's, fm1-base's, felucca-bsp's, wasi-libc's (zig cc's C library, compiled in)
    lic = []
    for f in [repo / "LICENSE", repo / "COPYING", *sorted((repo / "LICENSES").glob("*")), repo / "LICENSING.md"]:
        if f.is_file():
            lic.append((f"{app_name}: {f.relative_to(repo)}", f))
    lic += [("fm1-base: LICENSE (MPL-2.0)", SRC / "LICENSE"), ("felucca-bsp: LICENSE", BSP / "LICENSE")]
    wasi_lic = Path(shutil.which(cc[0]) or cc[0]).resolve().parent / "lib" / "libc" / "wasi" / "LICENSE"
    if wasi_lic.exists():
        lic.append(("wasi-libc (zig cc's C library, compiled in): LICENSE", wasi_lic))
    else:
        print(f"rfm1: wasi-libc's LICENSE not found ({wasi_lic}): the file goes without it")
    lic = [(n, f) for n, f in lic if f.is_file()]
    feats = ["-mcpu=mvp+sign_ext+nontrapping_fptoint+bulk_memory+mutable_globals"]   # wasm3 0.5.0's
    inc = [f"-I{d}" for d in (SRC / "host", SRC / "device", SRC / "include", SRC / "lib", APP, GEN, *(APP / d for d in CONF.get("include", [])))]
    defs = ["-DPLAT_HOST", "-DPLAT_WEB", "-DPLAT_RFM1", *opt_flags(), *["-DFM1B_BLE=1"] * BLE,
            *["-DFM1B_BLE_CENTRAL=1"] * (BLE and bool(CONF.get("ble_central"))), *["-DFM1B_WIFI=1"] * WIFI,
            *(f'-DAPP_VERSION="{VERSION}"',) * bool(VERSION)]
    o2_objs = o2_objects(cc, [*feats, "-O2", "-ffp-contract=off", "-std=gnu99", "-w", *defs, *inc], out / "o2", env)
    wasm = out / "app.wasm"
    # a WASI reactor with rfm1.c's exports (RF_EXPORT), a 1 MiB stack, and the fixed memory (initial = maximum)
    cmd = [*cc, *feats, "-O2", "-ffp-contract=off", "-std=gnu99", "-Wall", "-Wno-unused-function",
           "-Wno-unused-parameter", "-Wno-unused-variable", *defs, *inc,
           "-g0", "-Wl,--strip-all", "-Wl,-z,stack-size=1048576",
           f"-Wl,--initial-memory={mem << 20}", f"-Wl,--max-memory={mem << 20}",
           "-o", str(wasm), str(SRC / "host" / "rfm1.c"), *o2_objs, "-lm"]
    r = subprocess.run(cmd, capture_output=True, text=True, env=env)
    sys.stderr.write(r.stderr)
    if r.returncode:
        raise SystemExit("build: the .rfm1 did not compile (zig cc: tools/setup_toolchain.sh, or ZIG; rfm1_memory_mib if "
                         "the data does not fit)")
    manifest = {"rfm1": 1, "abi": 6, "id": rid, "name": app_name, "version": version, "license": licence,
                "source_url": source_url, "authors": authors,
                "glue_url": f"https://github.com/charlesvestal/fm1-base/tree/{base_head}" if base_head else None,
                "built_by": f"fm1-base {base_head[:7]} tools/build.py --rfm1, zig cc {zig_version}", "memory_mib": mem}
    manifest = {k: v for k, v in manifest.items() if v}
    import json
    (out / "manifest.json").write_text(json.dumps(manifest, indent=1, ensure_ascii=False))
    # a release's beside its package, named as it is (NAME-X.Y.rfm1); a dev build's in rfm1/ with the commit
    dst = OUT / f"{STEM}-{RELEASE}.rfm1" if RELEASE else out / f"{rid}-{version}.rfm1"
    r = subprocess.run([sys.executable, str(SRC / "tools" / "rfm1_pack.py"), str(wasm), str(dst),
                        "--manifest", str(out / "manifest.json"), "--credits", str(out / "credits.txt"),
                        *[a for n, f in lic for a in ("--license", f"{n}={f}")]], capture_output=True, text=True)
    sys.stdout.write(r.stdout)
    sys.stderr.write(r.stderr)
    if r.returncode:
        raise SystemExit("build: the .rfm1 is not to the format (tools/rfm1_pack.py)")
    return 0


def main():
    global PRODUCT, VERSION, RELEASE, APP, OUT, GEN, LDR, ROOT, CONF, NAME, BLE, OWN, WIFI, WIFI_OWN, LINK, WIFI_AP, WIFI_AP_PSQ, CPU2, STEM, OPEN
    ap = argparse.ArgumentParser()
    ap.add_argument("app", type=Path, help="the app's directory (with fm1.toml)")
    ap.add_argument("--release", metavar="X.Y[.Z]", help="release build: identity id_prefix + XXYYZZ, version string X.Y[.Z]")
    ap.add_argument("--no-ble", action="store_true", help="without Bluetooth (fm1.toml ble = true): NAME-usb.fwsc")
    ap.add_argument("--sdk", type=Path, help="JieLi AC79 SDK checkout (default: $AC79_SDK)")
    ap.add_argument("--host", action="store_true", help="build the host simulator instead of the firmware")
    ap.add_argument("--web", action="store_true", help="build the browser emulator instead of the firmware")
    ap.add_argument("--rfm1", action="store_true", help="build an .rfm1 (host apps) instead of the firmware")
    a = ap.parse_args()
    APP = a.app.resolve()
    CONF = read_conf(APP / "fm1.toml")
    if CONF.get("conf_gen"):                      # the app's script (cwd APP_DIR) prints fm1.toml lines over the file's own
        c = CONF["conf_gen"].split()
        r = subprocess.run([sys.executable, str(APP / c[0]), *c[1:]], cwd=APP, capture_output=True, text=True)
        if r.returncode:
            sys.stderr.write(r.stderr)
            raise SystemExit(f"build: conf_gen {c[0]} failed")
        CONF.update(parse_conf(r.stdout, c[0]))
    if CONF.get("boot_pack", False) not in (False, True, "upkr"):
        raise SystemExit('fm1.toml: boot_pack must be false, true (LZMA) or "upkr"')
    NAME = CONF.get("name", APP.name).lower()
    BLE = bool(CONF.get("ble")) and not a.no_ble
    OWN = BLE and CONF.get("ble_stack", "jieli") == "own"
    if CONF.get("ble_stack", "jieli") not in ("jieli", "own"):
        raise SystemExit(f"fm1.toml ble_stack {CONF['ble_stack']!r}: \"jieli\" or \"own\"")
    WIFI = bool(CONF.get("wifi"))
    if CONF.get("wifi_stack", "jieli") not in ("jieli", "own"):
        raise SystemExit(f"fm1.toml wifi_stack {CONF['wifi_stack']!r}: \"jieli\" or \"own\"")
    WIFI_OWN = WIFI and CONF.get("wifi_stack", "jieli") == "own"
    if WIFI_OWN:
        WIFI = False                              # (WIFI: JieLi's libraries and lwIP; none of them here)
        if not OWN and not a.no_ble:
            raise SystemExit("fm1.toml wifi_stack = \"own\": with ble = true and ble_stack = \"own\" (the Wi-Fi side "
                             "is the radio the own Bluetooth stack starts)")
        if a.no_ble:
            raise SystemExit("wifi_stack = \"own\" needs the own Bluetooth stack's radio: not with --no-ble")
        if CONF.get("net"):
            raise SystemExit("fm1.toml net: lwIP's sockets, not with wifi_stack = \"own\" (plat_net_udp_* instead)")
    for key in ("link", "wifi_ap", "wifi_jank", "usb_net", "wifi_remote", "wifi_ap_digits"):
        if CONF.get(key) and not WIFI_OWN:
            raise SystemExit(f"fm1.toml {key} = true: with wifi = true and wifi_stack = \"own\"")
    LINK = WIFI_OWN and bool(CONF.get("link"))
    WIFI_AP = WIFI_OWN and bool(CONF.get("wifi_ap"))
    v = CONF.get("wifi_ap_power_save", 0)
    if v is True:
        v = 2
    if v is False:
        v = 0
    if not isinstance(v, int) or not 0 <= v <= 8:
        raise SystemExit("fm1.toml wifi_ap_power_save: a number of frames held, 1..8 (true: 2), or 0 / false: off")
    if v and not WIFI_AP:
        raise SystemExit("fm1.toml wifi_ap_power_save: with wifi_ap = true (the FM-1 as the access point)")
    WIFI_AP_PSQ = v
    if LINK and CONF.get("licence") not in ("GPL-3.0-only", "GPL-3.0-or-later"):
        raise SystemExit("fm1.toml link = true: Ableton Link (link/) is GPL-3.0-only, so the firmware as a whole is: "
                         "say licence = \"GPL-3.0-only\" (or \"GPL-3.0-or-later\") in fm1.toml (LICENSING.md)")
    CPU2 = (bool(CONF.get("cpu2")) and os.environ.get("FM1B_CPU2") != "0") or os.environ.get("FM1B_CPU2") == "1"
    chain = os.environ.get("FM1B_TOOLCHAIN") or CONF.get("toolchain", "jieli")
    if chain not in ("jieli", "open"):
        raise SystemExit(f'build: toolchain {chain!r} (FM1B_TOOLCHAIN or fm1.toml toolchain): "jieli" or "open"')
    OPEN = chain == "open"
    if OPEN and ((BLE and not OWN) or WIFI):
        raise SystemExit("build: the open toolchain with JieLi's Bluetooth or WiFi libraries is not wired in yet (their "
                         "trim needs llvm-link -override): ble_stack = \"own\", or JieLi's toolchain")
    if BLE and WIFI:
        raise SystemExit("fm1.toml: ble and wifi together are not supported yet (one radio a build; --no-ble for WiFi)")
    STEM = NAME + ("-usb" if CONF.get("ble") and not BLE else "")
    OUT = APP / "build"
    GEN, LDR = OUT / "gen", OUT / "loader"
    ROOT = Path(os.path.commonpath([SRC, APP]))
    prefix = CONF.get("id_prefix", "FM-1_0")
    if not re.fullmatch(r"FM-1_\d+", prefix):
        raise SystemExit(f"fm1.toml id_prefix {prefix!r}: FM-1_ and digits only (the update tools parse it)")
    PRODUCT = prefix + "00"
    name = STEM + ".fwsc"
    if a.release:
        # identity: the prefix + major, minor, patch as two digits each (0.1 -> FM-1_0000100): FM-1 is the
        # model the update tools match on; the digits after the underscore are the firmware's.
        m = re.fullmatch(r"(\d{1,2})\.(\d{1,2})(?:\.(\d{1,2}))?(-[A-Za-z0-9]+)?", a.release)
        if not m:
            raise SystemExit(f"--release {a.release}: use X.Y[.Z][-suffix], up to two digits each")
        PRODUCT = prefix + "%02d%02d%02d" % (int(m[1]), int(m[2]), int(m[3] or 0))
        VERSION = a.release.upper()
        RELEASE = a.release
        name = f"{STEM}-{a.release}.fwsc"
    # a release package needs firmware.json's keys; the simulator, the emulator, the .rfm1 and dev builds only warn
    firmware_json.require(CONF, bool(a.release) and not (a.host or a.web or a.rfm1), APP / "fm1.toml", APP)
    touch = touch_app()
    input_hz()                                     # (refuses another rate early, on every build)
    words = firmware_json.words_published(APP / CONF.get("words", "words.tsv"))
    have = firmware_json.parts(CONF, BLE, OWN, WIFI or WIFI_OWN, CPU2, touch, words)   # WiFi: either stack
    fw_json = firmware_json.dumps(firmware_json.make(CONF, NAME, firmware_json.display_name(CONF, APP), have,
                                                     app_dir=APP))
    for f in firmware_json.targets(APP, no_ble=bool(CONF.get("ble")) and not BLE):
        firmware_json.write(f, fw_json)        # (docs/FIRMWARE-JSON.md; a file already so is left alone)
    if a.host or a.web or a.rfm1:
        generate()
        return build_host() if a.host else build_web() if a.web else build_rfm1()
    fm1pkg_make.SDK = a.sdk
    for rel, sha in SDK_SHA256.items():          # fail early without the SDK
        if hashlib.sha256(fm1pkg_make.sdk_file(rel)).hexdigest() != sha:
            print(f"warning: SDK {rel} differs from AC79NN_SDK_V1.2.1; the package will not match the reference")
    OUT.mkdir(parents=True, exist_ok=True)
    for f in (name, Path(name).stem + "-res.bin"):   # a failed build leaves no older package to be installed
        (OUT / f).unlink(missing_ok=True)
    with ThreadPoolExecutor(2) as ex:
        gen, ldr = ex.submit(generate), ex.submit(build_loader)
        gen.result()
        ota = ldr.result()
    img, syms, dis, rt = build_app()
    write_sizes(img, syms)
    errors, notes = check(img, syms, dis, rt)
    hal_err = mmio_check()
    errors += hal_err
    if not hal_err:
        notes.append("register access: felucca-bsp only (device/, include/ and the app clean)")
    for n in notes:
        print("  ok   ", n)
    for e in errors:
        print("  FAIL ", e)
    if errors:
        raise SystemExit("build: checks failed")
    parts = [(label, have[f]) for f, label in firmware_json.FEATURES]
    parts += [("WiFi (own stack)", WIFI_OWN), ("Ableton Link (GPL-3.0-only)", LINK), ("WiFi access point (MODE AP)", WIFI_AP),
              ("WiFi MODE JANK (open, no keys)", WIFI_OWN and bool(CONF.get("wifi_jank")))]
    print("parts    " + ", ".join(n for n, x in parts if x) + "  (not built in: " +
          (", ".join(n for n, x in parts if not x) or "none") + ")")
    region = res_file(res_payload()) if CONF.get("resources") else None
    extras = []
    for fa in CONF.get("extras", []):
        f, _, at = fa.rpartition("@")
        if not f:
            raise SystemExit(f"build: fm1.toml extras {fa!r}: \"FILE@ADDR\"")
        at = int(at, 0)
        x = APP / f.replace("{gen}", str(GEN))
        if not x.is_file():
            raise SystemExit(f"build: fm1.toml extras {f!r}: no such file ({x})")
        if at < (app_end() or APP_END):
            raise SystemExit(f"build: fm1.toml extras {f!r} at {at:#x}: inside the app area (it ends at "
                             f"{app_end() or APP_END:#x})")
        if x.stat().st_size:                  # (an empty one: this build has none there)
            extras.append((x.read_bytes(), at))
    pkg = fm1pkg_make.ufw(fm1pkg_make.flash_image(img, fm1pkg_make.KEY, app_end() or APP_END), ota, PRODUCT, region,
                          res_base() if region else 0, extras)
    (OUT / name).write_bytes(pkg)
    print(f"app      {OUT / (NAME + '.bin')}  {len(img)} B")
    if region:                                # in the package (the loader writes it after the app) and beside it, for
        res = OUT / (Path(name).stem + "-res.bin")   # the host's own write (fm1_resources.py, the installer page)
        res.write_bytes(region)
        print(f"res      {res}  {len(region)} B at {res_base():#x} (in the package: the loader writes it after the app)")
    for d, at in extras:
        print(f"extra    {len(d)} B at {at:#x} (in the package: the loader writes it after the app)")
    print(f"loader   {LDR / 'ota.bin'}  {len(ota)} B")
    print(f"package  {OUT / name}  {len(pkg)} B, identity {PRODUCT}")
    print(f"build    {build_id():08X}  (FM1B_BUILD: the build a crash record names, fm1_remote.py crashes)")
    print(f"about    {firmware_json.targets(APP, no_ble=bool(CONF.get('ble')) and not BLE)[0]}  (for firmware hubs)")
    return 0


if __name__ == "__main__":
    sys.exit(main())

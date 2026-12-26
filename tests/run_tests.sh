#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (C) 2026 Charles Vestal
# fm1-base's tests: the platform's pieces on the host (encoder, TRS jack, storage, fastmath, the screen reader's
# announce.c, backup and restore, the screen mirror), the tools and web pages for them, the installer against a
# simulated FM-1, the update path against the template's package (tools/build.py template first), and the template in
# the simulator (tests/basic.txt).
#   tests/run_tests.sh
set -u
cd "$(dirname "$0")/.."
CC="${CC:-cc}"
PY="${PYTHON:-python3}"
# the pinned Node and Zig (tools/setup_toolchain.sh), where they are: Node for the web tests; Zig's zig cc builds the
# browser emulator and the .rfm1 (tools/build.py --web, --rfm1). Without either those tests are skipped, except in CI
# (CI set, as GitHub's runners set it), which fetches both: there a missing one fails the run.
[ -d .toolchain/node/bin ] && PATH="$PWD/.toolchain/node/bin:$PATH"
have_web() { { [ -x "${ZIG:-}" ] || [ -x .toolchain/zig/zig ] || command -v zig >/dev/null 2>&1; } &&
             command -v node >/dev/null 2>&1; }
skip_web() {
    if [ -n "${CI:-}" ]; then
        echo "  FAIL $1: no Zig or no Node (tools/setup_toolchain.sh --only zig,node), and CI must run it"; FAIL=1
    else
        echo "  skip $1 (no Zig or no Node: tools/setup_toolchain.sh --only zig,node)"
    fi
}
# the package's SDK files (tools/fm1pkg_make.py): AC79_SDK, the home checkout, else the pinned three in .toolchain/ac79-sdk
[ -n "${AC79_SDK:-}" ] || [ ! -d "$HOME/fw-AC79_AIoT_SDK" ] || export AC79_SDK="$HOME/fw-AC79_AIoT_SDK"
# gen_font.py's Pillow loads FriBiDi (raqm) from the system, and on macOS uv's Python doesn't look in Homebrew's lib
# for it (Homebrew's Python does), so the font tests point it there as tools/build.py does: inside each command,
# since macOS drops DYLD_* on the way through /bin/sh.
FONT_PY=$PY
[ "$(uname -s)" != Darwin ] || FONT_PY="DYLD_FALLBACK_LIBRARY_PATH=/opt/homebrew/lib:/usr/local/lib:/usr/lib $PY"
OUT=template/build/tests
FAIL=0
mkdir -p "$OUT"
run() {
    name="$1"; shift
    if "$@" > "$OUT/$name.log" 2>&1; then
        echo "  ok   $name"
    else
        echo "  FAIL $name (see $OUT/$name.log)"
        tail -15 "$OUT/$name.log" | sed 's/^/       /'
        FAIL=1
    fi
}
run encoder sh -c "$CC -O2 -w -Ibsp/chip -Ibsp/boards/fm1 -o $OUT/encoder_test tests/encoder_test.c && $OUT/encoder_test"
# the input scan at each fm1.toml input_hz (felucca-bsp's fm1_input.h FM1_INPUT_HZ: tests/input_rate_test.c): presses,
# releases and bounces, a stray sample, repeats, the encoders slow and fast, the LEDs' timing; 10000 as before
for hz in 10000 5000 2000 1000; do
    [ -f bsp/tests/input_rate_test.c ] && run input-$hz sh -c "$CC -std=c11 -O1 -Wall -Wextra -Werror -Wno-unused-function \
        -Ibsp/chip -Ibsp/boards/fm1 -DFM1_INPUT_HZ=$hz -o $OUT/input_rate_test_$hz bsp/tests/input_rate_test.c && \
        $OUT/input_rate_test_$hz && $CC -O2 -w -Ibsp/chip -Ibsp/boards/fm1 -DFM1_INPUT_HZ=$hz \
        -o $OUT/encoder_test_$hz tests/encoder_test.c && $OUT/encoder_test_$hz"
done
# the battery's slow average (device/batt_filter.h): exact on a constant reading, follows small steps (the old / 16 stopped
# up to 15 counts away)
run batt-filter sh -c "$CC -std=c11 -O2 -Wall -Wextra -Werror -Idevice -o $OUT/batt_filter_test tests/batt_filter_test.c && $OUT/batt_filter_test"
# the boot guard's count of failed starts (device/bootguard.h): another build's words read as it, two builds in turn
run bootguard sh -c "$CC -std=c99 -O2 -Wall -Wextra -Werror -o $OUT/bootguard_test tests/bootguard_test.c && $OUT/bootguard_test"
# the battery's volts and charge from the counts (device/batt_volts.h)
run batt-volts sh -c "$CC -std=c11 -O2 -Wall -Wextra -Werror -Idevice -o $OUT/batt_volts_test tests/batt_volts_test.c && $OUT/batt_volts_test"
run trs sh -c "$CC -O2 -w -Ibsp/chip -Ibsp/boards/fm1 -Idevice -o $OUT/trs_test tests/trs_test.c && $OUT/trs_test"
# USB audio around a render block (device/uac_mix.h) on felucca-bsp's usb.c: the recording without the computer's audio,
# the computer's at plat_usb_play_gain and MASTER, muted still read; and without usb_audio_out
run uac-mix sh -c "$CC -std=c99 -O2 -w -Ibsp/chip -Ibsp/boards/fm1 -o $OUT/uac_mix_test tests/uac_mix_test.c && \
    $OUT/uac_mix_test && $CC -std=c99 -O2 -w -Ibsp/chip -Ibsp/boards/fm1 -DTEST_NO_OUT -o $OUT/uac_mix_test_noout \
    tests/uac_mix_test.c && $OUT/uac_mix_test_noout"
# plat_lock / plat_unlock over a simulated interrupt enable: inside an interrupt they leave interrupts off
run lock sh -c "$CC -std=c99 -Wall -Wextra -Werror -O2 -Idevice -o $OUT/lock_test tests/lock_test.c && $OUT/lock_test"
# shim_irq_save / shim_irq_restore (the radio's) over a simulated interrupt enable: inside an interrupt they leave
# interrupts off
run shim_lock sh -c "$CC -std=c99 -Wall -Wextra -Werror -O2 -Idevice -o $OUT/shim_lock_test tests/shim_lock_test.c && $OUT/shim_lock_test"
# the RAM layouts as tools/build.py reads them: device/app.ld's fixed regions (the default), app_packed.ld's one
# region (ram_layout = "packed"), RAM code first, then data, bss, the pool
run layout "$PY" tests/layout_test.py
# "FM1-XXXX": the four hex digits from the flash's unique ID (plat_uid.h), the name built from them
run dev-name sh -c "$CC -std=c11 -Wall -Wextra -Werror -O1 -o $OUT/dev_name_test tests/dev_name_test.c && $OUT/dev_name_test"
# USB audio (felucca-bsp's chip/usb.c, tests/uac_test.c) as fm1-base builds it: the default (its descriptors byte for
# byte as before an app's own channels), an app's 4 channels in 24-bit with the output, and the input on the
# computer's clock (usb_audio_in_host_clock: minutes of a model host and crystal), and the output with its feedback
# (usb_audio_out_feedback: minutes of a model host that follows it, every sample played as sent), in 24-bit too
# (usb_audio_out_24bit), and the two as functions of their own, named (usb_audio_split), with all of these
run usb-audio sh -c "$CC -std=c11 -O1 -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable \
    -Wno-missing-field-initializers -Ibsp/chip -o $OUT/uac_test bsp/tests/uac_test.c -lm && $OUT/uac_test && \
    $CC -std=c11 -O1 -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -Wno-missing-field-initializers \
    -Ibsp/chip -DTEST_CH=4 -DTEST_24=1 -o $OUT/uac_test4 bsp/tests/uac_test.c -lm && $OUT/uac_test4 && \
    $CC -std=c11 -O1 -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -Wno-missing-field-initializers \
    -Ibsp/chip -DTEST_HC=1 -o $OUT/uac_test_hc bsp/tests/uac_test.c -lm && $OUT/uac_test_hc && \
    $CC -std=c11 -O1 -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -Wno-missing-field-initializers \
    -Ibsp/chip -DTEST_FB=1 -DTEST_O24=1 -o $OUT/uac_test_fb bsp/tests/uac_test.c -lm && $OUT/uac_test_fb && \
    $CC -std=c11 -O1 -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -Wno-missing-field-initializers \
    -Ibsp/chip -DTEST_SPLIT=1 -DTEST_NAMES=1 -DTEST_FB=1 -DTEST_O24=1 -DTEST_HC=1 -DTEST_CH=4 -DTEST_24=1 \
    -o $OUT/uac_test_split bsp/tests/uac_test.c -lm && $OUT/uac_test_split && \
    $CC -std=c11 -O1 -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -Wno-missing-field-initializers \
    -Ibsp/chip -DTEST_SPLIT=1 -DTEST_NAMEFN=1 -o $OUT/uac_test_namefn bsp/tests/uac_test.c -lm && $OUT/uac_test_namefn"
# the rings a block the app lends (usb_audio_mem = "app": FELUCCA_UAC_MEM, TEST_MEM): not lent, silence in and nothing played;
# lent, every test above on it; taken back and freed (ASan: never touched after), 20 lend / take-back cycles; as fm1-base's
# default and with an app's own (4 channels, 24-bit, the feedback, split)
run usb-audio-mem sh -c "$CC -std=c11 -O1 -g -fsanitize=address -fno-sanitize-recover=all -Wall -Wextra -Werror \
    -Wno-unused-function -Wno-unused-variable -Wno-missing-field-initializers -Ibsp/chip -DTEST_MEM=1 \
    -o $OUT/uac_test_mem bsp/tests/uac_test.c -lm && $OUT/uac_test_mem && \
    $CC -std=c11 -O1 -g -fsanitize=address -fno-sanitize-recover=all -Wall -Wextra -Werror -Wno-unused-function \
    -Wno-unused-variable -Wno-missing-field-initializers -Ibsp/chip -DTEST_MEM=1 -DTEST_SPLIT=1 -DTEST_FB=1 -DTEST_O24=1 \
    -DTEST_CH=4 -DTEST_24=1 -o $OUT/uac_test_mem4 bsp/tests/uac_test.c -lm && $OUT/uac_test_mem4"
# the cache RAM (felucca-bsp's chip/fm1_cache_ram.h, fm1.toml cache_ram_ways) on a model of the cache's registers, tags and
# ways: 2, 4 and 7 ways set, tested and zeroed; 0 and 8 nothing; a cache that never idles, masks not taken, a stuck bit
# in each way: all put back, 0 bytes
run cache-ram sh -c "$CC -std=c11 -O1 -Wall -Wextra -Werror -Ibsp/chip -o $OUT/cache_ram_test bsp/tests/cache_ram_test.c && $OUT/cache_ram_test"
# the static stack check (tools/stack_depth.py, stack_ir.py): frames, the interrupts nested, indirect calls on the IR
run stack_depth "$PY" tests/stack_depth_test.py
# plat_console_* (device/console.c) over the CDC rings, the interrupt's side simulated; and without the console
run console sh -c "$CC -std=c99 -Wall -Wextra -Werror -O2 -Idevice -o $OUT/console_test tests/console_test.c && \
    $OUT/console_test && $CC -std=c99 -Wall -Wextra -Werror -O2 -Idevice -DFM1B_CDC=0 -o $OUT/console_test0 \
    tests/console_test.c && $OUT/console_test0"
run trs-stamp sh -c "$CC -O2 -w -DFELUCCA_MIDI_STAMP=1 -Ibsp/chip -Ibsp/boards/fm1 -Idevice -o $OUT/trs_test_stamp tests/trs_test.c && $OUT/trs_test_stamp"
# the MIDI-in stamps (FELUCCA_MIDI_STAMP): USB and the jack against a model of their registers on the TIMER5 schedule,
# each stamp against its message's landing (within +-0.05 ms; the poll's and the read's stamps beside it)
run midi-stamp sh -c "$CC -std=c11 -O2 -Wall -Wextra -Werror -Wno-unused-function -Ibsp/chip -Ibsp/boards/fm1 -Idevice -o $OUT/midi_stamp_test tests/midi_stamp_test.c && $OUT/midi_stamp_test"
run storage sh -c "$CC -O2 -w -o $OUT/storage_test tests/storage_test.c && $OUT/storage_test"
# the same with app.h APP_STORE_BOUNCE (one page of RAM for the store): the same results, the same flash byte for byte
run storage-bounce sh -c "$CC -O2 -w -DAPP_STORE_BOUNCE=1 -o $OUT/storage_bounce_test tests/storage_test.c && \
    $OUT/storage_bounce_test > $OUT/storage_bounce.txt && $OUT/storage_test > $OUT/storage_plain.txt && \
    cmp $OUT/storage_plain.txt $OUT/storage_bounce.txt"
# the SD card (device/sd.c) against a modelled card in SPI mode (tests/sd_card_model.h), FatFs on top (lib/sd_fs.c):
# card kinds, sectors, a file system made and read back, the clock's steps, DMA refused, damaged blocks, no card; its
# FAT32 image read back with mtools when they're here. Then the SD example in the simulator on that image
run sd sh -c "$CC -std=c99 -O2 -Wall -Wextra -Werror -Wno-unused-function -DPLAT_HOST -DFF_USE_MKFS=1 -Iinclude -Ilib \
    -Itests -o $OUT/sd_test tests/sd_test.c && $OUT/sd_test $OUT/sd_card.img && \
    if command -v mdir >/dev/null; then MTOOLS_SKIP_CHECK=1 mdir -i $OUT/sd_card.img@@32256 ::/SAMPLES | grep -q 70000; fi"
# lib/fatfs's own changes on a volume in memory (f_expand round the volume's end, f_unlink_entry)
run fatfs sh -c "$CC -std=c99 -O2 -Wall -Wextra -Werror -Wno-unused-function -DPLAT_HOST -DFF_USE_MKFS=1 -Ilib \
    -o $OUT/fatfs_test tests/fatfs_test.c && $OUT/fatfs_test"
# an app's streams on the same model (plat_sd_read_open ... plat_sd_close): waits within their budget, the LCD between
# blocks (a read opened again, a write kept open), damaged and refused blocks, a card pulled or stuck; then the same
# with the read ahead in SPI1's interrupt (fm1.toml sd_read_ahead)
run sd-stream sh -c "$CC -std=c99 -O2 -Wall -Wextra -Werror -Wno-unused-function -DPLAT_HOST -Iinclude -Ilib -Itests \
    -o $OUT/sd_stream_test tests/sd_stream_test.c && $OUT/sd_stream_test"
run sd-stream-ahead sh -c "$CC -std=c99 -O2 -Wall -Wextra -Werror -Wno-unused-function -DPLAT_HOST -DFM1B_SD_AHEAD=16 -DFM1B_SD_FINE=1 \
    -Iinclude -Ilib -Itests -o $OUT/sd_stream_ahead_test tests/sd_stream_test.c && $OUT/sd_stream_ahead_test"
# a USB drive as the card (device/usbdisk.c, drive.c; fm1.toml usb_drive): SCSI on a model of a stick behind
# felucca-bsp's bulk-only transport, beside the m-card's model, FatFs on both in turn; streams, faults, the drive pulled
run usbdisk sh -c "$CC -std=c99 -O2 -Wall -Wextra -Werror -Wno-unused-function -DPLAT_HOST -DFF_USE_MKFS=1 -Iinclude -Ilib \
    -Itests -o $OUT/usbdisk_test tests/usbdisk_test.c && $OUT/usbdisk_test && \
    $CC -std=c99 -O2 -Wall -Wextra -Werror -Wno-unused-function -DPLAT_HOST -DFF_USE_MKFS=1 -DFM1B_SD_PROF=1 -Iinclude \
    -Ilib -Itests -o $OUT/usbdisk_prof_test tests/usbdisk_test.c && $OUT/usbdisk_prof_test"
# card samples' streams (lib/cards: card.c, cstream.c, dd4enc.c) on a FAT volume in memory with a model of the FM-1's
# time: every WAV format played back exactly, loops, pitch, fragments, packing; timing cases that must play clean;
# then with the read ahead (fm1.toml sd_read_ahead)
run cards-stream sh -c "$CC -O2 -std=c99 -Wall -Wextra -Werror -Wno-unused-function -DPLAT_HOST -DFF_USE_MKFS=1 -DCS_LOWER_RATES=1 \
    -Iinclude -Ilib -o $OUT/cards_stream_test tests/cards_stream_test.c lib/cards/cstream.c lib/cards/dd4enc.c -lm && \
    $OUT/cards_stream_test"
run cards-stream-ahead sh -c "$CC -O2 -std=c99 -Wall -Wextra -Werror -Wno-unused-function -DPLAT_HOST -DFF_USE_MKFS=1 \
    -DCS_LOWER_RATES=1 -DFM1B_SD_AHEAD=16 -Iinclude -Ilib -o $OUT/cards_stream_ahead_test tests/cards_stream_test.c \
    lib/cards/cstream.c lib/cards/dd4enc.c -lm && $OUT/cards_stream_ahead_test"
# disk mode (device/msc.c) against a faked computer: residue, no medium, "medium changed", a WRITE never reaching a
# medium put in during it, sync's answers; and the SD drive's writes on the host simulator's plain streams
run msc sh -c "$CC -std=c99 -O1 -Wall -Wextra -Werror -Wno-unused-function -Iinclude -Idevice -o $OUT/msc_test \
    tests/msc_test.c && $OUT/msc_test"
run sd-host-disk sh -c "$CC -std=c99 -O1 -w -DPLAT_HOST -Iinclude -Ilib -o $OUT/sd_host_disk_test \
    tests/sd_host_disk_test.c && $OUT/sd_host_disk_test"
run sd-example sh -c "$PY tools/build.py examples/sd --host >/dev/null && \
    FM1B_SD_IMAGE=$OUT/sd_card.img examples/sd/build/host/sd_host examples/sd/tests/sd.txt $OUT"
# the card's files over USB (device/files.c): the simulator's commands (the copies read back compared), then
# tools/fm1_files.py against the simulator (--serve) on a fresh card
run card-files sh -c "FM1B_CARD_FILES=1 $PY tools/build.py examples/sd --host >/dev/null && \
    FM1B_SD_IMAGE=$OUT/sd_card.img examples/sd/build/host/sd_host examples/sd/tests/files.txt $OUT && \
    cmp tests/sd_test.c $OUT/source.c && cmp tests/msc_test.c $OUT/source2.c && \
    $OUT/sd_test $OUT/sd_card.img >/dev/null && \
    $PY tests/card_files_tool_test.py examples/sd/build/host/sd_host $OUT/sd_card.img && \
    $OUT/sd_test $OUT/sd_card.img >/dev/null && \
    node tests/card_files_web_test.mjs examples/sd/build/host/sd_host $OUT/sd_card.img && \
    $PY tools/build.py examples/sd --host >/dev/null"
# the same calls on a drive plugged into the computer (web/fm1files.js DriveFiles), on a drive in memory
run drive-files node tests/drive_files_web_test.mjs
# the remote over Bluetooth (device/ble_remote.h): SysEx packets from the link into a frame, answers into packets
run ble-remote sh -c "$CC -std=c99 -O2 -Wall -Wextra -Werror -o $OUT/ble_remote_test tests/ble_remote_test.c && $OUT/ble_remote_test"
# whose the app's SysEx answers are, a Wi-Fi peer's or USB's (device/net_sysex.c)
run net-sysex sh -c "$CC -std=c99 -O2 -Wall -Wextra -Werror -Wno-unused-function -o $OUT/net_sysex_test tests/net_sysex_test.c && $OUT/net_sysex_test"
# the Wi-Fi remote (device/wifi_remote.c): pairing by the code on the screen, then MIDI, the mirror's and the app's frames
run wifi-remote sh -c "$CC -std=c99 -O2 -Wall -Wextra -Werror -Wno-unused-function -o $OUT/wifi_remote_test tests/wifi_remote_test.c && $OUT/wifi_remote_test"
# ... and built without wifi_ap (plat_wifi_ap_* not defined): how to join is never shown
run wifi-remote-no-ap sh -c "$CC -std=c99 -O2 -Wall -Wextra -Werror -Wno-unused-function -DFM1B_WIFI_AP=0 -o $OUT/wifi_remote_noap_test tests/wifi_remote_test.c && $OUT/wifi_remote_noap_test"
run storage-pool sh -c "$CC -O2 -std=c99 -Wall -Wextra -Werror -Wno-unused-function -o $OUT/storage_pool_test \
    tests/storage_pool_test.c && $OUT/storage_pool_test"     # the pool (APP_STORE_POOL): the move, saves, cuts
# the same with app.h APP_STORE_BOUNCE: the boot's move, the placeholders and the previous copy through the one page
run storage-pool-bounce sh -c "$CC -O2 -std=c99 -Wall -Wextra -Werror -Wno-unused-function -DAPP_STORE_BOUNCE=1 \
    -o $OUT/storage_pool_bounce_test tests/storage_pool_test.c && $OUT/storage_pool_bounce_test"
# plat_headphones' debounce (device/plat_hp.c) over a simulated jack: a plug's bounce gives one change, 100 ms on
run hp sh -c "$CC -std=c99 -Wall -Wextra -Werror -O2 -Idevice -o $OUT/hp_test tests/hp_test.c && $OUT/hp_test"
run fastmath sh -c "$CC -O2 -w -o $OUT/fastmath_test tests/fastmath_test.c -lm && $OUT/fastmath_test"
run outside-hosts "$PY" tests/outside_hosts_test.py
# the tools that find the FM-1 by its port name (fm1_remote.py, fm1_debug.py): FM1-XXXX, the old Optimist, not other gear
run fm1-ports "$PY" tests/fm1_ports_test.py
run flash-ok sh -c "$CC -std=c99 -Wall -Wextra -Werror -o $OUT/flash_ok_test tests/flash_ok_test.c && $OUT/flash_ok_test"   # device/fm1_flash_ok.h: the flash parts the storage may use
run midi-rel sh -c "$CC -O2 -std=c99 -Wall -Wextra -Werror -o $OUT/midi_rel_test tests/midi_rel_test.c && $OUT/midi_rel_test"   # include/midi_rel.h
run boot-pack sh tests/boot_pack_test.sh               # the boot's load images (LZMA and, when installed, UPKR)
# the screen reader's firmware side (device/announce.c, the one copy: fm1-reader's tools/sync_announce.sh copies it to
# the firmwares not on fm1-base): the protocol, the SAY frames, ann_later's settling
run announce sh -c "$CC -std=c99 -Wall -Wextra -Werror -Wno-unused-function -o $OUT/announce_test tests/announce_test.c && \
    $OUT/announce_test"
# the halves the render missed, made up while Bluetooth audio streams (device/bt_catch.c)
run bt-catch sh -c "$CC -std=c99 -Wall -Wextra -Werror -O2 -Idevice -o $OUT/bt_catch_test tests/bt_catch_test.c && $OUT/bt_catch_test"
# Bluetooth MIDI clock (device/ble_clock.c): the hold of ticks coming in back to its level after one late burst, a DAW's
# early clock still held evenly; going out, no tick lost when the main loop stalls
run ble-clock sh -c "$CC -std=c99 -Wall -Wextra -Werror -O2 -Idevice -o $OUT/ble_clock_test tests/ble_clock_test.c && $OUT/ble_clock_test"
# the half rendered aside (device/audio_commit.c) over a simulated audio DMA: copied only while its half is free
run audio-commit sh -c "$CC -std=c99 -Wall -Wextra -Werror -O2 -Idevice -o $OUT/audio_commit_test \
    tests/audio_commit_test.c && $OUT/audio_commit_test"
run installer "$PY" tests/install_test.py
# the installer page's script as make_site inlines it (fm1ports.js, fm1pkg.js, fm1ota.js in one module) parses: no name twice
run site-script "$PY" tests/site_script_test.py
# the installer's step 2 against felucca-bsp's real update loader on a pipe (bsp/tests/ldr_pipe.c): classic, fast,
# a loader from before the fast install, resumed after a power cut, a damaged table refused
[ -f bsp/tests/install_fast_test.py ] && run installer-fast-py env CC="$CC" FM1_INSTALL_TOOLS="$PWD/tools" \
    "$PY" bsp/tests/install_fast_test.py
# finding the FM-1 from Python (tools/fm1ports.py, as web/fm1ports.js) and the tools that use it, on a fake mido
run ports "$PY" tests/ports_test.py
# the screen reader's words file (tools/gen_words.py): made, and refused over the reader's limits
run gen-words "$PY" tests/gen_words_test.py
# firmware.json for firmware hubs (tools/firmware_json.py): the fields, the vocabularies, where it is written, the
# schema (docs/firmware.schema.json, when jsonschema is there)
run firmware-json "$PY" tests/firmware_json_test.py
# the build's check that a function is in the RAM code run, _rt_start.._rt_end wherever app.ld puts it (tools/ram_run.py)
run ram-run "$PY" tests/ram_run_test.py
# the check that nothing calls the chip ROM or uses its addresses (tools/romref.py): a constant kept as a number passes
run romref "$PY" tests/romref_test.py
# fm1.toml cpu2_stack (tools/build.py cpu2_stack_flags): the second core's job stack, its range and its stop message
run cpu2-stack "$PY" tests/cpu2_stack_test.py
# the build's note on 64-bit multiplies beside loads (tools/build.py mul64_near_loads): what counts as the product used
run mul64-note "$PY" tests/mul64_note_test.py
# fm1.toml bt_audio_jobs (tools/build.py bta_jobs_flags): needs cpu2, refused with cpu2_fallback
run bta-jobs-flags "$PY" tests/bta_jobs_flags_test.py
# app.h APP_RES_BASE against the app area's end (tools/build.py res_base): a region inside the app area stops the build
run res-base "$PY" tests/res_base_test.py
# app.h's store places (APP_STORE_MAP, the pool) against the data area above the app area (tools/build.py store_errors)
run store-place "$PY" tests/store_place_test.py
# the USB serial number (fm1.toml usb_serial) with the digest of the USB audio configuration: tools/build.py's digest (none
# with every option at its default, one per configuration otherwise) and device/usb_serial_mix.h's mixing of it into the
# chip's ID (no digest: the serial of the firmwares out there, byte for byte; two digests: two serials)
run usb-serial "$PY" tests/usb_serial_test.py
run usb-serial-c sh -c "$CC -std=c99 -O2 -Wall -Wextra -Werror -Idevice -o $OUT/usb_serial_test tests/usb_serial_test.c && $OUT/usb_serial_test"
# fm1.toml os (tools/build.py os_files, o2_level): which o2 units the firmware compiles at -Os; none: as before
run os-units "$PY" tests/os_units_test.py
# the check on an app's RAM code (tools/ramcode.py, plat.h PLAT_RAM_CODE): RAM -> RAM passes, into XIP fails
run ramcode "$PY" tests/ramcode_test.py
# the web installer's m-bootloader step (web/fm1ota.js installBoot) against a simulated FM-1, and finding the FM-1 by
# its port (unusual names, the loader under a new name, M-VAVE's Open firmware, resume's check, package checksums),
# and writing the resource region after it
if command -v node >/dev/null 2>&1; then
    run installer-boot node tests/installer_boot_test.mjs web/m-bootloader/fm1-uboot-2.4.fwsc
    run installer-ports node tests/installer_ports_test.mjs web/m-bootloader/fm1-uboot-2.4.fwsc
    run installer-res node tests/installer_res_test.mjs   # the resource region after an install (Updater.installRes)
    # FM1_STOCK_FWSC=<path to M-VAVE's FM-1_015.fwsc> adds the stock file's cases (that file is not in this repository)
    run checkufw node tests/checkufw_test.mjs web/m-bootloader/fm1-uboot-2.4.fwsc ${FM1_STOCK_FWSC:-}
    run installer-bluetooth node tests/installer_bluetooth_test.mjs
    # the handshake: a firmware that answers M-UPGRADE 3.11's query short and its whole identity to the one with 01
    run installer-hs node tests/installer_hs_test.mjs
    run installer-family-ports node tests/installer_family_ports_test.mjs
    run installer-foreign-loader node tests/installer_foreign_loader_test.mjs
    run installer-stock node tests/installer_stock_test.mjs
    # step 2 against felucca-bsp's real update loader on a pipe (bsp/tests/ldr_pipe.c): the fast install, the classic,
    # a loader from before it, a package without a Felucca loader, a power cut and the install resumed, a damaged one
    [ -f bsp/tests/ldr_pipe.c ] && run installer-fast env CC="$CC" node tests/installer_fast_test.mjs
else
    echo "  skip installer-boot (no node)"
fi
# backup and restore over USB (device/backup.c) on storage.c over a simulated flash, for a test app: the stream's
# frames, a restore refused or failed at every step changing nothing, a power cut at each write: the old set or the
# new, whole. Then tools/fm1_backup.py against a simulated FM-1 on that image, and the web page (web/backup) against
# the tool's own conversation and a simulated FM-1 in JS
run backup sh -c "$CC -std=c99 -Wall -Wextra -Werror -Wno-unused-function -O2 -o $OUT/backup_test tests/backup_test.c && \
    $OUT/backup_test $OUT/backup.bin"
run backup-pool sh -c "$CC -std=c99 -Wall -Wextra -Werror -Wno-unused-function -O2 -DBACKUP_TEST_POOL \
    -o $OUT/backup_pool_test tests/backup_test.c && $OUT/backup_pool_test"   # restore with a pooled store
run backup-noroom sh -c "$CC -std=c99 -Wall -Wextra -Werror -Wno-unused-function -O2 -DBACKUP_TEST_POOL -DBACKUP_TEST_NOROOM \
    -o $OUT/backup_noroom_test tests/backup_test.c && $OUT/backup_noroom_test"   # a pool with no room to stage (rs_late)
run backup-appbuf sh -c "$CC -std=c99 -Wall -Wextra -Werror -Wno-unused-function -O2 -DBACKUP_TEST_POOL -DBACKUP_TEST_APPBUF \
    -o $OUT/backup_appbuf_test tests/backup_test.c && $OUT/backup_appbuf_test"   # the app's buffer lent (APP_BACKUP_BUF)
run backup-elsewhere sh -c "$CC -std=c99 -Wall -Wextra -Werror -Wno-unused-function -O2 -DBACKUP_TEST_POOL -DBACKUP_TEST_ELSEWHERE \
    -o $OUT/backup_elsewhere_test tests/backup_test.c && $OUT/backup_elsewhere_test"   # objects the app keeps elsewhere, out of reach
run backup-tool "$PY" tests/backup_tool_test.py $OUT/backup.bin
# fm1.toml lcd_panel: device/lcd.c's init table walked with and without the panel's setup, and the build's flag
run lcd-panel "$PY" tests/lcd_panel_test.py
if command -v node >/dev/null 2>&1; then
    run backup-page sh -c "$PY tests/backup_record.py $OUT/backup.bin $OUT/backup_transcript.json && \
        node tests/backup_page_test.mjs $OUT/backup_transcript.json"
else
    echo "  skip backup-page (no node)"
fi
# an update or the soft key's UBOOT begins: the app stops cleanly first (APP_UPDATE_BEGIN), before the first erase or
# write and before the restart (bsp/chip/ota.c on a simulated NOR; main_fm1.c's order)
run update-begin sh -c "$CC -std=c99 -Wall -Wextra -Werror -Wno-unused-function -O2 -o $OUT/update_begin_test \
    tests/update_begin_test.c && $OUT/update_begin_test"
PKG=template/build/template.fwsc
[ -f "$PKG" ] || PKG=template/build/template-usb.fwsc      # (a build without the radio, --no-ble: CI's)
if [ -f "$PKG" ]; then
    run ota-entry sh -c "$CC -w -o $OUT/ota_test tests/ota_test.c && $OUT/ota_test $PKG web/m-bootloader/fm1-uboot-2.4.fwsc"
    run update-loader sh -c "head -c 60000 template/build/template.bin > $OUT/old_app.bin && \
        $PY tools/fm1pkg_make.py $OUT/old_app.bin template/build/loader/ota.bin $OUT/old.fwsc >/dev/null && \
        $CC -w -DLDR_SLOT_SWITCH=1 -o $OUT/ldr_test tests/ldr_test.c && $OUT/ldr_test $OUT/old.fwsc $PKG"
    # a bigger app slot (tools/build.py app_end): the template's app in a package with the slot to 0xCE000, installed
    # over the normal one (the loader built with that slot clears [0xCE000, 0xDA000) first) and back with the
    # template's own package (every loader has the slot check, tools/build.py build_loader: the old code above 0x93000
    # erased). The template's loader is checked for it first (its ldr_slot_switch in loader.dis)
    run update-loader-slot sh -c "grep -q '^ldr_slot_switch:' template/build/loader/loader.dis && \
        $PY tools/fm1pkg_make.py template/build/template.bin template/build/loader/ota.bin \
        $OUT/big.fwsc --app-end 0xCE000 >/dev/null && \
        $CC -w -DFL_APP_END=0xCE000u -DLDR_SLOT_SWITCH=1 -DLDR_CLEAR_END=0xDA000u -o $OUT/ldr_slot_up tests/ldr_slot_test.c && \
        $CC -w -DLDR_SLOT_SWITCH=1 -o $OUT/ldr_slot_down tests/ldr_slot_test.c && \
        $OUT/ldr_slot_up $PKG $OUT/big.fwsc 0x93000 && $OUT/ldr_slot_down $OUT/big.fwsc $PKG 0xCE000"
else
    echo "  skip update path (no template package: tools/build.py template)"
fi
# an app with steps (fm1.toml app_steps, tools/build.py ldr_step_flags; an app's steps here: N, S0, the release's
# L1 and the classic L1 an FM-1 may have had): each step's loader against the switch matrix, every installed end
STEPS='-DLDR_STEPS(X)=X(0x93000u,0,0x93000u) X(0xB5000u,3,0xD8000u) X(0xCE000u,1,0xDA000u) X(0xD0000u,1,0xDA000u)'
for S in 0x93000:0:0x93000 0xB5000:3:0xD8000 0xCE000:1:0xDA000; do
    E=${S%%:*}; R=${S##*:}; L=${S#*:}; L=${L%%:*}
    run update-loader-steps-$E sh -c "$CC -DFL_APP_END=${E}u -DLDR_SLOT_SWITCH=1 '$STEPS' -DLDR_STEP=$L -DLDR_RELOC_HI=${R}u \
        -DLDR_CLEAR_TOP=0xDA000u -o $OUT/ldr_steps_$E tests/ldr_slot_test.c && $OUT/ldr_steps_$E --steps"
done
run host-build "$PY" tools/build.py template --host
# the screen mirrored over USB (device/mirror.c; the fonts: the template's build/gen): its pixel code on drawn bands,
# rows not sent twice, drops and redraws, the input reports, off, the remote; then the viewer's own decoder
# (web/mirror) on a session's stream against the device's screen, and tools/fm1_mirror.py making a PNG of it
run mirror sh -c "mkdir -p $OUT/mirror && $CC -std=c99 -Wall -Wextra -Werror -Wno-unused-function -O2 \
    -Itemplate/build/gen -o $OUT/mirror_test tests/mirror_test.c && $OUT/mirror_test --out $OUT/mirror"
# the wait for room before a frame is dropped (MR_PUMP_MS, fm1-base#93), and the row source (APP_MIRROR_ROW)
run mirror-pace sh -c "$CC -std=c99 -Wall -Wextra -Werror -Wno-unused-function -O2 -DMR_PUMP_MS=150u \
    -Itemplate/build/gen -o $OUT/mirror_pace_test tests/mirror_test.c && $OUT/mirror_pace_test"
run mirror-row sh -c "$CC -std=c99 -Wall -Wextra -Werror -Wno-unused-function -O2 -DAPP_MIRROR_ROW \
    -Itemplate/build/gen -o $OUT/mirror_row_test tests/mirror_test.c && $OUT/mirror_row_test"
if command -v node >/dev/null 2>&1; then
    run mirror-viewer node tests/mirror_test.mjs $OUT/mirror
    # the page finding the FM-1 (web/fm1ports.js): by name, the pick, a HELLO answer on another port; never other gear
    run mirror-ports node tests/mirror_ports_test.mjs
else
    echo "  skip mirror-viewer, mirror-ports (no node)"
fi
run mirror-png "$PY" tools/fm1_mirror.py $OUT/mirror.png --from $OUT/mirror/stream.syx
# the trimmed fonts (fm1.toml font_trim) draw what the full ones draw, pixel for pixel (every face with lower case)
run font-trim sh -c "mkdir -p $OUT/font/full $OUT/font/trim && \
    FM1_FONT_FULL='T XS S B M L' $FONT_PY tools/gen_font.py $OUT/font/full/felucca_font.h && \
    FM1_FONT_FULL='T XS S B M L' FM1_FONT_TRIM=1 $FONT_PY tools/gen_font.py $OUT/font/trim/felucca_font.h && \
    $CC -std=c99 -Wall -Wextra -Werror -Wno-unused-function -O2 -I$OUT/font/full -o $OUT/font/full_test tests/font_trim_test.c && \
    $CC -std=c99 -Wall -Wextra -Werror -Wno-unused-function -O2 -I$OUT/font/trim -o $OUT/font/trim_test tests/font_trim_test.c && \
    $OUT/font/full_test $OUT/font/full.bin && $OUT/font/trim_test $OUT/font/trim.bin && cmp $OUT/font/full.bin $OUT/font/trim.bin"
# the packed fonts (fm1.toml font_pack: the trimmed glyphs' alphas Huffman-coded) too, pixel for pixel
run font-pack sh -c "mkdir -p $OUT/font/full $OUT/font/pack && \
    FM1_FONT_FULL='T XS S B M L' $FONT_PY tools/gen_font.py $OUT/font/full/felucca_font.h && \
    FM1_FONT_FULL='T XS S B M L' FM1_FONT_TRIM=1 FM1_FONT_PACK=1 $FONT_PY tools/gen_font.py $OUT/font/pack/felucca_font.h && \
    $CC -std=c99 -Wall -Wextra -Werror -Wno-unused-function -O2 -I$OUT/font/full -o $OUT/font/full_test tests/font_trim_test.c && \
    $CC -std=c99 -Wall -Wextra -Werror -Wno-unused-function -O2 -I$OUT/font/pack -o $OUT/font/pack_test tests/font_trim_test.c && \
    $OUT/font/full_test $OUT/font/full.bin && $OUT/font/pack_test $OUT/font/pack.bin && cmp $OUT/font/full.bin $OUT/font/pack.bin"
# the packed fonts drawn through the decoded-glyph cache (app.h APP_FONT_CACHE, device/gfx.c font_cached) too: a cache
# that forgets all the time (the largest glyph's bytes, 16 slots) and a roomy one
run font-cache sh -c "mkdir -p $OUT/font/full $OUT/font/pack && \
    FM1_FONT_FULL='T XS S B M L' $FONT_PY tools/gen_font.py $OUT/font/full/felucca_font.h && \
    FM1_FONT_FULL='T XS S B M L' FM1_FONT_TRIM=1 FM1_FONT_PACK=1 $FONT_PY tools/gen_font.py $OUT/font/pack/felucca_font.h && \
    $CC -std=c99 -Wall -Wextra -Werror -Wno-unused-function -O2 -I$OUT/font/full -o $OUT/font/full_test tests/font_trim_test.c && \
    $CC -std=c99 -Wall -Wextra -Werror -Wno-unused-function -O2 -DAPP_FONT_CACHE=FONT_BOX_MAX -DAPP_FONT_CACHE_BITS=4 \
        -I$OUT/font/pack -o $OUT/font/cache_small_test tests/font_trim_test.c && \
    $CC -std=c99 -Wall -Wextra -Werror -Wno-unused-function -O2 -DAPP_FONT_CACHE=6144u -DAPP_FONT_CACHE_BITS=8 \
        -I$OUT/font/pack -o $OUT/font/cache_test tests/font_trim_test.c && \
    $OUT/font/full_test $OUT/font/full.bin && $OUT/font/cache_small_test $OUT/font/cache_small.bin && \
    $OUT/font/cache_test $OUT/font/cache.bin && cmp $OUT/font/full.bin $OUT/font/cache_small.bin && \
    cmp $OUT/font/full.bin $OUT/font/cache.bin"
run template template/build/host/template_host template/tests/basic.txt template/build/host
# the template's saved settings as a file over the companion services (app.h APP_FILE_OBJS): listed, written, taken, read back
run template-companion template/build/host/template_host template/tests/companion.txt template/build/host
# Bluetooth audio's calls (plat_bta_*) on the host simulator's stand-in, from a test app's buttons
run bta sh -c "$PY tools/build.py tests/bta_app --host && tests/bta_app/build/host/bta_test_host tests/bta_app/tests/bta.txt tests/bta_app/build/host"
# the same with the buffers lent by the app (fm1.toml bt_audio_mem = "app", plat_bta_mem): on only with the block lent, refused back while on
run bta-mem sh -c "$PY tools/build.py tests/bta_mem_app --host && tests/bta_mem_app/build/host/bta_mem_test_host tests/bta_mem_app/tests/bta.txt tests/bta_mem_app/build/host"
# the headphone jack: the script's jack in / out in the simulator (tests/hp.txt)
run headphones template/build/host/template_host tests/hp.txt template/build/host
# the own Bluetooth stack (bt/, Optimist's: ble_stack = "own"): its link layer, host, pairing, BLE-MIDI, central, the
# radio driver against a fake engine, FM-1 to FM-1, and BR/EDR (A2DP) pieces; UBSan, and ASan where its runtime runs
if sh tests/bt/run.sh; then :; else FAIL=1; fi
# the template as an .rfm1 (tools/build.py --rfm1: the host simulator in WebAssembly for host apps), driven as a host
# app drives it: the descriptor, the screen, a chord, the reader over SysEx, the flash image booted from again
# the simulator's USB audio (usb_play, usb_rec): a computer's signal through the template's MASTER, recorded back
run host-usb-audio "$PY" tests/host_usb_audio_test.py template/build/host/template_host template/build/tests/usb_audio
# the computer's audio as the app's input (APP_USB_ROUTE, plat_usb_audio_route): tests/route_app
run host-usb-route sh -c "$PY tools/build.py tests/route_app --host && \
    $PY tests/host_usb_route_test.py tests/route_app/build/host/routetest_host tests/route_app/build/tests/usb_route"
if have_web; then
    rm -f template/build/rfm1/*.rfm1
    run rfm1 sh -c "$PY tools/build.py template --rfm1 && node tests/rfm1_test.mjs template/build/rfm1/*.rfm1"
else
    skip_web rfm1
fi
# the simulated data area: a file put at its offset in each window, read back there by plat_data (tests/data.txt)
run host-data sh -c "printf '\\022\\064\\126\\170' > $OUT/data4.bin && \
    template/build/host/template_host tests/data.txt template/build/host"
# plat_data_write clears bits in place, as the device's NOR (tests/data_bits.txt; plat.h's promise)
run host-data-bits template/build/host/template_host tests/data_bits.txt template/build/host
# an app with APP_BATTERY_RAW (plat_battery_raw) in the host simulator: tests/battery_app
run battery-app sh -c "$PY tools/build.py tests/battery_app --host && \
    tests/battery_app/build/host/battest_host tests/battery_app/tests/battery.txt tests/battery_app/build/host"
# an app with APP_CPU_KHZ (plat_cpu_khz) in the host simulator: tests/cpukhz_app
run cpukhz-app sh -c "$PY tools/build.py tests/cpukhz_app --host && \
    tests/cpukhz_app/build/host/khztest_host tests/cpukhz_app/tests/cpukhz.txt tests/cpukhz_app/build/host"
# an app with APP_TICK_FAST (app_tick_fast, plat_midi_rt) in the host simulator: tests/midirt_app
run midirt-app sh -c "$PY tools/build.py tests/midirt_app --host && \
    tests/midirt_app/build/host/rttest_host tests/midirt_app/tests/midirt.txt tests/midirt_app/build/host"
# plat_core on both cores (cpu2 = true) in the host simulator: tests/core_app
run core-app sh -c "$PY tools/build.py tests/core_app --host && \
    tests/core_app/build/host/coretest_host tests/core_app/tests/core.txt tests/core_app/build/host"
# SysEx between the computer and an app (APP_SYSEX, plat_sysex_send) in the host simulator: tests/sysex_app
run sysex-app sh -c "$PY tools/build.py tests/sysex_app --host && \
    tests/sysex_app/build/host/sxtest_host tests/sysex_app/tests/sysex.txt tests/sysex_app/build/host"
# the dim lights at any brightness (APP_DIM_LEVELS, plat_dim_ns) in the host simulator: tests/dim_app
run dim-app sh -c "$PY tools/build.py tests/dim_app --host && \
    tests/dim_app/build/host/dimtest_host tests/dim_app/tests/dim.txt tests/dim_app/build/host"
# the backlight's level (plat_backlight) in the host simulator: tests/bl_app
run bl-app sh -c "$PY tools/build.py tests/bl_app --host && \
    tests/bl_app/build/host/bltest_host tests/bl_app/tests/bl.txt tests/bl_app/build/host"
# the browser emulator (tools/build.py --web, zig cc): the template's worklet and app.wasm under node (boot, screen, a
# key, MIDI in and out); its optional parts' build (fm1.toml emu); then each part's own test, tests/emu_NAME_test.mjs,
# which builds what it needs (the template is left built as it is: resample, the part on without asking)
if have_web; then
    export PYTHON="$PY"
    run emu-build "$PY" tools/build.py template --web
    run emu node tests/emu_test.mjs template/build/emu
    run emu-parts "$PY" tests/emu_parts_test.py
    for t in tests/emu_*_test.mjs; do
        [ -e "$t" ] || continue
        run "$(basename "$t" _test.mjs)" node "$t"
    done
    run emu-plain "$PY" tools/build.py template --web
else
    skip_web emu
fi
# and in the browser emulator (web/emu/emu_web.c web_sx_in, web_sx_out_*), its app.wasm under node
if have_web; then
    run emu-sysex sh -c "$PY tools/build.py tests/sysex_app --web && node tests/sysex_web_test.mjs tests/sysex_app/build/emu"
    run companion-web sh -c "$PY tools/build.py tests/companion_app --web && node tests/companion_web_test.mjs tests/companion_app/build/emu"
else
    skip_web emu-sysex
fi
# the backup in the host simulator (backup, expect value) on a small app with backup = true: tests/backup_app (the
# emulator's part "backup" has its own test, emu_backup_test.mjs, on the same app)
run backup-app sh -c "$PY tools/build.py tests/backup_app --host && mkdir -p tests/backup_app/build/out && \
    tests/backup_app/build/host/bktest_host tests/backup_app/tests/backup.txt tests/backup_app/build/out"
# an app with APP_BLE_PEERS (its own list: the scan's reports, plat_ble_connect_peer) in the host simulator
run peers-app sh -c "$PY tools/build.py tests/peers_app --host && \
    tests/peers_app/build/host/peertest_host tests/peers_app/tests/peers.txt tests/peers_app/build/host"
# the fourth window on request (xdata2 = true, FM1B_XDATA2): the template's host build with it (kept apart, the plain
# build put back after), the window the app's, the store's sectors in it refused (tests/data_xdata2.txt)
run host-xdata2 sh -c "FM1B_XDATA2=1 $PY tools/build.py template --host >/dev/null && \
    cp template/build/host/template_host $OUT/template_host_xdata2 && $PY tools/build.py template --host >/dev/null && \
    $OUT/template_host_xdata2 tests/data_xdata2.txt template/build/host"
# the whole flash as a 1 MiB image (flash_dump / flash_load, FM1B_FLASH): out of the simulator, read and saved again by
# device/storage.c (tests/flash_image_test.c), back into a new run, and a power-on with it; the round trip byte for byte
H=template/build/host
run host-flash-dump sh -c "printf '\\022\\064\\126\\170' > $OUT/data4.bin && $H/template_host tests/flash_dump.txt $H"
run flash-image sh -c "$CC -std=c99 -Wall -Wextra -Werror -Wno-unused-function -O2 -o $OUT/flash_image_test \
    tests/flash_image_test.c && $OUT/flash_image_test $H/flash.bin $H/flash2.bin"
run host-flash-load sh -c "$H/template_host tests/flash_load.txt $H && \
    FM1B_FLASH=$H/flash2.bin $H/template_host tests/flash_boot.txt $H && \
    cmp $H/flash.bin $H/flash3.bin"
# the USB port as a MIDI host (usb_host, plat_usb_host, plat_usb_host_name) in the host simulator's model of it: tests/usbh_app
run usbh-app sh -c "$PY tools/build.py tests/usbh_app --host && \
    tests/usbh_app/build/host/usbhtest_host tests/usbh_app/tests/usbh.txt tests/usbh_app/build/host"
# the crash history in flash (device/crashlog.c): the ring against a simulated NOR (filled past both sectors, a power
# cut at every program and in an erase, the boot's dedup across restarts and power-offs, a save cut short not tried
# again, the frames, the clear); then in the template's simulator (crash, restart, power, the request's frames and
# "end N", the clear, a power-on with the dumped flash) read through tools/fm1_remote.py's parser and its --elf symbols
run crashlog sh -c "$CC -std=c99 -Wall -Wextra -Werror -Wno-unused-function -O2 -o $OUT/crashlog_test tests/crashlog_test.c && \
    $OUT/crashlog_test"
run host-crashlog sh -c "mkdir -p $OUT/crashlog && $H/template_host tests/crashlog.txt $OUT/crashlog && \
    $PY tests/crashlog_host_test.py $H/template_host $OUT/crashlog"
# the debug stats in flash (device/dbgstats.c): the ring against a simulated NOR (the switch, the 5-minute snapshots,
# the wrap's erase and write-back, a power cut at every program and inside the erase and the write-back, a staged update
# refused, the quiet moment and the forced write, the crash's snapshot, the frames, the clear; nothing written outside
# 0xE4000..0xE4EFF); then in the template's simulator (26 simulated minutes, a restart, a crash, a power-off, a staged
# update, a power-on with the dumped flash) read through tools/fm1_remote.py's parser
run dbgstats sh -c "$CC -std=c99 -Wall -Wextra -Werror -Wno-unused-function -O2 -o $OUT/dbgstats_test tests/dbgstats_test.c && \
    $OUT/dbgstats_test"
# the second core's stack room (plat_stack_left(PLAT_STK_C1)) on a host model of felucca-bsp's fm1_cpu1.h: -1 when CPU1 never started
run stack-c1 sh -c "$CC -std=c99 -Wall -Wextra -Werror -Wno-unused-function -O2 -Itests/stack_c1 -o $OUT/stack_c1_test tests/stack_c1_test.c && \
    $OUT/stack_c1_test"
run host-dbgstats sh -c "mkdir -p $OUT/dbgstats && $H/template_host tests/dbgstats.txt $OUT/dbgstats && \
    $PY tests/dbgstats_host_test.py $H/template_host $OUT/dbgstats"
# the companion services (device/companion.c) in the host simulator, through tools/fm1_companion.py: tests/companion_app,
# and tests/companion_hooks_app for the parameters' optional hooks (APP_PARAM_EPOCH ...)
run companion "$PY" tests/companion_test.py $OUT/companion
# the companion page's zip files (web/companion/zip.js: "Back up all" and its restore) under node, read by Python's zipfile too
if command -v node >/dev/null 2>&1; then
    run companion-zip sh -c "PY=$PY node tests/companion_zip_test.mjs $OUT/companion_zip"
else
    echo "  skip companion-zip (no node)"
fi
# the own Wi-Fi stack (wifi/, device/wifi_own.c: wifi_stack = "own", Optimist's) and Ableton Link (link/, GPL-3.0-only,
# link = true): the station, the crypto, the IP layer, the simulator's access point, Link; the Link example on a simulated
# network in the host simulator
if sh tests/wifi/run.sh; then :; else FAIL=1; fi
[ $FAIL -eq 0 ] && echo "all tests passed" || echo "TESTS FAILED"
exit $FAIL

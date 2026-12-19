/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* An fm1-base firmware for the M-VAVE FM-1: one compilation unit for the platform and the app
 * (Felucca's layout: the chip and board layers are header-only, so everything that touches them is here).
 * An app's heavy code (its DSP) may be separate units at -O2 (fm1.toml: o2); this one is -Os. Order matters.
 *
 * The app provides, on the include path:
 *   app.h  its configuration (below) and the contract: app_init, app_render, app_panic, app_ui_init,
 *          app_frame, app_input_only, app_say; its store objects (OBJ_PANEL among them, OBJ_NOBJ) and their
 *          flash map APP_STORE_MAP
 *   app.c  the app itself (its own unity build), compiled here after the platform
 * Configuration, each with a default:
 *   APP_NAME "TEMPLATE"     on the splash, crash and safe-mode screens and for the screen reader
 *   APP_VERSION "DEV"       a release build passes its own (tools/build.py --release)
 *   APP_BLOCK 256           frames per audio half (5.8 ms at 44.1 kHz), the render's block
 *   FM1B_CDC 0              USB serial console (a second USB function; fm1.toml usb_console = true): the app's text over
 *                           plat_console_* (console.c)
 *   FM1B_UAC 1              USB audio input: the master output, recordable over the cable at 44.1 kHz (checked on an
 *                           FM-1 2026-10-16: no lost frame); FM1B_UAC_48K 0 (48 kHz too: needs the resampler's filter)
 *   FM1B_UAC_DEEP 0         1: the USB audio input keeps a half more in hand, for renders that take most of
 *                           their time (its 4 KB ring in the app's pool; 5.8 ms more latency)
 *   FM1B_UAC_RING_POOL 0    1: the USB audio input's 2 KB ring in the pool, its RAM left to the app
 *   FM1B_UAC_MEM 0          1: the USB audio rings (in and out) a block the app lends only while the computer streams
 *                           (fm1.toml usb_audio_mem = "app": plat.h plat_usb_audio_mem), not static RAM
 *   FM1B_UAC_OUT 1          USB audio output: the computer plays through the FM-1, mixed after the app and after the
 *                           USB recording's tap, at MASTER and plat_usb_play_gain (device/uac_mix.h)
 *   FM1B_UAC_CH 2           the USB audio input's channels (fm1.toml usb_audio_in_channels, 2, 4 or 8): 2 the master; any
 *                           other count the app's own (APP_USB_CAPTURE: app_usb_capture), 2 may be too
 *   FM1B_UAC_24 0           1: the USB audio input in 24-bit too (follows fm1.toml usb_audio_in_channels: up to 4 channels; its alt setting 2)
 *   FM1B_UAC_HOST_CLOCK 0   1: the USB audio input on the computer's clock (fm1.toml usb_audio_in_host_clock):
 *                           resampled to the host's 44.1 kHz, a synchronous endpoint; 0 the FM-1's own (asynchronous)
 *   FM1B_UAC_OUT_FEEDBACK 0 1: the USB audio output asynchronous (fm1.toml usb_audio_out_feedback): the computer sends
 *                           at the FM-1's own rate (explicit feedback on EP3 IN), played as sent, nothing resampled;
 *                           0 adaptive (resampled to the FM-1's clock). Not with FM1B_CDC (EP3)
 *   FM1B_UAC_OUT_24 0       1: the USB audio output in 24-bit too (fm1.toml usb_audio_out_24bit: its alt setting 2;
 *                           alt 1 stays 16-bit): the computer's 24 bits played whole
 *   FM1B_UAC_SPLIT 0        1: the USB audio input and output as two audio functions of their own, named (fm1.toml
 *                           usb_audio_split, usb_audio_in_name, usb_audio_out_name, usb_audio_in_channel_names): two
 *                           devices on a computer, each on its own clock, MIDI apart. Not with FM1B_CDC
 *   FM1B_TRS 1              MIDI in on the TRS jack
 *   APP_TOUCH               velocity and pressure from the keys (lib/touch.h)
 *   FM1B_BLE 0              Bluetooth MIDI (fm1.toml ble = true; tools/build.py --no-ble leaves it out)
 *   FM1B_MIRROR 0           the screen and panel mirrored over USB (fm1.toml mirror = true: mirror.c)
 *   FM1B_MSC 0              disk mode: the FM-1 as a USB drive of the app's blocks (fm1.toml msc = true: msc.c)
 *   FM1B_USB_NET 0          a USB network adapter (fm1.toml usb_net = true: felucca-bsp's FELUCCA_NCM; needs
 *                           wifi_stack = "own"): Link over the cable, and in MODE JANK the computer on the group's air
 *                           (wifi_own.c un_*, wifi/wifi_usbnet.h; plat_usb_net_*)
 *   FM1B_SD_WAKE 0          without FM1B_SD: a card on the panel's wires put in SPI mode at the start (fm1.toml sd_wake
 *                           = true: sd_wake.c)
 *   FM1B_SD 0               a microSD card on the LCD's SPI1 and its FAT files (fm1.toml sd = true: sd.c, lib/sd_fs.c,
 *                           lib/fatfs; felucca-bsp's fm1_sd_hw.h)
 *   FM1B_CARDS 0            card samples from the SD card (fm1.toml card_samples = true: lib/cards, docs/CARD-SAMPLES.md;
 *                           needs FM1B_SD)
 *   FM1B_BACKUP 0           backup and restore of the app's objects over USB (fm1.toml backup = true: backup.c)
 *   FM1B_MAPPS 0            an m-app opened from the firmware (fm1.toml mapps = true: lib/mapp.h, docs/MAPPS.md)
 *   FM1B_CARD_FILES 0       the card's files over USB (fm1.toml card_files = true: files.c; needs sd and backup)
 *   FM1B_RES 0              the resource region (fm1.toml resources = FILE: res.c; with backup)
 *   FM1B_CPU2 0             the second core (fm1.toml cpu2 = true: cpu2.c, felucca-bsp's fm1_cpu1.h)
 *   FM1B_CACHE_RAM 0        data-cache ways as RAM, 2, 4, 6 or 7 (fm1.toml cache_ram_ways: plat_cache_ram, felucca-bsp's
 *                           fm1_cache_ram.h; set and tested in fm1_cstart, main_fm1.c)
 *   FM1B_COMPANION 0        the companion services over USB (fm1.toml companion = true: companion.c) */
#include <stdint.h>
#include "plat.h"
#include "app.h"                  /* first: the scan's hooks below may call the app */
#ifdef APP_TOUCH
#include "touch.h"                /* velocity and pressure from the keys (lib/touch.c) */
#endif
#ifdef APP_KEY_SENSE              /* the keys' readings (plat_sense) to the app, by key: 0..26 */
#define FM1_KEY_OF(col, rowbit) ((uint32_t)FM1_KEYMAP[rowbit][col] - 14u)
#define FM1_INPUT_ANALOG(col, rowbit, v, driven) \
    (FM1_KEYMAP[rowbit][col] >= 14 ? app_key_sample(FM1_KEY_OF(col, rowbit), (v), fm1_ticks(), (int)(driven)) : (void)0)
#define FM1_INPUT_DRIVE(col, rowbit) (FM1_KEYMAP[rowbit][col] >= 14 && app_key_drive(FM1_KEY_OF(col, rowbit)))
#define FM1_INPUT_PROBE(col, rowbit, v, pressed) \
    (FM1_KEYMAP[rowbit][col] >= 14 ? app_key_probe(FM1_KEY_OF(col, rowbit), (v), (pressed)) : (void)0)
#define FM1_INPUT_LED_OK(col, rowbit) (FM1_KEYMAP[rowbit][col] < 14 || app_key_led_ok(FM1_KEY_OF(col, rowbit)))
#endif
#include "fm1_time.h"
#include "fm1_sys.h"
#include "fm1_irq.h"
#include "fm1_guard.h"
/* The input scan's rate (fm1.toml input_hz: FM1B_INPUT_HZ, felucca-bsp's FM1_INPUT_HZ: keys, knobs and LEDs, one column
 * a tick) and TIMER5's (FM1B_T5_HZ), which also polls USB and runs the app's tick. TIMER5 never runs slower than
 * 2 kHz, so USB is polled at 2 kHz or more at every input rate (MIDI as before, USB audio's one packet per 1 ms frame
 * with a poll to spare); with usb_audio_channels it stays at 10 kHz (the stream serviced every 0.1 ms). The scan then
 * runs on 1 tick in FM1B_T5_SCAN_DIV (input_hz 1000: every other 2 kHz tick).
 *   input_hz  TIMER5  scan       USB poll        app tick
 *   10000     10 kHz  each tick  each 5th: 2 kHz each 10th
 *    5000      5 kHz  each tick  each 2nd: 2.5   each 5th
 *    2000      2 kHz  each tick  each: 2 kHz     each 2nd
 *    1000      2 kHz  each 2nd   each: 2 kHz     each 2nd
 *   (usb_audio_channels: 10 kHz, the scan each 2nd / 5th / 10th, the rest as at 10000) */
#ifndef FM1B_INPUT_HZ
#define FM1B_INPUT_HZ 10000
#endif
#if FM1B_INPUT_HZ != 10000 && FM1B_INPUT_HZ != 5000 && FM1B_INPUT_HZ != 2000 && FM1B_INPUT_HZ != 1000
#error "FM1B_INPUT_HZ (fm1.toml input_hz): 10000, 5000, 2000 or 1000"
#endif
#if defined(FM1B_UAC_CH) && FM1B_UAC_CH > 2
#define FM1B_T5_HZ 10000          /* (usb_audio_channels: see main_fm1.c) */
#elif FM1B_INPUT_HZ < 2000
#define FM1B_T5_HZ 2000
#else
#define FM1B_T5_HZ FM1B_INPUT_HZ
#endif
#define FM1_INPUT_HZ FM1B_INPUT_HZ
#define FM1_T5_PERIOD (6000000u / FM1B_T5_HZ)   /* (felucca-bsp's fm1_timer.h: 600 at 10 kHz) */
#define FM1B_T5_SCAN_DIV (FM1B_T5_HZ / FM1B_INPUT_HZ)
#define FM1B_T5_USB_DIV (FM1B_T5_HZ / 2000)    /* (5000: 2, 2.5 kHz: never slower than 2 kHz) */
#define FM1B_T5_APP_DIV (FM1B_T5_HZ / 1000)
#define FM1B_T5_WRAP (FM1B_T5_HZ == 2000 ? 2 : 10)   /* a multiple of the three */
#define FM1B_T5_LATE_US (3000000u / FM1B_T5_HZ)       /* a gap of over 3 ticks: the tick held up (300 us at 10 kHz) */
#include "fm1_input.h"
#include "fm1_timer.h"
#include "fm1_audio.h"
#include "fm1_adc.h"
#include "fm1_jack.h"               /* the headphone jack's switch (PB5): plat_headphones */
#include "fm1_lcd_hw.h"
#if FM1B_SD || FM1B_SD_WAKE
#include "fm1_sd_hw.h"            /* the SD card on the LCD's SPI1 (felucca-bsp: the board's pins; sd.c) */
#endif
#if FM1B_WIFI || FM1B_BLE || defined(FELUCCA_USB_SERIAL_FN)
#define FL_UID 1                          /* the flash's unique ID: the WiFi MAC, the Bluetooth name (plat_chip_uid) */
#endif
#ifndef FM1B_ERASE_SLICED
#define FM1B_ERASE_SLICED 0       /* 1: a store or data-area erase in windows of about 1 ms, the sound on between them
                                   * (app.h or the environment; felucca-bsp FL_ERASE_SLICED, plat_flash_held); 0: one
                                   * window, the sound silenced first */
#endif
#define FL_ERASE_SLICED FM1B_ERASE_SLICED
#if FM1B_ERASE_SLICED
static int usb_audio_taken(void);          /* (below, after usb.c) */
#define FLS_SLICE_NOW() (usb_audio_taken() ? 200u : 1000u)   /* an erase or program window's own time: 0.2 ms while a
                                           * computer takes USB audio (it drops a packet past ~0.3 ms with the interrupts
                                           * off, 2026-12-08), else 1 ms: at 0.2 an erase barely progresses, ~60 ms a
                                           * sector, the main loop held up and the card's streams run dry, 2026-12-09 */
#endif
#ifndef FLS_SLICES_MAX
#define FLS_SLICES_MAX 1000u              /* (windows before the rest is held in one: 200 ms of erasing at 200 us) */
#endif
static uint32_t flash_held;               /* erases that held the sound for the whole erase (plat_flash_held) */
#define FL_ERASE_HELD() (flash_held++)
#ifndef FM1B_BACKLIGHT
#define FM1B_BACKLIGHT 0          /* 1: the screen's brightness (fm1.toml backlight = true: plat_backlight); 0: always
                                   * full, plat_backlight does nothing, and none of its code is built */
#endif
#if defined FM1B_CPU2 && FM1B_CPU2
static void cpu2_flash_wait(void);               /* (cpu2.c: the XIP goes off in a window, so no job may be running) */
#else
#define cpu2_flash_wait() ((void)0)
#endif
#if FM1B_BACKLIGHT
/* the backlight lit in every flash window (interrupts off: the tick that dims it stops, perhaps with it dark, and a dark
 * spell of over ~0.5 ms latches the FM-1's backlight driver off until a power-off; plat_fm1.c plat_backlight) */
#define FM1_FLASH_ENTER() (cpu2_flash_wait(), fm1_lcd_backlight(1))
#else
#define FM1_FLASH_ENTER() cpu2_flash_wait()
#endif
#if FM1B_ERASE_SLICED
static void erase_gap(void);                     /* (between an erase's windows: plat_erase_gap's) */
#define FLS_GAP_HOOK() erase_gap()
#endif
#include "fm1_flash.h"
#include "fm1_xip.h"
#include "fm1_perf.h"
#include "fm1_clock.h"
#if FM1B_MAPPS
#include "fm1_ram_app.h"          /* a RAM app entered (main_fm1.c mapp_boot) */
#endif
#ifndef FM1B_CACHE_RAM
#define FM1B_CACHE_RAM 0
#endif
#if FM1B_CACHE_RAM
#include "fm1_cache_ram.h"        /* data-cache ways as RAM (fm1.toml cache_ram_ways): plat_cache_ram */
#endif

#include "libc.c"
#include "lcd.c"
#include "gfx.c"

static volatile uint32_t fm1_ms;  /* milliseconds since boot (TIMER4-based, TIMER5 ISR) */
#define RING_PUBLISH() __asm__ volatile("" ::: "memory")

#include "fm1b_config.h"          /* APP_NAME, APP_VERSION, APP_BLOCK ...: the app's, or the defaults */
#include "sys_text.c"             /* the faces of the platform's own screens: fm1-base's, or the app's (APP_SYS_TEXT) */
#define HALF_FRAMES APP_BLOCK     /* the audio half, as felucca-bsp's usb.c expects it */

#define FELUCCA_OTA 1             /* M-UPGRADE update entry: keeps the web installer working */
#ifndef FM1B_CDC
#define FM1B_CDC 0
#endif
#define FELUCCA_CDC FM1B_CDC
#ifndef FM1B_UAC
#define FM1B_UAC 1
#endif
#define FELUCCA_UAC FM1B_UAC
#ifndef FM1B_UAC_48K
#define FM1B_UAC_48K 0            /* 48 kHz too: needs uac_fir.h, the resampler's filter (not in fm1-base yet) */
#endif
#define FELUCCA_UAC_48K FM1B_UAC_48K
#ifndef FM1B_UAC_OUT
#define FM1B_UAC_OUT 1            /* the computer plays through the FM-1 (USB audio output) */
#endif
#define FELUCCA_UAC_OUT FM1B_UAC_OUT
#ifndef FM1B_UAC_CH
#define FM1B_UAC_CH 2             /* the USB audio input's channels: 2 the master, else the app's (APP_USB_CAPTURE) */
#endif
#define FELUCCA_UAC_CH FM1B_UAC_CH
#ifndef FM1B_UAC_24
#define FM1B_UAC_24 0             /* 1: 24-bit too (the input's alt setting 2; alt 1 stays 16-bit) */
#endif
#define FELUCCA_UAC_24 FM1B_UAC_24
#ifndef FM1B_UAC_HOST_CLOCK
#define FM1B_UAC_HOST_CLOCK 0     /* 1: the input on the computer's clock (felucca-bsp resamples it to 44.1 kHz) */
#endif
#define FELUCCA_UAC_HOST_CLOCK FM1B_UAC_HOST_CLOCK
#ifndef FM1B_UAC_OUT_FEEDBACK
#define FM1B_UAC_OUT_FEEDBACK 0   /* 1: the output asynchronous, its rate the FM-1's (felucca-bsp's explicit feedback) */
#endif
#define FELUCCA_UAC_OUT_FEEDBACK FM1B_UAC_OUT_FEEDBACK
#ifndef FM1B_UAC_OUT_24
#define FM1B_UAC_OUT_24 0         /* 1: the output in 24-bit too (its alt setting 2; alt 1 stays 16-bit) */
#endif
#define FELUCCA_UAC_OUT_24 FM1B_UAC_OUT_24
#ifndef FM1B_UAC_SPLIT
#define FM1B_UAC_SPLIT 0          /* 1: the input and the output as two audio functions (felucca-bsp's names, IADs) */
#endif
#define FELUCCA_UAC_SPLIT FM1B_UAC_SPLIT
#ifndef FM1B_UAC_CAPTURE
#define FM1B_UAC_CAPTURE 0        /* 1: the app fills every channel (usb_audio_in_channels, APP_USB_CAPTURE) */
#endif
#define FELUCCA_UAC_CAPTURE FM1B_UAC_CAPTURE
#if FM1B_UAC_CH > 2
#define FELUCCA_UAC_STALL_POLLS 200u     /* the stream serviced every 10 kHz tick (main_fm1.c): 20 ms of polls */
#endif
#if FM1B_UAC && FM1B_UAC_CAPTURE && !defined APP_USB_CAPTURE
#error "usb_audio_in_channels: the app gives them (app.h APP_USB_CAPTURE, app_usb_capture)"
#endif
#ifndef FM1B_UAC_DEEP
#define FM1B_UAC_DEEP 0           /* 1: the USB audio input holds a half more (renders past ~40 % of their time
                                   * otherwise run its ring dry: holds in the recording); its 4 KB ring in the pool */
#endif
#define FELUCCA_UAC_DEEP FM1B_UAC_DEEP
#ifndef FM1B_UAC_RING_POOL
#define FM1B_UAC_RING_POOL 0      /* 1: the USB audio input's ring (2 KB; deep: 4) in the pool, not in RAM (an app whose
                                   * RAM is full: fm1-radio) */
#endif
#if FM1B_UAC_DEEP || FM1B_UAC_RING_POOL
#define FELUCCA_UAC_RING_ATTR PLAT_POOL
#endif
#ifndef FM1B_UAC_MEM
#define FM1B_UAC_MEM 0            /* 1: the USB audio rings lent by the app while the computer streams (plat_usb_audio_mem) */
#endif
#define FELUCCA_UAC_MEM FM1B_UAC_MEM
#ifndef FELUCCA_ID
#define FELUCCA_ID "FM-1_000"     /* package identity (tools/build.py passes the firmware's) */
#endif
#ifndef FM1B_MIRROR
#define FM1B_MIRROR 0
#endif
#ifndef FM1B_RES
#define FM1B_RES 0
#endif
#ifndef FM1B_MAPPS
#define FM1B_MAPPS 0
#endif
#ifndef FM1B_CARD_FILES
#define FM1B_CARD_FILES 0
#endif
#if FM1B_CARD_FILES && !(FM1B_SD && FM1B_BACKUP)
#error "card_files needs sd and backup (fm1.toml)"
#endif
#ifndef FM1B_BACKUP
#define FM1B_BACKUP 0
#endif
#ifndef FM1B_CPU2
#define FM1B_CPU2 0
#endif
#ifndef FM1B_COMPANION
#define FM1B_COMPANION 0
#endif
#define FELUCCA_MIRROR FM1B_MIRROR /* usb.c's ring for mirror.c's frames */
#ifndef FM1B_USB_HOST
#define FM1B_USB_HOST 0
#endif
#define FELUCCA_USB_HOST FM1B_USB_HOST /* the USB MIDI host (plat_usb_host) */
#ifdef APP_USB_HOST_NO_RAW
#define FELUCCA_USB_HOST_RAW 0       /* no raw input (plat_usb_host_rx never has a packet): its ring's 256 B */
#endif
#ifdef APP_USB_HOST_NO_MIDI
#define FELUCCA_USB_HOST_MIDI 0      /* no USB-MIDI devices on the host (a firmware that wants only a USB drive) */
#endif
#ifdef APP_USB_HOST_NO_HUB
#define FELUCCA_USB_HOST_HUB 0       /* no devices behind a hub on the host: its probe and port polling */
#endif
#if defined APP_USB_HOST_NAME && FM1B_USB_HOST
#define FELUCCA_USB_HOST_NAME 1      /* the device's product string (plat_usb_host_name) */
#endif
#ifndef FM1B_MSC
#define FM1B_MSC 0
#endif
#define FELUCCA_MSC FM1B_MSC      /* disk mode: usb.c's mass-storage descriptors and EP3 (msc.c) */
#ifndef FM1B_USB_NET
#define FM1B_USB_NET 0
#endif
#define FELUCCA_NCM FM1B_USB_NET  /* the network adapter: usb.c's CDC-NCM function (wifi_own.c moves its frames) */
#ifndef FM1B_SD_WAKE
#define FM1B_SD_WAKE 0
#endif
#ifndef FM1B_SD
#define FM1B_SD 0
#endif
#ifndef FM1B_USB_DRIVE
#define FM1B_USB_DRIVE 0          /* with FM1B_SD and FM1B_USB_HOST: a USB drive as the card (fm1.toml usb_drive;
                                   * usbdisk.c, drive.c; felucca-bsp's mass-storage host) */
#endif
#if FM1B_USB_DRIVE
#define FELUCCA_USB_HOST_MSC 1
#endif
#ifndef FM1B_SD_AHEAD
#define FM1B_SD_AHEAD 0           /* with FM1B_SD: an app's read read ahead in SPI1's interrupt, this many blocks
                                   * (fm1.toml sd_read_ahead; sd_ahead.h) */
#endif
#ifndef FM1B_MIDI_STAMP
#define FM1B_MIDI_STAMP 0         /* 1: MIDI in stamped where it lands, USB and the jack (fm1.toml midi_stamp = true;
                                   * plat_midi_in_t24); 0: when the app read it */
#endif
#define FELUCCA_MIDI_STAMP FM1B_MIDI_STAMP
#ifdef APP_TICK_FAST              /* the app's 10 kHz tick sends its clock by plat_midi_rt: felucca-bsp's usb_midi_rt (off without it) */
#define FELUCCA_MIDI_RT 1
#endif
#ifndef FM1B_CRASHLOG
#define FM1B_CRASHLOG 0           /* 1: the crash history in flash, 0xE2000..0xE3FFF, and the stacks' room at a crash
                                   * (fm1.toml crash_history = true: crashlog.c, stacks.c) */
#endif
#ifndef FM1B_DBGSTATS
#define FM1B_DBGSTATS 0           /* 1: the debug stats in flash, 0xE4000..0xE4EFF (fm1.toml debug_stats = true:
                                   * dbgstats.c; with FM1B_CRASHLOG) */
#endif
#ifndef FM1B_HEADPHONES
#define FM1B_HEADPHONES 0         /* 1: the headphone jack read every main-loop pass (fm1.toml headphones = true;
                                   * plat_headphones); 0: not read, plat_headphones -1 */
#endif
#if FM1B_CARD_FILES
#define SXQ 256u                  /* the SysEx send ring, in packets: a streamed read's (files.c) sent from the timer's
                                   * tick while the main loop waits on the render (1 KB of RAM) */
#else
#define SXQ 128u                  /* the SysEx send ring, in packets: a whole screen-reader SAY (ANN_MAX + 9 bytes) */
#endif
#ifdef APP_SYSEX_BYTE
#define FELUCCA_SYSEX_BYTE(b) app_sysex_byte(b)   /* the app's, every SysEx byte from USB (plat.h APP_SYSEX_BYTE) */
#endif
#if FM1B_BLE_REMOTE                     /* the remote over Bluetooth (ble_remote.h): every SysEx send asks it first */
static int br_hook(const uint8_t *p, uint32_t n);
static int br_pkt(uint32_t pkt, uint32_t now);
#define FELUCCA_SX_SEND_HOOK br_hook
#endif
#include "usb.c"
#if FM1B_ERASE_SLICED
static int usb_audio_taken(void)
{
#if FELUCCA_UAC
    return usb.up && usb.config && uac.alt;
#else
    return 0;
#endif
}
#endif
#include "console.c"              /* the USB serial console's bytes for the app (plat_console_*, FM1B_CDC) */
#ifndef FM1B_TRS
#define FM1B_TRS 1
#endif
#if FM1B_TRS
#include "midi_uart.c"
#endif

static uint8_t flash_ok;          /* JEDEC id matched at boot */
#if FM1B_WIFI || FM1B_BLE || defined(FELUCCA_USB_SERIAL_FN)
static uint8_t flash_uid[16];     /* the flash's factory unique ID (plat_chip_uid), read at boot */
#endif
static void audio_silence(void);
#if FM1B_ERASE_SLICED
static int data_erase(uint32_t off);   /* (main_fm1.c) */
#endif
#if FM1B_ERASE_SLICED
static void (*erase_gap_fn)(void);
static uint32_t erase_gap_t;
void plat_erase_gap(void (*fn)(void)) { erase_gap_fn = fn; }
static void erase_gap(void)
{
    static uint8_t in;
    const uint32_t now = fm1_ticks();
    if (!erase_gap_fn || in || now - erase_gap_t < 4000u * FM1_TICKS_PER_US)
        return;
    in = 1;
    erase_gap_fn();
    erase_gap_t = fm1_ticks();
    in = 0;
}
#else
void plat_erase_gap(void (*fn)(void)) { (void)fn; }
#endif
static int st_read(uint32_t off, void *dst, uint32_t n)   /* 256-byte IRQ-off windows: audio keeps up */
{
    uint8_t *d = dst;
    while (n) {
        uint32_t k = n > 256u ? 256u : n, f = irq_save();
        int rc;
        cpu2_flash_wait();
        rc = FL_FAR(fl_read_ram)(off, d, k);
        irq_restore(f);
        if (rc)
            return rc;
        off += k;
        d += k;
        n -= k;
    }
    return 0;
}
static int pe_finish(void);               /* (plat_fm1.c: an erase stepped by the main loop, finished first) */
static int st_erase(uint32_t off)
{
    if (pe_finish() < 0)
        return -8;
#if !FM1B_ERASE_SLICED
    uint32_t took;
#endif
    if (!FL_STORE_OK(off, 0x1000u))
        return -8;
#if FM1B_ERASE_SLICED
    return data_erase(off);
#else
    audio_silence();
    return fl_erase4k(off, &took);
#endif
}
static int st_prog(uint32_t off, const void *src, uint32_t n)
{
    if (!FL_STORE_OK(off, n) || pe_finish() < 0)
        return -8;
#if FM1B_ERASE_SLICED
    if (usb_audio_taken())
        return fl_write_sliced(off, src, n);   /* (the main loop's, as st_erase's windows: a save kept USB audio up;
                                            * an update's writes stay one window a page, ota_prog) */
#endif
    return fl_write(off, src, n);
}
#include "storage.c"

struct bootguard_s { uint32_t magic, failed, pending; };
extern struct bootguard_s bootguard;
/* (no OTA_FLASH_ID: the identity reply's bytes 24..26 stay 0. Installers that strip only trailing zeros, as The
 * Firmware Hub's, take a reply with the flash ID for no FM-1 at all: "No FM-1 found", 2026-11-06) */
#include "ota.c"
static uint32_t ota_now_ms(void) { return fm1_ms; }
static void ota_idle(void) { fm1_wdt_feed(); }
static int ota_in_area(uint32_t off, uint32_t n) { return FL_IN(off, n, OTA_AREA, OTA_AREA + OTA_AREA_LEN); }
static int ota_erase(uint32_t off)
{
    (void)pe_finish();
    uint32_t took;
    if (!ota_in_area(off, 0x1000u) || (off & 0xFFFu))
        return -8;
    audio_silence();
    return fl_erase4k(off, &took);
}
static int ota_prog(uint32_t off, const void *p, uint32_t n)
{
    (void)pe_finish();
    if (!ota_in_area(off, n))
        return -8;
    return fl_write(off, p, n);
}
static int ota_fread(uint32_t off, void *p, uint32_t n) { return st_read(off, p, n); }
static void ota_show(uint32_t step, int32_t code)
{
    static const char *const STEP[] = {"", "PACKAGE", "CHECK HEAD", "LOADER", "CONFIRM", "RESTART"};
    lcd_fill(0, 0, 240, 240, C_BLACK);
    sys_box(0, 92, 240, SYS_S, "UPDATE", C_WHITE, 1);
    if (step < 9u) {
        sys_box(0, 124, 240, SYS_S, STEP[step < 6u ? step : 0], C_HI, 1);
        return;
    }
    sys_box(0, 124, 240, SYS_S, code == 1 ? "DRY RUN OK" : "FAILED", C_HI, 1);
    fm1_delay_ms(1500);
}
static void radio_clean_exit(void);
static void ota_commit(const uint8_t *parm)
{
    radio_clean_exit();                                   /* an update, not a crash: Bluetooth starts again after it */
    bootguard.pending = 0;                              /* intentional reset */
    bootguard.failed = 0;                               /* a new install starts with a clean slate */
    usb_detach();
    fm1_delay_ms(30);
    fm1_enter_update(parm);
}

#define ANN_NAME APP_NAME " " APP_VERSION
#define ANN_DATA PLAT_POOL
#include "ann_words.h"            /* the link to the app's words file (tools/gen_words.py, from the app's words.tsv) */
#include "announce.c"             /* the screen as text for a screen reader (fm1-reader) */
#if FM1B_BACKUP
static uint8_t backup_streaming(void);
#else
static uint8_t backup_streaming(void) { return 0; }
#endif
static int ann_wire_send(const uint8_t *p, uint32_t n)   /* never waits: no room (nobody reading), a backup
                                                          * streaming: not sent */
{
#if FM1B_BLE_REMOTE
    {
        int r = br_hook(p, n);           /* (the screen reader's lines over Bluetooth: ble_remote.h) */
        if (r != -2)
            return r;
    }
#endif
    if (!usb.config || usb.suspended || backup_streaming() || sx_busy || SXQ - (so_w - so_r) < (n + 2u) / 3u)
        return -1;
    return ota_wire_send(p, n);
}
#include "panel.c"
#if FM1B_BOOT_UPKR && (FM1B_BLE || FM1B_WIFI)
#include "boot_upkr.h"            /* shared UPKR decoder (also unpacks ble_rf_prog once at radio start) */
#endif
#if FM1B_BLE || FM1B_WIFI
#include "radio.c"                /* the shim's platform, a radio's start; Bluetooth MIDI (FM1B_BLE, ble/: the shim, the
                                   * MIDI service) */
#else
#include "radio_none.c"           /* the build with no radio: nothing of JieLi's linked */
#endif
#if FM1B_BLE_REMOTE
#if !FM1B_BLE_OWN
#error "FM1B_BLE_REMOTE (fm1.toml ble_remote) needs the own Bluetooth stack (ble_stack = \"own\")"
#endif
#include "ble_remote.h"               /* the remote over Bluetooth: SysEx on the computer's link taken as USB's */
#endif
#if FM1B_USB_NET && !FM1B_WIFI_OWN
#error "FM1B_USB_NET (fm1.toml usb_net) needs the own Wi-Fi stack (wifi_stack = \"own\"): its IP layer and Link"
#endif
#if FM1B_WIFI_OWN
#include "wifi_own.c"             /* WiFi on the own stack (wifi/, felucca-bsp's chip/fm1_wifi.h; link/ with FM1B_LINK) */
#if FM1B_WIFI_REMOTE
#include "wifi_remote.c"          /* the Wi-Fi remote: one UDP link for the mirror, the app's SysEx and MIDI, paired peers */
#endif
#elif FM1B_WIFI
#include "wifi.c"                 /* WiFi (ble/wifi/, the SDK's lwIP) */
#endif
#if FM1B_MIRROR
#include "mirror.c"               /* the screen and the panel mirrored over USB (web/mirror/, tools/fm1_mirror.py) */
#if FM1B_WIFI_REMOTE                /* fm1.toml wifi_remote = true (with wifi_stack = "own"): off by default */
#include "mirror_wifi.c"          /* and over the Wi-Fi remote's link (UDP): the viewers, their ring */
#define MR_NET mr_via_net
#else
#define MR_NET 0
static int mr_from_usb(int op) { (void)op; return 1; }
static void mr_net_poll(void) {}
static uint32_t mwn_free(void) { return 0; }
static void mwn_put(const uint8_t *p, uint32_t n) { (void)p, (void)n; }
static int mwn_link(void) { return -1; }
static int mwn_busy(void) { return 1; }
static void mwn_pump(void) {}
static int mwn_ctl_send(const uint8_t *p, uint32_t n) { (void)p, (void)n; return -1; }
#endif
static uint32_t mr_free(void) { return MR_NET ? mwn_free() : MRQ - (mr_w - mr_r); }
static void mr_put(const uint8_t *p, uint32_t n)
{
    uint32_t w = mr_w, i;
    if (MR_NET) {
        mwn_put(p, n);
        return;
    }
    for (i = 0; i < n; i++)
        mr_q[(w + i) % MRQ] = p[i];
    RING_PUBLISH();                                 /* the bytes before the index: usb.c sends whole frames */
    mr_w = w + n;
}
static int mr_link(void)
{
    if (MR_NET)
        return mwn_link();
    return usb.config ? (int)(midi_links & 0x7FFFFFFFu) : -1;
}
static void mr_pump(void)
{
    if (MR_NET)
        mwn_pump();
    else
        usb_mirror_pump();
}
static int mr_busy(void) { return MR_NET ? mwn_busy() : !usb.config || usb.suspended || backup_streaming(); }
static int mr_ctl_send(const uint8_t *p, uint32_t n)
{
    if (MR_NET)
        return mwn_ctl_send(p, n);
    if (sx_busy || SXQ - (so_w - so_r) < (n + 2u) / 3u)
        return -1;
    return ota_wire_send(p, n);
}
static void mr_redraw(void)                         /* the app draws everything again (APP_REDRAW) */
{
#ifdef APP_REDRAW
    app_redraw();
#endif
}
static int mr_test(int on)                          /* a test session (APP_MIRROR_TEST): 1 done, 0 refused */
{
#ifdef APP_MIRROR_TEST
    return app_mirror_test(on);
#else
    return !on;
#endif
}
#else
static uint32_t mirror_in_buttons(void) { return 0; }
static uint32_t mirror_in_keys(void) { return 0; }
static int32_t mirror_in_enc(int role) { (void)role; return 0; }
static uint32_t mirror_in_master(uint32_t pot) { return pot; }
static void mirror_enc(int role, int32_t n) { (void)role, (void)n; }
static void mirror_leds(uint32_t buttons, uint32_t keys, uint32_t dim_buttons, uint32_t dim_keys)
{
    (void)buttons, (void)keys, (void)dim_buttons, (void)dim_keys;
}
static void mirror_mid(uint32_t buttons, uint32_t keys) { (void)buttons, (void)keys; }
#endif
#include "plat_fm1.c"
#if FM1B_CPU2
#include "cpu2.c"                 /* the second core: plat_cpu2_* */
#endif
#if FM1B_MSC
#include "msc.c"                  /* disk mode: the FM-1 as a USB drive (plat_disk_*) */
#endif
#if FM1B_SD_WAKE
#include "sd_wake.c"              /* (no card support: an m-card in the FM-1 kept readable for the next firmware) */
#endif
#if FM1B_SD
#if FM1B_USB_DRIVE                /* the m-card's calls under their own names: drive.c's plat_sd_* pick a drive */
#define plat_sd_read mc_sd_read
#define plat_sd_write mc_sd_write
#define plat_sd_read_open mc_sd_read_open
#define plat_sd_read_next mc_sd_read_next
#define plat_sd_write_open mc_sd_write_open
#define plat_sd_write_next mc_sd_write_next
#define plat_sd_close mc_sd_close
#define plat_sd_sectors mc_sd_sectors
#define plat_sd_state mc_sd_state
#define plat_sd_bench mc_sd_bench
#define sd_card_start mc_card_start
#define sd_card_stop mc_card_stop
int mc_sd_read(uint32_t, void *, uint32_t);
int mc_sd_write(uint32_t, const void *, uint32_t);
int mc_sd_read_open(uint32_t, uint32_t);
int mc_sd_read_next(void *, uint32_t);
int mc_sd_write_open(uint32_t);
int mc_sd_write_next(const void *);
int mc_sd_close(void);
uint32_t mc_sd_sectors(void);
int mc_sd_state(void);
int mc_sd_bench(uint32_t, uint32_t, int, uint32_t *);
#endif
#include "sd.c"                   /* the card: plat_sd_read / _write (on SPI1 between the LCD's transfers) */
#if FM1B_USB_DRIVE
#undef plat_sd_read
#undef plat_sd_write
#undef plat_sd_read_open
#undef plat_sd_read_next
#undef plat_sd_write_open
#undef plat_sd_write_next
#undef plat_sd_close
#undef plat_sd_sectors
#undef plat_sd_state
#undef plat_sd_bench
#undef sd_card_start
#undef sd_card_stop
#include "usbdisk.c"              /* a USB drive: SCSI over felucca-bsp's bulk-only transport */
#include "drive.c"                /* plat_sd_* to the drive selected (plat_drive_select) */
#endif
#include "sd_fs.c"                /* its files: FatFs, plat_sd_start */
#endif
#if FM1B_BACKUP
#include "backup.c"               /* backup and restore of the app's objects over USB (tools/fm1_backup.py) */
#if FM1B_CARD_FILES
#include "files.c"                /* the card's files over USB (tools/fm1_files.py) */
static inline int cf_stream_pkt(uint32_t pkt) { return usb_sx_put(pkt); }   /* (a streamed read: felucca-bsp's SysEx queue) */
static void cf_stream_hold(int on) { usb_sx_hold(on); }
static void cf_stream_idle(void) { usb_sx_pump(); fm1_wdt_feed(); }
static void cf_stream_on(int on) { usb_sx_stream(on); }
#endif
static uint8_t backup_streaming(void) { return bu.on; }
static int rs_fetch(uint32_t addr, uint8_t *dst, uint32_t n) { return ota_read(addr, dst, n); }
static int rs_note(uint32_t addr)                   /* (past the question: no session deadline, 3 tries) */
{
    uint8_t b[8];
    ota_deadline = 0;
    return ota_read(addr, b, 8);
}
static int rs_playing(void) { return app_backup_playing() != 0; }
static void rs_screen(const char *a, const char *b)
{
    lcd_fill(0, 0, 240, 240, C_BLACK);
    sys_box(0, 92, 240, SYS_S, a, C_WHITE, 1);
    if (b)
        sys_box(0, 124, 240, SYS_S, b, C_HI, 1);
}
static void rs_begin(void)                          /* a backup is coming: patient now (5 s a read, 2 min in all) */
{
    app_panic();
    ota_try_ms = 5000u;
    ota_deadline = ota_now_ms() + 120000u;
}
static void rs_show(uint32_t pct);
#if FM1B_RES
#include "fm1_res.h"              /* FM1B_RES_LEN, FM1B_RES_CRC: the build's resources (build.py, from the file) */
#include "res.c"                  /* the resource region (tools/fm1_resources.py) */
#endif
static void rs_show(uint32_t pct)
{
    char b[8];
    uint32_t i = 0;
    if (pct >= 100u)
        b[i++] = '1';
    if (pct >= 10u)
        b[i++] = (char)('0' + pct / 10u % 10u);
    b[i++] = (char)('0' + pct % 10u);
    b[i++] = '%';
    b[i] = 0;
    if (!pct)
        lcd_fill(0, 0, 240, 240, C_BLACK);
    sys_box(0, 92, 240, SYS_S, "RESTORE", C_WHITE, 1);
    sys_box(0, 124, 240, SYS_S, b, C_HI, 1);
}
static int rs_ask(void)                             /* SEL yes, HOME no, playing / 60 s: their own (RS_ASK_*). The hand's buttons only */
{
    uint32_t t0 = fm1_ms, was = plat_buttons() & ~mirror_in_buttons() & ~remote.btn;
    rs_screen("RESTORE FROM USB?", "SEL yes   HOME no");
    sys_box(0, 156, 240, SYS_S, rs_part ? "keeps what is not in it" : APP_BACKUP_WHAT, C_GRAY, 1);
    ann_say(rs_part ? "Restore from USB? It keeps what is not in the file. SEL: yes. HOME: no."
                    : "Restore from USB? It " APP_BACKUP_WHAT ". SEL: yes. HOME: no.", 0, ANN_NOW | ANN_KEEP);
    while (fm1_ms - t0 < 60000u) {
        uint32_t b = plat_buttons() & ~mirror_in_buttons() & ~remote.btn, down = b & ~was;
        fm1_wdt_feed();
        was = b;
        if (down >> B_SEL & 1u)
            return 1;
        if (down >> B_HOME & 1u)
            return RS_ASK_HOME;
        if (rs_playing())
            return RS_ASK_PLAYING;
    }
    return RS_ASK_TIMEOUT;
}
static void rs_reload(void)
{
    app_panic();
    app_backup_restored();
}
static int rs_rec_erase(void) { return ota_erase(RS_REC); }
static int rs_rec_prog(uint32_t off, const void *src, uint32_t n) { return ota_prog(RS_REC + off, src, n); }
static int rs_rec_read(uint32_t off, void *dst, uint32_t n) { return ota_fread(RS_REC + off, dst, n); }
static int bu_room(void)                            /* the SysEx ring empty: a frame goes in whole; -1: USB gone */
{
    if (!usb.config || usb.suspended)
        return -1;
    return so_w == so_r;
}
static int bu_send(const uint8_t *p, uint32_t n) { return ota_wire_send(p, n); }
static void bu_flush(void) { app_backup_flush(); }
static void bu_hold(int on) { app_backup_hold(on); }
#endif
#if FM1B_COMPANION
#include "companion.c"            /* the companion services over USB (docs/COMPANION.md: web/companion, tools/fm1_companion.py) */
static int cp_send(const uint8_t *p, uint32_t n) { return usb.config ? ota_wire_send(p, n) : -1; }
static int cp_room(uint32_t n)                      /* the SysEx ring takes it now: nobody else holds it, no backup */
{
    return usb.config && !usb.suspended && !sx_busy && !backup_streaming() && SXQ - (so_w - so_r) >= (n + 2u) / 3u;
}
static uint32_t cp_link(void) { return usb.config ? usb.resets + 1u : 0u; }
static int cp_held(void) { return backup_streaming(); }   /* (the app's saving held: no file written meanwhile) */
#ifdef APP_FILE_OBJS
#if ST_BOUNCED
static int cp_obj_read(uint32_t obj, uint32_t off, uint8_t *dst, uint32_t n)   /* (storage.c st_load_at: the current
                                                                                * copy, checked, page by page) */
{
    if (!flash_ok || obj >= OBJ_NOBJ)
        return -1;
    return st_load_at(obj, off, dst, n);
}
#else
static int cp_obj_read(uint32_t obj, uint32_t off, uint8_t *dst, uint32_t n)   /* (from storage.c's buffer: st_current
                                                                                * leaves the current copy there, checked;
                                                                                * st_load_at, as here) */
{
    st_hdr_t h;
    if (!flash_ok || obj >= OBJ_NOBJ || st_current(obj, &h) < 0 || off > h.len || n > h.len - off)
        return -1;
    memcpy(dst, st_buf + off, n);
    return 0;
}
#endif
#endif
#endif
#ifdef APP_TOUCH
#include "touch.c"
#endif
#ifdef APP_BTDEV
#include "btdev.c"                /* Bluetooth MIDI devices for an app's page (lib/btdev.h) */
#endif
#if FM1B_MAPPS
#include "mapp.c"                 /* an m-app opened, and its answer (lib/mapp.h, fm1.toml mapps) */
#endif
#if FM1B_CARDS
#include "cards/cards.c"           /* card samples (lib/cards, fm1.toml card_samples) */
#endif
#include "app.c"
#include "main_fm1.c"

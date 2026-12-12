/* SPDX-License-Identifier: MPL-2.0 */
/* A USB drive as the card (device/usbdisk.c, device/drive.c; fm1.toml usb_drive): the SCSI layer against a model of a
 * USB stick behind felucca-bsp's bulk-only transport (usb_msc_*, as chip/usb_host.c gives them: tests/usb_host_test.c
 * there tests that part against the controller's registers), beside the m-card (device/sd.c on tests/sd_card_model.h),
 * FatFs on top (lib/sd_fs.c). A reader with no card, a drive becoming ready, FatFs on the drive and on the m-card in
 * turn, sectors from aligned and unaligned buffers, an app's streams (chunked commands, a slow drive's SD_E_BUSY, a
 * stream closed early, to the end), a write stream, a command the drive fails, a stall, a phase error, the drive pulled.
 *   cc -std=c99 -DPLAT_HOST -DFF_USE_MKFS=1 -Iinclude -Ilib -Itests -o usbdisk_test tests/usbdisk_test.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "plat.h"
#include "sd_card_model.h"

static void sd_bus_lend(void);
static void lcd_sync(void) { sd_bus_lend(); }
#define LCD_BAUD 0u
static uint32_t lcd_baud_run = LCD_BAUD;
uint32_t plat_ms(void) { return sdm_ms; }
#define FM1B_MSC 1                         /* plat_sd_disk, on a disk mode always mounted */
int plat_disk_poll(void) { return PLAT_DISK_MOUNTED; }
uint32_t plat_disk_idle_ms(void) { return 0; }

/* ------------------------------------------------------------------ the stick, as usb_msc_* see it --- */
enum { USB_MSC_ERR = -1, USB_MSC_STALL = -2, USB_MSC_GONE = -3 };
enum { UH_DEV_NONE, UH_DEV_MIDI, UH_DEV_MSC };     /* (felucca-bsp usb_host.c's: the kind a hub's scan takes first) */
static uint32_t host_prefer;
static void usb_host_prefer(uint32_t cls) { host_prefer = cls; }
#define UM_BLOCKS 4096u
static struct {
    uint8_t *img;
    uint32_t session, gen;                 /* 0: nothing on the port */
    uint8_t phase;                         /* 0 a CBW next, 1 IN data, 2 OUT data, 3 the CSW */
    const uint8_t *src;
    uint8_t *dst;
    uint32_t len, pos, out_left, tag, status, residue;
    uint8_t data[64], csw[13];
    uint8_t halted_in, asked;
    uint8_t *to;
    uint32_t delay, delay_set;             /* IN polls NAKed before a command's first packet */
    uint32_t not_ready, attention, no_medium, fail_next, phase_err_next, stall_mid;   /* faults */
    uint32_t sense;
    uint32_t cmds, reads, resets, clears, polls, rx_pkts;
} um;
#define UD_TICKS() (um.polls * 20u)        /* (usbdisk.c's fine clock: 20 us a poll) */
#define UD_TICKS_PER_US 1u
#define UD_IDLE() (sdm_ms++)

static uint32_t um_be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void um_csw(void)
{
    uint32_t t = um.tag;
    memcpy(um.csw, "USBS", 4);
    um.csw[4] = (uint8_t)t, um.csw[5] = (uint8_t)(t >> 8), um.csw[6] = (uint8_t)(t >> 16), um.csw[7] = (uint8_t)(t >> 24);
    um.csw[8] = (uint8_t)um.residue, um.csw[9] = (uint8_t)(um.residue >> 8), um.csw[10] = um.csw[11] = 0;
    um.csw[12] = (uint8_t)um.status;
    if (um.phase_err_next) {
        um.phase_err_next = 0;
        um.csw[12] = 2;
    }
    um.phase = 3;
    um.src = um.csw;
    um.len = 13;
    um.pos = 0;
}
static void um_fail(uint32_t sense)
{
    um.status = 1;
    um.sense = sense;
}
static void um_cbw(const uint8_t *b)
{
    const uint8_t *cb = b + 15;
    uint32_t want = (uint32_t)b[8] | (uint32_t)b[9] << 8 | (uint32_t)b[10] << 16 | (uint32_t)b[11] << 24, lba, k;
    if (memcmp(b, "USBC", 4)) {
        printf("FAIL: not a CBW\n");
        exit(1);
    }
    um.cmds++;
    um.tag = (uint32_t)b[4] | (uint32_t)b[5] << 8 | (uint32_t)b[6] << 16 | (uint32_t)b[7] << 24;
    um.status = um.residue = um.pos = 0;
    um.delay = um.delay_set;
    if (cb[0] == 0x03) {                   /* REQUEST SENSE: its sense, then cleared */
        memset(um.data, 0, 18);
        um.data[0] = 0x70, um.data[2] = (uint8_t)(um.sense >> 16), um.data[12] = (uint8_t)(um.sense >> 8);
        um.data[13] = (uint8_t)um.sense;
        um.sense = 0;
        um.src = um.data, um.len = want < 18u ? want : 18u, um.phase = 1;
        return;
    }
    if (um.fail_next) {                    /* the next command refused: a failed CSW, its data (if IN) a halt */
        um.fail_next = 0;
        um_fail(0x030000u | 0x1100u);      /* MEDIUM ERROR, UNRECOVERED READ ERROR */
        um.residue = want;
        if (want && (b[12] & 0x80u))
            um.halted_in = 1;
        if (want && !(b[12] & 0x80u)) {
            um.dst = 0, um.out_left = want, um.phase = 2;
            return;
        }
        um_csw();
        return;
    }
    switch (cb[0]) {
    case 0x00:                             /* TEST UNIT READY */
        if (um.no_medium)
            um_fail(0x023A00u);
        else if (um.not_ready)
            um.not_ready--, um_fail(0x020401u);
        else if (um.attention)
            um.attention--, um_fail(0x062800u);
        um_csw();
        return;
    case 0x25:                             /* READ CAPACITY(10) */
        memset(um.data, 0, 8);
        um.data[2] = (uint8_t)((UM_BLOCKS - 1u) >> 8), um.data[3] = (uint8_t)(UM_BLOCKS - 1u), um.data[6] = 2;
        um.src = um.data, um.len = 8, um.phase = 1;
        return;
    case 0x28:
    case 0x2A:
        lba = um_be32(cb + 2);
        k = (uint32_t)cb[7] << 8 | cb[8];
        if (want != k * 512u || lba + k > UM_BLOCKS) {
            printf("FAIL: READ/WRITE(10) %u+%u, %u bytes\n", lba, k, want);
            exit(1);
        }
        if (cb[0] == 0x28) {
            um.reads += k;
            um.src = um.img + lba * 512u, um.len = want, um.phase = want ? 1 : 3;
            if (um.stall_mid && k > 1) {
                um.stall_mid = 0;
                um.len = 512;                  /* one block, then the endpoint halted */
                um.halted_in = 2;
                um.residue = want - 512u;
                um_fail(0x031100u);
            }
            if (!want)
                um_csw();
        } else {
            um.dst = um.img + lba * 512u, um.out_left = want, um.phase = 2;
            if (!want)
                um_csw();
        }
        return;
    }
    um_fail(0x052000u);                    /* ILLEGAL REQUEST */
    um.residue = want;
    if (want && (b[12] & 0x80u))
        um.halted_in = 1;
    um_csw();
}
static uint32_t usb_msc_ready(void) { return um.session != 0; }
static uint32_t usb_msc_session(void) { return um.session; }
static int usb_msc_out(const void *p, uint32_t n)
{
    if (!um.session)
        return USB_MSC_GONE;
    if (um.phase == 2) {
        if (n > um.out_left) {
            printf("FAIL: OUT data past the CBW's length\n");
            exit(1);
        }
        if (um.dst)
            memcpy(um.dst, p, n), um.dst += n;
        um.out_left -= n;
        if (!um.out_left)
            um_csw();
        return 0;
    }
    if (um.phase != 0 || n != 31) {
        printf("FAIL: a CBW out of step (phase %u, %u bytes)\n", um.phase, n);
        exit(1);
    }
    um_cbw((const uint8_t *)p);
    return 0;
}
static uint8_t um_rxbuf[64];               /* (felucca-bsp's uh_rx) */
static const uint8_t *usb_msc_rx_buf(void) { return um_rxbuf; }
static void usb_msc_rx_req(void *p, uint32_t room)
{
    (void)room;
    um.to = p ? (uint8_t *)p : um_rxbuf;
    um.asked = 1;
}
static int usb_msc_rx_poll(uint32_t room, uint32_t *done)
{
    uint32_t n;
    *done = 0;
    um.polls++;
    if (!um.session)
        return USB_MSC_GONE;
    if (!um.asked)
        return USB_MSC_ERR;
    if (um.halted_in == 1 || (um.halted_in == 2 && um.phase == 1 && um.pos >= um.len)) {
        um.halted_in = 1;
        um.asked = 0;
        if (um.phase == 1)
            um_csw();                      /* (the data given up: the CSW after the halt is cleared) */
        return USB_MSC_STALL;
    }
    if (um.phase != 1 && um.phase != 3) {
        sdm_ms++;                          /* nothing owed: NAKed */
        return 0;
    }
    if (um.delay) {
        um.delay--;
        sdm_ms++;
        return 0;
    }
    n = um.len - um.pos > 64u ? 64u : um.len - um.pos;
    memcpy(um.to, um.src + um.pos, um.to == um_rxbuf ? n : n < room ? n : room);
    um.pos += n;
    um.rx_pkts++;
    um.asked = 0;
    *done = 1;
    if (um.pos >= um.len) {
        if (um.phase == 1)
            um_csw();
        else
            um.phase = 0;
    }
    return (int)n;
}
static int usb_msc_rx(void *p, uint32_t n, uint32_t ms)
{
    uint32_t got = 0, done, t;
    int r;
    while (got < n) {
        usb_msc_rx_req((uint8_t *)p + got, n - got);
        t = sdm_ms;
        while ((r = usb_msc_rx_poll(n - got, &done)) == 0 && !done)
            if (sdm_ms - t > ms) {
                um.session = 0;            /* (the transport ends a silent drive's session) */
                return USB_MSC_GONE;
            }
        if (r < 0)
            return r;
        got += (uint32_t)r;
        if (r < 64)
            break;
    }
    return (int)got;
}
static int usb_msc_clear(uint32_t in)
{
    if (!um.session)
        return USB_MSC_GONE;
    um.clears++;
    if (in)
        um.halted_in = 0;
    return 0;
}
static int usb_msc_reset(void)
{
    if (!um.session)
        return USB_MSC_GONE;
    um.resets++;
    um.phase = 0;
    um.halted_in = 0;
    um.asked = 0;
    return 0;
}
static uint32_t host_switches, host_on;
static void usb_host_switch(uint32_t on) { host_switches++, host_on = on; }
static void um_plug(void)
{
    um.session = ++um.gen;
    um.phase = 0;
    um.halted_in = 0;
    um.asked = 0;
}

/* ------------------------------------------------------------ the platform, as device/unity.c builds it --- */
#define FM1B_USB_DRIVE 1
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
#if FM1B_SD_PROF
static uint32_t fm1_ticks(void) { return um.polls * 480u; }   /* (sd.c's bench: 20 us a poll) */
#endif
#include "../device/sd.c"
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
#include "../device/usbdisk.c"
#include "../device/drive.c"
#include "../lib/sd_fs.c"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
static uint8_t pat(uint32_t s, uint32_t i) { return (uint8_t)(s * 11u + i * 7u + (i >> 9)); }

static void files(const char *name, uint32_t salt)   /* a file written, read back */
{
    FIL f;
    UINT n;
    static uint8_t b[3000];
    uint32_t i;
    for (i = 0; i < sizeof b; i++)
        b[i] = (uint8_t)(i * 3u + salt);
    CHECK(f_open(&f, name, FA_CREATE_ALWAYS | FA_WRITE) == FR_OK);
    CHECK(f_write(&f, b, sizeof b, &n) == FR_OK && n == sizeof b);
    CHECK(f_close(&f) == FR_OK);
    memset(b, 0, sizeof b);
    CHECK(f_open(&f, name, FA_READ) == FR_OK);
    CHECK(f_read(&f, b, sizeof b, &n) == FR_OK && n == sizeof b);
    f_close(&f);
    for (i = 0; i < sizeof b; i++)
        if (b[i] != (uint8_t)(i * 3u + salt)) {
            CHECK(0);
            break;
        }
}

int main(void)
{
    static uint8_t buf[8 * 512 + 8] __attribute__((aligned(4))), work[FF_MAX_SS];
    uint32_t i, k;
    int r;
    um.img = calloc(UM_BLOCKS, 512);
    sdm.img = calloc(65536, 512);          /* the m-card */
    sdm.sectors = 65536, sdm.hc = 1, sdm.v2 = 1, sdm.idle = 1, sdm.init_left = 3;

    /* the m-card by default: the port left a device */
    CHECK(plat_drive() == PLAT_DRIVE_MCARD && plat_sd_start() == SD_E_NOFS && plat_sd_sectors() == 65536);
    CHECK(f_mkfs("", 0, work, sizeof work) == FR_OK && plat_sd_start() == 0);
    files("MCARD.BIN", 1);
    CHECK(!host_switches);

    /* the USB drive selected: the m-card let go, the port a host; nothing on it yet */
    plat_drive_select(PLAT_DRIVE_USB);
    CHECK(plat_drive() == PLAT_DRIVE_USB && host_switches == 1 && host_on == 1 && plat_sd_state() == 0);
    CHECK(plat_sd_start() == SD_E_NOCARD && plat_sd_state() == SD_E_NOCARD && !plat_drive_usb());
    /* a card reader with no card in it */
    um_plug();
    um.no_medium = 1;
    CHECK(plat_drive_usb() && plat_sd_start() == SD_E_NOCARD);
    /* the card put in: becoming ready twice, then "medium changed", then ready; no file system yet */
    um.no_medium = 0, um.not_ready = 2, um.attention = 1;
    CHECK(plat_sd_start() == SD_E_NOFS && plat_sd_state() == 1 && plat_sd_sectors() == UM_BLOCKS);
    CHECK(f_mkfs("", 0, work, sizeof work) == FR_OK && plat_sd_start() == 0);
    files("USB.BIN", 2);
    CHECK(um.cmds > 10 && !um.resets);

    /* sectors: many at once, aligned and not */
    for (i = 0; i < 8 * 512; i++)
        buf[i + 1] = pat(3000, i);
    CHECK(plat_sd_write(3000, buf + 1, 8) == 0);
    for (i = 0; i < 8 * 512; i++)
        CHECK(um.img[3000 * 512 + i] == pat(3000, i));
    memset(buf, 0, sizeof buf);
    CHECK(plat_sd_read(3000, buf, 8) == 0 && !memcmp(buf, um.img + 3000 * 512, 8 * 512));
    CHECK(plat_sd_read(UM_BLOCKS - 1u, buf, 2) == SD_E_RANGE);

    /* a stream: 40 blocks in commands of 16, a slow drive's first packets (SD_E_BUSY at wait 0), read through */
    for (i = 0; i < 64u * 512u; i++)
        um.img[2000 * 512 + i] = pat(2000, i);
    um.delay_set = 3;
    k = um.cmds;
    CHECK(plat_sd_read_open(2000, 40) == 0);
    {
        uint32_t got = 0, busy = 0;
        while (got < 40) {
            r = plat_sd_read_next(buf, 0);
            if (r == SD_E_BUSY) {
                busy++;
                CHECK(busy < 200);
                continue;
            }
            CHECK(r == 0 && !memcmp(buf, um.img + (2000 + got) * 512u, 512));
            if (r)
                break;
            got++;
        }
        CHECK(got == 40 && busy >= 3 && plat_sd_read_next(buf, 0) == SD_E_RANGE);
    }
    CHECK(um.cmds - k == 3 && um.phase == 0);   /* 16 + 16 + 8, each with its CSW read */
    um.delay_set = 0;
    CHECK(plat_sd_close() == 0);
    /* a stream closed after 5 of its blocks: the command's other 11 drained, the drive in step for what follows */
    CHECK(plat_sd_read_open(2000, 0) == 0);
    for (i = 0; i < 5; i++)
        CHECK(plat_sd_read_next(buf, 1000) == 0 && !memcmp(buf, um.img + (2000 + i) * 512u, 512));
    CHECK(plat_sd_close() == 0 && um.phase == 0 && !um.resets);
    CHECK(plat_sd_read(2001, buf, 1) == 0 && !memcmp(buf, um.img + 2001 * 512u, 512));
    /* a stream closed with a block's first packet asked for and not yet in */
    um.delay_set = 5;
    CHECK(plat_sd_read_open(2000, 20) == 0 && plat_sd_read_next(buf, 0) == SD_E_BUSY);
    CHECK(plat_sd_close() == 0 && um.phase == 0 && !um.resets);
    um.delay_set = 0;
    /* to the drive's end (n 0) */
    CHECK(plat_sd_read_open(UM_BLOCKS - 3u, 0) == 0);
    for (i = 0; i < 3; i++)
        CHECK(plat_sd_read_next(buf, 1000) == 0);
    CHECK(plat_sd_read_next(buf, 1000) == SD_E_RANGE && plat_sd_close() == 0);

    /* a write stream: a block a command */
    CHECK(plat_sd_write_open(100) == 0);
    for (i = 0; i < 3; i++) {
        memset(buf, (int)(0x40 + i), 512);
        CHECK(plat_sd_write_next(0) == 0 && plat_sd_write_next(buf) == 0);
    }
    CHECK(plat_sd_close() == 0 && um.img[100 * 512] == 0x40 && um.img[102 * 512 + 511] == 0x42);

    /* a read the drive fails: its sense read, SD_E_READ after the retry fails too; the next read good */
    um.fail_next = 1;
    k = um.cmds;
    CHECK(plat_sd_read(3000, buf, 2) == 0 && um.cmds - k == 3);   /* failed, sense, then good */
    CHECK(!memcmp(buf, um.img + 3000 * 512, 1024));
    /* a stream's command that stalls after a block: SD_E_READ, the stream over, the drive in step after */
    um.stall_mid = 1;
    CHECK(plat_sd_read_open(2000, 4) == 0 && plat_sd_read_next(buf, 1000) == 0);
    r = plat_sd_read_next(buf, 1000);
    CHECK(r == SD_E_READ && plat_sd_state() == 1);
    CHECK(plat_sd_read(2002, buf, 1) == 0 && !memcmp(buf, um.img + 2002 * 512u, 512));
    /* a phase error: the reset recovery, then the read again */
    um.phase_err_next = 1;
    k = um.resets;
    CHECK(plat_sd_read(2003, buf, 1) == 0 && um.resets == k + 1u && !memcmp(buf, um.img + 2003 * 512u, 512));
    files("USB2.BIN", 3);
#if FM1B_SD_PROF
    {   /* a test build's bench and counters (card_stat.py bench / stat) */
        uint32_t o[13] = {0}, v[UDS_N];
        CHECK(plat_sd_bench(2000, 4, 0, o) == 0 && o[5] == 4);
        CHECK(plat_sd_bench(2000, 4, 2, o) == 0 && o[5] == 8);
        CHECK(plat_sd_bench(UM_BLOCKS - 2u, 4, 0, o) == SD_E_RANGE);
        plat_drive_stats(v);
        CHECK(v[UDS_CMDS] > 50 && v[UDS_BLOCKS] >= 45 && v[UDS_BUSY] >= 3 && v[UDS_ERRS] >= 1 && !v[UDS_LOST]);
    }
#endif

    /* the drive pulled mid-stream: SD_E_TIMEOUT, the card no longer started; plugged in again: found by a start */
    CHECK(plat_sd_read_open(2000, 10) == 0 && plat_sd_read_next(buf, 1000) == 0);
    um.session = 0;
    r = plat_sd_read_next(buf, 1000);
    CHECK((r == SD_E_TIMEOUT || r == SD_E_STATE) && plat_sd_state() == SD_E_NOCARD && !plat_drive_usb());
    CHECK(plat_sd_read(0, buf, 1) == SD_E_STATE);
    um_plug();
    CHECK(plat_sd_state() == SD_E_NOCARD);  /* (a new session: not this start's drive until a start) */
    CHECK(plat_sd_start() == 0);
    files("USB.BIN", 4);
    /* a drive found again behind the app's back: the old start not trusted */
    um_plug();
    CHECK(plat_sd_state() == SD_E_NOCARD && plat_sd_start() == 0);

    /* back to the m-card: the port a device, its files as they were */
    plat_drive_select(PLAT_DRIVE_MCARD);
    CHECK(host_switches == 2 && host_on == 0 && plat_sd_state() == 0);
    CHECK(plat_sd_start() == 0);
    {
        FILINFO fi;
        CHECK(f_stat("MCARD.BIN", &fi) == FR_OK && f_stat("USB.BIN", &fi) != FR_OK);
    }
    files("MCARD2.BIN", 5);
    CHECK(plat_sd_disk() != 0);            /* disk mode: the m-card's */
    plat_drive_select(PLAT_DRIVE_USB);
    CHECK(plat_sd_start() == 0 && plat_sd_disk() == 0);   /* ... never the USB drive's */

    printf("usbdisk: a USB drive as the card (%u commands, %u blocks read, %u resets): %s\n", um.cmds, um.reads,
           um.resets, fails ? "FAILED" : "OK");
    return fails != 0;
}

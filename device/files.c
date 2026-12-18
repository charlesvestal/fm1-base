/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* The card's files over USB (fm1.toml card_files = true: FM1B_CARD_FILES; needs sd and backup): a computer lists,
 * reads, writes, deletes and renames files on the FM-1's microSD card (tools/fm1_files.py, web/fm1files.js). Each
 * request is one frame in the update's framing (felucca-bsp ota.c: F0 pack7(00 59 cmd len24 body ~sum(body)) F7) and
 * gets one answer in the same framing, with the same cmd (0x70 .. 0x76: outside backup's, the mirror's and the
 * companion's; the companion's 0x61 files are the app's own objects, without folders); every request stands alone (no file stays open between
 * them), so a cable pulled leaves nothing half done but the file being written. The answer's first byte is the status
 * (CF_OK ..). Little-endian; a path is UTF-8 from the card's root ("/samples/kick.wav"), ending in a 0.
 *
 *   0x70 list    u16 skip, path            -> st, u16 next (0xFFFF: no more), entries: u8 flags (1: a folder, 2:
 *                                              its name cut short to fit),
 *                                              u32 size, u32 date (FAT: date << 16 | time), name, 0 (as many as fit)
 *   0x71 stat    path                      -> st, u8 flags, u32 size, u32 date, u32 CRC-32 of the file (zlib's; 0
 *                                              for a folder). The CRC reads the whole file: ~1.5 s a MB at 10 MHz,
 *                                              so a computer waits long for it and doesn't ask again
 *   0x72 read    u32 offset, path          -> st, u32 offset, up to CF_READ_MAX bytes (fewer: the file's end)
 *   0x73 write   u32 offset, u8 path length, path (without its 0), the bytes
 *                                          -> st, u32 the file's size now. Offset 0 makes the file new (empty);
 *                                              another offset must be the file's size (else CF_E_OFFSET, with its size:
 *                                              the computer goes on from there)
 *   0x74 delete  path                      -> st (a folder only when empty)
 *   0x75 rename  from, to                  -> st (to replaced when it is a file; from gone and to there: CF_OK, a
 *                                              rename sent again, done already)
 *   0x76 mkdir   path                      -> st (each folder along it made; one already there is fine)
 *   0x77 stream  u32 offset (a multiple of 512), u32 length (0: to the end), path
 *                                          -> frames 0x78, back to back: u32 offset, the bytes (512: a sector's; fewer at
 *                                              the end), then the answer 0x77: st, u32 the bytes sent, u32 the
 *                                              file's size (so a host needs no list for it). The host's pace
 *                                              sets the rate (as fast as felucca-bsp's 2 kHz poll sends, a
 *                                              64-byte packet a poll: ~80 KB/s of the file, not a request a piece
 *                                              of 120 bytes). A frame lost on the way: the host asks again from its
 *                                              offset
 *
 * Writing a file to replace another: write it as NAME.part, check its stat, then rename it (fm1_files.py does).
 * Main loop only, as every card call (usb_cmd): a card sample's streams wait meanwhile, so a computer copies files
 * while the FM-1 is stopped. */
#define CF_LIST 0x70u
#define CF_STAT 0x71u
#define CF_READ 0x72u
#define CF_WRITE 0x73u
#define CF_DELETE 0x74u
#define CF_RENAME 0x75u
#define CF_MKDIR 0x76u
#define CF_SREAD 0x77u
#define CF_SDATA 0x78u
#define CF_RUNS 64u                                   /* a streamed file's runs of sectors (FatFs's link map: a card written over time breaks files up) */
#ifndef BU_CHUNK
#define BU_CHUNK 128u                                 /* (the simulator: backup.c's) */
#endif
#define CF_READ_MAX 120u                              /* an answer's bytes (backup.c's frame: BU_CHUNK + 4) */
#define CF_OUT_MAX (BU_CHUNK + 4u)
enum { CF_OK, CF_E_CARD, CF_E_NONE, CF_E_IO, CF_E_BAD, CF_E_OFFSET, CF_E_EXISTS };
typedef char cf_out_ok[CF_READ_MAX + 5u <= CF_OUT_MAX ? 1 : -1];

#if FM1B_BACKUP && !defined PLAT_HOST
#define cf_out (bu_msg + 6)                           /* (the answer built in place in backup.c's frame: bu_frame copies
                                                       * it onto itself; no RAM of its own) */
typedef char cf_msg_ok[sizeof bu_msg >= 7u + CF_OUT_MAX ? 1 : -1];
#else
static uint8_t cf_out[CF_OUT_MAX];
#endif
static void cf_put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24); }
static uint32_t cf_get32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static int cf_st(FRESULT r)
{
    return r == FR_OK ? CF_OK : r == FR_NO_FILE || r == FR_NO_PATH || r == FR_INVALID_NAME ? CF_E_NONE
         : r == FR_EXIST || r == FR_DENIED ? CF_E_EXISTS : CF_E_IO;
}
/* a path in the body from at, ending in a 0 before n: it, or 0 */
static const char *cf_path(const uint8_t *b, uint32_t at, uint32_t n)
{
    for (uint32_t i = at; i < n; i++)
        if (!b[i])
            return i > at ? (const char *)b + at : 0;
    return 0;
}
static uint32_t cf_crc_add(uint32_t c, const uint8_t *b, uint32_t n)   /* zlib CRC-32's steps (not inverted) */
{
    static const uint32_t T[16] = {
        0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu, 0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
        0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu, 0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu};
    while (n--) {
        c ^= *b++;
        c = (c >> 4) ^ T[c & 15u];
        c = (c >> 4) ^ T[c & 15u];
    }
    return c;
}
static uint32_t cf_len(const char *p) { uint32_t n = 0; while (p[n]) n++; return n; }
static uint32_t cf_date(const FILINFO *fi) { return (uint32_t)fi->fdate << 16 | fi->ftime; }

static uint32_t cf_list(const uint8_t *b, uint32_t n)
{
    const char *p = cf_path(b, 2, n);
    uint32_t skip, k = 3, i = 0;
    DIR d;
    FILINFO fi;
    if (!p)
        return cf_out[0] = CF_E_BAD, 1u;
    skip = (uint32_t)(b[0] | b[1] << 8);
    FRESULT r = f_opendir(&d, p);
    if (r != FR_OK)
        return cf_out[0] = (uint8_t)cf_st(r), 1u;
    cf_out[1] = cf_out[2] = 0xFF;                     /* (no more, unless one does not fit) */
    for (;;) {
        if (f_readdir(&d, &fi) != FR_OK) {
            f_closedir(&d);
            return cf_out[0] = CF_E_IO, 1u;
        }
        if (!fi.fname[0])
            break;
        if (i++ < skip)
            continue;
        uint32_t ln = cf_len(fi.fname) + 1u, cut = 0;
        if (k == 3u && 12u + ln > CF_OUT_MAX)         /* (a name too long for an answer alone: cut, flag 2) */
            ln = CF_OUT_MAX - 12u, fi.fname[ln - 1u] = 0, cut = 2u;
        if (k + 9u + ln > CF_OUT_MAX) {
            cf_out[1] = (uint8_t)(i - 1u), cf_out[2] = (uint8_t)((i - 1u) >> 8);
            break;
        }
        cf_out[k] = (uint8_t)(((fi.fattrib & AM_DIR) ? 1u : 0u) | cut);
        cf_put32(cf_out + k + 1, (uint32_t)fi.fsize);
        cf_put32(cf_out + k + 5, cf_date(&fi));
        memcpy(cf_out + k + 9, fi.fname, ln);
        k += 9u + ln;
    }
    f_closedir(&d);
    cf_out[0] = CF_OK;
    return k;
}
static uint32_t cf_stat(const uint8_t *b, uint32_t n)
{
    const char *p = cf_path(b, 0, n);
    FILINFO fi;
    FIL f;
    uint32_t c = 0xFFFFFFFFu;
    UINT got;
    if (!p)
        return cf_out[0] = CF_E_BAD, 1u;
    FRESULT r = f_stat(p, &fi);
    if (r != FR_OK)
        return cf_out[0] = (uint8_t)cf_st(r), 1u;
    cf_out[1] = (fi.fattrib & AM_DIR) ? 1u : 0u;
    cf_put32(cf_out + 2, (uint32_t)fi.fsize);
    cf_put32(cf_out + 6, cf_date(&fi));
    if (!cf_out[1]) {
        if ((r = f_open(&f, p, FA_READ)) != FR_OK)
            return cf_out[0] = (uint8_t)cf_st(r), 1u;
        do {                                          /* (cf_out's tail as the buffer: 64 bytes a read) */
            if (f_read(&f, cf_out + 14, 64, &got) != FR_OK) {
                f_close(&f);
                return cf_out[0] = CF_E_IO, 1u;
            }
            c = cf_crc_add(c, cf_out + 14, got);
        } while (got == 64u);
        f_close(&f);
    }
    cf_put32(cf_out + 10, cf_out[1] ? 0u : ~c);
    cf_out[0] = CF_OK;
    return 14u;
}
static uint32_t cf_read(const uint8_t *b, uint32_t n)
{
    const char *p = cf_path(b, 4, n);
    FIL f;
    UINT got = 0;
    if (!p)
        return cf_out[0] = CF_E_BAD, 1u;
    const uint32_t off = cf_get32(b);
    FRESULT r = f_open(&f, p, FA_READ);
    if (r == FR_OK) {
        if (off > (uint32_t)f_size(&f))
            r = FR_INVALID_PARAMETER;
        else if ((r = f_lseek(&f, off)) == FR_OK)
            r = f_read(&f, cf_out + 5, CF_READ_MAX, &got);
        f_close(&f);
    }
    if (r != FR_OK)
        return cf_out[0] = (uint8_t)(r == FR_INVALID_PARAMETER ? CF_E_OFFSET : cf_st(r)), 1u;
    cf_out[0] = CF_OK;
    cf_put32(cf_out + 1, off);
    return 5u + got;
}
/* a streamed read's frames, written as they go (no frame buffer): ota.c's framing, F0 pack7(00 59 cmd len24 body
 * ~sum(body)) F7, in USB-MIDI packets of three bytes (cf_stream_pkt: the device's USB, the simulator's printout) */
static int cf_stream_pkt(uint32_t pkt);               /* 0, or -1: nobody reads */
static struct { uint32_t acc, nb, sum, k; uint8_t b[3]; } cfw;
static inline __attribute__((always_inline)) int cfw_wire(uint32_t v)   /* one wire byte (7 bits, or F0 / F7) */
{
    cfw.b[cfw.k++] = (uint8_t)v;
    if (cfw.k < 3u)
        return 0;
    cfw.k = 0;
    return cf_stream_pkt((v == 0xF7u ? 7u : 4u) | (uint32_t)cfw.b[0] << 8 | (uint32_t)cfw.b[1] << 16 |
                         (uint32_t)cfw.b[2] << 24);
}
static inline __attribute__((always_inline)) int cfw_byte(uint32_t v)   /* one byte of the message, packed 7 bits at a time */
{
    cfw.acc |= (v & 0xFFu) << cfw.nb;
    cfw.nb += 8u;
    while (cfw.nb >= 7u) {
        if (cfw_wire(cfw.acc & 0x7Fu))
            return -1;
        cfw.acc >>= 7;
        cfw.nb -= 7u;
    }
    return 0;
}
static int cfw_frame(uint32_t cmd, const uint8_t *h, uint32_t hn, const uint8_t *d, uint32_t dn)   /* body h then d */
{
    const uint32_t n = hn + dn;
    uint32_t i, s = 0;
    int rc = 0;
    cfw.acc = cfw.nb = cfw.k = 0;
    rc |= cfw_wire(0xF0u);
    rc |= cfw_byte(0) | cfw_byte(0x59u) | cfw_byte(cmd) | cfw_byte(n) | cfw_byte(n >> 8) | cfw_byte(n >> 16);
    for (i = 0; i < hn && !rc; i++)
        rc = cfw_byte(h[i]), s += h[i];
    for (i = 0; i < dn && !rc; i++)
        rc = cfw_byte(d[i]), s += d[i];
    if (rc || cfw_byte(~s))
        return -1;
    if (cfw.nb && cfw_wire(cfw.acc & 0x7Fu))
        return -1;
    if (cfw.k == 2u)                                  /* the end: F7 in the packet's last place (CIN 7) */
        return cfw_wire(0xF7u);
    cfw.b[cfw.k++] = 0xF7u;                           /* F7 with one or none before it: CIN 6 or 5 */
    {
        const uint32_t k = cfw.k;
        cfw.k = 0;
        return cf_stream_pkt((4u + k) | (uint32_t)cfw.b[0] << 8 | (k > 1u ? (uint32_t)cfw.b[1] << 16 : 0u));
    }
}
static void cf_stream_hold(int on);                   /* a frame's notes held back (the device: usb_sx_hold) */
static void cf_stream_idle(void);                     /* a sector read: the watchdog */
static void cf_stream_on(int on);                     /* EP1 sent from every tick of the timer meanwhile (usb_sx_stream) */
/* 0x77: the sectors of [off, off + len) one at a time, each sent as a frame 0x78 as soon as it is read: the file's
 * runs from FatFs's link map, the m-card's next sector coming by DMA while USB sends this one (sd.c's read stream);
 * else plainly; a file in more than CF_RUNS runs read through FatFs */
static uint32_t cf_sread(const uint8_t *b, uint32_t n)
{
    const char *p = cf_path(b, 8, n);
    FIL f;
    DWORD tbl[1 + 2 * CF_RUNS];
    struct { uint32_t fsec, lba, n; } run[CF_RUNS];
    uint32_t nrun = 0, off, len, size, sent = 0;
    uint8_t buf[2][512] __attribute__((aligned(4)));
    uint8_t h[4];
    int rc = 0, dma = 0;
    if (!p || n < 9u)
        return cf_out[0] = CF_E_BAD, 1u;
    off = cf_get32(b);
    len = cf_get32(b + 4);
    if (off & 511u)
        return cf_out[0] = CF_E_BAD, 1u;
    {
        FRESULT r = f_open(&f, p, FA_READ);
        if (r != FR_OK)
            return cf_out[0] = (uint8_t)cf_st(r), 1u;
    }
    size = (uint32_t)f_size(&f);
    if (off > size) {
        f_close(&f);
        return cf_out[0] = CF_E_OFFSET, 1u;
    }
    if (!len || len > size - off)
        len = size - off;
    f.cltbl = tbl;                                    /* its sectors: FatFs's link map, as runs (lib/cards/card.c) */
    tbl[0] = sizeof tbl / sizeof tbl[0];
    if (len && f_lseek(&f, CREATE_LINKMAP) == FR_OK) {
        const FATFS *fs = f.obj.fs;
        uint32_t fsec = 0;
        for (const DWORD *t = tbl + 1; t[0] && nrun < CF_RUNS; t += 2) {
            run[nrun].fsec = fsec;
            run[nrun].lba = (uint32_t)(fs->database + (LBA_t)fs->csize * (t[1] - 2u));
            run[nrun].n = (uint32_t)t[0] * fs->csize;
            fsec += run[nrun++].n;
        }
    }
    f.cltbl = 0;
    {
        const uint32_t s0 = off / 512u, s1 = (off + len + 511u) / 512u;
        uint32_t s, ri = 0, half = 0, lba = 0;
        int open = 0;                                 /* the card's read stream is at s, its DMA under way (device) */
#if !defined PLAT_HOST && FM1B_SD
        dma = nrun > 0 && sd.dma                      /* (the m-card's reads by DMA: sd.c's streams, as disk mode's) */
#if FM1B_USB_DRIVE
              && plat_drive() == PLAT_DRIVE_MCARD
#endif
            ;
#endif
        cf_stream_on(1);
        for (s = s0; s < s1 && !rc; s++) {
            const uint32_t at = s * 512u, k = at + 512u > off + len ? off + len - at : 512u;
            UINT got = 0;
            if (nrun) {
                while (ri < nrun && s >= run[ri].fsec + run[ri].n)
                    ri++;
                if (ri == nrun) {
                    rc = CF_E_IO;
                    break;
                }
                lba = run[ri].lba + (s - run[ri].fsec);
            }
#if !defined PLAT_HOST && FM1B_SD
            if (dma) {                                /* this sector by DMA (started for it last time, or now), then
                                                       * the next one's started before this one goes out */
                if (!open && (sd_rs_open(lba) || sd_rs_start(buf[half]))) {
                    dma = 0;                          /* (plainly from here) */
                    s--;
                    continue;
                }
                while (!sd_rs_poll())
                    cf_stream_idle();
                open = 0;
                if (sd_rs_finish()) {
                    dma = 0;
                    s--;                              /* (this sector again, plainly) */
                    continue;
                }
                if (s + 1u < s1) {
                    uint32_t rj = ri;
                    while (rj < nrun && s + 1u >= run[rj].fsec + run[rj].n)
                        rj++;
                    open = rj < nrun && run[rj].lba + (s + 1u - run[rj].fsec) == lba + 1u &&
                           sd_stream_mode() == SDS_READ && !sd_rs_start(buf[half ^ 1u]);
                }
            } else
#endif
            if (nrun ? plat_sd_read(lba, buf[half], 1) != 0
                     : (f_lseek(&f, at) != FR_OK || f_read(&f, buf[half], k, &got) != FR_OK || got != k)) {
                rc = CF_E_IO;
                break;
            }
            cf_stream_idle();
            cf_put32(h, at);
            cf_stream_hold(1);
            if (cfw_frame(CF_SDATA, h, 4u, buf[half], k))
                rc = CF_E_IO;                         /* (nobody reads: the rest not sent) */
            cf_stream_hold(0);
            if (!rc)
                sent += k;
            half ^= 1u;
        }
        cf_stream_on(0);
#if !defined PLAT_HOST && FM1B_SD
        if (open)
            (void)sd_rs_finish();                     /* (a sector started past an error: its DMA finished) */
        if (sd_stream_mode() == SDS_READ)
            sd_stream_close();
#endif
    }
    f_close(&f);
    cf_out[0] = (uint8_t)rc;
    cf_put32(cf_out + 1, sent);
    cf_put32(cf_out + 5, size);
    return 9u;
}
static uint32_t cf_write(const uint8_t *b, uint32_t n)
{
    char p[256];
    FIL f;
    UINT put;
    if (n < 5u || !b[4] || 5u + b[4] > n)
        return cf_out[0] = CF_E_BAD, 1u;
    const uint32_t off = cf_get32(b), pl = b[4], len = n - 5u - pl;
    memcpy(p, b + 5, pl);
    p[pl] = 0;
    FRESULT r = f_open(&f, p, off ? FA_WRITE | FA_OPEN_EXISTING : FA_WRITE | FA_CREATE_ALWAYS);
    if (r != FR_OK)
        return cf_out[0] = (uint8_t)cf_st(r), 1u;
    if ((uint32_t)f_size(&f) != off) {                /* (not where the computer thinks: its size, to go on from) */
        cf_put32(cf_out + 1, (uint32_t)f_size(&f));
        f_close(&f);
        return cf_out[0] = CF_E_OFFSET, 5u;
    }
    r = f_lseek(&f, off);
    if (r == FR_OK && len)
        r = f_write(&f, b + 5 + pl, len, &put), r = r == FR_OK && put != len ? FR_DISK_ERR : r;
    cf_put32(cf_out + 1, (uint32_t)f_size(&f));
    if (f_close(&f) != FR_OK && r == FR_OK)
        r = FR_DISK_ERR;
    cf_out[0] = (uint8_t)cf_st(r);
    return 5u;
}
static int cf_mkdirs(char *p)                         /* each folder along p (p changed and put back) */
{
    FRESULT r = FR_OK;
    for (char *s = p + 1; ; s++)
        if (!*s || *s == '/') {
            const char c = *s;
            *s = 0;
            r = f_mkdir(p);
            *s = c;
            if (r != FR_OK && r != FR_EXIST)
                return cf_st(r);
            if (!c)
                return CF_OK;
        }
}
/* the request cmd with its body: the answer's length in cf_out, 0 when cmd is not one of these */
static uint32_t cf_changes;                          /* (plat_card_files_changed) */
uint32_t plat_card_files_changed(void) { return cf_changes; }
static uint32_t cf_cmd(uint32_t cmd, const uint8_t *b, uint32_t n)
{
    const char *p, *q;
    char t[256];
    if (cmd < CF_LIST || cmd > CF_SREAD)
        return 0;
    if (plat_sd_state() != 1)
        return cf_out[0] = CF_E_CARD, 1u;
#ifdef APP_CARD_FILES_LEND
    app_card_files_lend();                            /* (the card's sector cache: the folders' sectors read once) */
#endif
    if (cmd >= CF_WRITE && cmd <= CF_MKDIR)         /* (a write, delete, rename or new folder: the app may look again) */
        cf_changes++;
    switch (cmd) {
    case CF_LIST: return cf_list(b, n);
    case CF_STAT: return cf_stat(b, n);
    case CF_READ: return cf_read(b, n);
    case CF_SREAD: return cf_sread(b, n);
    case CF_WRITE: return cf_write(b, n);
    case CF_DELETE:
        p = cf_path(b, 0, n);
        cf_out[0] = (uint8_t)(p ? cf_st(f_unlink(p)) : CF_E_BAD);
        return 1u;
    case CF_RENAME:
        p = cf_path(b, 0, n);
        q = p ? cf_path(b, cf_len(p) + 1u, n) : 0;
        if (!q)
            return cf_out[0] = CF_E_BAD, 1u;
        {                                             /* (to replaced only once from is there: a rename sent again,
                                                       * its answer late, must not delete the file it just made) */
            FILINFO fi, ft;
            const int to_file = f_stat(q, &ft) == FR_OK && !(ft.fattrib & AM_DIR);
            if (f_stat(p, &fi) != FR_OK)
                return cf_out[0] = to_file ? CF_OK : CF_E_NONE, 1u;   /* (from gone, to there: done already) */
            if (to_file)
                f_unlink(q);
        }
        cf_out[0] = (uint8_t)cf_st(f_rename(p, q));
        return 1u;
    default:                                          /* CF_MKDIR */
        p = cf_path(b, 0, n);
        if (!p || cf_len(p) >= sizeof t || p[0] != '/')
            return cf_out[0] = CF_E_BAD, 1u;
        memcpy(t, p, cf_len(p) + 1u);
        cf_out[0] = (uint8_t)cf_mkdirs(t);
        return 1u;
    }
}

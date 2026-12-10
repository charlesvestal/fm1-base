/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Henri David
 * Copyright (C) 2026 Charles Vestal (the store's objects as files, the commands' versions) */
/* Companion services over USB (fm1.toml companion = true: FM1B_COMPANION; docs/COMPANION.md): what a computer's page,
 * phone app or tool needs from any app, in the platform, so it needs no app-specific protocol for it:
 *   0x60  the capability query: the platform services built, the app's name, version and own tags
 *   0x61  files: the app's named objects listed, read, written (CRC-32, resumable), deleted. The app's store objects
 *         by default (app.h APP_FILE_OBJS: plat_store_*, whole objects); its own (APP_FILES: app_file_* hooks) after
 *         them, plat_file_*: a file kept in the data area as two copies, for an app that has nowhere else to keep it
 *   0x62  parameters (app.h APP_PARAMS): the app's described (id, name, range, labels, unit, group) for a generic page;
 *         get, set, and while watched what changed on the FM-1
 * In the update's SysEx framing (felucca-bsp ota.c: F0 pack7(00 59 cmd len24 body ~sum8(body)) F7), as backup.c and
 * mirror.c; one request at a time, each answered with its cmd.
 *
 * Hooks (the platform's: unity.c on the device, host/plat_host.c in the simulator):
 *   cp_send(p, n)   one whole F0..F7 frame to the computer (may wait for room): 0 = queued
 *   cp_room(n)      a frame of n bytes goes into the SysEx ring now without a wait (and nothing else holds it): 1
 *   cp_link()       the USB connection: 0 none; else a number new at each one
 *   cp_held()       the platform holds the app's saving now (a backup streams): 1, no file written
 *   cp_obj_read(obj, off, dst, n)   bytes off .. off + n of store object obj's current copy: 0 = read (APP_FILE_OBJS)
 * and plat_ms (plat.h). comp_step() in the main loop: what a watched parameter did.
 * comp_cmd(d, n) takes a decoded frame (d: 00 59 cmd len24 body sum, n its length, checked): 1 = the companion's,
 * every cmd from 0x60 to 0x6F (CP_FIRST .. CP_LAST: the companion's range, never an app's APP_USB_CMD). */
#ifndef FELUCCA_ID
#define FELUCCA_ID "FM-1_000"
#endif
#ifndef APP_COMPANION_EXTRAS
#define APP_COMPANION_EXTRAS ""
#endif
#define CP_HELLO 0x60u
#define CP_FILES 0x61u
#define CP_PARAMS 0x62u
#ifdef APP_PARAMS
#define CP_PARAMS_ON 1
#else
#define CP_PARAMS_ON 0
#endif
#define CP_FIRST 0x60u                                /* the companion's commands: 0x60 .. 0x6F, the ones it does not */
#define CP_LAST 0x6Fu                                 /* know taken and not answered (no app gets them) */
#define CP_VERSION 3u                                 /* 2: the backup's format at the answer's end (0x60); 3: each
                                                       * command's version after it */
#define CP_FILES_VERSION 1u                           /* the version of 0x61's requests and answers (0x60 tells it) */
#define CP_PARAMS_VERSION 1u                          /* 0x62's */
#if defined APP_FILES || defined APP_FILE_OBJS
#define CP_FILES_ON 1                                 /* files: the store's objects (APP_FILE_OBJS), the app's own (APP_FILES) */
#else
#define CP_FILES_ON 0
#endif
#ifndef FM1B_BACKUP_EXT
#define FM1B_BACKUP_EXT "bak"                         /* the backup files' extension (fm1.toml backup_ext: tools/build.py) */
#endif
#define CP_READ_MAX 256u                              /* a read's bytes at most (its answer fits the SysEx ring whole) */
#define CP_WRITE_MAX 512u                             /* a write's (the computer's frame: 640 bytes between F0 and F7) */
#define CP_BODY_MAX (12u + CP_READ_MAX)               /* the longest answer's body */

static int cp_send(const uint8_t *p, uint32_t n);
static int cp_room(uint32_t n);
static uint32_t cp_link(void);
static int cp_held(void);

static uint8_t cp_msg[7u + CP_BODY_MAX] PLAT_POOL;   /* (the pool: RAM the app's .bss does not count) */
static uint8_t cp_wire[2u + ((7u + CP_BODY_MAX) * 8u + 6u) / 7u] PLAT_POOL;
static uint32_t cp_n;                                 /* the answer's body so far (from cp_msg + 6) */

static uint32_t cp_rd16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static void cp_u8(uint32_t v)
{
    if (cp_n < CP_BODY_MAX)
        cp_msg[6u + cp_n++] = (uint8_t)v;
}
static void cp_u16(uint32_t v) { cp_u8(v), cp_u8(v >> 8); }
static void cp_u32(uint32_t v) { cp_u16(v), cp_u16(v >> 16); }
static void cp_str(const char *s, uint32_t max)       /* s and its 0, max characters at most */
{
    while (s && *s && max--)
        cp_u8((uint8_t)*s++);
    cp_u8(0);
}

static uint32_t cp_pack7(const uint8_t *in, uint32_t n, uint8_t *out)   /* 8-to-7, LSB first (ota.c's) */
{
    uint32_t acc = 0, nb = 0, o = 0;
    while (n--) {
        acc |= (uint32_t)*in++ << nb;
        nb += 8u;
        while (nb >= 7u) {
            out[o++] = (uint8_t)(acc & 0x7Fu);
            acc >>= 7;
            nb -= 7u;
        }
    }
    if (nb)
        out[o++] = (uint8_t)(acc & 0x7Fu);
    return o;
}

static void cp_begin(void) { cp_n = 0; }
static int cp_end(uint32_t cmd)                       /* the answer (cp_msg's body) framed and sent */
{
    uint32_t i, s = 0, w;
    cp_msg[0] = 0;
    cp_msg[1] = 0x59;
    cp_msg[2] = (uint8_t)cmd;
    cp_msg[3] = (uint8_t)cp_n;
    cp_msg[4] = (uint8_t)(cp_n >> 8);
    cp_msg[5] = 0;
    for (i = 0; i < cp_n; i++)
        s += cp_msg[6u + i];
    cp_msg[6u + cp_n] = (uint8_t)~s;
    cp_wire[0] = 0xF0;
    w = 1u + cp_pack7(cp_msg, 7u + cp_n, cp_wire + 1);
    cp_wire[w++] = 0xF7;
    return cp_send(cp_wire, w);
}

/* ------------------------------------------------- the capability query --- */
enum {
    CP_S_HELLO = 1u << 0, CP_S_FILES = 1u << 1, CP_S_PARAMS = 1u << 2, CP_S_BACKUP = 1u << 3, CP_S_MIRROR = 1u << 4,
    CP_S_READER = 1u << 5, CP_S_BLE = 1u << 6, CP_S_WIFI = 1u << 7, CP_S_UAC_IN = 1u << 8, CP_S_UAC_OUT = 1u << 9,
    CP_S_APP_SYSEX = 1u << 10, CP_S_APP_CMD = 1u << 11, CP_S_CPU2 = 1u << 12, CP_S_USB_HOST = 1u << 13,
    CP_S_BT_AUDIO = 1u << 14, CP_S_CRASHLOG = 1u << 15, CP_S_STATS = 1u << 16, CP_S_BLE_DEV = 1u << 17,
    CP_S_SD = 1u << 18, CP_S_DISK = 1u << 19, CP_S_RES = 1u << 20, CP_S_TOUCH = 1u << 21, CP_S_UAC_CH = 1u << 22
};
static uint32_t cp_services(void)
{
    uint32_t s = CP_S_HELLO | CP_S_READER;
#if defined FM1B_CRASHLOG && FM1B_CRASHLOG             /* (the crash history: fm1.toml crash_history = true, F0 7D 4C 48) */
    s |= CP_S_CRASHLOG;
#endif
#if CP_FILES_ON
    s |= CP_S_FILES;
#endif
#ifdef APP_PARAMS
    s |= CP_S_PARAMS;
#endif
#if defined FM1B_BACKUP && FM1B_BACKUP
    s |= CP_S_BACKUP;
#endif
#if defined FM1B_MIRROR && FM1B_MIRROR
    s |= CP_S_MIRROR;
#endif
#if FM1B_BLE
    s |= CP_S_BLE;
#endif
#if FM1B_WIFI
    s |= CP_S_WIFI;
#endif
#if !defined FM1B_UAC || FM1B_UAC              /* (on by default: device/unity.c; the simulator may not define it) */
    s |= CP_S_UAC_IN;
#if !defined FM1B_UAC_OUT || FM1B_UAC_OUT
    s |= CP_S_UAC_OUT;
#endif
#endif
#ifdef APP_SYSEX
    s |= CP_S_APP_SYSEX;
#endif
#ifdef APP_USB_CMD
    s |= CP_S_APP_CMD;
#endif
#if defined FM1B_CPU2 && FM1B_CPU2
    s |= CP_S_CPU2;
#endif
#if defined FM1B_USB_HOST && FM1B_USB_HOST
    s |= CP_S_USB_HOST;
#endif
#if FM1B_BT_AUDIO
    s |= CP_S_BT_AUDIO;
#endif
#if defined FM1B_DBGSTATS && FM1B_DBGSTATS            /* (the debug stats: F0 7D 4C 53) */
    s |= CP_S_STATS;
#endif
#if FM1B_BLE && FM1B_BLE_CENTRAL
    s |= CP_S_BLE_DEV;
#endif
#if defined FM1B_SD && FM1B_SD
    s |= CP_S_SD;
#endif
#if defined FM1B_MSC && FM1B_MSC
    s |= CP_S_DISK;
#endif
#if defined FM1B_RES && FM1B_RES
    s |= CP_S_RES;
#endif
#ifdef APP_TOUCH
    s |= CP_S_TOUCH;
#endif
#if defined FM1B_UAC_CH && FM1B_UAC_CH > 2
    s |= CP_S_UAC_CH;
#endif
    return s;
}
static uint32_t cp_nfiles(void);
static uint32_t cp_nparams(void);
static void cp_hello(void)
{
    cp_begin();
    cp_u8(CP_VERSION);
    cp_u32(cp_services());
    cp_u16(CP_READ_MAX);
    cp_u16(CP_WRITE_MAX);
    cp_u16(cp_nfiles());
    cp_u16(cp_nparams());
    cp_str(FELUCCA_ID, 31);
    cp_str(APP_NAME, 31);
    cp_str(APP_VERSION, 31);
    cp_str(APP_COMPANION_EXTRAS, 120);
#if defined FM1B_BACKUP && FM1B_BACKUP                /* version 2: the backup's format (backup.c's image: magic, version) */
    cp_u32(APP_BACKUP_MAGIC);
    cp_u16(APP_BACKUP_VERSION);
    cp_str(FM1B_BACKUP_EXT, 7);
#else
    cp_u32(0);                                        /* (no backup: magic 0, version 0, no extension) */
    cp_u16(0);
    cp_str("", 7);
#endif
    cp_u8(2);                                         /* version 3: each command's version (u8 n, n x (u8 cmd, u8 v)) */
    cp_u8(CP_FILES), cp_u8(CP_FILES_ON ? CP_FILES_VERSION : 0u);
    cp_u8(CP_PARAMS), cp_u8(CP_PARAMS_ON ? CP_PARAMS_VERSION : 0u);
    cp_end(CP_HELLO);
}

static uint32_t cp_crc(uint32_t c, const uint8_t *p, uint32_t n)   /* zlib's crc32(c, p, n): chains */
{
    static const uint32_t T[16] = {
        0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu, 0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
        0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu, 0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu};
    c = ~c;
    while (n--) {
        c ^= *p++;
        c = (c >> 4) ^ T[c & 15u];
        c = (c >> 4) ^ T[c & 15u];
    }
    return ~c;
}
static uint32_t cp_rd32(const uint8_t *p) { return cp_rd16(p) | cp_rd16(p + 2) << 16; }

/* an answer's status (files, parameters) */
enum { CP_OK, CP_BUSY, CP_NONE, CP_DENIED, CP_RANGE, CP_CRC, CP_FLASH, CP_ORDER, CP_BAD, CP_UNKNOWN };
#if CP_FILES_ON
/* ---------------------------------------------------------------- files --- */
enum { CF_LIST, CF_READ, CF_SUM, CF_BEGIN, CF_DATA, CF_COMMIT, CF_DELETE };
static struct {
    uint8_t on;
    uint16_t i;
    uint32_t size, crc, next, run;                    /* the file's size and CRC-32; the bytes come so far, their CRC */
} cw;

/* The store's objects as files (APP_FILE_OBJS: files 0 .. CS_N - 1): read in place from the current copy (cp_obj_read),
 * a write gathered whole in cs_buf, its CRC-32 checked there again at commit, then saved as the app saves it
 * (plat_store_save: a new copy, the old one current until it is whole) and the app told (app_file_changed). */
#ifdef APP_FILE_OBJS
static const plat_file_obj_t cs_obj[] = APP_FILE_OBJS;
#define CS_N ((uint32_t)(sizeof cs_obj / sizeof cs_obj[0]))
static int cp_obj_read(uint32_t obj, uint32_t off, uint8_t *dst, uint32_t n);
#if defined FM1B_BACKUP && FM1B_BACKUP && !defined PLAT_HOST && !defined APP_FILE_OBJ_MAX
#define APP_FILE_OBJ_MAX ST_PAYLOAD_MAX
#define cs_buf bu_buf                                 /* (backup.c's restore buffer: a restore in between fails the CRC) */
#else
#ifndef APP_FILE_OBJ_MAX
#define APP_FILE_OBJ_MAX PLAT_STORE_MAX               /* the largest object a computer may write */
#endif
static uint8_t cs_buf[APP_FILE_OBJ_MAX] __attribute__((aligned(4))) PLAT_POOL;
#endif
_Static_assert(APP_FILE_OBJ_MAX <= PLAT_STORE_MAX, "APP_FILE_OBJ_MAX: a store object holds PLAT_STORE_MAX bytes at most");
#else
#define CS_N 0u
#endif
#ifdef APP_FILES
#ifdef APP_FILE_COUNT
static uint32_t cp_napp(void) { return app_file_count(); }   /* (the app's own count: its app_file is costly) */
#else
static uint32_t cp_napp(void)
{
    plat_file_info_t f;
    uint32_t i = 0;
    while (i < 0xFFFFu - CS_N && app_file(i, &f) == 0)
        i++;
    return i;
}
#endif
#else
static uint32_t cp_napp(void) { return 0; }
#endif
static uint32_t cp_nfiles(void) { return CS_N + cp_napp(); }

/* file i, the store's objects first: what it is (0 = there), its bytes, a new content begun, written, made current,
 * deleted (0 = done; commit -2: the bytes gathered changed, CRC) */
static int cf_info(uint32_t i, plat_file_info_t *f)
{
#ifdef APP_FILE_OBJS
    if (i < CS_N) {
        int n = plat_store_size(cs_obj[i].obj);
        f->name = cs_obj[i].name, f->kind = cs_obj[i].kind, f->flags = cs_obj[i].flags;
        f->size = n < 0 ? 0u : (uint32_t)n, f->room = APP_FILE_OBJ_MAX;
        return 0;
    }
#endif
#ifdef APP_FILES
    return app_file(i - CS_N, f);
#else
    return -1;
#endif
}
#ifdef APP_FILE_READ_BUSY
#define CF_READ_BUSY 1                                /* app_file_read: 1 = not now (the app plays), nothing read */
#else
#define CF_READ_BUSY 0                                /* (none: any answer but 0 is a failure, the flash's) */
#endif
static int cf_read(uint32_t i, uint32_t off, uint8_t *dst, uint32_t n)
{
#ifdef APP_FILE_OBJS
    if (i < CS_N)
        return cp_obj_read(cs_obj[i].obj, off, dst, n);
#endif
#ifdef APP_FILES
    return app_file_read(i - CS_N, off, dst, n);
#else
    return -1;
#endif
}
static int cf_begin(uint32_t i, uint32_t size)
{
#ifdef APP_FILE_OBJS
    if (i < CS_N)
        return size <= APP_FILE_OBJ_MAX ? 0 : -1;
#endif
#ifdef APP_FILES
    return app_file_begin(i - CS_N, size);
#else
    return -1;
#endif
}
static int cf_write(uint32_t i, uint32_t off, const uint8_t *src, uint32_t n)
{
#ifdef APP_FILE_OBJS
    if (i < CS_N) {
        if (off > APP_FILE_OBJ_MAX || n > APP_FILE_OBJ_MAX - off)
            return -1;
        memcpy(cs_buf + off, src, n);
        return 0;
    }
#endif
#ifdef APP_FILES
    return app_file_write(i - CS_N, off, src, n);
#else
    return -1;
#endif
}
static int cf_commit(uint32_t i, uint32_t size, uint32_t crc)
{
#ifdef APP_FILE_OBJS
    if (i < CS_N) {
        if (cp_crc(0, cs_buf, size) != crc)
            return -2;                                /* (the buffer was lent meanwhile: send it again) */
        if (plat_store_save(cs_obj[i].obj, cs_buf, size))
            return -1;
        app_file_changed(cs_obj[i].obj);
        return 0;
    }
#endif
#ifdef APP_FILES
    return app_file_commit(i - CS_N, size, crc);
#else
    return -1;
#endif
}
static int cf_delete(uint32_t i)
{
#ifdef APP_FILE_OBJS
    if (i < CS_N) {
        if (plat_store_save(cs_obj[i].obj, cs_buf, 0))   /* (an empty object is none: plat_store_load) */
            return -1;
        app_file_changed(cs_obj[i].obj);
        return 0;
    }
#endif
#ifdef APP_FILES
    return app_file_delete(i - CS_N);
#else
    return -1;
#endif
}
static void cp_head(uint32_t op, uint32_t st, uint32_t i)   /* an answer's start: op, status, index */
{
    cp_begin();
    cp_u8(op);
    cp_u8(st);
    cp_u16(i);
}
static int cp_busy(const plat_file_info_t *f) { return cp_held() || (!(f->flags & PLAT_FF_PLAYING) && app_file_busy()); }
static uint32_t cp_file_op(uint32_t op, uint32_t i, const uint8_t *b, uint32_t n, const plat_file_info_t *f)
{
    switch (op) {
    case CF_READ: {                                   /* u32 offset, u16 n -> u32 offset, the bytes */
        uint32_t off, k;
        int r;
        if (n < 6u)
            return CP_BAD;
        if (!(f->flags & PLAT_FF_READ))
            return CP_DENIED;
        off = cp_rd32(b), k = cp_rd16(b + 4);
        if (off > f->size)
            return CP_RANGE;
        k = k > CP_READ_MAX ? CP_READ_MAX : k;
        k = k > f->size - off ? f->size - off : k;
        cp_u32(off);
        if (k && (r = cf_read(i, off, cp_msg + 6u + cp_n, k)) != 0)
            return r == CF_READ_BUSY ? CP_BUSY : CP_FLASH;
        cp_n += k;
        return CP_OK;
    }
    case CF_SUM: {                                    /* -> u32 size, u32 CRC-32 (read now) */
        uint32_t off, c = 0;
        if (!(f->flags & PLAT_FF_READ))
            return CP_DENIED;
        for (off = 0; off < f->size; off += CP_READ_MAX) {
            uint32_t k = f->size - off > CP_READ_MAX ? CP_READ_MAX : f->size - off;
            int r = cf_read(i, off, cp_wire, k);   /* (cp_wire: free until the answer is framed) */
            if (r)
                return r == CF_READ_BUSY ? CP_BUSY : CP_FLASH;
            c = cp_crc(c, cp_wire, k);
        }
        cp_u32(f->size);
        cp_u32(c);
        return CP_OK;
    }
    case CF_BEGIN: {                                  /* u32 size, u32 CRC-32 -> u32 next */
        uint32_t size, crc;
        if (n < 8u)
            return CP_BAD;
        size = cp_rd32(b), crc = cp_rd32(b + 4);
        if (!(f->flags & PLAT_FF_WRITE))
            return CP_DENIED;
        if (size > f->room)
            return CP_RANGE;
        if (cp_busy(f))
            return CP_BUSY;
        if (!(cw.on && cw.i == i && cw.size == size && cw.crc == crc)) {   /* (the same again: it resumes) */
            cw.on = 0;
            if (cf_begin(i, size))
                return CP_FLASH;
            cw.on = 1, cw.i = (uint16_t)i, cw.size = size, cw.crc = crc, cw.next = 0, cw.run = 0;
        }
        cp_u32(cw.next);
        return CP_OK;
    }
    case CF_DATA: {                                   /* u32 offset, the bytes -> u32 next */
        uint32_t off, k, skip;
        if (n < 4u)
            return CP_BAD;
        off = cp_rd32(b), k = n - 4u, b += 4;
        if (!cw.on || cw.i != i || off > cw.next) {
            cp_u32(cw.on && cw.i == i ? cw.next : 0u);
            return CP_ORDER;
        }
        if (k > cw.size - off) {
            cp_u32(cw.next);
            return CP_RANGE;
        }
        skip = cw.next - off;                        /* (a frame again, its answer lost: what came is not written twice) */
        if (k > skip) {
            if (cp_busy(f)) {
                cp_u32(cw.next);
                return CP_BUSY;
            }
            if (cf_write(i, cw.next, b + skip, k - skip)) {
                cw.on = 0;
                cp_u32(0);
                return CP_FLASH;
            }
            cw.run = cp_crc(cw.run, b + skip, k - skip);
            cw.next += k - skip;
        }
        cp_u32(cw.next);
        return CP_OK;
    }
    case CF_COMMIT: {                                 /* -> u32 size, u32 CRC-32 */
        uint32_t rc;
        int r;
        if (!cw.on || cw.i != i || cw.next != cw.size)
            return CP_ORDER;
        if (cp_busy(f))
            return CP_BUSY;
        cw.on = 0;
        r = cw.run != cw.crc ? -2 : cf_commit(i, cw.size, cw.crc);
        rc = r == -2 ? CP_CRC : r ? CP_FLASH : CP_OK;
        cp_u32(cw.size);
        cp_u32(cw.crc);
        return rc;
    }
    case CF_DELETE:
        if (!(f->flags & PLAT_FF_DELETE))
            return CP_DENIED;
        if (cp_busy(f))
            return CP_BUSY;
        if (cw.on && cw.i == i)
            cw.on = 0;
        return cf_delete(i) ? CP_FLASH : CP_OK;
    default:
        return CP_UNKNOWN;
    }
}
static void cp_files(const uint8_t *b, uint32_t n)   /* b: the body (op, u16 index, ...) */
{
    plat_file_info_t f = {0};
    uint32_t op = n ? b[0] : 0xFFu, i = n >= 3u ? cp_rd16(b + 1) : 0, st;
    if (n < 3u) {
        cp_head(op, CP_BAD, 0);
        cp_end(CP_FILES);
        return;
    }
    if (cf_info(i, &f)) {                             /* (no such file: list says how many there are) */
        cp_head(op, CP_NONE, i);
        if (op == CF_LIST)
            cp_u16(cp_nfiles());
        cp_end(CP_FILES);
        return;
    }
    cp_head(op, CP_OK, i);
    if (op == CF_LIST) {                              /* -> u16 count, u8 kind, u8 flags, u32 size, u32 room, name */
        cp_u16(cp_nfiles());
        cp_u8(f.kind);
        cp_u8(f.flags);
        cp_u32(f.size);
        cp_u32(f.room);
        cp_str(f.name, 31);
        cp_end(CP_FILES);
        return;
    }
    st = cp_file_op(op, i, b + 3, n - 3u, &f);
    cp_msg[7] = (uint8_t)st;
    if (st != CP_OK && op == CF_READ)
        cp_n = 4;                                     /* (a refused read: no offset, no bytes) */
    cp_end(CP_FILES);
}

#ifdef APP_FILES
/* ------------------------------------ files kept in the data area, A / B --- */
#define PF_MAGIC 0x31464D46u                          /* "FMF1" */
typedef struct {
    uint32_t magic, seq, len, crc, hcrc;
} pf_head_t;
static struct {
    uint32_t a, at, end, seq;                         /* the file (its copy A), the copy written, erased up to; its seq */
    uint8_t on;
} pf;
static const pf_head_t *pf_valid(const plat_file_t *f, uint32_t base)
{
    const pf_head_t *h = (const pf_head_t *)plat_data(base);
    if (!h || !PLAT_DATA_OK(base, f->n) || h->magic != PF_MAGIC || h->len > f->n - PLAT_FILE_HEAD ||
        h->hcrc != cp_crc(0, (const uint8_t *)h, 16u))
        return 0;
    return h;
}
static uint32_t pf_current(const plat_file_t *f, const pf_head_t **hp)   /* the current copy's base; 0 none */
{
    const pf_head_t *ha, *hb;
    if (f->n <= PLAT_FILE_HEAD || (f->a | f->b | f->n) & 0xFFFu)
        return 0;
    ha = pf_valid(f, f->a), hb = pf_valid(f, f->b);
    if (ha && (!hb || (int32_t)(ha->seq - hb->seq) > 0)) {
        *hp = ha;
        return f->a;
    }
    *hp = hb;
    return hb ? f->b : 0;
}
int plat_file_size(const plat_file_t *f)
{
    const pf_head_t *h;
    return pf_current(f, &h) ? (int)h->len : -1;
}
const uint8_t *plat_file_data(const plat_file_t *f)
{
    const pf_head_t *h;
    uint32_t base = pf_current(f, &h);
    return base ? plat_data(base + PLAT_FILE_HEAD) : 0;
}
int plat_file_read(const plat_file_t *f, uint32_t off, void *dst, uint32_t n)
{
    const pf_head_t *h;
    uint32_t base = pf_current(f, &h);
    const uint8_t *p;
    if (!base || off > h->len || n > h->len - off || !(p = plat_data(base + PLAT_FILE_HEAD)))
        return -1;
    memcpy(dst, p + off, n);
    return 0;
}
int plat_file_begin(const plat_file_t *f, uint32_t size)
{
    const pf_head_t *h;
    uint32_t cur;
    pf.on = 0;
    if (f->n <= PLAT_FILE_HEAD || size > f->n - PLAT_FILE_HEAD || (f->a | f->b | f->n) & 0xFFFu ||
        !PLAT_DATA_OK(f->a, f->n) || !PLAT_DATA_OK(f->b, f->n))
        return -1;
    cur = pf_current(f, &h);
    pf.a = f->a;
    pf.at = cur == f->a ? f->b : f->a;
    pf.seq = cur ? h->seq + 1u : 1u;
    if (plat_data_erase(pf.at))                       /* its first sector (the head's) now, the others as data comes */
        return -1;
    pf.end = pf.at + 0x1000u;
    pf.on = 1;
    return 0;
}
int plat_file_write(const plat_file_t *f, uint32_t off, const void *src, uint32_t n)
{
    uint32_t at = pf.at + PLAT_FILE_HEAD + off;
    if (!pf.on || pf.a != f->a || off > f->n - PLAT_FILE_HEAD || n > f->n - PLAT_FILE_HEAD - off)
        return -1;
    while (pf.end < at + n) {
        if (plat_data_erase(pf.end))
            return -1;
        pf.end += 0x1000u;
    }
    return n ? plat_data_write(at, src, n) : 0;
}
int plat_file_commit(const plat_file_t *f, uint32_t size, uint32_t crc)
{
    pf_head_t h;
    const uint8_t *p = plat_data(pf.at + PLAT_FILE_HEAD);
    if (!pf.on || pf.a != f->a || !p || size > f->n - PLAT_FILE_HEAD || cp_crc(0, p, size) != crc)
        return -1;                                    /* (read back from the flash: what it holds, checked) */
    pf.on = 0;
    h.magic = PF_MAGIC, h.seq = pf.seq, h.len = size, h.crc = crc;
    h.hcrc = cp_crc(0, (const uint8_t *)&h, 16u);
    return plat_data_write(pf.at, &h, sizeof h) || !pf_valid(f, pf.at) ? -1 : 0;
}
int plat_file_delete(const plat_file_t *f)
{
    if (pf.on && pf.a == f->a)
        pf.on = 0;
    if (pf_valid(f, f->a) && plat_data_erase(f->a))
        return -1;
    if (pf_valid(f, f->b) && plat_data_erase(f->b))
        return -1;
    return 0;
}
#endif
#else
static uint32_t cp_nfiles(void) { return 0; }
#endif

#ifdef APP_PARAMS
/* ----------------------------------------------------------- parameters --- */
#ifndef APP_PARAM_MAX
#define APP_PARAM_MAX 64                              /* the most an app has (watching keeps a value each) */
#endif
#define CQ_EVERY_MS 50u                               /* watched: the values looked at 20 times a second */
#define CQ_LAPSE_MS 10000u                            /* watching ends without a request this long */
#define CQ_PER_FRAME 16u                              /* changes a frame */
#define CQ_SLICE 32u                                  /* watched: values looked at a pass of the main loop (a look at
                                                         them all takes a few passes: the inputs never wait on it) */
#define CQ_LABEL_BYTES 200u                           /* a labels answer's names at most */
enum { CQ_INFO, CQ_LABELS, CQ_GROUP, CQ_GET, CQ_SET, CQ_WATCH, CQ_CHANGED };
static struct {
    uint8_t on;
    uint32_t link, heard, t;                          /* the USB connection watched on; the last request; the last look */
    uint32_t at;                                      /* the look under way: the next index (0: none) */
} cq;
static int32_t cq_val[APP_PARAM_MAX] PLAT_POOL;      /* watched: each value as the computer has it */
#ifdef APP_PARAM_COUNT
static uint32_t cp_nparams(void) { return app_param_count(); }   /* (the app's own count: its app_param is costly) */
#define CQ_ASK_FIRST 0                                /* (watched: a value read first, described only if it changed) */
#else
#define CQ_ASK_FIRST 1                                /* (watched: each described first, its end found so) */
static uint32_t cp_nparams(void)
{
    plat_param_t p;
    uint32_t i = 0;
    while (i < 0xFFFFu && app_param(i, &p) == 0)
        i++;
    return i;
}
#endif
#ifdef APP_PARAM_EPOCH
/* the app's table changed its meaning past its first APP_PARAM_EPOCH parameters (a new epoch): from there on, the
 * values are taken as the computer has them (it asks info again), so none of the old table's goes out as the new one's */
static uint32_t cq_epoch;
static void cq_epoch_check(void)
{
    uint32_t e = app_param_epoch(), i, k;
    if (e == cq_epoch)
        return;
    cq_epoch = e;
    for (i = APP_PARAM_EPOCH, k = cp_nparams(); i < k && i < APP_PARAM_MAX; i++)
        cq_val[i] = app_param_get(i);
}
#else
static void cq_epoch_check(void) {}
#endif
#ifdef APP_PARAM_FIND
static int cq_find(uint32_t id, plat_param_t *p)      /* the index of id (p: its description, if asked); -1 none */
{
    int i = app_param_find(id);
    if (i < 0 || !p)
        return i < 0 ? -1 : i;
    return app_param((uint32_t)i, p) == 0 && p->id == id ? i : -1;
}
#else
static int cq_find(uint32_t id, plat_param_t *p)      /* the index of id (p: its description, if asked); -1 none */
{
    plat_param_t q;
    uint32_t i;
    if (!p)
        p = &q;
    for (i = 0; i < 0xFFFFu && app_param(i, p) == 0; i++)
        if (p->id == id)
            return (int)i;
    return -1;
}
#endif
static void cq_head(uint32_t op, uint32_t st)
{
    cp_begin();
    cp_u8(op);
    cp_u8(st);
}
static void cq_info(const uint8_t *b, uint32_t n)    /* u16 index -> the parameter's description */
{
    plat_param_t p;
    uint32_t i = n >= 2u ? cp_rd16(b) : 0;
    int there = n >= 2u && app_param(i, &p) == 0;
    cq_head(CQ_INFO, n < 2u ? CP_BAD : there ? CP_OK : CP_NONE);
    cp_u16(i);
    cp_u16(cp_nparams());
    if (!there)
        return;
    cp_u16(p.id);
    cp_u8(p.type);
    cp_u8(p.group);
    cp_u8(p.flags);
    cp_u32((uint32_t)p.min);
    cp_u32((uint32_t)p.max);
    cp_u32((uint32_t)p.def);
    cp_u16(p.type == PLAT_PT_ENUM && p.labels && p.max >= p.min ? (uint32_t)(p.max - p.min + 1) : 0u);
    cp_str(p.name, 31);
    cp_str(p.unit, 15);
}
static void cq_labels(const uint8_t *b, uint32_t n)  /* u16 index, u16 from -> as many labels as fit */
{
    plat_param_t p;
    uint32_t i, from, k = 0, at, total;
    if (n < 4u) {
        cq_head(CQ_LABELS, CP_BAD);
        return;
    }
    i = cp_rd16(b), from = cp_rd16(b + 2);
    if (app_param(i, &p) || p.type != PLAT_PT_ENUM || !p.labels || p.max < p.min) {
        cq_head(CQ_LABELS, CP_NONE);
        cp_u16(i), cp_u16(from), cp_u8(0);
        return;
    }
    total = (uint32_t)(p.max - p.min + 1);
    cq_head(CQ_LABELS, from < total ? CP_OK : CP_RANGE);
    cp_u16(i), cp_u16(from), cp_u8(0);
    at = cp_n - 1u;                                   /* (the count, filled in at the end) */
    while (from + k < total && k < 255u) {
        const char *s = p.labels[from + k];
        uint32_t len = 0;
        while (s && s[len] && len < 31u)
            len++;
        if (cp_n + len + 1u > at + 1u + CQ_LABEL_BYTES)
            break;
        cp_str(s, 31);
        k++;
    }
    cp_msg[6u + at] = (uint8_t)k;
}
static void cq_group(const uint8_t *b, uint32_t n)   /* u8 group -> u8 group, u8 count, its name */
{
    uint32_t g = n ? b[0] : 0, k = 0;
    const char *s;
    while (k < 255u && app_param_group(k))
        k++;
    s = n && g < k ? app_param_group(g) : 0;
    cq_head(CQ_GROUP, !n ? CP_BAD : s ? CP_OK : CP_NONE);
    cp_u8(g);
    cp_u8(k);
    if (s)
        cp_str(s, 31);
}
static void cq_get(const uint8_t *b, uint32_t n)     /* n x u16 id -> n x (u16 id, i32 value) */
{
    uint32_t k, got = 0, st = CP_OK;
    cq_head(CQ_GET, CP_OK);
    cp_u8(0);
    for (k = 0; k + 2u <= n && k < 64u; k += 2u) {
        int i = cq_find(cp_rd16(b + k), 0);
        if (i < 0) {
            st = CP_NONE;
            continue;
        }
        cp_u16(cp_rd16(b + k));
        cp_u32((uint32_t)app_param_get((uint32_t)i));
        got++;
    }
    cp_msg[7] = (uint8_t)st;
    cp_msg[8] = (uint8_t)got;
}
static void cq_set(const uint8_t *b, uint32_t n)     /* u16 id, i32 value -> u16 id, i32 the value now */
{
    plat_param_t p;
    int i;
    int32_t v;
    if (n < 6u) {
        cq_head(CQ_SET, CP_BAD);
        return;
    }
    i = cq_find(cp_rd16(b), &p);
    if (i < 0 || p.flags & PLAT_PA_READONLY) {
        cq_head(CQ_SET, i < 0 ? CP_NONE : CP_DENIED);
        cp_u16(cp_rd16(b));
        cp_u32(i < 0 ? 0u : (uint32_t)app_param_get((uint32_t)i));
        return;
    }
    v = (int32_t)cp_rd32(b + 2);
    v = app_param_set((uint32_t)i, v < p.min ? p.min : v > p.max ? p.max : v);
    if (i < APP_PARAM_MAX)
        cq_val[i] = v;                                /* (the computer's own: not sent back) */
    cq_epoch_check();                                 /* (a set that changed the table: its own, nothing sent) */
    cq_head(CQ_SET, CP_OK);
    cp_u16(p.id);
    cp_u32((uint32_t)v);
}
static void cq_watch(const uint8_t *b, uint32_t n)   /* u8 1 on / 0 off -> u8 on */
{
    uint32_t i, k;
    if (n && b[0]) {
        if (!cq.on) {                                 /* (on again: the values the computer has are kept) */
            for (i = 0, k = cp_nparams(); i < k && i < APP_PARAM_MAX; i++)
                cq_val[i] = app_param_get(i);
#ifdef APP_PARAM_EPOCH
            cq_epoch = app_param_epoch();
#endif
            cq.t = plat_ms();
            cq.at = 0;
        }
        cq.on = 1;
        cq.link = cp_link();
    } else {
        cq.on = 0;
    }
    cq_head(CQ_WATCH, n ? CP_OK : CP_BAD);
    cp_u8(cq.on);
}
static void cp_params(const uint8_t *b, uint32_t n)
{
    switch (n ? b[0] : 0xFFu) {
    case CQ_INFO:
        cq_info(b + 1, n - 1u);
        break;
    case CQ_LABELS:
        cq_labels(b + 1, n - 1u);
        break;
    case CQ_GROUP:
        cq_group(b + 1, n - 1u);
        break;
    case CQ_GET:
        cq_get(b + 1, n - 1u);
        break;
    case CQ_SET:
        cq_set(b + 1, n - 1u);
        break;
    case CQ_WATCH:
        cq_watch(b + 1, n - 1u);
        break;
    default:
        cq_head(n ? b[0] : 0u, n ? CP_UNKNOWN : CP_BAD);
        break;
    }
    cp_end(CP_PARAMS);
}
/* the main loop: watched, the values that changed to the computer (never waiting: the ring has room, or later) */
static void comp_step(void)
{
    static uint16_t ch[CQ_PER_FRAME];
    plat_param_t p;
    uint32_t i, k = 0, n, end, now = plat_ms();
    if (!cq.on)
        return;
    if (cp_link() != cq.link || now - cq.heard > CQ_LAPSE_MS) {
        cq.on = 0;                                    /* (a new connection, or nobody asked for a while) */
        return;
    }
    cq_epoch_check();                                 /* (every pass: a new table is seen before any look) */
    if (!cq.at) {
        if (now - cq.t < CQ_EVERY_MS)
            return;
        cq.t = now;                                   /* a look begins: CQ_SLICE values a pass, till the last */
    }
#ifdef APP_PARAM_COUNT
    n = cp_nparams();                                 /* (the app's count: only what changed is described) */
    if (n > APP_PARAM_MAX)
        n = APP_PARAM_MAX;
#else
    n = APP_PARAM_MAX;                                /* (its end found as the look goes: each described first) */
#endif
    end = cq.at + CQ_SLICE < n ? cq.at + CQ_SLICE : n;
    cq_head(CQ_CHANGED, CP_OK);
    cp_u8(0);
    for (i = cq.at; i < end && k < CQ_PER_FRAME; i++) {
        int32_t v;
        if (CQ_ASK_FIRST && app_param(i, &p) != 0) {
            i = n;                                    /* (past the app's last: the look ends) */
            break;
        }
        v = app_param_get(i);
        if (v == cq_val[i])
            continue;
        if (!CQ_ASK_FIRST && app_param(i, &p) != 0) { /* (only what changed is described: its id) */
            i = n;
            break;
        }
        ch[k++] = (uint16_t)i;
        cp_u16(p.id);
        cp_u32((uint32_t)v);
    }
    if (k) {
        cp_msg[8] = (uint8_t)k;
        if (!cp_room(2u + ((7u + cp_n) * 8u + 6u) / 7u))
            return;                                   /* (no room now: the same changes next time) */
    }
    cq.at = i < n ? i : 0;                            /* (16 changes: the rest of the slice next pass) */
    if (!k)
        return;
    for (i = 0; i < k; i++)                           /* (as sent: the values read just now) */
        cq_val[ch[i]] = (int32_t)cp_rd32(cp_msg + 6u + 3u + i * 6u + 2u);
    cp_end(CP_PARAMS);
}
#else
static uint32_t cp_nparams(void) { return 0; }
static void comp_step(void) {}
#endif

/* a frame in the update's framing (d: decoded, n its length; ota.c checked the header and the sum): 1 = ours */
static int comp_cmd(const uint8_t *d, uint32_t n)
{
    if (n < 7u)
        return 0;
    if (d[2] < CP_FIRST || d[2] > CP_LAST)
        return 0;                                     /* (not the companion's: the platform's, the app's) */
#ifdef APP_PARAMS
    cq.heard = plat_ms();                             /* (any request keeps a watch on) */
#endif
    switch (d[2]) {
    case CP_HELLO:
        cp_hello();
        return 1;
#if CP_FILES_ON
    case CP_FILES:
        cp_files(d + 6, n - 7u);
        return 1;
#endif
#ifdef APP_PARAMS
    case CP_PARAMS:
        cp_params(d + 6, n - 7u);
        return 1;
#endif
    default:
        return 1;                                     /* (the companion's range: not answered, never the app's) */
    }
}

#ifdef PLAT_HOST
/* the host simulator and the browser: a raw frame (F0 .. F7) as the device's ota_take decodes and checks it; 1 = ours */
static int comp_sysex(const uint8_t *raw, uint32_t n)
{
    static uint8_t dec[640];
    uint32_t acc = 0, nb = 0, d = 0, i, s = 0;
    if (n < 3u || raw[0] != 0xF0u || raw[n - 1u] != 0xF7u)
        return 0;
    for (i = 1; i + 1u < n; i++) {
        if (raw[i] & 0x80u)
            return 0;
        acc |= (uint32_t)raw[i] << nb;
        nb += 7u;
        if (nb >= 8u) {
            if (d >= sizeof dec)
                return 0;
            dec[d++] = (uint8_t)acc;
            acc >>= 8;
            nb -= 8u;
        }
    }
    if (d < 7u || dec[0] != 0 || dec[1] != 0x59u || (cp_rd16(dec + 3) | (uint32_t)dec[5] << 16) + 7u != d)
        return 0;
    for (i = 6; i + 1u < d; i++)
        s += dec[i];
    if ((uint8_t)~s != dec[d - 1u])
        return 0;
    return comp_cmd(dec, d);
}
#endif

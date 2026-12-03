/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* Host test of the resource region, the device's side (device/res.c), over a simulated NOR flash (erase -> 0xFF, a
 * program only clears bits), the host's payload served by rs_fetch:
 *   the build's file (FM1B_RES_LEN, FM1B_RES_CRC): written whole, the commit record last, plat_res its bytes; again:
 *     answered at once (nothing erased); another file (another length or CRC): refused with RES_E_BUILD, nothing
 *     erased or written; a payload changed in the flash or a record of another file: plat_res 0 after the next start
 *   with RES_TEST_ACCEPT, an app whose region is per-install data (app.h APP_RES_ACCEPT): the payload the app names
 *     (any length within the region, any CRC) is taken in place of the build's file, which is refused now; plat_res
 *     the region's own length; the app naming another one (a new set installed): plat_res 0 after the next start, and
 *     that one written over it; a length of 0 or past the region refused even when the app says yes
 *   res_test */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define PLAT_HOST 1
#include "../include/plat.h"

#define ST_SECTOR 4096u
#define APP_RES_BASE 0x97000u
#define APP_RES_SECTORS 20u
#define FM1B_RES_BASE APP_RES_BASE
#define FM1B_RES_LEN 50000u              /* the build's file: build() below */
#define FM1B_RES_CRC build_crc
#define RS_OK_ADDR 0xC0000000u
#define RS_FAIL_ADDR 0xCF000000u
enum { RS_E_SIZE = 1, RS_E_FETCH, RS_E_HEAD, RS_E_OBJ, RS_E_CRC, RS_E_TOTAL, RS_E_ERASE, RS_E_PROG, RS_E_VERIFY,
       RS_E_PLAYING, RS_E_NO, RS_E_COMMIT };
static uint32_t build_crc;               /* (the build's: a constant on the FM-1, the file's CRC here) */

static uint8_t nor[0x100000];
static int erases, progs, fails;
static uint32_t crc32z(const void *p, uint32_t n)
{
    const uint8_t *b = p;
    uint32_t c = 0xFFFFFFFFu;
    while (n--) {
        c ^= *b++;
        for (int k = 0; k < 8; k++)
            c = (c >> 1) ^ (c & 1u ? 0xEDB88320u : 0u);
    }
    return ~c;
}
static uint32_t st_crc32(const void *p, uint32_t n) { return crc32z(p, n); }
static int in_region(uint32_t off, uint32_t n)
{
    return off >= APP_RES_BASE && off + n <= APP_RES_BASE + APP_RES_SECTORS * ST_SECTOR;
}
static int st_read(uint32_t off, void *dst, uint32_t n)
{
    if (off > sizeof nor || n > sizeof nor - off)
        return -1;
    memcpy(dst, nor + off, n);
    return 0;
}
static int st_erase(uint32_t off)
{
    if (!in_region(off, ST_SECTOR) || (off & 0xFFFu)) {
        printf("FAIL erase outside the region: %#x\n", off);
        exit(1);
    }
    erases++;
    memset(nor + off, 0xFF, ST_SECTOR);
    return 0;
}
static int st_prog(uint32_t off, const void *src, uint32_t n)
{
    const uint8_t *s = src;
    if (!in_region(off, n) || ((off & 255u) + n > 256u)) {
        printf("FAIL program outside the region or across a page: %#x+%u\n", off, n);
        exit(1);
    }
    progs++;
    for (uint32_t i = 0; i < n; i++)
        nor[off + i] &= s[i];
    return 0;
}
const uint8_t *plat_data(uint32_t addr) { return addr >= PLAT_DATA_LO && addr < PLAT_DATA_HI ? nor + addr : 0; }

/* the host's side: the payload served, the result noted (backup.c's hooks) */
static uint8_t bu_buf[512];
static const uint8_t *host;
static uint32_t host_n, note;
static int rs_fetch(uint32_t addr, uint8_t *dst, uint32_t n)
{
    if (addr + n > host_n)
        return -1;
    memcpy(dst, host + addr, n);
    return 0;
}
static int rs_note(uint32_t addr) { note = addr; return 0; }
static int rs_playing(void) { return 0; }
static void rs_begin(void) {}
static void rs_screen(const char *a, const char *b) { (void)a; (void)b; }
static void rs_show(uint32_t pct) { (void)pct; }

#ifdef RES_TEST_ACCEPT                   /* the app's payload: the one its own data names (JV: its set's part 1) */
static uint32_t want_len, want_crc;
static int app_res_accept(uint32_t len, uint32_t crc) { return len == want_len && crc == want_crc; }
#define APP_RES_ACCEPT(len, crc) app_res_accept((len), (crc))
#endif
#include "../device/res.c"

static void check(const char *what, int ok)
{
    printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        fails++;
}

static uint8_t file_a[FM1B_RES_LEN], file_b[60001], file_c[1000];
static void fill(uint8_t *p, uint32_t n, uint32_t seed)
{
    for (uint32_t i = 0; i < n; i++) {
        seed = seed * 1103515245u + 12345u;
        p[i] = (uint8_t)(seed >> 16);
    }
}

/* the host's RES_REQ for the payload p of n bytes: the code noted (0 = written or there) */
static int req(const uint8_t *p, uint32_t n)
{
    int begun;
    host = p, host_n = n, note = 0;
    int rc = res_rx(n, crc32z(p, n), &begun);
    if ((rc ? RS_FAIL_ADDR | (uint32_t)rc : RS_OK_ADDR) != note) {
        printf("FAIL the host was told %#x for %d\n", note, rc);
        exit(1);
    }
    return rc;
}
/* the region holds p whole, plat_res it */
static int holds(const uint8_t *p, uint32_t n)
{
    uint32_t len = 1;
    const uint8_t *r = plat_res(&len);
    return r && len == n && !memcmp(r, p, n);
}
static int none(void)
{
    uint32_t len = 1;
    return !plat_res(&len) && !len;
}

int main(void)
{
    static uint8_t before[APP_RES_SECTORS * ST_SECTOR];
    int rc, e;
    fill(file_a, sizeof file_a, 1);
    fill(file_b, sizeof file_b, 2);
    fill(file_c, sizeof file_c, 3);
    build_crc = crc32z(file_a, sizeof file_a);
    memset(nor, 0xFF, sizeof nor);
    res_check();
    check("an empty region: plat_res 0", none());
#ifndef RES_TEST_ACCEPT
    printf("res.c: the build's file\n");
    rc = req(file_a, sizeof file_a);
    check("the build's file written, plat_res its bytes", !rc && holds(file_a, sizeof file_a));
    res_check();
    check("... after a start too", holds(file_a, sizeof file_a));
    e = erases;
    check("again: there already, nothing erased", !req(file_a, sizeof file_a) && erases == e);
    memcpy(before, nor + APP_RES_BASE, sizeof before);
    e = erases;
    int p0 = progs;
    rc = req(file_b, sizeof file_b);
    check("another file: RES_E_BUILD, nothing erased or written", rc == RES_E_BUILD && erases == e && progs == p0 &&
          !memcmp(before, nor + APP_RES_BASE, sizeof before) && holds(file_a, sizeof file_a));
    rc = req(file_a, sizeof file_a - 1);
    check("the build's file one byte short: RES_E_BUILD", rc == RES_E_BUILD);
    nor[APP_RES_BASE + RES_HEAD + 777] ^= 0x10;
    res_check();
    check("a byte of the payload changed in the flash: plat_res 0", none());
    nor[APP_RES_BASE + RES_HEAD + 777] ^= 0x10;
    res_check();
    check("put back: the build's again", holds(file_a, sizeof file_a));
#else
    printf("res.c with APP_RES_ACCEPT: the app's payload\n");
    want_len = sizeof file_b, want_crc = crc32z(file_b, sizeof file_b);
    e = erases;
    rc = req(file_a, sizeof file_a);
    check("the build's file, not the app's payload: RES_E_BUILD, nothing erased", rc == RES_E_BUILD && erases == e);
    rc = req(file_b, sizeof file_b);
    check("the app's payload (another length and CRC than the build's) written, plat_res its bytes",
          !rc && holds(file_b, sizeof file_b));
    res_check();
    check("... after a start too", holds(file_b, sizeof file_b));
    e = erases;
    check("again: there already, nothing erased", !req(file_b, sizeof file_b) && erases == e);
    want_len = sizeof file_c, want_crc = crc32z(file_c, sizeof file_c);   /* another set installed */
    res_check();
    check("the app names another payload: plat_res 0 after the start", none());
    memcpy(before, nor + APP_RES_BASE, sizeof before);
    rc = req(file_b, sizeof file_b);
    check("the old payload: RES_E_BUILD, the region as it was",
          rc == RES_E_BUILD && !memcmp(before, nor + APP_RES_BASE, sizeof before));
    rc = req(file_c, sizeof file_c);
    check("the new, shorter payload written over it, plat_res its bytes", !rc && holds(file_c, sizeof file_c));
    res_check();
    check("... after a start too", holds(file_c, sizeof file_c));
    want_len = 0, want_crc = crc32z(file_c, 0);
    check("a length of 0: refused though the app says yes", req(file_c, 0) == RES_E_BUILD);
    {
        static uint8_t big[APP_RES_SECTORS * ST_SECTOR - RES_HEAD + 1];
        fill(big, sizeof big, 4);
        want_len = sizeof big, want_crc = crc32z(big, sizeof big);
        e = erases;
        check("past the region by a byte: refused though the app says yes, nothing erased",
              req(big, sizeof big) == RES_E_BUILD && erases == e);
        want_len = sizeof big - 1, want_crc = crc32z(big, sizeof big - 1);
        check("the whole region: written", !req(big, sizeof big - 1) && holds(big, sizeof big - 1));
    }
#endif
    printf(fails ? "res_test: %d failed\n" : "res_test: all passed\n", fails);
    return fails ? 1 : 0;
}

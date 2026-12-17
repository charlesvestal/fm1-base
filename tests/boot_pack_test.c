/* SPDX-License-Identifier: MPL-2.0 */
/* The boot's LZMA and UPKR load images (tools/boot_pack.py, after Melodee's boot_lzma_test.c): every record
 * of a packed file unpacks to exactly its raw bytes; a truncated stream, a flipped byte, a wrong size or a trailing byte
 * is refused. The records come from tests/boot_pack_test.sh (boot_pack.pack_images over real section images).
 *   boot_pack_test PACKED RAW1 [RAW2 ...] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if FM1B_BOOT_UPKR
#include "../device/boot_upkr.h"
#define MAGIC BOOT_UPKR_MAGIC
static uint8_t probs[BOOT_UPKR_PROBS];
#else
#include "../device/boot_lzma.h"
#define MAGIC BOOT_LZMA_MAGIC
static uint16_t probs[BOOT_LZMA_PROBS];
#endif

static int decode(uint8_t *out, uint32_t size, const uint8_t *in, uint32_t n, uint32_t crc)
{
#if FM1B_BOOT_UPKR
    return boot_upkr(out, size, in, n, probs, crc);
#else
    return !crc && boot_lzma(out, size, in, n, probs);
#endif
}

static int bad;
static void check(const char *what, int ok)
{
    printf("%-60s %s\n", what, ok ? "ok" : "FAIL");
    bad += !ok;
}
static uint8_t *slurp(const char *path, long *n)
{
    FILE *f = fopen(path, "rb");
    uint8_t *b;
    if (!f)
        return 0;
    fseek(f, 0, SEEK_END);
    *n = ftell(f);
    fseek(f, 0, SEEK_SET);
    b = malloc((size_t)*n + 1);
    if (fread(b, 1, (size_t)*n, f) != (size_t)*n)
        *n = -1;
    fclose(f);
    return b;
}
static uint32_t u32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

int main(int argc, char **argv)
{
    long np, at = 0;
    uint8_t *packed = argc > 2 ? slurp(argv[1], &np) : 0;
    if (!packed || np < 16) {
        fprintf(stderr, "usage: boot_pack_test PACKED RAW1 [RAW2 ...]\n");
        return 2;
    }
    for (int i = 2; i < argc; i++) {
        long nr;
        uint8_t *raw = slurp(argv[i], &nr), *out;
        if (at > np - 16)
            return 2;
        uint32_t crc = u32(packed + at + 12);
        uint32_t magic = u32(packed + at), n = u32(packed + at + 4), size = u32(packed + at + 8);
        if (!raw || nr < 0 || size != (uint32_t)nr || n > np - at - 16)
            return 2;
        const uint8_t *s = packed + at + 16;
        char what[160];
        snprintf(what, sizeof what, "%s: %ld B from %u packed", argv[i], nr, n);
        out = malloc((size_t)size + 2);
        check(what, magic == MAGIC &&
                    decode(out, size, s, n, crc) && !memcmp(out, raw, (size_t)size));
#if FM1B_BOOT_UPKR
        check("  a wrong checksum is refused", !decode(out, size, s, n, crc ^ 1u));
        check("  an oversized output is refused", !decode(out, size + 1u, s, n, crc));
#endif
        if (n > 8) {
            check("  a truncated stream is refused", !decode(out, size, s, n - 1, crc));
            uint8_t *flip = malloc(n);
            memcpy(flip, s, n);
            flip[n / 2] ^= 0x5A;
            check("  a flipped byte is refused (or unpacks to other bytes)",
                  !decode(out, size, flip, n, crc) || memcmp(out, raw, (size_t)size));
            free(flip);
            check("  a wrong size is refused", size < 1 || !decode(out, size - 1, s, n, crc));
            uint8_t *more = malloc(n + 1);
            memcpy(more, s, n);
            more[n] = 0;
            check("  a trailing byte is refused", !decode(out, size, more, n + 1, crc));
            free(more);
        }
        at += 16 + n + (-(long)n & 3);
        free(out);
        free(raw);
    }
    check("every record read, nothing after them", at == np);
    printf(bad ? "BOOT PACK TESTS FAILED\n" : "boot pack tests passed\n");
    free(packed);
    return bad != 0;
}

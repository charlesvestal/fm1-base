/* SPDX-License-Identifier: MPL-2.0 */
/* UPKR -9 -p 2, the byte stream with two literal contexts (even and odd positions).
 * After Dennis Ranke's public-domain upkr/c_unpacker. Like jvitkauskas/m-bootloader,
 * check the decoded bytes with CRC16. No call filter here. Boot runs from XIP before
 * .ram_text or .data is ready, so use only the stack and the caller's scratch. */
#ifndef FM1B_BOOT_UPKR_H
#define FM1B_BOOT_UPKR_H
#include <stdint.h>

#define BOOT_UPKR_MAGIC 0x32504B55u   /* UKP2 */
#define BOOT_UPKR_PROBS 641u          /* 2 x 256 literal/match, new offset, 64 offset, 64 length */

typedef struct {
    const uint8_t *at, *end;
    uint32_t state, bad;
} boot_upkr_t;

static __attribute__((noinline)) uint32_t upkr_bit(boot_upkr_t *r, volatile uint8_t *prob)
{
    uint32_t v = r->state;
    while (v < 4096u) {
        if (r->at == r->end) {
            r->bad = 1;
            return 0;
        }
        v = (v << 8) | *r->at++;
    }
    uint32_t p = *prob, lo = v & 255u, hi = v >> 8;
    if (lo < p) {
        r->state = p * hi + lo;
        *prob = (uint8_t)(p + ((256u - p + 8u) >> 4));
        return 1;
    }
    r->state = (256u - p) * hi + lo - p;
    *prob = (uint8_t)(p - ((p + 8u) >> 4));
    return 0;
}

/* Interleaved gamma code, least significant bit first. Reject an overflowing
 * number before shifting or advancing beyond the 64 probability contexts. */
static __attribute__((noinline)) uint32_t upkr_number(boot_upkr_t *r, volatile uint8_t *p)
{
    uint32_t value = 0, bit = 1;
    while (upkr_bit(r, p)) {
        if (bit == 0x80000000u)
            return 0;
        if (upkr_bit(r, p + 1))
            value |= bit;
        bit <<= 1;
        p += 2;
    }
    return value | bit;
}

static __attribute__((noinline)) int boot_upkr(uint8_t *out, uint32_t size, const uint8_t *in, uint32_t n,
                                               uint8_t *probs, uint32_t expected_crc)
{
    /* Volatile keeps the compiler from inserting memset or memcpy calls at boot. */
    volatile uint8_t *p = probs, *dst = out;
    boot_upkr_t r = {in, in + n, 0, 0};
    uint32_t pos = 0, offset = 0, after_match = 0;
    for (uint32_t i = 0; i < BOOT_UPKR_PROBS; i++)
        p[i] = 128;
    for (;;) {
        volatile uint8_t *base = p + ((pos & 1u) << 8);
        if (upkr_bit(&r, base)) {
            if (after_match || upkr_bit(&r, p + 512)) {
                offset = upkr_number(&r, p + 513) - 1u;
                if (!offset)                      /* end marker */
                    break;
            }
            uint32_t len = upkr_number(&r, p + 577);
            if (!offset || offset > pos || !len || len > size - pos || r.bad)
                return 0;
            while (len--) {                       /* matches can overlap */
                dst[pos] = dst[pos - offset];
                pos++;
            }
            after_match = 1;
        } else {
            if (pos >= size || r.bad)
                return 0;
            uint32_t c = 1;
            while (c < 256)
                c = (c << 1) | upkr_bit(&r, base + c);
            dst[pos++] = (uint8_t)c;
            after_match = 0;
        }
    }
    if (pos != size || r.at != r.end || r.state != 4096u || r.bad)
        return 0;

    uint16_t crc = 0;                             /* binascii.crc_hqx(raw, 0) */
    for (uint32_t i = 0; i < size; i++) {
        crc ^= (uint16_t)dst[i] << 8;
        for (unsigned k = 0; k < 8; k++)
            crc = (uint16_t)((crc << 1) ^ ((crc & 0x8000u) ? 0x1021u : 0));
    }
    return crc == expected_crc;
}
#endif

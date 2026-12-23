/* SPDX-License-Identifier: MPL-2.0 */
/* The packed card format's codec (cstream.h CS_DD4, files "CSP1"): 4-bit DPCM whose prediction carries on from block
 * to block within a unit, so a block's first samples are predicted as well as its others (the format before, libsac's
 * DDPCM, began every block of 32 afresh: its step had to cover the jump at the start, a buzz at the block rate and
 * hiss in quiet tails, 2026-12-10).
 *
 * A unit is CS_UK blocks of 32 samples of one channel: 3 samples whole (int16, little-endian), then a byte a block
 * (bits 0..5 its step k, bits 6..7 its predictor), then the codes (4 bits, two's complement, high nibble first): the
 * first block's 29 (its samples 3..31), the others' 32 each. CS_UB bytes. A sector holds 7 mono units of 4 blocks
 * (896 frames, 511 bytes) or 2 stereo pairs of units of 7 blocks, L then R (448 frames, 496 bytes): the frames a
 * sector as before.
 *
 * A sample is the prediction plus (code * cdd_step[k]) >> 8, clamped to 16 bits; the prediction from the last three
 * (s1 the latest): 0 s1, 1 2 s1 - s2, 2 3 (s1 - s2) + s3, each clamped. The encoder (dd4enc.c, tools/pack_csp.c,
 * app/web/card_samples/csp.js) must give the same bytes everywhere: integers only. */
#ifndef CDD_H
#define CDD_H
#include <stdint.h>

#define CS_UK(ch) ((ch) == 1 ? 4u : 7u)               /* blocks a unit */
#define CS_UF(ch) (32u * CS_UK(ch))                   /* frames a unit */
#define CS_UB(ch) (5u + 17u * CS_UK(ch))              /* bytes a unit (one channel's) */

/* step k: 2^(k/4) in Q8 (k 0: 1, exact; k 63: 2^15.75) */
static inline int32_t cdd_step(int k) { static const int16_t m[4] = {256, 304, 362, 431}; return (int32_t)m[k & 3] << (k >> 2); }
static inline int cdd_c16(int v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : v; }
static inline int cdd_pred(int pr, int s1, int s2, int s3)
{
    return cdd_c16(pr == 0 ? s1 : pr == 1 ? 2 * s1 - s2 : 3 * (s1 - s2) + s3);
}
/* codes nibble n .. nibble e - 1 of c (0 the first byte's high one) of step st as samples from o on, the predictor's
 * formula P (cdd_pred's, picked once a run); a byte read once for its two codes */
#define CDD_RUN(P)                                                                                                     \
    do {                                                                                                               \
        if (n & 1u) {                                                                                                  \
            const int y = cdd_c16(cdd_c16(P) + (((int)(int8_t)(uint8_t)(c[n >> 1] << 4) >> 4) * st >> 8));             \
            s3 = s2, s2 = s1, s1 = y;                                                                                  \
            *o = (int16_t)y;                                                                                           \
            o += stride;                                                                                               \
            n++;                                                                                                       \
        }                                                                                                              \
        for (c += n >> 1; n + 1u < e; n += 2u) {                                                                       \
            const int v = (int8_t)*c++;                                                                                \
            int y = cdd_c16(cdd_c16(P) + ((v >> 4) * st >> 8));                                                        \
            s3 = s2, s2 = s1, s1 = y;                                                                                  \
            *o = (int16_t)y;                                                                                           \
            y = cdd_c16(cdd_c16(P) + (((int)((uint32_t)v << 28) >> 28) * st >> 8));                                    \
            s3 = s2, s2 = s1, s1 = y;                                                                                  \
            o[stride] = (int16_t)y;                                                                                    \
            o += 2 * stride;                                                                                           \
        }                                                                                                              \
        if (n < e) {                                                                                                   \
            const int y = cdd_c16(cdd_c16(P) + (((int)(int8_t)*c >> 4) * st >> 8));                                    \
            s3 = s2, s2 = s1, s1 = y;                                                                                  \
            *o = (int16_t)y;                                                                                           \
        }                                                                                                              \
    } while (0)
/* block b of unit u (uk blocks) into o[0], o[stride] .. o[31 * stride]; h the last three samples before it (h[0] the
 * latest: s1, s2, s3), updated to the block's last three. Block 0 takes its first three from the unit (h not read) */
static inline void cdd_block(const uint8_t *u, uint32_t uk, uint32_t b, int *h, int16_t *o, int stride)
{
    const uint8_t hd = u[6u + b];
    const int32_t st = cdd_step(hd & 63);
    const uint8_t *c = u + 6u + uk;               /* (the unit's codes: nibble 0 the first byte's high one) */
    uint32_t n = 0, e = 29u;
    int s1 = h[0], s2 = h[1], s3 = h[2];
    if (b == 0) {
        s3 = (int16_t)(u[0] | u[1] << 8);
        s2 = (int16_t)(u[2] | u[3] << 8);
        s1 = (int16_t)(u[4] | u[5] << 8);
        o[0] = (int16_t)s3;
        o[stride] = (int16_t)s2;
        o[2 * stride] = (int16_t)s1;
        o += 3 * stride;
    } else {
        n = 32u * b - 3u;                         /* (29 codes before block 1: its first is nibble 29, a low one) */
        e = n + 32u;
    }
    switch (hd >> 6) {
    case 0: CDD_RUN(s1); break;
    case 1: CDD_RUN(2 * s1 - s2); break;
    default: CDD_RUN(3 * (s1 - s2) + s3); break;
    }
    h[0] = s1;
    h[1] = s2;
    h[2] = s3;
}

/* the unit and block of frame j (a multiple of 32) of a sector of ch channels, for channel c: the unit's offset in the
 * sector, its block */
static inline uint32_t cdd_unit_off(uint32_t j, int ch, int c)
{
    return (j / CS_UF(ch) * (uint32_t)ch + (uint32_t)c) * CS_UB(ch);
}
#define cdd_unit_blk(j, ch) ((j) % CS_UF(ch) / 32u)

/* the first sample of the block at frame j of a sector, channel c, from h (the three before it; a unit's first is
 * kept whole, h not read) */
static inline int cdd_first(const uint8_t *sec, uint32_t j, int ch, int c, const int *h)
{
    const uint8_t *u = sec + cdd_unit_off(j, ch, c);
    const uint32_t b = cdd_unit_blk(j, ch);
    if (!b)
        return (int16_t)(u[0] | u[1] << 8);
    const uint8_t hd = u[6u + b];
    const int q = (int)(int8_t)(uint8_t)(u[6u + CS_UK(ch) + 14u + 16u * (b - 1u)] << 4) >> 4;
    return cdd_c16(cdd_pred(hd >> 6, h[0], h[1], h[2]) + ((q * cdd_step(hd & 63)) >> 8));
}

/* sample k of a mono packed run p (its sectors, from the first), from h (the three before it, h[0] the latest; not
 * read at a unit's first three, kept whole), h then on to k */
static inline int cdd_mono_next(const uint8_t *p, uint32_t k, int *h)
{
    const uint8_t *u = p + k / 896u * 512u + k % 896u / 128u * 73u;
    const uint32_t r = k % 128u;
    int y;
    if (r < 3u)
        y = (int16_t)(u[2u * r] | u[2u * r + 1u] << 8);
    else {
        const uint32_t b = r >> 5, i = r & 31u, n = b ? 29u + 32u * (b - 1u) + i : i - 3u;
        const uint8_t hd = u[6u + b], v = u[10u + (n >> 1)];
        const int q = (int)(int8_t)(uint8_t)(n & 1u ? v << 4 : v & 0xF0) >> 4;
        y = cdd_c16(cdd_pred(hd >> 6, h[0], h[1], h[2]) + ((q * cdd_step(hd & 63)) >> 8));
    }
    h[2] = h[1];
    h[1] = h[0];
    h[0] = y;
    return y;
}

/* frames j .. j + 31 of a sector into blk (both channels, a mono one twice): from prev (block j - 32's, the same
 * layout) when given and in the same unit, else decoded from the unit's start */
static inline void cdd_sector_block(const uint8_t *sec, uint32_t j, int ch, int16_t *blk, const int16_t *prev)
{
    const uint32_t b = cdd_unit_blk(j, ch), uk = CS_UK(ch);
    for (int c = 0; c < ch; c++) {
        const uint8_t *u = sec + cdd_unit_off(j, ch, c);
        int h[3] = {0, 0, 0};
        if (b && prev) {
            h[0] = prev[31 * 2 + c];
            h[1] = prev[30 * 2 + c];
            h[2] = prev[29 * 2 + c];
        } else if (b) {                           /* (the blocks before it, for their last three) */
            int16_t t[32];
            for (uint32_t k = 0; k < b; k++)
                cdd_block(u, uk, k, h, t, 1);
        }
        cdd_block(u, uk, b, h, blk + c, 2);
    }
    if (ch == 1)
        for (int k = 0; k < 32; k++)
            blk[2 * k + 1] = blk[2 * k];
}
#endif

/* SPDX-License-Identifier: MPL-2.0 */
/* The packed format's encoder (cdd.h; the decoder: cdd.h, used by card.c and cstream.c), a unit of its own at -O2 (the
 * card build's o2: tools/build.py, card_samples), also built on the computer (tools/pack_csp.c) and written again in
 * the samples page (app/web/card_samples/csp.js): integers only, so all three give the same bytes.
 *
 * Each block, each predictor: the step whose 7.5 steps cover the block's largest difference from the prediction (the
 * samples as they are), and up to three below and one above, nearest first; a try stops once its error reaches the
 * best. The least error wins; of equal ones the first tried. */
#include <stdint.h>
#include "cstream.h"
#include "cdd.h"

void cs_dd_put(const int16_t *x, uint32_t n, int ch, uint8_t *o);

#define CDD_EMAX 2047                            /* (an error counted at most this: the sums in 32 bits) */

/* samples v[i0..32) of a block, from the history h (s1, s2, s3), with predictor pr and step k: the codes into q[], the
 * last three into h2; its squared error, or lim or more once there */
static uint32_t cdd_try(const int16_t *v, int i0, const int *h, int pr, int k, int8_t *q, int *h2, uint32_t lim)
{
    const int32_t st = cdd_step(k), half = st >> 1;
    int s1 = h[0], s2 = h[1], s3 = h[2];
    uint32_t err = 0;
    for (int i = i0; i < 32; i++) {
        const int p = cdd_pred(pr, s1, s2, s3), d = v[i] - p;
        const int32_t a = (d < 0 ? -d : d) * 256;
        int c = (int)((a + half) / st);
        if (d < 0)
            c = c > 8 ? -8 : -c;
        else if (c > 7)
            c = 7;
        const int y = cdd_c16(p + ((c * st) >> 8));
        int e = v[i] - y;
        e = e < -CDD_EMAX ? -CDD_EMAX : e > CDD_EMAX ? CDD_EMAX : e;
        err += (uint32_t)(e * e);
        if (err >= lim)
            return err;
        q[i] = (int8_t)c;
        s3 = s2;
        s2 = s1;
        s1 = y;
    }
    h2[0] = s1;
    h2[1] = s2;
    h2[2] = s3;
    return err;
}

/* one channel's unit: x[0], x[stride] .. (uk blocks of 32) into u (zeroed) */
static void cdd_unit(const int16_t *x, int stride, uint32_t uk, uint8_t *u)
{
    static const int8_t near[5] = {0, -1, 1, -2, -3};
    int16_t v[32];
    int h[3];
    for (int i = 0; i < 3; i++) {
        const int s = x[i * stride];
        u[2 * i] = (uint8_t)s;
        u[2 * i + 1] = (uint8_t)(s >> 8);
    }
    h[0] = x[2 * stride];
    h[1] = x[stride];
    h[2] = x[0];
    for (uint32_t b = 0; b < uk; b++) {
        const int i0 = b ? 0 : 3;
        int8_t q[32], bq[32];
        int h2[3], bh[3] = {h[0], h[1], h[2]}, bk = 0, bp = 0;
        uint32_t best = 0xFFFFFFFFu;
        for (int i = 0; i < 32; i++)
            v[i] = x[(b * 32u + (uint32_t)i) * (uint32_t)stride];
        for (int i = 0; i < 32; i++)
            bq[i] = 0;
        for (int pr = 0; pr < 3; pr++) {
            int mx = 0, s1 = h[0], s2 = h[1], s3 = h[2];
            for (int i = i0; i < 32; i++) {       /* (the largest difference, predicting from the samples as they are) */
                const int d = v[i] - cdd_pred(pr, s1, s2, s3), a = d < 0 ? -d : d;
                if (a > mx)
                    mx = a;
                s3 = s2;
                s2 = s1;
                s1 = v[i];
            }
            int k0 = 0;
            while (k0 < 63 && cdd_step(k0) * 15 < mx * 512)
                k0++;
            for (int t = 0; t < 5; t++) {
                const int k = k0 + near[t];
                if (k < 0 || k > 63)
                    continue;
                const uint32_t e = cdd_try(v, i0, h, pr, k, q, h2, best);
                if (e < best) {
                    best = e;
                    bk = k;
                    bp = pr;
                    bh[0] = h2[0];
                    bh[1] = h2[1];
                    bh[2] = h2[2];
                    for (int i = i0; i < 32; i++)
                        bq[i] = q[i];
                }
            }
        }
        u[6u + b] = (uint8_t)(bk | bp << 6);
        for (int i = i0; i < 32; i++) {          /* (the codes: nibble nb of the unit's, high first) */
            const uint32_t nb = b ? 29u + 32u * (b - 1u) + (uint32_t)i : (uint32_t)i - 3u;
            uint8_t *const c = u + 6u + uk + (nb >> 1);
            *c |= (uint8_t)(nb & 1u ? bq[i] & 15 : (bq[i] & 15) << 4);
        }
        h[0] = bh[0];
        h[1] = bh[1];
        h[2] = bh[2];
    }
}

/* n frames (at most the sector's: CS_DD4_FPS) of x, ch channels interleaved, as a sector o (512 bytes); frames past n
 * silent */
void cs_dd_put(const int16_t *x, uint32_t n, int ch, uint8_t *o)
{
    int16_t w[2 * 224];
    const uint32_t uf = CS_UF(ch);
    for (int k = 0; k < 512; k++)
        o[k] = 0;
    for (uint32_t j = 0; j < CS_DD4_FPS(ch); j += uf) {
        for (uint32_t k = 0; k < uf * (uint32_t)ch; k++)
            w[k] = j + k / (uint32_t)ch < n ? x[j * (uint32_t)ch + k] : 0;
        for (int c = 0; c < ch; c++)
            cdd_unit(w + c, ch, CS_UK(ch), o + cdd_unit_off(j, ch, c));
    }
}

/* SPDX-License-Identifier: MPL-2.0 */
/* Card samples, the audio render's side (cstream.h): a voice's frames from the head or the ring. */
#include "cstream.h"

void cs_start(cs_stream_t *st, const cs_src_t *src, const int16_t *head, uint32_t h0, uint32_t head_n, uint32_t at,
              uint32_t end, uint32_t ls, uint32_t le)
{
    st->src = 0;                          /* (the pump sees no source while the rest changes) */
    st->gen++;
    if (end > src->frames)
        end = src->frames;
    if (!(ls < le && le <= src->frames))
        ls = le = CS_NO_LOOP;
    if (h0 > src->frames)
        h0 = src->frames;
    if (head_n > src->frames - h0)
        head_n = src->frames - h0;
    st->head = head;
    st->h0 = h0;
    st->rdv = 0;
    st->scat = 0;                         /* (the caller's to set, after: tulle) */
    st->hold[0] = st->hold[1] = 0;
    st->hold_n = 0;
    st->sw_n = 0;

    st->hpk = 0;                          /* (the caller's to set, after) */
    st->head_n = head ? head_n : 0u;
    st->end = end;
    st->ls = ls;
    st->le = le;
    st->lx = 0;
    st->ch = src->ch;
    if (at > cs_way_end(st))
        at = cs_way_end(st);
    st->base = at;
    st->hi = at;
    st->rd = at;
    st->dry = 0;
    st->wq = 0;
    st->fps = (float)src->rate;           /* (its rate at its root, until the first play says) */
    st->src = src;
}

/* the tile that holds the sector whose first frame is a (nt tiles written), or nt: from the one last found on, round
 * once, as sectors read one after another lie in tiles one after another (tulle's grains ask this hundreds of times a
 * block; no divide a tile) */
static inline uint32_t cs_scat_tile(cs_stream_t *st, const cs_tiles_t *t, uint32_t nt, uint32_t a)
{
    const uint32_t r0 = st->scat_r < nt ? st->scat_r : 0u;
    uint32_t r;
    for (r = r0; r < nt; r++)
        if (t->L0[r] == a && t->n[r]) {
            st->scat_r = (uint8_t)r;
            return r;
        }
    for (r = 0; r < r0; r++)
        if (t->L0[r] == a && t->n[r]) {
            st->scat_r = (uint8_t)r;
            return r;
        }
    return nt;
}
/* the tiles of st's ring and how many are written: tiles q % ns are every tile once the ring has gone round, else
 * 0 .. wq - 1 */
static inline const cs_tiles_t *cs_scat_tiles(const cs_stream_t *st, uint32_t *nt)
{
    void *const ring = st->ring;                 /* (each read once: the pump, in the main loop, is cut into by the
                                                  * render, which may take the ring away, 2026-12-08 a crash) */
    const uint32_t ns = st->cap, wq = st->wq;
    const cs_tiles_t *t = ring && CS_TILES_OK(ns) ? (const cs_tiles_t *)(const void *)((const uint8_t *)ring + ns * 512u) : 0;
    *nt = t ? (wq < ns ? wq : ns) : 0u;
    return t;
}
int cs_scat_has(cs_stream_t *st, uint32_t f, uint32_t n)
{
    const cs_src_t *s = st->src;
    if (!s || s->fmt != CS_DD4 || !n)
        return 0;
    const uint32_t fps = s->fps, h0 = st->h0, he = h0 + st->head_n, last = f + n - 1u;
    uint32_t nt;
    const cs_tiles_t *t = cs_scat_tiles(st, &nt);
    for (uint32_t a = f / fps * fps; a <= last; a += fps) {
        if (a >= h0 && (a + fps <= he || he >= s->frames))
            continue;                            /* (its start in flash holds it) */
        if (cs_scat_tile(st, t, nt, a) == nt)
            return 0;
    }
    return 1;
}
uint32_t cs_scat_run(cs_stream_t *st, uint32_t f, int dir, uint32_t max)
{
    const cs_src_t *s = st->src;
    if (!s || s->fmt != CS_DD4)
        return 0;
    const uint32_t fps = s->fps, h0 = st->h0, he = h0 + st->head_n, end = s->frames;
    uint32_t got = 0, nt, a = f / fps * fps;
    const cs_tiles_t *t = cs_scat_tiles(st, &nt);
    while (got < max && (dir <= 0 || a < end)) {
        if (!(a >= h0 && (a + fps <= he || he >= end)) && cs_scat_tile(st, t, nt, a) == nt)
            break;                               /* (neither its start in flash nor a tile holds the sector) */
        if (dir > 0) {
            a += fps;
            got = a - f;
        } else {
            got = f + 1u - a;
            if (!a)
                break;
            a -= fps;
        }
    }
    return got < max ? got : max;
}
void cs_stop(cs_stream_t *st)
{
    st->src = 0;
    st->gen++;
}

/* the way's frame L into o[0..1]: 1, or 0 not there yet */
static inline int cs_get(const cs_stream_t *st, uint32_t L, uint32_t hi, int16_t *o)
{
    const uint32_t f = cs_file_frame(st, L);
    const int16_t *p;
    if (!st->hpk && f - st->h0 < st->head_n)
        p = st->head + (f - st->h0) * st->ch;
    else if (L < hi && L >= st->base && hi - L <= st->cap)
        p = st->ring + (L & (st->cap - 1u)) * st->ch;
    else
        return 0;
    o[0] = p[0];
    o[1] = st->ch == 2 ? p[1] : p[0];
    return 1;
}

static inline int cs_c16(int v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : v; }

/* the block of sector sec's frame j (from the sector's start) into blk, both channels (a mono one twice) */
void cs_dd4_block(const uint8_t *sec, uint32_t j, int ch, int16_t *blk, const int16_t *prev)
{
    cdd_sector_block(sec, j, ch, blk, prev);
}

/* where the way's frame L is: the DD4 sector that holds it (the head's or a ring tile's), L's frame j in it, and the
 * frames of its block there [lo, top) (the head's: from j; no further than the head's, the tile's or the loop's end).
 * 0: not there (the head doesn't hold it, nor the ring yet: L < hi) */
static const uint8_t *cs_dd4_loc(cs_stream_t *st, uint32_t L, uint32_t hi, uint32_t *j, uint32_t *lo, uint32_t *top)
{
    const cs_src_t *const src = st->src;         /* (once: the main loop may stop the stream meanwhile, src then 0;
                                                  * read again here, the second core read the null page, 2026-12-09) */
    if (!src)
        return 0;
    const uint32_t f = cs_file_frame(st, L), fps = st->hpk ? CS_DD4_FPS(st->ch) : src->fps;
    if (!fps)
        return 0;
    if (f - st->h0 < st->head_n) {
        const uint32_t hf = f - st->h0, he = st->h0 + st->head_n;
        *j = hf % fps;
        uint32_t t = f - (*j & 31u) + 32u;       /* (its block's end, as file frames) */
        if (t > he)
            t = he;
        if (t > cs_seg_end(st, L))               /* (the loop's end; left: the file's) */
            t = cs_seg_end(st, L);
        *lo = *j;
        *top = *j + (t - f);
        return (const uint8_t *)(const void *)st->head + hf / fps * 512u;
    }
    uint8_t *const ring = (uint8_t *)st->ring;   /* (each read once: the other core may give the stream another ring,
                                                  * or another file's cap, meanwhile; read twice, the tiles were
                                                  * looked for with one and written with the other, 2026-12-09) */
    const uint32_t ns = st->cap;
    if ((st->hpk && src->fmt != CS_DD4) || (!st->scat && (L >= hi || L < st->base)) || !ring || !CS_TILES_OK(ns))
        return 0;                                /* (a packed start of a file not DD4: an int16 ring, cs_get's) */
    cs_tiles_t *t = (cs_tiles_t *)(void *)(ring + ns * 512u);
    const uint32_t wq = st->wq;
    uint32_t q = wq > ns ? wq - ns : 0u;         /* (the oldest tile kept) */
    uint32_t sl = st->scat_r;                    /* (scattered: the tile last found first, any order holds the same) */
    if (!(st->scat && sl < (wq < ns ? wq : ns) && L - t->L0[sl] < t->n[sl])) {
        const uint32_t qd = st->scat ? ~0u : f / fps - t->sec0;   /* (no loop: the tile straight away) */
        if (st->le == CS_NO_LOOP && wq && qd >= q && qd < wq && L - t->L0[qd % ns] < t->n[qd % ns])
            sl = qd % ns;
        else {
            for (sl = q % ns; q < wq && L - t->L0[sl] >= t->n[sl]; q++)
                sl = sl + 1u < ns ? sl + 1u : 0u;
            if (q >= wq)
                return 0;
        }
    }
    const uint32_t end = t->skip[sl] + t->n[sl];
    if (st->scat) {
        st->scat_r = (uint8_t)sl;
        t->use[sl] = t->clk;                     /* (read now: kept) */
    }
    *j = t->skip[sl] + (L - t->L0[sl]);
    const uint32_t j0 = *j & ~31u;
    *lo = j0 > t->skip[sl] ? j0 : t->skip[sl];
    *top = j0 + 32u < end ? j0 + 32u : end;
    return ring + sl * 512u;
}

/* the block holding the way's frame L into bc. 1, or 0 not there */
static int cs_dd4_fill(cs_stream_t *st, cs_blk_t *bc, uint32_t L, uint32_t hi)
{
    uint32_t j, lo, top;
    const uint8_t *sec = cs_dd4_loc(st, L, hi, &j, &lo, &top);
    if (!sec)
        return 0;
    const uint32_t j0 = j & ~31u, f0 = cs_file_frame(st, L) - (j - j0);
    /* (block j0 - 32 of the same file just before: carried on from it, else from its unit's start) */
    const int on = bc->gen == st->gen && f0 == bc->f0 + 32u && (j0 % CS_UF(st->ch)) != 0u;
    cdd_sector_block(sec, j0, st->ch, bc->blk, on ? bc->blk : 0);
    bc->f0 = f0;
    {
        const uint8_t *const r = (const uint8_t *)st->ring;   /* (once each, as cs_dd4_loc) */
        const uint32_t c = st->cap;
        if (r && CS_TILES_OK(c) && sec >= r && sec < r + c * 512u)
            ((cs_tiles_t *)(void *)(r + c * 512u))->steps += 32u;
    }
    bc->L0 = L - (j - lo);
    bc->n = (uint16_t)(top - lo);
    bc->off = (uint16_t)(lo - j0);
    bc->gen = st->gen;
    return 1;
}

/* a CS_DD4 stream's frame L: 1, or 0 not there */
static int cs_get_dd4(cs_stream_t *st, cs_blk_t *bc, uint32_t L, uint32_t hi, int16_t *o)
{
    if (!(bc->gen == st->gen && L - bc->L0 < bc->n) && !cs_dd4_fill(st, bc, L, hi))
        return 0;
    const int16_t *p = bc->blk + (L - bc->L0 + bc->off) * 2u;
    o[0] = p[0];
    o[1] = p[1];
    return 1;
}
/* a stream's frame L, any kind (dd4: the file DD4): 1, or 0 not there */
static inline int cs_get_any(cs_stream_t *st, cs_blk_t *bc, uint32_t L, uint32_t hi, int16_t *o, int dd4)
{
    if (dd4 || (st->hpk && cs_file_frame(st, L) - st->h0 < st->head_n))
        return cs_get_dd4(st, bc, L, hi, o);
    return cs_get(st, L, hi, o);
}

#define CS_HOLD_MAX 2205u                /* output frames a voice waits for a frame not there yet (50 ms); then
                                          * silence and on, as before (a card stalled: the voice is not held for good) */
void cs_win(cs_stream_t *st, uint32_t w, int16_t *o) { cs_win_on(st, w, o, 0, 0, 0); }
void cs_win_on(cs_stream_t *st, uint32_t w, int16_t *o, const int16_t *prev, int16_t *h, int16_t *hv)
{
    const uint32_t hi = st->hi, end = cs_way_end(st);
    const cs_src_t *const src = st->src;         /* (once: the main loop may stop the stream meanwhile) */
    const int dd4 = src && src->fmt == CS_DD4;
    cs_blk_t own;
    cs_blk_t *bc = &own;
    uint32_t dry = 0;
    own.gen = st->gen - 1u;
    {
        uint8_t *const r_ = (uint8_t *)st->ring;   /* (once each: a block found with one ring and cap, written with another) */
        const uint32_t c_ = st->cap;
        if (dd4 && r_ && CS_TILES_OK(c_) && !st->scat)
            bc = &((cs_tiles_t *)(void *)(r_ + c_ * 512u))->b;
    }
    if (h && *hv && bc == &own && dd4 && w >= 32u) {   /* (a reader's own history of the block before, both channels:
                                                  * as prev's below, stereo too) */
        for (int i = 0; i < 6; i++)
            own.blk[58 + i] = h[i];
        own.f0 = cs_file_frame(st, w - 32u);
        own.L0 = 0;
        own.n = 0;
        own.off = 0;
        own.gen = st->gen;
    } else if (prev && bc == &own && dd4 && src->ch == 1 && w >= 32u) {   /* (a mono window's before, given: its last three
                                                  * the decoder's history, as cs_head_win's. Its block held as the one
                                                  * before, so cs_dd4_fill carries on from it only when this window's
                                                  * block starts 32 file frames after it: else from its unit's start,
                                                  * as without. A grain's every window decoded its unit's blocks before
                                                  * it again, most of tulle's cost) */
        for (int i = 29; i < 32; i++)
            own.blk[2 * i] = own.blk[2 * i + 1] = prev[i];
        own.f0 = cs_file_frame(st, w - 32u);
        own.L0 = 0;
        own.n = 0;                               /* (holds no frame of its own) */
        own.off = 0;
        own.gen = st->gen;
    }
    for (uint32_t k = 0; k < 33u;) {
        const uint32_t L = w + k;
        int16_t f[2];
        if ((dd4 || (st->hpk && cs_file_frame(st, L) - st->h0 < st->head_n)) && L < end) {   /* (a block's frames at once) */
            if (bc->gen == st->gen && L - bc->L0 < bc->n) {
                const int16_t *p = bc->blk + (L - bc->L0 + bc->off) * 2u;
                uint32_t r = bc->n - (L - bc->L0);
                if (r > 33u - k)
                    r = 33u - k;
                for (const int16_t *e = p + r * 2u; p < e; p += 2)
                    o[k++] = (int16_t)((p[0] + p[1]) >> 1);
                continue;
            }
            uint32_t j, lo, top;
            const uint8_t *sec;
            if (k == 32u && (sec = cs_dd4_loc(st, L, hi, &j, &lo, &top)) != 0 && !(j & 31u)) {
                /* (the next block's first alone: a unit's first as kept; else from the block before it, when that
                 * is the one held: its file frames just before) */
                const uint32_t f = cs_file_frame(st, L);
                if ((j % CS_UF(st->ch)) == 0u || (bc->gen == st->gen && f == bc->f0 + 32u)) {
                    int v = 0;
                    for (int c = 0; c < st->ch; c++) {
                        const int h[3] = {bc->blk[62 + c], bc->blk[60 + c], bc->blk[58 + c]};
                        v += cdd_first(sec, j, st->ch, c, h);
                    }
                    o[k++] = (int16_t)(st->ch == 2 ? v >> 1 : v);
                    continue;
                }
            }
            if (cs_dd4_fill(st, bc, L, hi))      /* (frame 32 too, when not found alone: a loop's start) */
                continue;
        } else if (st->src && L < end && cs_get(st, L, hi, f)) {
            o[k++] = (int16_t)((f[0] + f[1]) >> 1);
            continue;
        }
        {                                        /* (not there: the last value held, not silence: a click, 2026-12-09;
                                                  * held CS_HOLD_MAX frames at most, then faded to silence: a value held
                                                  * on through a long wait, the frames trickling in, buzzed, 2026-12-10) */
            const int miss = L >= st->base && L < end && k < 32u;
            int32_t x = miss ? (k ? o[k - 1] : (((int32_t)st->hold[0] + st->hold[1]) >> 1)) :
                        k == 32u && L < end ? o[31] : 0;   /* (the 33rd not there: the 32nd again, not a step to 0) */
            if (miss && st->hold_n >= CS_HOLD_MAX)
                x = x * 31 / 32;                 /* (~3 ms to silence) */
            else if (miss)
                st->hold_n++;
            o[k] = (int16_t)x;
            dry += (uint32_t)miss;
        }
        k++;
    }
    if (h) {                                     /* (the block this window began on, decoded whole: its last three of
                                                  * each channel kept, for the window after) */
        *hv = (int16_t)(bc == &own && own.gen == st->gen && own.n && own.f0 == cs_file_frame(st, w));
        if (*hv)
            for (int i = 0; i < 6; i++)
                h[i] = own.blk[58 + i];
    }
    if (!st->rdv && w > st->rd)
        st->rd = w;
    if (!dry)
        st->hold_n = 0;                          /* (a window whole: the next miss held afresh) */
    st->hold[0] = st->hold[1] = o[31];           /* (the last value given: held if the next window starts dry) */
    st->dry += dry;
}

void cs_head_win(const cs_src_t *s, const int16_t *head, uint32_t head_n, uint32_t w, int16_t *o, const int16_t *prev)
{
    uint32_t k = 0;
    if (s->fmt == CS_DD4) {
        int16_t blk[64], pb[64];
        const uint32_t fps = s->fps;
        if (w < head_n) {
            const uint32_t j = w % fps;
            const uint8_t *sec = (const uint8_t *)(const void *)head + w / fps * 512u;
            if (prev && s->ch == 1)              /* (a mono head's window before: its last three, carried on from) */
                for (int i = 29; i < 32; i++)
                    pb[2 * i] = pb[2 * i + 1] = prev[i];
            cdd_sector_block(sec, j & ~31u, s->ch, blk, prev && s->ch == 1 ? pb : 0);
            for (; k < 32u && w + k < head_n; k++)
                o[k] = (int16_t)((blk[k * 2] + blk[k * 2 + 1]) >> 1);
            if (k == 32u && w + 32u < head_n) {  /* (the next block's first alone) */
                const uint32_t f = w + 32u, jj = f % fps;
                int v = 0;
                for (int c = 0; c < s->ch; c++) {
                    const int h[3] = {blk[62 + c], blk[60 + c], blk[58 + c]};
                    v += cdd_first((const uint8_t *)(const void *)head + f / fps * 512u, jj, s->ch, c, h);
                }
                o[k++] = (int16_t)(s->ch == 2 ? v >> 1 : v);
            }
        }
    } else {
        const int16_t *p = head + w * s->ch;
        for (; k < 33u && w + k < head_n; k++, p += s->ch)
            o[k] = s->ch == 2 ? (int16_t)((p[0] + p[1]) >> 1) : p[0];
    }
    for (; k < 33u; k++)
        o[k] = 0;
}

int cs_play_back(cs_stream_t *st, int32_t *pos, float *fr, float inc, int32_t lo, float *l, float *r, int m)
{
    const cs_src_t *const src = st->src;         /* (once: the main loop may stop the stream meanwhile) */
    if (!src || !(inc > 0.0f))
        return 0;
    const uint32_t hi = st->hi;
    const int32_t end = (int32_t)cs_way_end(st);
    int32_t p = *pos, ap = -1;
    uint32_t dry = 0;
    float f = *fr;
    int k = 0;
    int16_t a[2] = {0, 0}, b[2] = {0, 0};     /* a: frame p, b: the one before it (p - 1) */
    const int dd4 = src->fmt == CS_DD4;
    cs_blk_t own;                             /* (the call's block: a scattered stream keeps no shared one) */
    cs_blk_t *bc = &own;
    own.gen = st->gen - 1u;
    {
        uint8_t *const r_ = (uint8_t *)st->ring;   /* (once each: a block found with one ring and cap, written with another) */
        const uint32_t c_ = st->cap;
        if (dd4 && r_ && CS_TILES_OK(c_) && !st->scat)
            bc = &((cs_tiles_t *)(void *)(r_ + c_ * 512u))->b;
    }
    for (; k < m && p >= lo && p < end; k++) {
        if (ap != p) {
            if (ap == p + 1) {                    /* (a step of one: the frame before is now this one) */
                a[0] = b[0];
                a[1] = b[1];
            } else if (!cs_get_any(st, bc, (uint32_t)p, hi, a, dd4)) {
                a[0] = a[1] = 0;
                dry++;
            }
            ap = p;
            if (p - 1 < lo) {
                b[0] = a[0];
                b[1] = a[1];
            } else if (!cs_get_any(st, bc, (uint32_t)(p - 1), hi, b, dd4)) {
                b[0] = b[1] = 0;
            }
        }
        const float x0 = (float)a[0] + (float)(b[0] - a[0]) * f;
        const float x1 = (float)a[1] + (float)(b[1] - a[1]) * f;
        if (r) {
            l[k] = x0 * (1.0f / 32768.0f);
            r[k] = x1 * (1.0f / 32768.0f);
        } else {
            l[k] = (x0 + x1) * (0.5f / 32768.0f);
        }
        f += inc;
        const int32_t step = (int32_t)f;
        f -= (float)step;
        p -= step;
    }
    st->fps = inc * CS_SR;
    st->dry += dry;
    *pos = p;
    *fr = f;
    return k;
}

volatile uint32_t cs_held_frames;        /* output frames held waiting for the card (cs_play), since the start */
#ifndef CS_HOLD_MAX
#endif
int cs_play(cs_stream_t *st, uint32_t *pos, float *fr, float inc, float *l, float *r, int m, int peek)
{
    const cs_src_t *const src = st->src;         /* (once: the main loop may stop the stream meanwhile) */
    if (!src || !(inc > 0.0f))
        return 0;
    const uint32_t end = cs_way_end(st), hi = st->hi;
    uint32_t p = *pos, dry = 0;
    float f = *fr;
    int k = 0;
    int16_t a[2] = {0, 0}, b[2] = {0, 0};
    uint32_t have = 0xFFFFFFFFu;          /* the frame now in b, when it was there (a step of one reuses it as a) */
    uint32_t ap = 0xFFFFFFFFu;            /* the frame a and b are for (a step of none keeps both) */
    int adry = 0;
    const int dd4 = src->fmt == CS_DD4, blk = dd4 || st->hpk;
    cs_blk_t own;                         /* (no ring: the voice's block for this call, from the head) */
    cs_blk_t *bc = &own;
    own.gen = st->gen - 1u;
    {
        uint8_t *const r_ = (uint8_t *)st->ring;   /* (once each: a block found with one ring and cap, written with another) */
        const uint32_t c_ = st->cap;
        if (dd4 && r_ && CS_TILES_OK(c_))
            bc = &((cs_tiles_t *)(void *)(r_ + c_ * 512u))->b;
    }
    for (; k < m && p < end; k++) {
        if (blk) {                                       /* (DD4: straight from the block decoded, while it lasts) */
            const cs_blk_t *t = bc;
            if (t->gen == st->gen && p - t->L0 < t->n && p + 1u - t->L0 < t->n && p + 1u < end) {
                const uint32_t lo = t->L0, top = t->L0 + t->n;
                const int16_t *B = t->blk + (uint32_t)t->off * 2u;
                while (k < m && p + 1u < top && p >= lo) {
                    const int16_t *pa = B + (p - lo) * 2u;
                    const float x0 = (float)pa[0] + (float)(pa[2] - pa[0]) * f;
                    const float x1 = (float)pa[1] + (float)(pa[3] - pa[1]) * f;
                    if (r) {
                        l[k] = x0 * (1.0f / 32768.0f);
                        r[k] = x1 * (1.0f / 32768.0f);
                    } else {
                        l[k] = (x0 + x1) * (0.5f / 32768.0f);
                    }
                    st->hold[0] = (int16_t)x0;
                    st->hold[1] = (int16_t)x1;
                    st->hold_n = 0;
                    f += inc;
                    const uint32_t step = (uint32_t)f;
                    p += step;
                    f -= (float)step;
                    k++;
                }
                ap = have = 0xFFFFFFFFu;
                if (k >= m || p >= end)
                    break;
            }
        }
        if (ap != p) {
            adry = 0;
            if (have == p) {
                a[0] = b[0];
                a[1] = b[1];
            } else if (!cs_get_any(st, bc, p, hi, a, dd4)) {
                if (st->hold_n < CS_HOLD_MAX) {  /* (not there yet: the last frame held and the voice waits, not a
                                                  * frame of silence, a click; a high note's first read landed ~1 ms
                                                  * past its start in flash, 2026-12-09) */
                    st->hold_n++;
                    cs_held_frames++;            /* (counted apart: dry is the silence given) */
                    if (r) {
                        l[k] = (float)st->hold[0] * (1.0f / 32768.0f);
                        r[k] = (float)st->hold[1] * (1.0f / 32768.0f);
                    } else
                        l[k] = ((float)st->hold[0] + (float)st->hold[1]) * (0.5f / 32768.0f);
                    ap = have = 0xFFFFFFFFu;
                    continue;
                }
                a[0] = a[1] = 0;
                adry = 1;
            }
            if (!adry)
                st->hold_n = 0;
            ap = p;
            have = p + 1u;
            if (p + 1u >= end) {
                b[0] = b[1] = 0;
            } else if (!cs_get_any(st, bc, p + 1u, hi, b, dd4)) {
                b[0] = b[1] = 0;
                have = 0xFFFFFFFFu;
            }
        }
        dry += (uint32_t)adry;
        const float x0 = (float)a[0] + (float)(b[0] - a[0]) * f;
        const float x1 = (float)a[1] + (float)(b[1] - a[1]) * f;
        if (r) {
            l[k] = x0 * (1.0f / 32768.0f);
            r[k] = x1 * (1.0f / 32768.0f);
        } else {
            l[k] = (x0 + x1) * (0.5f / 32768.0f);
        }
        st->hold[0] = (int16_t)x0;
        st->hold[1] = (int16_t)x1;
        f += inc;
        const uint32_t step = (uint32_t)f;
        p += step;
        f -= (float)step;
    }
    if (!peek) {
        st->fps = inc * CS_SR;            /* (the file's frames a second it takes) */
        st->rd = p;
        st->dry += dry;
    }
    *pos = p;
    *fr = f;
    return k;
}

void cs_loop_exit(cs_stream_t *st, uint32_t at)
{
    const uint32_t le = st->le, len = le - st->ls, cap = st->cap;
    if (le == CS_NO_LOOP || st->lx || !len || st->end <= le)
        return;
    const uint32_t hi = st->hi, ring = st->src && st->src->fmt == CS_DD4 ? cap * st->src->fps : cap;
    uint32_t from = (hi > at ? hi : at) + ring;  /* (past what the pump may be reading now) */
    const uint32_t k = from <= le ? 0u : (from - le + len - 1u) / len;
    st->lx = le + k * len;                       /* (a pass's start: the frame before it the loop's last) */
}

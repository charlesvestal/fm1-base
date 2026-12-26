/* SPDX-License-Identifier: MPL-2.0 */
/* Copyright (C) 2026 curist */
/* bt/br/bt_rate_hw.c with a converter made up here: every frame once and in order a block later, 2499 of 2500; a late job
 * waited for; one that hangs left alone (no start, no write to its buffers), silence meanwhile, then a new stream */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
struct fm1_src_st { uint32_t phase, place; };
static struct { const int16_t *in; int16_t *out; uint16_t *hist; uint32_t n, room, busy, late, starts, touched; int16_t snap[1024]; } fk;
static uint32_t now;
static uint32_t want_new, not_new;                 /* the next job is a new stream's first: its history and state zero */
static void untouched(void)                         /* a running job's buffers as it was given them */
{
    if (fk.busy && fk.late && (memcmp(fk.snap, fk.in, 4u * fk.n) || fk.out[0] != 0x7777 || fk.hist[0] != (uint16_t)fk.starts))
        fk.touched++;
}
static void fk_start(const int16_t *in, uint32_t n, int16_t *out, uint32_t room, uint16_t *hist, const struct fm1_src_st *st)
{
    if (want_new) {
        for (int i = 0; i < 48; i++)
            not_new += hist[i] != 0;
        not_new += st->phase != 0 || st->place != 0;
        want_new = 0;
    }
    if (fk.busy)
        fk.touched++;
    fk.in = in, fk.n = n, fk.out = out, fk.room = room, fk.hist = hist, fk.busy = 1, fk.starts++;
    memcpy(fk.snap, in, 4u * n);
    out[0] = 0x7777, hist[0] = (uint16_t)fk.starts;
}
static int fk_done(void) { untouched(); return !fk.busy || fk.late ? (fk.late -= fk.late != 0, 0) : 1; }   /* (idle: not "done", as the chip) */
static uint32_t fk_end(struct fm1_src_st *st)       /* one frame in 2500 left out (the phase counts them) */
{
    uint32_t k = 0;
    for (uint32_t i = 0; i < fk.n; i++) {
        if (++st->phase == 2500u) {
            st->phase = 0;
            continue;
        }
        fk.out[2u * k] = fk.in[2u * i], fk.out[2u * k + 1u] = fk.in[2u * i + 1u], k++;
    }
    fk.busy = 0;
    st->place = 7;
    for (uint32_t i = 0; i < 48u; i++)              /* (as the chip leaves them: not zero) */
        fk.hist[i] = 0x55AA;
    return k;
}
#define BRS_START(in, n, out, room, hist, st) fk_start((in), (n), (out), (room), (hist), (st))
#define BRS_DONE() fk_done()
#define BRS_END(room, n_out, n_left, st) (*(n_out) = fk_end(st), *(n_left) = 0)
#define BRS_NOW() (now++)
#define BRS_TICKS_US 1u
#define BRS_MEM
#include "../../bt/br/bt_rate_hw.c"

static uint32_t in_i, sent, quiet, bad, last;      /* a frame is its number, L and -R, never 0 */
static uint32_t gaps;
static void feed(uint32_t frames)
{
    const int16_t *p;
    while (frames--) {
        if (!brs.n) {
            uint32_t k = brs_take(&p);
            sent += k;
            if (!p)
                quiet += k;
            for (uint32_t i = 0; p && i < k; i++) {
                uint32_t v = (uint32_t)p[2u * i] - 1u, step = (v - last) & 0x3FFFu;
                bad += p[2u * i + 1u] != -p[2u * i] || step == 0u || step > 2u;
                gaps += step == 2u;
                last = v;
            }
        }
        int16_t s = (int16_t)((in_i++ & 0x3FFFu) + 1u);
        brs_put(s, -s);
    }
}
static int fails;
static void check(const char *what, int ok) { printf("bt_rate_hw: %-80s %s\n", what, ok ? "ok" : "FAIL"); fails += !ok; }
static void fresh(void) { in_i = sent = quiet = bad = gaps = 0, last = 0x3FFFu, want_new = 1; brs_reset(); }

int main(void)
{
    uint32_t s;
    fresh();
    for (int i = 0; i < 8 * 2500; i++)              /* (the feed's pieces of 32 frames) */
        feed(32);
    check("a block of silence, then every frame once, in order, but one in 2500", quiet == 256u && !bad && gaps == (640000u - 256u) / 2500u);
    check("as many frames out as 2499 of 2500 in, a block later", sent == 640000u - gaps);
    fk.late = 1500;
    feed(256 * 4);
    check("a job late by 1.5 ms: waited for, nothing lost", quiet == 256u && !bad && !fk.touched);

    s = fk.starts, quiet = 0, fk.late = 1000000u, now = 0;
    feed(256);
    check("a job that hangs: silence after BRS_WAIT_US", quiet == 256u && now <= BRS_WAIT_US + 4u);
    now = 0;
    feed(256 * 20);
    check("... then a look a block, nothing started, its buffers left alone", quiet == 256u * 21u && fk.starts == s && now <= 60u && !fk.touched);
    fk.late = 0, quiet = 0, want_new = 1;
    last = (in_i - 1u) & 0x3FFFu;
    feed(256 * 5);
    check("... done at last: a block of silence, then on from there, in order", quiet == 256u && !bad && fk.starts == s + 5u);

    fresh();                                        /* (the blocks above were whole: a job is out) */
    feed(256 * 5);
    check("a new stream with a job done and not collected: silence, then its own frames", quiet == 256u && !bad && !fk.touched);
    fk.late = 500;
    fresh();
    feed(256 * 5);
    check("... with a job still running: the same", quiet == 256u && !bad && !fk.touched);
    feed(100);
    fresh();
    feed(256 * 5);
    check("... with a block half gathered and no job out: the same", quiet == 256u && !bad && !fk.touched);
    fk.late = 1000000u;
    fresh();
    feed(256 * 3);
    fk.late = 0, last = (in_i - 1u) & 0x3FFFu, quiet = 0;
    feed(256 * 3);
    check("a new stream while a job hangs: the same, once it is done", quiet == 256u && !bad && !fk.touched);
    check("every new stream began with its history and state at 0", !not_new && !want_new);
    printf("bt_rate_hw: %d failed\n", fails);
    return fails != 0;
}

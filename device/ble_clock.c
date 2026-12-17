/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* Bluetooth MIDI clock (radio.c): the hold of the transport coming in, and the clock's ring going out.
 * Pure: the caller gives the times; the caller defines RING_PUBLISH. Host test: tests/ble_clock_test.c */

/* ---- in: how long a transport message waits. Its lateness (rel) counts from the quickest message seen (the two
 * clocks' offset); it is let out at its sent time plus the lateness allowed, the most of the last one to two seconds
 * (at most BJ_MAX). A rise counts at once; after it the allowance comes down a ms each 8 ms (steps ~12 % short
 * meanwhile), so one late tick (a busy sender, a resend) costs ~3 s of extra delay at most, while a DAW's clock, sent
 * up to ~100 ms early all the time, keeps its hold */
#define BJ_MAX 120u                              /* a DAW schedules its clock ahead (Logic, Live: ~100 ms) and macOS
                                                  * sends each tick at once with its future time: they come up to
                                                  * that much early; held to their times, the steps are as even as
                                                  * over USB, a constant ~0.1 s later (a DAW's clock delay setting) */
typedef struct {
    uint32_t base, late, t, creep, sec, down;
    uint8_t have, top[2];                        /* top: the most late this second and the one before */
} bj_t;
/* the wait for a message sent at ts (13 bits) arriving now; *raw: its lateness before the cap (the log) */
static uint32_t bj_hold(bj_t *s, uint32_t now, uint32_t ts, uint32_t *raw)
{
    uint32_t diff = (now - ts) & 8191u, rel, most;
    if (!s->have || now - s->t > 2000u) {        /* the first, or after a pause: the offset afresh */
        s->base = diff;
        s->late = 0;
        s->creep = s->sec = s->down = now;
        s->top[0] = s->top[1] = 0;
        s->have = 1;
    }
    s->t = now;
    if (now - s->creep >= 1000u) {               /* (the two crystals drift: the offset may grow; a quicker one
                                                  * sets it back at once) */
        s->base = (s->base + 1u) & 8191u;
        s->creep = now;
    }
    rel = (diff - s->base) & 8191u;
    if (rel >= 4096u) {                          /* quicker than any yet: the offset */
        s->base = diff;
        rel = 0;
    }
    *raw = rel;
    if (rel > BJ_MAX)
        rel = BJ_MAX;
    if (now - s->sec >= 1000u) {                 /* a new second */
        s->top[1] = now - s->sec >= 2000u ? 0 : s->top[0];
        s->top[0] = 0;
        s->sec = now;
    }
    if (rel > s->top[0])
        s->top[0] = (uint8_t)rel;
    most = s->top[0] > s->top[1] ? s->top[0] : s->top[1];
    if (s->late <= most) {                       /* (most >= rel: the wait never goes below zero) */
        s->late = most;
        s->down = now;
    } else {
        uint32_t d = (now - s->down) >> 3;
        if (d) {
            s->late -= d < s->late - most ? d : s->late - most;
            s->down += d << 3;
        }
    }
    return s->late - rel;
}

/* ---- out: MIDI clock waits in a short ring per link (BCQ ticks); ticks past it are counted, never lost, and go out
 * after the ring's with stamps spread evenly up to the newest's (a follower stepping on ticks would fall behind for
 * good on each one lost). Written by ble_midi_tap (the tick or the main loop, locked), read by the drain (main loop) */
#define BCQ 4u
typedef struct {
    uint16_t ms[BCQ];
    volatile uint32_t w, r;
    uint16_t xfrom, xlast;                       /* past the ring: the stamp before the first not sent, the newest's */
    volatile uint8_t xw, xr;
} bclk_t;
typedef struct { uint32_t r, n, xn; uint16_t xfrom, xspan; } bclk_snap_t;
static void bclk_put(bclk_t *c, uint16_t ms)
{
    if (c->xw == c->xr) {
        if (c->w - c->r < BCQ) {
            c->ms[c->w % BCQ] = ms;
            RING_PUBLISH();
            c->w++;
            return;
        }
        c->xfrom = c->ms[(c->w - 1u) % BCQ];     /* the ring full: count from its newest */
    } else if ((uint8_t)(c->xw - c->xr) == 255u)
        return;                                  /* (seconds of ticks not sent: the link is as good as gone) */
    c->xlast = ms;
    RING_PUBLISH();
    c->xw++;
}
static void bclk_snap(const bclk_t *c, bclk_snap_t *s)   /* the caller locked */
{
    s->r = c->r;
    s->n = c->w - c->r;
    s->xn = (uint8_t)(c->xw - c->xr);
    s->xfrom = c->xfrom;
    s->xspan = (uint16_t)((c->xlast - c->xfrom) & 0x1FFFu);
    s->n += s->xn;
}
static uint16_t bclk_ms(const bclk_t *c, const bclk_snap_t *s, uint32_t i)   /* the stamp of the i-th waiting */
{
    uint32_t rn = s->n - s->xn;
    if (i < rn)
        return c->ms[(s->r + i) % BCQ];
    i -= rn;
    return (uint16_t)((s->xfrom + s->xspan * (i + 1u) / s->xn) & 0x1FFFu);
}
static void bclk_done(bclk_t *c, const bclk_snap_t *s, uint32_t k)   /* the first k sent */
{
    uint32_t rn = s->n - s->xn;
    if (k <= rn) {
        c->r += k;
        return;
    }
    c->xfrom = bclk_ms(c, s, k - 1u);            /* (the tick does not write it while some wait) */
    c->r += rn;
    RING_PUBLISH();
    c->xr = (uint8_t)(c->xr + (k - rn));
}
static void bclk_clear(bclk_t *c)                /* a link gone */
{
    c->r = c->w;
    c->xr = c->xw;
}

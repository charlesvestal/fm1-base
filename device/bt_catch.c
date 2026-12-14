/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* The halves the render missed, made up while Bluetooth audio streams (main_fm1.c fm1_alnk0_irq). A render that runs past
 * two halves loses one: on the FM-1's own output that is a short repeat, but a Bluetooth device plays what it is sent, so
 * each one lost (5.8 ms) drained its buffer a little more until it ran dry, a dropout every 20-30 s (LOOM-8, 2026-12-14:
 * blocks of 110-136 % every few seconds at a mean of 81 %, 0.5 % of the stream missing). The I2S clock counts the halves
 * that were due (544 ticks of the 24 MHz timer a frame, the same crystal: exact), and once a render is in time again
 * with room to spare it runs once more for the stream alone. The FM-1's own output is muted meanwhile (zeros), so the
 * block rendered aside stays right for it.
 * Pure: the caller gives the times. Host test: tests/bt_catch_test.c */
#define BTC_LEARN 200u                             /* the first blocks of a stream (~1.2 s): the halves' phase found, the
                                                    * earliest entry seen */
#define BTC_MOST 24u                               /* more missed at once (~140 ms: a flash erase, a stop) is not made up */
typedef struct {
    uint32_t t;                                    /* the time the next half rendered was due */
    uint16_t learn;
    uint8_t on, rest;
} bt_catch_t;

/* a block rendered: at, when its interrupt began; live, it went to Bluetooth */
static void bt_catch_block(bt_catch_t *c, uint32_t at, uint32_t half, int live)
{
    if (!live) {
        c->on = 0;
        return;
    }
    if (!c->on) {
        c->on = 1;
        c->learn = BTC_LEARN;
        c->rest = 0;
        c->t = at;
    } else {
        c->t += half;
    }
    if (c->learn) {
        c->learn--;
        if ((int32_t)(at - c->t) < 0)
            c->t = at;
    }
    if ((int32_t)(at - c->t) > (int32_t)(BTC_MOST * half))
        c->t += (at - c->t) / half * half;
}
/* after it: 1, render once more (a half is owed, the render ended before 7/8 of its half and the next is not waiting) */
static int bt_catch_due(bt_catch_t *c, uint32_t at, uint32_t now, uint32_t half, int waiting)
{
    if (!c->on || c->learn)
        return 0;
    if (c->rest) {
        c->rest--;
        return 0;
    }
    if (waiting || now - at >= half - half / 8u || (int32_t)(at - c->t) < (int32_t)(half - half / 16u))
        return 0;
    c->t += half;
    c->rest = 2;                                   /* (its lateness worked off first) */
    return 1;
}

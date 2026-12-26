/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* A buffer in front of the radio: the stream's first packets wait in the queue (bt_page.c bp_mq) until it holds
 * `depth` of them, then one leaves each time its audio has lasted. A render that falls behind and makes its blocks up
 * later (device/bt_catch.c) is then covered here instead of by the device's own buffer, whose size we do not know
 * (LOOM-8, 2026-12-14: gaps in the headphones with every block made up and the radio never more than 47 ms late).
 * It costs its length in latency, and no memory: the queue was there for the radio's pauses.
 *
 * A packet's time is counted in the 24 MHz timer's ticks from the I2S clock's 544 a frame, the same crystal, so the
 * queue neither grows nor drains. A late packet goes at once and the plan stays, so the buffer is whole again as soon
 * as the render has caught up. After a longer stop than is made up the buffer fills again.
 * Pure: the caller gives the time and the queue's depth. Host test: tests/bt/bt_pace_test.c */
#define BT_PACE_FRAME 69659u                       /* an SBC frame's 128 samples, in ticks: 128 * 544 * 2500 / 2499 ... */
#define BT_PACE_REM 2159u                          /* ... and its remainder, / 2499 (bt_rate.c: 2499 of 2500 frames sent) */
#define BT_PACE_LOST 3360000u                      /* 140 ms behind with the buffer not full: blocks lost for good
                                                    * (bt_catch.c BTC_MOST) */
struct bt_pace {
    uint32_t t, rem;                               /* when the next packet is due */
    uint32_t drop;                                 /* the queue's dropped packets accounted for */
    volatile uint8_t on;                           /* 0: the buffer fills first */
};
static void bt_pace_next(struct bt_pace *p, uint32_t frames)   /* a packet of so many SBC frames sent, or lost */
{
    p->t += frames * BT_PACE_FRAME;
    p->rem += frames * BT_PACE_REM;
    while (p->rem >= 2499u) {
        p->rem -= 2499u;
        p->t++;
    }
}
/* may the next packet leave? queued: how many wait; drop: how many the full queue has refused so far */
static int bt_pace_ready(struct bt_pace *p, uint32_t queued, uint32_t depth, uint32_t drop, uint32_t frames, uint32_t now)
{
    int32_t late;
    if (!queued)
        return 0;
    if (!depth)
        return 1;                                  /* (no buffer: each as soon as it is made) */
    if (p->on) {
        for (; p->drop != drop; p->drop++)         /* (their time passes without them) */
            bt_pace_next(p, frames);
        late = (int32_t)(now - p->t);
        if (late < 0)
            return 0;
        if ((uint32_t)late < BT_PACE_LOST || queued >= depth)
            return 1;
        p->on = 0;
    }
    if (queued < depth)
        return 0;
    p->on = 1;
    p->t = now;
    p->rem = 0;
    p->drop = drop;
    return 1;
}

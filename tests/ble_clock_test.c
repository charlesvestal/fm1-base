/* SPDX-License-Identifier: MPL-2.0 */
/* Bluetooth MIDI clock (device/ble_clock.c). In: the hold of ticks by their senders' stamps comes back after one late
 * burst, and a DAW's clock sent early keeps an even hold. Out: no tick is lost when the main loop stalls */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#define RING_PUBLISH() ((void)0)
#include "ble_clock.c"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)
static uint32_t seed = 7;
static uint32_t rnd(uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; }

/* a clock at 120 BPM with true stamps, through connection events 11.25 ms apart and a receiver polling every 1..3 ms;
 * the sender's main loop stalls 150 ms at 10 s (7 ticks bunched). The allowance has to come back to its usual level */
static void hold_after_stall(void)
{
    bj_t s = {0};
    const double tick = 1000.0 / 48.0;
    double last = 0;
    uint32_t base_late = 0, late_at = 0, raw, i;
    for (i = 0; i < 48u * 40u; i++) {
        double t = i * tick, sent = t, ev, rx;
        if (t >= 10000.0 && t < 10150.0)
            sent = 10150.0;                         /* stamped on time, sent after the stall */
        ev = ((int)(sent / 11.25) + 1) * 11.25;
        rx = ev + rnd(3) + 1;
        if (rx < last)
            rx = last;
        last = rx;
        bj_hold(&s, (uint32_t)rx, (uint32_t)t & 8191u, &raw);
        if (t > 8000.0 && t < 10000.0 && s.late > base_late)
            base_late = s.late;
        if (t >= 10150.0 && !late_at && s.late <= base_late + 2u)
            late_at = (uint32_t)(t - 10150.0);
    }
    printf("stall: usual allowance %u ms, back %u ms after the stall, %u ms at the end\n", base_late, late_at, s.late);
    CHECK(base_late < 40u, "usual allowance %u", base_late);
    CHECK(late_at > 0u && late_at <= 3000u, "allowance back after %u ms", late_at);
    CHECK(s.late <= base_late + 2u, "allowance at the end %u", s.late);
}

/* a DAW: every 100 ms it sends the next 100 ms of ticks at once, each stamped with its own (future) time. Held, the
 * ticks come out as evenly as stamped (within a few ms: the receiver's ms, a rise in the allowance); sent as they come,
 * they would be ~100 ms off */
static void hold_daw(void)
{
    bj_t s = {0};
    const double tick = 1000.0 / 48.0;
    double prev_out = -1, worst = 0, last = 0;
    uint32_t i, raw, late_min = 999, late_max = 0;
    for (i = 0; i < 48u * 60u; i++) {
        double t = i * tick + 100.0;                /* the tick's time */
        double batch = 100.0 * (int)((t - 100.0) / 100.0);   /* sent at the start of the 100 ms before it */
        double ev = ((int)(batch / 11.25) + 1) * 11.25 + rnd(2), out;
        uint32_t now, w;
        if (ev < last)
            ev = last;
        last = ev;
        now = (uint32_t)ev;
        w = bj_hold(&s, now, (uint32_t)t & 8191u, &raw);
        out = now + w;
        if (t > 3000.0) {
            double g = out - prev_out - tick;
            if (g < 0) g = -g;
            if (g > worst) worst = g;
            if (s.late < late_min) late_min = s.late;
            if (s.late > late_max) late_max = s.late;
        }
        prev_out = out;
    }
    printf("DAW: steps within %.1f ms of even, allowance %u..%u ms\n", worst, late_min, late_max);
    CHECK(worst <= 8.0, "DAW steps off by %.1f ms", worst);
    CHECK(late_min >= 85u, "DAW allowance fell to %u", late_min);
}

/* out: the sequencer queues a tick every 20.8 ms (120 BPM) from its interrupt; the main loop drains every 5 ms, the
 * stack taking up to 3 a time, and stalls 200 ms once (and 1 s once: 48 ticks). Every tick goes, in time order */
static void out_never_drops(void)
{
    bclk_t c = {0};
    uint32_t put = 0, sent = 0, t, next_tick = 0, drains = 0, bad_order = 0;
    uint16_t prev = 0;
    int have_prev = 0;
    for (t = 0; t < 20000u; t++) {
        int stalled = (t >= 5000u && t < 5200u) || (t >= 12000u && t < 13000u);
        if (t * 48u >= next_tick * 1000u) {
            bclk_put(&c, (uint16_t)(t & 0x1FFFu));
            put++;
            next_tick++;
        }
        if (!stalled && t % 5u == 0u) {
            bclk_snap_t s;
            uint32_t k, take;
            bclk_snap(&c, &s);
            take = s.n < 3u ? s.n : 3u;
            for (k = 0; k < take; k++) {
                uint16_t m = bclk_ms(&c, &s, k);
                if (have_prev && ((uint32_t)(m - prev) & 0x1FFFu) >= 4096u)
                    bad_order++;
                if ((uint32_t)((t & 0x1FFFu) - m) & 0x1000u)
                    bad_order++;                    /* (a stamp in the future) */
                prev = m;
                have_prev = 1;
            }
            if (drains % 7u == 3u)                  /* the tick adds while the drain sends */
                bclk_put(&c, (uint16_t)(t & 0x1FFFu)), put++;
            bclk_done(&c, &s, take);
            sent += take;
            drains++;
        }
    }
    {   /* the rest */
        bclk_snap_t s;
        bclk_snap(&c, &s);
        sent += s.n;
        bclk_done(&c, &s, s.n);
    }
    printf("out: %u ticks queued, %u sent, %u out of order\n", put, sent, bad_order);
    CHECK(put == sent, "ticks queued %u, sent %u", put, sent);
    CHECK(bad_order == 0u, "%u stamps out of order", bad_order);
    {   /* a link gone: nothing left */
        bclk_snap_t s;
        bclk_put(&c, 1), bclk_put(&c, 2), bclk_put(&c, 3), bclk_put(&c, 4), bclk_put(&c, 5), bclk_put(&c, 6);
        bclk_clear(&c);
        bclk_snap(&c, &s);
        CHECK(s.n == 0u, "%u left after clear", s.n);
        bclk_put(&c, 7);
        bclk_snap(&c, &s);
        CHECK(s.n == 1u && bclk_ms(&c, &s, 0) == 7u, "after clear: %u", s.n);
    }
}

int main(void)
{
    hold_after_stall();
    hold_daw();
    out_never_drops();
    if (fails)
        return 1;
    printf("ble_clock: ok\n");
    return 0;
}

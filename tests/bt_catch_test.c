/* SPDX-License-Identifier: MPL-2.0 */
/* bt_catch (device/bt_catch.c) over a simulated audio interrupt: one pending bit, a render of a given load a half. The
 * blocks sent have to keep up with the halves that passed */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "bt_catch.c"
#define H 139264u                                  /* 256 frames of 544 ticks */
static uint32_t seed = 1;
static double rnd(void) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) / 16777216.0; }
static double load_at(double s, int kind)          /* the render's share of a half at second s */
{
    if (kind == 0)
        return 0.6 + 0.1 * rnd();                  /* light */
    if (kind == 1) {                               /* the song of 2026-12-14: 1 s in 6.7 near and over the limit */
        double p = s - 6.7 * (int)(s / 6.7);
        return p < 1.0 ? 0.85 + 0.36 * rnd() : 0.80 + 0.12 * rnd();
    }
    return 1.1;                                    /* too much for good */
}
static double run(int catching, int kind, double secs, uint32_t t0, unsigned *most, unsigned *extra)
{
    bt_catch_t c = {0};
    uint64_t now = 0, done_edges = 0, sent = 0;
    const uint64_t end = (uint64_t)(secs * 24e6);
    double worst = 0;
    *extra = 0, *most = 0;
    while (now < end) {
        uint64_t edges = now / H;                  /* the halves begun by now */
        uint64_t at;
        if (edges == done_edges) {                 /* none pending: the next edge */
            now = (edges + 1) * H;
            edges++;
        }
        done_edges = edges;                        /* (one bit: however many passed, one interrupt) */
        at = now + (uint64_t)(rnd() * 400);        /* (other interrupts first: up to 17 us) */
        now = at + (uint64_t)(load_at(now / 24e6, kind) * H);
        sent++;
        if (catching) {
            bt_catch_block(&c, t0 + (uint32_t)at, H, 1);
            if (bt_catch_due(&c, t0 + (uint32_t)at, t0 + (uint32_t)now, H, now / H != done_edges)) {
                now += (uint64_t)(load_at(now / 24e6, kind) * H);
                sent++, ++*extra;
            }
        }
        {
            double short_ = (double)(now / H) - (double)sent;
            if (short_ > worst)
                worst = short_;
        }
    }
    *most = (unsigned)(worst + 0.5);
    return (double)(now / H) - (double)sent;
}
static int fails;
static void ok(int v, const char *what) { if (!v) { fails++; printf("FAIL %s\n", what); } }
int main(void)
{
    unsigned most, extra, k;
    double s = run(0, 1, 120, 0, &most, &extra);
    printf("the song, as it was: %.0f halves short in 120 s (%.0f ms)\n", s, s * 5.8);
    ok(s > 20, "the song loses halves without it");
    for (k = 0; k < 8; k++) {                      /* (the timer wrapping on the way, other loads) */
        s = run(1, 1, 400, 0xF0000000u + k * 0x1234567u, &most, &extra);
        if (!k)
            printf("the song, made up: %.0f short in 400 s, %u at most on the way (%.0f ms), %u made up\n", s, most, most * 5.8, extra);
        ok(s >= -1 && s <= 8, "the song's halves made up");
        ok(most <= 14, "never more than 80 ms behind");
    }
    s = run(1, 0, 400, 0, &most, &extra);
    ok(extra == 0 && s <= 1, "a light load: nothing added");
    s = run(1, 2, 30, 0, &most, &extra);
    ok(extra == 0, "a load over the limit for good: nothing added on top");
    {                                              /* a stop of 2 s (a flash erase): not made up */
        bt_catch_t c = {0};
        uint32_t t = 0, n = 0;
        for (k = 0; k < 300; k++, t += H)
            bt_catch_block(&c, t, H, 1);
        t += 48000000u;
        for (k = 0; k < 300; k++, t += H) {
            bt_catch_block(&c, t, H, 1);
            n += (unsigned)bt_catch_due(&c, t, t + H / 2u, H, 0);
        }
        ok(n <= 1, "a long stop is not made up");
        bt_catch_block(&c, t, H, 0);
        ok(!bt_catch_due(&c, t, t + 1u, H, 0), "nothing without a stream");
    }
    printf("bt_catch: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}

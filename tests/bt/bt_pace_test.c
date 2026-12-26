/* SPDX-License-Identifier: MPL-2.0 */
/* bt_pace (bt/br/bt_pace.c) over a simulated stream: a packet made every 3 SBC frames of audio, some of them late, the
 * radio looking every 3 ms or pausing. The packets have to leave evenly, none lost or reordered, the depth steady */
#include <stdint.h>
#include <stdio.h>
#include "../../bt/br/bt_pace.c"
#define MS 24000.0
#define PKT (3.0 * 128.0 * 544.0 * 2500.0 / 2499.0)
#define CAP 40u
static int fails;
static void ok(int v, const char *what) { printf("  %s %s\n", v ? "ok  " : "FAIL", what); fails += !v; }

struct res { double gap, short_; uint32_t sent, drop, qend, refill; };
/* late(k): how late the render makes packet k, ms; pause0..1: the radio sends nothing then, ms */
static struct res run(uint32_t depth, double secs, double (*late)(double ms), double pause0, double pause1, uint32_t t0)
{
    struct bt_pace p = {0};
    struct res r = {0};
    double now = 0, last = -1, made_at = 0, first = -1;
    uint32_t w = 0, rd = 0, made = 0;
    uint8_t was = 0;
    while (now < secs * 1000 * MS) {
        for (;;) {                                 /* the packets made by now */
            double due = made * PKT, at = due + late(due / MS) * MS;
            if (at < made_at) at = made_at;        /* (in order) */
            if (at > now) break;
            made_at = at;
            made++;
            if (w - rd >= CAP) r.drop++; else w++;
        }
        if ((now < pause0 * MS || now >= pause1 * MS) &&
            bt_pace_ready(&p, w - rd, depth, r.drop, 3, t0 + (uint32_t)(uint64_t)now)) {
            bt_pace_next(&p, 3);
            rd++, r.sent++;
            if (first < 0) first = now;
            if (last >= 0 && (now - last) / MS > r.gap) r.gap = (now - last) / MS;
            last = now;
            {                                      /* how far the device's buffer is below its start */
                double s = (now - first) / MS - (r.sent - 1) * PKT / MS;
                if (s > r.short_) r.short_ = s;
            }
        }
        if (was && !p.on) r.refill++;
        was = p.on;
        now += 1.0 * MS;                           /* (each reception or alarm) */
    }
    r.qend = w - rd;
    return r;
}
static double never(double ms) { (void)ms; return 0; }
static double song(double ms)                      /* every 6.7 s the render falls up to 90 ms behind, then makes it up */
{
    double p = ms - 6700.0 * (int)(ms / 6700.0);
    return p < 1000 ? 0.09 * p : p < 1600 ? 90 - 0.15 * (p - 1000) : 0;
}
static double stop2s(double ms) { return ms > 5000 ? ms < 7000 ? 7000 - ms : 0 : 0; }

int main(void)
{
    struct res r;
    uint32_t k;
    r = run(0, 60, song, 0, 0, 0);
    printf("no buffer, the song: the device %.0f ms short\n", r.short_);
    ok(r.short_ > 70, "without the buffer the device has to cover the render's lateness");
    for (k = 0; k < 4; k++) {                      /* (the timer wrapping on the way) */
        r = run(12, 400, song, 0, 0, 0xF0000000u + k * 0x2345678u);
        if (!k)
            printf("12 packets, the song: %.0f ms short, the longest gap %.0f ms, %u in the queue at the end\n", r.short_, r.gap, r.qend);
        ok(r.short_ <= 3 && r.gap < 12 && !r.drop && !r.refill, "12 packets cover it: the device sees an even stream");
    }
    r = run(12, 3600, never, 0, 0, 0);
    printf("an hour: %u sent, %u in the queue\n", r.sent, r.qend);
    ok(r.qend >= 11 && r.qend <= 13 && !r.drop, "an hour later the buffer is as deep as at the start");
    r = run(12, 60, never, 10000, 10200, 0);
    ok(!r.drop && r.qend >= 11 && r.qend <= 13 && !r.refill, "the radio pauses 200 ms: nothing lost, the buffer back");
    r = run(12, 60, never, 10000, 10600, 0);
    printf("a pause of 600 ms: %u dropped, %u in the queue at the end\n", r.drop, r.qend);
    ok(r.drop > 0 && r.qend >= 11 && r.qend <= 13, "a pause past the queue: packets lost, the buffer whole again after");
    r = run(12, 60, stop2s, 0, 0, 0);
    ok(r.qend >= 11 && r.qend <= 13, "a stop of 2 s: the buffer whole again after");
    {                                              /* blocks lost for good: the buffer fills again, once */
        struct bt_pace p = {0};
        uint32_t q = 12, t = 1000, n = 0, i;
        ok(bt_pace_ready(&p, 11, 12, 0, 3, t) == 0 && bt_pace_ready(&p, q, 12, 0, 3, t) == 1, "it starts when the buffer is full");
        bt_pace_next(&p, 3);
        ok(!bt_pace_ready(&p, 11, 12, 0, 3, t + 100000u) && bt_pace_ready(&p, 11, 12, 0, 3, t + 209000u), "then one each 8.7 ms");
        t += 24000000u;
        ok(!bt_pace_ready(&p, 1, 12, 0, 3, t) && !p.on, "1 s behind with one queued: it fills first");
        for (i = 1; i <= 12; i++) n += (uint32_t)bt_pace_ready(&p, i, 12, 0, 3, t += 209000u);
        ok(n == 1, "and goes on at twelve");
    }
    printf("bt_pace: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}

/* SPDX-License-Identifier: GPL-3.0-only OR MPL-2.0 */
/* The battery's slow average (device/batt_filter.h): it settles on a constant reading exactly, follows small steps in
 * both directions (the old (b - avg) / 16 stopped up to 15 counts away), and starts at the first reading.
 *   cc -std=c11 -O2 -Wall -Wextra -Werror -Idevice -o batt_filter_test tests/batt_filter_test.c && ./batt_filter_test */
#include <stdio.h>
#include <stdlib.h>
#include "batt_filter.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static int32_t old_filter(int32_t avg, int32_t b) { return avg ? avg + (b - avg) / 16 : b; }
/* the sum kept 16 times the average (this file's first version of batt_filter): it stops once acc >> 4 reaches b, which from above is
 * 16 b + 15 */
static int32_t sum16_filter(int32_t *acc, int32_t b)
{
    *acc = *acc ? *acc - (*acc >> 4) + b : b << 4;
    return (*acc + 8) >> 4;
}

int main(void)
{
    int32_t acc, avg;
    int i, b;

    /* the first reading is the average */
    acc = 0;
    avg = batt_filter(&acc, 583);
    CHECK(avg == 583, "first reading gave %d", (int)avg);

    /* a constant reading is held exactly, whatever it is */
    for (b = 1; b <= 1023; b++) {
        acc = 0;
        for (i = 0; i < 40; i++)
            avg = batt_filter(&acc, b);
        CHECK(avg == b, "constant %d settled on %d", b, (int)avg);
    }

    /* the case the old filter got wrong (an FM-1 at 605 on a charger, then readings of 590..596): it stuck at 605 */
    acc = 605 << 8;
    avg = 605;
    {
        int32_t old = 605;
        srand(1);
        for (i = 0; i < 400; i++) {
            int32_t r = 590 + rand() % 7;
            avg = batt_filter(&acc, r);
            old = old_filter(old, r);
        }
        CHECK(old == 605, "the old filter was expected to stick at 605 (got %d): the test no longer shows the bug", (int)old);
        CHECK(avg >= 592 && avg <= 594, "the new filter ended at %d, readings average 593", (int)avg);
    }

    /* small steps up and down are followed exactly, from anywhere (a sum of 16 times the average stopped up to a count high after a
     * drop: 605 then 600 showed 601) */
    for (b = 500; b <= 620; b += 7) {
        int d;
        for (d = -14; d <= 14; d += 2) {
            acc = 0;
            for (i = 0; i < 60; i++)
                avg = batt_filter(&acc, b);
            for (i = 0; i < 120; i++)
                avg = batt_filter(&acc, b + d);
            CHECK(avg == b + d, "from %d a step of %d ended at %d", b, d, (int)avg);
        }
    }

    /* after a drop it settles on the new reading, not one above it (a sum of 16 times the average rested at 16 b + 15: 601 then 600
     * showed 601, for good) */
    {
        int32_t acc16;
        int32_t avg16;
        acc16 = 0;
        for (i = 0; i < 60; i++)
            avg16 = sum16_filter(&acc16, 601);
        for (i = 0; i < 400; i++)
            avg16 = sum16_filter(&acc16, 600);
        CHECK(avg16 == 601, "the 16 x sum was expected to rest at 601 (got %d): the test no longer shows the bug", (int)avg16);
    }
    for (b = 1; b < 1023; b++) {
        int step;
        for (step = 1; step <= 40; step += 13) {        /* from 1, 14, 27 and 40 counts above (up to 1023) */
            if (b + step > 1023)
                break;
            acc = 0;
            for (i = 0; i < 60; i++)
                avg = batt_filter(&acc, b + step);
            for (i = 0; i < 500; i++)
                avg = batt_filter(&acc, b);
            CHECK(avg == b, "settled on %d after a drop from %d: %d", b, b + step, (int)avg);
        }
    }

    /* the average never leaves the range of the readings (no overshoot), and moves toward a reading each time */
    acc = 0;
    avg = batt_filter(&acc, 560);
    for (i = 0; i < 200; i++) {
        int32_t before = avg;
        avg = batt_filter(&acc, 600);
        CHECK(avg >= before && avg <= 600, "step up went %d -> %d", (int)before, (int)avg);
    }
    for (i = 0; i < 200; i++) {
        int32_t before = avg;
        avg = batt_filter(&acc, 560);
        CHECK(avg <= before && avg >= 560, "step down went %d -> %d", (int)before, (int)avg);
    }

    if (fails) {
        printf("%d failed\n", fails);
        return 1;
    }
    printf("batt_filter: ok\n");
    return 0;
}

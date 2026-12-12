/* SPDX-License-Identifier: GPL-3.0-only OR MPL-2.0 */
/* The battery's volts (device/batt_volts.h): the readings a meter gave on one unit.
 *   cc -std=c11 -O2 -Wall -Wextra -Werror -Idevice -o batt_volts_test tests/batt_volts_test.c && ./batt_volts_test */
#include <stdio.h>
#include <stdlib.h>
#include "batt_volts.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

int main(void)
{
    /* the meter, on one unit, with the display settled: counts and mV, each within 5 mV (a count is 6.6 mV); 558.5 was between 558
     * and 559 */
    static const int METER[][2] = { { 552, 3649 }, { 559, 3693 }, { 561, 3712 }, { 563, 3726 }, { 581, 3842 }, { 582, 3843 },
                                    { 597, 3949 }, { 605, 3997 }, { 624, 4124 }, { 627, 4144 } };
    unsigned k;
    for (k = 0; k < sizeof METER / sizeof METER[0]; k++)
        CHECK(abs(batt_mv(METER[k][0]) - METER[k][1]) <= 5, "%d counts gave %d mV, the meter %d", METER[k][0],
              (int)batt_mv(METER[k][0]), METER[k][1]);
    CHECK(batt_mv(0) == 0 && batt_mv(-3) == 0, "no reading is 0 mV");

    if (fails) {
        printf("%d failed\n", fails);
        return 1;
    }
    printf("batt_volts: ok\n");
    return 0;
}

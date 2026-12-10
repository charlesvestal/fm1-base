/* SPDX-License-Identifier: GPL-3.0-only OR MPL-2.0 */
/* The battery's slow average (plat_battery_raw): ADC readings ten a second, averaged over 16 of them.
 *
 * The sum is kept 256 times the average. The average itself used to be stepped by (b - avg) / 16: in integer arithmetic
 * that is 0 for any step under 16, so the value stopped up to 15 counts from the reading (the bars lagged by as much, and
 * plat_battery_raw showed a stale value). Here acc - (acc >> 4) + 16 b is the same step on the sum, which stops once acc >> 4
 * reaches 16 b: within 15 of 256 b, so within 15/256 of a count of the reading from either side, and the rounded average is
 * the reading exactly. (With the sum 16 times the average it stopped up to 15/16 of a count high after the reading had
 * dropped: 601 then 600 rested at 600.94 and showed 601.)
 *
 *   acc   the sum, 0 before the first reading
 *   b     a reading, > 0
 *   ->    the average, rounded
 */
#pragma once
#include <stdint.h>

static inline int32_t batt_filter(int32_t *acc, int32_t b)
{
    *acc = *acc ? *acc - (*acc >> 4) + (b << 4) : b << 8;
    return (*acc + 128) >> 8;
}

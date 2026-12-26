/* SPDX-License-Identifier: GPL-3.0-only OR MPL-2.0 */
/* The battery's volts from the ADC's counts (plat_battery_mv).
 *
 * PB1 reads the cell through a divider: on one FM-1 (a DTP704060 cell, flash 0x856014), a meter on the battery plug read, with
 * plat_battery_raw settled, on the cell 3.649 V at 552 counts, 3.949 V at 597 and 4.124 V at 624, and on a USB charger 3.693 V
 * at 558.5, 3.712 V at 561, 3.726 V at 563, 3.8415 V at 581, 3.843 V at 582, 3.997 V at 605 and 4.144 V at 627.
 *
 * A line through zero fits the ten at 6.611 mV a count (6.610 is used), every point within 5 mV, rms 2.6 mV (a count's
 * rounding alone is 1.9). A line with an offset gives 6.568 mV a count + 25 mV, 1.4 standard errors from none: the simple
 * scale stays. The scale is from that unit and a 3.3 V reference with a divider near 1:2; BATT_UV_PER_COUNT is the one number
 * to correct. Nothing was measured below 3.65 V;
 * that unit's reading stopped falling at 522 counts (3.45 V) while the cell went on down.
 *
 * Two readings taken a few seconds after unplugging, 4.102 V at 622 and 4.116 V at 624, are 9 mV under the line (1.4 and 1.3
 * counts): plat_battery_raw is a 16-reading average (1.55 s), and after the charger's 8 counts go away it reads that much high
 * about 3 s later. They are left out; 624 settled gave 4.124 V.
 *
 * On the charger the cell reads high: 44 mV (6.5 counts) just after plugging in at 3.65 V, 48 mV (8 counts) at 4.0 V (605 counts
 * charging, 597 once unplugged), at about 0.3 A. The chip cannot see the charger, and the offset presumably depends on the charge
 * current (not measured near full), so nothing is subtracted here.
 */
#pragma once
#include <stdint.h>

#define BATT_UV_PER_COUNT 6610

/* (32 bits are enough: 1023 counts are 6.8 million uV) */
static inline int32_t batt_mv(int32_t counts)
{
    return counts > 0 ? (counts * BATT_UV_PER_COUNT + 500) / 1000 : 0;
}

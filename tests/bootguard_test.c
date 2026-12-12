/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* Host test of device/bootguard.h: failed starts counted to safe mode (2) and the update mode (4), a start that came up
 * or a restart meant not counted, RAM after a power-on, and two builds with the guard a few bytes apart, run in turn
 * without a power-off: each start's count 0 (it sent an FM-1 to the update mode, 2026-12-12). */
#include <stdio.h>
#include <string.h>
struct bootguard_s { unsigned magic, failed, pending; };
#include "../device/bootguard.h"
static int fails;
static void check(const char *what, int ok) { printf("%-72s %s\n", what, ok ? "ok" : "FAIL"); fails += !ok; }
int main(void)
{
    static uint32_t ram[16];
    struct bootguard_s bg;
    int ok = 1;
    memset(&bg, 0xA5, sizeof bg);
    check("a power-on (any RAM): none failed", bootguard_start(&bg) == 0 && bg.pending == 1);
    check("starts that fail: 1, 2 (safe mode), 3, then the update mode, the count over", bootguard_start(&bg) == 1 &&
          bootguard_start(&bg) == 2 && bootguard_start(&bg) == 3 && bootguard_start(&bg) == BOOTGUARD_UBOOT &&
          !bg.failed && !bg.pending && bootguard_start(&bg) == 0);
    bg.pending = 0;
    check("a start that came up, then a restart: none failed", bootguard_start(&bg) == 0);
    for (int d = -3; d <= 3; d++)                 /* builds A and B, B's guard d words on; each up, or cut short */
        for (int up = 0; up < 2; up++) {
            memset(ram, 0, sizeof ram);
            for (int n = 0; n < 8; n++) {
                struct bootguard_s *g = (struct bootguard_s *)(void *)(ram + 6 + (n & 1 ? d : 0));
                const uint32_t f = bootguard_start(g);
                if (f >= 2u && (up || (d > -3 && d < 3 && d)))   /* (3 apart each keeps its own words: cut short, its
                                                                    * own failed starts) */
                    ok = 0, printf("  %d words apart, start %d: %u\n", d, n, f);
                if (up)
                    g->pending = 0;
            }
        }
    check("two builds in turn, the guard 1 to 3 words apart: never safe mode, never the update mode", ok);
    return fails != 0;
}

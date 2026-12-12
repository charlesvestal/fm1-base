/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* The boot guard's count of failed starts, in RAM a restart keeps (.noinit; main_fm1.c). Its place is the build's: two
 * builds installed in turn without a power-off can have it a few bytes apart, and then one finds its own old magic with
 * the other's words after it. LOOM-8, 2026-12-12: the other's magic read as the count, past 4, sent the FM-1 to the
 * chip's update mode at its first start. So the words are taken only as this build could have left them. Tested on the
 * host: tests/bootguard_test.c */
#pragma once
#include <stdint.h>
#define BOOTGUARD_MAGIC 0x42475244u
#define BOOTGUARD_UBOOT 4u                        /* this many failed: the chip's update mode (2: safe mode) */
/* a start: counted as failed until bg's pending is cleared (the app up for 30 s, a restart meant). The starts that
 * failed before it, BOOTGUARD_UBOOT at most (bg then cleared: the caller leaves for the update mode) */
static inline uint32_t bootguard_start(struct bootguard_s *bg)
{
    if (bg->magic != BOOTGUARD_MAGIC || bg->failed >= BOOTGUARD_UBOOT || bg->pending > 1u) {
        bg->magic = BOOTGUARD_MAGIC;
        bg->failed = 0;
        bg->pending = 0;
    }
    if (bg->pending)
        bg->failed++;
    bg->pending = 1;
    if (bg->failed >= BOOTGUARD_UBOOT) {
        bg->failed = 0;
        bg->pending = 0;
        return BOOTGUARD_UBOOT;
    }
    return bg->failed;
}

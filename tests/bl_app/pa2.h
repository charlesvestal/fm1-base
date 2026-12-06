/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* PA2 as it is now, for the backlight test: bit 0 its output, bit 1 its direction (1 an input). A register read in a
 * test app, so fm1.toml lists this file as vendored (the register check leaves it). The host: 0 */
#pragma once
#ifdef PLAT_HOST
static uint32_t pa2_bits(void) { return 0; }
#else
static uint32_t pa2_bits(void)
{
    uint32_t out = *(volatile uint32_t *)0x50000u, dir = *(volatile uint32_t *)0x50008u;
    return ((out >> 2) & 1u) | ((dir >> 2) & 1u) << 1;
}
#endif

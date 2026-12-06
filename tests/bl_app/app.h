/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* The backlight test app (tests/run_tests.sh): plat_backlight as an app uses it. Held buttons set the level: FX 2,
 * SEL 4, ENV 8, LFO 12, EDIT 99 (over the top), GLO 0 (under the bottom), SAVE 16; HOME blinks it (1 Hz, full and the
 * lowest); ARP saves the panel table 30 times (an erase each, interrupts off) at the level set. The screen shows the
 * level, PA2's pin state, text at several sizes, colour bars and a grey ramp (legibility). No sound. */
#pragma once
#include <stdint.h>
#include "plat.h"

#define APP_NAME "BLTEST"
#define APP_SPLASH_RGB RGB(240, 200, 80)
#define APP_BLOCK 256u

enum { OBJ_PANEL, OBJ_NOBJ };
#define APP_STORE_MAP {0xDC000u}

void app_init(void);
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12);
void app_panic(void);
void app_ui_init(void);
void app_frame(void);
void app_input_only(void);
void app_say(const char *a, const char *b);

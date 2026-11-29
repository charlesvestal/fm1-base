/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* The USB audio route test app (tests/run_tests.sh, tests/host_usb_route_test.py): an app built with APP_USB_ROUTE that
 * turns plat_usb_audio_route on and plays the computer's audio back inverted, at half level, times MASTER, as a synth's
 * external input through its amplifier. No other sound, a black screen. */
#pragma once
#include <stdint.h>
#include "plat.h"

#define APP_NAME "ROUTETEST"
#define APP_SPLASH_RGB RGB(120, 160, 240)
#define APP_BLOCK 256u
#define APP_USB_ROUTE
#define APP_HOST_EXPECT

enum { OBJ_PANEL, OBJ_NOBJ };
#define APP_STORE_MAP {0xDC000u}

void app_init(void);
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12);
void app_panic(void);
void app_ui_init(void);
void app_frame(void);
void app_input_only(void);
void app_say(const char *a, const char *b);
int app_expect(const char *what, int *got);

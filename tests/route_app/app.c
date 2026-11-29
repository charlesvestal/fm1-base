/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* The USB audio route test app: see app.h */
static int32_t renders_in, outside_in;              /* renders that had the input; frames that saw it outside one */

void app_init(void) { plat_usb_audio_route(1); }
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    const int32_t *in = plat_usb_audio_in();
    const float g = (float)master_q12 * (-0.5f / 4096.0f);
    uint32_t i;
    for (i = 0; i < 2u * n; i++)
        lr[i] = in ? (int32_t)((float)in[i] * g) : 0;
    renders_in += in != 0;
}
void app_panic(void) {}
void app_ui_init(void) { lcd_fill(0, 0, 240, 240, C_BLACK); }
void app_frame(void) { outside_in += plat_usb_audio_in() != 0; }
void app_input_only(void) {}
void app_say(const char *a, const char *b) { (void)a, (void)b; }
#ifdef PLAT_HOST                                   /* (the simulator's checks: not in the device build) */
int app_expect(const char *what, int *got)
{
    if (!strcmp(what, "app_renders_in"))
        *got = (int)renders_in;
    else if (!strcmp(what, "app_outside_in"))
        *got = (int)outside_in;
    else
        return 0;
    return 1;
}
#endif

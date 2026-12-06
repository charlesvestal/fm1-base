/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* The backlight test app: see app.h */
static uint32_t bl_shown = 99, bl_blink, bl_t0, pa_shown = 99;

#include "pa2.h"

static void bl_num(char *b, uint32_t v)
{
    if (v >= 10u)
        *b++ = (char)('0' + v / 10u);
    *b++ = (char)('0' + v % 10u);
    *b = 0;
}

static void bl_draw_static(void)
{
    static const uint16_t bars[8] = {RGB(255, 255, 255), RGB(255, 255, 0), RGB(0, 255, 255), RGB(0, 255, 0),
                                     RGB(255, 0, 255), RGB(255, 0, 0),     RGB(0, 0, 255),   RGB(0, 0, 0)};
    uint32_t i;
    lcd_fill(0, 0, 240, 240, C_BLACK);
    draw_text_box(10, 60, 220, &FONT_B, "The quick brown fox", C_WHITE, 0);
    draw_text_box(10, 88, 220, &FONT_XS, "jumps over the lazy dog 0123456789", C_WHITE, 0);
    draw_text_box(10, 104, 220, &FONT_XS, "Grey text on black, for the low levels", RGB(128, 128, 128), 0);
    draw_text_box(10, 120, 220, &FONT_XS, "Dim grey text: can you still read it?", RGB(70, 70, 70), 0);
    for (i = 0; i < 8u; i++)
        lcd_fill(i * 30u, 142, 30, 40, bars[i]);
    for (i = 0; i < 16u; i++)
        lcd_fill(i * 15u, 186, 15, 30, (uint16_t)RGB(i * 17u, i * 17u, i * 17u));
    draw_text_box(10, 220, 220, &FONT_XS, "GLO 0 FX 2 SEL 4 ENV 8 LFO 12 SAVE 16 ARP saves", RGB(160, 160, 160), 0);
}

static void bl_status(void)
{
    uint32_t lv = plat_backlight_level(), pa = pa2_bits();
    char t[24], n[4];
    if (lv == bl_shown && pa == pa_shown)
        return;
    bl_shown = lv;
    pa_shown = pa;
    t[0] = 0;
    bl_num(n, lv);
    {
        char *p = t;
        const char *a = "LEVEL ";
        while (*a)
            *p++ = *a++;
        for (a = n; *a;)
            *p++ = *a++;
        a = bl_blink ? " BLINK" : "";
        while (*a)
            *p++ = *a++;
        *p = 0;
    }
    draw_text_box(10, 8, 220, &FONT_B, t, RGB(255, 200, 80), 0);
    {
        char s[24] = "PA2 out 0 dir 0";
        s[8] = (char)('0' + (pa & 1u));
        s[14] = (char)('0' + (pa >> 1));
        draw_text_box(10, 36, 220, &FONT_XS, s, C_WHITE, 0);
    }
}

static void bl_input(void)
{
    static const struct { uint8_t b, level; } map[] = {
        {B_FX, 2}, {B_SEL, 4}, {B_ENV, 8}, {B_LFO, 12}, {B_EDIT, 99}, {B_GLO, 0}, {B_SAVE, 16}};
    uint32_t b = plat_buttons(), i;
    for (i = 0; i < sizeof map / sizeof map[0]; i++)
        if (b & (1u << map[i].b)) {
            plat_backlight(map[i].level);
            bl_blink = 0;
        }
    if (b & (1u << B_HOME))
        bl_blink = 1;
    if (b & (1u << B_ARP)) {                   /* 30 saves of the panel table as it is (an erase each: interrupts
                                                * off for tens of ms) at the level set: the backlight must stay lit */
        char t[24] = "SAVES 00";
        for (i = 0; i < 30u; i++) {
#ifndef PLAT_HOST
            plat_store_save(OBJ_PANEL, &panel, sizeof panel);   /* (the device's panel table, device/panel.c) */
#endif
            t[6] = (char)('0' + (i + 1u) / 10u);
            t[7] = (char)('0' + (i + 1u) % 10u);
            draw_text_box(130, 36, 100, &FONT_XS, t, C_WHITE, 0);
        }
        while (plat_buttons() & (1u << B_ARP))
            ;
    }
    if (bl_blink && plat_ms() - bl_t0 >= 500u) {   /* 1 Hz: half a second full, half the lowest */
        bl_t0 = plat_ms();
        plat_backlight(plat_backlight_level() == PLAT_BACKLIGHT_FULL ? PLAT_BACKLIGHT_MIN : PLAT_BACKLIGHT_FULL);
    }
}

void app_init(void) {}
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    uint32_t i;
    (void)master_q12;
    for (i = 0; i < 2u * n; i++)
        lr[i] = 0;
}
void app_panic(void) {}
void app_ui_init(void) { bl_draw_static(); }
void app_frame(void)
{
    bl_input();
    bl_status();
}
void app_input_only(void) { bl_input(); }
void app_say(const char *a, const char *b) { (void)a, (void)b; }

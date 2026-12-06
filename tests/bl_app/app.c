/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* The backlight test app: see app.h */
static void bl_input(void)
{
    static const struct { uint8_t b, level; } map[] = {
        {B_FX, 2}, {B_SEL, 4}, {B_ENV, 8}, {B_LFO, 12}, {B_EDIT, 99}, {B_GLO, 0}, {B_SAVE, 16}};
    uint32_t b = plat_buttons(), i;
    for (i = 0; i < sizeof map / sizeof map[0]; i++)
        if (b & (1u << map[i].b))
            plat_backlight(map[i].level);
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
void app_ui_init(void) { lcd_fill(0, 0, 240, 240, C_WHITE); }
void app_frame(void) { bl_input(); }
void app_input_only(void) { bl_input(); }
void app_say(const char *a, const char *b) { (void)a, (void)b; }

/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments */
/* ST7789-class 240x240 panel on SPI1: PC9 CLK, PC10 DO, PC7 CS, PC8 D/C,
 * backlight PA2 active low. Polled DMA transfers; every source buffer must be
 * in RAM. A pixel transfer is left running (lcd_busy): the next LCD access, or
 * a write to its source buffer (lcd_sync), waits for it, so the main loop works
 * while the last strip of a frame goes out. */
/* pins and SPI1: hal/fm1_lcd_hw.h */
#ifndef LCD_BAUD
#define LCD_BAUD 0u                /* lsb/(BAUD+1): 0 = 60 MHz (~44 MHz effective, measured). Felucca's
                                    * 4 (12 MHz) took 23 ms for a 240x72 strip, longer than the panel's
                                    * 16.7 ms refresh: tearing. ST7789: <= ~62 MHz. The FM-1 has no TE
                                    * line; the panel's scanline can be read (RDSCL on the data wire), but
                                    * timing writes to it did not stop the tearing on hardware. */
#endif
#ifndef LCD_BAUD_NEWER             /* with lcd_panel, on the newer FM-1s (the FM-1 / M-VAVE logo under the screen, the
                                    * UC25HQ80 flash: JEDEC 0xB36014) */
#if FM1B_LCD_SLOW_NEWER
#define LCD_BAUD_NEWER 4u          /* fm1.toml lcd_slow_newer: 12 MHz, M-VAVE's own clock, for a panel that shows noise
                                    * at the fast one (Jake Handy's h1 0.3.1, Dinghy 0.6.1; zvenson/dinghy
                                    * docs/NEWER-FM1-SCREEN.md). A busy picture takes ~3x as long to send (h1 0.3.2) */
#else
#define LCD_BAUD_NEWER LCD_BAUD    /* by default the fast clock on every FM-1 (as h1 0.3.2): M-VAVE's setup (LCD_SEQ) is
                                    * what their colours need; app.h may still set LCD_BAUD_NEWER */
#endif
#endif
static uint32_t lcd_baud_run = LCD_BAUD;   /* the panel's clock after lcd_init (LCD_BAUD_NEWER on a newer FM-1: the
                                            * start sets it from the flash's JEDEC id before lcd_init) */

static uint8_t lcd_small[64];
static uint8_t lcd_busy;           /* a lcd_data DMA may still run; CS is low */
#if FM1B_MIRROR
/* screen mirroring over USB (mirror.c): every blit and fill copied while a host watches */
static uint8_t mirror_on;
static void mirror_blit(uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint16_t *px);
static void mirror_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint16_t c);
#endif

static void lcd_spin(uint32_t n)
{
    for (volatile uint32_t i = 0; i < n; i++)
        ;
}

#if FM1B_SD
static void sd_bus_lend(void);     /* sd.c: a card transfer left open on SPI1 ended (an app's write: parked) */
#endif
#if FM1B_SD || FM1B_SD_WAKE
static void sd_wake(uint32_t lcd_baud);   /* sd_wake.c: a card in SD mode put in SPI mode, before the panel's traffic */
#endif

static void lcd_sync(void)          /* finish the running transfer (before touching its buffer) */
{
#if FM1B_SD
    sd_bus_lend();                 /* (every LCD access comes through here first: the bus is the panel's again) */
#endif
    if (!lcd_busy)
        return;
    fm1_lcd_wait();
    fm1_lcd_deselect();
    lcd_busy = 0;
}

static void lcd_cmd(uint8_t c)
{
    lcd_sync();
    fm1_lcd_send_cmd(c);
    fm1_lcd_wait();
    fm1_lcd_deselect();
#if FM1B_SD || FM1B_SD_WAKE
    fm1_sd_park();                 /* D/C high: the SD card is selected now, its DO (this line) idles high */
#endif
}

static void lcd_data(const void *p, uint32_t n)
{
    if (!n)
        return;                    /* SPI_CNT = 0 never completes */
    lcd_sync();
    fm1_lcd_send_data(p, n);
    lcd_busy = 1;                  /* completed by lcd_sync */
}

static void lcd_window(uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1)
{
    lcd_sync();
    lcd_small[0] = (uint8_t)(x0 >> 8);
    lcd_small[1] = (uint8_t)x0;
    lcd_small[2] = (uint8_t)(x1 >> 8);
    lcd_small[3] = (uint8_t)x1;
    lcd_cmd(0x2A);
    lcd_data(lcd_small, 4);
    lcd_small[4] = (uint8_t)(y0 >> 8);       /* own bytes: the x transfer may still read [0..3] */
    lcd_small[5] = (uint8_t)y0;
    lcd_small[6] = (uint8_t)(y1 >> 8);
    lcd_small[7] = (uint8_t)y1;
    lcd_cmd(0x2B);
    lcd_data(lcd_small + 4, 4);
    lcd_cmd(0x2C);
}

static uint16_t lcd_fillbuf[240];

static void lcd_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint16_t c)
{
    uint32_t i, n, k, sw = (uint16_t)((c >> 8) | (c << 8));
    if (!w || !h || x >= 240u || y >= 240u)
        return;
    if (x + w > 240u)
        w = 240u - x;
    if (y + h > 240u)
        h = 240u - y;
#if FM1B_MIRROR
    if (mirror_on)
        mirror_fill(x, y, w, h, c);
#endif
    lcd_sync();
    k = 240u / w * w;                       /* whole rows per transfer (narrow fills: one DMA) */
    for (i = 0; i < k; i++)
        lcd_fillbuf[i] = (uint16_t)sw;
    lcd_window(x, y, x + w - 1u, y + h - 1u);
    for (n = w * h; n; n -= k) {
        if (k > n)
            k = n;
        lcd_data(lcd_fillbuf, k * 2u);
    }
}

static void lcd_blit(uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint16_t *px)
{
    if (!w || !h)
        return;
    lcd_window(x, y, x + w - 1u, y + h - 1u);
    lcd_data(px, w * h * 2u);
#if FM1B_MIRROR
    if (mirror_on)
        mirror_blit(x, y, w, h, px);              /* (while the DMA sends it: both only read px) */
#endif
}

/* ST7789V init. Format: cmd, n, n data bytes; cmd 0x00 = wait (data byte: ~ms).
 * With lcd_panel (fm1.toml, on by default): M-VAVE's own setup, in the order its firmware sends it (zvenson/dinghy
 * docs/NEWER-FM1-SCREEN.md, from Jake Handy's h1 0.3.1): the ST7789V datasheet's registers at the values the panel is
 * driven with; without them VCOMS stays at the reset value 0x20 (the panel wants 0x18), GCTRL 0x35 (0x56), VRHS 0x0B
 * (0x1F) and the gamma at its default. The first FM-1s look the same either way (a VCOM off the panel's value shows as
 * flicker); the newer ones (the FM-1 / M-VAVE logo under the screen) show washed-out colours, no reds or a blank
 * screen without it.
 * Without lcd_panel: reset, then 16-bit colour, scan direction and IPS inversion; voltage and gamma at the defaults. */
static const uint8_t LCD_SEQ[] = {
    0x01, 0,                     /* SWRESET */
    0x00, 1, 150,
#if FM1B_LCD_PANEL
    0x28, 0,                     /* DISPOFF */
    0x00, 1, 100,
#endif
    0x11, 0,                     /* SLPOUT */
    0x00, 1, 120,
#if !FM1B_LCD_PANEL
    0x3A, 1, 0x55,               /* COLMOD: RGB565 */
    0x36, 1, 0x00,               /* MADCTL: top-left origin, RGB order */
    0x21, 0,                     /* INVON: IPS panel */
    0x13, 0,                     /* NORON */
#else
    0xB2, 5, 0x0C, 0x0C, 0x0C, 0x00, 0x33,   /* PORCTRL: porch */
    0xB7, 1, 0x56,                           /* GCTRL: VGH / VGL */
    0xBB, 1, 0x18,                           /* VCOMS */
    0xC0, 1, 0x2C,                           /* LCMCTRL */
    0xC2, 1, 0x01,                           /* VDVVRHEN */
    0xC3, 1, 0x1F,                           /* VRHS */
    0xC4, 1, 0x20,                           /* VDVS */
    0xC6, 1, 0x0F,                           /* FRCTRL2: 60 Hz */
    0xD0, 2, 0xA6, 0xA1,                     /* PWCTRL1 */
    0xE0, 14, 0xD0, 0x0D, 0x14, 0x0B, 0x0B, 0x07, 0x3A, 0x44, 0x50, 0x08, 0x13, 0x13, 0x2D, 0x32,   /* PVGAMCTRL */
    0xE1, 14, 0xD0, 0x0D, 0x14, 0x0B, 0x0B, 0x07, 0x3A, 0x44, 0x50, 0x08, 0x13, 0x13, 0x2D, 0x32,   /* NVGAMCTRL */
    0x36, 1, 0x00,                           /* MADCTL: top-left origin, RGB order */
    0x3A, 1, 0x55,                           /* COLMOD: RGB565 */
    0xE7, 1, 0x00,                           /* SPI2EN: one data line */
    0x51, 1, 0xFF,                           /* WRDISBV: full brightness */
    0x21, 0,                                 /* INVON: IPS panel */
    0x13, 0,                                 /* NORON */
#endif
};

static void lcd_init(void)
{
    uint32_t r, x;
    fm1_lcd_hw_init();
    lcd_spin(2000000u);
#if FM1B_SD || FM1B_SD_WAKE
    sd_wake(4u);                   /* (4: fm1_lcd_hw_init's clock for the set-up) */
#endif
    for (r = 0; r < sizeof LCD_SEQ; r += 2u + LCD_SEQ[r + 1u]) {
        if (LCD_SEQ[r] == 0x00u) {                       /* pseudo command: wait */
            lcd_spin(LCD_SEQ[r + 2u] * 25000u);          /* ~1 ms per unit (lcd_spin(3000000) ~ 120 ms) */
            continue;
        }
        lcd_cmd(LCD_SEQ[r]);
        for (x = 0; x < LCD_SEQ[r + 1u]; x++)
            lcd_small[x] = LCD_SEQ[r + 2u + x];
        if (LCD_SEQ[r + 1u])
            lcd_data(lcd_small, LCD_SEQ[r + 1u]);
    }
    fm1_lcd_baud(lcd_baud_run);
    lcd_fill(0, 0, 240, 240, 0);
    lcd_cmd(0x29);
}

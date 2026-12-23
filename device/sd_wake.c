/* SPDX-License-Identifier: MPL-2.0 */
/* Copyright (C) 2026 Charles Vestal */
/* An SD card on the panel's wires (the m-card) put in SPI mode before the panel's first command. Part of sd.c (fm1.toml
 * sd = true), or alone in a firmware that doesn't use the card (sd_wake = true): its panel traffic would leave the
 * card unreadable for the next firmware, which starts without the card losing power. */
#ifndef FM1B_SD_WAKE_C
#define FM1B_SD_WAKE_C
#if FM1B_CPU_396
#define SD_LSB_KHZ 66000u
#define SD_LSB_TOP 66000u
#elif defined(APP_CPU_396)                 /* (the clock the app's choice: the start's divider for the faster) */
#define SD_LSB_KHZ (plat_cpu_396() ? 66000u : 60000u)
#define SD_LSB_TOP 66000u
#else
#define SD_LSB_KHZ 60000u                  /* SPI1's source: LSB, 60 MHz at the stock 360 MHz */
#define SD_LSB_TOP 60000u
#endif
#define SD_BAUD_SLOW ((SD_LSB_TOP + 399u) / 400u - 1u)          /* 400 kHz at most: the start */
#define SD_R1_IDLE 0x01u

static uint8_t sd_crc7(const uint8_t *p, uint32_t n)   /* the commands' (x^7 + x^3 + 1), in bits 7..1 */
{
    uint32_t c = 0, i, b;
    for (i = 0; i < n; i++)
        for (b = 0x80u; b; b >>= 1) {
            c <<= 1;
            if ((c & 0x80u) ^ (p[i] & b ? 0x80u : 0u))
                c ^= 0x09u;
        }
    return (uint8_t)(c << 1 & 0xFEu);
}

/* Before the panel's first command (lcd.c lcd_init). A card still in SD mode from power-on reads its CMD line, which
 * is the panel's data line, whatever its CS says, so the panel's traffic reaches it as SD-mode commands; some cards
 * are then left refusing ACMD41 (0x05) until they lose power (m-bootloader#44). CMD0 with the card selected puts it in
 * SPI mode, where it hears only what it is selected for.
 * Then on to ready (CMD8, ACMD41 until it leaves idle), never left after CMD0 alone: a 32 GB card on a Micro SD board
 * answered CMD0 and, left idle, was silent about 5 ms later, to every CMD0 until it lost power (2026-12-16).
 * plat_ms stands still here (TIMER5 starts later), so nothing waits on it: every loop is bounded by its count, and
 * the commands go out without sd_cmd's wait for a busy card. With no card a few ms, no harm; sd_init starts the card
 * again later, as ever. Then SPI1 at the panel's set-up clock again (lcd_baud). */
#define SD_WAKE_TRIES 3000u                /* ACMD41s: about a second at 400 kHz, the most a card may take */
static uint8_t sd_wake_cmd(uint32_t c, uint32_t arg)   /* a command to the selected card: its R1 (0xFF: none) */
{
    uint8_t f[6] = {(uint8_t)(0x40u | c), (uint8_t)(arg >> 24), (uint8_t)(arg >> 16), (uint8_t)(arg >> 8), (uint8_t)arg, 0};
    uint8_t r = 0xFFu;
    uint32_t i;
    f[5] = (uint8_t)(sd_crc7(f, 5) | 1u);
    fm1_sd_xfer(0xFFu);
    for (i = 0; i < 6; i++)
        fm1_sd_xfer(f[i]);
    for (i = 0; i < 10 && (r = fm1_sd_xfer(0xFFu)) & 0x80u; i++)
        ;
    return r;
}

static void sd_wake(uint32_t lcd_baud)
{
    uint8_t r = 0xFFu;
    uint32_t i, hcs = 0;
    fm1_sd_open(SD_BAUD_SLOW);
    for (i = 0; i < 10; i++)
        fm1_sd_xfer(0xFFu);                /* >= 74 clocks, deselected */
    fm1_sd_select(1);
    for (i = 0; i < 4 && (r = sd_wake_cmd(0, 0)) != SD_R1_IDLE; i++)
        ;
    if (r == SD_R1_IDLE) {
        if (sd_wake_cmd(8u, 0x1AAu) == SD_R1_IDLE) {   /* (a version 2 card: high capacity asked for) */
            hcs = 1u << 30;
            for (i = 0; i < 4; i++)
                fm1_sd_xfer(0xFFu);
        }
        for (i = 0; i < SD_WAKE_TRIES && r == SD_R1_IDLE; i++) {
            r = sd_wake_cmd(55u, 0);
            if (r <= SD_R1_IDLE)
                r = sd_wake_cmd(41u, hcs);
            if (!(i & 63u))
                fm1_wdt_feed();
        }
    }
    fm1_sd_close(lcd_baud);
}
#endif

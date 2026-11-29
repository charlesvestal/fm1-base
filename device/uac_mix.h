/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* USB audio around one render block (main_fm1.c render_block; tests/uac_mix_test.c), in this order:
 *   1. the USB recording (usb_audio_in: uac_tap) takes the app's render alone, so recording the FM-1 never records
 *      the computer's own playback;
 *   2. the computer's audio (usb_audio_out: uac_play) is added for the speaker and headphones, at plat_usb_play_gain's
 *      level times MASTER's (the square of its position). uac_play runs at level 0 too: it still reads the ring, so its
 *      rate tracking stays locked and turning it up again starts in step;
 *   3. with USB AUDIO full (plat_usb_audio_full; the render came at 4096), MASTER for the speaker after the tap, over
 *      both: the computer's audio was added at plat_usb_play_gain's level alone, MASTER here, slid across the block
 *      from the last block's.
 * Routed (an app with APP_USB_ROUTE, plat_usb_audio_route on), the computer's audio is read before the render instead
 * (uac_route_in: at full level, plat_usb_play_gain not applied) and is the app's input; uac_mix is given route 1 and
 * adds none (the ring read once a block). The recording then takes the app's render, the computer's audio in it as the
 * app played it.
 * An app with APP_USB_CAPTURE gives the recording its own channels (app_usb_capture).
 * The includer has uac_tap and uac_play (bsp/chip/usb.c) when FELUCCA_UAC / FELUCCA_UAC_OUT are on. */
#ifndef FM1B_UAC_MIX_H
#define FM1B_UAC_MIX_H
#include <stdint.h>

/* the computer's audio as the app's input (plat_usb_audio_route): n stereo frames of it into in, 24-bit at full level
 * (as sent: plat_usb_play_gain is the platform mix's, not this), silence while it does not play */
static inline void uac_route_in(int32_t *in, uint32_t n)
{
#if FELUCCA_UAC_OUT
    (void)uac_play_take(in, n);
#else
    uint32_t i;
    for (i = 0; i < 2u * n; i++)
        in[i] = 0;
#endif
}

/* o: n stereo frames of the render (24-bit, as the I2S takes them; at 4096 when full, else at gain); gain: MASTER's gain
 * (APP_GAIN), put on after the tap when full; master: MASTER's position 0..4096; play_q12: the computer's audio's level,
 * 0 muted .. 4096 as sent; route: the app had the computer's audio as its input (plat_usb_audio_route), none added */
static inline void uac_mix(int32_t *o, uint32_t n, uint32_t gain, uint32_t master, int full, uint32_t play_q12,
                           int route)
{
#if FELUCCA_UAC
#ifdef APP_USB_CAPTURE
    if (uac_capturing())                            /* the USB audio input: the app's channels (0: silence) */
        uac_tap(app_usb_capture(o, n), n);
#else
    uac_tap(o, n);                                  /* the USB audio input: the app's output, before the computer's */
#endif
#endif
#if FELUCCA_UAC_OUT
    if (!route)                                     /* (routed: the app had it, plat_usb_audio_route) */
        uac_play(o, n, full ? play_q12 : (master * master >> 12) * play_q12 >> 12);   /* the computer's audio, at MASTER */
#else
    (void)master, (void)play_q12, (void)route;
#endif
    {   /* the speaker and headphones: MASTER after the tap, slid frame by frame from the last block's gain to this
         * one's (one gain a block stepped once a block while the pot turned: a zipper); the first block takes it */
        static float last = -1.0f;
        const float g = (float)gain * (1.0f / 4096.0f);
        if (full) {
            const float g0 = last < 0.0f ? g : last, d = (g - g0) / (float)n;
            uint32_t i;
            for (i = 0; i < n; i++) {
                const float gi = g0 + d * (float)(i + 1u);
                o[2u * i] = (int32_t)((float)o[2u * i] * gi);
                o[2u * i + 1u] = (int32_t)((float)o[2u * i + 1u] * gi);
            }
        }
        last = g;                                   /* (not full too: the app's render was at it) */
    }
}
#endif

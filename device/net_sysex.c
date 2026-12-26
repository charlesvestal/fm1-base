/* SPDX-License-Identifier: GPL-3.0-only OR MPL-2.0
 * Copyright (C) 2026 w0ts */
/* The app's SysEx over the Wi-Fi (the Wi-Fi remote's link, wifi_remote.c: fm1.toml wifi_remote = true, for an app with
 * APP_SYSEX): a computer on the same network talks to the app as over USB-MIDI, while the USB port is busy (a host
 * for a hub), unplugged, or plugged into another computer.
 *   in    a datagram from a paired peer holding one whole frame, F0 .. F7, that the platform does not take (wr_rx):
 *         the app's (app_sysex, main_fm1.c's loop, nx_route set meanwhile), one at a time, when no USB frame waits
 *   out   to the peer that asked last, while it asks after USB's last frame or no computer has the FM-1 on USB, and it
 *         was heard within WR_PEER_MS (nx_on, the Bluetooth remote's rule): plat_sysex_send and the streams
 *         (plat_sysex_begin / put / end, plat_fm1.c) go to it as a byte stream in datagrams of up to NX_OUT bytes (a
 *         frame may span several; the peer joins them and cuts at F0 / F7); plat_usb_session is the peer's session
 *         then, so the editor runs as for a computer
 *   lost  a datagram lost is a frame lost: the editor's requests are asked again
 * Main loop only (the own stack's rx runs in it). */
#pragma once

#define NX_IN 300u                             /* a request's bytes between F0 and F7 (the editor's are under 200) */
#define NX_OUT 512u                            /* a datagram's bytes at most (plat_net_udp_send's limit) */

static struct {
    uint32_t peer, n, out_n, session, seen, usb_seen;
    uint32_t in_frames, out_dgrams, drops, send_fail;
    uint8_t ready, route, have;
    uint8_t in[NX_IN];
    uint8_t out[NX_OUT];
} nx;

/* a paired peer's frame for the app (wifi_remote.c's receive callback), F0 .. F7 */
static void nx_in(uint32_t peer, const uint8_t *p, uint32_t n)
{
    if (n < 2u || n - 2u > NX_IN) {
        nx.drops++;
        return;
    }
    if (!nx.have || peer != nx.peer)
        nx.session++;                           /* (another peer: the editor's session starts again) */
    nx.peer = peer, nx.have = 1, nx.seen = fm1_ms | 1u;
    if (nx.ready) {                             /* (the last one not taken yet: this one is lost, asked again) */
        nx.drops++;
        return;
    }
    memcpy(nx.in, p + 1, n - 2u);
    nx.n = n - 2u;
    nx.ready = 1;
}

/* the replies go to the peer: while one of its frames is taken, and while it asked after USB's last frame (or no
 * computer is on USB) within WR_PEER_MS */
static int nx_on(void)
{
    if (nx.route)
        return 1;
    return nx.have && wr_live(nx.peer) && (int32_t)(fm1_ms - nx.seen) < (int32_t)WR_PEER_MS &&   /* (signed: seen may be 1 ms ahead) */
           (!(usb.config && !usb.suspended) || !nx.usb_seen || (int32_t)(nx.seen - nx.usb_seen) > 0);
}

static int nx_flush(void)
{
    int rc = 0;
    if (nx.out_n) {
        rc = wr_send(nx.peer, nx.out, nx.out_n);
        if (rc)
            nx.send_fail++;
        else
            nx.out_dgrams++;
    }
    nx.out_n = 0;
    return rc;
}

static int nx_out(const uint8_t *p, uint32_t n)
{
    int rc = 0;
    while (n) {
        uint32_t k = NX_OUT - nx.out_n < n ? NX_OUT - nx.out_n : n;
        memcpy(nx.out + nx.out_n, p, k);
        nx.out_n += k, p += k, n -= k;
        if (nx.out_n == NX_OUT && nx_flush())
            rc = -1;
    }
    return rc;
}

/* a frame from the peer for the app (main_fm1.c's loop), the bytes between F0 and F7; nx_done once handled */
static int nx_take(const uint8_t **p, uint32_t *n)
{
    if (!nx.ready)
        return 0;
    *p = nx.in;
    *n = nx.n;
    return 1;
}
static void nx_done(void)
{
    nx.ready = 0;
    nx.in_frames++;
}

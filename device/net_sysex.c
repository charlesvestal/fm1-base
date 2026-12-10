/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 w0ts */
/* The app's SysEx over the Wi-Fi (fm1.toml net_sysex = true, FM1B_NET_SYSEX; with the own Wi-Fi stack): a computer on
 * the same network talks to the app as over USB-MIDI, while the USB port is busy (a host for a hub) or unplugged.
 *   in    a UDP datagram to NX_PORT holding one whole frame, F0 .. F7 (to the FM-1's address or broadcast): the app's
 *         (app_sysex, main_fm1.c's loop), one at a time, when no USB frame waits; the sender becomes the peer
 *   out   while a peer was heard in the last NX_PEER_MS and no computer has the FM-1 on USB (nx_on): plat_sysex_send
 *         and the streams (plat_sysex_begin / put / end, plat_fm1.c) go to the peer as a byte stream in datagrams of up
 *         to NX_OUT bytes (a frame may span several; the peer joins them and cuts at F0 / F7); plat_usb_session is the
 *         peer's session then, so the editor and the mirror run as for a computer
 *   lost  a datagram lost is a frame lost: the editor's requests are asked again, the mirror sends its next frame
 * Main loop only (the own stack's rx runs in it). */
#pragma once

#define NX_PORT 21928u                         /* (UDP; any free port) */
#define NX_PEER_MS 10000u                      /* a peer heard this recently gets the replies */
#define NX_IN 300u                             /* a request's bytes between F0 and F7 (the editor's are under 200) */
#define NX_OUT 512u                            /* a datagram's bytes at most (plat_net_udp_send's limit) */

static struct {
    uint32_t ip, ms, n, out_n, session;
    uint32_t in_frames, out_dgrams, drops, send_fail;
    uint16_t port;
    uint8_t opened, ready;
    uint8_t in[NX_IN];
    uint8_t out[NX_OUT];
} nx;

static void nx_rx(void *ctx, uint32_t ip, uint16_t port, const uint8_t *p, uint32_t n, int64_t at_us)
{
    (void)ctx, (void)at_us;
    if (n < 2u || p[0] != 0xF0u || p[n - 1u] != 0xF7u || n - 2u > NX_IN) {
        nx.drops++;
        return;
    }
    if (ip != nx.ip || port != nx.port)
        nx.session++;                           /* (another peer: the editor's session starts again) */
    nx.ip = ip, nx.port = port, nx.ms = fm1_ms;
    if (nx.ready) {                             /* (the last one not taken yet: this one is lost, asked again) */
        nx.drops++;
        return;
    }
    memcpy(nx.in, p + 1, n - 2u);
    nx.n = n - 2u;
    nx.ready = 1;
}

/* main loop: the port opened once (it binds when the Wi-Fi gets an address) */
static void nx_poll(void)
{
    if (!nx.opened && plat_net_udp_open((uint16_t)NX_PORT, nx_rx, 0) == 0)
        nx.opened = 1;
}

/* the replies go to the peer: one heard lately, and no computer on USB (USB keeps them when it is there) */
static int nx_on(void) { return nx.ip && !usb.config && fm1_ms - nx.ms < NX_PEER_MS; }

static int nx_flush(void)
{
    int rc = 0;
    if (nx.out_n) {
        rc = plat_net_udp_send((uint16_t)NX_PORT, nx.ip, nx.port, nx.out, nx.out_n);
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

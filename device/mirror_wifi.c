/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Patrick Kellogg */
/* The screen mirror over Wi-Fi too (fm1.toml mirror = true with wifi = true, wifi_stack = "own"): the same viewer
 * protocol as over USB (mirror.c), carried in UDP. With wifi_ap = true the FM-1 is its own network (192.168.4.1): a
 * tablet, a phone or a laptop joins it and watches and plays the FM-1 with no cable; on a network joined it works the
 * same, at the FM-1's address there.
 *
 * The viewers: up to MW_VIEWERS (3) on Wi-Fi at once, each an address and port that asked (cmd 0x50 or 0x54) within
 * MW_VIEWER_MS, each sent every datagram; and while they watch, one on USB too (mr_from_usb: its frames into USB's
 * own ring as well, its hellos on the wire, its OFF stopping only its copy). With no Wi-Fi viewer, USB alone, as
 * before. A new viewer is another link (mr_link() another number): the whole screen again, for all.
 *
 *   in   UDP port MW_PORT: a datagram that is one request in the update's framing (F0 pack7(00 59 cmd ...) F7, as on
 *        USB) is kept by the receive callback (the main loop's) and handed, in mr_net_poll before mirror_step, to
 *        mirror_cmd / mirror_remote. Its source address and port are the viewer's from then on.
 *   out  everything the mirror sends goes, while the viewer is on Wi-Fi, into a byte ring the size of the USB one
 *        (mirror.c paces itself by MRQ), sent from mr_pump as datagrams of MW_DGRAM bytes to the viewer: a 16-bit
 *        number (little-endian, one more each datagram, so the viewer sees one lost), then the stream
 *        of F0..F7 frames cut where the datagram is full (a frame may span two); the viewer puts the stream back
 *        together. A datagram lost (a gap in the numbers): the viewer drops what it was putting together and asks
 *        for a refresh (cmd 0x50 op 2), since the rows in it are never sent again otherwise. Each viewer drops a
 *        number it has had (a datagram sent again to all after one viewer's send failed).
 *   MIDI a datagram of channel messages (a status 0x80..0xEF first) from a viewer: played as from USB (mw_midi), with
 *        16 places of the MIDI queue left for USB and the jack. A viewer quiet for 3 s: the app's panic (a note it
 *        held would never be released) and the remote's keys and buttons let go.
 *   1-byte datagrams are ignored: a computer sends them to keep its own Wi-Fi from dozing (a Mac misses everything
 *        sent to it while it dozes).
 *
 * Cost: MRQ + MW_DGRAM bytes of RAM, one of the app's four UDP ports. Nothing is sent until a request comes. */
#ifndef MW_PORT
#define MW_PORT 5959u                                 /* (59: the update's framing) */
#endif
#define MW_DGRAM 512u                                 /* plat_net_udp_send's most */
#ifndef MW_SENDS
#define MW_SENDS 8u                                   /* datagrams a pump at most: the radio's queue, the main loop's turn */
#endif
static uint8_t mw_q[MRQ];
static uint32_t mw_r, mw_w;                           /* main loop only (the UDP callback runs in it too) */
static uint8_t mw_dg[MW_DGRAM];
static uint16_t mw_seq;                               /* the datagrams' number */
static uint8_t mr_via_net;                            /* the viewer's link: 0 USB, 1 Wi-Fi (the last request's) */
static uint8_t mw_open;                               /* the port is open */
/* the viewers: several at once (a computer and a tablet), each sent every datagram; one is dropped once it hasn't
 * asked for MW_VIEWER_MS (they ask every few seconds). The same numbers to all: each drops what it has had */
#ifndef MW_VIEWERS
#define MW_VIEWERS 3u
#endif
#define MW_VIEWER_MS (2u * MR_TIMEOUT_MS)
static struct { uint32_t ip, heard; uint16_t port; } mw_v[MW_VIEWERS];   /* ip host order, 0 none */
static uint32_t mw_heard;                             /* plat_ms of the last request from any viewer on Wi-Fi */
static uint32_t mwn_viewers(void)                     /* the viewers still asking; the others forgotten */
{
    uint32_t i, n = 0;
    for (i = 0; i < MW_VIEWERS; i++)
        if (mw_v[i].ip && plat_ms() - mw_v[i].heard > MW_VIEWER_MS)
            mw_v[i].ip = 0;
        else if (mw_v[i].ip)
            n++;
    return n;
}
static int mwn_is_viewer(uint32_t ip)
{
    uint32_t i;
    for (i = 0; i < MW_VIEWERS; i++)
        if (mw_v[i].ip && mw_v[i].ip == ip)
            return 1;
    return 0;
}
static uint32_t mw_gen;                               /* viewers seen (another address or port): the link's number */
static uint8_t mw_req[24];                            /* one request for the main loop: F0 .. F7 */
static uint32_t mw_req_n, mw_req_ip;
static uint16_t mw_req_port;
static uint32_t mw_drops;                             /* datagrams the stack refused (for a debugger) */
static uint32_t mw_rxn, mw_okn, mw_sentn;              /* datagrams in, requests taken, datagrams sent (a debugger) */

/* a viewer on the cable too, while ones on Wi-Fi watch: the same frames into USB's own ring (felucca-bsp usb.c mr_q)
 * as well, its asks taken. One part that doesn't fit there is dropped for it (it asks for the whole screen now and then) */
static uint8_t mw_usb;
static uint32_t mw_usb_heard, mw_usb_lost;
static int mw_usb_live(void) { return mw_usb && plat_ms() - mw_usb_heard < MW_VIEWER_MS; }

static uint32_t mwn_free(void) { return MRQ - (mw_w - mw_r); }
static void mwn_put(const uint8_t *p, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++)
        mw_q[(mw_w + i) % MRQ] = p[i];
    mw_w += n;
    if (mw_usb_live() && usb.config && !usb.suspended) {
        uint32_t w = mr_w;
        if (MRQ - (w - mr_r) < n) {
            mw_usb_lost++;
            return;
        }
        for (i = 0; i < n; i++)
            mr_q[(w + i) % MRQ] = p[i];
        RING_PUBLISH();
        mr_w = w + n;
    }
}
static int mwn_up(void) { return plat_wifi_addr() && mwn_viewers(); }
static int mwn_link(void) { return mwn_up() ? (int)(0x20000000u | (mw_gen & 0x1FFFFFFFu)) : -1; }
static int mwn_busy(void) { return !mwn_up(); }
static void mwn_pump(void)
{
    static uint8_t polling;
    uint32_t k;
    if (!polling) {                                   /* the radio served while the mirror waits for room (mirror.c
                                                       * mr_send pumps up to MR_PUMP_MS): its receive queue would fill
                                                       * and the viewer's requests be dropped (measured: 188 in 10 s) */
        polling = 1;
        wifi_poll();
        polling = 0;
    }
    if (mw_usb_live())
        usb_mirror_pump();                            /* (the cable's copy) */
    for (k = 0; k < MW_SENDS && mw_r != mw_w && mwn_up(); k++) {
        uint32_t n = mw_w - mw_r, i;
        if (n > MW_DGRAM - 2u)
            n = MW_DGRAM - 2u;
        mw_dg[0] = (uint8_t)mw_seq;
        mw_dg[1] = (uint8_t)(mw_seq >> 8);
        for (i = 0; i < n; i++)
            mw_dg[2u + i] = mw_q[(mw_r + i) % MRQ];
        for (i = 0; i < MW_VIEWERS; i++)
            if (mw_v[i].ip && plat_net_udp_send(MW_PORT, mw_v[i].ip, mw_v[i].port, mw_dg, n + 2u) != 0) {
                mw_drops++;
                return;                               /* (no way there now: the next pump sends it to all again;
                                                       * those that had it drop the copy by its number) */
            }
        mw_seq++;
        mw_r += n;
        mw_sentn++;
    }
}
static int mwn_ctl_send(const uint8_t *p, uint32_t n)
{
    if (mwn_busy() || mwn_free() < n)
        return -1;
    if (mw_usb_live() && !sx_busy && SXQ - (so_w - so_r) >= (n + 2u) / 3u)
        (void)ota_wire_send(p, n);                    /* (the cable's viewer: its hellos too) */
    for (uint32_t i = 0; i < n; i++)
        mw_q[(mw_w + i) % MRQ] = p[i];
    mw_w += n;
    mwn_pump();
    return 0;
}

/* What Wi-Fi leaves free of midi_in_q (usb.c, MQ 64) for USB and the jack: a full queue sets midi_in_overflow, and
 * then no MIDI comes in at all (it is not cleared). Datagrams come many at once (an app's all-notes-off on 16
 * channels, its volume on 16): over the room, they are dropped, not queued */
#define MW_MIDI_ROOM 16u
static uint32_t mw_notes, mw_notes_lost;
static uint8_t mw_sounding;                           /* notes played from Wi-Fi since the last silence */               /* MIDI messages from Wi-Fi taken, and dropped (queue full) */

/* A datagram of MIDI channel messages (notes, controllers, bends: running status allowed; nothing else) from the
 * viewer: into midi_in_q beside USB's, as USB-MIDI packets from USB (source 1, cable 0), so the app plays them as it
 * plays a computer's on the cable. midi_enqueue's other callers are the TIMER5 ISR: the interrupts are held off for
 * each put. */
static void mw_midi(const uint8_t *p, uint32_t n)
{
    uint32_t i = 0, st = 0;
    while (i < n) {
        uint32_t b = p[i], need, f;
        int ok;
        if (b & 0x80u) {
            if (b >= 0xF0u)
                return;                             /* (system messages: not from here) */
            st = b;
            i++;
        }
        if (!st)
            return;
        need = (st & 0xE0u) == 0xC0u ? 1u : 2u;     /* Cx Dx: one data byte, else two */
        if (i + need > n || (p[i] & 0x80u) || (need == 2u && (p[i + 1u] & 0x80u)))
            return;
        if (mi_w - mi_r >= MQ - MW_MIDI_ROOM) {    /* (nearly full: dropped here; a full queue stops MIDI in) */
            mw_notes_lost++;
            i += need;
            continue;
        }
        f = irq_save();
#if FELUCCA_MIDI_STAMP
        midi_rx_t = fm1_ticks();                    /* (landed now: ep1_rx sets its own before each of its own) */
#endif
        ok = midi_enqueue((st >> 4) | st << 8 | (uint32_t)p[i] << 16 | (need == 2u ? (uint32_t)p[i + 1u] << 24 : 0u), 1u);
        irq_restore(f);
        if (ok) {
            mw_notes++;
            mw_sounding = 1;
        }
        else
            mw_notes_lost++;
        i += need;
    }
}

/* the UDP callback (the main loop): one request kept for mr_net_poll; MIDI played at once */
static void mw_rx(void *ctx, uint32_t ip, uint16_t port, const uint8_t *p, uint32_t n, int64_t at_us)
{
    uint32_t i;
    (void)ctx, (void)at_us;
    mw_rxn++;
    if (n && p[0] >= 0x80u && p[0] < 0xF0u) {
        if (mwn_is_viewer(ip))                      /* (a viewer's only: one that has asked for the screen) */
            mw_midi(p, n);
        return;
    }
    if (mw_req_n || n < 4u || n > sizeof mw_req || p[0] != 0xF0u || p[n - 1u] != 0xF7u)
        return;
    for (i = 0; i < n; i++)
        mw_req[i] = p[i];
    mw_req_ip = ip;
    mw_req_port = port;
    mw_req_n = n;
}

static uint32_t mw_usb_held;                          /* USB requests turned away meanwhile (a debugger) */
/* main_fm1.c usb_cmd: a mirror request came on USB. 1: taken, the viewer's link is USB from now; 0: a viewer on Wi-Fi
 * is watching (heard within MR_TIMEOUT_MS), it keeps the screen and the USB request goes unanswered (the computer on
 * the cable, often an app left open, would otherwise take the screen back at each of its requests, and the two
 * viewers take turns: measured, stalls of seconds). Once the Wi-Fi viewer stops or goes quiet, USB takes over. */
static int mr_from_usb(int op)
{
    if (mr_via_net && mirror_on && plat_ms() - mw_heard < MR_TIMEOUT_MS) {
        /* viewers on Wi-Fi watch: the cable's one watches too (its asks taken, the frames sent both ways); its OFF
         * only stops its own copy */
        mw_usb_held++;
        if (op == 0) {
            mw_usb = 0;
            return 0;
        }
        if (!mw_usb_live()) {
            mw_usb = 1;
            mw_gen++;                                 /* another viewer: the whole screen again */
            mw_r = mw_w;
        }
        mw_usb_heard = plat_ms();
        return 1;
    }
    mw_usb = 0;
    mr_via_net = 0;
    return 1;
}

/* the main loop, each pass, before mirror_step: the port once there is an address, a request from Wi-Fi */
static void mr_net_poll(void)
{
    uint8_t dec[16];
    uint32_t n, d, s = 0, i;
    if (!mw_open && plat_wifi_addr() && plat_net_udp_open(MW_PORT, mw_rx, 0) == 0)
        mw_open = 1;
    if (!plat_wifi_addr())
        mw_r = mw_w;                                  /* the network went: nothing left to send */
    /* notes played from Wi-Fi, and the viewer silent 3 s (it asks every second or so): gone, or out of reach, and a
     * note it holds would sound until its release came, which now never will. Everything off (the app's panic) */
    if (mw_sounding && plat_ms() - mw_heard > 3000u) {
        mw_sounding = 0;
        app_panic();
    }
    /* the same for the remote's keys and buttons held from Wi-Fi: let go (a release lost with the viewer) */
    if (mr_via_net && !mw_usb_live() && (mr_in.keys || mr_in.btn) && plat_ms() - mw_heard > 3000u)
        mr_in_letgo();
    n = mw_req_n;
    if (!n)
        return;
    d = ota_unpack7(mw_req + 1, n - 2u, dec, sizeof dec);
    mw_req_n = 0;
    if (d < 7u || d > sizeof dec || dec[0] != 0 || dec[1] != 0x59u || ota_rd24(dec + 3) + 7u != d)
        return;
    for (i = 6; i + 1u < d; i++)
        s += dec[i];
    if ((uint8_t)~s != dec[d - 1u] || !((d == 8u && dec[2] == MR_REQ) || (d == 12u && dec[2] == MR_REMOTE)))
        return;
    for (i = 0; i < MW_VIEWERS; i++)                  /* a viewer already: still here */
        if (mw_v[i].ip == mw_req_ip && mw_v[i].port == mw_req_port)
            break;
    if (i == MW_VIEWERS) {                            /* a new viewer: in a free place, or the longest quiet one's */
        uint32_t k = 0;
        (void)mwn_viewers();
        for (i = 0; i < MW_VIEWERS; i++) {
            if (!mw_v[i].ip) {
                k = i;
                break;
            }
            if (mw_v[i].heard - mw_v[k].heard > 0x80000000u)   /* (heard earlier than k's) */
                k = i;
        }
        i = k;
        mw_v[i].ip = mw_req_ip;
        mw_v[i].port = mw_req_port;
        mw_gen++;                                     /* another link: the whole screen again (for all: the new one
                                                       * has nothing yet) */
        mw_r = mw_w;
    }
    mw_v[i].heard = plat_ms();
    mr_via_net = 1;
    mw_okn++;
    mw_heard = plat_ms();
    if (dec[2] == MR_REQ)
        mirror_cmd(dec[6]);                           /* on, off, refresh: answered with a hello */
    else
        mirror_remote(dec + 6);                       /* the viewer's hands */
}

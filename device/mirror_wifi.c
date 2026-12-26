/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Patrick Kellogg */
/* The screen mirror over Wi-Fi too (fm1.toml wifi_remote = true with mirror = true: the Wi-Fi remote's link,
 * wifi_remote.c): the same viewer protocol as over USB (mirror.c), carried in UDP. With wifi_ap = true the FM-1 is its
 * own network (192.168.4.1): a tablet, a phone or a laptop joins it, pairs (the code on the FM-1's screen) and watches
 * and plays the FM-1 with no cable; on a network joined it works the same, at the FM-1's address there.
 *
 * The viewers: the paired peers that asked for the screen (cmd 0x50 or 0x54) within MW_VIEWER_MS, each sent every
 * datagram; and while they watch, one on USB too (mr_from_usb: its frames into USB's own ring as well, its hellos on
 * the wire, its OFF stopping only its copy). With no Wi-Fi viewer, USB alone, as before. A new viewer is another link
 * (mr_link() another number): the whole screen again, for all.
 *
 *   in   a request in the update's framing (F0 pack7(00 59 cmd ...) F7, as on USB), kept by wifi_remote.c's receive
 *        callback and handed, in mr_net_poll before mirror_step, to mirror_cmd / mirror_remote.
 *   out  everything the mirror sends goes, while a viewer is on Wi-Fi, into a byte ring the size of the USB one
 *        (mirror.c paces itself by MRQ), sent from mr_pump as datagrams of MW_DGRAM bytes to the viewers: a 16-bit
 *        number (little-endian, one more each datagram, so a viewer sees one lost), then the stream of F0..F7 frames
 *        cut where the datagram is full (a frame may span two); the viewer puts the stream back together. A datagram
 *        lost (a gap in the numbers): the viewer drops what it was putting together and asks for a refresh (cmd 0x50
 *        op 2), since the rows in it are never sent again otherwise. Each viewer drops a number it has had (a
 *        datagram sent again to all after one viewer's send failed).
 *   MIDI from a viewer, and the 3 s silence panic: wifi_remote.c's.
 *
 * Cost: MRQ + MW_DGRAM bytes of RAM. Nothing is sent until a request comes. */
#define MW_DGRAM 512u                                 /* plat_net_udp_send's most */
#ifndef MW_SENDS
#define MW_SENDS 8u                                   /* datagrams a pump at most: the radio's queue, the main loop's turn */
#endif
#define MW_VIEWER_MS (2u * MR_TIMEOUT_MS)             /* a viewer still watching: asked this recently */
static uint8_t mw_q[MRQ];
static uint32_t mw_r, mw_w;                           /* main loop only (the UDP callback runs in it too) */
static uint8_t mw_dg[MW_DGRAM];
static uint16_t mw_seq;                               /* the datagrams' number */
static uint8_t mr_via_net;                            /* the viewer's link: 0 USB, 1 Wi-Fi (the last request's) */
/* the viewers: the paired peers (wifi_remote.c) that asked lately, several at once (a computer and a tablet), each
 * sent every datagram. The same numbers to all: each drops what it has had */
static uint32_t mw_heard;                             /* plat_ms of the last request from any viewer on Wi-Fi */
static int mwn_viewer(uint32_t i) { return wr_p[i].ip && wr_p[i].view && (int32_t)(plat_ms() - wr_p[i].view) <= (int32_t)MW_VIEWER_MS; }
static uint32_t mwn_viewers(void)
{
    uint32_t i, n = 0;
    for (i = 0; i < WR_PEERS; i++)
        n += (uint32_t)mwn_viewer(i);
    return n;
}
static uint32_t mw_gen;                               /* viewers seen: the link's number */
static uint32_t mw_drops;                             /* datagrams the stack refused (for a debugger) */
static uint32_t mw_okn, mw_sentn;                     /* requests taken, datagrams sent (a debugger) */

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
        for (i = 0; i < WR_PEERS; i++)
            if (mwn_viewer(i) && wr_send(i, mw_dg, n + 2u) != 0) {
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

/* the main loop, each pass, before mirror_step: a request from Wi-Fi (wr_poll ran earlier in the pass) */
static void mr_net_poll(void)
{
    uint8_t dec[16];
    uint32_t n, d, i;
    if (!plat_wifi_addr())
        mw_r = mw_w;                                  /* the network went: nothing left to send */
    /* the remote's keys and buttons held from Wi-Fi: let go once the viewers are silent 3 s (a release lost with them) */
    if (mr_via_net && !mw_usb_live() && (mr_in.keys || mr_in.btn) && plat_ms() - mw_heard > 3000u)
        mr_in_letgo();
    n = wr.req_n;
    if (!n)
        return;
    d = wr_decode(wr.req, n, dec, sizeof dec);
    wr.req_n = 0;
    i = wr.req_peer;
    if (!((d == 8u && dec[2] == MR_REQ) || (d == 12u && dec[2] == MR_REMOTE)) || !wr_p[i].ip)
        return;
    if (!mwn_viewer(i)) {                             /* a new viewer: another link, the whole screen again (for all:
                                                       * the new one has nothing yet) */
        mw_gen++;
        mw_r = mw_w;
    }
    wr_p[i].view = plat_ms() | 1u;
    mr_via_net = 1;
    mw_okn++;
    mw_heard = plat_ms();
    if (dec[2] == MR_REQ)
        mirror_cmd(dec[6]);                           /* on, off, refresh: answered with a hello */
    else
        mirror_remote(dec + 6);                       /* the viewer's hands */
}

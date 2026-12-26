/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Patrick Kellogg */
/* The Wi-Fi remote (fm1.toml wifi_remote = true: FM1B_WIFI_REMOTE, with wifi = true and wifi_stack = "own"; off by
 * default): what a computer sends the FM-1 over USB-MIDI, carried in UDP on one port, so a tablet, a phone or a laptop
 * on the same network (or on the FM-1's own, wifi_ap = true) works it with no cable. One link for all of it:
 *   the screen mirror   its requests (cmd 0x50, 0x54) and its frames back (mirror_wifi.c, with mirror = true)
 *   the app's SysEx     a frame the platform does not take goes to the app (APP_SYSEX), its replies and streams
 *                       back (net_sysex.c)
 *   MIDI                channel messages played as a computer's on the cable
 *
 * Who: one list of peers (an address and its last port), up to WR_PEERS. A peer is taken only once paired: a datagram
 * from an address not on the list shows a code on the FM-1's screen (WR_CODE_MS, four digits, new each time) and is
 * answered with a pairing frame asking for it; the peer sends the code back (cmd WR_PAIR, below) and is on the list
 * until the FM-1 powers off. Until then nothing it sends is used. Three wrong codes: a new code. A peer heard within
 * WR_PEER_MS is live (it gets the mirror's frames, the app's replies); one quiet longer is still paired.
 *
 * When USB takes over: each answer goes back over the link its question came on (as the Bluetooth remote's,
 * ble_remote.h): the app's replies to whichever asked last, USB or a peer; the mirror to the viewers that asked, USB's
 * beside them (mirror_wifi.c).
 *
 *   in   UDP port WR_PORT, from a paired peer:
 *          1 byte        ignored (a computer sends them to keep its own Wi-Fi awake), the peer still heard
 *          0x80..0xEF .. MIDI channel messages (running status allowed)
 *          F0 .. F7      in the update's framing (F0 pack7(00 59 cmd len24 body ~sum8(body)) F7) with cmd 0x50 or
 *                        0x54: the mirror's (wr_req, mirror_wifi.c); anything else: the app's (net_sysex.c)
 *        from any address: F0 pack7(00 59 WR_PAIR 2 code_lo code_hi ~sum) F7, the code shown
 *   out  WR_PAIR answers, body 1 byte: 0 waiting: hold PLAY on the FM-1, or send the code shown; 1 paired; 2 wrong
 *        code (a new one is shown after three). The mirror's and the app's own, as their files say.
 *
 * Pairing needs no reading: while a device waits, the FM-1 says "WI-FI: HOLD PLAY" (and its code under it), and the
 * FM-1's own PLAY held 2 s lets that device in (wr_play, from plat_buttons: the panel's button only, never a
 * remote's). A press shorter than that is the app's as always: a stray datagram (a broadcast, another viewer on a
 * club's Wi-Fi) can't take the transport mid-set, and a device is never let in by a press made for the music.
 * The code is the other way in, for an app that asks for it.
 *
 * An app whose PLAY held means something already (Optimist: the TEMPO page) owns the gesture: it defines
 * APP_WIFI_ADMIT (app.h), PLAY is then never watched here, the FM-1 says "WI-FI: DEVICE WAITING" instead, and the app
 * lets the device in from its own UI (a Wi-Fi page) with plat_wifi_remote_admit() (plat_wifi_remote_waiting() says
 * one waits). Without APP_WIFI_ADMIT the app can still call them. A hold counts only if it began once the device
 * was waiting (one begun before, for the music or for the password, lets nobody in: let go and hold again), and
 * after letting a device in PLAY is let go before it can let in another.
 *
 * How to join the FM-1's own network (wifi_ap: only while it is the access point, never when it has joined another
 * network): its name and password are shown only when asked, by PLAY held 2 s with nobody waiting or by the app
 * (plat_wifi_remote_show_join), for 30 s, never over a paired device's screen. Nothing is shown at power-on.
 *
 * Cost (all of it only with the option): this file, one of the app's four UDP ports. Nothing is sent until a peer
 * speaks. Main loop only (the own stack's receive callback runs in it). */
#define WR_PORT 5959u                                 /* (59: the update's framing) */
#ifndef WR_PEERS
#define WR_PEERS 4u                                   /* paired peers remembered (the oldest heard makes room) */
#endif
#define WR_PEER_MS 12000u                             /* a peer heard this recently is live (the mirror asks every few seconds) */
#define WR_CODE_MS 60000u                             /* a pairing code shown this long */
#define WR_PAIR 0x58u                                 /* the pairing command (after the mirror's 0x50..0x57) */
#define WR_REQ_MAX 24u                                /* a mirror request's wire bytes at most (cmd 0x54: 19) */

static struct wr_peer { uint32_t ip, heard, view; uint16_t port; } wr_p[WR_PEERS];   /* ip host order, 0 none;
                                                       * view: plat_ms of its last mirror request (mirror_wifi.c) */
static struct {
    uint8_t open, sounding;
    uint8_t req[WR_REQ_MAX];                          /* one mirror request for the main loop (mr_net_poll) */
    uint32_t req_n, req_peer;
    uint32_t code_ip, code_until, code_try;           /* the pairing under way: its address, until when (plat_ms) */
    uint32_t code_since;                              /* (when it began waiting: a PLAY hold must begin after) */
    uint16_t code_port;                               /* (its port: the answer when PLAY lets it in) */
    uint32_t play_since;                              /* PLAY held since (plat_ms) while a device waits ... */
    uint8_t play_down;                                /* ... when this is 1; 2: a hold used or void, let go first */
    volatile uint8_t play_held;                       /* a whole hold, for wr_poll to act on ... */
    volatile uint32_t play_ip;                        /* ... for the device that waited then (0: nobody waited) */
    uint16_t code;                                    /* the code shown, 0..9999 */
    uint8_t code_tries, code_shown;
    uint32_t code_drawn, asked;                       /* the last time it was drawn; the last answer asking for it */
    uint32_t pw_until;                                /* the network's name and password on the screen until (plat_ms) */
    uint32_t rx, refused, notes, notes_lost;          /* (for a debugger) */
} wr;

static int wr_live(uint32_t i) { return wr_p[i].ip && plat_ms() - wr_p[i].heard < WR_PEER_MS; }
static int wr_find(uint32_t ip)
{
    for (uint32_t i = 0; i < WR_PEERS; i++)
        if (wr_p[i].ip && wr_p[i].ip == ip)
            return (int)i;
    return -1;
}
static int wr_send(uint32_t i, const uint8_t *p, uint32_t n)
{
    return wr_p[i].ip ? plat_net_udp_send(WR_PORT, wr_p[i].ip, wr_p[i].port, p, n) : -1;
}

/* a WR_PAIR answer (one status byte) to an address */
static void wr_pair_answer(uint32_t ip, uint16_t port, uint8_t status)
{
    uint8_t m[8] = {0, 0x59u, WR_PAIR, 1, 0, 0, status, (uint8_t)~status}, w[12];
    uint32_t acc = 0, nb = 0, o = 1;
    w[0] = 0xF0u;
    for (uint32_t i = 0; i < sizeof m; i++) {         /* (8-to-7, LSB first: the update's framing) */
        acc |= (uint32_t)m[i] << nb;
        for (nb += 8u; nb >= 7u; nb -= 7u, acc >>= 7)
            w[o++] = (uint8_t)(acc & 0x7Fu);
    }
    if (nb)
        w[o++] = (uint8_t)(acc & 0x7Fu);
    w[o++] = 0xF7u;
    (void)plat_net_udp_send(WR_PORT, ip, port, w, o);
}

/* a new pairing code, shown for WR_CODE_MS for this address */
static void wr_new_code(uint32_t ip)
{
    uint8_t r[2];
    own_rand(r, 2);
    wr.code = (uint16_t)(((uint32_t)r[0] | (uint32_t)r[1] << 8) % 10000u);
    wr.code_since = plat_ms();                        /* (before the two that say a device waits: wr_play reads them) */
    wr.code_ip = ip;
    wr.code_until = plat_ms() + WR_CODE_MS;
    wr.code_tries = 0;
    wr.code_drawn = plat_ms() - 1000u;
}
static int wr_code_on(void) { return wr.code_ip && (int32_t)(wr.code_until - plat_ms()) > 0; }

/* a datagram's frame in the update's framing: its decoded bytes (at most max) when the header and the sum hold, else 0 */
static uint32_t wr_decode(const uint8_t *p, uint32_t n, uint8_t *dec, uint32_t max)
{
    uint32_t d, s = 0;
    if (n < 4u || n > WR_REQ_MAX || p[0] != 0xF0u || p[n - 1u] != 0xF7u)
        return 0;
    d = ota_unpack7(p + 1, n - 2u, dec, max);
    if (d < 7u || d > max || dec[0] != 0 || dec[1] != 0x59u || ota_rd24(dec + 3) + 7u != d)
        return 0;
    for (uint32_t i = 6; i + 1u < d; i++)
        s += dec[i];
    return (uint8_t)~s == dec[d - 1u] ? d : 0;
}

/* a pairing attempt: the code from this address. 1 paired */
/* the device waiting let in: a place among the peers, the code off the screen, the answer */
static void wr_admit(uint32_t ip, uint16_t port)
{
    uint32_t k = 0;
    for (uint32_t i = 0; i < WR_PEERS; i++) {         /* a free place, or the one heard longest ago */
        if (!wr_p[i].ip) {
            k = i;
            break;
        }
        if (wr_p[i].heard - wr_p[k].heard > 0x80000000u)
            k = i;
    }
    wr_p[k].ip = ip, wr_p[k].port = port, wr_p[k].heard = plat_ms(), wr_p[k].view = 0;
    wr.code_ip = 0;                                   /* (the code goes from the screen: wr_poll) */
    wr_pair_answer(ip, port, 1);
    wr.pw_until = plat_ms();                          /* (in: the password off the screen) */
}

/* How to join the FM-1's own network shown for ms: only with wifi_ap, while the FM-1 is the access point */
#define WR_PW_MS 30000u                               /* the name and password shown this long when asked */
#define WR_BOX_MS 100u                                /* the code or the name and password drawn again this often: the app
                                                         draws over them (its keys lit by a note) and they must not stay hidden */
static void wr_show_join(uint32_t ms)
{
#if FM1B_WIFI_AP
    if (plat_wifi_ap_state() == WIFI_AP_UP)
        wr.pw_until = plat_ms() + ms;
#else
    (void)ms;
#endif
}
void plat_wifi_remote_show_join(void) { wr_show_join(WR_PW_MS); }

/* The FM-1's own PLAY (plat_buttons, the panel's: never a remote's), down or not, polled: held WR_PLAY_HOLD_MS while
 * a device waits, the hold begun after it began waiting, it lets that device in; held as long with nobody waiting, how
 * to join the network is shown. PLAY itself is always the app's: a short press works as ever, and a hold is what the
 * app sees of a held button. It only notes the hold, wr_poll does the rest (an app may read its buttons in an
 * interrupt, and the network is the main loop's). Returns 0 (kept for its caller) */
#define WR_PLAY_HOLD_MS 2000u
static int wr_play(int down)
{
    if (!down) {
        wr.play_down = 0;
        return 0;
    }
    if (!wr.play_down) {
        wr.play_down = 1;
        wr.play_since = plat_ms();
    }
    if (wr.play_down != 1)                            /* (a hold used, or begun before the device asked: let go first) */
        return 0;
    if (wr_code_on() && (int32_t)(wr.play_since - wr.code_since) < 0) {
        wr.play_down = 2;                             /* begun before the device was waiting: it lets nobody in */
        return 0;
    }
    if (plat_ms() - wr.play_since < WR_PLAY_HOLD_MS)
        return 0;
    wr.play_down = 2;                                 /* (once a hold) */
    wr.play_ip = wr_code_on() ? wr.code_ip : 0u;
    wr.play_held = 1;
    return 0;
}
static void wr_play_do(void)                          /* the main loop: what a whole hold asked for */
{
    uint32_t ip = wr.play_ip;
    if (!wr.play_held)
        return;
    wr.play_held = 0;
    if (!ip)
        wr_show_join(WR_PW_MS);                       /* nobody waiting: the network's name and password */
    else if (wr_code_on() && wr.code_ip == ip)        /* (still that device) */
        wr_admit(ip, wr.code_port);
}

/* the app's way in (APP_WIFI_ADMIT, or any app): a device waits; let it in (1 done, 0 none waiting) */
int plat_wifi_remote_waiting(void) { return wr_code_on(); }
int plat_wifi_remote_admit(void)
{
    if (!wr_code_on())
        return 0;
    wr_admit(wr.code_ip, wr.code_port);
    return 1;
}

static int wr_pair(uint32_t ip, uint16_t port, const uint8_t *dec)
{
    if (!wr_code_on() || ip != wr.code_ip)
        return 0;
    if ((int32_t)(plat_ms() - wr.code_try) < 1000 && wr.code_try)   /* (one try a second: four digits don't stand guessing) */
        return 0;
    wr.code_try = plat_ms();
    if (((uint32_t)dec[6] | (uint32_t)dec[7] << 8) != wr.code) {
        if (++wr.code_tries >= 3u)
            wr_new_code(ip);
        wr_pair_answer(ip, port, 2);
        return 0;
    }
    wr_admit(ip, port);
    return 1;
}

/* What Wi-Fi leaves free of midi_in_q (usb.c, MQ 64) for USB and the jack: a full queue sets midi_in_overflow, and
 * then no MIDI comes in at all (it is not cleared). Datagrams come many at once (an app's all-notes-off on 16
 * channels, its volume on 16): over the room, they are dropped, not queued */
#define WR_MIDI_ROOM 16u
/* A datagram of MIDI channel messages (notes, controllers, bends: running status allowed; nothing else): into
 * midi_in_q beside USB's, as USB-MIDI packets from USB (source 1, cable 0), so the app plays them as it plays a
 * computer's on the cable. midi_enqueue's other callers are the TIMER5 ISR: the interrupts are held off for each put. */
static void wr_midi(const uint8_t *p, uint32_t n)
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
        if (mi_w - mi_r >= MQ - WR_MIDI_ROOM) {     /* (nearly full: dropped here; a full queue stops MIDI in) */
            wr.notes_lost++;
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
            wr.notes++;
            wr.sounding = 1;
        }
        else
            wr.notes_lost++;
        i += need;
    }
}

/* the console's remote (F0 7D 4C 43 op ... F7: the keys and buttons held, main_fm1.c), as USB's and Bluetooth's take
 * it: an app that reads its keys' velocity by touch plays the console's keys, not the mirror remote's (fm1-base#105).
 * wr_lc: its answer stays off USB (the peer doesn't wait for one) */
static int remote_frame(const uint8_t *p, uint32_t n);
static uint8_t wr_lc;

#ifdef APP_SYSEX
static void nx_in(uint32_t peer, const uint8_t *p, uint32_t n);   /* the app's frame, F0 .. F7 (net_sysex.c) */
#endif

/* the UDP callback (the main loop) */
static void wr_rx(void *ctx, uint32_t ip, uint16_t port, const uint8_t *p, uint32_t n, int64_t at_us)
{
    uint8_t dec[16];
    uint32_t d;
    int i = wr_find(ip);
    (void)ctx, (void)at_us;
    wr.rx++;
    d = wr_decode(p, n, dec, sizeof dec);
    if (d == 9u && dec[2] == WR_PAIR) {
        (void)wr_pair(ip, port, dec);
        return;
    }
    if (i < 0) {                                      /* not paired: a code on the screen, the peer asked for it */
        wr.refused++;
        if (!wr_code_on())                            /* (one pairing at a time: another address waits its turn) */
            wr_new_code(ip);
        if (wr.code_ip == ip)
            wr.code_port = port;                      /* (its latest: PLAY's answer goes there) */
        if (wr.code_ip == ip && (!wr.asked || (int32_t)(plat_ms() - wr.asked) >= 1000)) {
            wr.asked = plat_ms();
            wr_pair_answer(ip, port, 0);
        }
        return;
    }
    wr_p[i].port = port;                              /* (its last port: a restarted app has another) */
    wr_p[i].heard = plat_ms();
    if (n < 2u)
        return;                                       /* (a keep-awake byte) */
    if (p[0] >= 0x80u && p[0] < 0xF0u) {
        wr_midi(p, n);
        return;
    }
    if (p[0] != 0xF0u || p[n - 1u] != 0xF7u)
        return;
    if (n >= 6u && p[1] == 0x7Du && p[2] == 0x4Cu && p[3] == 0x43u) {   /* the console's remote, as on the cable */
        wr_lc = 1;
        (void)remote_frame(p + 1, n - 2u);
        wr_lc = 0;
        return;
    }
    if (d && (dec[2] == 0x50u || dec[2] == 0x54u)) {  /* the mirror's (MR_REQ, MR_REMOTE: mirror.c) */
        if (!wr.req_n) {
            for (uint32_t k = 0; k < n; k++)
                wr.req[k] = p[k];
            wr.req_n = n;
            wr.req_peer = (uint32_t)i;
        }
        return;
    }
#ifdef APP_SYSEX
    nx_in((uint32_t)i, p, n);
#endif
}

/* the name and password shown: asked for (PLAY held, the app), the FM-1 still the access point, no device paired */
static int wr_pw_on(void)
{
#if FM1B_WIFI_AP
    if ((int32_t)(wr.pw_until - plat_ms()) <= 0 || plat_wifi_ap_state() != WIFI_AP_UP)
        return 0;
#else
    return 0;
#endif
    for (uint32_t i = 0; i < WR_PEERS; i++)
        if (wr_live(i))
            return 0;
    return 1;
}

/* the main loop, each pass: the port once there is an address; the code on the screen; a silent peer's notes */
static void wr_poll(void)
{
    static const char digits[] = "0123456789";
    if (!wr.open && plat_wifi_addr() && plat_net_udp_open(WR_PORT, wr_rx, 0) == 0)
        wr.open = 1;
    wr_play_do();
    if (wr_code_on()) {                               /* drawn again and again: the app draws over it */
        if (plat_ms() - wr.code_drawn >= WR_BOX_MS) {
            char t[] = "OR CODE 0000";
            uint32_t hs = (uint32_t)sys_h(SYS_S), hb = (uint32_t)sys_h(SYS_B);
            t[8] = digits[wr.code / 1000u], t[9] = digits[wr.code / 100u % 10u];
            t[10] = digits[wr.code / 10u % 10u], t[11] = digits[wr.code % 10u];
#ifdef APP_WIFI_ADMIT
            sys_box(0, 240u - hs - hb - 8u, 240, SYS_B, "WI-FI: DEVICE WAITING", C_WHITE, 1);   /* (the app's way in) */
#else
            sys_box(0, 240u - hs - hb - 8u, 240, SYS_B, "WI-FI: HOLD PLAY", C_WHITE, 1);
#endif
            sys_box(0, 240u - hs - 4u, 240, SYS_S, t, C_GRAY, 1);
            wr.code_drawn = plat_ms();
            wr.code_shown = 1;
        }
#if FM1B_WIFI_AP
    } else if (wr_pw_on()) {                          /* how to join: the network's name and its password */
        if (plat_ms() - wr.code_drawn >= WR_BOX_MS) {
            char n[48] = "WI-FI ", k[32] = "PASSWORD ";
            char key[PLAT_WIFI_AP_KEY_MAX];
            uint32_t hs = (uint32_t)sys_h(SYS_S), hb = (uint32_t)sys_h(SYS_B);
            (void)plat_wifi_ap_name(n + 6);
            if (plat_wifi_ap_default_key(key))
                for (uint32_t i = 0; key[i] && i < PLAT_WIFI_AP_KEY_MAX; i++)
                    k[9u + i] = key[i], k[10u + i] = 0;       /* (after "PASSWORD ") */
            else
                for (uint32_t i = 0; i < sizeof "THE ONE YOU SET"; i++)
                    k[9u + i] = "THE ONE YOU SET"[i];
            memset(key, 0, sizeof key);
            sys_box(0, 240u - hs - hb - 8u, 240, SYS_B, n, C_WHITE, 1);
            sys_box(0, 240u - hs - 4u, 240, SYS_B, k, C_WHITE, 1);
            wr.code_drawn = plat_ms();
            wr.code_shown = 1;
        }
#endif
    } else if (wr.code_shown) {                       /* paired, or the time is up: the app's screen back */
        wr.code_shown = 0;
        wr.code_ip = 0;
#ifdef APP_REDRAW
        app_redraw();
#endif
    }
    /* notes played from Wi-Fi, and every peer silent 3 s (they ask every second or so): gone, or out of reach, and a
     * note one holds would sound until its release came, which now never will. Everything off (the app's panic) */
    if (wr.sounding) {
        uint32_t i, quiet = 1;
        for (i = 0; i < WR_PEERS; i++)
            if (wr_p[i].ip && plat_ms() - wr_p[i].heard <= 3000u)
                quiet = 0;
        if (quiet) {
            wr.sounding = 0;
            app_panic();
        }
    }
}

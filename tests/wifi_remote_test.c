/* SPDX-License-Identifier: MPL-2.0 */
/* device/wifi_remote.c on the host: an address not paired is refused and a code shown, its answer asks for the code; a
 * wrong code answered 2, one try a second, three wrong ones give a new code; another address waits its turn; the right
 * code pairs (answer 1) and the code leaves the screen; then a paired peer's MIDI is played, the mirror's request kept
 * for the mirror, anything else handed to the app; a code times out; a fifth peer takes the place of the one heard
 * longest ago; notes from Wi-Fi silenced once every peer is quiet 3 s. How to join the network: nothing at power-on,
 * shown when PLAY is held or the app asks, only while the FM-1 is the access point (and never with FM1B_WIFI_AP 0:
 * the build without wifi_ap). A PLAY hold begun before a device asked lets nobody in. The platform is stubbed below. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* the platform, as much of it as the link uses */
static uint32_t now = 1000, wifi_addr = 0xC0A80401u, opened, panics, redraws, draws;
static uint32_t plat_ms(void) { return now; }
static uint32_t plat_wifi_addr(void) { return wifi_addr; }
#ifndef FM1B_WIFI_AP
#define FM1B_WIFI_AP 1
#endif
#if FM1B_WIFI_AP                                      /* (without wifi_ap these are not defined: never used then) */
#define PLAT_WIFI_AP_KEY_MAX 13u
enum { WIFI_AP_OFF, WIFI_AP_NOKEY, WIFI_AP_STARTING, WIFI_AP_UP, WIFI_AP_FAILED, WIFI_AP_STOPPED };
static int ap_state = WIFI_AP_UP;
static int plat_wifi_ap_state(void) { return ap_state; }
static int plat_wifi_ap_name(char *n) { strcpy(n, "FM1-0B65"); return 8; }
static int plat_wifi_ap_default_key(char *out) { strcpy(out, "12345678"); return 1; }
#endif
typedef void (*rx_fn)(void *, uint32_t, uint16_t, const uint8_t *, uint32_t, int64_t);
static rx_fn rx;
static int plat_net_udp_open(uint16_t port, rx_fn f, void *ctx) { (void)ctx; assert(port == 5959u); rx = f; opened++; return 0; }
static uint8_t sent[64];
static uint32_t sent_n, sent_ip, sends;
static int plat_net_udp_send(uint16_t port, uint32_t ip, uint16_t to, const uint8_t *p, uint32_t n)
{
    (void)port, (void)to;
    assert(n <= sizeof sent);
    memcpy(sent, p, n);
    sent_n = n, sent_ip = ip, sends++;
    return 0;
}
static uint8_t rnd = 7;
static void own_rand(uint8_t *p, uint8_t n) { while (n--) *p++ = rnd += 101u; }
enum { SYS_S, SYS_B, SYS_BIG };
#define C_WHITE 0xFFFFu
#define C_GRAY 0x8410u
static char shown[32];
static int32_t sys_h(int face) { (void)face; return 16; }
static void sys_box(uint32_t x, uint32_t y, uint32_t w, int face, const char *s, uint16_t c, int align)
{
    (void)x, (void)y, (void)w, (void)face, (void)c, (void)align;
    snprintf(shown, sizeof shown, "%s", s);
    draws++;
}
static uint32_t ota_unpack7(const uint8_t *in, uint32_t n, uint8_t *out, uint32_t max)   /* (felucca-bsp ota.c's) */
{
    uint32_t acc = 0, nb = 0, o = 0;
    while (n--) {
        acc |= (uint32_t)(*in++ & 0x7Fu) << nb;
        nb += 7u;
        if (nb >= 8u) {
            if (o < max)
                out[o] = (uint8_t)acc;
            o++;
            acc >>= 8;
            nb -= 8u;
        }
    }
    return o;
}
static uint32_t ota_rd24(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16; }
#define MQ 64u
static uint32_t mi_w, mi_r, midi[64];
static int midi_enqueue(uint32_t pkt, uint32_t src) { (void)src; midi[mi_w++ % 64u] = pkt; return 1; }
static uint32_t irq_save(void) { return 0; }
static void irq_restore(uint32_t f) { (void)f; }
static void app_panic(void) { panics++; }
#define APP_REDRAW
static void app_redraw(void) { redraws++; }
#define APP_SYSEX
static uint32_t app_frames, app_peer;
static void nx_in(uint32_t peer, const uint8_t *p, uint32_t n) { (void)p, (void)n; app_frames++; app_peer = peer; }

static uint32_t lc_frames, lc_keys;                  /* main_fm1.c's console remote: what the Wi-Fi handed it */
static int remote_frame(const uint8_t *p, uint32_t n)
{
    if (n >= 8u && p[0] == 0x7Du && p[1] == 0x4Cu && p[2] == 0x43u && p[3] == 2u)
        lc_keys = (uint32_t)p[4] | (uint32_t)p[5] << 7 | (uint32_t)p[6] << 14 | (uint32_t)p[7] << 21;
    lc_frames++;
    return 1;
}
#include "../device/wifi_remote.c"

/* a frame in the update's framing: F0 pack7(00 59 cmd len24 body ~sum) F7 -> its wire bytes */
static uint32_t frame(uint8_t cmd, const uint8_t *body, uint32_t n, uint8_t *w)
{
    uint8_t m[40];
    uint32_t i, s = 0, acc = 0, nb = 0, o = 1;
    m[0] = 0, m[1] = 0x59u, m[2] = cmd, m[3] = (uint8_t)n, m[4] = 0, m[5] = 0;
    for (i = 0; i < n; i++)
        s += m[6 + i] = body[i];
    m[6 + n] = (uint8_t)~s;
    w[0] = 0xF0u;
    for (i = 0; i < 7u + n; i++) {
        acc |= (uint32_t)m[i] << nb;
        for (nb += 8u; nb >= 7u; nb -= 7u, acc >>= 7)
            w[o++] = (uint8_t)(acc & 0x7Fu);
    }
    if (nb)
        w[o++] = (uint8_t)(acc & 0x7Fu);
    w[o++] = 0xF7u;
    return o;
}
static int answer(void)                                  /* the status of the last WR_PAIR answer sent, -1 none */
{
    uint8_t d[16];
    uint32_t n = wr_decode(sent, sent_n, d, sizeof d);
    return n == 8u && d[2] == WR_PAIR ? d[6] : -1;
}
static void pair_try(uint32_t ip, uint32_t code)
{
    uint8_t w[24], b[2] = {(uint8_t)code, (uint8_t)(code >> 8)};
    rx(0, ip, 4000, w, frame(WR_PAIR, b, 2, w), 0);
}
static const uint8_t note[] = {0x90, 60, 100};

int main(void)
{
    const uint32_t A = 0xC0A80402u, B = 0xC0A80403u, C = 0xC0A80404u;
    uint8_t w[24], one = 1;
    uint32_t code, i;
    /* power-on: nothing shown (the app's screen stays), whatever the network */
    wr_poll();
    assert(opened == 1 && rx && !wr_pw_on());
    now += 500; wr_poll();
    now += 60000; wr_poll();
    assert(draws == 0 && !wr.code_shown);
#if FM1B_WIFI_AP
    /* PLAY held 2 s with nobody waiting: the name and password for 30 s */
    wr_play(1); now += WR_PLAY_HOLD_MS; wr_play(1);
    assert(!wr_pw_on());                                 /* (noted only: the main loop does it) */
    wr_poll();
    assert(wr_pw_on());
    now += 500; wr_poll();
    assert(!strcmp(shown, "PASSWORD 12345678"));
    wr_play(0);
    now += WR_PW_MS; wr_poll();
    assert(!wr_pw_on() && !wr.code_shown);
    /* the app asks: shown too */
    plat_wifi_remote_show_join();
    now += 500; wr_poll();
    assert(wr_pw_on() && !strcmp(shown, "PASSWORD 12345678"));
    now += WR_PW_MS; wr_poll();
    assert(!wr_pw_on() && !wr.code_shown);
    /* the FM-1 joined another network (not the access point): asked by PLAY or by the app, nothing shown */
    ap_state = WIFI_AP_OFF, draws = 0;
    wr_play(1); now += WR_PLAY_HOLD_MS; wr_play(1); wr_play(0);
    plat_wifi_remote_show_join();
    now += 500; wr_poll();
    assert(!wr_pw_on() && draws == 0);
    /* shown, then the access point stops: gone */
    ap_state = WIFI_AP_UP;
    plat_wifi_remote_show_join();
    now += 500; wr_poll();
    assert(wr_pw_on() && wr.code_shown);
    ap_state = WIFI_AP_OFF;
    now += 500; wr_poll();
    assert(!wr_pw_on() && !wr.code_shown);
    ap_state = WIFI_AP_UP;
#else
    /* the build without wifi_ap: asked by PLAY or by the app, nothing shown */
    wr_play(1); now += WR_PLAY_HOLD_MS; wr_play(1); wr_play(0);
    plat_wifi_remote_show_join();
    now += 500; wr_poll();
    assert(!wr_pw_on() && draws == 0);
#endif
    draws = 0, redraws = 0;
    /* not paired: refused, a code shown, asked for */
    rx(0, A, 4000, note, sizeof note, 0);
    assert(mi_w == 0 && wr.refused == 1 && wr_code_on() && wr.code_ip == A && sent_ip == A && answer() == 0);
    wr_poll();
    code = wr.code;
    assert(draws == 2 && !strncmp(shown, "OR CODE ", 8) && (uint32_t)(shown[8] - '0') * 1000u + (uint32_t)(shown[9] - '0') * 100u +
           (uint32_t)(shown[10] - '0') * 10u + (uint32_t)(shown[11] - '0') == code);
    /* another address meanwhile: no code of its own, no answer */
    sends = 0;
    rx(0, B, 4000, note, sizeof note, 0);
    assert(wr.code_ip == A && wr.code == code && sends == 0);
    /* wrong codes: answered 2, one a second; the third gives a new code */
    now += 1000;
    pair_try(A, (code + 1) % 10000u);
    assert(answer() == 2 && wr_find(A) < 0);
    sends = 0;
    pair_try(A, code);                                   /* (too soon: not even looked at) */
    assert(sends == 0 && wr_find(A) < 0);
    now += 1000, pair_try(A, (code + 2) % 10000u);
    now += 1000, pair_try(A, (code + 3) % 10000u);
    assert(answer() == 2 && wr.code_tries == 0 && wr_code_on());
    code = wr.code;
    /* the right code: paired, the code leaves the screen, the app's screen back */
    now += 1000, pair_try(A, code);
    assert(answer() == 1 && wr_find(A) == 0 && !wr_code_on());
    wr_poll();
    assert(redraws == 1 && !wr.code_shown);
    /* a paired peer: MIDI played, the mirror's request kept, the app's frame handed on, a keep-awake byte heard */
    rx(0, A, 4001, note, sizeof note, 0);
    assert(mi_w == 1 && midi[0] == (0x9u | 0x90u << 8 | 60u << 16 | 100u << 24) && wr_p[0].port == 4001);
    rx(0, A, 4001, w, frame(0x50u, &one, 1, w), 0);
    assert(wr.req_n && wr.req_peer == 0);
    {
        static const uint8_t f[] = {0xF0, 0x7D, 0x01, 0x02, 0xF7};
        rx(0, A, 4001, f, sizeof f, 0);
        assert(app_frames == 1 && app_peer == 0);
    }
    {   /* the console's remote (the keys held, with their velocity): to main_fm1.c's handler, not the app's */
        static const uint8_t lc[] = {0xF0, 0x7D, 0x4C, 0x43, 0x02, 0x20, 0x00, 0x00, 0x00, 0xF7};
        rx(0, A, 4001, lc, sizeof lc, 0);
        assert(lc_frames == 1 && lc_keys == 0x20u && app_frames == 1 && !wr_lc);
    }
    now += 5000;
    rx(0, A, 4001, &one, 1, 0);
    assert(wr_p[0].heard == now && wr_live(0));
    /* every peer quiet 3 s after notes: the app's panic, once */
    now += 3001;
    wr_poll();
    assert(panics == 1 && !wr.sounding);
    wr_poll();
    assert(panics == 1);
    /* a code times out: gone from the screen, the address still not paired */
    rx(0, B, 4000, note, sizeof note, 0);
    assert(wr_code_on() && wr.code_ip == B);
    wr_poll();
    now += WR_CODE_MS + 1u;
    wr_poll();
    assert(!wr_code_on() && redraws == 2 && wr_find(B) < 0);
    /* PLAY held 2 s on the FM-1 lets the device waiting in; a short press doesn't, and PLAY is always the app's */
    assert(wr_play(1) == 0 && wr_play(0) == 0);          /* (no device waiting: PLAY is the app's) */
    now += 2000;
    rx(0, B, 4002, note, sizeof note, 0);
    assert(wr_code_on() && wr.code_ip == B && answer() == 0);
    wr_poll();
    assert(!strncmp(shown, "OR CODE ", 8) && wr.code_shown);
    assert(wr_play(1) == 0);                             /* a press: the app's, and nobody let in */
    now += 500;
    assert(wr_play(1) == 0 && wr_play(0) == 0 && wr_code_on() && wr_find(B) < 0);   /* (let go at half a second) */
    now += 100;
    assert(wr_play(1) == 0);                             /* held again: the 2 s start again */
    now += 1999;
    assert(wr_play(1) == 0 && wr_code_on());
    now += 1;
    i = sends;
    assert(wr_play(1) == 0 && sends == i && wr_code_on() && wr_find(B) < 0);   /* noted: nothing sent from wr_play (an
                                                          * app may read its buttons in an interrupt) */
    wr_poll();
    assert(answer() == 1 && sent_ip == B && wr_find(B) >= 0 && wr_p[wr_find(B)].port == 4002 && !wr_code_on());
    assert(wr_play(1) == 0 && wr_play(0) == 0);          /* (in: PLAY goes on being the app's) */
    wr_poll();
    assert(redraws == 3);
    {   /* a hold begun before a device asked lets nobody in, however long; let go and held again, it does */
        const uint32_t D = 0xC0A80405u, E = 0xC0A80406u;
        now += 2000;
        assert(wr_play(1) == 0);                         /* held, nobody waiting */
        now += 500;
        rx(0, D, 4004, note, sizeof note, 0);            /* a device asks meanwhile */
        assert(wr_code_on() && wr.code_ip == D);
        now += 10;
        assert(wr_play(1) == 0);
        now += 5000;
        assert(wr_play(1) == 0 && wr_code_on() && wr_find(D) < 0);   /* still held, 5.5 s: not let in */
        assert(wr_play(0) == 0);
        now += 100;
        assert(wr_play(1) == 0);                         /* held again, now that it waits */
        now += WR_PLAY_HOLD_MS;
        assert(wr_play(1) == 0);
        wr_poll();
        assert(wr_find(D) >= 0 && !wr_code_on());
        /* still held: a second device asking now is not let in by that hold */
        now += 10;
        rx(0, E, 4005, note, sizeof note, 0);
        assert(wr_code_on() && wr.code_ip == E);
        now += 5000;
        assert(wr_play(1) == 0 && wr_find(E) < 0 && wr_code_on());
        assert(wr_play(0) == 0);
        now += 100;
        assert(wr_play(1) == 0);
        now += WR_PLAY_HOLD_MS;
        assert(wr_play(1) == 0);
        wr_new_code(D);                                  /* another device took its place before the main loop came */
        wr_poll();
        assert(wr_find(E) < 0 && wr_code_on() && wr.code_ip == D);   /* the hold was for E: D is not let in */
        wr_new_code(E);
        now += 10;
        assert(wr_play(0) == 0 && wr_play(1) == 0);
        now += WR_PLAY_HOLD_MS;
        assert(wr_play(1) == 0);
        wr_poll();
        assert(wr_find(E) >= 0);
        assert(wr_play(0) == 0);
        wr_poll();
    }
    /* the app's own way in (APP_WIFI_ADMIT): nobody waiting, nothing; a device waiting, let in */
    assert(!plat_wifi_remote_waiting() && plat_wifi_remote_admit() == 0);
    now += 2000;
    rx(0, C, 4003, note, sizeof note, 0);
    assert(plat_wifi_remote_waiting() && wr_find(C) < 0);
    assert(plat_wifi_remote_admit() == 1 && answer() == 1 && sent_ip == C && wr_find(C) >= 0 && !plat_wifi_remote_waiting());
    wr_poll();
    /* four peers: a fifth takes the place of the one heard longest ago */
    for (i = 0; i < 4u; i++) {
        uint32_t ip = 0xC0A80410u + i;
        now += 2000;
        rx(0, ip, 4000, note, sizeof note, 0);
        now += 1000;
        pair_try(ip, wr.code);
        assert(answer() == 1);
    }
    assert(wr_find(A) < 0 && wr_find(0xC0A80410u) >= 0 && wr_find(0xC0A80413u) >= 0);
    /* a device paired: PLAY held asks for the password, but it isn't shown over a paired device's screen */
    wr_play(0); wr_play(1); now += WR_PLAY_HOLD_MS; wr_play(1); wr_play(0);
    wr_poll();
    assert(!wr_pw_on());
    printf("wifi_remote: ok\n");
    return 0;
}

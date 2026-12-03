/* SPDX-License-Identifier: GPL-3.0-only OR MPL-2.0 */
/* Copyright (C) 2026 w0ts; in fm1-base: tests/wifi/run.sh */
/* The USB network's service in device/wifi_own.c (usb_net, un_*), on the host: its USB adapter the stand-in in wifi_own.c
 * (un_fake: the computer's link, a block from it, the last frame to it), the radio host/wifi_fake's.
 *   Wi-Fi OFF: no service until the computer's link is up; then the IP layer on the cable alone at MODE JANK's address,
 *   nothing on the air; the computer's ARP for it answered from mac_l, its ping answered, from a block of two datagrams
 *   MODE JANK: once its air is up the same address, the cable joined to the air: the computer's Link multicast goes out on
 *   the air from the radio's MAC, a unit's Link multicast heard on the air reaches the computer, the IP layer's own
 *   Link multicast goes both ways
 *   MODE AUTO (a station), the router leg NOT up: the cable carries nothing; the computer's link down: no service; plat_usb_net's states
 *   the legs (-DFM1B_LINK: the three-leg join, docs/netsplit.md decision 1): a station with its router leg up (faked: the join is
 *   wifi_start_test's), then USB ETH alone, + JANK, JANK alone, each switch off: ONE Link node with an address on each leg, the
 *   router's in the endpoint it sends there; a Link peer on the router, one on the group's air and the computer on the cable
 *   (three nodes of lk_*, their datagrams carried over the real paths) all end in the FM-1's one session and follow its tempo
 * Exit status: the number of failed checks. */
#include <stdio.h>
#include <string.h>
#include "plat.h"

/* ---- the platform, as wifi_own.c uses it (tests/wifi/wifi_start_test.c's) */
static uint32_t ms;
uint32_t plat_ms(void) { return ms; }
uint32_t plat_ticks24(void) { return ms * 24000u; }
static const uint8_t UID[16] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xF1, 0x02};
const uint8_t *plat_chip_uid(void) { return UID; }
enum { OBJ_WIFI = 2 };
int plat_store_load(uint32_t obj, void *dst, uint32_t max) { (void)obj, (void)dst, (void)max; return -1; }
int plat_store_save(uint32_t obj, const void *src, uint32_t len) { (void)obj, (void)src, (void)len; return 0; }
static int bt_state = BLE_OFF;
int plat_ble_state(void) { return bt_state; }
int plat_ble_radio(void) { return bt_state; }
void plat_ble_start(void) { bt_state = BLE_READY; }
#include "../../device/wifi_own.c"

static int fails, checks;
static void check(int ok, const char *what)
{
    checks++;
    if (!ok) {
        fails++;
        printf("FAIL: %s\n", what);
    }
}
static void run(uint32_t n_ms)                    /* the main loop: a pass every millisecond */
{
    uint32_t i;
    for (i = 0; i < n_ms; i++) {
        ms++;
        if (wl.joined)
            wl.t_heard = ms;                  /* (a faked join: the AP is "heard" every millisecond) */
        wifi_poll();
    }
}

/* ---- the air: what the radio sent, and a frame to hear */
static uint8_t air_last[700];
static uint32_t air_n, air_len;
static struct {
    uint8_t w, d[640];
    uint32_t n;
} afq[24];                                        /* every frame the radio sent since the last net_step(): its WCID (8: the group's), the frame */
static uint32_t af_n;
static int on_air(const uint8_t *frame, uint32_t len, uint32_t wcid, uint32_t ack)
{
    (void)ack;
    if (af_n < sizeof afq / sizeof *afq && len <= sizeof afq[0].d) {
        afq[af_n].w = (uint8_t)wcid;
        afq[af_n].n = len;
        memcpy(afq[af_n].d, frame, len);
        af_n++;
    }
    air_n++;
    air_len = len < sizeof air_last ? len : sizeof air_last;
    memcpy(air_last, frame, air_len);
    return 0;
}
static uint8_t heard[700];
static uint32_t heard_n;
static int32_t hear(uint32_t *buf, uint32_t max)  /* the RX DMA's layout: length word (big endian), RXWI, the frame */
{
    uint8_t *b = (uint8_t *)buf;
    uint32_t n = FM1_WIFI_RXWI + heard_n;
    if (!heard_n || n > max)
        return 0;
    b[0] = (uint8_t)(n >> 24), b[1] = (uint8_t)(n >> 16), b[2] = (uint8_t)(n >> 8), b[3] = (uint8_t)n;
    memset(b + 4, 0, FM1_WIFI_RXWI);
    b[4 + 2] = (uint8_t)heard_n;
    b[4 + 3] = (uint8_t)(heard_n >> 8 & 0x0Fu);
    b[4 + 8] = (uint8_t)(int8_t)-50;
    memcpy(b + 4 + FM1_WIFI_RXWI, heard, heard_n);
    heard_n = 0;
    return (int32_t)n;
}

/* ---- the computer's frames */
static const uint8_t BCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
static const uint8_t LINKG[6] = {0x01, 0x00, 0x5E, 0x4C, 0x4E, 0x4B};
static const uint8_t PEER[6] = {0x02, 0x99, 0x88, 0x77, 0x66, 0x55};
#define COMP_IP 0xA9FE1415u
#define PEER_IP 0xA9FE1E1Fu
#define LINK_IP 0xE04C4E4Bu
static void t16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void t32(uint8_t *p, uint32_t v) { t16(p, v >> 16); t16(p + 2, v & 0xFFFFu); }
static uint32_t e_arp(uint8_t *e, uint32_t tip)
{
    memcpy(e, BCAST, 6);
    memcpy(e + 6, un.hub.mac, 6);
    t16(e + 12, 0x0806);
    t16(e + 14, 1), t16(e + 16, 0x0800), e[18] = 6, e[19] = 4, t16(e + 20, 1);
    memcpy(e + 22, un.hub.mac, 6);
    t32(e + 28, COMP_IP);
    memset(e + 32, 0, 6);
    t32(e + 38, tip);
    return 42;
}
static uint32_t e_ip(uint8_t *e, const uint8_t *dst, const uint8_t *src, uint32_t sip, uint32_t dip, uint32_t proto,
                     const uint8_t *pl, uint32_t n)
{
    uint8_t *p = e + 14;
    memcpy(e, dst, 6);
    memcpy(e + 6, src, 6);
    t16(e + 12, 0x0800);
    memset(p, 0, 20);
    p[0] = 0x45, p[8] = 64, p[9] = (uint8_t)proto;
    t16(p + 2, 20 + n);
    t32(p + 12, sip);
    t32(p + 16, dip);
    t16(p + 10, ip_chksum(p, 20));
    memcpy(p + 20, pl, n);
    return 34 + n;
}
static uint32_t e_link(uint8_t *e, const uint8_t *src, uint32_t sip)   /* a Link discovery multicast */
{
    uint8_t u[16] = {0x9C, 0x40, 0x51, 0x48, 0, 16, 0, 0, '_', 'a', 's', 'd', 'p', '_', 'v', 1};
    return e_ip(e, LINKG, src, sip, LINK_IP, 17, u, sizeof u);
}
static uint32_t un_dot(const uint8_t *e, uint32_t n)   /* the frame as a unit of the group sends it, into heard */
{
    static uint16_t seq;
    memset(heard, 0, 24);
    heard[0] = 0x08;
    memcpy(heard + 4, e, 6);
    memcpy(heard + 10, e + 6, 6);
    memcpy(heard + 16, jnk.n.bssid, 6);
    seq++;
    heard[22] = (uint8_t)(seq << 4), heard[23] = (uint8_t)(seq >> 4);
    memcpy(heard + 24, (const uint8_t[]){0xAA, 0xAA, 0x03, 0, 0, 0}, 6);
    memcpy(heard + 30, e + 12, 2);
    memcpy(heard + 32, e + 14, n - 14);
    return 32 + n - 14;
}
static uint8_t blk[2048];
static void computer_sends(const uint8_t *e, uint32_t n)
{
    un_fake.rx_n = ncm_ntb_one(blk, sizeof blk, 1, e, n);
    un_fake.rx = blk;
}
static void computer_sends2(const uint8_t *a, uint32_t an, const uint8_t *b, uint32_t bn)   /* two datagrams, one block */
{
    uint32_t off_b = (NCM_OUT_HDR + 4u + an + 3u) & ~3u, total = off_b + bn;
    memset(blk, 0, sizeof blk);
    memcpy(blk, "NCMH", 4), ncm_wr16(blk + 4, 12), ncm_wr16(blk + 8, total), ncm_wr16(blk + 10, 12);
    memcpy(blk + 12, "NCM0", 4), ncm_wr16(blk + 16, 20), ncm_wr16(blk + 18, 0);
    ncm_wr16(blk + 20, NCM_OUT_HDR + 4u), ncm_wr16(blk + 22, an);
    ncm_wr16(blk + 24, off_b), ncm_wr16(blk + 26, bn);
    memcpy(blk + NCM_OUT_HDR + 4u, a, an);
    memcpy(blk + off_b, b, bn);
    un_fake.rx = blk;
    un_fake.rx_n = total;
}


/* ---- the legs: three Link nodes (lk_*) as the peers on the router, on the group's air and on the cable */
#define PR_IP 0xC0A8014Du                         /* the router's peer: 192.168.1.77 */
#define RT_IP 0xC0A80132u                         /* the FM-1 on the router: 192.168.1.50 */
static const uint8_t PRMAC[6] = {0x02, 0x77, 0x66, 0x55, 0x44, 0x33};
struct lpeer {
    struct lk_node k;
    uint32_t ip;
    uint32_t out_n;                               /* datagrams it sent, waiting to be carried: dst ip, data */
    struct {
        uint32_t ip, n;
        uint8_t d[200];
    } out[16];
};
static int lp_send(void *ctx, uint32_t ip, uint16_t port, const uint8_t *d, uint32_t n)
{
    struct lpeer *p = ctx;
    (void)port;
    if (p->out_n < 16u && n <= sizeof p->out[0].d) {
        p->out[p->out_n].ip = ip;
        p->out[p->out_n].n = n;
        memcpy(p->out[p->out_n].d, d, n);
        p->out_n++;
    }
    return 0;
}
static void lp_start(struct lpeer *p, uint32_t ip, uint32_t seed, int32_t mpb)
{
    struct lk_cfg c;
    memset(p, 0, sizeof *p);
    c.ip = 0, c.port = LK_MCAST_PORT, c.send = lp_send, c.ctx = p;
    lk_init(&p->k, &c, seed, mpb);
    lk_enable(&p->k, 1, (int64_t)ms * 1000);
    lk_set_addr(&p->k, ip, LK_MCAST_PORT);
    p->ip = ip;
    p->out_n = 0;
}
static const uint8_t *udp_of(const uint8_t *f, uint32_t n, int eth, uint32_t *dip, uint32_t *sip, uint32_t *dn)
{
    static const uint8_t SNAP[8] = {0xAA, 0xAA, 0x03, 0, 0, 0, 0x08, 0};
    uint32_t o = 0, ihl, i;
    const uint8_t *ip;
    if (eth) {
        if (n < 14u + 28u || f[12] != 8 || f[13])
            return 0;
        o = 14;
    } else {
        for (i = 24; i + 8u < n && i < 40u; i++)
            if (!memcmp(f + i, SNAP, 8)) {
                o = i + 8u;
                break;
            }
        if (!o)
            return 0;
    }
    ip = f + o;
    if (o + 28u > n || (ip[0] >> 4) != 4 || ip[9] != 17)
        return 0;
    ihl = (uint32_t)(ip[0] & 15u) * 4u;
    *sip = (uint32_t)ip[12] << 24 | (uint32_t)ip[13] << 16 | (uint32_t)ip[14] << 8 | ip[15];
    *dip = (uint32_t)ip[16] << 24 | (uint32_t)ip[17] << 16 | (uint32_t)ip[18] << 8 | ip[19];
    if (ip[ihl + 2] != (LK_MCAST_PORT >> 8) || ip[ihl + 3] != (LK_MCAST_PORT & 255u))
        return 0;
    *dn = (uint32_t)(ip[ihl + 4] << 8 | ip[ihl + 5]) - 8u;
    return ip + ihl + 8u;
}
static struct lpeer PR, PG, PC;                   /* the router's, the group's, the computer's */
static uint8_t in_cable[8][700], in_air[8][700];
static uint32_t in_cable_n[8], in_air_n[8], in_cable_k, in_air_k, in_cable_w, in_air_w;
static void queue_in(uint8_t (*q)[700], uint32_t *len, uint32_t *w, const uint8_t *e, uint32_t n)
{
    if (*w < 8u && n <= 700u) {
        memcpy(q[*w], e, n);
        len[*w] = n;
        (*w)++;
    }
}
static uint32_t pr_heard_ip, pg_heard_ip, pc_heard_ip;   /* the address each peer last heard the FM-1 at */
static uint32_t n_w1, n_w8;                       /* frames of the router leg / the group's the FM-1 sent */
static uint32_t mep_of(const uint8_t *d, uint32_t n)
{
    return n >= 14u && !memcmp(d + n - 14u, "mep4", 4) ? (uint32_t)d[n - 6u] << 24 | (uint32_t)d[n - 5u] << 16 | (uint32_t)d[n - 4u] << 8 | d[n - 3u] : 0u;
}
static uint32_t pr_mep, pg_mep, pc_mep;           /* ... the endpoint address in what each peer last heard */
static uint8_t carry_e[700];
static void carry_in(struct lpeer *p, int cable)  /* the peer's datagrams to the FM-1, over the real path (the router's: its socket) */
{
    uint32_t k, n;
    uint8_t u8[8 + 200];
    for (k = 0; k < p->out_n; k++) {
        if (!cable && p == &PR) {
            own_udp_rx(0, own_us(), p->ip, LK_MCAST_PORT, p->out[k].ip, LK_MCAST_PORT, p->out[k].d, p->out[k].n);
            continue;
        }
        t16(u8, LK_MCAST_PORT), t16(u8 + 2, LK_MCAST_PORT), t16(u8 + 4, 8 + p->out[k].n), t16(u8 + 6, 0);
        memcpy(u8 + 8, p->out[k].d, p->out[k].n);
        if (cable) {
            n = e_ip(carry_e, p->out[k].ip == LINK_IP ? LINKG : un.hub.mac_l, un.hub.mac, p->ip, p->out[k].ip, 17, u8, 8 + p->out[k].n);
            queue_in(in_cable, in_cable_n, &in_cable_w, carry_e, n);
        } else {
            n = e_ip(carry_e, p->out[k].ip == LINK_IP ? LINKG : un.hub.mac, PEER, p->ip, p->out[k].ip, 17, u8, 8 + p->out[k].n);
            queue_in(in_air, in_air_n, &in_air_w, carry_e, n);
        }
    }
    p->out_n = 0;
}
/* one millisecond of the little network: the FM-1's frames to the peers they are for, the peers' datagrams to the FM-1 */
static void net_step(void)
{
    uint32_t i, dip, sip, dn;
    int64_t now;
    const uint8_t *d;
    run(1);
    now = (int64_t)ms * 1000;
    for (i = 0; i < af_n; i++) {                  /* the radio's frames: WCID 1 the router leg's, 8 the group's */
        d = udp_of(afq[i].d, afq[i].n, 0, &dip, &sip, &dn);
        if (!d)
            continue;
        if (afq[i].w == 8u) {
            n_w8++;
            if (dip == LINK_IP || dip == PG.ip) {
                pg_heard_ip = sip, pg_mep = mep_of(d, dn) ? mep_of(d, dn) : pg_mep;
                lk_rx(&PG.k, now, sip, LK_MCAST_PORT, d, dn);
            }
        } else {
            n_w1++;
            if (dip == LINK_IP || dip == PR.ip) {
                pr_heard_ip = sip, pr_mep = mep_of(d, dn) ? mep_of(d, dn) : pr_mep;
                lk_rx(&PR.k, now, sip, LK_MCAST_PORT, d, dn);
            }
        }
    }
    af_n = 0;
    if (un_fake.tx_n) {                           /* the cable: the computer's */
        d = udp_of(un_fake.tx, un_fake.tx_n, 1, &dip, &sip, &dn);
        if (d && (dip == LINK_IP || dip == PC.ip)) {
            pc_heard_ip = sip, pc_mep = mep_of(d, dn) ? mep_of(d, dn) : pc_mep;
            lk_rx(&PC.k, now, sip, LK_MCAST_PORT, d, dn);
        }
        un_fake.tx_n = 0;
    }
    lk_poll(&PR.k, now), lk_poll(&PG.k, now), lk_poll(&PC.k, now);
    carry_in(&PR, 0), carry_in(&PG, 0), carry_in(&PC, 1);
    if (!heard_n && in_air_k < in_air_w) {
        heard_n = un_dot(in_air[in_air_k], in_air_n[in_air_k]);
        in_air_k++;
        if (in_air_k == in_air_w)
            in_air_k = in_air_w = 0;
    }
    if (!un_fake.rx_n && in_cable_k < in_cable_w) {
        computer_sends(in_cable[in_cable_k], in_cable_n[in_cable_k]);
        in_cable_k++;
        if (in_cable_k == in_cable_w)
            in_cable_k = in_cable_w = 0;
    }
}
static void net_run(uint32_t n_ms)
{
    uint32_t i;
    for (i = 0; i < n_ms; i++)
        net_step();
}
static void fake_join(void)                       /* the station "joined": the router leg up at RT_IP, as wifi_start_test's join leaves it */
{
    static const uint8_t BSS[6] = {0x02, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE};
    own_mac(wl.sta.mac);
    memcpy(wl.sta.bssid, BSS, 6);
    wc.ap.ch = 6;
    wifi_ip_init(&wl.ip, wl.sta.mac, wl.sta.bssid, own_rand);
    own_ip_attach();
    wl.ip.ip = RT_IP, wl.ip.netmask = 0xFFFFFF00u, wl.ip.gw = 0xC0A80101u;
    wl.ip.dhcp_state = WIFI_IP_DHCP_BOUND;
    wifi_ip_join(&wl.ip, own_group);
    wifi_ip_arp_learn(&wl.ip, PR_IP, PRMAC);
    wl.joined = wl.on = 1;
    wl.lost = 0;
    wc.st = WC_UP;
    wl.t_heard = ms;
    own_on_addr(0, RT_IP);
}
static void legs_tests(void)
{
    plat_wifi_mode(WIFI_MODE_OFF);
    plat_wifi_set_jank(0);
    plat_usb_net_set(1);
    un_fake.ready = 1;
    run(20);
    plat_wifi_mode(WIFI_MODE_MAN);
    run(5);
    fake_join();
    plat_link_enable(1);
    run(5);
    check(plat_link_on() && wl.ip.ip == RT_IP, "a station joined, the cable's link up, no JANK: Link runs");
    run(5);
    check(LG_ON && un.up && !un.usb && (plat_usb_net_addr() >> 16) == 0xA9FEu && plat_usb_net_addr() != RT_IP, "USB ETH + WI-FI: the second leg up, at a link-local address of its own");
    check(wl.ip.ip == RT_IP && plat_wifi_addr() == RT_IP, ".. the router's address as DHCP gave it");
    check(lko.on && OWN_LK->cfg.ip == LG_IP, ".. Link's one node on the leg's address");
    lp_start(&PR, PR_IP, 0x1111u, 500000), lp_start(&PG, 0xA9FE1E1Fu, 0x2222u, 500000), lp_start(&PC, COMP_IP, 0x3333u, 500000);
    af_n = 0, n_w1 = n_w8 = 0;
    net_run(300);
    check(n_w1 > 0 && pr_heard_ip == RT_IP && pr_mep == RT_IP, "the router's peer hears the FM-1 at the router's address, its endpoint the router's too");
    check(pc_heard_ip == LG_IP && pc_mep == LG_IP && !n_w8, "the computer hears it at the leg's address (endpoint the same), nothing on the group's air (JANK off)");
    /* the join: the three peers and the FM-1 end in one session, a change of tempo on one leg reaches the others */
    net_run(20000);
    check(lk_peers(OWN_LK) == 2u || lk_peers(OWN_LK) == 3u, "the router's peer and the computer are in the FM-1's session (JANK off: no third)");
    check(lk_peers(&PR.k) >= 1u && lk_peers(&PC.k) >= 1u, ".. and they in its: one session");
    lk_set_tempo(&PR.k, 400000, (int64_t)ms * 1000);
    net_run(8000);
    check(plat_link_mpb() == 400000 && lk_mpb(&PC.k) == 400000, "a tempo set on the router leg reaches the computer on the cable, nothing relayed but the node's own broadcast");
    lk_set_tempo(&PC.k, 450000, (int64_t)ms * 1000);
    net_run(8000);
    check(plat_link_mpb() == 450000 && lk_mpb(&PR.k) == 450000, "a tempo set on the cable reaches the router's peer");
    /* + JANK: the group's air beside the station */
    plat_wifi_set_jank(1);
    net_run(3000);
    check(JNK_UP && jnk.beside && LG_ON && un.up, "JANK ON beside: the group's air joins the leg and the cable");
    n_w8 = 0;
    net_run(3000);
    check(n_w8 > 0 && pg_heard_ip == LG_IP && pg_mep == LG_IP, "the group's unit hears the FM-1 at the leg's address");
    check(lk_peers(OWN_LK) == 3u, "all three peers are in the FM-1's session");
    lk_set_tempo(&PG.k, 380000, (int64_t)ms * 1000);
    net_run(8000);
    check(plat_link_mpb() == 380000 && lk_mpb(&PR.k) == 380000 && lk_mpb(&PC.k) == 380000, "a tempo set on the group's air reaches the router and the cable");
    /* JANK alone beside the station (the cable down) */
    un_fake.ready = 0;
    net_run(50);
    check(LG_ON && !un.up && jnk.beside && plat_usb_net() == USB_NET_WAIT, "the cable down: the group's air and the router still on the leg");
    un_fake.ready = 1;
    net_run(50);
    /* the switches */
    plat_usb_net_set(0);
    net_run(50);
    check(LG_ON && !un.up && !plat_usb_net_addr() && plat_usb_net() == USB_NET_OFF, "USB ETH OFF: no adapter, the leg stays for the group's air");
    plat_usb_net_set(1);
    un_fake.ready = 1;
    net_run(50);
    check(LG_ON && un.up, "USB ETH ON: the cable back on the leg");
    plat_wifi_set_jank(0);
    net_run(2000);
    check(!jnk.up && LG_ON && un.up, "JANK OFF: the cable and the router stay (USB ETH + WI-FI)");
    plat_usb_net_set(0);
    net_run(200);
    check(!LG_ON && lko.on && OWN_LK->cfg.ip == RT_IP && !plat_usb_net_addr(), "WI-FI alone (USB ETH and JANK OFF): no second leg, the node on the router's address as before");
    plat_usb_net_set(1);
    un_fake.ready = 1;
    net_run(50);
    plat_wifi_mode(WIFI_MODE_OFF);
    plat_wifi_set_jank(1);
    net_run(3500);
    check(!LG_ON && wl.jn && un.up && JNK_UP && !jnk.beside, "WI-FI OFF: the leg is gone, MODE JANK's own service on the group's air and the cable as before");
    plat_wifi_set_jank(0);
    net_run(50);
}

int main(void)
{
    static uint8_t e[700], e2[700];
    uint8_t icmp[12] = {8, 0, 0, 0, 0, 1, 0, 1, 'p', 'i', 'n', 'g'};
    uint32_t ip, n, n2, a0;
    fm1_fake_tx = on_air;
    fm1_fake_rx = hear;
    plat_ble_start();
    plat_wifi_mode(WIFI_MODE_OFF);
    run(10);
    check(plat_usb_net() == USB_NET_WAIT && !plat_usb_net_addr() && !wl.on, "OFF, the computer's link down: no service");
    un_fake.ready = 1;
    run(2);
    ip = plat_usb_net_addr();
    check(plat_usb_net() == USB_NET_UP && un.usb && wl.on, "the computer's link up: the service on the cable alone");
    check((ip >> 16) == 0xA9FEu && ip == wl.ip.ip, "its address a link-local one, MODE JANK's");
    check(!plat_wifi_addr() && !plat_wifi_ip(), ".. the cable's, not the Wi-Fi's (OFF: no Wi-Fi address shown)");
    /* the computer finds the FM-1 (ARP), then pings it and asks once more, in one block */
    n = e_arp(e, ip);
    computer_sends(e, n);
    run(1);
    check(un_fake.tx_n == 42 && !memcmp(un_fake.tx, un.hub.mac, 6) && !memcmp(un_fake.tx + 6, un.hub.mac_l, 6) &&
              un_fake.tx[21] == 2 && !memcmp(un_fake.tx + 22, un.hub.mac_l, 6), "the ARP answer, from mac_l");
    un_fake.tx_n = 0;
    n = e_ip(e, un.hub.mac_l, un.hub.mac, COMP_IP, ip, 1, icmp, sizeof icmp);
    n2 = e_arp(e2, ip);
    computer_sends2(e, n, e2, n2);
    run(1);
    check(un_fake.tx_n == 34 + sizeof icmp && un_fake.tx[34] == 0 && !memcmp(un_fake.tx, un.hub.mac, 6), "the ping answered");
    un_fake.tx_n = 0;
    run(2);
    check(un_fake.tx_n == 42 && un_fake.tx[21] == 2, ".. and the ARP after it, from the same block, next");
    un_fake.tx_n = 0;
    check(!air_n, "nothing on the air with the Wi-Fi OFF");
    /* MODE JANK: once the air is up, the cable joined to it */
    plat_wifi_mode(WIFI_MODE_JANK);
    run(3500);
    check(JNK_UP && wl.jn && !un.usb && un.up, "MODE JANK's air up: the cable joined to it");
    check(plat_usb_net_addr() == ip, ".. at the same address");
    un_fake.tx_n = 0;
    a0 = air_n;
    n = e_link(e, un.hub.mac, COMP_IP);
    computer_sends(e, n);
    run(1);
    check(air_n > a0 && !memcmp(air_last + 4, LINKG, 6) && !memcmp(air_last + 10, un.hub.mac, 6) &&
              !memcmp(air_last + 16, jnk.n.bssid, 6), "the computer's Link multicast on the air, from the radio's MAC");
    un_fake.tx_n = 0;
    n = e_link(e, PEER, PEER_IP);                 /* a unit's, heard */
    heard_n = un_dot(e, n);
    run(2);
    check(un_fake.tx_n == n && !memcmp(un_fake.tx, e, n), "a unit's Link multicast reaches the computer");
    un_fake.tx_n = 0;
    a0 = air_n;
    check(plat_net_udp_send(20808, LINK_IP, 20808, "_asdp_v\x01", 8) == 0, "the IP layer sends Link's multicast");
    run(1);
    check(air_n == a0 + 1 && un_fake.tx_n && !memcmp(un_fake.tx + 6, un.hub.mac_l, 6), ".. on the air and the cable");
    un_fake.tx_n = 0;
    /* a station, nothing joined: the cable runs all the same, a leg of its own (the User, 2026-12-03: USB ETH whatever the Wi-Fi does) */
    plat_wifi_mode(WIFI_MODE_AUTO);
    run(5);
    check(LG_ON && un.up && !un.usb && !wl.on && plat_usb_net_addr() == LG_IP && (LG_IP >> 16) == 0xA9FEu,
          "MODE AUTO, nothing joined: the cable is up on its own leg, a link-local address");
    check(!plat_wifi_addr(), ".. the Wi-Fi has no address of its own yet");
    un_fake.tx_n = 0;
    n = e_arp(e, LG_IP);
    computer_sends(e, n);
    run(1);
    check(un_fake.tx_n == 42 && un_fake.tx[21] == 2, ".. the computer finds it (ARP answered on the cable)");
    un_fake.tx_n = 0;
    n = e_ip(e, un.hub.mac_l, un.hub.mac, COMP_IP, LG_IP, 1, icmp, sizeof icmp);
    computer_sends(e, n);
    run(1);
    check(un_fake.tx_n == 34 + sizeof icmp && un_fake.tx[34] == 0, ".. and pings it: answered");
    un_fake.tx_n = 0;
#if FM1B_WIFI_AP
    plat_wifi_mode(WIFI_MODE_AP);
    run(50);
    check(LG_ON && un.up && plat_usb_net_addr() == LG_IP, "MODE AP: the cable still up on its own leg");
    plat_wifi_mode(WIFI_MODE_AUTO);
    run(5);
#endif
    plat_wifi_mode(WIFI_MODE_OFF);
    run(5);
    check(un.up && un.usb && plat_usb_net_addr() == ip, "OFF again: the cable's service back, the same address");
    un_fake.ready = 0;
    run(2);
    check(!un.up && !un.usb && !wl.on && plat_usb_net() == USB_NET_WAIT, "the computer gone: no service");
    a0 = air_n;                                   /* (a frame the cable's own service sends while it starts, before
                                                   * un_poll marks the cable up: the radio may be off) */
    un.usb = 1;
    wl_send(42);
    un.usb = 0;
    check(air_n == a0, "the cable's service starting: nothing to the radio");
    plat_usb_net_present(0);
    check(plat_usb_net() == USB_NET_OFF, "not presented: OFF");
    /* the usbnet switch (the Wi-Fi record's WN_RSV_USBNET bit, kept with WI-FI and JANK; the adapter presented only when an app applies it) */
    {
        uint8_t raw[WN_STORE_SIZE];
        struct wn_store back;
        uint8_t m0, r0;
        plat_usb_net_present(1);
        check(!plat_usb_net_on(), "a fresh record: the usbnet switch is OFF");
        plat_wifi_mode(WIFI_MODE_OFF);
        plat_wifi_set_jank(1);
        m0 = wn_st.mode;
        un_fake.ready = 1;
        run(5);
        check(un.up && plat_usb_net() == USB_NET_UP, "switch kept OFF but presented by the app: the cable runs (presenting is the app's)");
        plat_usb_net_set(0);
        run(5);
        check(!plat_usb_net_on() && plat_usb_net() == USB_NET_OFF, "usbnet OFF: no adapter is presented to the computer");
        check(!un.up && !un.usb && !plat_usb_net_addr(), ".. and the cable's service is down, no address");
        check(wn_st.mode == m0 && wn_jank_on(&wn_st), ".. WI-FI and JANK as they were");
        un_fake.tx_n = 0;
        wl_send(42);
        check(!un_fake.tx_n && !plat_usb_net_addr(), ".. nothing is queued for the computer");
        plat_usb_net_set(1);
        un_fake.ready = 1;
        run(5);
        check(plat_usb_net_on() && plat_usb_net() == USB_NET_UP && un.up && plat_usb_net_addr(), "usbnet ON: the adapter and the service are back");
        check(wn_st.mode == m0 && wn_jank_on(&wn_st), ".. WI-FI and JANK still as they were (three independent switches)");
        r0 = wn_st.rsv;
        wn_save(&wn_st, raw);
        check(wn_load(&back, raw) && wn_usbnet_on(&back) && wn_jank_on(&back) && back.rsv == r0, "the switch is kept in the record, with JANK's");
        plat_usb_net_set(0);
        wn_save(&wn_st, raw);
        check(wn_load(&back, raw) && !wn_usbnet_on(&back) && wn_jank_on(&back), "OFF is kept too, JANK's bit untouched");
        plat_usb_net_set(1);
        plat_wifi_set_jank(0);
        check(plat_usb_net_on() && !wn_jank_on(&wn_st), "JANK OFF leaves the usbnet switch ON");
    }
    legs_tests();
    printf("usbnet_own: %d of %d checks failed\n", fails, checks);
    return fails;
}

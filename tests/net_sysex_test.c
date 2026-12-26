/* SPDX-License-Identifier: GPL-3.0-only OR MPL-2.0
 * Copyright (C) 2026 w0ts */
/* device/net_sysex.c on the host: whose the app's answers are. A Wi-Fi peer that asked last keeps them from the very
 * millisecond its frame came (on an even one the stamp, fm1_ms | 1, is a millisecond ahead) until WR_PEER_MS after its
 * last; a USB frame since then takes them back; with no computer on USB they stay the peer's. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint32_t fm1_ms;
static struct { uint8_t config, suspended; } usb = {1, 0};
#define WR_PEER_MS 12000u
static int live = 1;
static int wr_live(uint32_t i) { (void)i; return live; }
static uint32_t sent;
static int wr_send(uint32_t i, const uint8_t *p, uint32_t n) { (void)i, (void)p; sent += n; return 0; }
#include "../device/net_sysex.c"

int main(void)
{
    static const uint8_t f[] = {0xF0, 0x7D, 0x46, 0x4C, 1, 0xF7};
    const uint8_t *p;
    uint32_t n, t, s;
    assert(!nx_on());                                   /* (nobody asked yet) */
    for (t = 1000; t < 1004; t++) {                     /* even and odd milliseconds */
        fm1_ms = t;
        nx.usb_seen = (t - 500u) | 1u;
        nx_in(0, f, sizeof f);
        assert(nx_take(&p, &n) && n == sizeof f - 2u && p[0] == 0x7Du);
        nx_done();
        for (s = nx.session; fm1_ms < t + 50u; fm1_ms++)
            assert(nx_on() && nx.session == s);         /* its answers, the same session, every millisecond */
    }
    fm1_ms = nx.seen + WR_PEER_MS - 1u;
    assert(nx_on());
    fm1_ms++;
    assert(!nx_on());                                   /* (quiet too long) */
    nx_in(0, f, sizeof f), nx_done();
    assert(nx_on());
    fm1_ms += 10u, nx.usb_seen = fm1_ms | 1u;
    assert(!nx_on());                                   /* USB asked since */
    usb.config = 0;
    assert(nx_on());                                    /* (no computer there) */
    live = 0;
    assert(!nx_on());
    live = 1, fm1_ms = 0xFFFFFFFEu;                     /* the clock's wrap */
    nx_in(0, f, sizeof f), nx_done();
    for (t = 0; t < 8u; t++, fm1_ms++)
        assert(nx_on());
    assert(nx_out(f, sizeof f) == 0 && nx_flush() == 0 && sent == sizeof f);
    printf("net_sysex: the answers go to who asked last, every millisecond     ok\n");
    return 0;
}

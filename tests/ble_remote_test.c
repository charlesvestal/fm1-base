/* SPDX-License-Identifier: MPL-2.0 */
/* device/ble_remote.h's pure parts on the host: SysEx packets from the computer's Bluetooth link put together into a
 * frame (CIN 4 three bytes on, 5..7 the end), notes left for the MIDI input, a frame begun while one waits dropped, a
 * status inside or one too long dropped; frames packed back into packets (br_pack, 8 at a time), the same bytes */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define BR_HOST_TEST 1
#define BR_MAX 32u
#include "../device/ble_remote.h"

static uint32_t pk(uint32_t cin, int a, int b, int c) { return cin | (uint32_t)a << 8 | (uint32_t)b << 16 | (uint32_t)c << 24; }
static void send(const uint8_t *f, uint32_t n)           /* a frame as the computer's packets, through br_pkt */
{
    uint32_t p[64], at = 0, m = 0, k;
    while (at < n)
        m += br_pack(f, n, &at, p + m, 8u);
    for (k = 0; k < m; k++)
        assert(br_pkt(p[k], 100));
}

int main(void)
{
    const uint8_t *p;
    uint32_t n, at, m, q[16];
    /* notes are not the remote's */
    assert(!br_pkt(pk(9, 0x90, 60, 100), 1) && !br_pkt(pk(8, 0x80, 60, 0), 1) && !br_frame(&p, &n));
    /* a short frame: F0 7D 4C F7 in two packets */
    assert(br_pkt(pk(4, 0xF0, 0x7D, 0x4C), 5) && !br_frame(&p, &n));
    assert(br_pkt(pk(5, 0xF7, 0, 0), 5) && br_frame(&p, &n) && n == 2 && p[0] == 0x7D && p[1] == 0x4C && br.seen == 5);
    /* one waiting: the next frame is dropped, then taken once the first is done */
    {
        static const uint8_t f2[] = {0xF0, 1, 2, 3, 4, 0xF7};
        send(f2, sizeof f2);
        assert(br_frame(&p, &n) && n == 2);
        br_done();
        assert(!br_frame(&p, &n));
        send(f2, sizeof f2);
        assert(br_frame(&p, &n) && n == 4 && !memcmp(p, f2 + 1, 4));
        br_done();
    }
    /* every ending: 1, 2 and 3 bytes in the last packet */
    for (uint32_t len = 1; len <= 9; len++) {
        uint8_t f[16];
        f[0] = 0xF0;
        for (uint32_t i = 0; i < len; i++)
            f[1 + i] = (uint8_t)(0x10 + i);
        f[1 + len] = 0xF7;
        send(f, len + 2u);
        assert(br_frame(&p, &n) && n == len && !memcmp(p, f + 1, len));
        br_done();
    }
    /* a status inside: dropped; too long: dropped; the next one fine */
    assert(br_pkt(pk(4, 0xF0, 1, 0x90), 9) && br_pkt(pk(6, 2, 0xF7, 0), 9) && !br_frame(&p, &n));
    {
        uint8_t big[40];
        big[0] = 0xF0;
        memset(big + 1, 0x22, 38);
        big[39] = 0xF7;
        send(big, sizeof big);
        assert(!br_frame(&p, &n));
        big[33] = 0xF7;                                   /* (32 bytes: the most) */
        send(big, 34);
        assert(br_frame(&p, &n) && n == 32);
        br_done();
    }
    /* packing: CINs and bytes; 8 at a time with the place kept */
    {
        static const uint8_t f[] = {0xF0, 0x7D, 0x4C, 0x48, 0x01, 0xF7};
        at = 0;
        m = br_pack(f, sizeof f, &at, q, 8u);
        assert(m == 2 && at == 6 && q[0] == pk(4, 0xF0, 0x7D, 0x4C) && q[1] == pk(7, 0x48, 0x01, 0xF7));
        uint8_t g[60];
        g[0] = 0xF0;
        memset(g + 1, 0x33, 58);
        g[59] = 0xF7;
        at = 0;
        m = br_pack(g, 60, &at, q, 8u);
        assert(m == 8 && at == 24);
        m = br_pack(g, 60, &at, q, 16u);
        assert(m == 12 && at == 60 && (q[11] & 15u) == 7u);
    }
    puts("ble remote: ok");
    return 0;
}

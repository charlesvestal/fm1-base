/* SPDX-License-Identifier: MPL-2.0 */
/* The remote over Bluetooth (fm1.toml ble_remote = true: FM1B_BLE_REMOTE, with ble_stack = "own"): the computer's
 * SysEx on its Bluetooth MIDI link taken as USB's is, so tools/fm1_remote.py, the screen reader and an app's own
 * tools (APP_SYSEX) work while the USB port is busy as a host (a USB drive, plat_drive_select). For test builds: it
 * holds a frame's buffer (BR_MAX bytes of RAM) and sends the answers over a link made for notes.
 *
 * In: bt_own.c's main-loop intake gives br_pkt every packet from the computer's link; SysEx (CIN 4..7) is taken
 * here, one frame at a time (a frame begun while one waits is dropped: the tools ask, then wait for the answer).
 * main_fm1.c hands a whole frame (br_frame) to the same takers as a USB one, br_route set meanwhile.
 * Out: br_hook, called first by every SysEx send (felucca-bsp's ota_wire_send through FELUCCA_SX_SEND_HOOK,
 * ann_wire_send, plat_sysex_send): -2 when the answer is USB's, else the frame sent over the link (0) or not (-1).
 * It is the link's while a frame from it is being taken (br_route), and while the link's remote spoke within
 * BR_KEEP_MS and after USB's last frame, or no computer is on USB (the screen reader's lines as the screen changes,
 * fm1_remote.py listen: to whichever asked last).
 * The pure parts (br_pkt, br_frame, br_done, br_pack) are tested on the host: tests/ble_remote_test.c */
#ifndef BR_MAX
#define BR_MAX 648u                       /* a frame's bytes between F0 and F7 (felucca-bsp's FELUCCA_SX_IN) */
#endif
#define BR_KEEP_MS 60000u                 /* the link's remote still listening (no computer on USB): a minute */
#define BR_WAIT_MS 300u                   /* an answer's packets waiting for the link's queue, at most */
static struct {
    uint8_t b[BR_MAX];
    uint16_t n;
    uint8_t on, ready, route;
    uint32_t seen;                        /* fm1_ms | 1 of the link's last SysEx (0: none yet) */
    uint32_t usb_seen;                    /* fm1_ms | 1 of the last frame from USB taken (main_fm1.c) */
} br;
/* a USB-MIDI packet from the computer's link: 1 when it was SysEx (taken here), 0 for the MIDI input */
static int br_pkt(uint32_t pkt, uint32_t now)
{
    const uint32_t cin = pkt & 15u, k = cin == 4u ? 3u : cin - 4u;
    if (cin < 4u || cin > 7u)
        return 0;
    br.seen = now | 1u;
    for (uint32_t i = 0; i < k; i++) {
        const uint8_t b = (uint8_t)(pkt >> (8u + 8u * i));
        if (b == 0xF0u) {
            br.on = !br.ready;            /* (one waits: this one is dropped, the waiting one kept) */
            if (br.on)
                br.n = 0;
        } else if (b == 0xF7u) {
            if (br.on && br.n)
                br.ready = 1;
            br.on = 0;
        } else if (br.on) {
            if (b & 0x80u || br.n >= BR_MAX)
                br.on = 0;                /* (a status inside, or too long: dropped) */
            else
                br.b[br.n++] = b;
        }
    }
    return 1;
}
static int br_frame(const uint8_t **p, uint32_t *n)   /* the frame waiting (its bytes between F0 and F7) */
{
    if (!br.ready)
        return 0;
    *p = br.b;
    *n = br.n;
    return 1;
}
static void br_done(void) { br.ready = 0; }
/* F0..F7 as USB-MIDI SysEx packets (CIN 4: three bytes, more follow; 5, 6, 7: the last one, two, three), from byte
 * *at on, at most max of them -> how many (*at moved past their bytes) */
static uint32_t br_pack(const uint8_t *p, uint32_t n, uint32_t *at, uint32_t *pk, uint32_t max)
{
    uint32_t i = *at, m = 0;
    while (i < n && m < max) {
        const uint32_t k = n - i > 3u ? 3u : n - i, cin = n - i > 3u ? 4u : 4u + k;
        uint32_t v = cin;
        for (uint32_t j = 0; j < k; j++)
            v |= (uint32_t)p[i + j] << (8u + 8u * j);
        pk[m++] = v;
        i += k;
    }
    *at = i;
    return m;
}

#ifndef BR_HOST_TEST
static uint8_t br_to_link(void)
{
    if (br.route)
        return 1;
    return br.seen && (int32_t)(fm1_ms - br.seen) < (int32_t)BR_KEEP_MS && ble_midi_connected(0) &&
           (!(usb.config && !usb.suspended) || !br.usb_seen || (int32_t)(br.seen - br.usb_seen) > 0);
}
static int br_hook(const uint8_t *p, uint32_t n)
{
    uint32_t pk[8], at = 0, t0 = fm1_ms;
    uint16_t ms[8];
    if (!br_to_link())
        return -2;
    if (!ble_midi_connected(0))
        return -1;
    for (uint32_t i = 0; i < 8u; i++)
        ms[i] = (uint16_t)fm1_ms;
    while (at < n) {                      /* (8 packets at a time: the link's interrupts take them as its connection
                                           * events come) */
        uint32_t m = br_pack(p, n, &at, pk, 8u), k = 0;
        while (k < m) {
            k += (uint32_t)ble_midi_send_many(0, pk + k, ms, (int)(m - k));
            if (k < m && fm1_ms - t0 > BR_WAIT_MS)
                return -1;                /* (cut short: the computer drops a frame without its F7) */
        }
    }
    return 0;
}
#endif

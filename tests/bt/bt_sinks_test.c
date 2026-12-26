/* SPDX-License-Identifier: MPL-2.0 */
/* Bluetooth audio's set-up with a device that offers several audio sinks: bt_acl.c's own AVDTP answers (run.sh cuts
 * ba_av_cmd .. ba_av_in out of it into bt_av_in.inc) against a made-up device. The first free sink may be another codec's
 * (AAC, LDAC): each is asked in turn until one takes SBC; none left: refused, with why. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../../bt/br/bt_avdtp.c"

enum { BA_IDLE, BA_AV_DISC, BA_AV_CAPS, BA_AV_CONF, BA_AV_OPEN, BA_AV_MEDIA, BA_AV_READY, BA_FAILED };
enum { BA_CH_SIG, BA_CH_MEDIA };
#define BA_WHY_AVDTP 'A'
#define BA_WHY_SBC 'C'
static struct {
    struct { uint16_t dcid; } ch[2];
    uint8_t stage, label, acp, conf[4], cap[4], sinks[14], nsinks, next_sink, in_sig, in_n, paused;
    uint16_t avdtp_psm;
} ba;
static uint8_t sent[48], why;
static void ba_send(const uint8_t *f, uint32_t n) { memcpy(sent, f, n); }
static void ba_line(const char *s, uint32_t a, uint32_t b) { (void)s, (void)a, (void)b; }
static void con_puts(const char *s) { (void)s; }
static void ba_open(uint32_t c, uint32_t psm) { (void)c, (void)psm; }
static void ba_fail(uint32_t w, uint32_t a, uint32_t b) { (void)a, (void)b; why = (uint8_t)w; ba.stage = BA_FAILED; }
#include "bt_av_in.inc"

static int fails;
static void check(const char *what, int ok)
{
    printf("%-72s %s\n", what, ok ? "ok" : "FAIL");
    fails += !ok;
}
static void answer(uint32_t msg, uint32_t sig, const uint8_t *par, uint32_t n)
{
    uint8_t p[32] = {(uint8_t)(ba.label << 4 | msg), (uint8_t)sig};
    memcpy(p + 2, par, n);
    ba_av_in(p, n + 2u);
}
static const uint8_t two[4] = {5 << 2, 0x08, 7 << 2, 0x08}, aac[12] = {1, 0, 7, 8, 0, 2, 0x80, 1, 4, 0x83, 0xE8, 0},
                     sbc[8] = {1, 0, 7, 6, 0, 0, 0xFF, 0xFF}, bad[1] = {0x12};
static int asks(uint32_t seid) { return ba.stage == BA_AV_CAPS && sent[5] == BV_GET_CAPS && sent[6] == seid << 2; }
static void discover(const uint8_t *eps, uint32_t n)
{
    memset(&ba, 0, sizeof ba);
    why = 0;
    ba_av_cmd(BV_DISCOVER, 0, 0);
    ba.stage = BA_AV_DISC;
    answer(BV_ACCEPT, BV_DISCOVER, eps, n);
}

int main(void)
{
    uint8_t s[10];
    memcpy(s, sbc, 8), s[8] = 2, s[9] = 53;
    discover(two, 4);
    check("two free sinks: the first is asked", asks(5));
    answer(BV_ACCEPT, BV_GET_CAPS, aac, 12);
    check("... it is AAC's: the second is asked, nothing refused", asks(7) && !why);
    answer(BV_ACCEPT, BV_GET_CAPS, s, 10);
    check("... SBC: the second is set up", ba.stage == BA_AV_CONF && sent[5] == BV_SET_CONF && sent[6] == 7 << 2);
    discover(two, 4);
    answer(BV_REJECT, BV_GET_CAPS, bad, 1);
    check("the first rejects the question: the second is asked", asks(7) && !why);
    answer(BV_ACCEPT, BV_GET_CAPS, aac, 12);
    check("... no SBC there either: refused, no SBC", ba.stage == BA_FAILED && why == BA_WHY_SBC);
    discover(two, 2);
    answer(BV_ACCEPT, BV_GET_CAPS, s, 10);
    check("one sink with SBC: set up, as before", ba.stage == BA_AV_CONF && sent[6] == 5 << 2);
    discover(two, 0);
    check("no free sink: waits, as before", ba.stage == BA_AV_DISC && !why);
    printf(fails ? "bt_sinks_test: %d FAILED\n" : "bt_sinks_test: all ok\n", fails);
    return fails != 0;
}

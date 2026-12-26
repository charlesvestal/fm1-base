/* SPDX-License-Identifier: GPL-3.0-only OR MPL-2.0 */
/* The kept SBC frames of Bluetooth audio's render jobs (bt/br/bt_keep.c: plat_bta_job*), the code as built:
 *   - the bytes: frames kept, encoded as jobs and flushed (sent in order), or encoded at the flush, or both, are the
 *     bytes the encoder alone gives for the same PCM, in the same order (a tone and a silence between, so the silence copy
 *     of bt_sbc.c is on the path too)
 *   - two callers: a job called while a frame is being encoded (the other core's, modelled by a call from inside the
 *     encoder, as both cores meet) does nothing and does not encode that frame again; the pending count leaves the frame
 *     in flight out; the frames are encoded one each, in order, once
 *   - a frame kept needs the keep switched on and a free slot; the PCM is copied at once (the caller's buffer is free)
 *   - a frame that ends on the other core while a job looks for the next one (between its reads of busy and done) is
 *     not taken again
 *   - the claim's lock: the two cores' flags (Peterson's) let one in at a time, and a core's own flag is released
 *   - the lock held by a second core that stopped: the first core gives up after BA_LOCK_SPINS turns, encodes nothing and
 *     leaves no claim; let go in time, it is taken; the second core waits as long as it takes
 *   - the second core given up (cpu2_fallback) with the lock held, or with a frame in flight, before or after the encoder
 *     ran: the feed lets go what it had, encodes the rest, sends every frame once and in order
 *   - the kept PCM is 4-aligned (bt_sbc.c reads it as words)
 *   - the lock's flags, turn, busy and done: a 32-bit word each on a line of its own (BA_LINE 32), a flag written by its core only
 *   - a count misread above BA_KEEP never indexes past the slots */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define IN_POOL
#define BA_KEEP 2u
#include "../../bt/br/bt_sbc.c"

static int fails;
static void check(const char *what, int ok)
{
    printf("bt_keep: %-100s %s\n", what, ok ? "ok" : "FAIL");
    fails += !ok;
}

/* what bt_acl.c gives bt_keep.c */
static struct bt_sbc_ctx ba_sbc;
static uint8_t sent[16][128];
static uint32_t sent_len[16], sent_n;
static void ba_sbc_out(const uint8_t *frame, uint32_t slen)
{
    if (sent_n < 16u)
        memcpy(sent[sent_n], frame, slen), sent_len[sent_n] = slen;
    sent_n++;
}
static uint32_t core;                               /* the core that calls (BA_CORE) */
static uint32_t encodes;                            /* calls of the encoder */
static uint32_t in_flight, max_in_flight, rival_calls, rival_did, rival_pending;
static void (*meanwhile)(void);                     /* what the other core does while a frame is being encoded */
static uint32_t test_encode(const int16_t *pcm, uint8_t *out)
{
    uint32_t n;
    encodes++;
    in_flight++;
    if (in_flight > max_in_flight)
        max_in_flight = in_flight;
    if (meanwhile) {
        void (*m)(void) = meanwhile;
        meanwhile = 0;                              /* (once) */
        m();
    }
    n = bt_sbc_encode(&ba_sbc, pcm, out);
    in_flight--;
    return n;
}
static volatile uint32_t *held;                     /* a flag the other core lets go after held_for more turns (0: it never does) */
static uint32_t held_for, syncs;
static void (*at_second)(void);                     /* what the other core does at the second barrier passed */
static void test_sync(void)                         /* (every turn of the lock's wait passes here) */
{
    if (++syncs == 2u && at_second)
        at_second();
    if (held && held_for && !--held_for)
        *held = 0u, held = 0;
}
#define BA_SYNC() test_sync()
static uint32_t lost_at, lost_asks;                 /* the feed's asks until the second core is lost (0: never) */
static uint32_t done_at;                            /* ... or until it ends its frame after all (0: never) */
static int test_lost(void);
#define BA_NOW() 0u
#define BA_LOST(t0) ((void)(t0), test_lost())
#define BA_CORE() core
#define BA_ENCODE(pcm, out) test_encode((pcm), (out))
#include "../../bt/br/bt_keep.c"

static int test_lost(void)
{
    lost_asks++;
    if (done_at && lost_asks == done_at) {          /* (the second core's end of ba_keep_one) */
        ba_keep_len[ba_keep_done.v] = bt_sbc_encode(&ba_sbc, ba_keep_pcm[ba_keep_done.v], ba_keep_frm[ba_keep_done.v]);
        ba_keep_done.v++;
        ba_keep_busy.v = 0u;
    }
    return lost_at && lost_asks >= lost_at;
}

#define NF 4u
static int16_t pcm[NF][2 * BT_SBC_SAMPLES_PER_FRAME] __attribute__((aligned(4)));
static uint8_t want[NF][128];
static uint32_t want_len[NF];

static void fill(void)                              /* tone, tone, silence, tone: the silence after a tone is encoded as it is */
{
    uint32_t f, i;
    for (f = 0; f < NF; f++)
        for (i = 0; i < BT_SBC_SAMPLES_PER_FRAME; i++) {
            int16_t v = f == 2u ? 0 : (int16_t)(((i * 7u + f * 31u) & 63u) * 400 - 12000);
            pcm[f][2u * i] = v;
            pcm[f][2u * i + 1u] = (int16_t)(f == 2u ? 0 : -v / 2);
        }
}
static void fresh(void)                             /* the encoder and the kept state from scratch */
{
    bt_sbc_init(&ba_sbc, 44100, 46, 1, 0);
    ba_keep_n = 0;
    ba_keep_done.v = ba_keep_busy.v = 0;
    ba_keep_flag[0].v = ba_keep_flag[1].v = ba_keep_turn.v = 0;
    ba_feed_enc = 0;
    sent_n = 0;
    encodes = in_flight = max_in_flight = 0;
    core = 0;
    meanwhile = 0;
    held = 0;
    held_for = syncs = 0;
    lost_at = lost_asks = done_at = 0;
}
static int sent_is_want(uint32_t n)
{
    uint32_t f;
    if (sent_n != n)
        return 0;
    for (f = 0; f < n; f++)
        if (sent_len[f] != want_len[f] || memcmp(sent[f], want[f], want_len[f]))
            return 0;
    return 1;
}

static uint32_t rival_flag0_before, rival_flag0_after;
static void rival(void)                             /* the second core calls a job while the first one's frame is encoded */
{
    uint32_t c = core;
    core = 1;
    rival_calls++;
    rival_pending = ba_keep_pending();
    rival_flag0_before = ba_keep_flag[0].v;
    rival_did += (uint32_t)ba_keep_one();
    rival_flag0_after = ba_keep_flag[0].v;
    core = c;
}

static uint32_t ended_locked;
static void rival_ends(void)                        /* the second core's frame ends: ba_keep_one's last writes */
{
    ended_locked = ba_keep_flag[0].v;
    ba_keep_done.v = 1u;
    ba_keep_busy.v = 0u;
}

int main(void)
{
    uint32_t f;
    fill();
    fresh();                                        /* the reference: the encoder alone */
    for (f = 0; f < NF; f++)
        want_len[f] = bt_sbc_encode(&ba_sbc, pcm[f], want[f]);

    check("the kept PCM is 4-aligned", ((uintptr_t)ba_keep_pcm & 3u) == 0 && ((uintptr_t)ba_keep_pcm[1] & 3u) == 0);
    {                                               /* the lock's words: each a 32-bit word alone on its own cache line */
        const uintptr_t at[5] = { (uintptr_t)&ba_keep_flag[0], (uintptr_t)&ba_keep_flag[1], (uintptr_t)&ba_keep_turn,
                                  (uintptr_t)&ba_keep_busy, (uintptr_t)&ba_keep_done };
        const size_t sz[5] = { sizeof ba_keep_flag[0], sizeof ba_keep_flag[1], sizeof ba_keep_turn, sizeof ba_keep_busy,
                               sizeof ba_keep_done };
        uint32_t a, b;
        int ok_align = 1, ok_alone = 1;
        for (a = 0; a < 5u; a++) {
            ok_align &= (at[a] % BA_LINE) == 0;     /* (starts on a line) */
            ok_alone &= sz[a] == BA_LINE;           /* (and fills it: nothing else on the line) */
            for (b = a + 1u; b < 5u; b++)
                ok_alone &= at[a] / BA_LINE != at[b] / BA_LINE;
        }
        check("the lock's flags, turn, busy and done each start on a 32-byte line", ok_align);
        check("  and fill it: no two of them on one line", ok_alone);
    }

    fresh();                                        /* not on: nothing kept */
    check("keep off: a frame is not kept", !ba_keep_add(pcm[0]) && ba_keep_n == 0 && ba_keep_pending() == 0);
    check("  no job to run, none taken", !ba_keep_one() && encodes == 0);

    fresh();                                        /* kept, then flushed with no job: the feed encodes them */
    ba_keep_on = 1;
    check("keep on: two frames kept, the third not (BA_KEEP slots)", ba_keep_add(pcm[0]) && ba_keep_add(pcm[1]) && !ba_keep_add(pcm[2]) && ba_keep_n == 2u);
    memset(pcm[0], 0x55, sizeof pcm[0]);            /* (the caller's buffer is free: the PCM was copied) */
    memset(pcm[1], 0x33, sizeof pcm[1]);
    check("  pending 2", ba_keep_pending() == 2u);
    ba_keep_flush();
    check("flush with no job: the two frames' bytes, in order, as the encoder alone gives them", sent_is_want(2) && ba_feed_enc == 2u);
    check("  the kept state is clear", ba_keep_n == 0 && ba_keep_done.v == 0 && ba_keep_busy.v == 0 && ba_keep_pending() == 0);
    fill();

    fresh();                                        /* every frame a job */
    ba_keep_on = 1;
    ba_keep_add(pcm[0]);
    ba_keep_add(pcm[1]);
    check("two jobs: each encodes one (1, 1), a third finds none (0)", ba_keep_one() == 1 && ba_keep_pending() == 1u && ba_keep_one() == 1 && ba_keep_one() == 0);
    check("  pending 0, the frames not sent before the feed", ba_keep_pending() == 0 && sent_n == 0);
    ba_keep_flush();
    check("  the feed's flush sends the jobs' bytes, in order, and encodes none itself", sent_is_want(2) && ba_feed_enc == 0 && encodes == 2u);

    fresh();                                        /* a job and the feed's share, the silence in the middle */
    ba_keep_on = 1;
    ba_keep_add(pcm[0]);
    ba_keep_add(pcm[1]);
    (void)ba_keep_one();
    ba_keep_flush();
    ba_keep_add(pcm[2]);
    ba_keep_add(pcm[3]);
    (void)ba_keep_one();
    ba_keep_flush();
    check("a job and the feed's share, over two halves with a silence: all four frames' bytes as the encoder alone", sent_is_want(4) && ba_feed_enc == 2u);

    fresh();                                        /* two callers: the second core meets the first one's frame in flight */
    ba_keep_on = 1;
    ba_keep_add(pcm[0]);
    ba_keep_add(pcm[1]);
    rival_calls = rival_did = rival_pending = 0;
    meanwhile = rival;
    check("job on the first core: its frame is encoded", ba_keep_one() == 1);
    check("  the second core's call meanwhile did nothing", rival_calls == 1 && rival_did == 0);
    check("  its pending count left out the frame in flight (1 of 2)", rival_pending == 1u);
    check("  the first frame was encoded once, the encoder never ran twice at a time", encodes == 1u && max_in_flight == 1u);
    check("  core 1's call left core 0's flag as it was (a flag has the one writer that is its core)",
          rival_flag0_before == 0u && rival_flag0_after == rival_flag0_before && ba_keep_flag[1].v == 0u);
    check("  the second core's job then takes the second frame", (core = 1, ba_keep_one() == 1) && encodes == 2u && max_in_flight == 1u);
    core = 0;
    ba_keep_flush();
    check("  both frames' bytes as the encoder alone, in order", sent_is_want(2) && ba_feed_enc == 0);

    fresh();                                        /* the second core's frame ends between a job's reads of busy and done */
    ba_keep_on = 1;
    ba_keep_add(pcm[0]);
    ba_keep_add(pcm[1]);
    ba_keep_len[0] = bt_sbc_encode(&ba_sbc, ba_keep_pcm[0], ba_keep_frm[0]);   /* (its frame, encoded there) */
    ba_keep_busy.v = 1u;
    syncs = ended_locked = 0;
    at_second = rival_ends;
    (void)ba_keep_one();
    at_second = 0;
    check("a frame that ends on the other core between a job's two reads (inside the lock) is not taken again",
          ended_locked == 1u && encodes == 0);
    check("  a barrier between those reads (three in all: the lock's, this one, the unlock's)", syncs == 3u);
    ba_keep_flush();
    check("  both frames' bytes as the encoder alone, in order", sent_is_want(2));

    fresh();                                        /* the lock: one core in, the other waits; a core's own flag is released */
    ba_keep_lock(0);
    check("lock: core 0 in, its flag set, the other's not", ba_keep_flag[0].v == 1 && ba_keep_flag[1].v == 0);
    ba_keep_unlock(0);
    ba_keep_lock(1);
    ba_keep_unlock(1);
    check("  both released", ba_keep_flag[0].v == 0 && ba_keep_flag[1].v == 0);

    fresh();                                        /* the second core stopped while it held the lock */
    ba_keep_on = 1;
    ba_keep_add(pcm[0]);
    ba_keep_flag[1].v = 1u;
    syncs = 0;
    check("lock held by a stopped second core: the first core's job ends, nothing encoded", ba_keep_one() == 0 && encodes == 0);
    check("  after BA_LOCK_SPINS turns", syncs >= BA_LOCK_SPINS && syncs <= BA_LOCK_SPINS + 4u);
    check("  its flag let go, the other's left as it was, no claim, the frame still pending",
          ba_keep_flag[0].v == 0 && ba_keep_flag[1].v == 1u && ba_keep_busy.v == 0 && ba_keep_pending() == 1u);
    ba_keep_flag[1].v = 0u;
    ba_keep_flush();
    check("  the lock let go: the frame's bytes as the encoder alone gives them", sent_is_want(1) && encodes == 1u);

    fresh();                                        /* let go within the limit: taken */
    ba_keep_flag[1].v = 1u;
    held = &ba_keep_flag[1].v;
    held_for = BA_LOCK_SPINS / 2u;
    check("lock let go within the limit: the first core takes it", ba_keep_lock(0) == 1 && ba_keep_flag[0].v == 1u);
    ba_keep_unlock(0);

    fresh();                                        /* the second core has no limit */
    ba_keep_flag[0].v = 1u;
    held = &ba_keep_flag[0].v;
    held_for = 4u * BA_LOCK_SPINS;
    check("the second core waits past the limit and takes it", ba_keep_lock(1) == 1 && ba_keep_flag[1].v == 1u && syncs >= 4u * BA_LOCK_SPINS);
    ba_keep_unlock(1);

    fresh();                                        /* given up with the lock held, no frame claimed */
    ba_keep_on = 1;
    ba_keep_add(pcm[0]);
    ba_keep_add(pcm[1]);
    ba_keep_flag[1].v = 1u;
    lost_at = 1;
    ba_keep_flush();
    check("second core given up with the lock held: the feed sends both frames' bytes as the encoder alone", sent_is_want(2) && ba_feed_enc == 2u);
    check("  what it had is let go", ba_keep_flag[1].v == 0 && ba_keep_busy.v == 0 && ba_keep_pending() == 0);
    ba_keep_add(pcm[2]);
    check("  the next frame's job runs on the first core", ba_keep_one() == 1 && (ba_keep_flush(), sent_is_want(3)));

    fresh();                                        /* given up in the second frame, the first done */
    ba_keep_on = 1;
    ba_keep_add(pcm[0]);
    ba_keep_add(pcm[1]);
    (void)ba_keep_one();
    ba_keep_busy.v = 1u;
    lost_at = 3;                                    /* (the feed asks until it is) */
    ba_keep_flush();
    check("given up with the second frame in flight: both frames' bytes as the encoder alone", sent_is_want(2) && encodes == 2u && lost_asks == 3u);

    fresh();                                        /* given up after the encoder ran on it: the state is a frame ahead */
    ba_keep_on = 1;
    ba_keep_add(pcm[0]);
    ba_keep_add(pcm[1]);
    ba_keep_busy.v = 1u;
    (void)bt_sbc_encode(&ba_sbc, pcm[0], ba_keep_frm[0]);
    lost_at = 1;
    ba_keep_flush();
    check("given up after the encoder ran: each frame sent once, whole", sent_n == 2u && sent_len[0] == want_len[0] && sent_len[1] == want_len[1] && encodes == 2u);

    fresh();                                        /* late, not lost: the feed waits for its frame */
    ba_keep_on = 1;
    ba_keep_add(pcm[0]);
    ba_keep_add(pcm[1]);
    ba_keep_busy.v = 1u;
    done_at = 5;
    ba_keep_flush();
    check("in flight and not lost: waited for, its bytes sent, the next encoded here", sent_is_want(2) && encodes == 1u && ba_feed_enc == 1u);

    fresh();                                        /* a count misread from the shared RAM (some units do): kept within the slots */
    ba_keep_on = 1;
    ba_keep_n = 200;                                /* (BA_KEEP slots; the PCM of the others is not there) */
    check("a count above BA_KEEP: pending is BA_KEEP", ba_keep_pending() == BA_KEEP);
    check("  jobs take BA_KEEP frames and no more, none beyond the slots", ba_keep_one() == 1 && ba_keep_one() == 1 && ba_keep_one() == 0 && encodes == BA_KEEP);
    ba_keep_flush();
    check("  the flush ends, sends BA_KEEP frames, and clears the state", sent_n == BA_KEEP && ba_keep_n == 0 && ba_keep_done.v == 0);
    fresh();
    ba_keep_on = 1;
    ba_keep_n = 2;
    ba_keep_done.v = 200;                           /* (the encoded count misread too) */
    check("  an encoded count above BA_KEEP: a job takes nothing, the flush ends", ba_keep_one() == 0 && encodes == 0 && (ba_keep_flush(), ba_keep_done.v == 0));

    printf(fails ? "BT KEEP TEST FAILED\n" : "bt keep test passed\n");
    return fails != 0;
}

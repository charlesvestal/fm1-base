/* SPDX-License-Identifier: MPL-2.0 */
/* Copyright (C) 2026 curist */
/* Bluetooth audio at its true rate (bt_rate.c says why: 2499 of 2500 frames) by the chip's sample-rate converter instead of
 * the filter in software (fm1.toml bt_audio_src). It works on a block of BRS_BLOCK frames by DMA while the cores run on:
 *   - brs_put gathers the frames; a block whole, its job starts;
 *   - brs_take, before the next block's first frame, ends that job and hands its frames over.
 * So the stream comes a block later (5.8 ms). A block with no job to hand over (a stream's first) is silence: 0 for out.
 *
 * A running job is never stopped, nor its buffers touched (bsp chip/fm1_src.h says what happens). One not done within
 * BRS_WAIT_US is left to run: silence, a look a block, and once it is done a new stream. All of it on one core, in the
 * audio interrupt.
 * The includer gives the converter: BRS_START(in, n, out, room, hist, st), BRS_DONE(), BRS_END(room, &n, &left, st), a
 * clock BRS_NOW() in BRS_TICKS_US a microsecond, and BRS_MEM, where the buffers live. Host test: tests/bt/bt_rate_hw_test.c */
#define BRS_BLOCK 256u
#define BRS_ROOM 264u                              /* a job's output: its block and a few over */
#define BRS_WAIT_US 2000u                          /* more than a whole job takes: ~1.2 ms at 360 MHz (bsp docs/ACCEL.md: two
                                                    * channels, 875 cycles a sample each) */

static int16_t brs_in[BRS_BLOCK * 2u] BRS_MEM __attribute__((aligned(4)));
static int16_t brs_out[BRS_ROOM * 2u] BRS_MEM __attribute__((aligned(4)));
static uint16_t brs_hist[48] BRS_MEM __attribute__((aligned(4)));
static struct {
    struct fm1_src_st st;
    uint32_t n;                                    /* frames gathered of this block */
    uint8_t busy, stuck, fresh, skip;              /* a job out; past its wait; a new stream asked; this block not converted */
} brs;

static void brs_reset(void) { brs.n = 0; brs.fresh = 1; }   /* a new stream, from the next block (once no job runs) */

static uint32_t brs_take(const int16_t **out)      /* before a block's first frame (brs.n 0) -> the frames to send now */
{
    uint32_t k = 0, left, i, t0;
    *out = 0;
    brs.skip = 0;
    if (brs.busy) {
        t0 = BRS_NOW();
        while (!BRS_DONE())
            if (brs.stuck || BRS_NOW() - t0 >= BRS_WAIT_US * BRS_TICKS_US) {
                brs.stuck = brs.skip = 1;          /* (left to run: this block is dropped, its buffers are the job's) */
                return BRS_BLOCK;
            }
        BRS_END(BRS_ROOM, &k, &left, &brs.st);
        brs.busy = 0;
        if (brs.stuck)
            brs.stuck = 0, brs.fresh = 1;          /* (its frames are too old) */
        else if (!brs.fresh && k <= BRS_ROOM) {
            *out = brs_out;
            return k;
        }
    }
    if (brs.fresh) {
        for (i = 0; i < sizeof brs_hist / sizeof brs_hist[0]; i++)
            brs_hist[i] = 0;
        brs.st.phase = brs.st.place = 0;
        brs.fresh = 0;
    }
    return BRS_BLOCK;
}

static void brs_put(int l, int r)                  /* a frame of the block; its last starts the job */
{
    if (!brs.skip) {
        brs_in[2u * brs.n] = (int16_t)l;
        brs_in[2u * brs.n + 1u] = (int16_t)r;
    }
    if (++brs.n < BRS_BLOCK)
        return;
    brs.n = 0;
    if (brs.skip)
        return;
    BRS_START(brs_in, BRS_BLOCK, brs_out, BRS_ROOM, brs_hist, &brs.st);
    brs.busy = 1;
}

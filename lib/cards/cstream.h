/* SPDX-License-Identifier: MPL-2.0 */
/* Card samples (fm1-base, fm1.toml card_samples): samples played from the SD card, any WAV the card holds: 8, 16, 24 or
 * 32-bit PCM or 32-bit float, mono or stereo, any rate (docs/card/STREAMING.md).
 *
 * A sample on the card (cs_src_t) is a file the main loop opened (card.c cs_open): its format, where its frames start,
 * its own loop, and the card's sectors that hold it (a run per fragment, from FatFs's fast seek: a stream never reads
 * the FAT). It holds no pointer, so it can be kept in flash (cstore.c, beside the sample's start).
 *
 * The sample's start (its head: the first frames as int16) is kept where the audio can read it at any time (flash on
 * the FM-1). A note starts at once from it; the card has the head's length to deliver what follows.
 *
 * A stream (cs_stream_t) is a voice's way through a sample: from the frame `at`, to `end`, or round the loop [ls, le)
 * for ever, all in the file's frames; the way's frame L is the file's cs_file_frame(st, L) (a loop's second pass is
 * frames le, le + 1 ... of the way, the file's ls, ls + 1 ...), so the ring simply runs on. Its ring of int16 frames
 * (the sample's channels, interleaved) is filled by the main loop (card.c cs_pump) ahead of where the voice reads.
 * The voice reads forward only (a reverse play is not streamed).
 *
 * Threads: cs_start, cs_stop and cs_play in the audio render (cs_play on either core: a render never runs while the
 * main loop does, cuts.c); cs_pump in the main loop. The ring's frames [base, hi) are the pump's, published by hi
 * under plat_lock (so a restart, which moves gen, never meets a half-published fill); the voice publishes rd, the
 * first frame it still needs, and the pump never writes past rd + cap. A frame the voice wants that is neither in the
 * head nor in the ring yet plays as silence and is counted (dry). */
#pragma once
#include <stdint.h>

enum { CS_U8 = 1, CS_S16, CS_S24, CS_S32, CS_F32,      /* a file's frames */
       CS_DD4 };                         /* 4-bit DPCM in a packed file (cdd.h): fps frames a sector, in units
                                          * that each decode alone (blocks of 32 within one carry on) */
#ifndef CS_SR
#define CS_SR 44100.0f                   /* the voices' output rate (the app's; LOOM-8: synth.h SY_SR): their frames a second */
#endif
#define CS_NCUT 32                       /* slice points a sample keeps, at most (its cue markers) */
#define CS_RUNS 12                       /* fragments a streamed file may have (more: CS_E_FRAG) */
#define CS_NO_LOOP 0u

typedef struct {
    uint32_t fsec;                       /* the file's sector this run starts at (from the file's start) */
    uint32_t lba;                        /* the card's sector it is */
    uint32_t n;                          /* sectors */
} cs_run_t;

typedef struct {
    uint32_t frames;                     /* in the file */
    uint32_t data;                       /* the first frame's byte in the file */
    uint32_t rate;                       /* Hz */
    uint32_t ls, le;                     /* its own loop, file frames [ls, le) (le CS_NO_LOOP: none): a WAV's smpl chunk */
    uint8_t ch;                          /* 1 or 2: the ring's and the head's channels too */
    uint8_t fmt;                         /* CS_U8 .. CS_F32 */
    uint8_t bpf;                         /* bytes a frame in the file */
    uint8_t nrun;
    uint16_t fps;                        /* CS_DD4: frames a sector (1016 mono, 504 stereo); else 0 */
    uint8_t root;                        /* its root note, a WAV's smpl chunk's (MIDI unity note); 0: none said (60) */
    uint8_t ncut;                        /* its slice points, a WAV's cue markers: 0 none, else 2..CS_NCUT (slice 1 at
                                          * the start, then a slice from each marker) */
    uint8_t cut[2 * CS_NCUT];            /* each slice's start as a fraction of the frames, 16-bit (f * 65536 / frames,
                                          * low byte first), in order: LOOM-8's sample points' layout (smp_cut_at) */
    cs_run_t run[CS_RUNS];
} cs_src_t;

typedef struct {
    /* the voice's (set by cs_start; the pump reads them) */
    const cs_src_t *volatile src;        /* 0: idle */
    const int16_t *head;                 /* the file's frames h0 .. h0 + head_n - 1, as cs_head_bytes keeps them */
    uint32_t h0, head_n;
    uint32_t end;                        /* the way's end (no loop) */
    uint32_t ls, le;                     /* the loop it goes round (le CS_NO_LOOP: none) */
    volatile uint32_t lx;                /* (cs_loop_exit) the way's frame where the loop is left: from there the file
                                          * from le on, to end (0: round for ever) */
    uint8_t ch;
    uint8_t rdv;                         /* 1: the voice moves rd itself (tulle: its grains' earliest frame), cs_win doesn't */
    uint8_t hpk;                         /* 1: the head packed (cs_pk_bytes: DD4 blocks from h0 on): a slice start kept
                                          * (cstore.c), read through the DD4 blocks; the ring as the file's (int16, or
                                          * DD4 tiles) */
    uint8_t scat;                        /* 1: the ring a cache of places (DD4 only): the pump reads only the place the
                                          * voice asks for (sw_at, sw_n), anywhere in the file (tulle's spray) */
    volatile uint32_t sw_at, sw_n;       /* (scat) the frames the voice wants next (sw_n 0: none) */
    /* the ring */
    int16_t *ring;                       /* cap frames of ch int16 each (cap a power of two) */
    uint32_t cap;
    volatile uint32_t base;              /* the way's first frame the ring was to hold, this start */
    volatile uint32_t hi;                /* the ring holds the way's frames [max(base, hi - cap), hi) */
    volatile uint32_t rd;                /* the first frame the voice still needs */
    volatile uint32_t gen;               /* moves at each start and stop */
    volatile float fps;                  /* the way's frames a second the voice reads now (the pump's urgency) */
    volatile uint32_t dry;               /* frames the voice wanted that were not there (silence), since the start */
    int16_t hold[2];                     /* (cs_play) the last frame given, held while the next is not there yet */
    uint16_t hold_n;                     /* (cs_play) output frames held in a row: the voice waits, up to CS_HOLD_MAX */
    volatile uint32_t wq;                /* CS_DD4: the ring's tiles written since the start (the pump's) */
    /* the pump's own (the main loop's): the start it fills for, the frame it fills next, a frame's first bytes it has
     * (a frame that straddles two reads) */
    uint32_t p_gen, p_at;
    uint8_t p_carry[8], p_nc;
    uint8_t scat_r;                      /* (the voice's) the tile last found: the next search starts there (any value is
                                          * right, it only saves time) */
} cs_stream_t;

/* a card sample's entry in the flash cache (cstore.c): sector-aligned, its start (head_n frames of ch int16) at
 * CS_ENT_HEAD. Committed by its magic, written last; dead when `dead` is 0 */
/* a card sample's slice starts in the flash cache (cstore.c): short copies of the file from frames where slices start,
 * as cs_head_bytes keeps them, each from its frame f0 (CS_DD4: a multiple of fps), nf frames, at byte off of the entry.
 * For the slot's entry of sequence hseq only. Sector-aligned, committed by its magic, written last; dead when `dead` is
 * 0. Its data from CS_ENT_HEAD */
#define CS_NCH 48
typedef struct { uint32_t f0; uint16_t nf, off; } cs_chunk_t;   /* (off in 4-byte units) */
typedef struct {
    uint32_t magic;
    uint32_t dead;
    uint32_t seq;
    uint8_t slot, nsec, n, rsv;
    uint32_t hseq;
    cs_chunk_t c[CS_NCH];
} cs_chunks_t;
#define CS_PATH 256
#define CS_ENT_HEAD 576u                 /* (512 until 2026-12-07: the entry grew by the slice points) */
typedef struct {
    uint32_t magic;
    uint32_t dead;                       /* 0xFFFFFFFF live, 0 dead */
    uint32_t seq;                        /* the later of two for one slot wins */
    uint8_t slot, nsec, root, h0u;       /* its user slot, its sectors, the note that plays it at its rate; where its
                                          * start begins, in CS_H0_UNITs (a lean number's: cse_load_bg_from; else 0) */
    uint32_t fsize, fdate;               /* the file it was made from: its size, its date and time (FatFs's) */
    uint32_t head_n;
    cs_src_t src;
    char name[12];
    char path[CS_PATH];                  /* from the card's root, 0-terminated */
} cs_ent_t;
/* (the render) a voice's stream of entry e started at frame a with no start in flash for it: noted, and the slice starts
 * the notes hit are written first (cstore.c cse_tick) */
void cse_miss(const cs_ent_t *e, uint32_t a);
#define CS_H0_UNIT(s) ((s)->fmt == CS_DD4 ? (uint32_t)(s)->fps : 256u)
/* the file's frame where the entry's start (cs_ent_head, head_n frames) begins */
static inline uint32_t cs_ent_h0(const cs_ent_t *e) { return (uint32_t)e->h0u * CS_H0_UNIT(&e->src); }
static inline const int16_t *cs_ent_head(const cs_ent_t *e) { return (const int16_t *)(const void *)((const uint8_t *)e + CS_ENT_HEAD); }
/* a card sample's copies at half (0) and a quarter (1) of its rate in the flash cache (cstore.c; docs/card/MIPS.md):
 * each one's file on the card (src) and its start, head_n frames of ch int16 at byte off of the entry, so a note played
 * an octave or two up starts at once from it. For the slot's entry of sequence hseq only. Sector-aligned, committed by
 * its magic, written last; dead when dead is 0 */
typedef struct {
    uint32_t magic;
    uint32_t dead;
    uint32_t seq;
    uint8_t slot, nsec, n, rsv;
    uint32_t hseq;
    uint32_t head_n[2], off[2];
    cs_src_t src[2];
} cs_mips_t;
extern const cs_mips_t *cse_mips_of[];          /* each number's copies at lower rates (cstore.c), for the render */
static inline const int16_t *cs_mips_head(const cs_mips_t *m, int i) { return (const int16_t *)(const void *)((const uint8_t *)m + m->off[i]); }
/* the source's outline kept with the copies (card.h CS_OL_N columns, lowest and highest each), after the quarter
 * copy's start; 0: none (rsv bit 0) */
static inline const int8_t *cs_mips_outline(const cs_mips_t *m)
{
    return m->rsv & 1u ? (const int8_t *)(const void *)((const uint8_t *)m + ((m->off[1] + m->head_n[1] * 2u * m->src[1].ch + 3u) & ~3u)) : 0;
}

/* frame L of the way: the file's frame */
/* The packed format (cdd.h: 4-bit DPCM, its prediction carried from block to block within a unit): a sector holds 7
 * mono units of 128 frames or 2 stereo pairs of 224. */
#include "cdd.h"
/* frames j .. j + 31 (j a multiple of 32) of a packed sector into blk: both channels (a mono one twice); prev: block
 * j - 32's as this gave it, or 0 (decoded from its unit's start then) */
void cs_dd4_block(const uint8_t *sec, uint32_t j, int ch, int16_t *blk, const int16_t *prev);
#define CS_DD4_FPS(ch) ((ch) == 1 ? 896u : 448u)

/* A CS_DD4 stream's ring holds the DD4 as the card has it: cap tiles of one sector each, then a sector that says
 * where each tile's frames go (written by the pump with the tile) and keeps the voice's decoder (the render's: valid
 * for the start cgen). Tile q (from 0 at the start) sits at q % cap; its n frames are the way's L0 .. L0 + n - 1, the
 * sector's frames skip .. skip + n - 1. The pump writes a tile only once the voice is past the one it replaces. The
 * ring 4 times as long as its frames would be as int16, and every sector read whole */
#define CS_TILES 31
typedef struct {                         /* a DD4 block decoded (from the ring's tiles or the head) */
    uint32_t gen;                        /* the start it is for */
    uint32_t L0;                         /* the way's frames L0 .. L0 + n - 1 are blk[(off ..) * 2] */
    uint16_t n, off;
    uint32_t f0;                         /* the file's frame of blk's first (the next block carries on from it) */
    int16_t blk[64];                     /* both channels (a mono one twice) */
} cs_blk_t;
typedef struct {
    uint32_t L0[CS_TILES];
    uint16_t skip[CS_TILES], n[CS_TILES];
    cs_blk_t b;                          /* the voice's block */
    uint32_t steps;                      /* (the test's: frames decoded) */
    uint32_t sec0;                       /* the file's sector tile 0 holds (no loop: tile q holds sector sec0 + q) */
    uint16_t clk, mk, use[CS_TILES];     /* (scat) the pump's clock (a read), the voices' last marking pass's clock,
                                          * each tile's when last marked or loaded: one marked before the last pass
                                          * replaced, the longest ago first (not by reads since: several reads come
                                          * between two passes, 2026-12-08 dropouts) */
    uint32_t rq_sec[8];                  /* (scat) the sectors the grains read next (their pass's list: rq_sec[i] ..
                                          * + rq_n[i] - 1), read before new places, so a grain streams as it plays */
    uint8_t rq_n[8];
    volatile uint8_t nrq;
} cs_tiles_t;
_Static_assert(sizeof(cs_tiles_t) <= 512, "cs_tiles_t: one sector");
/* (a packed ring's cap: 2 .. CS_TILES tiles. A cap counted for another file (frames: a 16-bit one's, the stream
 * restarted on the other core meanwhile) put the tiles megabytes past the ring, in the chip's registers: writes there
 * crashed the FM-1 later, anywhere, 2026-12-09) */
#define CS_TILES_OK(cap) ((uint32_t)(cap) - 2u <= CS_TILES - 2u)
static inline cs_tiles_t *cs_tiles(const cs_stream_t *st)   /* (its callers check CS_TILES_OK first) */
{
    return (cs_tiles_t *)(void *)((uint8_t *)st->ring + st->cap * 512u);
}
/* a ring of bytes for src: its cap (frames, a power of two; CS_DD4: tiles) */
static inline uint32_t cs_cap_of(const cs_src_t *src, uint32_t bytes)
{
    if (src->fmt == CS_DD4) {
        const uint32_t t = bytes / 512u - 1u;
        return t > CS_TILES ? CS_TILES : t;
    }
    return bytes / 2u / src->ch;
}

/* a head of n frames as it is kept: a DD4 sample's as its sectors (n a multiple of fps, or the file's end), any other's
 * as int16 frames */
static inline uint32_t cs_head_bytes(const cs_src_t *s, uint32_t n)
{
    return s->fmt == CS_DD4 ? (n + s->fps - 1u) / s->fps * 512u : n * 2u * s->ch;
}
/* frames [0, n) of a ch-channel sound packed as DD4 sectors of CS_DD4_FPS(ch) frames, the last cut to the units it
 * holds: its bytes (a slice start kept, cstore.c) */
static inline uint32_t cs_pk_bytes(int ch, uint32_t n)
{
    const uint32_t fps = CS_DD4_FPS(ch);
    return n / fps * 512u + (n % fps + CS_UF(ch) - 1u) / CS_UF(ch) * (uint32_t)ch * CS_UB(ch);
}
/* (the audio render) frames [w, w + 33) of a head of head_n frames as one channel (a stereo one's two at half), 0 past
 * it: a sample engine's window (LOOM-8: dsp/sample.c smp_fill). prev: a mono head's window w - 32 as this gave it, or
 * 0 */
void cs_head_win(const cs_src_t *s, const int16_t *head, uint32_t head_n, uint32_t w, int16_t *o, const int16_t *prev);

static inline uint32_t cs_file_frame(const cs_stream_t *st, uint32_t L)
{
    if (st->le == CS_NO_LOOP || L < st->le)
        return L;
    const uint32_t lx = st->lx;
    if (lx && L >= lx)                           /* (the loop left: the file after it) */
        return st->le + (L - lx);
    return st->ls + (L - st->ls) % (st->le - st->ls);
}
/* the file's frame its segment from way frame L ends at: the loop's end, or the file's (the loop left, or none) */
static inline uint32_t cs_seg_end(const cs_stream_t *st, uint32_t L)
{
    return st->le == CS_NO_LOOP || (st->lx && L >= st->lx) ? st->end : st->le;
}
/* the way's end (UINT32_MAX: it loops for ever) */
static inline uint32_t cs_way_end(const cs_stream_t *st)
{
    const uint32_t lx = st->lx;
    return st->le == CS_NO_LOOP ? st->end : lx ? lx + (st->end - st->le) : 0xFFFFFFFFu;
}
/* (the audio render) the loop left at the end of a pass (a sustain loop, the key let go): the first pass that starts
 * past what the ring holds and what the pump may be reading into it (a ring's worth past hi), so nothing read changes;
 * from there the file plays on from the loop's end to its end */
void cs_loop_exit(cs_stream_t *st, uint32_t at);

/* (the audio render) the stream plays src from the file's frame `at`, to `end` (clipped to the file), or round
 * [ls, le) when le > ls (CS_NO_LOOP: no loop); head: the file's frames h0 .. h0 + head_n - 1 kept in flash (its start,
 * h0 0, or a slice's start: CS_DD4 h0 a multiple of fps). A ring (st->ring, st->cap) may be there or not (cap 0: the
 * head alone, the rest dry) */
void cs_start(cs_stream_t *st, const cs_src_t *src, const int16_t *head, uint32_t h0, uint32_t head_n, uint32_t at,
              uint32_t end, uint32_t ls, uint32_t le);
/* (the audio render) the file's frames [w, w + 33) as one channel (a stereo one's two at half) from a stream with no
 * loop, its head or its ring: 0 where not there (counted dry from its start on). The voice needs nothing before w now
 * (rd). A sample engine's window (LOOM-8: sample.c smp_fill, slices streamed) */
void cs_win(cs_stream_t *st, uint32_t w, int16_t *o);
/* cs_win, carried on from the window before w (w - 32 .. w - 1) on a scattered DD4 stream, so no unit is decoded again,
 * when that window's frames were the file's just before: from h, the reader's own history (both channels' last three,
 * h[0..5], kept by the call before when *hv is 1: this call keeps them for the next, and sets *hv), else, mono, from
 * prev (the window cs_win gave); all 0 as cs_win */
void cs_win_on(cs_stream_t *st, uint32_t w, int16_t *o, const int16_t *prev, int16_t *h, int16_t *hv);
void cs_stop(cs_stream_t *st);
/* (scat) frames f .. f + n - 1 of st's file all there (its start in flash, or the ring's tiles): 1 */
int cs_scat_has(cs_stream_t *st, uint32_t f, uint32_t n);
/* (scat) the frames there in a row from f on (dir > 0) or down from f (dir < 0), up to max */
uint32_t cs_scat_run(cs_stream_t *st, uint32_t f, int dir, uint32_t max);
/* up to m frames from the way's frame *pos + *fr, inc frames a frame (inc > 0), linearly interpolated, into l and r
 * (a mono sample: the same into both; r 0: l alone, a stereo sample's two channels summed at half). Returns the frames
 * written: fewer than m at the way's end. Silence where a frame is not there yet (st->dry). peek: reads without
 * telling the pump it moved on (a second read position, ahead of the voice's: a loop's crossfade) */
int cs_play(cs_stream_t *st, uint32_t *pos, float *fr, float inc, float *l, float *r, int m, int peek);
/* (the render) the same backwards: from *pos (less *fr) down, a frame at a time, interpolated between a frame and the one
 * before it, to frame lo at the least; the frames played (fewer: *pos went below lo). No loop (a scattered
 * stream's, or a sample kept whole in flash) */
int cs_play_back(cs_stream_t *st, int32_t *pos, float *fr, float inc, int32_t lo, float *l, float *r, int m);

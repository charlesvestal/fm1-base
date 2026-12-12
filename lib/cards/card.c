/* SPDX-License-Identifier: MPL-2.0 */
/* Card samples, the main loop's side (card.h). In the unity build with fm1.toml card_samples (FM1B_CARDS); on its own in
 * tests/host/cstream_test.c, which gives it FatFs on a volume in memory and the plat_* it calls. */
#ifdef PLAT_HOST
#include <string.h>                                /* (on the FM-1: felucca-bsp's chip/libc.c, in the unity build) */
#endif
#include "card.h"
#include "plat.h"
#include "fatfs/ff.h"

static uint32_t le16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return le16(p) | le16(p + 2) << 16; }

/* ---- the WAV header ---- */
/* the slice points from cue markers q (n of them, file frames, any order): slice 1 at the start, then one from each
 * marker inside the sample, each slice CS_CUT_MIN frames or more (one closer than that to the last left out) */
#define CS_CUT_MIN 64u
static void cuts_from(cs_src_t *s, uint32_t *q, uint32_t n)
{
    uint32_t last = 0, k = 1;
    for (uint32_t i = 1; i < n; i++)             /* (in order) */
        for (uint32_t j = i; j > 0 && q[j - 1] > q[j]; j--) {
            const uint32_t t = q[j];
            q[j] = q[j - 1];
            q[j - 1] = t;
        }
    s->ncut = 0;
    memset(s->cut, 0, 2);                        /* (slice 1: from the start) */
    for (uint32_t i = 0; i < n && k < CS_NCUT; i++) {
        if (q[i] < last + CS_CUT_MIN || q[i] + CS_CUT_MIN > s->frames)
            continue;
        uint32_t r = q[i], f = 0;                /* (q[i] * 65536 / frames, its 16 bits one at a time: no 64-bit
                                                  * division) */
        for (int b = 0; b < 16; b++) {
            r <<= 1;
            f <<= 1;
            if (r >= s->frames) {
                r -= s->frames;
                f |= 1u;
            }
        }
        s->cut[2 * k] = (uint8_t)f;
        s->cut[2 * k + 1] = (uint8_t)(f >> 8);
        last = q[i];
        k++;
    }
    if (k >= 2)
        s->ncut = (uint8_t)k;
}
int cs_wav_parse(cs_rd_fn rd, void *ctx, uint32_t size, cs_src_t *s)
{
    uint8_t h[40];
    uint32_t off = 12, tag = 0, bits = 0, align = 0, dlen = 0, cue[CS_NCUT], ncue = 0;
    int have_fmt = 0, have_data = 0;
    memset(s, 0, sizeof *s);
    if (size >= 512 && rd(ctx, 0, h, 24) == 0 && !memcmp(h, "CSP1", 4)) {   /* a packed copy */
        s->ch = h[5];
        s->root = h[6];
        s->rate = le32(h + 8);
        s->frames = le32(h + 12);
        s->ls = le32(h + 16);
        s->le = le32(h + 20);
        s->data = 512;
        if (s->ch < 1 || s->ch > 2 || !s->rate || (h[4] != CSP_PCM && h[4] != CSP_DD4) || h[7] != CSP_VERSION)
            return CS_E_FMT;
        if (rd(ctx, 24, h, 1) == 0 && h[0] >= 2u && h[0] <= CS_NCUT &&   /* (its source's slice points, as kept) */
            rd(ctx, 25, s->cut, 2u * h[0]) == 0)
            s->ncut = h[0];
        else
            memset(s->cut, 0, sizeof s->cut);
        if (h[4] == CSP_PCM) {
            s->fmt = CS_S16;
            s->bpf = (uint8_t)(2u * s->ch);
            if (s->frames > (size - 512u) / s->bpf)
                return CS_E_FMT;
        } else {
            s->fmt = CS_DD4;
            s->fps = (uint16_t)CS_DD4_FPS(s->ch);
            if ((s->frames + s->fps - 1u) / s->fps > (size - 512u) / 512u)
                return CS_E_FMT;
        }
        if (!s->frames)
            return CS_E_EMPTY;
        if (!(s->ls < s->le && s->le <= s->frames))
            s->ls = s->le = CS_NO_LOOP;
        return 0;
    }
    if (size < 12 || rd(ctx, 0, h, 12) || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4))
        return CS_E_FMT;
    for (int chunks = 0; off + 8 <= size && chunks < 64; chunks++) {
        if (rd(ctx, off, h, 8))
            return CS_E_IO;
        const uint32_t len = le32(h + 4), body = off + 8;
        const uint32_t room = size - body;
        if (!memcmp(h, "fmt ", 4)) {
            if (len < 16 || len > room || rd(ctx, body, h, len < 40 ? len : 40))
                return CS_E_FMT;
            tag = le16(h);
            if (tag == 0xFFFEu && len >= 40)
                tag = le16(h + 24);         /* WAVE_FORMAT_EXTENSIBLE: its subformat's first two bytes */
            s->ch = (uint8_t)le16(h + 2);
            s->rate = le32(h + 4);
            align = le16(h + 12);
            bits = le16(h + 14);
            have_fmt = 1;
        } else if (!memcmp(h, "data", 4)) {
            s->data = body;
            dlen = len > room ? room : len;   /* (a recording cut short, or a streaming writer's 0xFFFFFFFF) */
            have_data = 1;
        } else if (!memcmp(h, "cue ", 4) && len >= 4 && len <= room) {   /* (markers: a slice from each) */
            uint8_t pt[24];
            const uint32_t n = rd(ctx, body, h, 4) ? 0u : le32(h);
            for (uint32_t i = 0; i < n && 4u + 24u * (i + 1u) <= len && ncue < CS_NCUT; i++)
                if (rd(ctx, body + 4u + 24u * i, pt, 24) == 0)
                    cue[ncue++] = le32(pt + 20);   /* (dwSampleOffset: its frame) */
        } else if (!memcmp(h, "smpl", 4) && len >= 36 && len <= room) {
            uint8_t lp[24];
            if (rd(ctx, body + 12, lp, 4) == 0 && le32(lp) >= 1u && le32(lp) <= 127u)
                s->root = (uint8_t)le32(lp);  /* (its MIDI unity note) */
            if (len >= 36 + 24 && rd(ctx, body + 28, h, 4) == 0 && le32(h) > 0 && rd(ctx, body + 36, lp, 24) == 0) {
                s->ls = le32(lp + 8);
                s->le = le32(lp + 12) + 1u;   /* (the WAV's end is the loop's last frame) */
            }
        }
        if (len > room)
            break;
        off = body + len + (len & 1u);
    }
    if (!have_fmt || !have_data)
        return CS_E_FMT;
    if (s->ch < 1 || s->ch > 8 || s->rate == 0)
        return CS_E_FMT;
    if (s->ch > 2)
        return CS_E_CH;
    if (tag == 1u && (bits == 8 || bits == 16 || bits == 24 || bits == 32))
        s->fmt = (uint8_t)(bits == 8 ? CS_U8 : bits == 16 ? CS_S16 : bits == 24 ? CS_S24 : CS_S32);
    else if (tag == 3u && bits == 32)
        s->fmt = CS_F32;
    else
        return CS_E_CODEC;
    s->bpf = (uint8_t)(s->ch * bits / 8u);
    if (align != s->bpf)
        return CS_E_FMT;
    s->frames = dlen / s->bpf;
    if (!s->frames)
        return CS_E_EMPTY;
    if (!(s->ls < s->le && s->le <= s->frames))
        s->ls = s->le = CS_NO_LOOP;
    cuts_from(s, cue, ncue);
    return 0;
}

void cs_conv(const uint8_t *b, int fmt, int ch, int16_t *o)
{
    for (int c = 0; c < ch; c++) {
        switch (fmt) {
        case CS_U8:
            o[c] = (int16_t)(((int)b[0] - 128) * 256);
            b += 1;
            break;
        case CS_S16:
            o[c] = (int16_t)le16(b);
            b += 2;
            break;
        case CS_S24:
            o[c] = (int16_t)le16(b + 1);
            b += 3;
            break;
        case CS_S32:
            o[c] = (int16_t)le16(b + 2);
            b += 4;
            break;
        default: {                          /* CS_F32 */
            union { uint32_t u; float f; } v;
            v.u = le32(b);
            float x = v.f * 32768.0f;
            if (!(x == x))                  /* (a NaN: silence) */
                x = 0.0f;
            x = x > 32767.0f ? 32767.0f : x < -32768.0f ? -32768.0f : x;
            o[c] = (int16_t)(x + (x < 0.0f ? -0.5f : 0.5f));
            b += 4;
            break;
        }
        }
    }
}

/* ---- the packed format (cdd.h), a sector at a time ---- */
/* frames [skip, skip + n) of the packed sector b (ch channels) into dst */
static void dd_sector(const uint8_t *b, int ch, uint32_t skip, uint32_t n, int16_t *dst)
{
    int16_t blk[64], pv[64];
    int have = 0;
    for (uint32_t j = skip & ~31u; j < skip + n; j += 32u) {
        cdd_sector_block(b, j, ch, blk, have ? pv : 0);
        for (int k = 0; k < 64; k++)
            pv[k] = blk[k];
        have = 1;
        for (uint32_t k = j < skip ? skip - j : 0u; k < 32u && j + k < skip + n; k++)
            for (int c = 0; c < ch; c++)
                dst[(j + k - skip) * (uint32_t)ch + (uint32_t)c] = blk[k * 2u + (uint32_t)c];
    }
}

/* (the encoder, cs_dd_put: dd4enc.c, at -O2) */

/* ---- opening a file ---- */
cs_stat_t cs_stat;
static uint8_t cs_buf0[CS_BOUNCE * 512] __attribute__((aligned(4)));   /* the pump's reads (DMA: aligned, main RAM) */
static uint8_t *cs_buf = cs_buf0;
static uint8_t cs_bn = CS_BOUNCE;               /* (its sectors: the app's bigger one, cs_bounce) */
static uint8_t cs_next_n = CS_BOUNCE;           /* (cs_bounce's, for the pump to take: beside cs_bn, no padding) */
#define CS_BUF_BYTES (cs_bn * 512u)
/* a bigger buffer for the pump's reads (main RAM, aligned, n sectors): a read up to n sectors at once, each card
 * command's 1-5 ms shared by more (4 a read kept the user's card at ~330-400 KB/s: three high notes on a long file ran
 * dry, 2026-12-09). b 0: the pump's own again. Called from the render or the main loop; the pump takes it at the
 * start of its next pass (bounce_take), never during a read; cs_bounce_held says when a buffer given back is free */
static uint8_t *volatile cs_next;          /* the buffer the pump takes next (cs_buf0: its own), 0 none */
void cs_bounce(uint8_t *b, uint32_t n)
{
    if (b && (n < CS_BOUNCE || n > 255u))
        return;
    cs_next_n = (uint8_t)(b ? n : CS_BOUNCE);
    cs_next = b ? b : cs_buf0;
}
int cs_bounce_held(const uint8_t *b) { return cs_buf == b || cs_next == b; }
static void bounce_take(void)              /* (main loop, between reads) */
{
    uint8_t *const b = cs_next;
    if (b) {
        cs_bn = b == cs_buf0 ? CS_BOUNCE : cs_next_n;
        cs_buf = b;
        __asm__ volatile("" ::: "memory");
        cs_next = 0;                       /* (after: b is held, cs_bounce_held, until the pump is on it; a post this
                                            * clears is posted again, synth.c) */
    }
}
static int fil_rd(void *ctx, uint32_t off, void *buf, uint32_t n)
{
    FIL *f = (FIL *)ctx;
    UINT got = 0;
    if (f_lseek(f, off) != FR_OK || f_read(f, buf, n, &got) != FR_OK || got != n)
        return -1;
    return 0;
}


/* the file just opened: its modified date and time as f_stat gives them (fdate << 16 | ftime), from its folder entry
 * still in the volume's window (FF_FS_TINY) or exFAT's entry block, without walking the folder again (a take's f_stat
 * read 23 sectors in a folder of 250 files, 2026-12-07); 0 when that entry is gone from the window */
uint32_t cs_open_date;
static uint32_t fil_date(const FIL *fp)
{
    const FATFS *fs = fp->obj.fs;
#if FF_FS_EXFAT
    if (fs->fs_type == FS_EXFAT)
        return fs->dirbuf ? (uint32_t)fs->dirbuf[12] | (uint32_t)fs->dirbuf[13] << 8 | (uint32_t)fs->dirbuf[14] << 16 |
                                (uint32_t)fs->dirbuf[15] << 24 : 0u;
#endif
    if (fs->winsect != fp->dir_sect || !fp->dir_ptr)
        return 0u;
    const BYTE *e = fp->dir_ptr;
    return (uint32_t)e[22] | (uint32_t)e[23] << 8 | (uint32_t)e[24] << 16 | (uint32_t)e[25] << 24;
}
int cs_open(const char *path, cs_src_t *s, FIL *keep)
{
    FIL f, *fp = keep ? keep : &f;
    DWORD tbl[2 * CS_RUNS + 2];
    int rc;
    if (f_open(fp, path, FA_READ) != FR_OK)
        return CS_E_IO;
    cs_open_date = fil_date(fp);
    rc = cs_wav_parse(fil_rd, fp, (uint32_t)f_size(fp), s);
    if (rc)
        goto out;
    /* its sectors: FatFs's link map (fast seek), as runs of the card's sectors */
    fp->cltbl = tbl;
    tbl[0] = sizeof tbl / sizeof tbl[0];
    if (f_lseek(fp, CREATE_LINKMAP) != FR_OK) {
        rc = tbl[0] > sizeof tbl / sizeof tbl[0] ? CS_E_FRAG : CS_E_IO;
        fp->cltbl = 0;
        goto out;
    }
    {
        const FATFS *fs = fp->obj.fs;
        uint32_t fsec = 0;
        s->nrun = 0;
        for (const DWORD *t = tbl + 1; t[0]; t += 2) {
            if (s->nrun == CS_RUNS) {
                rc = CS_E_FRAG;
                break;
            }
            cs_run_t *r = &s->run[s->nrun++];
            r->fsec = fsec;
            r->lba = (uint32_t)(fs->database + (LBA_t)fs->csize * (t[1] - 2u));
            r->n = (uint32_t)t[0] * fs->csize;
            fsec += r->n;
        }
    }
    fp->cltbl = 0;
out:
    if (rc || !keep)
        f_close(fp);
    return rc;
}

int cs_read(FIL *f, const cs_src_t *s, uint32_t f0, uint32_t n, int16_t *out)
{
    if (f0 > s->frames || n > s->frames - f0)
        return CS_E_IO;
    if (s->fmt == CS_DD4) {
        while (n) {
            const uint32_t sec = f0 / s->fps, off = f0 % s->fps, k = s->fps - off < n ? s->fps - off : n;
            UINT got = 0;
            if (f_lseek(f, s->data + sec * 512u) != FR_OK || f_read(f, cs_buf, 512, &got) != FR_OK || got != 512)
                return CS_E_IO;
            dd_sector(cs_buf, s->ch, off, k, out);
            out += k * s->ch;
            f0 += k;
            n -= k;
        }
        return 0;
    }
    if (f_lseek(f, s->data + f0 * s->bpf) != FR_OK)
        return CS_E_IO;
    while (n) {
        uint32_t k = CS_BUF_BYTES / s->bpf;
        UINT got = 0;
        if (k > n)
            k = n;
        if (f_read(f, cs_buf, k * s->bpf, &got) != FR_OK || got != k * s->bpf)
            return CS_E_IO;
        for (uint32_t j = 0; j < k; j++, out += s->ch)
            cs_conv(cs_buf + j * s->bpf, s->fmt, s->ch, out);
        n -= k;
    }
    return 0;
}

uint32_t cs_head_frames(const cs_src_t *s, uint32_t bytes)
{
    const uint32_t n = s->fmt == CS_DD4 ? bytes / 512u * s->fps : bytes / (2u * s->ch);
    return n < s->frames ? n : s->frames;
}

int cs_head_get(FIL *f, const cs_src_t *s, uint32_t off, uint32_t n, void *out)
{
    if (s->fmt == CS_DD4) {                  /* (its sectors as they are, through cs_buf: main RAM; past the file's end,
                                              * zeros) */
        uint8_t *o = (uint8_t *)out;
        if (f_lseek(f, s->data + off) != FR_OK)
            return CS_E_IO;
        while (n) {
            const uint32_t k = n < CS_BUF_BYTES ? n : CS_BUF_BYTES;
            UINT got = 0;
            if (f_read(f, cs_buf, k, &got) != FR_OK)
                return CS_E_IO;
            memcpy(o, cs_buf, got);
            memset(o + got, 0, k - got);
            o += k;
            n -= k;
        }
        return 0;
    }
    const uint32_t bpf2 = 2u * s->ch;
    return cs_read(f, s, off / bpf2, n / bpf2, (int16_t *)out);
}

/* ---- packed copies ---- */
int cs_pk_sector(FIL *f, const cs_src_t *s, uint32_t f0, uint32_t n, uint8_t *work, uint8_t *sec)
{
    int rc;
    if (s->fmt != CS_DD4) {
        if ((rc = cs_read(f, s, f0, n, (int16_t *)(void *)work)) == 0)
            cs_dd_put((const int16_t *)(const void *)work, n, s->ch, sec);
        return rc;
    }
    const uint32_t uf = CS_UF(s->ch), ub = CS_UB(s->ch) * s->ch;   /* (a unit's frames; its bytes, its channels') */
    uint32_t have = 0xFFFFFFFFu;
    if (f0 % uf)
        return CS_E_FMT;                         /* (a packed file's units copied whole: from a unit's start only) */
    memset(sec, 0, 512);
    for (uint32_t i = 0; i * uf < n; i++) {
        const uint32_t g = f0 + i * uf, fs = g / s->fps;
        if (fs != have && (rc = cs_head_get(f, s, fs * 512u, 512u, work)) != 0)
            return rc;
        have = fs;
        memcpy(sec + i * ub, work + cdd_unit_off(g % s->fps, s->ch, 0), ub);
    }
    return 0;
}

static FIL pk_fo;                        /* (the copy being written: main loop only, one pack at a time) */
static uint32_t pk_nsec;                 /* (its sectors in all, its header aside) */
static uint32_t pk_per(const cs_src_t *s, int codec) { return codec == CSP_DD4 ? CS_DD4_FPS(s->ch) : 256u / s->ch; }

int cs_pack_begin(const char *src, const char *dst, int codec, uint8_t *work)
{
    cs_src_t s;
    uint8_t *o = work + 2048;
    UINT put;
    int rc;
    if ((rc = cs_open(src, &s, 0)) != 0)
        return rc;
    const uint32_t nsec = (s.frames + pk_per(&s, codec) - 1u) / pk_per(&s, codec);
    pk_nsec = nsec;
    if (f_open(&pk_fo, dst, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK)
        return CS_E_PACK;
    if (f_expand(&pk_fo, (FSIZE_t)(nsec + 1u) * 512u, 1) == FR_OK) {   /* (contiguous: one run to stream) */
        memset(o, 0, 512);
        memcpy(o, "CSP1", 4);
        o[4] = (uint8_t)codec;
        o[5] = s.ch;
        o[6] = s.root;                   /* (0: none said) */
        o[7] = CSP_VERSION;
        o[24] = s.ncut;                  /* (its slice points: the count, then each as cs_src_t keeps them) */
        memcpy(o + 25, s.cut, sizeof s.cut);
        for (int i = 0; i < 4; i++) {
            o[8 + i] = (uint8_t)(s.rate >> (8 * i));
            o[12 + i] = (uint8_t)(s.frames >> (8 * i));
            o[16 + i] = (uint8_t)(s.ls >> (8 * i));
            o[20 + i] = (uint8_t)(s.le >> (8 * i));
        }
        if (f_write(&pk_fo, o, 512, &put) == FR_OK && put == 512)
            return 0;
    }
    f_close(&pk_fo);
    f_unlink(dst);
    return CS_E_PACK;
}

uint32_t cs_pack_pct(void)
{
    const uint32_t done = (uint32_t)f_tell(&pk_fo) / 512u;
    return pk_nsec && done > 1u ? (done - 1u) * 100u / pk_nsec : 0u;
}

int cs_pack_step(const char *src, int codec, uint8_t *work, uint32_t ticks)
{
    const uint32_t t0 = plat_cycles();
    cs_src_t s;
    int16_t *x = (int16_t *)(void *)work;            /* a sector's frames, int16 (1792 B at most) */
    uint8_t *o = work + 2048;                         /* the sector written */
    UINT put;
    FIL pk_fi;                                        /* (the file read: opened again each step) */
    int rc = cs_open(src, &s, &pk_fi);
    if (rc == 0) {
        const uint32_t per = pk_per(&s, codec);
        for (uint32_t f0 = ((uint32_t)f_tell(&pk_fo) / 512u - 1u) * per; f0 < s.frames; f0 += per) {
            const uint32_t n = s.frames - f0 < per ? s.frames - f0 : per;
            if ((rc = cs_read(&pk_fi, &s, f0, n, x)) != 0)
                break;
            if (codec == CSP_DD4) {
                cs_dd_put(x, n, s.ch, o);
            } else {
                memset(o, 0, 512);
                memcpy(o, x, n * 2u * s.ch);
            }
            if (f_write(&pk_fo, o, 512, &put) != FR_OK || put != 512) {
                rc = CS_E_PACK;
                break;
            }
            if (plat_cycles() - t0 >= ticks)
                break;
        }
        f_close(&pk_fi);
        if (rc == 0 && ((uint32_t)f_tell(&pk_fo) / 512u - 1u) * per < s.frames)
            return 1;
    }
    if (f_close(&pk_fo) != FR_OK && !rc)
        rc = CS_E_PACK;
    return rc;
}

void cs_pack_abort(void) { f_close(&pk_fo); }

int cs_pack(const char *src, const char *dst, int codec, uint8_t *work)
{
    int rc = cs_pack_begin(src, dst, codec, work);
    if (rc == 0)
        while ((rc = cs_pack_step(src, codec, work, 0xFFFFFFFFu)) == 1)
            ;
    if (rc)
        f_unlink(dst);
    return rc;
}

/* ---- the pump ---- */
static int cs_lba(const cs_src_t *s, uint32_t fsec, uint32_t *lba, uint32_t *room)
{
    for (int i = 0; i < s->nrun; i++)
        if (fsec - s->run[i].fsec < s->run[i].n) {
            *lba = s->run[i].lba + (fsec - s->run[i].fsec);
            *room = s->run[i].n - (fsec - s->run[i].fsec);
            return 0;
        }
    return -1;
}

/* the frame after `at` that the card must give: past the head (a start in it), else at */
static uint32_t past_head(const cs_stream_t *st, uint32_t at)
{
    uint32_t h = st->h0 + st->head_n < cs_way_end(st) ? st->h0 + st->head_n : cs_way_end(st);
    if (at >= st->h0 && at < h && (st->le == CS_NO_LOOP || h <= st->le))
        return h;
    return at;
}

/* a read planned for a stream: the start it is for, where the ring stood, and what its bytes still owe */
typedef struct {
    uint32_t gen, hi, cap;               /* the start, the ring's end and size it was planned against */
    uint32_t want;                       /* frames it may still put in the ring */
    uint32_t seg;                        /* frames to the file's segment end (a loop's end, or the file's) */
    uint32_t skip;                       /* bytes of the first sector before the next frame's */
} cs_plan_t;

/* the next read for st, up to kmax sectors: their count (0: nothing to do now) and the first's lba, or CS_E_IO. now:
 * whatever room there is, without waiting for room for a bigger read (a sector another stream's read brings: share) */
static int plan(cs_stream_t *st, uint32_t kmax, uint32_t *lba, cs_plan_t *pl, int now)
{
    uint32_t f0 = plat_lock();
    const cs_src_t *s = st->src;
    const uint32_t gen = st->gen, rd = st->rd, cap = st->cap;
    uint32_t hi = st->hi;
    plat_unlock(f0);
    if (!s)
        return 0;
    if (st->p_gen != gen || st->p_at != hi || rd > hi) {   /* a new start, or the voice ran past: begin again here */
        uint32_t at = past_head(st, hi > rd ? hi : rd);   /* (what the head holds the card need not give) */
        if (at != hi) {
            f0 = plat_lock();
            if (st->gen == gen && st->hi == hi)
                st->hi = at;
            plat_unlock(f0);
            hi = at;
        }
        st->p_gen = gen;
        st->p_at = hi;
        st->p_nc = 0;
    }
    const uint32_t end = cs_way_end(st);
    if (s->fmt == CS_DD4) {              /* tiles: whole sectors, as many as the voice is past */
        const uint8_t *const r = (const uint8_t *)st->ring;   /* (once: with the cap read above) */
        if (hi >= end || !CS_TILES_OK(cap) || !r)
            return 0;
        const cs_tiles_t *t = (const cs_tiles_t *)(const void *)(r + cap * 512u);
        const uint32_t wq = st->wq;
        uint32_t q = wq > cap ? wq - cap : 0u, room;
        while (q < wq && t->L0[q % cap] + t->n[q % cap] <= rd)
            q++;                         /* (the oldest tile the voice still needs) */
        const uint32_t freet = cap - (wq - q);
        const uint32_t f = cs_file_frame(st, hi);
        const uint32_t seg = cs_seg_end(st, hi) - f;
        const uint32_t skip = f % s->fps, all = (skip + seg + s->fps - 1u) / s->fps;
        uint32_t k = all < freet ? all : freet;
        /* half the ring at a time (a read's cost is mostly its command: 5 sectors a read kept six slices short on the
         * user's card, 2026-12-06), at least CS_BOUNCE, at most CS_RUN_MIN, unless short (CS_URGENT_MS left) */
        uint32_t kmin = cap / 2u;
        kmin = kmin < CS_BOUNCE ? CS_BOUNCE : kmin > CS_RUN_MIN ? CS_RUN_MIN : kmin;
        if (!now && k < all && k < kmin && (float)(hi - (rd < hi ? rd : hi)) * 1000.0f > CS_URGENT_MS * st->fps)
            return 0;
        if (k > kmax)
            k = kmax;
        if (!k)
            return 0;
        if (cs_lba(s, s->data / 512u + f / s->fps, lba, &room))
            return CS_E_IO;
        if (k > room)
            k = room;
        pl->gen = gen;
        pl->hi = hi;
        pl->cap = cap;
        pl->want = seg;
        pl->seg = seg;
        pl->skip = skip;
        return (int)k;
    }
    if (hi >= end || rd + cap <= hi || !cap)
        return 0;
    const uint32_t f = cs_file_frame(st, hi);
    const uint32_t seg = cs_seg_end(st, hi) - f;   /* frames to the file's segment end */
    const uint32_t space = rd + cap - hi;
    const uint32_t want = space < seg ? space : seg;
    const uint32_t nb = s->data + f * s->bpf + st->p_nc;                  /* the next byte to read */
    const uint32_t need = want * s->bpf - st->p_nc, fsec = nb >> 9, skip = nb & 511u;
    uint32_t k = want == seg ? (need + skip + 511u) / 512u : (need + skip) / 512u, room;
    /* a quarter of the ring at a time (each read starts with a command: 1 to 5 ms on the user's card, measured), at
     * least CS_BOUNCE, at most CS_RUN_MIN sectors (half the ring waited too long in tests/host/cstream_test.c): less
     * only near the segment's end, or when the stream is short (CS_URGENT_MS left) */
    uint32_t kmin = cap * s->bpf / 2048u;
    kmin = kmin < CS_BOUNCE ? CS_BOUNCE : kmin > CS_RUN_MIN ? CS_RUN_MIN : kmin;
    if (!now && k < kmin && want != seg && (float)(hi - (rd < hi ? rd : hi)) * 1000.0f > CS_URGENT_MS * st->fps)
        return 0;
    if (k > kmax)
        k = kmax;
    if (!k)
        return 0;
    if (cs_lba(s, fsec, lba, &room))
        return CS_E_IO;
    if (k > room)
        k = room;
    pl->gen = gen;
    pl->hi = hi;
    pl->cap = cap;
    pl->want = want;
    pl->seg = seg;
    pl->skip = skip;
    return (int)k;
}

/* n bytes read for pl (whole sectors; the first's from pl->skip) into st's ring, under the lock, and only for the
 * start they were read for: the ring is the voice's memory, which a stop meanwhile gave back to the pool (gen moved).
 * 0, or 1: stale (restarted or stopped meanwhile: what was read is the old start's) */
static int take(cs_stream_t *st, cs_plan_t *pl, const uint8_t *b, uint32_t n)
{
    const cs_src_t *s = st->src;
    const uint32_t f0 = plat_lock();
    if (st->gen != pl->gen || st->hi != pl->hi || st->cap != pl->cap || !s) {
        st->p_gen = pl->gen - 1u;
        plat_unlock(f0);
        return 1;
    }
    if (s->fmt == CS_DD4) {              /* whole sectors into the ring's tiles, with their places */
        uint8_t *const ring = (uint8_t *)st->ring;   /* (once each: the second core is not held by the lock) */
        if (!ring || !CS_TILES_OK(pl->cap) || st->cap != pl->cap) {   /* (a cap counted for another file: no tiles) */
            st->p_gen = pl->gen - 1u;
            plat_unlock(f0);
            return 1;
        }
        cs_tiles_t *t = (cs_tiles_t *)(void *)(ring + pl->cap * 512u);
        uint32_t hi = pl->hi;
        for (uint32_t o = 0; o < n && pl->seg; o += 512u) {
            const uint32_t sl = st->wq % pl->cap;
            uint32_t nf = s->fps - pl->skip;
            if (nf > pl->seg)
                nf = pl->seg;
            memcpy(ring + sl * 512u, b + o, 512);
            if (!st->wq)
                t->sec0 = cs_file_frame(st, hi) / s->fps;
            t->L0[sl] = hi;
            t->skip[sl] = (uint16_t)pl->skip;
            t->n[sl] = (uint16_t)nf;
            st->wq++;
            hi += nf;
            pl->want -= nf;
            pl->seg -= nf;
            pl->skip = 0;
        }
        st->p_nc = 0;
        st->hi = hi;
        st->p_at = hi;
        plat_unlock(f0);
        pl->hi = hi;
        return 0;
    }
    const uint32_t hi = pl->hi, total = st->p_nc + n - pl->skip;   /* the carried bytes, then the sectors' from skip */
    uint32_t nf = total / s->bpf, j = 0;
    const uint8_t *p = b + pl->skip;
    const uint32_t mask = pl->cap - 1u;
    int16_t *const ring = st->ring;
    if (nf > pl->want)
        nf = pl->want;
    if (st->p_nc && nf) {
        uint8_t fr[8];
        const uint32_t rest = s->bpf - st->p_nc;
        memcpy(fr, st->p_carry, st->p_nc);
        memcpy(fr + st->p_nc, p, rest);
        cs_conv(fr, s->fmt, s->ch, ring + (hi & mask) * s->ch);
        p += rest;
        j = 1;
    }
    for (; j < nf; j++, p += s->bpf)
        cs_conv(p, s->fmt, s->ch, ring + ((hi + j) & mask) * s->ch);
    if (nf == pl->seg) {
        st->p_nc = 0;                        /* the segment's end: a loop goes on at its start, a byte of its own */
    } else if (nf == 0) {                    /* (the carry and one sector still short of a frame: carry them all) */
        memcpy(st->p_carry + st->p_nc, b + pl->skip, n - pl->skip);
        st->p_nc = (uint8_t)(st->p_nc + n - pl->skip);
    } else {
        const uint32_t left = (uint32_t)(b + n - p);   /* (< bpf: a frame's first bytes) */
        memcpy(st->p_carry, p, left);
        st->p_nc = (uint8_t)left;
    }
    st->hi = hi + nf;
    st->p_at = hi + nf;
    plat_unlock(f0);
    pl->hi = hi + nf;
    pl->want -= nf;
    pl->seg -= nf;
    pl->skip = 0;
    return 0;
}

#if CS_LOWER_RATES
/* ---- half- and quarter-rate copies (docs/CARD-SAMPLES.md) ---- */
/* a 31-tap half-band low-pass (Kaiser, beta 7): flat to 0.2 of the input's rate, 6 dB at 0.25, 30 dB down at 0.3, 73 at
 * 0.35. Taps at odd distances from the centre (the even ones are zero) */
static const float MIP_H[8] = {0.313737466f, -0.093090544f, 0.043988979f, -0.021591902f,
                               0.009804082f, -0.003772472f, 0.001064504f, -0.000125861f};
#define MIP_T 30u                                   /* the frames before a chunk a decimator keeps */
typedef struct {
    int16_t tail[MIP_T * 2u];                        /* the last MIP_T input frames */
    uint32_t pos;                                    /* input frames taken */
    uint32_t m, mmax;                                /* output frames made, and all it makes */
} mip_dec_t;
static struct {
    FIL fi, fo[2];
    cs_src_t s;
    mip_dec_t d[2];
    uint32_t f;                                      /* the source's next frame */
    uint8_t on, oc;                                  /* oc: the outline's column being taken (CS_OL_N < 256) */
    int16_t olo, ohi;                                /* (its lowest and highest so far) */
    const char *dst[2];                              /* (written as mip_tmp names them, renamed when whole) */
} mj;
static uint32_t ol_end(uint32_t c)                   /* the frame the outline's column c ends at */
{
    return c + 1u >= CS_OL_N ? mj.s.frames : (uint32_t)((float)(c + 1u) * ((float)mj.s.frames / (float)CS_OL_N));
}
/* the outline: frames b (k of them, ch channels, from the source's frame f0) taken into their columns; a column done
 * goes into the half copy's header at once (no buffer: a seek there and back). 0 or CS_E_PACK */
static int ol_take(const int16_t *b, uint32_t k, uint32_t ch, uint32_t f0)
{
    for (uint32_t i = 0; i < k; i++) {
        for (uint32_t c = 0; c < ch; c++) {
            const int16_t v = b[i * ch + c];
            mj.olo = v < mj.olo ? v : mj.olo;
            mj.ohi = v > mj.ohi ? v : mj.ohi;
        }
        while (mj.oc < CS_OL_N && f0 + i + 1u >= ol_end(mj.oc)) {
            const uint8_t o[2] = {(uint8_t)(int8_t)(mj.olo >> 8), (uint8_t)(int8_t)(mj.ohi >> 8)};
            const FSIZE_t at = f_tell(&mj.fo[0]);
            UINT put;
            if (f_lseek(&mj.fo[0], CS_OL_AT + 2u * mj.oc) != FR_OK || f_write(&mj.fo[0], o, 2, &put) != FR_OK ||
                put != 2 || f_lseek(&mj.fo[0], at) != FR_OK)
                return CS_E_PACK;
            mj.oc++;
            mj.olo = 32767;
            mj.ohi = -32768;
        }
    }
    return 0;
}
static const char *mip_tmp(int i)                    /* copy i's name while it is made: .CSP -> .CS_ */
{
    static char t[64];
    uint32_t n = 0;
    while (mj.dst[i][n] && n < sizeof t - 1u)
        n++;
    memcpy(t, mj.dst[i], n);
    t[n] = 0;
    if (n)
        t[n - 1] = '_';
    return t;
}

/* b: MIP_T frames of tail, then n new ones (ch channels): out gets the outputs they complete (at most n / 2 + 1), each
 * centred on input frame 2m. Its count */
static uint32_t mip_run(mip_dec_t *d, int16_t *b, uint32_t n, uint32_t ch, int16_t *out)
{
    const uint32_t last = d->pos + n - 1u;            /* (the input frames b holds: pos - MIP_T .. last) */
    uint32_t k = 0;
    memcpy(b, d->tail, MIP_T * 2u * ch);
    while (d->m < d->mmax && 2u * d->m + 15u <= last) {
        const int16_t *x = b + (2u * d->m + MIP_T - d->pos) * ch;
        for (uint32_t c = 0; c < ch; c++) {
            float a = 0.5f * (float)x[c];
            for (uint32_t t = 0; t < 8u; t++)
                a += MIP_H[t] * (float)(x[c + (2u * t + 1u) * ch] + x[(int32_t)c - (int32_t)((2u * t + 1u) * ch)]);
            out[k * ch + c] = (int16_t)(a > 32767.0f ? 32767.0f : a < -32768.0f ? -32768.0f : a);
        }
        k++;
        d->m++;
    }
    memcpy(d->tail, b + n * ch, MIP_T * 2u * ch);
    d->pos += n;
    return k;
}

static int mip_head(FIL *f, const cs_src_t *s, uint32_t div)   /* a copy's header sector, the file made contiguous */
{
    uint8_t o[24];
    const uint32_t fr = (s->frames + div - 1u) / div, per = 256u / s->ch, nsec = (fr + per - 1u) / per;
    const uint32_t v[5] = {s->rate / div, fr, s->le != CS_NO_LOOP ? s->ls / div : 0u, s->le != CS_NO_LOOP ? s->le / div : 0u};
    UINT put;
    if (f_expand(f, (FSIZE_t)(nsec + 1u) * 512u, 1) != FR_OK)
        return CS_E_PACK;
    memset(o, 0, sizeof o);
    memcpy(o, "CSP1", 4);
    o[4] = CSP_PCM;
    o[5] = s->ch;
    o[6] = s->root;
    o[7] = CSP_VERSION;
    for (int i = 0; i < 4; i++)
        for (int b = 0; b < 4; b++)
            o[8 + 4 * i + b] = (uint8_t)(v[i] >> (8 * b));
    if (f_write(f, o, sizeof o, &put) != FR_OK || put != sizeof o || f_lseek(f, 512) != FR_OK)
        return CS_E_PACK;
    return 0;
}

void cs_mip_abort(void)
{
    if (!mj.on)
        return;
    f_close(&mj.fi);
    for (int i = 0; i < 2; i++) {
        f_close(&mj.fo[i]);
        f_unlink(mip_tmp(i));
    }
    mj.on = 0;
}

int cs_mip_begin(const char *src, const char *dh, const char *dq)
{
    cs_mip_abort();
    memset(&mj, 0, sizeof mj);
    if (cs_open(src, &mj.s, &mj.fi) != 0)
        return CS_E_IO;
    mj.dst[0] = dh;
    mj.dst[1] = dq;
    for (int i = 0; i < 2; i++) {
        if (f_open(&mj.fo[i], mip_tmp(i), FA_CREATE_ALWAYS | FA_WRITE) != FR_OK ||
            mip_head(&mj.fo[i], &mj.s, i ? 4u : 2u) != 0) {
            mj.on = 1;
            cs_mip_abort();
            return CS_E_PACK;
        }
        mj.d[i].mmax = (mj.s.frames + (i ? 3u : 1u)) / (i ? 4u : 2u);
    }
    mj.olo = 32767;
    mj.ohi = -32768;
    mj.on = 1;
    return 0;
}

uint32_t cs_mip_pct(void) { return mj.on && mj.s.frames ? (uint32_t)((uint64_t)mj.f * 100u / mj.s.frames) : 0u; }

int cs_mip_step(uint8_t *work)
{
    if (!mj.on)
        return CS_E_IO;
    const uint32_t ch = mj.s.ch, n = 1024u / ch;     /* (frames a chunk: 2 KB as int16) */
    int16_t *b1 = (int16_t *)(void *)work, *b2 = b1 + (MIP_T + n) * ch, *q = b2 + (MIP_T + n / 2u + 1u) * ch;
    uint32_t k = mj.f < mj.s.frames ? mj.s.frames - mj.f : 0u;
    UINT put;
    if (k > n)
        k = n;
    if (k && (cs_read(&mj.fi, &mj.s, mj.f, k, b1 + MIP_T * ch) != 0 || ol_take(b1 + MIP_T * ch, k, ch, mj.f) != 0))
        goto fail;
    memset(b1 + (MIP_T + k) * ch, 0, (n - k) * 2u * ch);   /* (past the end: silence, to flush the filters) */
    mj.f += k;
    const uint32_t k1 = mip_run(&mj.d[0], b1, n, ch, b2 + MIP_T * ch);
    if (k1 && (f_write(&mj.fo[0], b2 + MIP_T * ch, k1 * 2u * ch, &put) != FR_OK || put != k1 * 2u * ch))
        goto fail;
    uint32_t n2 = k1;
    if (mj.d[0].m >= mj.d[0].mmax && n2 < n / 2u) {  /* (the half copy done: silence on, to flush the quarter's) */
        memset(b2 + (MIP_T + n2) * ch, 0, (n / 2u - n2) * 2u * ch);
        n2 = n / 2u;
    }
    const uint32_t k2 = n2 ? mip_run(&mj.d[1], b2, n2, ch, q) : 0u;
    if (k2 && (f_write(&mj.fo[1], q, k2 * 2u * ch, &put) != FR_OK || put != k2 * 2u * ch))
        goto fail;
    if (mj.d[0].m < mj.d[0].mmax || mj.d[1].m < mj.d[1].mmax)
        return 1;
    f_close(&mj.fi);
    for (int i = 0; i < 2; i++) {
        if (f_close(&mj.fo[i]) != FR_OK)
            goto fail_closed;
        f_unlink(mj.dst[i]);
        if (f_rename(mip_tmp(i), mj.dst[i]) != FR_OK)
            goto fail_closed;
    }
    mj.on = 0;
    return 0;
fail_closed:
    for (int i = 0; i < 2; i++)
        f_unlink(mip_tmp(i));
    mj.on = 0;
    return CS_E_PACK;
fail:
    cs_mip_abort();
    return CS_E_PACK;
}

#endif

static void read_t(uint32_t t0, uint32_t k)   /* (cs_stat: a read's time) */
{
    const uint32_t dt = plat_cycles() - t0;
    cs_stat.reads++;
    cs_stat.secs += k;
    cs_stat.rd_sum += dt;
    if (dt > cs_stat.rd_worst)
        cs_stat.rd_worst = dt;
}

/* the most urgent stream not tried yet (the least time to its ring's end at the speed it plays): its index, or -1 */
static int urgent(cs_stream_t *const *st, int n, uint32_t tried)
{
    /* the streams that play straight from the card (a note, a slice, the kits) first while one has less than 200 ms
     * or has run dry; then the caches of places (tulle's grains, a backwards voice: they fade or take a place already
     * in when theirs is late, a gap in a note is heard); then the rest by the time they have left. Tulle's asks went
     * first always (2026-12-08) and a slice's 80 ms start waited till it ran dry, then a dry slice stayed dry behind
     * them (2026-12-09) */
    int best = -1, bs = -1;
    float bt = 0.0f, bst = 0.0f;
    for (int i = 0; i < n; i++) {
        const cs_stream_t *t = st[i];
        if (!t->src || (tried >> i & 1u))
            continue;
        if (t->scat) {                           /* (a cache of places: the grains' next sectors first, then a place
                                                  * asked for) */
            void *const r = t->ring;
            const uint32_t c = t->cap;
            const cs_src_t *const s = t->src;
            const int rq = s && s->fmt == CS_DD4 && r && c > 1u && ((const cs_tiles_t *)(const void *)((const uint8_t *)r + c * 512u))->nrq;
            const float pr = rq ? 0.0f : 1.0f;
            if ((rq || t->sw_n) && (bs < 0 || bst > pr)) {
                bs = i;
                bst = pr;
            }
            continue;
        }
        const uint32_t ahead = t->hi > t->rd ? t->hi - t->rd : 0u;
        const float fps = t->fps > 1.0f ? t->fps : 1.0f;
        /* a stream already dry (its ring empty past its head): among those, the least dry first */
        const float left = ahead == 0u && t->dry ? 1e6f + (float)t->dry : (float)ahead / fps;
        if (best < 0 || left < bt) {
            best = i;
            bt = left;
        }
    }
    if (best >= 0 && (bt < 0.2f || bt >= 1e6f))
        return best;
    return bs >= 0 ? bs : best;
}

/* the sector at lba (b), read for st[from], also into every other stream whose next read starts with it: notes on the
 * same slice all need the same sectors at once (2026-12-06: seven keys mashed on one slice, each read on its own, kept
 * the card busy 8 ms a read and the last notes waited past their starts) */
static void share(cs_stream_t *const *st, int n, int from, uint32_t lba, const uint8_t *b)
{
    for (int i = 0; i < n; i++) {
        cs_plan_t pl;
        uint32_t at;
        if (i != from && st[i]->src && !st[i]->scat && plan(st[i], 1u, &at, &pl, 1) > 0 && at == lba &&
            !take(st[i], &pl, b, 512u))
            cs_stat.shared++;
    }
}

#if FM1B_SD_AHEAD
/* Read ahead (fm1.toml sd_read_ahead: fm1-base's stream, its blocks taken in SPI1's interrupt while the main loop does
 * other work): one read open at a time, for the most urgent stream, CS_RUN sectors at most; each call takes the
 * blocks that came in meanwhile, never waiting for one. The LCD ends the card's side of a read between calls;
 * fm1-base opens it again where it was */
#ifndef CS_RUN
#define CS_RUN 32u
#endif
static struct {
    cs_stream_t *st;                     /* the stream the open read is for (0: none open) */
    cs_plan_t pl;
    uint32_t left;                       /* its sectors still to come */
    uint32_t lba;                        /* the next one's */
    int8_t i;                            /* (its stream's index) */
    uint32_t t0, k;                      /* (cs_stat: when it opened, its sectors) */
} cs_run;
static uint8_t cs_blk[512] __attribute__((aligned(4)));

/* the time a stream has before it runs out: its ring's frames and, while it plays its start in flash, the rest of that
 * (s; 1e9: nothing to read for it) */
static float left_of(const cs_stream_t *t)
{
    if (!t->src || !t->cap || t->hi >= cs_way_end(t))
        return 1e9f;
    uint32_t top = t->hi;
    const uint32_t he = t->h0 + t->head_n;
    if (t->rd >= t->h0 && t->rd < he && he > top)
        top = he;
    return (float)(top > t->rd ? top - t->rd : 0u) / (t->fps > 1.0f ? t->fps : 1.0f);
}
/* another stream about to run out (CS_URGENT_MS) while the open read is for one with twice that ready: the read ends,
 * so a new note's first read doesn't wait behind a long one (a quarter-rate copy's start in flash lasts 29 ms played
 * fast; docs/card/MIPS.md). Not before the read has brought CS_BOUNCE sectors: streams taking turns in smaller reads
 * than that fall behind (measured) */
static int scat_fill(cs_stream_t *st, uint32_t kmax);   /* (below) */
static int run_yields(cs_stream_t *const *st, int n)
{
    if (cs_run.k - cs_run.left < CS_BOUNCE || left_of(cs_run.st) < 2.0f * CS_URGENT_MS * 0.001f)
        return 0;
    for (int i = 0; i < n; i++)
        if (st[i] != cs_run.st && left_of(st[i]) < CS_URGENT_MS * 0.001f)
            return 1;
    return 0;
}
static void run_end(void)
{
    plat_sd_close();
    if (cs_run.st)
        read_t(cs_run.t0, cs_run.k - cs_run.left);
    cs_run.st = 0;
}

int cs_pump(cs_stream_t *const *st, int n, uint32_t max_sec)
{
    uint32_t done = 0, tried = 0;
    int rc = 0, fresh = 0, waited = 0;
    bounce_take();
    if (n > 32)
        n = 32;
    while (done < max_sec) {
        if (cs_run.st && run_yields(st, n))
            run_end();
        if (!cs_run.st) {
            uint32_t lba;
            const int best = urgent(st, n, tried);
            if (best < 0)
                break;
            if (st[best]->scat) {                /* (a cache of places, tulle's or a backwards voice's: a plain read of
                                                  * the places asked for; no run open here. Never served before:
                                                  * grains had only the start in flash, 2026-12-09) */
                if (cs_run.st)
                    run_end();                   /* (the open run ended first: a plain read needs the bus) */
                const int ks = scat_fill(st[best], max_sec - done);
                if (ks <= 0) {
                    if (ks < 0)
                        rc = CS_E_IO;
                    tried |= 1u << best;
                } else
                    done += (uint32_t)ks;
                continue;
            }
            const int k = plan(st[best], CS_RUN, &lba, &cs_run.pl, 0);
            if (k <= 0) {
                if (k < 0)
                    rc = CS_E_IO;
                tried |= 1u << best;
                continue;
            }
            if (plat_sd_read_open(lba, (uint32_t)k)) {
                rc = CS_E_IO;
                tried |= 1u << best;
                continue;
            }
            cs_run.st = st[best];
            cs_run.i = (int8_t)best;
            cs_run.lba = lba;
            cs_run.left = cs_run.k = (uint32_t)k;
            cs_run.t0 = plat_cycles();
            fresh = 1;
        }
        /* a run just opened: its first block waited for (the card answers in a ms or two), once a pass, so a start
         * isn't left a whole main-loop pass more to its frames in flash (80 ms a slice's, 40 when short of room) */
        const uint32_t wait = fresh && !waited ? CS_FIRST_WAIT_US : 0u;
        waited |= fresh;
        fresh = 0;
        const int r = plat_sd_read_next(cs_blk, wait);
        if (r == SD_E_BUSY || r == SD_E_CRC)     /* (not in yet; a damaged block: the same block at the next call) */
            break;
        if (r) {
            run_end();
            rc = CS_E_IO;
            break;
        }
        done++;
        cs_run.left--;
        share(st, n, cs_run.i, cs_run.lba++, cs_blk);
        if (take(cs_run.st, &cs_run.pl, cs_blk, 512u) || !cs_run.left)
            run_end();
    }
    return done ? (int)done : rc;
}
#endif
/* (scat) the place st's voice asks for: its first sectors not there read into the oldest tiles (up to kmax). The
 * sectors read, 0 (all there: the ask done) or CS_E_IO */
static int scat_fill(cs_stream_t *st, uint32_t kmax)
{
    const cs_src_t *s = st->src;
    uint32_t rs[9], rn[9], nr = 0;
    {                                            /* (the grains' list, then the ask: copied under the lock, the ring
                                                  * checked there) */
        const uint32_t f = plat_lock();
        const uint8_t *const r = (const uint8_t *)st->ring;   /* (once each) */
        const uint32_t ns = st->cap;
        if (s && s->fmt == CS_DD4 && r && CS_TILES_OK(ns)) {
            const cs_tiles_t *t = (const cs_tiles_t *)(const void *)(r + ns * 512u);
            const uint32_t m = t->nrq < 8u ? t->nrq : 8u;
            for (uint32_t i = 0; i < m; i++, nr++) {
                rs[nr] = t->rq_sec[i];
                rn[nr] = t->rq_n[i];
            }
            if (st->sw_n) {
                rs[nr] = st->sw_at / s->fps;
                rn[nr] = (st->sw_at + st->sw_n - 1u) / s->fps - rs[nr] + 1u;
                nr++;
            }
        }
        plat_unlock(f);
    }
    if (!nr)
        return 0;
    const uint32_t fps = s->fps, nsec = (s->frames + fps - 1u) / fps;
    uint32_t sec = 0, last = 0, room, lba;
    int found = 0;
    for (uint32_t i = 0; i < nr && !found; i++) {   /* (the first sector not there, in the list's order) */
        last = rs[i] + rn[i] - 1u;
        if (last >= nsec)
            last = nsec - 1u;
        for (sec = rs[i]; sec <= last; sec++)
            if (!cs_scat_has(st, sec * fps, 1u)) {
                found = 1;
                break;
            }
    }
    if (!found) {
        const uint32_t f = plat_lock();
        uint8_t *const r = (uint8_t *)st->ring;   /* (once each) */
        const uint32_t ns = st->cap;
        const cs_src_t *const s1 = st->src;
        if (r && CS_TILES_OK(ns) && s1 && s1->fmt == CS_DD4)
            ((cs_tiles_t *)(void *)(r + ns * 512u))->nrq = 0;               /* (all there: until the next pass) */
        st->sw_n = 0;
        plat_unlock(f);
        return 0;
    }
    uint32_t k = 1;                              /* (the run of sectors not there, from sec) */
    while (sec + k <= last && !cs_scat_has(st, (sec + k) * fps, 1u))
        k++;
    if (k > kmax)
        k = kmax;
    if (k > cs_bn)
        k = cs_bn;
    {
        const uint32_t ns = st->cap;             /* (once) */
        if (!CS_TILES_OK(ns))
            return 0;
        if (k > ns / 2u)
            k = ns / 2u;
    }
    if (cs_lba(s, s->data / 512u + sec, &lba, &room))
        return CS_E_IO;
    if (k > room)
        k = room;
    uint32_t gen;
    void *ring;
    {                                            /* (a read: the clock on, the tiles' ages from it; under the lock, the
                                                  * ring checked there: the render may have taken it, 2026-12-08 a crash) */
        const uint32_t f = plat_lock();
        gen = st->gen;
        ring = st->ring;
        const uint32_t ns = st->cap;             /* (once) */
        const int gone = st->src != s || !ring || !CS_TILES_OK(ns);
        if (!gone)
            ((cs_tiles_t *)(void *)((uint8_t *)ring + ns * 512u))->clk++;
        plat_unlock(f);
        if (gone)
            return 0;
    }
    const uint32_t t0 = plat_cycles();
    const int bad = plat_sd_read(lba, cs_buf, k);
    read_t(t0, k);
    if (bad)
        return CS_E_IO;
    {                                            /* (the voice may have ended during the read: its ring gone, 2026-12-08
                                                  * a crash) */
        const uint32_t f = plat_lock();
        const int gone = st->gen != gen || st->src != s || !st->ring || st->cap < 2u;
        plat_unlock(f);
        if (gone)
            return 0;
    }
    for (uint32_t q = 0; q < k; q++) {
        const uint32_t f0 = (sec + q) * fps, nf = s->frames - f0 < fps ? s->frames - f0 : fps;
        const uint32_t f = plat_lock();          /* (the tile chosen and written at once: a grain begun between the
                                                  * two read a tile being replaced, a click, 2026-12-08) */
        const uint32_t ns = st->cap;             /* (once: the second core is not held by the lock; read again, a
                                                  * cap another file's put the sector megabytes away, 2026-12-09) */
        if (st->gen != gen || st->src != s || st->ring != ring || !CS_TILES_OK(ns)) {   /* (ended or moved meanwhile) */
            plat_unlock(f);
            return (int)q;
        }
        cs_tiles_t *t = (cs_tiles_t *)(void *)((uint8_t *)ring + ns * 512u);
        const uint32_t wq = st->wq;
        uint32_t sl = wq % ns;
        if (wq >= ns) {                          /* (all tiles used: the one read longest ago, if not just now) */
            uint32_t best = 0;
            int ba = 0;
            for (uint32_t r = 0; r < ns; r++) {
                const int age = (int16_t)(uint16_t)(t->mk - t->use[r]);   /* (> 0: not marked by the last pass) */
                if (age > ba) {
                    ba = age;
                    best = r;
                }
            }
            if (ba < 1) {
                plat_unlock(f);
                return (int)q;                   /* (every tile read lately: the place waits) */
            }
            sl = best;
        }
        t->n[sl] = 0;                            /* (not found while it changes) */
        memcpy((uint8_t *)ring + sl * 512u, cs_buf + q * 512u, 512u);
        t->L0[sl] = f0;
        t->skip[sl] = 0;
        t->n[sl] = (uint16_t)nf;
        t->b.gen = st->gen - 1u;                 /* (the voice's decoded block may have been this tile's) */
        t->use[sl] = t->clk;                     /* (new: not replaced before it is read) */
        if (wq < ns)
            st->wq = wq + 1u;                    /* (filling: tile wq; after, any tile, the lookup scans them all) */
        plat_unlock(f);
    }
    return (int)k;
}
#if !FM1B_SD_AHEAD
/* one read for st[i], up to kmax sectors (shared with the others: share): the sectors read (0: nothing to do now), or
 * CS_E_IO */
static int fill(cs_stream_t *const *all, int n, int i, uint32_t kmax)
{
    cs_stream_t *st = all[i];
    cs_plan_t pl;
    uint32_t lba;
    if (st->scat)
        return scat_fill(st, kmax);
    int k = plan(st, kmax < cs_bn ? kmax : cs_bn, &lba, &pl, 0);
    if (k <= 0)
        return k;
    const uint32_t t0 = plat_cycles();
    const int bad = plat_sd_read(lba, cs_buf, (uint32_t)k);
    read_t(t0, (uint32_t)k);
    if (bad)
        return CS_E_IO;
    for (int s = 0; s < k; s++)
        share(all, n, i, lba + (uint32_t)s, cs_buf + s * 512);
    for (int q = 0; q < k; q++)                  /* (a sector a lock: a 16-bit file's frames converted under it held
                                                  * the interrupts 0.47 ms for a whole read; USB audio drops a packet past
                                                  * ~0.3 ms, 2026-12-08) */
        if (take(st, &pl, cs_buf + q * 512, 512u))
            break;
    return k;
}

int cs_pump(cs_stream_t *const *st, int n, uint32_t max_sec)
{
    uint32_t done = 0, tried = 0;          /* tried: the streams with nothing to do this call (a bit each) */
    int rc = 0;
    bounce_take();
    if (n > 32)
        n = 32;
    while (done < max_sec) {
        const int best = urgent(st, n, tried);
        if (best < 0)
            break;
        const int k = fill(st, n, best, max_sec - done);
        if (k < 0) {
            rc = CS_E_IO;
            tried |= 1u << best;
        } else if (k == 0) {
            tried |= 1u << best;
        } else {
            done += (uint32_t)k;
        }
    }
    return done ? (int)done : rc;
}
#endif

/* the least time any stream has ready (s), against what it should have before the screen may draw: lead, or 3/4 of what
 * its ring holds when that is less (a ring shorter than lead is never that far ahead) */
float cs_lead(cs_stream_t *const *st, int n, float lead)
{
    float best = 1e9f;
    for (int i = 0; i < n; i++) {
        const cs_stream_t *t = st[i];
        const cs_src_t *const s = t->src;        /* (read once: the render may stop the stream meanwhile, src then 0;
                                                  * read twice, a crash, 2026-12-09) */
        const uint32_t cap = t->cap;
        if (!s || !cap || t->scat || t->hi >= cs_way_end(t))
            continue;                    /* (no ring: nothing the card could bring in time; a cache of places: none
                                          * ahead to keep) */
        uint32_t top = t->hi;
        const uint32_t he = t->h0 + t->head_n;
        if (t->rd >= t->h0 && t->rd < he && he > top)
            top = he;                    /* (the head's frames too) */
        const uint32_t ahead = top > t->rd ? top - t->rd : 0u;
        const float fps = t->fps > 1.0f ? t->fps : 1.0f;
        const uint32_t ring = s->fmt == CS_DD4 ? cap * s->fps : cap;
        const float rs = 0.75f * (float)ring / fps, want = lead < rs ? lead : rs, left = (float)ahead / fps;
        if (left - want < best)
            best = left - want;
    }
    return best;
}

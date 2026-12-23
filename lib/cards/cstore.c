/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* Card samples, the start store (cards.h; docs/CARD-SAMPLES.md): each number of the open table (0..CS_NSLOT-1) whose
 * file is in use keeps its start in the flash windows the app gave (cse_init), which the audio reads at any time, so a
 * note starts at once while the card delivers the rest.
 *
 * An entry (cstream.h cs_ent_t) a number, in whole sectors of one window: its header (the file's path, its identity,
 * its cs_src_t: where its frames lie on the card) in the first 512 bytes, then its start, CSE_HEAD_MS or more (to its
 * sectors' end), as the packed file's DD4 sectors or as int16 frames; a sample of CSE_WHOLE_KB or less whole, room
 * allowing. Written in order: the sectors erased, the start, the header, its magic last (the commit); an entry
 * replaced is marked dead (a word programmed to 0, no erase) once its successor is committed. No sector may carry an
 * update record's mark ("AT" at 0xF06, plat.h): a frame that would put it there is changed by one step (inaudible).
 * A number's slice starts (cs_chunks_t, where app_card_cuts asks) and, with CS_LOWER_RATES, its copies at half and a
 * quarter of its rate (cs_mips_t) are entries of their own.
 *
 * At boot the windows are read (cse_scan: silent), then, with the card started, each number's file is opened again
 * (cse_check): the same file, it plays; changed, its entry is made again; gone, it keeps its name and is silent. Every
 * change of a number's entry, slice starts or presence is told to the app (app_card_slot). Main loop only (cards.c's
 * unity build, after card.c). */

#define CSE_MAGIC 0x3445434Cu                  /* "LCE4" (the packed format of cdd.h; "LCE3" before it, the slice points, a 576-byte head: "LCSE" before 2026-12-07,
                                                 * not read, its file loaded again) */
#define CSE_SEC 4096u
#ifndef CSE_HEAD_MS
#define CSE_HEAD_MS 30u                         /* a start's length at least (LOOM-8's measurements: a read's first block) */
#endif
#ifndef CSE_WHOLE_KB
#define CSE_WHOLE_KB 48u                        /* a sample this short kept whole (a kit's hit: 1.9 s mono in DD4, 0.96 s
                                                 * stereo; 0.27 s stereo 16-bit), so the kit, slice and tulle play it all
                                                 * from flash */
#endif
#ifndef CSE_SLICE_MS
#define CSE_SLICE_MS 80u                        /* a slice's start kept (cs_chunks_t) */
#define CSE_SLICE_MIN_MS 40u                    /* ... or this, when the longer ones find no room */
#endif
#define CSC_MAGIC 0x3453434Cu                  /* "LCS4": a slot's slice starts (cdd.h's format) (packed as DD4 since 2026-12-06, "LCS2";
                                                 * a 576-byte head since 2026-12-07: those before are not read, their
                                                 * sectors free) */
#define CSM_MAGIC 0x344D434Cu                  /* "LCM4" (cdd.h's format; "LCM3"): a number's copies at lower rates (CS_LOWER_RATES; "LCSM"
                                                 * before the 576-byte head, 2026-12-07) */
#define CSM_NSEC 3u                             /* their starts' sectors (2: 29 ms of the quarter copy at 8 times
                                                 * its file's rate, shorter than a screen frame; 3: 43 ms) */

static const cs_win_t *cse_win;                  /* the app's flash windows (cse_init: its table, kept) */
static int cse_nwin;
static uint32_t cse_nsec;                        /* their sectors */
static uint8_t cse_live[(CSE_MAXSEC + 7) / 8];   /* the sectors live entries hold */
static const cs_ent_t *cse_slot[CS_NSLOT];
static const cs_chunks_t *csc_slot[CS_NSLOT];   /* each number's slice starts (for its entry: hseq) */
/* the hits with no start in flash (cse_miss, the render's): a ring the main loop drains into the hot list, the starts
 * the notes of one slot hit (the last slot missed), written first and alone while samples play, a short entry the voices
 * use at once; the whole set after it, the short one live until then (csc_hot: slots whose entry is such a one) */
#define CSE_NMISS 16u
static const cs_ent_t *volatile miss_e[CSE_NMISS];
static volatile uint32_t miss_a[CSE_NMISS];
static volatile uint32_t miss_w;
static uint32_t miss_r;
void cse_miss(const cs_ent_t *e, uint32_t a)
{
    const uint32_t i = miss_w % CSE_NMISS;
    miss_a[i] = a;
    miss_e[i] = e;
    miss_w = miss_w + 1u;
}
static int16_t hot_j = -1;
static uint8_t hot_n, hot_done;                  /* (the starts hit, and of them those in its hot entry) */
static uint32_t hot_a[CSE_NMISS], hot_t;         /* (hot_t: when the last new one was hit) */
static uint32_t csc_hot;                         /* (bit j: slot j's entry holds only the hot starts) */
static uint8_t csc_job_hot, csc_keep;           /* (the job being written: a hot one; csc_write: the old entry kept) */
const cs_mips_t *cse_mips_of[CS_NSLOT];         /* each number's copies at lower rates (for its entry: hseq), set
                                                 * under plat_lock: the render's to read */
#define csm_slot(j) (cse_mips_of[j])
static cs_stream_t *cse_st;                      /* the app's streams (cse_init) */
static int cse_nst;
uint8_t *cs_work;                                /* the app's work buffer (CS_WORK_MIN bytes) */
#define CS_NW ((CS_NSLOT + 31) / 32)
#define BIT(a, j) ((a)[(j) >> 5] >> ((j) & 31) & 1u)
#define BSET(a, j) ((a)[(j) >> 5] |= 1u << ((j) & 31))
#define BCLR(a, j) ((a)[(j) >> 5] &= ~(1u << ((j) & 31)))
/* (staged for the flash, main RAM: one entry header at a time) */
static union { cs_chunks_t c; cs_mips_t m; } cse_stage;
static uint32_t csm_fail[CS_NW];                /* the numbers whose copies could not be made (a bit each; tried
                                                 * again once the number changes) */
static uint32_t cse_seq;
static uint32_t cse_here[CS_NW];                /* the numbers whose files are on the card, as the entries say */

static uint32_t sec_at(int k, int *win)          /* sector k's place in the flash (plat_data), and its window */
{
    int w = 0;
    while (w + 1 < cse_nwin && k >= (int)cse_win[w].nsec)
        k -= (int)cse_win[w++].nsec;
    if (win)
        *win = w;
    return cse_win[w].off + (uint32_t)k * CSE_SEC;
}
static uint32_t sec_off(int k) { return sec_at(k, 0); }
static int sec_win(int k)
{
    int w;
    sec_at(k, &w);
    return w;
}
int cs_streaming(void)                           /* the app's streams playing (a stream waiting for its ring too) */
{
    int n = 0;
    for (int i = 0; i < cse_nst; i++)
        n += cse_st[i].src != 0;
    return n;
}
/* the store's work as while samples play: a stream sounding, or one about to (between two hits of a running sequence
 * none may sound for a moment; a blocking load or copy then ran into the next hit: 13 ms dry, 2026-12-07) */
static int cs_busy(void) { return cs_streaming() || app_card_soon(); }
static void cs_mkdirs(void)                      /* /FM1, CS_DIR (/FM1/NAME) and its PACK folder made */
{
    f_mkdir("/FM1");
    f_mkdir(CS_DIR);
    f_mkdir(CS_DIR "/PACK");
}
static int live_get(int k) { return cse_live[k / 8] >> (k % 8) & 1; }
static void live_set(int k, int nsec, int on)
{
    for (int j = k; j < k + nsec; j++)
        cse_live[j / 8] = (uint8_t)(on ? cse_live[j / 8] | 1u << (j % 8) : cse_live[j / 8] & ~(1u << (j % 8)));
}

/* an entry at sector k that is whole and makes sense (its magic aside) */
static int ent_ok(const cs_ent_t *e, int k)
{
    const cs_src_t *s = &e->src;
    if (e->nsec < 1 || k + e->nsec > (int)cse_nsec || sec_win(k) != sec_win(k + e->nsec - 1) || e->slot >= CS_NSLOT)
        return 0;
    if (s->ch < 1 || s->ch > 2 || s->fmt < CS_U8 || s->fmt > CS_DD4 || (s->fmt == CS_DD4 && s->fps != CS_DD4_FPS(s->ch)) || s->nrun < 1 || s->nrun > CS_RUNS ||
        s->rate < CS_RATE_MIN || s->rate > 65535u || !s->frames || e->head_n > s->frames ||
        CS_ENT_HEAD + cs_head_bytes(s, e->head_n) > (uint32_t)e->nsec * CSE_SEC ||
        (s->fmt == CS_DD4 && e->head_n % s->fps && e->head_n != s->frames))
        return 0;
    for (int j = 0; j < CS_PATH; j++)
        if (!e->path[j])
            return j > 0;
    return 0;
}

static void kill(const cs_ent_t *e, int k)   /* (a cs_chunks_t too: the same first words) */
{
    static const uint32_t zero = 0;
    plat_data_write(sec_off(k) + 4u, &zero, 4);
    live_set(k, e->nsec, 0);
}
static int ent_sec(const cs_ent_t *e);
/* slot j's slice starts gone (its sample changed or emptied) */
static void csc_abort(void);
static int csc_job_slot(void);
static void csc_drop(int j)
{
    if (csc_job_slot() == j)
        csc_abort();
    const cs_chunks_t *c = csc_slot[j];
    csc_hot &= ~(1u << j);
    if (!c)
        return;
    csc_slot[j] = 0;
    app_card_slot(j);                            /* (the app's sound without them, before their sectors go) */
    kill((const cs_ent_t *)(const void *)c, ent_sec((const cs_ent_t *)(const void *)c));
}
/* a slice starts entry at sector k that is whole and makes sense (its magic aside) */
static int csc_ok(const cs_chunks_t *c, int k)
{
    if (c->nsec < 1 || k + c->nsec > (int)cse_nsec || sec_win(k) != sec_win(k + c->nsec - 1) || c->slot >= CS_NSLOT ||
        c->n > CS_NCH)
        return 0;
    for (int i = 0; i < c->n; i++)
        if (!c->c[i].nf || CS_ENT_HEAD + (uint32_t)c->c[i].off * 4u > (uint32_t)c->nsec * CSE_SEC)
            return 0;
    return 1;
}
/* slot j's copies at lower rates gone (its sample changed or emptied) */
static void csm_drop(int j)
{
    const cs_mips_t *m = csm_slot(j);
    BCLR(csm_fail, j);
    if (!m)
        return;
    {
        uint32_t f0 = plat_lock();
        cse_mips_of[j] = 0;
        plat_unlock(f0);
    }
    kill((const cs_ent_t *)(const void *)m, ent_sec((const cs_ent_t *)(const void *)m));
}
/* a copies entry at sector k that is whole and makes sense (its magic aside) */
static int csm_ok(const cs_mips_t *m, int k)
{
    if (m->nsec < 1 || k + m->nsec > (int)cse_nsec || sec_win(k) != sec_win(k + m->nsec - 1) || m->slot >= CS_NSLOT ||
        m->n != 2 || m->rsv != 1)                /* (rsv 0: made before the outline: made again) */
        return 0;
    for (int i = 0; i < 2; i++) {
        const cs_src_t *s = &m->src[i];
        if (s->ch < 1 || s->ch > 2 || s->fmt != CS_S16 || s->nrun < 1 || s->nrun > CS_RUNS || !s->frames ||
            m->head_n[i] > s->frames || m->off[i] < CS_ENT_HEAD ||
            m->off[i] + cs_head_bytes(s, m->head_n[i]) > (uint32_t)m->nsec * CSE_SEC)
            return 0;
    }
    return 1;
}
static int ent_sec(const cs_ent_t *e)
{
    for (int k = 0; k < (int)cse_nsec; k++)
        if (plat_data(sec_off(k)) == (const uint8_t *)e)
            return k;
    return -1;
}

/* number j changed: told to the app (app_card_slot: it reads cse_ent, cse_chunks, cse_plays) */
static void put(int j) { app_card_slot(j); }
const cs_ent_t *cse_ent(int j) { return j >= 0 && j < CS_NSLOT ? cse_slot[j] : 0; }
const cs_chunks_t *cse_chunks(int j)
{
    const cs_ent_t *e = cse_ent(j);
    return e && csc_slot[j] && csc_slot[j]->hseq == e->seq ? csc_slot[j] : 0;
}
int cse_plays(int j)                             /* its file on the card, or its sample kept whole (plays without it) */
{
    const cs_ent_t *e = cse_ent(j);
    return e && (BIT(cse_here, j) || e->head_n >= e->src.frames);
}
void cse_init(const cs_win_t *w, int nw, uint8_t *work, cs_stream_t *st, int nst)
{
    cse_win = w;                                 /* (the app's table, kept: static const) */
    cse_nwin = nw;
    cse_nsec = 0;
    for (int i = 0; i < nw; i++)
        cse_nsec += w[i].nsec;
    if (cse_nsec > CSE_MAXSEC)                   /* (the sectors past CSE_MAXSEC unused) */
        cse_nsec = CSE_MAXSEC;
    cs_work = work;
    cse_st = st;
    cse_nst = nst;
}

void cse_scan(void)
{
    csc_abort();
    memset(cse_live, 0, sizeof cse_live);
    memset(cse_slot, 0, sizeof cse_slot);
    memset(cse_here, 0, sizeof cse_here);
    cse_seq = 1;
    for (int k = 0; k < (int)cse_nsec; k++) {
        const cs_ent_t *e = (const cs_ent_t *)(const void *)plat_data(sec_off(k));
        if (!e || e->magic != CSE_MAGIC || !ent_ok(e, k))
            continue;
        if (e->seq >= cse_seq)
            cse_seq = e->seq + 1u;
        if (e->dead != 0xFFFFFFFFu)
            continue;                           /* (its sectors free: a later entry may lie in them) */
        const cs_ent_t *o = cse_slot[e->slot];
        if (o) {                                /* two for one slot (a replace cut short): the later stays */
            if (o->seq > e->seq) {
                kill(e, k);
                continue;
            }
            kill(o, ent_sec(o));
        }
        cse_slot[e->slot] = e;
        live_set(k, e->nsec, 1);
        k += e->nsec - 1;
    }
    memset(csc_slot, 0, sizeof csc_slot);
    for (int k = 0; k < (int)cse_nsec; k++) {  /* the slice starts: for a live entry, in sectors no entry holds */
        const cs_chunks_t *c = (const cs_chunks_t *)(const void *)plat_data(sec_off(k));
        if (!c || c->magic != CSC_MAGIC || live_get(k) || !csc_ok(c, k))
            continue;
        for (int j = 0; j < c->nsec; j++)
            if (live_get(k + j))
                goto next;
        if (c->seq >= cse_seq)
            cse_seq = c->seq + 1u;
        if (c->dead != 0xFFFFFFFFu)
            continue;
        if (!cse_slot[c->slot] || cse_slot[c->slot]->seq != c->hseq) {
            kill((const cs_ent_t *)(const void *)c, k);   /* (for a sample no longer there) */
            continue;
        }
        if (csc_slot[c->slot]) {
            const cs_chunks_t *o = csc_slot[c->slot];
            if (o->seq > c->seq) {
                kill((const cs_ent_t *)(const void *)c, k);
                continue;
            }
            kill((const cs_ent_t *)(const void *)o, ent_sec((const cs_ent_t *)(const void *)o));
        }
        csc_slot[c->slot] = c;
        live_set(k, c->nsec, 1);
        k += c->nsec - 1;
    next:;
    }
    memset(csm_fail, 0, sizeof csm_fail);
    memset(cse_mips_of, 0, sizeof cse_mips_of); /* (at boot, before the audio: no lock needed) */
    for (int k = 0; k < (int)cse_nsec; k++) {  /* the copies' starts: as the slice starts */
        const cs_mips_t *c = (const cs_mips_t *)(const void *)plat_data(sec_off(k));
        if (!c || c->magic != CSM_MAGIC || live_get(k) || !csm_ok(c, k))
            continue;
        for (int j = 0; j < c->nsec; j++)
            if (live_get(k + j))
                goto next_m;
        if (c->seq >= cse_seq)
            cse_seq = c->seq + 1u;
        if (c->dead != 0xFFFFFFFFu)
            continue;
        if (!cse_slot[c->slot] || cse_slot[c->slot]->seq != c->hseq) {
            kill((const cs_ent_t *)(const void *)c, k);
            continue;
        }
        if (csm_slot(c->slot)) {
            const cs_mips_t *o = csm_slot(c->slot);
            if (o->seq > c->seq) {
                kill((const cs_ent_t *)(const void *)c, k);
                continue;
            }
            kill((const cs_ent_t *)(const void *)o, ent_sec((const cs_ent_t *)(const void *)o));
        }
        cse_mips_of[c->slot] = c;              /* (at boot, before the audio: no lock needed) */
        live_set(k, c->nsec, 1);
        k += c->nsec - 1;
    next_m:;
    }
    for (int j = 0; j < CS_NSLOT; j++)
        put(j);
}

/* the streams playing from sectors k .. k + n - 1 stopped (they are to be erased) */
/* buf (nb bytes) written to the flash at at, no update record's mark in it (plat.h: "AT" at a sector's 0xF06 would read
 * as one): 0 or CSE_E_FLASH */
static __attribute__((noinline)) int put_flash(uint32_t at, uint8_t *buf, uint32_t nb)
{
    for (uint32_t b = 0; b + 1u < nb; b++)
        if (((at + b) & (CSE_SEC - 1u)) == 0xF06u && buf[b] == 0x41 && buf[b + 1] == 0x54)
            buf[b] = 0x40;
    return plat_data_write(at, buf, nb) ? CSE_E_FLASH : 0;
}
/* nb bytes of a file's kept form from off (cs_head_get) written to the flash at at, through buf: 0 or CS_E_* / CSE_E_* */
static __attribute__((noinline)) int head_put(FIL *f, const cs_src_t *s, uint32_t off, uint32_t nb, uint8_t *buf,
                                              uint32_t at)
{
    const int rc = cs_head_get(f, s, off, nb, buf);
    return rc ? rc : put_flash(at, buf, nb);
}
static void streams_off(int k, int n)
{
    const uint8_t *a = plat_data(sec_off(k)), *b = a + (uint32_t)n * CSE_SEC;
    uint32_t f0 = plat_lock();
    for (int i = 0; i < cse_nst; i++) {
        const uint8_t *p = (const uint8_t *)cse_st[i].src, *h = (const uint8_t *)cse_st[i].head;
        if (p && ((p >= a && p < b) || (h >= a && h < b)))
            cs_stop(&cse_st[i]);
    }
    plat_unlock(f0);
}

/* a stream plays slot j's sample (a note of it still ringing) */
static int slot_sounds(int j)
{
    const cs_src_t *s = cse_slot[j] ? &cse_slot[j]->src : 0;
    for (int i = 0; s && i < cse_nst; i++)
        if (cse_st[i].src == s)
            return 1;
    return 0;
}

/* n free sectors in one window: the first, or -1 */
static int alloc(int n)
{
    for (int k = 0; k + n <= (int)cse_nsec; k++) {
        int j = 0;
        while (j < n && !live_get(k + j) && sec_win(k + j) == sec_win(k))
            j++;
        if (j == n)
            return k;
        k += j;
    }
    return -1;
}
/* ... the last such run (a short entry kept out of the way of the longer ones to come) */
static int alloc_top(int n)
{
    for (int k = (int)cse_nsec - n; k >= 0; k--) {
        int j = 0;
        while (j < n && !live_get(k + j) && sec_win(k + j) == sec_win(k))
            j++;
        if (j == n)
            return k;
    }
    return -1;
}

static uint32_t len_of(const char *p)
{
    uint32_t n = 0;
    while (p[n])
        n++;
    return n;
}
static void name_of(const char *path, char *o)
{
    const char *b = path, *p;
    int k = 0;
    for (p = path; *p; p++)
        if (*p == '/')
            b = p + 1;
    for (p = b; *p && *p != '.' && k < CS_NAME - 1; p++)
        o[k++] = *p >= 32 && *p < 127 ? *p : '?';  /* (the screen's font: ASCII) */
    if (!k)
        o[k++] = '?';
    o[k] = 0;
}

/* the packed copy's path for the file at src (size, date: its own) as codec: CS_DIR/PACK/NAME_HASH.CSP, the hash of
 * src's path, size, date and the codec (a changed file packs again) */
static void pack_name(const char *src, uint32_t size, uint32_t date, int codec, char *o)
{
    char nm[CS_NAME];
    uint32_t h = 2166136261u;
    static const char HX[] = "0123456789ABCDEF";
    for (const char *p = src; *p; p++)
        h = (h ^ (uint8_t)*p) * 16777619u;
    const uint32_t v[3] = {size, date, (uint32_t)codec};
    for (int i = 0; i < 12; i++)
        h = (h ^ (uint8_t)(v[i / 4] >> (8 * (i % 4)))) * 16777619u;
    name_of(src, nm);
    char *q = o;
    for (const char *p = CS_DIR "/PACK/"; *p; p++)
        *q++ = *p;
    for (const char *p = nm; *p; p++)
        *q++ = (*p >= '0' && *p <= '9') || (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ? *p : '_';
    *q++ = '_';
    for (int i = 7; i >= 0; i--)
        *q++ = HX[h >> (4 * i) & 15u];
    for (const char *p = ".CSP"; *p; p++)
        *q++ = *p;
    *q = 0;
}
static int pack_path(const char *src, int codec, char *o)
{
    FILINFO fi;
    if (f_stat(src, &fi) != FR_OK)
        return CS_E_IO;
    pack_name(src, (uint32_t)fi.fsize, (uint32_t)fi.fdate << 16 | fi.ftime, codec, o);
    return 0;
}

static void csm_halt(void);
/* (main loop, the card started) the WAV at path into user slot j: its start into the flash, its sectors noted; with
 * codec (CSP_PCM, CSP_DD4) a packed copy made first (or found: made before from the same file), which the slot then
 * plays. 0, or CS_E_* / CSE_E_*: the slot as it was */
/* A load into the flash, as a job (cl): begun (the file's form read, its sectors found and taken), then stepped (a sector
 * erased, or a few ms of its start copied in, a step) and finished (its entry written, the slot's). Taking a sample while
 * others play held the main loop up ~0.6 s in one go (every card stream dry, 2026-12-07); stepped, a pass waits a few
 * ms, and only while the streams are well ahead (cl_room). cse_load runs one whole; cse_load_bg leaves it to cse_tick */
static struct {
    int16_t j, k;                                /* the slot (-1: none), its sectors' first */
    uint8_t nsec, erased;
    uint32_t hb, b0, at, head_n, fsize, fdate;
    uint32_t from;                               /* (cse_load_bg_from) a lean number's start from this frame */
    uint8_t whole;                               /* ... or the whole sample, when it takes this many sectors at most */
    uint8_t h0u;                                 /* ... where it begins, in CS_H0_UNITs */
    int rc;                                      /* the last one's answer (cse_load_rc) */
    FIL f;
    FILINFO fi;
    const char *orig;
    char path[CS_PATH], name[CS_PATH];
} cl = {.j = -1};
static uint32_t cse_in_ms[CS_NSLOT - CS_NLEAN];   /* plat_ms() when each slot's sample came in (cl_step; a lean
                                                   * number's not kept: it has no copies to wait for) */
static cs_ent_t cl_h;                            /* (the header, staged: RAM for the flash write) */
static void cl_drop(void)                        /* the job given up: its file closed, its sectors free */
{
    if (cl.j < 0)
        return;
    f_close(&cl.f);
    live_set(cl.k, cl.nsec, 0);
    cl.j = -1;
}
/* the file at path into slot j, begun: 0, or CS_E_* / CSE_E_* (nothing begun) */
static int cl_begin(int j, const char *path)
{
    cs_ent_t *const h = &cl_h;
    int rc, k;
    uint32_t nsec, nmin;
    cl_drop();
    memset(h, 0xFF, sizeof *h);                  /* (the magic and the dead word stay erased) */
    memset(&h->src, 0, sizeof h->src);
    if ((rc = cs_open(path, &h->src, &cl.f)) != 0)
        return rc;
    if (h->src.rate < CS_RATE_MIN || h->src.rate > 65535u) {
        f_close(&cl.f);
        return CSE_E_RATE;
    }
    cl.fsize = (uint32_t)f_size(&cl.f);
    cl.fdate = cs_open_date;
    if (!cl.fdate) {                             /* (its entry gone from the window: the folder walked again) */
        if (f_stat(path, &cl.fi) != FR_OK) {
            f_close(&cl.f);
            return CS_E_IO;
        }
        cl.fdate = (uint32_t)cl.fi.fdate << 16 | cl.fi.ftime;
    }
    const uint32_t nall = (CS_ENT_HEAD + cs_head_bytes(&h->src, h->src.frames) + CSE_SEC - 1u) / CSE_SEC;
    const int lean_whole = cs_lean(j) && nall <= cl.whole;   /* (a short one whole: its loop played from flash; a loop
                                                  * of a few hundred frames was read from the card at every pass) */
    {   /* (a lean number's start from cl.from: a whole unit, at most 255 of them, inside the file) */
        const uint32_t u = CS_H0_UNIT(&h->src), q = cs_lean(j) && !lean_whole && cl.from < h->src.frames ? cl.from / u : 0u;
        cl.h0u = (uint8_t)(q > 255u ? 255u : q);
    }
    const uint32_t h0 = (uint32_t)cl.h0u * CS_H0_UNIT(&h->src), left = h->src.frames - h0;
    uint32_t want = h->src.rate * CSE_HEAD_MS / 1000u;
    if (want > left)
        want = left;
    nmin = (CS_ENT_HEAD + cs_head_bytes(&h->src, want) + CSE_SEC - 1u) / CSE_SEC;
    nsec = (CS_ENT_HEAD + cs_head_bytes(&h->src, h->src.frames) + CSE_SEC - 1u) / CSE_SEC;
    if (cs_head_bytes(&h->src, h->src.frames) > CSE_WHOLE_KB * 1024u || (cs_lean(j) && !lean_whole))
        nsec = nmin;                            /* (a long one, or a lean number: its start) */
    k = alloc((int)nsec);
    if (k < 0 && cse_slot[j]) {                 /* (no room beside the slot's own: it goes first) */
        kill(cse_slot[j], ent_sec(cse_slot[j]));
        cse_slot[j] = 0;
        csc_drop(j);
        csm_drop(j);
        put(j);
        k = alloc((int)nsec);
    }
    if (k < 0 && nsec > nmin)                   /* (no room for it whole: its start) */
        k = alloc((int)(nsec = nmin));
    if (k < 0) {
        f_close(&cl.f);
        return CSE_E_FULL;
    }
    cl.head_n = cs_head_frames(&h->src, nsec * CSE_SEC - CS_ENT_HEAD);   /* (to the sectors' end) */
    if (cl.head_n > left)
        cl.head_n = left;
    cl.hb = cs_head_bytes(&h->src, h0) + cs_head_bytes(&h->src, cl.head_n);
    live_set(k, (int)nsec, 1);                  /* (taken: no other entry is given them meanwhile; a restart finds no
                                                 * entry in them, and they are free again) */
    streams_off(k, (int)nsec);
    cl.j = (int16_t)j;
    cl.k = (int16_t)k;
    cl.nsec = (uint8_t)nsec;
    cl.erased = 0;
    cl.b0 = cs_head_bytes(&h->src, h0);
    cl.at = sec_off(k) + CS_ENT_HEAD;
    memcpy(cl.path, path, len_of(path) + 1u);
    return 0;
}
/* the job a step on, for up to budget cycles (0: to its end): 1 still going, 0 done (the slot's now), or an error
 * (given up, its sectors free) */
static int cl_step(uint32_t budget)
{
    cs_ent_t *const h = &cl_h;
    uint8_t buf[256] __attribute__((aligned(4)));   /* (main RAM: a flash write's source never in the cache RAM) */
    const uint32_t t0 = plat_cycles();
    int rc = 0;
    if (cl.j < 0)
        return CS_E_IO;
    const int j = cl.j, k = cl.k;
    while (cl.erased < cl.nsec) {               /* (a sector a step: an erase holds the main loop ~40 ms) */
        if (plat_data_erase(sec_off(k + cl.erased))) {
            rc = CSE_E_FLASH;
            break;
        }
        cl.erased++;
        if (budget)
            return 1;
    }
    /* the start, a buffer at a time (DD4: a sector, as the file has it; else int16 frames) */
    const uint32_t per = h->src.fmt == CS_DD4 ? 256u : 256u / (2u * h->src.ch) * (2u * h->src.ch);
    while (!rc && cl.b0 < cl.hb) {
        const uint32_t bytes = cl.hb - cl.b0 < per ? cl.hb - cl.b0 : per;
        if ((rc = head_put(&cl.f, &h->src, cl.b0, bytes, buf, cl.at)) != 0)   /* (DD4: one code a step) */
            break;
        cl.at += bytes;
        cl.b0 += bytes;
        if (budget && cl.b0 < cl.hb && plat_cycles() - t0 >= budget)
            return 1;
    }
    if (rc) {
        cl_drop();
        return cl.rc = rc;
    }
    f_close(&cl.f);
    h->seq = cse_seq++;
    h->slot = (uint8_t)j;
    h->nsec = cl.nsec;
    h->root = h->src.root ? h->src.root : 60u;          /* (the file's own, else middle C) */
    h->h0u = cl.h0u;
    h->fsize = cl.fsize;
    h->fdate = cl.fdate;
    h->head_n = cl.head_n;
    name_of(cl.orig, h->name);
    memset(h->path, 0, sizeof h->path);
    memcpy(h->path, cl.path, len_of(cl.path));
    cl.j = -1;
    if (plat_data_write(sec_off(k) + 4u, (const uint8_t *)h + 4, sizeof *h - 4u)) {
        live_set(k, cl.nsec, 0);
        return cl.rc = CSE_E_FLASH;
    }
    {
        const uint32_t magic = CSE_MAGIC;
        if (plat_data_write(sec_off(k), &magic, 4)) {
            live_set(k, cl.nsec, 0);
            return cl.rc = CSE_E_FLASH;
        }
    }
    const cs_ent_t *e = (const cs_ent_t *)(const void *)plat_data(sec_off(k));
    if (!e || e->magic != CSE_MAGIC || !ent_ok(e, k)) {
        live_set(k, cl.nsec, 0);
        return cl.rc = CSE_E_FLASH;
    }
    if (cse_slot[j])
        kill(cse_slot[j], ent_sec(cse_slot[j]));
    csc_drop(j);
    csm_drop(j);
    cse_slot[j] = e;
    BSET(cse_here, j);
    if (!cs_lean(j))
        cse_in_ms[j] = plat_ms();
    put(j);
    return cl.rc = 0;
}
/* the file at path (or its packed copy, codec) into slot j: begun, and when bg is 0 finished here too */
static int cse_load_as(int j, const char *path, int codec, int bg)
{
    static char packed[64];
    const char *orig = path;
    int rc;
    if (j < 0 || j >= CS_NSLOT)
        return CS_E_IO;
    if (len_of(path) >= CS_PATH)
        return CSE_E_PATH;
    if (cl.j >= 0 && !bg)                       /* (one going in the background: finished first) */
        while (cl_step(0) == 1)
            ;
    if (codec) {
        FILINFO pi;
        csm_halt();                             /* (a packed copy being made in the background shares cs_pack's file) */
        if ((rc = pack_path(path, codec, packed)) != 0)
            return rc;
        if (f_stat(packed, &pi) != FR_OK) {     /* (not made yet) */
            cs_mkdirs();
            if ((rc = cs_pack(path, packed, codec, (uint8_t *)cs_work)) != 0)
                return rc;
        }
        path = packed;
    }
    memcpy(cl.name, orig, len_of(orig) + 1u);
    if ((rc = cl_begin(j, path)) != 0)
        return cl.rc = rc;
    cl.orig = cl.name;
    if (bg)
        return 0;
    while ((rc = cl_step(0)) == 1)
        ;
    return rc;
}
int cse_load(int j, const char *path, int codec) { return cse_load_as(j, path, codec, 0); }
int cse_load_bg(int j, const char *path) { return cse_load_as(j, path, 0, 1); }
int cse_load_bg_from(int j, const char *path, uint32_t f0, int whole)
{
    cl.from = f0;
    cl.whole = (uint8_t)(whole > 255 ? 255 : whole < 0 ? 0 : whole);
    const int rc = cse_load_as(j, path, 0, 1);
    cl.from = 0;
    cl.whole = 0;
    return rc;
}
int cse_loading(int j) { return cl.j >= 0 && (j < 0 || cl.j == j); }
int cse_load_rc(void) { return cl.rc; }

/* room for a lean number's start (its load found none): what the numbers in used don't need dropped, one kind at a
 * time, the cheapest first: copies at lower rates of numbers not in used, their slice starts, then the copies of those
 * in used (their high notes read the file again). 1: something went, 0: nothing to drop */
int cse_make_room(const uint32_t *used)
{
    for (int pass = 0; pass < 3; pass++) {
        int got = 0;
        for (int j = 0; j < CS_NSLOT - CS_NLEAN; j++) {
            const int in = used[j >> 5] >> (j & 31) & 1u;
            if (pass < 2 && in)
                continue;
            if (pass != 1 && csm_slot(j)) {
                csm_drop(j);
                got = 1;
            } else if (pass == 1 && csc_slot[j]) {
                csc_drop(j);
                got = 1;
            }
        }
        if (got)
            return 1;
    }
    return 0;
}

/* user slot j emptied */
void cse_clear(int j)
{
    if (j >= 0 && cl.j == j)                    /* (its load going: given up) */
        cl_drop();
    if (j < 0 || j >= CS_NSLOT || !cse_slot[j])
        return;
    kill(cse_slot[j], ent_sec(cse_slot[j]));
    cse_slot[j] = 0;
    csc_drop(j);
    csm_drop(j);
    BCLR(cse_here, j);
    put(j);
}

/* a slot's path while cse_load writes its successor (the entry, and its path, go): cse_check's and csm_use_packed's */
static char cse_again[CS_PATH];
/* (the card started) each slot's file: the same, it plays; changed, made again; gone, silent */
void cse_check(void)
{
    for (int j = 0; j < CS_NSLOT; j++) {
        const cs_ent_t *e = cse_slot[j];
        FILINFO fi;
        static cs_src_t s;
        int here = 0;
        if (!e)
            continue;
        if (f_stat(e->path, &fi) == FR_OK) {
            memset(&s, 0, sizeof s);
            if ((uint32_t)fi.fsize == e->fsize && ((uint32_t)fi.fdate << 16 | fi.ftime) == e->fdate &&
                cs_open(e->path, &s, 0) == 0 && !memcmp(&s, &e->src, sizeof s))
                here = 1;
            else {
                memcpy(cse_again, e->path, CS_PATH);
                here = cse_load(j, cse_again, 0) == 0;
            }
        }
        if (here)
            BSET(cse_here, j);
        else
            BCLR(cse_here, j);
        put(j);
    }
}

/* the card gone: every slot silent (cse_check when it is back) */
void cse_gone(void)
{
    memset(cse_here, 0, sizeof cse_here);
    for (int j = 0; j < CS_NSLOT; j++)
        put(j);
}
const char *cse_path(int j) { return j >= 0 && j < CS_NSLOT && cse_slot[j] ? cse_slot[j]->path : 0; }
int cse_sectors(void) { return (int)cse_nsec; }
int cse_free_sectors(void)
{
    int n = 0;
    for (int k = 0; k < (int)cse_nsec; k++)
        n += !live_get(k);
    return n;
}

/* ---- slice starts (cs_chunks_t) ---- */
typedef struct { uint32_t f0, nf; } csc_want_t;
static int csc_rc;                               /* the last write's answer (for measuring) */
int cse_cuts_rc(void) { return csc_rc; }
/* the slice starts number j wants kept, from the app (app_card_cuts: where its notes start now): their frames
 * into w (sorted, those its start or one before already holds left out), how many */
static int csc_wants(int j, csc_want_t *w, uint32_t ms)
{
    const cs_ent_t *e = cse_slot[j];
    uint32_t a[CS_NCH];
    int na, n = 0;
    if (!e || e->head_n >= e->src.frames)
        return 0;
    const cs_src_t *s = &e->src;
    const uint32_t len = s->rate * ms / 1000u;
    na = app_card_cuts(j, a, CS_NCH);            /* (the app's: where its notes start in the sample, now) */
    if (na > CS_NCH)
        na = CS_NCH;
    const uint32_t al = s->fmt == CS_DD4 ? CS_UF(s->ch) : 32u;   /* (a packed file's: a unit's start, copied whole) */
    for (int i = 0; i < na; i++) {
        const uint32_t x = a[i] < s->frames ? a[i] : s->frames - 1u;
        a[i] = x - x % al;
    }
    for (int i = 0; i < na; i++) {               /* (as chunks) */
        const uint32_t f0 = a[i];
        uint32_t nf = len;
        if (nf > s->frames - f0)
            nf = s->frames - f0;
        w[n].f0 = f0;
        w[n++].nf = nf;
    }
    for (int i = 1; i < n; i++)                  /* (in order) */
        for (int q = i; q > 0 && w[q - 1].f0 > w[q].f0; q--) {
            const csc_want_t x = w[q];
            w[q] = w[q - 1];
            w[q - 1] = x;
        }
    {                                            /* (those held already: by the start, or by the chunk before) */
        int m = 0;
        uint32_t held = e->head_n;
        for (int i = 0; i < n; i++) {
            const uint32_t need = w[i].f0 + w[i].nf;
            if (need <= held)
                continue;
            w[m++] = w[i];
            held = need;
        }
        n = m;
    }
    return n;
}
/* the length of a slice's start kept (ms) and CSC_PART (fewer kept than wanted: no room for all), in the entry's rsv */
#define CSC_PART 0x80u
/* slot j's slice starts written as w (n of them; none: the entry dropped), how (rsv: the ms and CSC_PART): begun here
 * (the old ones dropped, the sectors taken, the table in cse_stage), written by csc_step a little each main loop pass,
 * so the keys and the screen never wait on it (13 sectors at once held the main loop up for about a second, the user
 * turning the sample knob, 2026-12-06). 0 (begun, or dropped) or CSE_E_FULL */
static struct { int16_t j; uint8_t q, i; int16_t k; uint32_t b0; } cj = {-1, 0, 0, 0, 0};
/* (diagnostics: the last slice starts written, plat_cycles at 24 MHz: wall time from begun to done, passes that took a
 * step, passes waiting for the streams' lead, and the cycles spent opening the file, packing, writing, erasing) */
uint32_t plat_cycles(void);
static struct { uint32_t t0, wall, steps, waits, c_open, c_pack, c_flash, c_erase; } cprof;
void csc_prof(uint32_t *o) { memcpy(o, &cprof, sizeof cprof); }
/* a slice start of n frames as kept: packed (cs_pk_bytes, card.c cs_pk_sector: a DD4 file's blocks from the slice's
 * own, any other's encoded), 3.5 times the frames of 16-bit stereo in the same room (2026-12-06: 20 ms each of 32
 * slices did not cover the card's slow reads, up to 50 ms on the user's card) */
#ifdef PLAT_HOST
static uint32_t csc_writes __attribute__((unused));   /* (the simulator's tests: how often starts are written) */
#endif
static uint32_t csc_bytes(const cs_src_t *s, uint32_t n) { return cs_pk_bytes(s->ch, n); }
static int csc_write(int j, const csc_want_t *w, int n, unsigned how)
{
    cs_chunks_t *const hp = &cse_stage.c;
    const cs_ent_t *e = cse_slot[j];
    const cs_src_t *s = &e->src;
    uint32_t bytes = 0;
    int k;
    if (!n) {
        csc_drop(j);
        return 0;
    }
#ifdef PLAT_HOST
    csc_writes++;
#endif
    memset(hp, 0xFF, sizeof *hp);
    memset(hp->c, 0, sizeof hp->c);
    for (int i = 0; i < n; i++) {
        hp->c[i].f0 = w[i].f0;
        hp->c[i].nf = (uint16_t)w[i].nf;
        hp->c[i].off = (uint16_t)(bytes / 4u);
        bytes += (csc_bytes(s, w[i].nf) + 3u) & ~3u;
    }
    const uint32_t nsec = (CS_ENT_HEAD + bytes + CSE_SEC - 1u) / CSE_SEC;
    if (csc_job_slot() == j)
        csc_abort();
    k = csc_keep && csc_slot[j] ? (csc_job_hot ? alloc_top((int)nsec) : alloc((int)nsec)) : -1;
                                                 /* (the old ones kept live while these are written, when there is room
                                                  * for both: the hits go on from them) */
    if (k < 0 && csc_keep && csc_slot[j] && cs_busy())
        return CSE_E_FULL;                       /* (no room beside them while samples play: they stay, the hits on
                                                  * them; the rest after the stop) */
    if (k < 0 && csc_job_hot && !csc_slot[j])
        k = alloc_top((int)nsec);
    if (k < 0) {
        csc_drop(j);                             /* (else the old ones first: room, and no voice reads them meanwhile) */
        if ((k = alloc((int)nsec)) < 0)
            return CSE_E_FULL;
    }
    hp->slot = (uint8_t)j;
    hp->nsec = (uint8_t)nsec;
    hp->n = (uint8_t)n;
    hp->rsv = (uint8_t)how;
    hp->hseq = e->seq;
    live_set(k, (int)nsec, 1);                   /* (taken: no other entry is given them meanwhile; a restart finds no
                                                  * entry in them, and they are free again) */
    streams_off(k, (int)nsec);
    memset(&cprof, 0, sizeof cprof);
    cprof.t0 = plat_cycles();
    cj.j = (int16_t)j;
    cj.k = (int16_t)k;
    cj.q = cj.i = 0;
    cj.b0 = 0;
    return 0;
}
static int csc_job_slot(void) { return cj.j; }
static FIL csc_f;                                /* (the job's file, open from its first copy step to its end) */
static uint8_t csc_f_open;
static void csc_close(void)
{
    if (csc_f_open)
        f_close(&csc_f);
    csc_f_open = 0;
}
static void csc_abort(void)                      /* the slice starts being written given up: their sectors free */
{
    csc_close();
    if (cj.j < 0)
        return;
    live_set(cj.k, cse_stage.c.nsec, 0);
    cj.j = -1;
}
/* the slice starts being written, a step: one sector erased, or up to 2 KB of the file copied in, or the table
 * written (the entry then found by the voices). Not while a card sample sounds (the card is theirs, and an erase holds
 * the main loop up 40 ms or so) */
#ifndef CL_LEAD_ERASE
#define CL_LEAD_ERASE 0.1f                       /* a load's erase step only with the streams this far ahead (s): it holds
                                                  * the main loop ~40 ms */
#endif
static int csc_room(int erase);
static void csc_step(void)
{
    cs_chunks_t *const hp = &cse_stage.c;
    if (cj.j < 0)
        return;
    const cs_ent_t *e = cse_slot[cj.j];
    if (plat_sd_state() != 1 || !e || e->seq != hp->hseq) {   /* (the card out, or the slot's sample changed) */
        csc_abort();
        return;
    }
    /* while samples play, only with the streams well ahead (an erase holds the main loop ~40 ms, a packed sector ~17):
     * a sample taken during play gets its slice starts within a few seconds, not after the next stop (every hit on its
     * slices from the card meanwhile, dry, 2026-12-07) */
    const int busy = cs_busy();
    if (busy && (!CS_BG || !csc_room(cj.q < hp->nsec))) {
        cprof.waits++;
        return;
    }
    cprof.steps++;
    const int k = cj.k;
    int rc = 0;
    if (cj.q < hp->nsec) {
        const uint32_t c0 = plat_cycles();
        if (plat_data_erase(sec_off(k + cj.q)))
            rc = CSE_E_FLASH;
        cprof.c_erase += plat_cycles() - c0;
        cj.q++;
    } else if (cj.i < hp->n) {
        static cs_src_t o;
        const cs_src_t *s = &e->src;
        uint8_t buf[256] __attribute__((aligned(4)));
        FIL *const f = &csc_f;
        uint32_t budget = busy ? 1u : 2048u;   /* (one sector a pass while samples play) */
        uint32_t c0 = plat_cycles();
        if (!csc_f_open && (rc = cs_open(e->path, &o, f)) == 0)
            csc_f_open = 1;
        cprof.c_open += plat_cycles() - c0;
        if (rc == 0) {
            while (rc == 0 && budget && cj.i < hp->n) {
                const cs_chunk_t *ch = &hp->c[cj.i];
                const uint32_t cb = csc_bytes(s, ch->nf);
                const uint32_t at = sec_off(k) + CS_ENT_HEAD + (uint32_t)ch->off * 4u + cj.b0;
                /* (a sector packed in cs_work, then written from buf: main RAM) */
                const uint32_t fps = CS_DD4_FPS(s->ch), f1 = cj.b0 / 512u * fps,
                               nf = ch->nf - f1 < fps ? ch->nf - f1 : fps;
                uint8_t *const sec = cs_work + 2048;
                const uint32_t nb = cb - cj.b0 < 512u ? cb - cj.b0 : 512u;
                c0 = plat_cycles();
                if ((rc = cs_pk_sector(f, &o, ch->f0 + f1, nf, cs_work, sec)) != 0)
                    break;
                const uint32_t c1 = plat_cycles();
                cprof.c_pack += c1 - c0;
                for (uint32_t b = 0; rc == 0 && b < nb; b += 256u) {
                    const uint32_t m = nb - b < 256u ? nb - b : 256u;
                    memcpy(buf, sec + b, m);
                    rc = put_flash(at + b, buf, m);
                }
                cprof.c_flash += plat_cycles() - c1;
                if (rc)
                    break;
                budget = budget > 1024u ? budget - 1024u : 0u;   /* (two sectors a pass: packing takes time) */
                budget = budget > nb ? budget - nb : 0u;
                if ((cj.b0 += nb) >= cb) {
                    cj.b0 = 0;
                    cj.i++;
                }
            }
            csc_close();                         /* (not kept open between passes: a take's open of another
                                                  * file failed meanwhile, the simulator's bg.xy, 2026-12-07) */
        }
    } else {
        hp->seq = cse_seq++;
        if (plat_data_write(sec_off(k) + 4u, (const uint8_t *)hp + 4, sizeof *hp - 4u))
            rc = CSE_E_FLASH;
        else {
            const uint32_t magic = CSC_MAGIC;
            if (plat_data_write(sec_off(k), &magic, 4))
                rc = CSE_E_FLASH;
        }
        const cs_chunks_t *c = (const cs_chunks_t *)(const void *)plat_data(sec_off(k));
        if (!rc && (!c || c->magic != CSC_MAGIC || !csc_ok(c, k)))
            rc = CSE_E_FLASH;
        if (!rc) {
            const int j = cj.j;
            const cs_chunks_t *old = csc_slot[j];
            cj.j = -1;                           /* (done: its sectors stay taken) */
            csc_slot[j] = c;
            app_card_slot(j);
            if (old && old != c)                 /* (the entry kept live while this one was written: its sectors free,
                                                  * not erased until taken again) */
                kill((const cs_ent_t *)(const void *)old, ent_sec((const cs_ent_t *)(const void *)old));
            if (csc_job_hot)
                csc_hot |= 1u << j;
            else {
                csc_hot &= ~(1u << j);
                if (j == hot_j)
                    hot_j = -1;
            }
            csc_rc = 0;
            cprof.wall = plat_cycles() - cprof.t0;
            return;
        }
    }
    if (rc) {
        csc_rc = rc;
        csc_abort();
    }
}
/* slot j's slice starts as its slice tracks want them now: 1 already, 0 not (w, n: what they want, at the entry's
 * length; an entry with fewer than they want, for want of room, the same while it holds the first of them) */
/* the sectors slot j's slice starts w (n of them) take */
static uint32_t csc_need(int j, const csc_want_t *w, int n)
{
    uint32_t bytes = 0;
    for (int i = 0; i < n; i++)
        bytes += (csc_bytes(&cse_slot[j]->src, w[i].nf) + 3u) & ~3u;
    return (CS_ENT_HEAD + bytes + CSE_SEC - 1u) / CSE_SEC;
}
/* the sectors the numbers set in m (all but the lean ones) want kept: each one's start as it is (2 not there yet) and
 * its slice starts whole at CSE_SLICE_MIN_MS, the length they get when room is short (their copies at lower rates left
 * out: the first to give way). For an app
 * that shares the flash with lean numbers (their starts after these) */
int cse_samples_need(const uint32_t *m)
{
    csc_want_t w[CS_NCH];
    int need = 0;
    for (int j = 0; j < CS_NSLOT - CS_NLEAN; j++) {
        if (!(m[j >> 5] >> (j & 31) & 1u))
            continue;
        if (!cse_slot[j]) {
            need += 2;
            continue;
        }
        need += cse_slot[j]->nsec;
        const int n = csc_wants(j, w, CSE_SLICE_MIN_MS);
        if (n > 0)
            need += (int)csc_need(j, w, n);
    }
    return need;
}
static int csc_same(int j, const csc_want_t *w, int n)
{
    const cs_chunks_t *c = csc_slot[j];
    if (!c)
        return n == 0;
    if (c->rsv & CSC_PART ? c->n >= n : c->n != n)
        return 0;
    for (int i = 0; i < (int)c->n; i++)
        if (c->c[i].f0 != w[i].f0 || c->c[i].nf != w[i].nf)
            return 0;
    return 1;
}
/* ---- copies at lower rates (cs_mips_t; docs/card/MIPS.md) ---- */
static int16_t csm_job = -1;                      /* the slot whose copies are being made (-1: none; | CSM_PACK: its
                                                  * packed copy first) */
#define CSM_PACK 0x100
static uint32_t csm_hseq;                        /* (its entry's seq when begun: a change stops the job) */
static char csm_p[2][64];                        /* the copies' paths (pack_path) */

/* a slot whose copies are worth making: a file the card streams (not kept whole). One that is not DD4 gets a packed
 * (DD4) copy first, which the slot then plays (2026-12-06, the user: a voice's ring 6 KB, not 16, and a third of the
 * card's reads, so poly from a long file fits; the user heard no difference on their own mixes, 31 to 55 dB); then the
 * copies at lower rates and the outline, made from the packed copy */
/* number j ready to play: kept whole in the flash, or streamed from its packed copy (DD4, a quarter of 16-bit's reads),
 * or one that can't be packed (as it is). A long file not packed yet waits, silent: the app says "preparing" (the
 * streams of 16-bit stereo files ran dry while samples played, 2026-12-07) */
int cse_ready(int j)
{
    const cs_ent_t *e = j >= 0 && j < CS_NSLOT ? cse_slot[j] : 0;
    return e && (e->head_n >= e->src.frames || e->src.fmt == CS_DD4 || BIT(csm_fail, j));
}
static int csm_wants(int j)
{
    const cs_ent_t *e = cse_slot[j];
    return e && BIT(cse_here, j) && e->head_n < e->src.frames &&
           (cs_lean(j) || plat_ms() - cse_in_ms[j] >= 1000u || !cse_ready(j)) &&   /* (one just taken that plays heard first: its
                                                                     * copies a second after; one waiting at once) */
           (e->src.fmt != CS_DD4 || (CS_LOWER_RATES && !cs_lean(j) && !(csm_slot(j) && csm_slot(j)->hseq == e->seq)));
}
/* the packed copy being made given up (begun again later, or found made) */
static void csm_halt(void)
{
    if (csm_job >= 0 && (csm_job & CSM_PACK)) {
        cs_pack_abort();
        f_unlink(csm_p[1]);
        csm_job = -1;
    }
}
/* slot j to its packed copy (made): the slot's entry made again from it (its slice starts and copies again too) */
static int csm_use_packed(int j)
{
    memcpy(cse_again, cse_slot[j]->path, CS_PATH);
    if (CS_BG && !cse_ready(j))                 /* (one waiting, silent: loaded a step a pass, the streams play on) */
        return cse_load_as(j, cse_again, CSP_DD4, 1);
    return cse_load(j, cse_again, CSP_DD4);
}

#if CS_LOWER_RATES
/* slot j's copies (made, at csm_p) entered: their starts into CSM_NSEC sectors, two thirds the half copy's. 0 or
 * CS_E_* / CSE_E_* */
static int csm_write(int j)
{
    cs_mips_t *const hp = &cse_stage.m;
#define hd (*hp)
    uint8_t buf[256] __attribute__((aligned(4)));
    const cs_ent_t *e = cse_slot[j];
    FIL f;
    int k, rc;
    memset(&hd, 0xFF, sizeof hd);
    memset(hd.src, 0, sizeof hd.src);
    for (int i = 0; i < 2; i++)
        if ((rc = cs_open(csm_p[i], &hd.src[i], 0)) != 0)
            return rc;
    const uint32_t room = CSM_NSEC * CSE_SEC - CS_ENT_HEAD - 2u * CS_OL_N - 4u, bpf = 2u * hd.src[0].ch;
    uint32_t n0 = room * 2u / 3u / bpf, n1;
    if (n0 > hd.src[0].frames)
        n0 = hd.src[0].frames;
    n1 = (room - n0 * bpf) / bpf;
    if (n1 > hd.src[1].frames)
        n1 = hd.src[1].frames;
    hd.head_n[0] = n0;
    hd.head_n[1] = n1;
    hd.off[0] = CS_ENT_HEAD;
    hd.off[1] = CS_ENT_HEAD + ((n0 * bpf + 3u) & ~3u);
    const uint32_t ol = (hd.off[1] + n1 * bpf + 3u) & ~3u;   /* (the outline after: cs_mips_outline) */
    const uint32_t nsec = (ol + 2u * CS_OL_N + CSE_SEC - 1u) / CSE_SEC;
    csm_drop(j);
    if ((k = alloc((int)nsec)) < 0)
        return CSE_E_FULL;
    streams_off(k, (int)nsec);
    for (uint32_t q = 0; q < nsec; q++)
        if (plat_data_erase(sec_off(k + (int)q)))
            return CSE_E_FLASH;
    for (int i = 0; i < 2; i++) {
        const uint32_t hb = hd.head_n[i] * bpf, per = 256u / bpf * bpf;
        uint32_t at = sec_off(k) + hd.off[i];
        if ((rc = cs_open(csm_p[i], &hd.src[i], &f)) != 0)   /* (the same again: its file open) */
            return rc;
        for (uint32_t b0 = 0; b0 < hb; b0 += per) {
            const uint32_t nb = hb - b0 < per ? hb - b0 : per;
            if ((rc = head_put(&f, &hd.src[i], b0, nb, buf, at)) != 0) {
                f_close(&f);
                return rc;
            }
            at += nb;
        }
        f_close(&f);
    }
    {                                            /* the outline, from the half copy's header */
        UINT got;
        if ((rc = cs_open(csm_p[0], &hd.src[0], &f)) != 0)
            return rc;
        for (uint32_t b0 = 0; b0 < 2u * CS_OL_N; b0 += 240u) {
            if (f_lseek(&f, CS_OL_AT + b0) != FR_OK || f_read(&f, buf, 240u, &got) != FR_OK || got != 240u) {
                f_close(&f);
                return CS_E_IO;
            }
            if ((rc = put_flash(sec_off(k) + ol + b0, buf, 240u)) != 0) {
                f_close(&f);
                return rc;
            }
        }
        f_close(&f);
    }
    hd.seq = cse_seq++;
    hd.slot = (uint8_t)j;
    hd.nsec = (uint8_t)nsec;
    hd.n = 2;
    hd.rsv = 1;                                  /* (an outline: cs_mips_outline) */
    hd.hseq = e->seq;
    if (plat_data_write(sec_off(k) + 4u, (const uint8_t *)&hd + 4, sizeof hd - 4u))
        return CSE_E_FLASH;
    {
        const uint32_t magic = CSM_MAGIC;
        if (plat_data_write(sec_off(k), &magic, 4))
            return CSE_E_FLASH;
    }
    const cs_mips_t *m = (const cs_mips_t *)(const void *)plat_data(sec_off(k));
    if (!m || m->magic != CSM_MAGIC || !csm_ok(m, k))
        return CSE_E_FLASH;
    live_set(k, (int)nsec, 1);
    {
        uint32_t f0 = plat_lock();
        cse_mips_of[j] = m;
        plat_unlock(f0);
    }
    return 0;
#undef hd
}

#endif
/* every stream that plays far enough ahead for a copy's step while it plays: CSM_LEAD seconds ready, not capped by its
 * ring (a ring too short for it: the copy waits until no card sample sounds), and none waiting for its ring. A step
 * ends the streams (the card is the file's for it), which open again after it, as after the screen's turn */
#ifndef CSM_LEAD
#define CSM_LEAD 0.05f
#endif
static int csm_room_for(float lead)
{
    cs_stream_t *l[32];
    const int n = cse_nst < 32 ? cse_nst : 32;
    for (int i = 0; i < n; i++) {
        if (cse_st[i].src && !cse_st[i].cap)
            return 0;
        l[i] = &cse_st[i];
    }
    return cs_lead(l, n, lead) >= 0.0f;          /* (lead, or 3/4 of a ring that holds less: a stereo 16-bit ring is 93 ms,
                                                  * so a 100 ms lead was never there and a slice start job waited for
                                                  * ever while the sequencer ran, 2026-12-07) */
}
static int csm_room(void) { return csm_room_for(CSM_LEAD); }
static int csc_room(int erase) { return csm_room_for(erase ? CL_LEAD_ERASE : CSM_LEAD); }
/* (main loop, every pass) the long slots' copies made, one slot at a time, a step (2 KB of the file) a pass; found on
 * the card already (made before, for this file), only entered. A copy begun goes on while card samples play, a step
 * whenever every stream is far enough ahead (csm_room), each step shorter; beginning one (its file's room taken on the
 * card) and finishing it (its start written to the flash, the slot switched to it) wait until no card sample sounds */
#ifndef FM1B_SD_CHECK
#define FM1B_SD_CHECK 0
#endif
static void csm_tick(void)
{
    int rc;
    static uint8_t csm_done;                     /* (the job's last step taken while samples played: its end to come) */
    if (plat_sd_state() != 1) {
        if (csm_job >= 0) {
            if (csm_job & CSM_PACK)
                cs_pack_abort();                 /* (its .CS_ left: never found as made, written over next time) */
#if CS_LOWER_RATES
            else
                cs_mip_abort();
#endif
            csm_job = -1;
        }
        return;
    }
    if (cj.j >= 0 || FM1B_SD_CHECK)              /* (a slice job shares cse_stage: first; a check build streams the
                                                  * file itself) */
        return;
    const int quiet = !cs_busy();
    /* while samples play or may: only a waiting number's packed copy (it is silent till then), a step whenever the
     * streams are well ahead (a step writes the card, and a write holds the reads up tens of ms: those streams are
     * packed copies, a ring four times as long); the copies at lower rates and the rest at the stop */
    const int urgent = csm_job >= 0 && (csm_job & CSM_PACK) && !cse_ready(csm_job & ~CSM_PACK);
    if (!quiet && !urgent) {
        if (csm_job >= 0 && !csm_done) {         /* (one begun: given up, its files closed, begun again at the stop. A
                                                  * file left open meanwhile broke the takes, the simulator's bg.xy) */
            if (csm_job & CSM_PACK) {
                cs_pack_abort();
                f_unlink(csm_p[1]);
            }
#if CS_LOWER_RATES
            else
                cs_mip_abort();
#endif
            csm_job = -1;
        }
        if (csm_job >= 0)
            return;
        /* (no job: a waiting number's packed copy may begin, below) */
    }
    if (!quiet && csm_job >= 0 && !csm_room())   /* (a waiting number's copy: a step with the streams ahead) */
        return;
    if (csm_job >= 0 && (csm_job & CSM_PACK)) {  /* (the packed copy, written as .CS_, renamed once whole) */
        const int j = csm_job & ~CSM_PACK;
        const cs_ent_t *e = cse_slot[j];
        if (!e || e->seq != csm_hseq) {
            cs_pack_abort();
            f_unlink(csm_p[1]);
            csm_job = -1;
            return;
        }
        rc = csm_done ? 0 : cs_pack_step(e->path, CSP_DD4, (uint8_t *)cs_work,
                                         (quiet ? (cse_ready(j) ? 8u : 20u) : 4u) * 24000u);
                                                 /* (8 ms a pass: the keys and screen hardly wait; a sector took
                                                  * ~17 ms a pass, two at a time; 4 while samples play; 20 for one
                                                  * waiting to play, with nothing playing: it is ready sooner) */
        if (rc == 1)
            return;
        if (!rc && !quiet && cse_ready(j)) {     /* (whole: switched to once no card sample sounds; one waiting, silent,
                                                  * at once) */
            csm_done = 1;
            return;
        }
        csm_done = 0;
        csm_job = -1;
        f_unlink(csm_p[0]);
        if (rc || f_rename(csm_p[1], csm_p[0]) != FR_OK || csm_use_packed(j)) {
            f_unlink(csm_p[1]);
            BSET(csm_fail, j);
        }
        return;
    }
#if CS_LOWER_RATES
    if (csm_job >= 0) {
        const cs_ent_t *e = cse_slot[csm_job];
        if (!e || e->seq != csm_hseq) {          /* (the slot changed meanwhile) */
            cs_mip_abort();
            csm_job = -1;
            return;
        }
        rc = csm_done ? 0 : cs_mip_step((uint8_t *)cs_work);
        if (rc == 1)
            return;
        if (!rc && !quiet) {                     /* (whole: entered once no card sample sounds) */
            csm_done = 1;
            return;
        }
        csm_done = 0;
        if (rc == 0)
            rc = csm_write(csm_job);
        if (rc)
            BSET(csm_fail, csm_job);
        csm_job = -1;
        return;
    }
#endif
    for (int j = 0; j < CS_NSLOT; j++) {
        if (!csm_wants(j) || BIT(csm_fail, j) || (!quiet && cse_ready(j)))
            continue;                            /* (while samples play: only the waiting ones) */
        const cs_ent_t *e = cse_slot[j];
        FILINFO fi;
        if (e->src.fmt != CS_DD4) {              /* (its packed copy first: found, or begun) */
            if (pack_path(e->path, CSP_DD4, csm_p[0])) {
                BSET(csm_fail, j);
                return;
            }
            if (f_stat(csm_p[0], &fi) == FR_OK) {
                if (!quiet && cse_ready(j))
                    return;                      /* (the switch writes the flash: once no card sample sounds; a waiting
                                                  * one, silent, at once) */
                if (csm_use_packed(j))
                    BSET(csm_fail, j);
                return;
            }
            cs_mkdirs();
            memcpy(csm_p[1], csm_p[0], sizeof csm_p[0]);
            csm_p[1][len_of(csm_p[1]) - 1] = '_';
            if (cs_pack_begin(e->path, csm_p[1], CSP_DD4, (uint8_t *)cs_work))
                BSET(csm_fail, j);
            else {
                csm_job = (int16_t)(j | CSM_PACK);
                csm_hseq = e->seq;
            }
            return;
        }
#if CS_LOWER_RATES
        if (pack_path(e->path, CSP_HALF, csm_p[0]) || pack_path(e->path, CSP_QUARTER, csm_p[1])) {
            BSET(csm_fail, j);
            return;
        }
        if (f_stat(csm_p[0], &fi) == FR_OK && f_stat(csm_p[1], &fi) == FR_OK) {
            if (!quiet)
                return;                          /* (entering them writes the flash: once no card sample sounds) */
            if (csm_write(j))
                BSET(csm_fail, j);
            return;
        }
        cs_mkdirs();
        if (cs_mip_begin(e->path, csm_p[0], csm_p[1]))
            BSET(csm_fail, j);
        else {
            csm_job = (int16_t)j;
            csm_hseq = e->seq;
        }
#endif
        return;
    }
}
/* slot j's copies still to come (the page says "Preparing 40%"): 1 + the percent done, or 0 none to come. The packed
 * copy the first half (for a file not packed yet), the copies at lower rates the rest */
int cse_preparing(int j)
{
    if (!(j >= 0 && j < CS_NSLOT && csm_wants(j) && !BIT(csm_fail, j) && plat_sd_state() == 1))
        return 0;
    const int packed = cse_slot[j]->src.fmt == CS_DD4;
    uint32_t pct = packed ? 50u : 0u;
    if (csm_job >= 0 && (csm_job & ~CSM_PACK) == j)
        pct += (csm_job & CSM_PACK ? cs_pack_pct() : cs_mip_pct()) / 2u;
    if (!cse_ready(j))                           /* (waiting to play: its packed copy is the whole of it) */
        pct = csm_job == (j | CSM_PACK) ? cs_pack_pct() : 0u;
    if (packed && !CS_LOWER_RATES)
        pct = 99u;
    return 1 + (int)(pct > 99u ? 99u : pct);
}
/* (main loop, every pass) the slots' slice starts kept as the slice tracks want them: looked at every 250 ms; a change
 * written once it has stood for a second and no card sample sounds (a flash write holds the pump up, as autosave's) */
static uint32_t csc_tried[CS_NSLOT - CS_NLEAN];   /* the free sectors (+1) when slot j's starts were last written
                                                   * or found no room to grow: not tried again until that changes (a
                                                   * lean number has none) */
static int16_t cse_which = -1;                  /* (cse_tick's: kept for cse_jobs) */
static uint8_t csc_due;                         /* (a slot's slice starts none yet, not the ones wanted or being made longer) */
int cse_slices_due(void) { return csc_due; }
/* what every slot's slice starts should be, as one number: it changes with any slot's sample, slices or start knobs */
static uint32_t csc_sig(csc_want_t *w)
{
    uint32_t h = 0;
    for (int j = 0; j < CS_NSLOT - CS_NLEAN; j++) {
        if (!cse_slot[j])
            continue;
        const int n = csc_wants(j, w, CSE_SLICE_MIN_MS);
        h = h * 31u + cse_slot[j]->seq;
        for (int i = 0; i < n; i++)
            h = h * 31u + w[i].f0;
    }
    return h;
}
/* slot j's slice starts written again as `need` sectors would find a place, their own given back */
static int csc_fits(int j, uint32_t need)
{
    const cs_chunks_t *c = csc_slot[j];
    const int k = ent_sec((const cs_ent_t *)(const void *)c);
    live_set(k, c->nsec, 0);
    const int at = alloc((int)need);
    live_set(k, c->nsec, 1);
    return at >= 0;
}
/* the longest slice starts, ms, that every slot's have room for at once (the free sectors and those the slice starts hold
 * now, a slot's in one window); CSE_SLICE_MIN_MS if even those don't fit. Each slot took the longest that fitted when its
 * turn came: two breaks at 80 ms left a third and a fourth with half of theirs, the rest dry at every hit (2026-12-23) */
static const uint8_t CSC_MS[] = {CSE_SLICE_MS, 70, 60, 50, CSE_SLICE_MIN_MS};
static uint32_t csc_fair(csc_want_t *w)
{
    enum { NS = CS_NSLOT - CS_NLEAN, NW = 4 };   /* (a fourth window's sectors on: left out, as if taken) */
    uint8_t room[NW] = {0}, sz[NS];
    for (int k = 0; k < (int)cse_nsec; k++)
        if (!live_get(k) && sec_win(k) < NW)
            room[sec_win(k)]++;
    for (int j = 0; j < NS; j++)
        if (cse_slot[j] && csc_slot[j]) {
            const int q = sec_win(ent_sec((const cs_ent_t *)(const void *)csc_slot[j]));
            if (q < NW)
                room[q] = (uint8_t)(room[q] + csc_slot[j]->nsec);
        }
    for (unsigned i = 0; i < sizeof CSC_MS; i++) {
        uint8_t left[NW];
        memcpy(left, room, sizeof left);
        for (int j = 0; j < NS; j++) {
            const int n = cse_slot[j] && BIT(cse_here, j) ? csc_wants(j, w, CSC_MS[i]) : 0;
            const uint32_t need = n ? csc_need(j, w, n) : 0u;
            sz[j] = (uint8_t)(need < 255u ? need : 255u);
        }
        for (;;) {                               /* (the biggest first, each in the first window with room) */
            int b = 0, q = 0;
            for (int j = 1; j < NS; j++)
                if (sz[j] > sz[b])
                    b = j;
            if (!sz[b])
                return CSC_MS[i];
            while (q < NW && left[q] < sz[b])
                q++;
            if (q == NW)
                break;
            left[q] = (uint8_t)(left[q] - sz[b]);
            sz[b] = 0;
        }
    }
    return CSE_SLICE_MIN_MS;
}
/* the flash short of room for slice starts: every number's copies at lower rates given up (and not made again), as a
 * note pitched far up can stream from the file but a slice with no start runs dry at every hit (2026-12-07: a full
 * flash kept 12 of a long file's 31 slice starts; two files' copies held the room for the rest). 1: some were */
static int csm_give_up_all(void)
{
    int any = 0;
#if CS_LOWER_RATES
    if (csm_job >= 0 && !(csm_job & CSM_PACK)) {   /* (one being made: stopped, or it would take the room back) */
        cs_mip_abort();
        BSET(csm_fail, csm_job);
        csm_job = -1;
        any = 1;
    }
#endif
    for (int j = 0; j < CS_NSLOT; j++)
        if (csm_slot(j)) {
            csm_drop(j);
            BSET(csm_fail, j);
            any = 1;
        }
    return any;
}
/* the longest free run of sectors in one window */
static uint32_t free_run(void)
{
    uint32_t run = 0, best = 0;
    for (int q = 0; q < (int)cse_nsec; q++) {
        if (live_get(q))
            run = 0;
        else
            run = q && sec_win(q) == sec_win(q - 1) && !live_get(q - 1) ? run + 1u : 1u;
        best = run > best ? run : best;
    }
    return best;
}
/* (stopped, the flash's free room in pieces too short for slice starts that fit in all of it) every sample's start
 * entry taken again from its file, the lowest first, each into the lowest room that holds it (alloc: first fit; a load
 * writes its new entry before the old one goes), so the room left is one run at the top. Blocking: a second or two of
 * card reads and flash writes, while nothing plays (2026-12-07: 14 sectors free, the longest run 6, so a long file's
 * 31 slice starts at 40 ms, 16 sectors, kept only 12 and its other slices started dry) */
static uint32_t cmp_t;
static void cse_compact(void)
{
    for (int pass = 0; pass < CS_NSLOT; pass++) {
        int best = -1, bk = 0x7FFF;              /* (the lowest entry that a lower room holds) */
        for (int j = 0; j < CS_NSLOT; j++) {
            const cs_ent_t *e = cse_slot[j];
            if (!e || !BIT(cse_here, j))
                continue;
            const int k = ent_sec(e), lo = alloc(e->nsec);
            if (lo >= 0 && lo < k && k < bk) {
                best = j;
                bk = k;
            }
        }
        if (best < 0)
            return;
        const cs_ent_t *e = cse_slot[best];
        const uint32_t n = len_of(e->path);
        const int csp = n > 4u && (e->path[n - 1] | 32) == 'p' && (e->path[n - 2] | 32) == 's' &&
                        (e->path[n - 3] | 32) == 'c' && e->path[n - 4] == '.';
        const int codec = e->src.fmt == CS_DD4 && !csp ? CSP_DD4 : 0;
        memcpy(cse_again, e->path, CS_PATH);
        csc_drop(best);
        csm_drop(best);
        if (cse_load(best, cse_again, codec))
            return;                              /* (not taken again: left as the load left it, cse_check's next) */
    }
}
void cse_tick(void)
{
    static uint32_t last, since, sig_was;         /* (what the slots want, csc_sig, the same since `since`) */
    csc_want_t *const w = (csc_want_t *)(void *)cs_work;   /* (main loop's, free now; read only, never a flash write's
                                                           * source) */
    const uint32_t now = plat_ms();
    if (cl.j >= 0) {                             /* (a load in the background: a step a pass, first and alone) */
        const int quiet = !cs_busy();
        if (plat_sd_state() != 1)
            cl_drop();
        else if (quiet || csm_room_for(cl.erased < cl.nsec ? CL_LEAD_ERASE : CSM_LEAD))
            cl_step((quiet ? 8u : 3u) * 24000u);
        return;
    }
    csc_step();                                  /* (the slice starts being written: a step a pass) */
    csm_tick();                                  /* (the copies at lower rates: every pass) */
    while (miss_r != miss_w) {                   /* (the render's misses: the hot list, one slot's at a time) */
        const uint32_t i = miss_r++ % CSE_NMISS, a = miss_a[i];
        const cs_ent_t *const e = miss_e[i];
        int j = 0;
        while (j < CS_NSLOT && cse_slot[j] != e)
            j++;
        if (j == CS_NSLOT)
            continue;
        if (j != hot_j) {                        /* (another slot's: taken up once the last one's are all written, or
                                                  * it has gone quiet) */
            if (hot_j >= 0 && now - hot_t < 4000u && cse_slot[hot_j] && (!csc_slot[hot_j] || ((csc_hot >> hot_j) & 1u)))
                continue;
            hot_j = (int16_t)j;
            hot_n = hot_done = 0;
        }
        int q = 0;
        while (q < hot_n && hot_a[q] != a)
            q++;
        if (q == hot_n && hot_n < CSE_NMISS) {
            hot_a[hot_n++] = a;
            hot_t = now;
        }
    }
    if (CS_BG && cj.j >= 0 && !csc_job_hot && cs_busy())
        csc_abort();                             /* (while samples play, only the starts the notes hit are written: a
                                                  * whole set's reads held the streams up, dry at most hits for the
                                                  * 7 to 18 s it took on a long file, 2026-12-07; written at the stop) */
    if (now - last < 250u || plat_sd_state() != 1 || cj.j >= 0)
        return;
    last = now;
    for (int j = 0; j < CS_NSLOT; j++)          /* (a slot's starts for the file it held before: no voice reads them,
                                                  * cse_chunks; gone, so the new file is seen to have none) */
        if (csc_slot[j] && (!cse_slot[j] || csc_slot[j]->hseq != cse_slot[j]->seq))
            csc_drop(j);
    if (CS_BG && hot_j >= 0 && hot_n > hot_done && cs_busy() && now - hot_t >= 150u) {
        /* the starts the notes hit, first (a slot with none kept yet, or only such): a short entry, the voices on it as
         * soon as it is written, the last one live meanwhile; written again as new ones are hit, and the whole set once
         * none has been for a while (below) */
        const int j = hot_j;
        if (cse_slot[j] && BIT(cse_here, j) && (!csc_slot[j] || ((csc_hot >> j) & 1u))) {
            int n = csc_wants(j, w, CSE_SLICE_MIN_MS), m = 0;
            for (int i = 0; i < n; i++)
                for (int q = 0; q < hot_n; q++)
                    if (hot_a[q] - w[i].f0 < w[i].nf) {   /* (the frame hit, anywhere in the start: a start begins a
                                                  * packed unit, up to 447 frames before it) */
                        w[m++] = w[i];
                        break;
                    }
            hot_done = hot_n;
            if (m) {
                csc_keep = 1;
                csc_job_hot = 1;
                csc_rc = csc_write(j, w, m, CSE_SLICE_MIN_MS | CSC_PART);
                csc_keep = 0;
                return;
            }
        } else
            hot_j = -1;
    }
    for (int j = 0; j < CS_NSLOT; j++)          /* (slice starts no track wants now freed first: their room for the
                                                  * ones wanted; a sample picked over another kept the old one's until
                                                  * after its own were written short, 2026-12-07) */
        if (csc_slot[j] && cse_slot[j] && !slot_sounds(j) && csc_wants(j, w, CSE_SLICE_MIN_MS) == 0)
            csc_drop(j);
    if (CS_BG && cs_busy())
        return;                                  /* (while samples play: the starts the notes hit only, above; the
                                                  * whole sets at the stop) */
    int lack = 0, brief = 0;                     /* a slot without all its slice starts; one with shorter ones */
    for (int j = 0; j < CS_NSLOT - CS_NLEAN; j++) {
        const cs_chunks_t *c = csc_slot[j];
        if (!cse_slot[j] || !BIT(cse_here, j))
            continue;
        if (c ? (c->rsv & CSC_PART) != 0 : csc_wants(j, w, CSE_SLICE_MIN_MS) > 0)
            lack = 1;
        else if (c && c->rsv < CSE_SLICE_MS)
            brief = 1;
    }
    const uint32_t fair = lack || brief ? csc_fair(w) : CSE_SLICE_MS;
    for (int p = 0; p < 2 * (CS_NSLOT - CS_NLEAN); p++) {   /* (a lean number has no slice starts) */
        /* the slots with none, or not the ones wanted, first; those kept short made longer after them (one's rewrites,
         * 2 s each, came before the next one's first starts, 2026-12-22) */
        const int j = p % (CS_NSLOT - CS_NLEAN), grow = p >= CS_NSLOT - CS_NLEAN;
        if (!cse_slot[j] || !BIT(cse_here, j))
            continue;
        const unsigned ms = csc_slot[j] ? csc_slot[j]->rsv & ~CSC_PART : 0u;
        int n;
        if ((csc_hot >> j) & 1u)                 /* (only the starts hit first: the whole set next, while it plays) */
            n = 0;
        else if (ms) {                           /* (the length it was written at) */
            n = csc_wants(j, w, ms);
            if (csc_same(j, w, n) && !grow) {
                if (!lack || ms <= fair)
                    continue;
                n = csc_wants(j, w, fair);       /* (longer than there is room for in all, another without: shorter) */
            } else if (csc_same(j, w, n)) {
                /* written short or partly when the flash was full: made longer (or whole) once there is room again.
                 * Tried again only after the free room changes, so a rewrite that gets no further isn't repeated */
                const uint32_t free_now = (uint32_t)cse_free_sectors();
                if (!(ms < fair || (csc_slot[j]->rsv & CSC_PART)) || csc_tried[j] == free_now + 1u)
                    continue;
                /* not while samples play or may: the rewrite drops these first, and every hit then came from the
                 * card for the seconds the new ones took (2026-12-07) */
                if (cs_busy())
                    continue;
                const unsigned up = csc_slot[j]->rsv & CSC_PART ? ms : ms < CSE_SLICE_MIN_MS ? CSE_SLICE_MIN_MS : ms + 10u;
                n = csc_wants(j, w, up);
                if (csc_need(j, w, n) > free_now + csc_slot[j]->nsec && !(csc_slot[j]->rsv & CSC_PART && csm_give_up_all())) {
                    csc_tried[j] = free_now + 1u;
                    continue;
                }
                if (!(csc_slot[j]->rsv & CSC_PART) && !csc_fits(j, csc_need(j, w, n))) {
                    csc_tried[j] = free_now + 1u;   /* (room in all, not in one piece: written again as short) */
                    continue;
                }
            }
        } else {                                 /* (none yet, or written before the length was kept) */
            n = csc_wants(j, w, CSE_SLICE_MIN_MS);
            if (csc_same(j, w, n))
                continue;
            n = csc_wants(j, w, CSE_SLICE_MS);
            if (csc_same(j, w, n))
                continue;
        }
        csc_due = grow || csc_tried[j] != (uint32_t)cse_free_sectors() + 1u;   /* (one made longer has none while it is
                                                  * written; not one that found no room) */
        cse_which = (int16_t)j;
        const uint32_t sig = csc_sig(w);
        if (sig != sig_was) {                    /* (a knob turning, a project opening: every slot waits this second at
                                                  * once, not each its own after the last one's write, 2026-12-22) */
            sig_was = sig;
            since = now;
        } else if (now - since >= 1000u) {
            /* the longest starts that find room, no longer than every slot's fit at (csc_fair); at the shortest, as many as do. A window is 27 sectors at most: a
             * long stereo file's 16 slices at 40 ms are 113 KB, past it (none were kept: every slice from the card,
             * 2026-12-06). 10 ms still covers a read's first block at a new place (1.5 to 5 ms) */
            /* Never shorter than CSE_SLICE_MIN_MS: the main loop sees a new start only at its next pass (25-35 ms on the
             * FM-1 under a heavy render) and the card's first block comes after that, so a shorter start runs dry at
             * every hit (16 ms starts: 3-12 ms of silence each, 2026-12-07). Fewer starts kept whole rather than all of
             * them too short to help */
            csc_job_hot = 0;
            csc_keep = (csc_hot >> j) & 1u;      /* (a hot entry kept live while the whole set is written) */
            for (unsigned k = 0; k < sizeof CSC_MS; k++) {
                if (CSC_MS[k] > fair)
                    continue;
                n = csc_wants(j, w, CSC_MS[k]);
                if ((csc_rc = csc_write(j, w, n, CSC_MS[k])) != CSE_E_FULL)
                    break;
            }
            if (csc_rc == CSE_E_FULL && !csc_keep && csm_give_up_all()) {   /* (the copies' room, then once more) */
                n = csc_wants(j, w, CSE_SLICE_MIN_MS);
                csc_rc = csc_write(j, w, n, CSE_SLICE_MIN_MS);
            }
            if (csc_rc == CSE_E_FULL && !csc_keep && !cs_busy() && (!cmp_t || now - cmp_t > 60000u)) {
                n = csc_wants(j, w, CSE_SLICE_MIN_MS);   /* (room in all, not in one piece: the flash compacted) */
                const uint32_t need = csc_need(j, w, n);
                if (need <= (uint32_t)cse_free_sectors() && need > free_run()) {
                    cmp_t = now ? now : 1u;
                    cse_compact();
                    if (cse_slot[j]) {
                        n = csc_wants(j, w, CSE_SLICE_MIN_MS);
                        csc_rc = csc_write(j, w, n, CSE_SLICE_MIN_MS);
                    }
                }
            }
            while (csc_rc == CSE_E_FULL && n > 1 && !(csc_keep && cs_busy())) {
                n = n * 3 / 4;
                csc_rc = csc_write(j, w, n, CSE_SLICE_MIN_MS | CSC_PART);
            }
            csc_keep = 0;
            csc_tried[j] = (uint32_t)cse_free_sectors() + 1u;
            cse_which = -1;
        }
        return;                                  /* (one slot at a time) */
    }
    cse_which = -1;
    csc_due = 0;
}
/* (measuring) slot j's starts as stored: o[0] its file's frames (0: no entry), o[1] its start's frames, o[2] its
 * slice starts' entry for this sample (1) or a stale one (2) or none (0), o[3] their count, then each start's first
 * frame and frames; with want, the starts the app wants at 40 ms instead (csc_wants). The values put, at most max */
int cse_chunks_dump(int j, int want, uint32_t *o, int max)
{
    const cs_ent_t *e = j >= 0 && j < CS_NSLOT ? cse_slot[j] : 0;
    const cs_chunks_t *c = e ? csc_slot[j] : 0;
    int k;
    if (max < 4)
        return 0;
    if (want == 2) {                             /* (the flash's use: each slot with any, its start's, its copies' and
                                                  * its slice starts' sectors; then the free ones) */
        k = 0;
        uint32_t lean = 0, nlean = 0;            /* (the lean numbers' sectors and entries, told apart at the end) */
        for (int i = CS_NSLOT - CS_NLEAN; i < CS_NSLOT; i++)
            if (cse_slot[i]) {
                lean += cse_slot[i]->nsec;
                nlean++;
            }
        for (int i = 0; i < CS_NSLOT - CS_NLEAN && k + 4 <= max - 2; i++) {
            const cs_ent_t *x = cse_slot[i];
            const uint32_t a = x ? x->nsec : 0u, b = csm_slot(i) ? csm_slot(i)->nsec : 0u,
                           d = csc_slot[i] ? csc_slot[i]->nsec : 0u;
            if (a | b | d) {
                o[k++] = (uint32_t)i;
                o[k++] = a;
                o[k++] = b;
                o[k++] = d;
            }
        }
        {                                        /* (and the longest free run in one window) */
            uint32_t run = 0, best = 0;
            for (int q = 0; q < (int)cse_nsec; q++) {
                run = live_get(q) || (q && sec_win(q) != sec_win(q - 1)) ? (live_get(q) ? 0u : 1u) : run + 1u;
                best = run > best ? run : best;
            }
            o[k++] = best | 0x40000000u;
        }
        o[k++] = lean | nlean << 16 | 0x20000000u;
        o[k++] = (uint32_t)cse_free_sectors() | 0x80000000u;
        return k;
    }
    o[0] = e ? e->src.frames : 0u;
    o[1] = e ? e->head_n : 0u;
    o[2] = !c ? 0u : c->hseq == e->seq ? 1u : 2u;
    o[3] = 0;
    k = 4;
    if (!e)
        return k;
    if (want) {
        csc_want_t *const w = (csc_want_t *)(void *)cs_work;
        const int n = csc_wants(j, w, CSE_SLICE_MIN_MS);
        for (int i = 0; i < n && k + 2 <= max; i++, o[3]++) {
            o[k++] = w[i].f0;
            o[k++] = w[i].nf;
        }
    } else if (c)
        for (int i = 0; i < c->n && i < CS_NCH && k + 2 <= max; i++, o[3]++) {
            o[k++] = c->c[i].f0;
            o[k++] = c->c[i].nf;
        }
    return k;
}
/* (measuring) the store's jobs: the load going, the slice starts' job, the copies' job, the slot whose starts are
 * waited for (each -1: none) */
void cse_jobs(int32_t *o)
{
    o[0] = cl.j;
    o[1] = cj.j;
    o[2] = csm_job;
    o[3] = cse_which;
    o[4] = (int32_t)miss_w;
    o[5] = (int32_t)miss_r;
    o[6] = hot_j;
    o[7] = hot_n;
}

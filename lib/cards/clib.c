/* SPDX-License-Identifier: MPL-2.0 */
/* Card samples, the folder's list and the tables (cards.h; docs/CARD-SAMPLES.md).
 *
 * The list: every WAV under CS_SAMPLES, sorted by path, in two files on the card, so the folder can hold any number of
 * files and RAM keeps none of them.
 * CS_DIR/LIST: a 16-byte header (clib_hdr_t: written last, so a list cut short is made again), then a record of
 * CLIB_REC bytes a file, in the folder's own order (clib_rec_t: its path under CS_SAMPLES, a hash of the path, its
 * size and date).
 * CS_DIR/ORDER: the files sorted, in 512-byte blocks of CLIB_KB keys (a key: the path's first CLIB_KEY bytes, case
 * folded, and the record's number). Position N is block N / CLIB_KB, key N % CLIB_KB.
 * Made at the card's mount (clib_scan) when the folder changed: a hash over every file's path, size and date tells.
 * Sorted in the work buffer (cs_work, CS_WORK_MIN bytes): runs of CLIB_RUN keys sorted there, then merged pairwise on
 * the card with three block buffers, the run doubling, until one is left.
 *
 * The tables: which file each number holds (a record, clib_rec_t, the file's whole path, a number), CS_DIR/TAB/CUR
 * for the numbers now (the start store's), and the app's own tables by name (clib_save, clib_open). Main loop only. */

#define CLIB_DIR CS_SAMPLES
/* two lists made the same way, picked by cl_k: 0 the samples (WAVs and packed files), 1 the instruments (.sfz files: an
 * app's multisample engine; cls_*) */
static const char *const CL_LIST[2] = {CS_DIR "/LIST", CS_DIR "/SFZ_LIST"};
static const char *const CL_ORDER[2] = {CS_DIR "/ORDER", CS_DIR "/SFZ_ORDER"};
static const char *const CL_ORDER_T[2] = {CS_DIR "/ORDER_T", CS_DIR "/SFZ_ORDER_T"};
static uint8_t cl_k;                            /* the list the calls below work on (the cls_ wrappers set it) */
#define CLIB_LIST (CL_LIST[cl_k])
#define CLIB_ORDER (CL_ORDER[cl_k])
#define CLIB_MAGIC 0x4C424C4Cu                  /* "LLBL" */
#define CLIB_KEY 32u
#define CLIB_KB 14u                             /* keys a block (36 bytes each: 504 of its 512) */
#define CLIB_RUN_B 6u                           /* blocks a first run */
#define CLIB_RUN (CLIB_RUN_B * CLIB_KB)         /* keys a first run: 84, 3 KB of cs_work (7 blocks, 98, until the
                                                 * list's sector buffer came after it, 2026-12-11) */
#define CLIB_DEPTH 8                            /* CS_SAMPLES and the folders inside it, at most: 7 folders deep (a
                                                 * sample pack's folders nest; at 4 its files four folders in were left
                                                 * off the list, 2026-12-07). A DIR (~48 B) and a word each, on the stack */

typedef struct { uint8_t k[CLIB_KEY]; uint32_t i; } clib_key_t;
typedef struct { uint32_t n, rsv; clib_key_t k[CLIB_KB]; } clib_blk_t;
typedef struct { uint32_t magic, n, sig, nb; } clib_hdr_t;
typedef char clib_blk_ok[sizeof(clib_blk_t) == 512u ? 1 : -1];
typedef char clib_rec_ok[sizeof(clib_rec_t) == CLIB_REC && CLIB_RUN * 36u + CLIB_REC + 512u <= CS_WORK_MIN ? 1 : -1];

static uint32_t cl_n[2];                        /* files in each list (0: none, or no card) */
#define clib_n (cl_n[cl_k])
#ifdef PLAT_HOST
static uint32_t clib_made;                      /* (the simulator's: lists made) */
#endif

static uint32_t fnv(uint32_t h, const void *p, uint32_t n)
{
    const uint8_t *b = (const uint8_t *)p;
    while (n--)
        h = (h ^ *b++) * 16777619u;
    return h;
}

static int is_wav(const char *n, uint32_t k)    /* a sample's file: a WAV, or a packed one (.csp: card.c's CSP1, made
                                                 * on a computer: it plays at once, no packing on the device) */
{
    if (k < 5)
        return 0;
    n += k - 4;
    return n[0] == '.' && (((n[1] | 32) == 'w' && (n[2] | 32) == 'a' && (n[3] | 32) == 'v') ||
                           ((n[1] | 32) == 'c' && (n[2] | 32) == 's' && (n[3] | 32) == 'p'));
}

static int is_sfz(const char *n, uint32_t k)    /* an instrument's file (.sfz) */
{
    if (k < 5)
        return 0;
    n += k - 4;
    return n[0] == '.' && (n[1] | 32) == 's' && (n[2] | 32) == 'f' && (n[3] | 32) == 'z';
}

static void clib_key(clib_key_t *k, const char *path, uint32_t i)
{
    uint32_t j = 0;
    for (; j < CLIB_KEY && path[j]; j++) {   /* (case folded; "/" low: a folder's files before a longer name) */
        const uint8_t c = (uint8_t)path[j];
        k->k[j] = c >= 'A' && c <= 'Z' ? (uint8_t)(c | 32) : c == '/' ? 1u : c;
    }
    for (; j < CLIB_KEY; j++)
        k->k[j] = 0;
    k->i = i;
}
static int key_lt(const clib_key_t *a, const clib_key_t *b)   /* (the sort and the merge keep equal keys in order) */
{
    return memcmp(a->k, b->k, CLIB_KEY) < 0;
}

static int put_n(FIL *f, const void *p, uint32_t n)
{
    UINT bw;
    return f_write(f, p, n, &bw) != FR_OK || bw != n;
}

/* the run's nk keys (cs_work) sorted and written to o as blocks; the blocks written */
static int run_out(FIL *o, clib_key_t *ks, uint32_t nk, uint32_t *nb)
{
    for (uint32_t i = 1; i < nk; i++) {          /* (insertion: 84 keys at most) */
        clib_key_t t = ks[i];
        uint32_t j = i;
        for (; j && key_lt(&t, &ks[j - 1]); j--)
            ks[j] = ks[j - 1];
        ks[j] = t;
    }
    for (uint32_t j = 0; j < nk; j += CLIB_KB) {
        const uint32_t h[2] = {nk - j < CLIB_KB ? nk - j : CLIB_KB, 0};
        if (put_n(o, h, 8) || put_n(o, &ks[j], CLIB_KB * sizeof(clib_key_t)))
            return 1;
        ++*nb;
    }
    return 0;
}

/* CS_SAMPLES walked: each WAV's path, size and date into *sig; with l, its record appended to l and its key into the
 * runs written to o (nb: their blocks). The files */
static uint32_t walk(FIL *l, FIL *o, uint32_t *sig, uint32_t *nb)
{
    DIR d[CLIB_DEPTH];
    uint32_t at[CLIB_DEPTH], n = 0, nk = 0;
    int depth = 0;
    FILINFO fi;
    clib_key_t *ks = (clib_key_t *)(void *)cs_work;
    clib_rec_t *r = (clib_rec_t *)(void *)(cs_work + CLIB_RUN * sizeof(clib_key_t));   /* (past the run) */
    uint8_t *const wb = cs_work + CLIB_RUN * sizeof(clib_key_t) + CLIB_REC;   /* the list's next sector (two records),
                                                 * written whole: FatFs writes a whole sector past its one window, so
                                                 * the folder's sector stays in it (a record at a time, the two took
                                                 * turns there: a write, a read back, the folder's read again; on a
                                                 * USB drive 1.1 ms each, 2026-12-11) */
    uint32_t wn = 0;
    char full[sizeof CLIB_DIR + CLIB_PATH];
    memcpy(full, CLIB_DIR "/", sizeof CLIB_DIR);   /* (not an initializer: that would be a constant of its size) */
    at[0] = 0;
    *sig = 2166136261u;
    if (f_opendir(&d[0], CLIB_DIR) != FR_OK)
        return 0;
    for (;;) {
        if (f_readdir(&d[depth], &fi) != FR_OK || !fi.fname[0]) {   /* (this folder done: back out) */
            f_closedir(&d[depth]);
            if (!depth--)
                break;
            continue;
        }
        const uint32_t a = at[depth], k = len_of(fi.fname);
        if (fi.fname[0] == '.' || a + k + sizeof CLIB_DIR + 1u > CLIB_PATH)   /* (hidden, macOS's ._ files; too long for a
                                                                    * table's whole path) */
            continue;
        memcpy(r->path + a, fi.fname, k + 1u);
        if (fi.fattrib & AM_DIR) {
            if (depth + 1 < CLIB_DEPTH) {
                memcpy(full + sizeof CLIB_DIR, r->path, a + k + 1u);
                r->path[a + k] = '/';
                if (f_opendir(&d[depth + 1], full) == FR_OK)
                    at[++depth] = a + k + 1u;
            }
            continue;
        }
        if (!(cl_k ? is_sfz(fi.fname, k) : is_wav(fi.fname, k)))
            continue;
        if (!(n & 31u))
            app_card_scanning(n, 0);             /* (every 32 files: the app shows how far) */
        r->size = (uint32_t)fi.fsize;
        r->date = (uint32_t)fi.fdate << 16 | fi.ftime;
        r->hash = fnv(2166136261u, r->path, a + k);
        *sig = fnv(fnv(*sig, r->path, a + k + 1u), &r->size, 8u);
        if (l) {
            memset(r->path + a + k, 0, CLIB_PATH - a - k);
            memcpy(wb + wn, r, CLIB_REC);
            if ((wn += CLIB_REC) == 512u) {
                if (put_n(l, wb, 512u))
                    return 0;
                wn = 0;
            }
            clib_key(&ks[nk], r->path, n);
            if (++nk == CLIB_RUN) {
                if (run_out(o, ks, nk, nb))
                    return 0;
                nk = 0;
            }
        }
        n++;
    }
    if (l && wn && put_n(l, wb, wn))
        return 0;
    if (l && nk && run_out(o, ks, nk, nb))
        return 0;
    return n;
}

typedef struct { FIL f; clib_blk_t *b; uint32_t blk, end, pos; } clib_in_t;
static int in_next(clib_in_t *s)                 /* the stream at its next key (0: it has one) */
{
    UINT br;
    if (s->blk < s->end && s->pos < s->b->n)
        return 0;
    if (s->pos >= s->b->n && ++s->blk >= s->end)
        return 1;
    s->pos = 0;
    return f_lseek(&s->f, s->blk * 512u) != FR_OK || f_read(&s->f, s->b, 512, &br) != FR_OK || br != 512 ||
           !s->b->n;
}
static int in_open(clib_in_t *s, const char *p, clib_blk_t *b, uint32_t from, uint32_t end)
{
    s->b = b;
    s->blk = from - 1u;
    s->end = end;
    s->b->n = 0;
    s->pos = 0;
    return f_open(&s->f, p, FA_READ) != FR_OK || (from < end ? in_next(s) : 0);
}

/* the runs of r blocks in src merged pairwise into dst (nb blocks in all): 0, or 1 */
static int merge_pass(const char *src, const char *dst, uint32_t r, uint32_t nb)
{
    clib_blk_t *bb = (clib_blk_t *)(void *)cs_work, *ob = bb + 2;
    FIL o;
    int bad = f_open(&o, dst, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK;
    for (uint32_t s = 0; !bad && s < nb; s += 2u * r) {
        clib_in_t a, b;
        const uint32_t m = s + r < nb ? s + r : nb, e = s + 2u * r < nb ? s + 2u * r : nb;
        bad = in_open(&a, src, &bb[0], s, m) | in_open(&b, src, &bb[1], m, e);
        int ea = s >= m, eb = m >= e;
        ob->n = 0;
        ob->rsv = 0;
        while (!bad && !(ea && eb)) {
            clib_in_t *t = eb || (!ea && !key_lt(&b.b->k[b.pos], &a.b->k[a.pos])) ? &a : &b;
            ob->k[ob->n++] = t->b->k[t->pos++];
            if (ob->n == CLIB_KB) {
                bad = put_n(&o, ob, 512);
                ob->n = 0;
            }
            if (in_next(t)) {
                if (t == &a)
                    ea = 1;
                else
                    eb = 1;
            }
        }
        if (!bad && ob->n)
            bad = put_n(&o, ob, 512);
        f_close(&a.f);
        f_close(&b.f);
    }
    return f_close(&o) != FR_OK || bad;
}

/* the list made again if the folder changed (the card mounted): its files, or -1 (no folder, or the card failed) */
/* each slot's place in the sorted list, once found (clib_pos: a search opened the list ~10 times, ~0.1 s, at a knob's
 * first turn); -1 not known. Forgotten when the list is made again or the slot's table entry changes */
static int16_t clib_at[CS_NTAB] = {[0 ... CS_NTAB - 1] = -1};
static void at_forget(void) { memset(clib_at, 0xFF, sizeof clib_at); }
int clib_scan(void)
{
    FIL l, o;
    clib_hdr_t h = {0, 0, 0, 0};
    uint32_t sig, nb = 0, n;
    UINT br;
    clib_rows_done();                            /* (the list made again: the browser's cursor closed first) */
    clib_n = 0;
    f_mkdir(CS_SAMPLES);                         /* (a new card gets the folder to put samples in) */
    n = walk(0, 0, &sig, &nb);   /* (the instruments' list: its own header's sig and count, its slots' places untouched) */
    if (f_open(&l, CLIB_LIST, FA_READ) == FR_OK) {
        if (f_read(&l, &h, sizeof h, &br) != FR_OK || br != sizeof h)
            h.magic = 0;
        f_close(&l);
    }
    if (h.magic == CLIB_MAGIC && h.sig == sig && h.n == n)
        return (int)(clib_n = n);                 /* (as it was) */
    if (!cl_k)
        at_forget();
    cs_mkdirs();
    if (f_open(&l, CLIB_LIST, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
        return -1;
    int bad = f_open(&o, CLIB_ORDER, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK || put_n(&l, &h, sizeof h);
    if (!bad) {                                   /* (the header 0 until the end: a list cut short is made again) */
        n = walk(&l, &o, &sig, &nb);
        bad = f_close(&o) != FR_OK;
    }
    for (uint32_t r = CLIB_RUN_B; !bad && r < nb; r *= 2u) {   /* (each pass ORDER into ORDER_T, then back) */
        app_card_scanning(n, 1);
        bad = merge_pass(CLIB_ORDER, CL_ORDER_T[cl_k], r, nb);
        f_unlink(CLIB_ORDER);
        bad = bad || f_rename(CL_ORDER_T[cl_k], CLIB_ORDER) != FR_OK;
    }
    if (!bad) {
        const clib_hdr_t w = {CLIB_MAGIC, n, sig, nb};
        bad = f_lseek(&l, 0) != FR_OK || put_n(&l, &w, sizeof w);
    }
    bad |= f_close(&l) != FR_OK;
    if (bad)
        return -1;
#ifdef PLAT_HOST
    clib_made += !cl_k;                          /* (the samples' list's: the instruments' not counted) */
#endif
    return (int)(clib_n = n);
}


/* n bytes at off of a file read (wr 0) or written (wr 1; a file shorter than off is filled with zeros up to it, a
 * file not there made): 0, or 1 (a read: p zeros) */
static int file_at(const char *path, uint32_t off, void *p, uint32_t n, int wr)
{
    FIL f;
    UINT k = 0;
    int bad = f_open(&f, path, wr ? FA_WRITE | FA_OPEN_ALWAYS : FA_READ) != FR_OK;
    if (!bad) {
        if (wr && f_size(&f) < off) {             /* (zeros to off: cs_work's first 512 bytes, never p) */
            memset(cs_work, 0, 512);
            bad = f_lseek(&f, f_size(&f)) != FR_OK;
            for (uint32_t z = (uint32_t)f_size(&f); !bad && z < off; z += k)
                bad = f_write(&f, cs_work, off - z < 512u ? off - z : 512u, &k) != FR_OK || !k;
        }
        bad = bad || f_lseek(&f, off) != FR_OK ||
              (wr ? f_write(&f, p, n, &k) : f_read(&f, p, n, &k)) != FR_OK || k != n;
        bad |= f_close(&f) != FR_OK;
    }
    if (bad && !wr)
        memset(p, 0, n);
    return bad;
}
static uint32_t clib_th[CS_NTAB];               /* (the current table's paths as hashes: tab, th_load) */
static uint8_t clib_th_ok;
/* a table copied (whole: cs_work's) */
static void clib_copy(const char *src, const char *dst)
{
    clib_th_ok = 0;                              /* (the table may be new: its hashes read again at the next take) */
    at_forget();
    FIL a, b;
    UINT n = 0, w;
    if (f_open(&a, src, FA_READ) != FR_OK)
        return;
    if (f_open(&b, dst, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {
        do
            if (f_read(&a, cs_work, 3584u, &n) != FR_OK || f_write(&b, cs_work, n, &w) != FR_OK)
                n = 0;
        while (n == 3584u);
        f_close(&b);
    }
    f_close(&a);
}
static int key_at(uint32_t i, clib_key_t *k)
{
    return file_at(CLIB_ORDER, i / CLIB_KB * 512u + 8u + i % CLIB_KB * sizeof *k, k, sizeof *k, 0);
}

/* the file at sorted position i into r: 0, or 1 */
int clib_get(uint32_t i, clib_rec_t *r)
{
    clib_key_t k;
    return i >= clib_n || key_at(i, &k) || file_at(CLIB_LIST, sizeof(clib_hdr_t) + k.i * CLIB_REC, r, CLIB_REC, 0);
}

/* ---- the tables ---- */
#define CLIB_CUR CS_DIR "/TAB/CUR"
#define CLIB_KEEP CS_DIR "/KEEP"
#define CLIB_R ((clib_rec_t *)(void *)(cs_work + 1024))   /* (two records, staged in the work buffer) */

/* ---- a folder's rows (an app's file browser) ---- */
/* (clib_rows') the list read with its two files kept open: ORDER a block at a time (CLIB_KB keys, in cs_work + 2048:
 * the main loop's, free during the call), LIST's records as wanted. Opening a file a key, as key_at and clib_get do,
 * walked the card's folders each time: a folder of a few hundred files held the main loop seconds, 2026-12-07 */
typedef struct { FIL o, l; uint32_t blk; uint8_t oo, lo; } kcur_t;
static int kc_key(kcur_t *c, uint32_t i, clib_key_t *k)
{
    uint8_t *const b = cs_work + 2048;
    const uint32_t blk = i / CLIB_KB;
    UINT br;
    if (!c->oo) {
        if (f_open(&c->o, CLIB_ORDER, FA_READ) != FR_OK)
            return 1;
        c->oo = 1;
        c->blk = 0xFFFFFFFFu;
    }
    if (blk != c->blk) {
        if (f_lseek(&c->o, blk * 512u) != FR_OK || f_read(&c->o, b, 512, &br) != FR_OK || br != 512)
            return 1;
        c->blk = blk;
    }
    memcpy(k, b + 8u + i % CLIB_KB * sizeof *k, sizeof *k);
    return 0;
}
static int kc_rec(kcur_t *c, const clib_key_t *k, clib_rec_t *r)
{
    UINT br;
    if (!c->lo) {
        if (f_open(&c->l, CLIB_LIST, FA_READ) != FR_OK)
            return 1;
        c->lo = 1;
    }
    return f_lseek(&c->l, sizeof(clib_hdr_t) + k->i * CLIB_REC) != FR_OK || f_read(&c->l, r, CLIB_REC, &br) != FR_OK ||
           br != CLIB_REC;
}
static void kc_close(kcur_t *c)
{
    if (c->oo)
        f_close(&c->o);
    if (c->lo)
        f_close(&c->l);
    c->oo = c->lo = 0;
}
/* the list's positions [*lo, *hi) (within [a, b)) whose keys start as the n key bytes kp do: every file under the
 * folder they name, and past CLIB_KEY bytes others sharing them */
static void kc_range(kcur_t *c, const uint8_t *kp, uint32_t n, uint32_t a, uint32_t b, uint32_t *lo, uint32_t *hi)
{
    clib_key_t m;
    const uint32_t end = b;
    while (a < b) {                              /* (the first key not before kp's bytes) */
        const uint32_t mid = (a + b) / 2u;
        if (kc_key(c, mid, &m) || memcmp(m.k, kp, n) >= 0)
            b = mid;
        else
            a = mid + 1u;
    }
    *lo = a;
    b = end;
    while (a < b) {                              /* (the first key past them) */
        const uint32_t mid = (a + b) / 2u;
        if (kc_key(c, mid, &m) || memcmp(m.k, kp, n) > 0)
            b = mid;
        else
            a = mid + 1u;
    }
    *hi = a;
}
static int fold_eq(const char *a, const char *b, uint32_t n)   /* (n bytes alike, case folded) */
{
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t x = (uint8_t)a[i], y = (uint8_t)b[i];
        if ((x >= 'A' && x <= 'Z' ? x | 32 : x) != (y >= 'A' && y <= 'Z' ? y | 32 : y))
            return 0;
    }
    return 1;
}
int clib_rows(const char *dir, uint32_t *pos, uint8_t *fold, int max)
{
    clib_rec_t *r = CLIB_R;
    clib_key_t kd, k;
    kcur_t c;
    uint32_t lo, hi, seen[CLIB_ROWS_SEEN];
    const uint32_t dl = len_of(dir), kn = dl < CLIB_KEY ? dl : CLIB_KEY;
    int n = 0, ns = 0;
    if (!clib_n || dl + 2u > CLIB_PATH)
        return 0;
    memset(&c, 0, sizeof c);
    clib_key(&kd, dir, 0);
    kc_range(&c, kd.k, kn, 0, clib_n, &lo, &hi);
    for (uint32_t i = lo; i < hi && n < max;) {
        if (kc_key(&c, i, &k))
            break;
        uint32_t p = dl;                         /* (where the key shows this one's next part ends: its 0, a file, or its
                                                  * "/", a folder; CLIB_KEY: past the key, the record tells) */
        while (p < CLIB_KEY && k.k[p] != 0 && k.k[p] != 1u)
            p++;
        if (dl < CLIB_KEY && p < CLIB_KEY) {     /* (the key alone) */
            pos[n] = i;
            if (k.k[p] == 0) {                   /* (a file here) */
                fold[n++] = 0;
                i++;
                continue;
            }
            fold[n++] = 1;                       /* (a folder: its files all at once, their keys start as its path) */
            uint32_t a, b;
            kc_range(&c, k.k, p + 1u, i, hi, &a, &b);
            i = b > i ? b : i + 1u;
            continue;
        }
        if (kc_rec(&c, &k, r))                   /* (past the key: its record) */
            break;
        if (len_of(r->path) <= dl || !fold_eq(r->path, dir, dl)) {   /* (a file only sharing its first bytes) */
            i++;
            continue;
        }
        const char *cp = r->path + dl, *e = cp;
        while (*e && *e != '/')
            e++;
        if (!*e) {
            pos[n] = i++;
            fold[n++] = 0;
            continue;
        }
        const uint32_t h = fnv(2166136261u, cp, (uint32_t)(e - cp + 1)) | 1u;
        int q = 0;
        while (q < ns && seen[q] != h)
            q++;
        if (q == ns) {                           /* (a folder here, met first) */
            if (ns < CLIB_ROWS_SEEN)
                seen[ns++] = h;
            pos[n] = i;
            fold[n++] = 1;
        }
        i++;
    }
    kc_close(&c);
    return n;
}
/* the browser's cursor: the list's two files kept open while it shows them (clib_rows_done; the list made again: closed
 * first), so a row's name is a seek and a read, not two opens (each walked CS_DIR's folders: a screen of rows held the
 * main loop ~0.3 s and the streams ran dry, 2026-12-10) */
static kcur_t kb_cur2[2];
#define kb_cur (kb_cur2[cl_k])
void clib_rows_done(void)
{
    kc_close(&kb_cur2[0]);
    kc_close(&kb_cur2[1]);
}
int clib_row_name(const char *dir, uint32_t i, int fold, char *o, uint32_t max)
{
    clib_rec_t *r = CLIB_R;
    clib_key_t kk;
    const uint32_t dl = len_of(dir);
    kb_cur.blk = 0xFFFFFFFFu;                    /* (its block read again: cs_work is others' between calls) */
    if (!max || i >= clib_n || kc_key(&kb_cur, i, &kk) || kc_rec(&kb_cur, &kk, r) || len_of(r->path) <= dl) {
        kc_close(&kb_cur);                       /* (a read gone wrong: opened afresh next time) */
        return 1;
    }
    const char *c = r->path + dl;
    uint32_t k = 0;
    while (c[k] && (fold ? c[k] != '/' : 1) && k + 1u < max) {
        o[k] = c[k];
        k++;
    }
    o[k] = 0;
    return 0;
}

static char clib_tp[sizeof CS_DIR + 6 + CLIB_TAB_NAME];

/* the current table's paths in RAM as hashes (0: empty), so a take looks for its file without opening the table once a
 * slot (each open walks CS_DIR's folders: a take read ~110 sectors one at a time, 0.2-0.5 s with samples playing,
 * 2026-12-07). Read whole once (th_load) after the table is copied in; kept with each write */
static uint32_t th_of(const char *path) { return path[0] ? fnv(2166136261u, path, len_of(path)) | 1u : 0u; }
static int tab(const char *t, int j, clib_rec_t *r, int wr)
{
    const int bad = file_at(t, (uint32_t)j * CLIB_REC, r, CLIB_REC, wr);
    if (j >= 0 && j < CS_NTAB && !memcmp(t, CLIB_CUR, sizeof CLIB_CUR)) {
        const uint32_t h = bad ? 0u : th_of(r->path);   /* (a read or a write: the slot's path as the table has it) */
        if (h != clib_th[j])
            clib_at[j] = -1;
        clib_th[j] = h;
    }
    return bad;
}
static void th_load(void)                        /* the whole table's hashes, one open, read in order */
{
    FIL f;
    UINT k;
    clib_rec_t *r = CLIB_R + 1;                  /* (4 records a read, whole sectors: cs_work + 1280 .. 2304) */
    memset(clib_th, 0, sizeof clib_th);
    clib_th_ok = 1;
    if (f_open(&f, CLIB_CUR, FA_READ) != FR_OK)
        return;
    for (int j = 0; j < CS_NTAB; j += 4) {
        if (f_read(&f, r, 4u * CLIB_REC, &k) != FR_OK)
            break;
        for (int q = 0; q < 4 && j + q < CS_NTAB && (q + 1) * CLIB_REC <= k; q++)
            clib_th[j + q] = th_of(r[q].path);
        if (k < 4u * CLIB_REC)
            break;
    }
    f_close(&f);
}
static const char *tab_path(const char *name)    /* the app's table NAME: CS_DIR/TAB/NAME */
{
    uint32_t k = 0;
    memcpy(clib_tp, CS_DIR "/TAB/", sizeof CS_DIR + 4);
    while (name[k] && k < CLIB_TAB_NAME - 1u) {
        clib_tp[sizeof CS_DIR + 4 + k] = name[k];
        k++;
    }
    clib_tp[sizeof CS_DIR + 4 + k] = 0;
    return clib_tp;
}
static void in_dir(char *p)                      /* a path in the list made whole: CS_SAMPLES/ before it */
{
    const int d = (int)sizeof CLIB_DIR;          /* (the folder and its "/") */
    for (int i = (int)CLIB_PATH - 1 - d; i >= 0; i--)
        p[i + d] = p[i];
    memcpy(p, CLIB_DIR "/", (uint32_t)d);
}
static int same(const char *a, const char *b) { return !memcmp(a, b, len_of(a) + 1u); }
static void clib_used(uint32_t *m)               /* the numbers the app uses (app_card_used) */
{
    memset(m, 0, CS_NW * 4u);
    app_card_used(m);
}
/* number j's entry is the file at path (or its packed copy) */
static int slot_holds(int j, const char *path)
{
    char pk[64];
    const cs_ent_t *e = cse_slot[j];
    return e && path[0] && (same(path, e->path) || (pack_path(path, CSP_DD4, pk) == 0 && same(pk, e->path)));
}
/* the file r names (a whole path) as a number: its number, or CS_E_* / CSE_E_* / CLIB_E_FULL. A number holding it
 * already, else an empty one, else one the app doesn't use (every one it doesn't use emptied when the flash has no
 * room) */
/* a take in the background (clib_take with bg): its number and file, the table written once it is in (clib_tick) */
static int16_t clib_pend_k = -1, clib_pend_i = -1;   /* (its number, its place in the list) */
static clib_rec_t clib_pend;
static int clib_take_rec(clib_rec_t *r, int bg)
{
    clib_rec_t *t = r + 1;
    uint32_t used[CS_NW];
    int j, rc, k = -1;
    const uint32_t h = th_of(r->path);
    clib_used(used);
    if (!clib_th_ok)
        th_load();
    for (j = 0; j < CS_NTAB; j++) {
        if (h && clib_th[j] == h && cse_slot[j] && !tab(CLIB_CUR, j, t, 0) && same(r->path, t->path))
            return j;                            /* (read only on a match: the hash's word checked) */
        if (!BIT(used, j) && (k < 0 || (cse_slot[k] && !cse_slot[j])))
            k = j;
    }
    if (k < 0)
        return CLIB_E_FULL;
    /* every number the app doesn't use emptied first: picks one after another kept each start until the project was
     * loaded again, and the flash filled, so slice and kit starts found no room (dry hits, 2026-12-07). Its table entry
     * stays: taken again, it is loaded again */
    for (j = 0; j < CS_NSLOT; j++)
        if (!BIT(used, j) && j != k && cse_slot[j] && !cse_loading(j))
            cse_clear(j);
    rc = bg ? cse_load_bg(k, r->path) : cse_load(k, r->path, 0);
    if (rc)
        return rc;
    if (bg) {
        clib_pend_k = (int16_t)k;
        memcpy(&clib_pend, r, sizeof clib_pend);
        return k;
    }
    tab(CLIB_CUR, k, r, 1);
    return k;
}
/* (main loop) a take in the background ended: in, its table entry written */
void clib_tick(void)
{
    if (clib_pend_k < 0 || cse_loading(clib_pend_k))
        return;
    const int k = clib_pend_k;
    clib_pend_k = -1;
    if (slot_holds(k, clib_pend.path)) {
        tab(CLIB_CUR, k, &clib_pend, 1);
        if (k < CS_NTAB && clib_pend_i >= 0)
            clib_at[k] = clib_pend_i;
    }
    clib_pend_i = -1;
}
int clib_take(uint32_t i)
{
    clib_rec_t *r = CLIB_R;
    if (clib_get(i, r) || len_of(r->path) + sizeof CLIB_DIR + 1u > CLIB_PATH)
        return CS_E_IO;
    in_dir(r->path);
    const int j = clib_take_rec(r, 0);
    if (j >= 0 && j < CS_NTAB)
        clib_at[j] = (int16_t)i;                 /* (its place known: the knob's next turn starts there) */
    return j;
}
int clib_take_bg(uint32_t i)
{
    clib_rec_t *r = CLIB_R;
    if (clib_get(i, r) || len_of(r->path) + sizeof CLIB_DIR + 1u > CLIB_PATH)
        return CS_E_IO;
    in_dir(r->path);
    const int j = clib_take_rec(r, 1);
    if (j >= 0 && j < CS_NTAB) {
        if (clib_pend_k == j)
            clib_pend_i = (int16_t)i;            /* (set once its entry is written: clib_tick) */
        else
            clib_at[j] = (int16_t)i;             /* (held already) */
    }
    return j;
}
/* the sorted list's place of the file r names (a whole path), or -1 */
static int pos_of(clib_rec_t *r)
{
    clib_key_t k, m;
    uint32_t lo = 0, hi = clib_n;
    clib_key(&k, r->path + sizeof CLIB_DIR, 0);
    while (lo < hi) {                            /* (the first key not before it) */
        const uint32_t mid = (lo + hi) / 2u;
        if (key_at(mid, &m))
            return -1;
        if (key_lt(&m, &k))
            lo = mid + 1u;
        else
            hi = mid;
    }
    for (hi = lo; hi < clib_n && !key_at(hi, &m) && !memcmp(m.k, k.k, CLIB_KEY); hi++)   /* (the same key: by path) */
        if (!clib_get(hi, r + 1) && same(r[1].path, r->path + sizeof CLIB_DIR))
            return (int)hi;
    return (int)(lo < clib_n ? lo : clib_n - 1u);
}
static int16_t clib_pend_k, clib_pend_i;       /* (the take in the background: below) */
int clib_pos(int j)
{
    clib_rec_t *r = CLIB_R;
    if (j < 0 || j >= CS_NTAB || !clib_n)
        return -1;
    if (j == clib_pend_k && clib_pend_i >= 0 && (uint32_t)clib_pend_i < clib_n)
        return clib_pend_i;                      /* (its file still loading: the table names the one before; the knob
                                                  * turned again went on from that, 2026-12-07) */
    if (clib_at[j] >= 0 && (uint32_t)clib_at[j] < clib_n)
        return clib_at[j];
    tab(CLIB_CUR, j, r, 0);
    if (memcmp(r->path, CLIB_DIR "/", sizeof CLIB_DIR))
        return -1;
    const int at = pos_of(r);
    if (at >= 0)
        clib_at[j] = (int16_t)at;
    return at;
}

uint32_t clib_count(void) { return clib_n; }
int clib_name(uint32_t i, char *o)
{
    if (clib_get(i, CLIB_R))
        return 1;
    name_of(CLIB_R->path, o);
    return 0;
}
int clib_tab_get(int j, clib_rec_t *r) { return j < 0 || j >= CS_NTAB || tab(CLIB_CUR, j, r, 0) || !r->path[0]; }

/* a file missing (r: its path, size and date): one of the same size and date in the list (renamed or moved), its
 * path into r. 0 found */
static int moved_to(clib_rec_t *r)
{
    clib_rec_t *t = r + 1;
    for (uint32_t i = 0; i < clib_n; i++)
        if (!file_at(CLIB_LIST, sizeof(clib_hdr_t) + i * CLIB_REC, t, CLIB_REC, 0) && t->size == r->size &&
            t->date == r->date && len_of(t->path) + sizeof CLIB_DIR + 1u <= CLIB_PATH) {
            memcpy(r->path, t->path, CLIB_PATH);
            in_dir(r->path);
            return 0;
        }
    return 1;
}
/* a file gone for good (r: its path, size, date): its packed copy and that one's copies at lower rates deleted */
static void unpack(const clib_rec_t *r)
{
    char pk[64], m[64];
    pack_name(r->path, r->size, r->date, CSP_DD4, pk);
#if CS_LOWER_RATES
    for (int c = CSP_HALF; c <= CSP_QUARTER; c++)
        if (pack_path(pk, c, m) == 0)
            f_unlink(m);
#else
    (void)m;
#endif
    f_unlink(pk);
}
void clib_open(const char *name)
{
    clib_rec_t *r = CLIB_R;
    FILINFO fi;
    uint32_t used[CS_NW];
    if (plat_sd_state() != 1)
        return;
    if (name && f_stat(tab_path(name), &fi) == FR_OK)
        clib_copy(tab_path(name), CLIB_CUR);
    clib_used(used);
    for (int j = 0; j < CS_NSLOT; j++)           /* (those it doesn't use first: their room; the app's own too) */
        if (!BIT(used, j)) {
            cse_clear(j);
            if (j >= CS_NTAB)
                continue;
            tab(CLIB_CUR, j, r, 0);
            if (r->path[0]) {
                memset(r, 0, CLIB_REC);
                tab(CLIB_CUR, j, r, 1);
            }
        }
    for (int j = 0; j < CS_NTAB; j++) {
        if (!BIT(used, j) || tab(CLIB_CUR, j, r, 0) || !r->path[0] || slot_holds(j, r->path))
            continue;
        if (f_stat(r->path, &fi) != FR_OK) {
            if (moved_to(r)) {
                unpack(r);                       /* (gone: silent, cse_check's) */
                continue;
            }
            tab(CLIB_CUR, j, r, 1);              /* (renamed: its new path kept, in the named table too) */
            if (name)
                tab(tab_path(name), j, r, 1);
        }
        if (cse_load(j, r->path, 0))
            cse_clear(j);                        /* (not another file's sound) */
    }
}
void clib_save(const char *name)
{
    if (plat_sd_state() == 1)
        clib_copy(CLIB_CUR, tab_path(name));
}
int clib_exists(const char *name)
{
    FILINFO fi;
    return f_stat(tab_path(name), &fi) == FR_OK;
}
int clib_boot(void)
{
    clib_rec_t *r = CLIB_R;
    FILINFO fi;
    char pk[64];
    if (plat_sd_state() != 1 || f_stat(CLIB_CUR, &fi) == FR_OK)
        return 0;
    cs_mkdirs();
    f_mkdir(CS_DIR "/TAB");
    for (int j = 0; j < CS_NTAB; j++) {
        const cs_ent_t *e = cse_slot[j];
        memset(r, 0, CLIB_REC);
        if (e) {                                 /* (its packed copy's: the file it was made from, from the list) */
            memcpy(r->path, e->path, len_of(e->path) + 1u);
            r->size = e->fsize;
            r->date = e->fdate;
            for (uint32_t i = 0; !memcmp(e->path, CS_DIR "/PACK/", sizeof CS_DIR + 5) && i < clib_n; i++)
                if (!file_at(CLIB_LIST, sizeof(clib_hdr_t) + i * CLIB_REC, r + 1, CLIB_REC, 0) &&
                    len_of(r[1].path) + sizeof CLIB_DIR + 1u <= CLIB_PATH) {
                    in_dir(r[1].path);
                    if (pack_name(r[1].path, r[1].size, r[1].date, CSP_DD4, pk), same(pk, e->path)) {
                        memcpy(r, r + 1, CLIB_REC);
                        break;
                    }
                }
        }
        tab(CLIB_CUR, j, r, 1);
    }
    return 1;
}

void clib_keep(int g, int q, int j)
{
    clib_rec_t *r = CLIB_R;
    if (plat_sd_state() != 1 || q < 0 || q >= CS_KEEP_G)
        return;
    memset(r, 0, CLIB_REC);
    if (j >= 0 && j < CS_NTAB)
        tab(CLIB_CUR, j, r, 0);
    cs_mkdirs();
    file_at(CLIB_KEEP, (uint32_t)(g * CS_KEEP_G + q) * CLIB_REC, r, CLIB_REC, 1);
}
int clib_bring(int g, int q)
{
    clib_rec_t *r = CLIB_R;
    if (plat_sd_state() != 1 || q < 0 || q >= CS_KEEP_G)
        return CLIB_E_NONE;
    if (file_at(CLIB_KEEP, (uint32_t)(g * CS_KEEP_G + q) * CLIB_REC, r, CLIB_REC, 0) || !r->path[0])
        return CLIB_E_NONE;
    return clib_take_rec(r, 0);
}

/* ---- the instruments' list (the .sfz files under CS_SAMPLES), as the samples' (cl_k 1) ---- */
#define CLS(call) do { const uint8_t was_ = cl_k; cl_k = 1; call; cl_k = was_; } while (0)
int cls_scan(void) { int r; CLS(r = clib_scan()); return r; }
uint32_t cls_count(void) { return cl_n[1]; }
int cls_get(uint32_t i, clib_rec_t *r) { int x; CLS(x = clib_get(i, r)); return x; }
int cls_rows(const char *dir, uint32_t *pos, uint8_t *fold, int max) { int x; CLS(x = clib_rows(dir, pos, fold, max)); return x; }
int cls_row_name(const char *dir, uint32_t i, int fold, char *o, uint32_t max)
{
    int x;
    CLS(x = clib_row_name(dir, i, fold, o, max));
    return x;
}
/* the list's place of the file at path (under CS_SAMPLES, "a/b.sfz"), or -1 */
#if FM1B_MAPPS
int clib_find(const char *path)                  /* (the samples' list, "SMP001.WAV") */
{
    clib_rec_t r[2];
    const uint32_t n = len_of(path);
    int x;
    if (n + sizeof CLIB_DIR >= CLIB_PATH || !clib_n)
        return -1;
    memcpy(r[0].path, CLIB_DIR "/", sizeof CLIB_DIR);
    memcpy(r[0].path + sizeof CLIB_DIR, path, n + 1u);
    x = pos_of(r);
    return x < 0 || clib_get((uint32_t)x, &r[1]) || !same(r[1].path, path) ? -1 : x;
}
#endif
int cls_find(const char *path)
{
    clib_rec_t r[2];
    int x;
    const uint32_t n = len_of(path);
    if (n + sizeof CLIB_DIR >= CLIB_PATH)
        return -1;
    memcpy(r[0].path, CLIB_DIR "/", sizeof CLIB_DIR);
    memcpy(r[0].path + sizeof CLIB_DIR, path, n + 1u);
    CLS(x = pos_of(r));
    if (x < 0)
        return -1;
    CLS(x = clib_get((uint32_t)x, &r[1]) || !same(r[1].path, path) ? -1 : x);
    return x;
}
#undef CLS

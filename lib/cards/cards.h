/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* Card samples (fm1.toml card_samples = true: FM1B_CARDS; docs/CARD-SAMPLES.md): every WAV in a folder on the SD card,
 * by name, any number of them; a table of which file each number (0 .. CS_NSLOT - 1) holds; each number's start kept
 * in flash windows the app gives, so a note starts at once while the rest streams from the card; long files packed
 * (DD4) in the background; with CS_LOWER_RATES, copies at half and a quarter of the rate for notes pitched far up.
 *
 * Base knows files and numbers, nothing of the app's tracks or sounds. The app:
 *   - calls cse_init at boot (its flash windows, a work buffer of CS_WORK_MIN bytes, its streams), then cse_scan;
 *     with the card started cse_check, clib_scan, clib_boot; every main loop pass cse_tick, and cs_pump for its
 *     streams (card.h);
 *   - plays a number's sound from cse_ent (its start in flash) and a stream (cstream.h);
 *   - provides app_card_slot, app_card_used, app_card_cuts and app_card_soon below.
 * Main loop only, but for cstream.h's audio side and cse_mips_of. The calls are static: the app's unity build has
 * them (cards.c), so the compiler inlines what it can. */
#pragma once
#include <stdint.h>
#include "card.h"

#ifndef CS_NSLOT
#define CS_NSLOT 32                      /* numbers a table (fm1.toml card_slots), up to 255 */
#endif
#ifndef CS_DIR
#define CS_DIR "/FM1/APP"                /* the firmware's own files on the card: /FM1/NAME (the build: its id_prefix) */
#endif
#ifndef CS_SAMPLES
#define CS_SAMPLES "/samples"            /* the user's files (fm1.toml card_samples_dir) */
#endif
#ifndef CS_LOWER_RATES
#define CS_LOWER_RATES 0                 /* copies at half and a quarter of the rate (fm1.toml card_lower_rates) */
#endif
#ifndef CS_KEEP_G
#define CS_KEEP_G 12                     /* numbers a kept group holds (clib_keep: a preset's or kit's samples) */
#endif
#ifndef CSE_MAXSEC
#define CSE_MAXSEC 64                    /* the flash windows' 4 KB sectors, at most */
#endif
#define CS_WORK_MIN 3840u                /* the work buffer's bytes, at least */
#define CS_RATE_MIN 4000u                /* a file's rate, Hz, at least */
#define CS_NAME 12                       /* a name for the screen, with its 0 (cs_ent_t name) */
#define CLIB_REC 256u
#define CLIB_PATH (CLIB_REC - 16u)       /* a path, with its 0 (the list's: under CS_SAMPLES; a table's: whole) */
#define CLIB_TAB_NAME 16                 /* a table's name, with its 0 */
#ifndef CS_NFIX
#define CS_NFIX 0                        /* the last CS_NFIX numbers: the app's own (fm1.toml card_fixed), not the tables' */
#endif
#define CS_NTAB (CS_NSLOT - CS_NFIX)     /* the numbers the tables hold */
#ifndef CS_NLEAN
#define CS_NLEAN 0                       /* the last CS_NLEAN numbers (of the app's own) lean (fm1.toml card_lean): only
                                          * their start in flash, never kept whole, no copies at lower rates (an SFZ
                                          * region: played near its root, one of many) */
#endif
static inline int cs_lean(int j) { return j >= CS_NSLOT - CS_NLEAN; }
typedef char cs_nslot_ok[CS_NSLOT > 0 && CS_NSLOT <= 255 && CS_NFIX >= 0 && CS_NTAB > 0 && CS_NLEAN >= 0 &&
                         CS_NLEAN <= CS_NFIX ? 1 : -1];

enum { CSE_E_FULL = -8,                  /* no room in the flash windows for the start */
       CSE_E_RATE = -9,                  /* its rate outside 4000 .. 65535 Hz */
       CSE_E_FLASH = -10,                /* a flash erase or write failed */
       CSE_E_PATH = -11,                 /* the path too long */
       CLIB_E_FULL = -12,                /* every number in use */
       CLIB_E_NONE = -13 };              /* (clib_bring) nothing kept there */

typedef struct { uint32_t off, nsec; } cs_win_t;   /* a flash window: plat_data offset, 4 KB sectors */
typedef struct {
    char path[CLIB_PATH];
    uint32_t hash, size, date, rsv;
} clib_rec_t;

/* ---- the start store (cstore.c) ---- */
static void cse_init(const cs_win_t *w, int nw, uint8_t *work, cs_stream_t *st, int nst);   /* (w kept: static) */
static void cse_scan(void);                     /* the windows read (boot: every number silent until cse_check) */
static void cse_check(void);                    /* (the card started) each number's file: the same plays, changed is made
                                          * again, gone is silent */
static void cse_gone(void);                     /* the card gone: every number silent */
static int cse_load(int j, const char *path, int codec);   /* the file at path into number j (codec: 0, or CSP_DD4 packed
                                                     * first): 0 or CS_E_* / CSE_E_* */
#ifndef CS_BG
#define CS_BG 0                                  /* 1 (fm1.toml card_bg): loads and slice starts written while
                                                  * samples play, a step a pass */
#endif
static int cse_load_bg_from(int j, const char *path, uint32_t f0, int whole);   /* (a lean number) its start in flash
                                                  * from the file's frame f0 (whole units: cs_ent_h0), not its first; or
                                                  * the whole sample when it takes `whole` sectors at most */
static int cse_load_bg(int j, const char *path);   /* ... begun, made in the background (cse_tick, a step a pass):
                                                 * 0 begun, or CS_E_* / CSE_E_*. Another begun drops the one going */
static int cse_loading(int j);                  /* slot j's load still going (j -1: any) */
static int cse_load_rc(void);                   /* the last load's answer, once it ended (0 done) */
static void cse_clear(int j);                   /* number j emptied: its start, slice starts and copies freed */
static int cse_make_room(const uint32_t *used);  /* (a lean start found no room) the copies and slice starts numbers
                                                  * not in used have dropped, then the others' copies: 1 something went */
static void cse_tick(void);                     /* every main loop pass: slice starts, packing, copies */
static int cse_free_sectors(void);
static int cse_sectors(void);                   /* the flash windows' sectors in all */
static int cse_samples_need(const uint32_t *m); /* the sectors numbers m (not lean) want: starts, slice starts */
static int cse_ready(int j);                    /* number j ready to play (kept whole, or its packed copy in use) */
static int cse_slices_due(void);                /* slice starts not in the flash yet are to be written: notes on them start late */
static int cse_preparing(int j);                /* number j's packed copy or copies still to come: 1 + percent done, or 0 */
static const char *cse_path(int j);
static const cs_ent_t *cse_ent(int j);          /* number j's entry (its start in flash), or 0 */
static const cs_chunks_t *cse_chunks(int j);    /* its slice starts, or 0 */
static int cse_plays(int j);                    /* its file on the card, or its sample kept whole */
static int cs_streaming(void);                  /* the app's streams playing */
static int cse_cuts_rc(void);                   /* the last slice starts' write: 0 or CSE_E_* (for measuring) */

/* ---- the list and the tables (clib.c) ---- */
#if FM1B_MAPPS
static int clib_find(const char *path);        /* a file's place in the list ("a/b.wav" under CS_SAMPLES), or -1 */
#endif
static int clib_scan(void);                     /* the list made again if the folder changed: its files, or -1 */
static uint32_t clib_count(void);
static int clib_get(uint32_t i, clib_rec_t *r); /* the file at sorted position i: 0, or 1 */
static int clib_name(uint32_t i, char *o);      /* its name for the screen (CS_NAME bytes): 0, or 1 */
/* a folder of the list for a file browser: dir "" (the samples folder) or "a/b/" (as the list's paths, case as they
 * are). Its rows in the list's order, up to max: each a file (fold 0) or a folder (1) at list position pos (a folder:
 * its first file's). The count. Reads the card: once when a folder is opened, not every frame */
#define CLIB_ROWS_SEEN 64                        /* (a folder's subfolders told apart past CLIB_KEY bytes, at most) */
static int clib_rows(const char *dir, uint32_t *pos, uint8_t *fold, int max);
/* row (i, fold) of dir: its name (a folder's without its "/"), cut to max bytes with its 0: 0, or 1 */
static int clib_row_name(const char *dir, uint32_t i, int fold, char *o, uint32_t max);
static void clib_rows_done(void);
/* the instruments' list: every .sfz under CS_SAMPLES, sorted by path, made and read as the samples' list is (any
 * number of files, none in RAM): its files CS_DIR/SFZ_LIST and SFZ_ORDER */
static int cls_scan(void);                       /* made again if the folder changed: its files, or -1 */
static uint32_t cls_count(void);
static int cls_get(uint32_t i, clib_rec_t *r);   /* the file at place i (r->path under CS_SAMPLES): 0, or 1 */
static int cls_rows(const char *dir, uint32_t *pos, uint8_t *fold, int max);   /* a folder's rows, as clib_rows */
static int cls_row_name(const char *dir, uint32_t i, int fold, char *o, uint32_t max);
static int cls_find(const char *path);           /* the place of the file at path (under CS_SAMPLES), or -1 */                 /* the browser shut: the list's files clib_row_name kept open closed */
static int clib_take_bg(uint32_t i);            /* ... the same, loaded in the background (cse_load_bg): its number
                                                 * at once, silent until in; its table entry then (clib_tick) */
static void clib_tick(void);                    /* (main loop) a background take's table entry once it is in */
static int clib_take(uint32_t i);               /* the file at position i as a number (one holding it, else a free one, else
                                          * one the app doesn't use): the number, or CS_E_* / CSE_E_* / CLIB_E_FULL */
static int clib_pos(int j);                     /* number j's file's position in the list (the nearest), or -1 */
static int clib_tab_get(int j, clib_rec_t *r);  /* number j's file: 0, or 1 (none) */
static void clib_open(const char *name);        /* the app's table NAME becomes the numbers' (0: they stay): numbers the app
                                          * doesn't use emptied, the others made to hold their files (renamed or moved
                                          * files followed by size and date; gone for good: silent, packed copies
                                          * deleted) */
static void clib_save(const char *name);        /* the numbers' table kept as NAME */
static int clib_exists(const char *name);
static int clib_boot(void);                     /* (the card started) no tables yet: the numbers' table made from the store's
                                          * entries; 1 then (the app copies it to its own tables), else 0 */
static void clib_keep(int g, int q, int j);     /* group g's place q (0 .. CS_KEEP_G - 1) holds number j's file (j < 0: none) */
static int clib_bring(int g, int q);            /* ... found again as a number (clib_take's answers), or CLIB_E_NONE */

/* ---- the app's (main loop) ---- */
static void app_card_slot(int j);               /* number j's entry, slice starts or presence changed: its sound again */
static void app_card_used(uint32_t *m);         /* the numbers in use set in m (CS_NSLOT bits, words of 32, cleared) */
static int app_card_cuts(int j, uint32_t *f, int max);   /* the frames where notes start in number j's sample now (slices,
                                                   * kit hits), up to max: their count */
static void app_card_scanning(uint32_t files, int sorting);   /* (clib_scan, as it goes) the samples folder being read
                                                 * (files found so far) or its list sorted: a long wait with many files, a
                                                 * screen of progress (the app's) */
static int app_card_soon(void);                 /* a card sample may start any moment (the sequencer running): the store
                                                 * then works as while one sounds, a step at a time, never blocking */

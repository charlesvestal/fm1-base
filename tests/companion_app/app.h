/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Henri David */
/* The companion test app (tests/companion_test.py): an app with the companion services (fm1.toml companion = true,
 * device/companion.c), its own SysEx beside them (APP_SYSEX: frames F0 7D 43 50 cmd .. F7, "CP": 1 counted, 2 plays,
 * 3 stops; never answered), its own tags, a backup (only its format is the test's), a store object as a file
 * (APP_FILE_OBJS: data.bin, OBJ_DATA) and three files of its own after it (APP_FILES): notes.txt (written while playing
 * too) and sample.raw kept by plat_file_* in the data area, info read only (made by the app); six parameters (APP_PARAMS) in
 * three groups: TEMPO, SWING, WAVE (4 labels), CUTOFF, LOAD (read only), MODE (40 labels); SysEx cmd 4 v sets TEMPO
 * as the panel would (v + 40). No sound, a black screen. */
#pragma once
#include <stdint.h>
#include "plat.h"

#define APP_NAME "CPTEST"
#define APP_VERSION "1.2"
#define APP_SPLASH_RGB RGB(80, 200, 120)
#define APP_BLOCK 256u
#define APP_COMPANION_EXTRAS "editor=cptest/1;site=https://example.invalid/cptest"

enum { OBJ_PANEL, OBJ_DATA, OBJ_NOBJ };
#define APP_STORE_MAP {0xDC000u, 0xDE000u}

#define APP_BACKUP_OBJS {OBJ_DATA}                    /* a backup (fm1.toml backup = true): only what the capability query tells */
#define APP_BACKUP_MAGIC 0x42545043u                  /* "CPTB" */
#define APP_BACKUP_VERSION 2u
#define APP_BACKUP_WHAT "replaces the test data"
int app_backup_playing(void);
void app_backup_flush(void);
void app_backup_hold(int on);
void app_backup_restored(void);

void app_init(void);
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12);
void app_panic(void);
void app_ui_init(void);
void app_frame(void);
void app_input_only(void);
void app_say(const char *a, const char *b);

#define APP_SYSEX
int app_sysex(const uint8_t *p, uint32_t n);

#define APP_FILE_OBJS {{OBJ_DATA, PLAT_FK_BANK, PLAT_FF_READ | PLAT_FF_WRITE | PLAT_FF_DELETE, "data.bin"}}
#define APP_FILE_OBJ_MAX 2048u                         /* (a write of data.bin: 2 KB at most) */
void app_file_changed(uint32_t obj);

#define APP_FILES
#ifdef CPTEST_READ_BUSY                               /* (tests/companion_busy_app: info's 1 while playing is busy) */
#define APP_FILE_READ_BUSY
#endif
int app_file(uint32_t i, plat_file_info_t *f);
int app_file_read(uint32_t i, uint32_t off, uint8_t *dst, uint32_t n);
int app_file_begin(uint32_t i, uint32_t size);
int app_file_write(uint32_t i, uint32_t off, const uint8_t *src, uint32_t n);
int app_file_commit(uint32_t i, uint32_t size, uint32_t crc);
int app_file_delete(uint32_t i);
int app_file_busy(void);

#define APP_PARAMS
#ifdef CPTEST_HOOKS                                   /* (tests/companion_hooks_app: this app with the optional hooks) */
#define APP_PARAM_MAX 48
#define APP_PARAM_EPOCH 3                             /* WAVE picks an engine: CUTOFF and X06 .. X39 are its */
uint32_t app_param_epoch(void);
#ifndef CPTEST_NO_COUNT                               /* (tests/companion_nocount_app: the epoch alone) */
#define APP_PARAM_COUNT                               /* (the count and an id's index without app_param) */
uint32_t app_param_count(void);
#define APP_PARAM_FIND
int app_param_find(uint32_t id);
#endif
#else
#define APP_PARAM_MAX 8
#endif
int app_param(uint32_t i, plat_param_t *p);
const char *app_param_group(uint32_t g);
int32_t app_param_get(uint32_t i);
int32_t app_param_set(uint32_t i, int32_t v);

/* the host simulator's checks: own (the app's SysEx frames it took), commits (files made current), changed (store
 * objects the computer wrote or emptied: app_file_changed), param_calls (app_param's calls since SysEx cmd 7) */
#define APP_HOST_EXPECT
int app_expect(const char *what, int *got);

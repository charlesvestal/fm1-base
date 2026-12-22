/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* A firmware opens an m-app and gets an answer (fm1.toml mapps = true: FM1B_MAPPS; needs sd; docs/MAPPS.md). An m-app
 * is a RAM app on the m-card (github.com/jvitkauskas/m-apps, /MBOOT/APPS/NAME/BOOT.APP). The firmware writes what it
 * asks for on the card and restarts; the start loads the app into RAM in the firmware's place; the app writes its
 * answer and restarts, and the firmware reads it. Nothing in the flash changes. Main loop only, the card started. */
#pragma once
#include <stdint.h>
#define MAPP_CALL_FILE "CALL.TXT"        /* both in the app's own folder */
#define MAPP_REPLY_FILE "REPLY.TXT"
#define MAPP_APP 9                       /* the longest app and its end */
#define MAPP_PATH 34                     /* a file of its folder */
#define MAPP_BACK 80                     /* the longest back= and its end */
#define MAPP_FILE 128                    /* the longest file= and its end */
typedef struct {
    char back[MAPP_BACK];                /* the caller's own, as it was given to mapp_call */
    char result[12];                     /* "saved", "nothing", "failed" */
    char file[MAPP_FILE];                /* what was made, from the card's root ("" for none) */
} mapp_reply_t;
enum { MAPP_NONE, MAPP_ANSWER, MAPP_SILENT };
/* the app NAME (its folder, up to 8 capitals and digits) is on the card */
int mapp_there(const char *app);
/* what the app is told, all of it optional but back ("" or 0: left out; docs/MAPPS.md) */
typedef struct {
    const char *from;                    /* the firmware's name */
    const char *tag, *page, *what;       /* the place that asks, for the app to show: "T3", "EDIT", "slice" */
    const char *look;                    /* the firmware's colours, for an app that takes them on */
    const char *back;                    /* kept by the app and given back: a URL such as "loom8://sample?track=7" */
} mapp_call_t;
/* opens it. Restarts the FM-1, so what isn't saved is lost; returns only if it can't: < 0 */
int mapp_call(const char *app, const mapp_call_t *c);
/* app's answer, once: MAPP_ANSWER (r filled), MAPP_SILENT (the app didn't answer: r->back alone), MAPP_NONE */
int mapp_reply(const char *app, mapp_reply_t *r);
/* the platform's: restarts into the app (device/main_fm1.c; the simulator: the restart, and an app of its own) */
void plat_mapp_start(const char *app);

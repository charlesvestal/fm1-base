/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* An m-app opened and its answer (mapp.h). The notes are text, a line for each "name=value". */
#include "mapp.h"
#include "fatfs/ff.h"

#define MAPP_NOTE 384u                   /* a note's most bytes */

static char *mapp_put(char *p, const char *end, const char *s)
{
    while (*s && p < end) {
        const char c = *s++;
        *p++ = c < ' ' ? ' ' : c;
    }
    return p;
}
static char *mapp_line(char *p, const char *end, const char *name, const char *v)
{
    p = mapp_put(mapp_put(p, end - 2, name), end - 2, "=");
    p = mapp_put(p, end - 1, v);
    *p++ = '\n';
    return p;
}
/* the value of name in the note, into o (n bytes with its end): 1 there and whole */
static int mapp_get(const char *note, uint32_t len, const char *name, char *o, uint32_t n)
{
    uint32_t i = 0;
    o[0] = 0;
    while (i < len) {
        uint32_t k = 0, q = 0;
        while (name[k] && i + k < len && note[i + k] == name[k])
            k++;
        const int it = !name[k] && i + k < len && note[i + k] == '=';
        if (it)
            for (i += k + 1u; i < len && note[i] != '\n' && note[i] != '\r'; i++) {
                if (q + 1u >= n) {
                    o[0] = 0;
                    return 0;
                }
                o[q++] = note[i];
            }
        if (it) {
            o[q] = 0;
            return 1;
        }
        while (i < len && note[i++] != '\n')
            ;
    }
    return 0;
}
static int mapp_read(const char *path, char *note, uint32_t *len)
{
    FIL f;
    UINT n = 0;
    int rc;
    if (f_open(&f, path, FA_READ) != FR_OK)
        return -1;
    rc = f_read(&f, note, MAPP_NOTE, &n);
    f_close(&f);
    *len = n;
    return rc == FR_OK ? 0 : -1;
}
/* "/MBOOT/APPS/NAME/FILE": 0, or -1 (not a name) */
static int mapp_path(const char *app, const char *file, char o[MAPP_PATH])
{
    const char *const end = o + MAPP_PATH - 1;
    uint32_t n = 0;
    char *p;
    for (; app[n]; n++)
        if (n == 8u || !((app[n] >= 'A' && app[n] <= 'Z') || (app[n] >= '0' && app[n] <= '9')))
            return -1;
    if (!n)
        return -1;
    p = mapp_put(o, end, "/MBOOT/APPS/");
    p = mapp_put(mapp_put(mapp_put(p, end, app), end, "/"), end, file);
    *p = 0;
    return 0;
}
int mapp_there(const char *app)
{
    char path[MAPP_PATH];
    FIL f;
    if (mapp_path(app, "BOOT.APP", path) || f_open(&f, path, FA_READ) != FR_OK)
        return 0;
    f_close(&f);
    return 1;
}
int mapp_call(const char *app, const mapp_call_t *c)
{
    char note[MAPP_NOTE], path[MAPP_PATH], *p = note;
    const char *const end = note + sizeof note;
    FIL f;
    UINT n = 0;
    int bad;
    if (!mapp_there(app))
        return -1;
    const char *const line[6][2] = {{"back", c->back}, {"from", c->from}, {"tag", c->tag}, {"page", c->page},
                                    {"for", c->what}, {"look", c->look}};
    for (uint32_t i = 0; i < 6u; i++)
        if (line[i][1] && line[i][1][0])
            p = mapp_line(p, end, line[i][0], line[i][1]);
    mapp_path(app, MAPP_REPLY_FILE, path);
    f_unlink(path);
    mapp_path(app, MAPP_CALL_FILE, path);
    if (f_open(&f, path, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK)
        return -2;
    bad = f_write(&f, note, (UINT)(p - note), &n) != FR_OK || n != (UINT)(p - note);
    bad |= f_close(&f) != FR_OK;
    if (bad) {
        f_unlink(path);
        return -2;
    }
    plat_mapp_start(app);
    return 0;
}
int mapp_reply(const char *app, mapp_reply_t *r)
{
    char note[MAPP_NOTE], path[MAPP_PATH];
    uint32_t len = 0;
    int got = MAPP_NONE;
    r->back[0] = r->result[0] = r->file[0] = 0;
    if (mapp_path(app, MAPP_REPLY_FILE, path))
        return got;
    if (!mapp_read(path, note, &len)) {
        mapp_get(note, len, "back", r->back, sizeof r->back);
        mapp_get(note, len, "result", r->result, sizeof r->result);
        mapp_get(note, len, "file", r->file, sizeof r->file);
        got = MAPP_ANSWER;
        f_unlink(path);
    }
    mapp_path(app, MAPP_CALL_FILE, path);
    if (!mapp_read(path, note, &len)) {   /* (the app takes it away with its answer) */
        if (got == MAPP_NONE) {
            mapp_get(note, len, "back", r->back, sizeof r->back);
            got = MAPP_SILENT;
        }
        f_unlink(path);
    }
    return got;
}

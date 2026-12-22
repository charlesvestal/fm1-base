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
static int mapp_path(const char *app, char o[32])   /* "/MBOOT/APPS/NAME/BOOT.APP": 0, or -1 (not a folder's name) */
{
    char *p = mapp_put(o, o + 31, "/MBOOT/APPS/");
    uint32_t n = 0;
    for (; app[n]; n++)
        if (n == 8u || !((app[n] >= 'A' && app[n] <= 'Z') || (app[n] >= '0' && app[n] <= '9')))
            return -1;
    if (!n)
        return -1;
    p = mapp_put(mapp_put(p, o + 31, app), o + 31, "/BOOT.APP");
    *p = 0;
    return 0;
}
int mapp_there(const char *app)
{
    char path[32];
    FIL f;
    if (mapp_path(app, path) || f_open(&f, path, FA_READ) != FR_OK)
        return 0;
    f_close(&f);
    return 1;
}
int mapp_call(const char *app, const char *from, const char *what, const char *back)
{
    char note[MAPP_NOTE], *p = note;
    const char *const end = note + sizeof note;
    FIL f;
    UINT n = 0;
    int bad;
    if (!mapp_there(app))
        return -1;
    p = mapp_line(p, end, "app", app);
    p = mapp_line(p, end, "back", back);
    p = mapp_line(p, end, "from", from);
    p = mapp_line(p, end, "for", what);
    f_unlink(MAPP_REPLY_FILE);
    if (f_open(&f, MAPP_CALL_FILE, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK)
        return -2;
    bad = f_write(&f, note, (UINT)(p - note), &n) != FR_OK || n != (UINT)(p - note);
    bad |= f_close(&f) != FR_OK;
    if (bad) {
        f_unlink(MAPP_CALL_FILE);
        return -2;
    }
    plat_mapp_start(app);
    return 0;
}
int mapp_reply(mapp_reply_t *r)
{
    char note[MAPP_NOTE];
    uint32_t len = 0;
    int got = MAPP_NONE;
    r->back[0] = r->result[0] = r->file[0] = 0;
    if (!mapp_read(MAPP_REPLY_FILE, note, &len)) {
        mapp_get(note, len, "back", r->back, sizeof r->back);
        mapp_get(note, len, "result", r->result, sizeof r->result);
        mapp_get(note, len, "file", r->file, sizeof r->file);
        got = MAPP_ANSWER;
        f_unlink(MAPP_REPLY_FILE);
    }
    if (!mapp_read(MAPP_CALL_FILE, note, &len)) {   /* (the app takes it away with its answer) */
        if (got == MAPP_NONE) {
            mapp_get(note, len, "back", r->back, sizeof r->back);
            got = MAPP_SILENT;
        }
        f_unlink(MAPP_CALL_FILE);
    }
    return got;
}

# Opening an m-app from a firmware

A firmware can open an [m-app](https://github.com/jvitkauskas/m-apps) from the m-card, such as the sampler, and get an
answer back. Set `mapps = true` in `fm1.toml` (it needs `sd = true`) and use `lib/mapp.h`.

```c
mapp_call("SAMPLER", "LOOM-8", "Track 7, slice", "loom8://sample?track=7&knob=1&engine=7");   /* restarts */

mapp_reply_t r;                          /* at the next start, once the card is read */
if (mapp_reply(&r) == MAPP_ANSWER && !strcmp(r.result, "saved"))
    load(r.file, r.back);
```

Save what the player made before you call `mapp_call`: the FM-1 restarts, and nothing in RAM is kept. Nothing in the
flash changes, so the firmware is there when the app ends, and a power-off at any time starts the firmware.

## What happens

1. `mapp_call` writes `/MBOOT/CALL.TXT` and restarts. It returns only when it can't: the app isn't on the card, or the
   card can't be written.
2. The start loads `/MBOOT/APPS/NAME/BOOT.APP` into RAM, checks its trailer and CRC, and runs it in the firmware's place.
   This happens once for each call. If the file is missing or damaged, the firmware starts as usual.
3. The app reads the call, does its work, writes `/MBOOT/REPLY.TXT`, deletes `CALL.TXT` and restarts the FM-1.
4. The firmware's `mapp_reply` reads the answer and deletes it. A `CALL.TXT` that is still there means that the app
   never answered: `MAPP_SILENT`, with `back` filled in.

## The two files

Both are text, one `name=value` a line, at most 384 bytes. Skip a name you don't know.

`/MBOOT/CALL.TXT`

| Name | What it is |
|---|---|
| `app` | The app's folder. An app ignores a call that names another |
| `back` | The caller's own, up to 79 characters. The app gives it back unchanged and never reads it |
| `from` | The firmware's name, for the app to show ("HOME back to LOOM-8") |
| `for` | What it's for, in a few words, for the app to show |

`/MBOOT/REPLY.TXT`

| Name | What it is |
|---|---|
| `back` | As it was in the call |
| `result` | `saved`, `nothing` (the player left without making anything) or `failed` |
| `file` | What was made, from the card's root: `/samples/SMP002.WAV`. Empty when nothing was |

An app writes the answer first and deletes the call last.

`back` is a URL, so that a firmware can say where the result goes. Check all of it when it comes back: LOOM-8 loads the
sample only if the track still has the engine that asked.

The m-app is opened from the m-card only, not from a USB drive.

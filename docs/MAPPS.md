# Opening an m-app from a firmware

A firmware can open an [m-app](https://github.com/jvitkauskas/m-apps) from the m-card, such as the sampler, and get an
answer back. Set `mapps = true` in `fm1.toml` (it needs `sd = true`) and use `lib/mapp.h`.

```c
mapp_call("SAMPLER", &(mapp_call_t){.from = "LOOM-8", .tag = "T7", .page = "EDIT", .what = "slice",
                                    .back = "loom8://sample?track=7&knob=1&engine=7"});   /* restarts */

mapp_reply_t r;                          /* at the next start, once the card is read */
if (mapp_reply("SAMPLER", &r) == MAPP_ANSWER && !strcmp(r.result, "saved"))
    load(r.file, r.back);
```

Save what the player made before you call `mapp_call`: the FM-1 restarts, and nothing in RAM is kept. Nothing in the
flash changes, so the firmware is there when the app ends, and a power-off at any time starts the firmware.

## What happens

1. `mapp_call` writes `CALL.TXT` in the app's folder, `/MBOOT/APPS/NAME`, and restarts. It returns only when it
   can't: the app isn't on the card, or the card can't be written.
2. The start loads the app's `BOOT.APP` into RAM, checks its trailer and CRC, and runs it in the firmware's place. It
   tells the app which folder it came from, as the m-apps menu does (`kit::app::folder()`), so an app needn't know its
   folder. This happens once for each call. If the file is missing or damaged, the firmware starts as usual.
3. The app reads the call, does its work, writes `REPLY.TXT` beside it, deletes `CALL.TXT` and restarts the FM-1.
4. The firmware's `mapp_reply` reads the answer and deletes it. A `CALL.TXT` that is still there means that the app
   never answered: `MAPP_SILENT`, with `back` filled in.

## The two files

Both are in the app's own folder, so that apps don't read each other's. Both are text, one `name=value` a line, at
most 384 bytes. Skip a name you don't know.

`/MBOOT/APPS/NAME/CALL.TXT`

| Name | What it is |
|---|---|
| `back` | The caller's own, up to 79 characters. The app gives it back unchanged and never reads it |
| `from` | The firmware's name |
| `tag` | The place that asks, in a few characters, for a badge: `T7` |
| `page` | The page it asks from: `EDIT` |
| `for` | What it's for, in a few words: `slice` |
| `look` | The firmware's colors, for an app that takes them on: nine RGB565 numbers in hex with a space between. They are the background, a panel, a mark on a panel, a line, faint, dim and normal text, recording, and the highlight. Left out when there are none |

`/MBOOT/APPS/NAME/REPLY.TXT`

| Name | What it is |
|---|---|
| `back` | As it was in the call |
| `result` | `saved`, `nothing` (the player left without making anything) or `failed` |
| `file` | What was made, from the card's root: `/samples/SMP002.WAV`. Empty when nothing was |

An app writes the answer first and deletes the call last.

`back` is a URL, so that a firmware can say where the result goes. Check all of it when it comes back: LOOM-8 loads the
sample only if the track still has the engine that asked.

The m-app is opened from the m-card only, not from a USB drive.

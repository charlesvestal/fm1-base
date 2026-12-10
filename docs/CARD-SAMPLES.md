# Card samples

Samples played from the SD card, for any firmware: `card_samples = true` in fm1.toml (needs `sd = true`), the code in
`lib/cards/`, the calls in `lib/cards/cards.h`. LOOM-8's card build is the first firmware on it.

## What it gives a firmware

- Every WAV in a folder on the card (`/samples` by default, its folders too), by name, sorted, any number of files.
  RAM holds none of the list.
- Numbers for files: a table of which file each number holds (`card_slots` numbers, 32 by default). The firmware
  stores a number where it would store a sample; base keeps which file it means. Renamed and moved files are found
  again by size and date.
- Numbers of the firmware's own (`card_fixed`): after the table's, for files the firmware names itself (its built-in
  sounds on the card, for example). No table holds them and picking a file never gives one out; the firmware loads
  them with `cse_load`, and base frees them like any number the firmware doesn't use.
- Lean numbers (`card_lean = N`: the last N of `card_fixed`): only their start in flash, never the whole sample and no
  copies at lower rates, so each costs one entry. For a multisample's regions, which play near their own root.
- Notes that start at once: each number's first 30 ms (or the whole sample, up to 48 KB) is kept in flash windows
  the firmware gives, and the rest streams from the card into rings.
- Long files packed in the background as DD4 (4-bit, about a quarter of 16-bit), so more voices stream at once.
- Slice starts: where the firmware says notes start inside a sample (slices, kit hits), those places are kept in
  flash too.
- With `card_lower_rates = true`, copies at half and a quarter of the rate, for notes pitched far up (they read a
  half or a quarter as much from the card).
- Flash cleared of samples nothing uses.

Base knows files and numbers, nothing of the firmware's tracks or sounds.

## The parts

| File | What |
|---|---|
| `cstream.h`, `cstream.c` | the audio side: a voice's frames from the start in flash or the ring (built at -O2) |
| `card.h`, `card.c` | WAV files (8, 16, 24, 32-bit, float; mono, stereo; any rate), the pump that fills the rings, packing, lower-rate copies |
| `dd4enc.c` | the DD4 encoder (built at -O2) |
| `cstore.c` | the start store: entries in the flash windows, slice starts, packing and copies in the background |
| `clib.c` | the folder's list, the tables, and kept groups (a preset's or a kit's samples) |
| `cards.h`, `cards.c` | the calls, and the unity build's entry (before `app.c`) |

## Using it

```c
#include "cards/cards.h"
static const cs_win_t win[] = {{0xC1000, 27}, {0xE5000, 23}};    /* flash windows: plat_data offset, 4 KB sectors */

/* boot */
cse_init(win, 2, work, streams, NSTREAMS);  /* work: CS_WORK_MIN bytes; streams: the app's cs_stream_t array */
cse_scan();                                 /* the windows read: every number silent until the card is read */
if (plat_sd_start() == 0) {
    cse_check();                            /* each number's file: the same plays, changed is made again */
    clib_scan();                            /* the folder's list, made again if the folder changed */
    if (clib_boot())                        /* no tables yet: made from what the flash holds */
        clib_save("SONG1");
    clib_open("SONG1");                     /* the song's table: numbers it doesn't use emptied, the others loaded */
} else
    cse_gone();

/* every main loop pass */
cs_pump(stream_ptrs, NSTREAMS, 16);         /* the rings filled, the most urgent first */
cse_tick();                                 /* slice starts, packing and copies, while nothing streams */

/* a sample knob: the list's position i shown by clib_name(i, name), taken when the knob rests */
int j = clib_take(i);                       /* its number, or CSE_E_FULL / CLIB_E_FULL / CS_E_* */
```

The firmware provides four calls (main loop):

- `app_card_slot(j)`: number j's entry, slice starts or presence changed. Read `cse_ent(j)` (its start in flash and
  where its frames lie on the card), `cse_chunks(j)` and `cse_plays(j)`, and update the sound under `plat_lock`.
- `app_card_used(m)`: set the numbers the firmware uses now in the bit mask m. Base empties the others when it needs
  room, and when a table is opened.
- `app_card_cuts(j, f, max)`: the frames where notes start in number j's sample now (slices, kit hits): base keeps
  those places in flash.
- `app_card_soon()`: 1 while a card sample may start any moment (a sequence running). Base then works as while one
  sounds: a step at a time, never a blocking load or copy between two hits.

A voice plays a number with `cs_start` and `cs_play` (cstream.h) from `cse_ent(j)`; the render reads the lower-rate
copies from `cse_mips_of[j]`.

Tables are files on the card, by name: `clib_save(name)` keeps the numbers as a table, `clib_open(name)` makes them
the numbers again. A firmware chooses what a table is: one per project, song, kit or patch, or one for everything.
`clib_keep(g, q, j)` and `clib_bring(g, q)` keep a number's file in a group (a preset's or a kit's samples) and find
it again as a number in whatever table is open.

## On the card

| Path | What |
|---|---|
| `/samples` (or `card_samples_dir`) | the user's files, read only; shared by every firmware that keeps the default |
| `/FM1/<id_prefix>/LIST`, `ORDER` | the list |
| `/FM1/<id_prefix>/TAB/` | the tables (`CUR`: the numbers now) |
| `/FM1/<id_prefix>/KEEP` | the kept groups |
| `/FM1/<id_prefix>/PACK/` | packed copies (`NAME_HASH.CSP`) |

## fm1.toml

```toml
sd = true
card_samples = true
card_samples_dir = "/samples"  # the default
card_slots = 32                # numbers a table, 1..255
card_fixed = 0                 # numbers after those, the firmware's own (card_slots + card_fixed up to 255)
card_lower_rates = false       # half and quarter-rate copies, for samples pitched far up
```

## Its size

LOOM-8's card build, with lower-rate copies: about 28 KB of flash for all of it. RAM: about 13 bytes a number, the
rings from the firmware's own memory.

## DD4

DD4 is the 4-bit DDPCM of libsac (Marcus Geelnard, zlib licence, gitlab.com/mbitsnbites/libsac): its quantization
table, with libsac's notice kept and marked as altered, as the zlib licence asks. The decoder and encoder are
fm1-base's own, written for LOOM-8, after libsac's format.

## Tests

`tests/run_tests.sh`: `cards-stream` and `cards-stream-ahead` (`tests/cards_stream_test.c`): every WAV format played
back exactly, loops, pitch, fragments, packing, and timing cases that must play clean, on a FAT volume in memory with
a model of the FM-1's time. LOOM-8's `tests/card/` runs the whole thing in the simulator on a FAT image.

## Later

- SFZ: an SFZ file as one number; base reads its zones (key range, velocity range, sample, root, tune, volume, offset,
  loop) and keeps a start for each zone's sample; the firmware's engine picks and plays zones. How many zones fit
  depends on how short a zone's start can be with the card read ahead of the note; to be measured on the FM-1.
- The pump and the screen: LOOM-8 keeps the screen's frame rate down while it streams (the card and the screen share
  SPI1). That could move into base.

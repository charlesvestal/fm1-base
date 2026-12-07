/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* Card samples' main loop side (cards.h), in the unity build before the app (fm1.toml card_samples: FM1B_CARDS). The
 * audio side (cstream.c) and the encoder (dd4enc.c) are units of their own at -O2 (tools/build.py). */
#include "cards.h"
#include "card.c"
#include "cstore.c"
#include "clib.c"

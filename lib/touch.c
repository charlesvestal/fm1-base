/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal (from CTL-1 and MONK-1) */
/* Velocity and pressure from the keys (touch.h): sense.c's readings with CTL-1's settings, tuned by playing, and
 * MONK-1's pressure. Part of the unity build (device/unity.c, host/plat_host.c) before app.c, for an app with
 * APP_TOUCH. */
#include "sense.c"

/* the scale, tuned by playing (CTL-1, 2026-10-15): the analog keys' driven reading for 127 and for 1, the curve's
 * exponent x 100 at curve 0; the top row's probe 0 / 43, its exponent 2.40 */
#define TOUCH_FIRM 530u
#define TOUCH_LIGHT 896u
#define TOUCH_CURVE 70.0f

static uint8_t touch_live;
static int8_t touch_c, touch_s;
static uint32_t touch_held;              /* state: the sensed keys held (from the events) */
static uint8_t touch_v[NKEYS];

/* Velo's settings, as MONK-1 and CTL-1 use them; the curve's exponent x 2 at +5, / 2 at -5 */
static void touch_config(void)
{
    sn_cfg.touch = 900;
    sn_cfg.press = 400;
    sn_cfg.release = 600;
    sn_cfg.wait = 2;
    sn_cfg.v_lo = 0;
    sn_cfg.v_hi = 72;
    sn_cfg.vmax = 127;
    sn_cfg.at_range = 32;
    sn_cfg.drive = 2;
    sn_cfg.d_curve = (uint16_t)(TOUCH_CURVE * fm_exp2f((float)touch_c * 0.2f) + 0.5f);
    sn_cfg.d_ceil = TOUCH_LIGHT;
    sn_cfg.d_floor = TOUCH_FIRM;
    sn_cfg.d_at_range = 64;
    sn_cfg.t_lo = 0;                     /* the top row's probe: */
    sn_cfg.t_hi = 43;                    /* firm presses pile up at 43..45 */
    sn_cfg.t_curve = 240;
    sn_cfg.learn = 0;
}

void touch_on(int on)
{
    on = on != 0;
    touch_config();
    if (on == touch_live)
        return;
    if (on) {
        sense_init(plat_analog_mask());  /* fresh key states: nothing was sampled while off */
        touch_config();
        sense_cal_reset();
    }
    touch_held = 0;
    plat_sense(on);
    touch_live = (uint8_t)on;
}
int touch_is_on(void) { return touch_live; }
void touch_curve(int curve)
{
    touch_c = (int8_t)clamp(curve, -5, 5);
    touch_config();
}
void touch_sens(int sens) { touch_s = (int8_t)clamp(sens, -5, 5); }
int touch_sensed(uint32_t key) { return key < NKEYS && sense_is_analog(key); }

int touch_take(touch_ev_t *e)
{
    sense_ev_t s;
    while (touch_live && sense_take(&s)) {
        if (s.key >= NKEYS || (s.type != EV_ON && s.type != EV_OFF))
            continue;
        e->type = s.type == EV_ON ? TOUCH_PRESS : TOUCH_RELEASE;
        e->key = s.key;
        e->vel = s.vel ? s.vel : 1u;
#if FM1B_MIRROR
        mirror_touch_tap(e->key, e->vel, e->type == TOUCH_PRESS);   /* (the events mirror: the viewer's keys) */
#endif
        return 1;
    }
    return 0;
}

/* pressure, every 5 ms (MONK-1's): counted from where the key rests, not from where it landed (a key goes on
 * settling after the note), so the zero follows the driven reading down for P_SETTLE ms, then creeps after it,
 * and comes back up at once when the key is eased. The lean is the pill's resistance below its rest on a log
 * scale: P_DEAD of an octave is noise, P_SPAN more is 127. Smoothed over ~30 ms. */
#define P_SETTLE 250u                    /* ms */
#define P_DEAD 0.04f                     /* octaves of resistance */
#define P_SPAN(s) (0.8f * (1.0f - 0.85f * (s)))   /* 0..1: 0.8 .. 0.12 octave */
static float p_base[NKEYS], p_s[NKEYS];
static uint32_t p_t0[NKEYS], p_t;
static uint8_t p_on[NKEYS], p_val[NKEYS];
void touch_update(void)
{
    uint32_t i, now = plat_ms();
    float sens = 0.5f + (float)touch_s * 0.09f;
    if (!touch_live || now - p_t < 5u)
        return;
    p_t = now;
    for (i = 0; i < NKEYS; i++) {
        float d, lean, x;
        if (!sense_is_analog(i) || sn_key[i].st != SN_DOWN || !sn_key[i].dn) {
            p_on[i] = 0;
            p_s[i] = 0.0f;
            p_val[i] = 0;
            continue;
        }
        d = (float)(sn_key[i].d > SN_DBASE + 1u ? sn_key[i].d - SN_DBASE : 1u);
        if (!p_on[i]) {
            p_on[i] = 1;
            p_base[i] = d;
            p_t0[i] = now;
        }
        if (d > p_base[i])
            p_base[i] = d;                                     /* eased off: that is the rest now */
        else
            p_base[i] += (d - p_base[i]) * (now - p_t0[i] < P_SETTLE ? 0.25f : 0.0008f);
        lean = fm_log2f(p_base[i] / d);
        x = fm_clampf((lean - P_DEAD) / P_SPAN(sens), 0.0f, 1.0f);
        p_s[i] += (x - p_s[i]) * 0.17f;
        p_val[i] = (uint8_t)(p_s[i] * 127.0f + 0.5f);
    }
}
uint8_t touch_pressure(uint32_t key) { return key < NKEYS ? p_val[key] : 0; }
int touch_down(uint32_t key) { return key < NKEYS && touch_live && sn_key[key].st == SN_DOWN && sn_key[key].dn; }

void touch_poll(void)
{
    touch_ev_t e;
    while (touch_take(&e)) {
        if (e.type == TOUCH_PRESS) {
            touch_held |= 1u << e.key;
            touch_v[e.key] = e.vel;
        } else {
            touch_held &= ~(1u << e.key);
        }
    }
    touch_update();
}
uint32_t touch_keys(void)
{
    uint32_t k = plat_keys(), mask = 0, i;
    if (!touch_live)
        return k;
    for (i = 0; i < NKEYS; i++)
        mask |= (uint32_t)sense_is_analog(i) << i;
    return (k & ~mask) | touch_held | plat_remote_keys();   /* (remote keys: as pressed, no reading) */
}
uint8_t touch_vel(uint32_t key)
{
    if (key >= NKEYS)
        return 0;
    if (!sense_is_analog(key) && touch_live) {
        uint8_t v = sense_probe_velocity(key);
        if (v)
            touch_v[key] = v;
    }
    return touch_v[key] ? touch_v[key] : 100u;
}
uint8_t touch_vel_contact(uint32_t key) { return touch_live ? sense_probe_velocity(key) : 0; }

/* ---- a held key's column lit while it is read (KEY READ: COMPENSATE). A lit LED in a column pulls its keys' readings
 * up (the column's low level rises with the LEDs' current). Read dark, as BLANK does always, the column's lights lose
 * the frames that read a held key (a third of them, the HOME or SAVE light dimmed while key 17 or 15 is held). With
 * COMPENSATE the column stays lit and the pull is taken off the reading: learned for each kind of reading (pulled up,
 * driven) and each count of LEDs lit (1..4), from a dark reading every KL_EVERY (the reference) against the lit ones
 * near it, so it follows the FM-1's own LEDs and keys, no constant to get wrong. The press's first moments (until the
 * key is down: its velocity) and its lifting (its release) stay dark, so neither changes; a count not seen yet is
 * estimated from the others (an LED's pull each), and with none learned a held key is read dark every other time */
#define KL_EVERY 8u                      /* a dark reading in every 8 of a held key's (its lights ~97 % on) */
static uint8_t kl_comp = 1;
static int32_t kl_off[2][5];             /* the pull learned: [pulled, driven][LEDs lit], in the reading's counts x16 */
static int32_t kl_estq[2][5];            /* the pull taken off for n LEDs lit (x16): learned, or estimated (kl_fill) */
static uint8_t kl_known[2][5], kl_any[2];
static uint16_t kl_ref[NKEYS][2];
static uint32_t kl_ref_t[NKEYS][2];
static uint8_t kl_n[NKEYS][2];          /* (each kind of reading counted apart: they come in turns) */
static uint32_t kl_reads[NKEYS], kl_darks[NKEYS];
static volatile touch_kl_t kl_view;
void touch_key_read(int compensate) { kl_comp = (uint8_t)(compensate != 0); }
int touch_key_read_mode(void) { return kl_comp; }
/* the scan's interrupt runs above the audio's, so all of this is in whole numbers, a table read per reading (no
 * floats, no loop): a count's estimate is filled in only when a learned one changes */
static void kl_fill(uint32_t ty)         /* the estimates: a learned count's own, else each LED's of the learned ones */
{
    int32_t per = 0, m = 0;
    uint32_t j;
    for (j = 1; j < 5u; j++)
        if (kl_known[ty][j]) {
            per += kl_off[ty][j] / (int32_t)j;
            m++;
        }
    for (j = 1; j < 5u; j++)
        kl_estq[ty][j] = kl_known[ty][j] ? kl_off[ty][j] : m ? per / m * (int32_t)j : 0;
    kl_any[ty] = m != 0;
}
void touch_kl_view(touch_kl_t *o) { *o = kl_view; }
#ifdef PLAT_HOST
static uint32_t h_cost[NKEYS], h_reads[NKEYS];   /* (the host: readings read dark while its column had LEDs to light) */
#endif
uint32_t touch_kl_dark_pm(uint32_t key)   /* a held key's readings read dark, per mille (the host: only those that cost
                                          * its column's lights, the model's LEDs lit then) */
{
    uint32_t r;
    if (key >= NKEYS)
        return 0;
#ifdef PLAT_HOST
    r = h_reads[key] ? h_cost[key] * 1000u / h_reads[key] : 0u;
    h_reads[key] = h_cost[key] = 0;
#else
    r = kl_reads[key] ? kl_darks[key] * 1000u / kl_reads[key] : 0u;
#endif
    kl_reads[key] = kl_darks[key] = 0;
    return r;
}

/* ---- the scan's readings, by key (from its interrupt) */
void app_key_sample_lit(uint32_t key, uint32_t v, uint32_t ticks, int driven, uint32_t nlit)
{
    uint32_t ty = driven ? 1u : 0u, raw = v;
    if (key < NKEYS && kl_comp && sn_key[key].st == SN_DOWN) {
        if (!nlit) {                     /* a dark reading: the reference */
            kl_ref[key][ty] = (uint16_t)v;
            kl_ref_t[key][ty] = ticks | 1u;
        } else {
            uint32_t n = nlit < 5u ? nlit : 4u;
            if (kl_ref_t[key][ty] && ticks - kl_ref_t[key][ty] < 40u * sn_cfg.ticks_per_ms) {
                int32_t d = ((int32_t)v - (int32_t)kl_ref[key][ty]) * 16;
                kl_off[ty][n] += (d - kl_off[ty][n]) * (kl_known[ty][n] < 8u ? 5 : 1) / 16;   /* (0.3, then 0.06) */
                if (kl_known[ty][n] < 255u)
                    kl_known[ty][n]++;
                kl_fill(ty);
            }
            {
                int32_t c = ((int32_t)v * 16 - kl_estq[ty][n] + 8) >> 4;
                v = c < 0 ? 0u : c > 1023 ? 1023u : (uint32_t)c;
            }
        }
    }
    if (key < NKEYS && sn_key[key].st == SN_DOWN) {   /* (the held key's reading, as SETTINGS SYSTEM 4 shows it) */
        kl_view.key = (uint8_t)key, kl_view.nlit = (uint8_t)nlit, kl_view.driven = (uint8_t)ty;
        kl_view.dark = (uint8_t)!nlit, kl_view.raw = (uint16_t)raw, kl_view.corr = (uint16_t)v;
        kl_view.off = (int16_t)(nlit && kl_comp ? kl_estq[ty][nlit < 5u ? nlit : 4u] / 16 : 0);
    }
    sense_sample(key, v, ticks, driven);
}
void app_key_sample(uint32_t key, uint32_t v, uint32_t ticks, int driven) { app_key_sample_lit(key, v, ticks, driven, 0); }
int app_key_drive(uint32_t key) { return sense_want_drive(key); }
void app_key_probe(uint32_t key, uint32_t v, uint32_t pressed) { sense_probe(key, v, pressed); }
int app_key_led_ok(uint32_t key)         /* 1: its column may light while it is read */
{
    const sense_key_t *k;
    int ok;
    if (key >= NKEYS)
        return 1;
    k = &sn_key[key];
    if (k->st == SN_OPEN)
        return 1;
    if (!kl_comp || k->st != SN_DOWN)    /* (BLANK; or landing, lifting: dark, the velocity and the release as ever) */
        ok = 0;
    else
    {
        uint32_t ty = k->dnext ? 1u : 0u;
        ok = (++kl_n[key][ty] & (kl_any[ty] ? KL_EVERY - 1u : 1u)) != 0u;   /* (KL_EVERY a power of 2) */
    }
    kl_reads[key]++;
    kl_darks[key] += !ok;
    return ok;
}

#ifdef PLAT_HOST
/* ---- the host simulator: what the sensing would read from the FM-1 (CTL-1's and MONK-1's emulators): a
 * pulled-up sample under PRESS, a driven one at the depth the key's calibration maps to its velocity, then deeper
 * by the lean that touch_update reads as its pressure; the top seven keys through the probe */
#define TOUCH_PULL_DOWN 300u
static uint8_t h_vel[NKEYS];             /* 0 = up; else the velocity it lands with */
static float h_press[NKEYS];             /* 0..1 */
static uint16_t h_land[NKEYS];
static uint32_t h_t0[NKEYS];

static uint16_t touch_land_for(uint32_t k, uint32_t v)   /* sense_velocity_d, inverted */
{
    const sense_key_t *s = &sn_key[k];
    float r0 = (float)(s->dfloor > SN_DBASE ? s->dfloor - SN_DBASE : 1u), r1 = (float)(s->dceil - SN_DBASE);
    float c = (float)(sn_cfg.d_curve ? sn_cfg.d_curve : 1u) * 0.01f, t;
    if (v >= 127u)
        return (uint16_t)(s->dfloor > 1u ? s->dfloor - 1u : 1u);
    t = 1.0f - fm_powf(((float)v - 1.0f) / 126.0f, 1.0f / c);
    return (uint16_t)(SN_DBASE + (uint32_t)(r0 * fm_powf(r1 / r0, t) + 0.5f));
}

/* the host's LEDs' pull (KEY READ): a lit LED in a key's column lifts its reading by these counts (the model's: the
 * FM-1's own is learned, touch.c above), the column a key's or a button's (fm1_input.h FM1_KEYMAP, the panel's buttons) */
#define H_LIFT_PULLED 40u
#define H_LIFT_DRIVEN 22u
static const uint8_t H_KCOL[27] = {3, 2, 5, 4, 7, 6, 8, 9, 10, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 0, 1, 2, 3, 4, 6, 5};
static const uint8_t H_BCOL[NB] = {6, 4, 2, 0, 9, 8, 7, 5, 3, 1, 10, 7, 0, 1};   /* (plat.h B_FX .. B_OCTUP) */
static uint32_t h_lit_in(uint32_t k)     /* the LEDs lit in key k's column now */
{
    uint32_t i, n = 0, c = H_KCOL[k % 27u];
    for (i = 0; i < NB; i++)
        n += (lit_btn >> i & 1u) && H_BCOL[i] == c;
    for (i = 0; i < 27u; i++)
        n += (lit_keys >> i & 1u) && H_KCOL[i] == c;
    return n > 4u ? 4u : n;
}
static void h_sample(uint32_t k, uint32_t v, uint32_t t, int driven)   /* as the scan reads it: lit or dark */
{
    int ok = app_key_led_ok(k);
    uint32_t n = ok ? h_lit_in(k) : 0u;
    if (sn_key[k].st != SN_OPEN) {       /* (a held key's reading: read dark while its column had lights to show?) */
        h_reads[k]++;
        h_cost[k] += !ok && h_lit_in(k);
    }
    v += n * (driven ? H_LIFT_DRIVEN : H_LIFT_PULLED);
    app_key_sample_lit(k, v > 1023u ? 1023u : v, t, driven, n);
}
void app_host_tick(void)                 /* every 2 ms: each sensed key's samples */
{
    uint32_t k, now = plat_ms();
    if (now & 1u)
        return;
    for (k = 0; k < NKEYS; k++) {
        if (!sense_is_analog(k))
            continue;
        if (!h_vel[k]) {
            if (sn_key[k].st != SN_OPEN)
                h_sample(k, 1023u, now * 24000u, 0);
            continue;
        }
        if (sn_key[k].st == SN_OPEN) {
            h_land[k] = touch_land_for(k, h_vel[k]);
            h_t0[k] = 0;
        }
        h_sample(k, TOUCH_PULL_DOWN, now * 24000u, 0);
        if (sense_want_drive(k)) {
            uint32_t d = h_land[k];
            if (sn_key[k].st == SN_DOWN && !h_t0[k])
                h_t0[k] = now;
            if (h_t0[k] && now - h_t0[k] > P_SETTLE + 20u && p_on[k] && h_press[k] > 0.0f) {
                float lean = P_DEAD + h_press[k] * P_SPAN(0.5f + (float)touch_s * 0.09f);
                float r = p_base[k] / fm_exp2f(lean);
                d = SN_DBASE + (uint32_t)(r > 2.0f ? r : 2.0f);
            }
            h_sample(k, d, now * 24000u, 1);
        }
    }
}

/* key k: vel 0 = up, else held, landed at vel; press 0..100 % */
void app_host_key(uint32_t k, uint32_t vel, uint32_t press)
{
    if (k >= NKEYS)
        return;
    h_vel[k] = (uint8_t)(vel > 127u ? 127u : vel);
    h_press[k] = (float)(press > 100u ? 100u : press) * 0.01f;
    if (sense_is_analog(k))
        return;
    if (vel) {                           /* the probe's rise above its open reading that maps to vel (the curve inverted) */
        uint32_t lo = sn_cfg.t_lo, hi = sn_cfg.t_hi > lo ? sn_cfg.t_hi : lo + 1u, i;
        float c = (float)(sn_cfg.t_curve ? sn_cfg.t_curve : sn_cfg.d_curve ? sn_cfg.d_curve : 1u) * 0.01f;
        float x = fm_powf(((float)h_vel[k] - 1.0f) / 126.0f, 1.0f / c);
        for (i = 0; i < 8u; i++)
            sense_probe(k, 100u, 0);
        sense_probe(k, 100u + lo + (uint32_t)((float)(hi - lo) * x + 0.5f), 1);
    } else {
        sense_probe(k, 100u, 0);
    }
}
#endif

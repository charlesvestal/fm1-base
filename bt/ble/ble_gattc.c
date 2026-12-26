/* SPDX-License-Identifier: GPL-3.0-only OR MPL-2.0 */
/* The ATT client of the central role (BLE_CENTRAL; Core Specification Vol 3 Part F / G), finding a peripheral's
 * BLE-MIDI characteristic and turning its notifications on (MIDI Association, "Specification for MIDI over Bluetooth
 * Low Energy" 1.0):
 *   1. Exchange MTU (ours BLE_ATT_MTU_MAX; the smaller one is used both ways, ble_att_set_mtu);
 *   2. Find By Type Value: the primary service with the BLE-MIDI UUID -> its handle range (a server that does not
 *      support it: Read By Group Type over all primary services instead);
 *   3. Read By Type 0x2803 in that range -> the MIDI I/O characteristic (its 128-bit UUID) and where it ends (the next
 *      declaration, or the service's end);
 *   4. Find Information after its value -> its Client Characteristic Configuration descriptor (0x2902);
 *   5. Write Request CCCD = 0x0001 (notifications) -> ready: notifications on the value are MIDI in (ble_att.c's
 *      decoder), MIDI out goes as Write Without Response (ble_att.c att_midi_out).
 * One request outstanding, the 30 s transaction timeout. An Error Response asking for security (Insufficient
 * Authentication 0x05, Insufficient Encryption 0x0F, Insufficient Encryption Key Size 0x0C) hands over to the host
 * (ble_central.c: encrypt with the bond, else pair) and the same request is sent again once the link is encrypted.
 * Insufficient Encryption on a link already encrypted: the peer's side may not count it as encrypted yet (a Roland
 * FP-30X, fm1-base#44): the request again BLE_GATTC_LATE_US later, BLE_GATTC_LATE_TRIES times, then the link left. */
#include "ble.h"
#include "ble_host.h"
#include "ble_ll.h"
#include "ble_util.h"
#include "ble_diag.h"

enum { G_IDLE, G_MTU, G_SVC, G_SVC_GRP, G_CHR, G_DSC, G_CCCD, G_READY, G_FAIL };
enum { GE_AUTHEN = 0x05, GE_NOT_SUPP = 0x06, GE_KEY_SIZE = 0x0C, GE_NOT_FOUND = 0x0A, GE_ENC = 0x0F };

/* the MIDI I/O characteristic 7772E5DB-3868-4112-A1A9-F2669D106BF3, least significant octet first */
static const uint8_t GC_UUID_MIDI_IO[16] = {0xF3, 0x6B, 0x10, 0x9D, 0x66, 0xF2, 0xA9, 0xA1,
                                            0x12, 0x41, 0x68, 0x38, 0xDB, 0xE5, 0x72, 0x77};

#if BLE_AUX
/* After READY, with a service asked for, the device's other services (the aux step, BLE_AUX): every primary service listed (ble_gattc_svc), and in the
 * one with the 16-bit UUID asked for (ble_gattc_aux_want, e.g. a maker's settings service such as M-VAVE's 0xAE40)
 * its characteristics (ble_gattc_chr): the first that can be written is the aux write handle, the first that notifies
 * gets its CCCD set and its notifications go to ble_app_aux_rx. Only one request at a time, after MIDI's; an error
 * or a timeout here ends the aux step alone: MIDI stays as it is. */
#define GC_NSVC 10u
#define GC_NCHR 8u
enum { GA_IDLE, GA_SVC, GA_CHR, GA_DSC, GA_CCCD, GA_DONE };
static uint16_t gc_aux_want;                   /* the service asked for (0: none, no aux step) */
static uint8_t gc_cccd_ans;                    /* (the remote's look: the CCCD write's answer) */
static struct {
    uint8_t st, n, nc, wr_props, wr_wait;      /* GA_*; services, characteristics listed; the write's properties; a Write
                                                * Request of ours not yet answered */
    uint16_t s[GC_NSVC], e[GC_NSVC];
    uint8_t ulen[GC_NSVC], uuid[GC_NSVC][16];  /* (16-bit UUIDs in the first two octets) */
    uint16_t c_uuid[GC_NCHR], c_val[GC_NCHR];  /* the aux service's characteristics: 16-bit UUID (0 a 128-bit one), value */
    uint8_t c_props[GC_NCHR];
    uint16_t as, ae, wr, ntf, ntf_end, cccd;
} bga;
#endif

/* (ble_central.c) */
static void ble_central_gattc_ready(void);
static void ble_central_gattc_fail(uint8_t why, uint8_t code);
static int ble_central_gattc_auth(uint8_t code);

static struct {
    uint8_t st, wait_sec, due;                 /* G_*; a request waits for the link's security; one waits for room */
    uint8_t late_n;                            /* asked again after Insufficient Encryption on the encrypted link */
    uint32_t late_at;                          /* when to ask again (0: not waiting) */
    uint8_t req[23], req_n;                    /* the request outstanding (sent again after security) */
    uint32_t t_req;                            /* when it went (the 30 s timeout) */
    uint16_t svc_s, svc_e, val, end, cccd, next;   /* the service, the value, the characteristic's end, its CCCD, the
                                                * next handle to look from */
} bgc;

static void gc_send(void)
{
    if (!ble_ll_send(L2CAP_CID_ATT, bgc.req, bgc.req_n)) {
        bgc.due = 1;                           /* no room now: the next event */
        return;
    }
    bgc.due = 0;
    bgc.t_req = ble_hw_time_us();
}

static void gc_req_range(uint8_t op, uint16_t s, uint16_t e, uint16_t type)
{
    bgc.req[0] = op;
    ble_wr16(bgc.req + 1, s);
    ble_wr16(bgc.req + 3, e);
    bgc.req_n = 5;
    if (type) {
        ble_wr16(bgc.req + 5, type);
        bgc.req_n = 7;
    }
    gc_send();
}

static void gc_fail(uint8_t why, uint8_t code)
{
    bgc.st = G_FAIL;
    BLE_DG(ble_dgc.gc_state = G_FAIL);
    ble_central_gattc_fail(why, code);
}

static void gc_step(uint8_t st)
{
    bgc.st = st;
    BLE_DG(ble_dgc.gc_state = st);
}

static void gc_find_service(void)              /* Find By Type Value: primary service = the BLE-MIDI UUID */
{
    gc_step(G_SVC);
    bgc.req[0] = 0x06;
    ble_wr16(bgc.req + 1, 1);
    ble_wr16(bgc.req + 3, 0xFFFF);
    ble_wr16(bgc.req + 5, 0x2800);
    ble_cpy(bgc.req + 7, BLE_UUID_MIDI_SVC, 16);
    bgc.req_n = 23;
    gc_send();
}

static void gc_chars(uint16_t from)
{
    gc_step(G_CHR);
    gc_req_range(0x08, from, bgc.svc_e, 0x2803);
}

static void gc_descs(uint16_t from)
{
    if (from > bgc.end) {
        gc_fail(BLE_CF_NO_MIDI, 0);            /* the MIDI I/O characteristic has no CCCD */
        return;
    }
    gc_step(G_DSC);
    gc_req_range(0x04, from, bgc.end, 0);
}

static void gc_subscribe(void)
{
    gc_step(G_CCCD);
    bgc.req[0] = 0x12;                         /* Write Request */
    ble_wr16(bgc.req + 1, bgc.cccd);
    bgc.req[3] = 0x01;                         /* notifications */
    bgc.req[4] = 0x00;
    bgc.req_n = 5;
    gc_send();
}

static void gc_service(uint16_t s, uint16_t e)
{
    bgc.svc_s = s;
    bgc.svc_e = e;
    BLE_DG(ble_dgc.gc_svc_s = s);
    BLE_DG(ble_dgc.gc_svc_e = e);
    bgc.val = 0;
    gc_chars(s);
}

/* Read By Type Response (0x2803 declarations): handle, properties, value handle, UUID */
static void gc_chars_rsp(const uint8_t *p, uint16_t n)
{
    uint16_t i, el = p[1], last = 0;
    if (el < 7u)
        return;
    for (i = 2; i + el <= n; i = (uint16_t)(i + el)) {
        uint16_t decl = ble_rd16(p + i), v = ble_rd16(p + i + 3);
        last = decl;
        if (bgc.val && decl > bgc.val) {        /* the declaration after ours: our characteristic ends before it */
            bgc.end = (uint16_t)(decl - 1u);
            gc_descs((uint16_t)(bgc.val + 1u));
            return;
        }
        if (!bgc.val && el == 21u && ble_eq(p + i + 5, GC_UUID_MIDI_IO, 16) && (p[i + 2] & 0x10u)) {
            bgc.val = v;                       /* (notify among its properties) */
            BLE_DG(ble_dgc.gc_val = v);
        }
    }
    if (last >= bgc.svc_e || !last) {           /* the service's end */
        if (!bgc.val) {
            gc_fail(BLE_CF_NO_MIDI, 0);
            return;
        }
        bgc.end = bgc.svc_e;
        gc_descs((uint16_t)(bgc.val + 1u));
        return;
    }
    gc_chars((uint16_t)(last + 1u));            /* more declarations in the service */
}

/* Find Information Response: handle + UUID pairs (format 1: 16-bit, 2: 128-bit) */
static void gc_descs_rsp(const uint8_t *p, uint16_t n)
{
    uint16_t i, el = p[1] == 1u ? 4u : 18u, last = 0;
    for (i = 2; i + el <= n; i = (uint16_t)(i + el)) {
        last = ble_rd16(p + i);
        if (el == 4u && ble_rd16(p + i + 2) == 0x2902u) {
            bgc.cccd = last;
            BLE_DG(ble_dgc.gc_cccd = last);
            gc_subscribe();
            return;
        }
    }
    gc_descs((uint16_t)(last + 1u));
}

/* Read By Group Type Response (primary services; the fallback): handle, end, UUID */
static void gc_groups_rsp(const uint8_t *p, uint16_t n)
{
    uint16_t i, el = p[1], last = 0;
    if (el < 6u) {
        gc_fail(BLE_CF_GATT, 0);
        return;
    }
    for (i = 2; i + el <= n; i = (uint16_t)(i + el)) {
        last = ble_rd16(p + i + 2);
        if (el == 20u && ble_eq(p + i + 4, BLE_UUID_MIDI_SVC, 16)) {
            gc_service(ble_rd16(p + i), last);
            return;
        }
    }
    if (!last || last == 0xFFFFu) {
        gc_fail(BLE_CF_NO_MIDI, 0);
        return;
    }
    gc_req_range(0x10, (uint16_t)(last + 1u), 0xFFFF, 0x2800);
}

static void gc_error(const uint8_t *p)
{
    uint8_t code = p[4];
    BLE_DG(ble_dgc.gc_errs++);
    BLE_DG(ble_dgc.gc_last_err_op = p[1]);
    BLE_DG(ble_dgc.gc_last_err_h = ble_rd16(p + 2));
    BLE_DG(ble_dgc.gc_last_err = code);
    if (code == GE_AUTHEN || code == GE_ENC || code == GE_KEY_SIZE) {
        BLE_DG(ble_dgc.gc_auth_errs++);
        if (ble_central_gattc_auth(code))
            bgc.wait_sec = 1;                  /* sent again once encrypted (ble_gattc_retry) */
#if BLE_CEN_PAIR
        else if (code == GE_ENC && ble_ll_encrypted() && bgc.late_n < BLE_GATTC_LATE_TRIES) {
            bgc.late_n++;                      /* encrypted already: its side not yet, asked again a moment later */
            bgc.late_at = ble_hw_time_us() + BLE_GATTC_LATE_US;
            if (!bgc.late_at)
                bgc.late_at = 1;
        }
#endif
        else
            gc_fail(BLE_CF_AUTH, code);
        return;
    }
    switch (bgc.st) {
    case G_SVC:
        if (code == GE_NOT_SUPP) {             /* no Find By Type Value: walk the primary services */
            gc_step(G_SVC_GRP);
            gc_req_range(0x10, 1, 0xFFFF, 0x2800);
        } else
            gc_fail(code == GE_NOT_FOUND ? BLE_CF_NO_MIDI : BLE_CF_GATT, code);
        return;
    case G_SVC_GRP:
        gc_fail(code == GE_NOT_FOUND ? BLE_CF_NO_MIDI : BLE_CF_GATT, code);
        return;
    case G_CHR:
        if (code == GE_NOT_FOUND && bgc.val) { /* no declaration after ours: it runs to the service's end */
            bgc.end = bgc.svc_e;
            gc_descs((uint16_t)(bgc.val + 1u));
        } else
            gc_fail(code == GE_NOT_FOUND ? BLE_CF_NO_MIDI : BLE_CF_GATT, code);
        return;
    case G_DSC:
        gc_fail(code == GE_NOT_FOUND ? BLE_CF_NO_MIDI : BLE_CF_GATT, code);
        return;
    default:
        gc_fail(BLE_CF_GATT, code);
        return;
    }
}

#if BLE_AUX
static void ga_done(void) { bga.st = GA_DONE; }
static void ga_chars(uint16_t from)
{
    bga.st = GA_CHR;
    gc_req_range(0x08, from, bga.ae, 0x2803);
}
static void ga_pick(void)                      /* the service's characteristics known: the write one, the notify one */
{
    uint32_t i;
    for (i = 0; i < bga.nc; i++) {
        if (!bga.wr && (bga.c_props[i] & 0x0Cu))
            bga.wr = bga.c_val[i], bga.wr_props = bga.c_props[i];
        if (!bga.ntf && (bga.c_props[i] & 0x10u)) {
            bga.ntf = bga.c_val[i];
            bga.ntf_end = i + 1u < bga.nc ? (uint16_t)(bga.c_val[i + 1u] - 2u) : bga.ae;   /* (the next declaration's
                                                * handle is its value's minus 1) */
        }
    }
    if (!bga.ntf || bga.ntf_end <= bga.ntf) {
        ga_done();
        return;
    }
    bga.st = GA_DSC;
    gc_req_range(0x04, (uint16_t)(bga.ntf + 1u), bga.ntf_end, 0);
}
static void ga_list_end(void)                  /* every service listed: the one asked for, if there */
{
    uint32_t i;
    for (i = 0; i < bga.n; i++)
        if (gc_aux_want && bga.ulen[i] == 2u && ble_rd16(bga.uuid[i]) == gc_aux_want) {
            bga.as = bga.s[i], bga.ae = bga.e[i];
            ga_chars(bga.as);
            return;
        }
    ga_done();
}
static void ga_start(void)
{
    bga.st = GA_SVC;
    gc_req_range(0x10, 1, 0xFFFF, 0x2800);
}
static void ga_rsp(uint8_t op, const uint8_t *p, uint16_t n)   /* an answer during the aux step */
{
    uint16_t i, el, last = 0;
    bgc.t_req = 0;
    if (op == 0x01u && bga.st == GA_CCCD && n == 5u)
        gc_cccd_ans = p[4] | 0x80u;            /* (the CCCD write refused: its error | 0x80) */
    if (op == 0x01u) {                         /* Error Response: a list's end (Attribute Not Found), else stop */
        if (n == 5u && p[1] == bgc.req[0] && p[4] == GE_NOT_FOUND) {
            if (bga.st == GA_SVC)
                ga_list_end();
            else if (bga.st == GA_CHR)
                ga_pick();
            else
                ga_done();
        } else
            ga_done();
        return;
    }
    if (op != (uint8_t)(bgc.req[0] + 1u))
        return;
    switch (bga.st) {
    case GA_SVC:                                /* Read By Group Type: start, end, UUID (2 or 16 octets) */
        el = p[1];
        for (i = 2; el >= 6u && i + el <= n; i = (uint16_t)(i + el)) {
            last = ble_rd16(p + i + 2);
            if (bga.n < GC_NSVC) {
                bga.s[bga.n] = ble_rd16(p + i), bga.e[bga.n] = last;
                bga.ulen[bga.n] = (uint8_t)(el - 4u > 16u ? 16u : el - 4u);
                ble_cpy(bga.uuid[bga.n], p + i + 4, bga.ulen[bga.n]);
                bga.n++;
            }
        }
        if (!last || last == 0xFFFFu)
            ga_list_end();
        else
            gc_req_range(0x10, (uint16_t)(last + 1u), 0xFFFF, 0x2800);
        return;
    case GA_CHR:                                /* Read By Type 0x2803: declaration, properties, value, UUID */
        el = p[1];
        for (i = 2; el >= 7u && i + el <= n; i = (uint16_t)(i + el)) {
            last = ble_rd16(p + i);
            if (bga.nc < GC_NCHR) {
                bga.c_props[bga.nc] = p[i + 2];
                bga.c_val[bga.nc] = ble_rd16(p + i + 3);
                bga.c_uuid[bga.nc] = el == 7u ? ble_rd16(p + i + 5) : 0u;
                bga.nc++;
            }
        }
        if (!last || last >= bga.ae)
            ga_pick();
        else
            ga_chars((uint16_t)(last + 1u));
        return;
    case GA_DSC:                                /* Find Information: the CCCD */
        el = p[1] == 1u ? 4u : 18u;
        for (i = 2; i + el <= n; i = (uint16_t)(i + el)) {
            last = ble_rd16(p + i);
            if (el == 4u && ble_rd16(p + i + 2) == 0x2902u) {
                bga.cccd = last;
                bga.st = GA_CCCD;
                bgc.req[0] = 0x12;
                ble_wr16(bgc.req + 1, last);
                bgc.req[3] = 0x01, bgc.req[4] = 0x00;
                bgc.req_n = 5;
                gc_send();
                return;
            }
        }
        if (!last || last >= bga.ntf_end)
            ga_done();
        else
            gc_req_range(0x04, (uint16_t)(last + 1u), bga.ntf_end, 0);
        return;
    case GA_CCCD:
        gc_cccd_ans = op;
        ga_done();
        return;
    default:
        return;
    }
}
#endif

BLE_API void ble_gattc_reset(void)
{
    ble_zero((uint8_t *)&bgc, sizeof bgc);
#if BLE_AUX
    ble_zero((uint8_t *)&bga, sizeof bga);
#endif
}

#if BLE_AUX
/* the aux step: the service to look for (from the next READY on); 0: no aux step, nothing listed */
BLE_API void ble_gattc_aux_want(uint16_t uuid16) { gc_aux_want = uuid16; }
BLE_API int ble_gattc_aux_state(void) { return bga.st; }
/* (the remote's look at the aux step: handles, the CCCD write's answer, an ATT read's answer) */
BLE_API void ble_gattc_aux_info(uint16_t h[4], uint8_t *cccd_ans, uint8_t *props)
{
    h[0] = bga.wr, h[1] = bga.ntf, h[2] = bga.cccd, h[3] = bga.ntf_end;
    *cccd_ans = gc_cccd_ans, *props = bga.wr_props;
}

BLE_API int ble_gattc_aux_ready(void) { return bgc.st == G_READY && bga.st == GA_DONE && bga.wr != 0u; }
/* service i listed: its UUID (len 2 or 16), its handles; 0 = none */
BLE_API int ble_gattc_svc(uint32_t i, uint8_t uuid[16], uint8_t *len, uint16_t *s, uint16_t *e)
{
    if (i >= bga.n)
        return 0;
    ble_cpy(uuid, bga.uuid[i], bga.ulen[i]);
    *len = bga.ulen[i], *s = bga.s[i], *e = bga.e[i];
    return 1;
}
/* characteristic i of the aux service: its 16-bit UUID (0: 128-bit), properties, value handle; 0 = none */
BLE_API int ble_gattc_chr(uint32_t i, uint16_t *uuid, uint8_t *props, uint16_t *val)
{
    if (i >= bga.nc)
        return 0;
    *uuid = bga.c_uuid[i], *props = bga.c_props[i], *val = bga.c_val[i];
    return 1;
}
/* bytes to the aux write characteristic: Write Without Response if it has it, else a Write Request (then one at a
 * time: -3 while the last is unanswered). 0 sent, -1 not ready / too long, -2 no room now. Interrupts held. */
BLE_API int ble_gattc_aux_write(const uint8_t *d, uint16_t n)
{
    uint8_t b[BLE_ATT_MTU_MAX];
    int cmd = (bga.wr_props & 0x04u) != 0;
    if (!ble_gattc_aux_ready() || n + 3u > ble_att_mtu() || n + 3u > sizeof b)
        return -1;
    if (!cmd && bga.wr_wait)
        return -3;
    b[0] = cmd ? 0x52u : 0x12u;
    ble_wr16(b + 1, bga.wr);
    ble_cpy(b + 3, d, n);
    if (!ble_ll_send(L2CAP_CID_ATT, b, (uint16_t)(n + 3u)))
        return -2;
    if (!cmd)
        bga.wr_wait = 1;
    return 0;
}
#endif

/* a link as central is up: MTU first */
BLE_API void ble_gattc_start(void)
{
    ble_gattc_reset();
    BLE_DG(ble_dgc.gc_starts++);
    gc_step(G_MTU);
    bgc.req[0] = 0x02;
    ble_wr16(bgc.req + 1, BLE_ATT_MTU_MAX);
    bgc.req_n = 3;
    gc_send();
}

/* the link is encrypted now: the request that asked for it again */
BLE_API void ble_gattc_retry(void)
{
    if (!bgc.wait_sec)
        return;
    bgc.wait_sec = 0;
    BLE_DG(ble_dgc.gc_retries++);
    gc_send();
}

BLE_API uint16_t ble_gattc_midi(void) { return bgc.st == G_READY ? bgc.val : 0u; }

/* an ATT PDU from the peripheral's server: 1 taken (a response to us, a notification or an indication), 0 not ours
 * (a request from its client to our server: ble_att.c) */
BLE_API int ble_gattc_rx(const uint8_t *p, uint16_t n)
{
    uint8_t op = p[0];
    if (op == 0x1Bu || op == 0x1Du) {          /* Handle Value Notification / Indication */
        if (op == 0x1Du) {
            static const uint8_t conf = 0x1E;
            ble_ll_send(L2CAP_CID_ATT, &conf, 1);
            BLE_DG(ble_dgc.gc_ind_rx++);
        } else
            BLE_DG(ble_dgc.gc_ntf_rx++);
        if (n >= 3u && bgc.st == G_READY && ble_rd16(p + 1) == bgc.val)
            ble_att_midi_packet(p + 3, (uint16_t)(n - 3u));
#if BLE_AUX
        else if (n >= 3u && bgc.st == G_READY && bga.ntf && ble_rd16(p + 1) == bga.ntf)
            ble_app_aux_rx(p + 3, (uint16_t)(n - 3u));
#endif
        return 1;
    }
    if (op != 0x01u && (!(op & 1u) || op > 0x19u))
        return 0;                              /* requests and commands: the server's */
#if BLE_AUX
    if (bgc.st == G_READY && op == 0x13u && bga.st == GA_DONE) {
        bga.wr_wait = 0;                       /* (an aux Write Request answered) */
        return 1;
    }
    if (bgc.st == G_READY && op == 0x01u && n == 5u && p[1] == 0x12u && bga.st == GA_DONE) {
        bga.wr_wait = 0;                       /* (... or refused) */
        return 1;
    }
    if (bgc.st == G_READY && bga.st > GA_IDLE && bga.st < GA_DONE) {
        ga_rsp(op, p, n);                      /* (the aux step's answer) */
        return 1;
    }
#endif
    if (bgc.st == G_IDLE || bgc.st == G_READY || bgc.st == G_FAIL || bgc.wait_sec || bgc.late_at)
        return 1;                              /* (nothing of ours outstanding) */
    if (op == 0x01u) {
        if (n == 5u && p[1] == bgc.req[0]) {
            bgc.t_req = 0;
            gc_error(p);
        }
        return 1;
    }
    if (op != (uint8_t)(bgc.req[0] + 1u))
        return 1;                              /* (not the answer to ours) */
    bgc.t_req = 0;
    switch (bgc.st) {
    case G_MTU:
        if (n == 3u) {
            uint16_t m = ble_rd16(p + 1);
            ble_att_set_mtu(m < 23u ? 23u : m);
            BLE_DG(ble_dgc.gc_mtu = ble_att_mtu());
        }
        gc_find_service();
        return 1;
    case G_SVC:
        if (n >= 5u)
            gc_service(ble_rd16(p + 1), ble_rd16(p + 3));
        else
            gc_fail(BLE_CF_GATT, 0);
        return 1;
    case G_SVC_GRP:
        if (n >= 2u)
            gc_groups_rsp(p, n);
        return 1;
    case G_CHR:
        if (n >= 2u)
            gc_chars_rsp(p, n);
        return 1;
    case G_DSC:
        if (n >= 2u)
            gc_descs_rsp(p, n);
        return 1;
    case G_CCCD:                               /* Write Response: subscribed */
        gc_step(G_READY);
        BLE_DG(ble_dgc.gc_subscribed++);
        ble_central_gattc_ready();
#if BLE_AUX
        if (gc_aux_want)
            ga_start();                        /* (then the device's other services) */
#endif
        return 1;
    default:
        return 1;
    }
}

/* each connection event: a request waiting for room, or to be asked again; the 30 s timeout */
BLE_API void ble_gattc_event(uint32_t now)
{
#if BLE_AUX
    if (bgc.st == G_READY && bga.st > GA_IDLE && bga.st < GA_DONE) {   /* the aux step: room, or its timeout */
        if (bgc.due)
            gc_send();
        else if (bgc.t_req && now - bgc.t_req > BLE_GATTC_TIMEOUT_US)
            ga_done();
        return;
    }
#endif
    if (bgc.st == G_IDLE || bgc.st == G_READY || bgc.st == G_FAIL || bgc.wait_sec)
        return;
    if (bgc.late_at) {
        if ((int32_t)(now - bgc.late_at) >= 0) {
            bgc.late_at = 0;
            BLE_DG(ble_dgc.gc_retries++);
            gc_send();
        }
        return;
    }
    if (bgc.due) {
        gc_send();
        return;
    }
    if (bgc.t_req && now - bgc.t_req > BLE_GATTC_TIMEOUT_US) {
        BLE_DG(ble_dgc.gc_timeouts++);
        gc_fail(BLE_CF_GATT, 0xFF);
    }
}

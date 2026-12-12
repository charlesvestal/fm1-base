/* SPDX-License-Identifier: MPL-2.0 */
/* A USB drive as the card (fm1.toml usb_drive = true: FM1B_USB_DRIVE; plat.h plat_drive_*): a USB stick or a card
 * reader, its SCSI commands (READ(10), WRITE(10), READ CAPACITY(10), TEST UNIT READY, REQUEST SENSE) over felucca-bsp's
 * bulk-only transport (chip/usb_host.c usb_msc_*). The same calls as device/sd.c, named ud_*: drive.c sends plat_sd_*
 * to one or the other. Main loop only.
 *
 * A stream's read asks for UD_CHUNK blocks a command (READ(10)); its next block's first packet is asked for and waited
 * on no longer than plat_sd_read_next's wait_us (SD_E_BUSY meanwhile: the drive fetching), and once it is in the
 * block's other seven come at once. A stream closed early reads what its command still owes (at most UD_CHUNK blocks;
 * bulk-only transport has no other way out but the reset). A failed command is the drive's (its sense read, SD_E_READ
 * or SD_E_WRITE); a transport out of step gets the reset recovery; a drive gone (pulled, silent) is SD_E_TIMEOUT and
 * the card no longer started (SD_E_NOCARD) until plat_sd_start finds it again. */
#define UD_CHUNK 16u                       /* a stream's blocks a READ(10) */
#define UD_WAIT_MS 500u                    /* a packet of a command under way (the transport's own deadline too) */
#define UD_READY_MS 3000u                  /* a drive that says "becoming ready" this long at the start */
#ifndef UD_TICKS
#define UD_TICKS() fm1_ticks()             /* (the fine clock plat_sd_read_next's wait_us is counted on) */
#define UD_TICKS_PER_US FM1_TICKS_PER_US
#endif
#ifndef UD_IDLE
#define UD_IDLE() fm1_wdt_feed()           /* a wait's turn (the tests move their clock here) */
#endif
#ifndef UD_SILENT_MS
#define UD_SILENT_MS 250u                  /* a stream's block not begun this long: SD_E_TIMEOUT, as the m-card's */
#endif

#ifndef FM1B_SD_PROF
#define FM1B_SD_PROF 0
#endif
#ifndef FM1B_UD_PROF
#define FM1B_UD_PROF FM1B_SD_PROF            /* (the USB drive's counters alone: 36 B, for a build without room
                                            * for the card's; FM1B_UD_PROF=1) */
#endif
#if FM1B_UD_PROF                           /* a test build's counters (plat_drive_stats; card_stat.py): */
enum { UDS_CMDS, UDS_BLOCKS, UDS_BUSY, UDS_RESETS, UDS_STALLS, UDS_LOST, UDS_HOLD, UDS_WAIT, UDS_ERRS, UDS_N };
static uint32_t ud_st[UDS_N];              /* commands; stream blocks; SD_E_BUSY; resets; stalls; drives lost; the
                                            * longest a stream's block held the caller and the longest its first packet
                                            * took (fm1_ticks); stream errors */
#define UD_ST(i) (ud_st[i]++)
#define UD_MAX(i, x) do { if ((uint32_t)(x) > ud_st[i]) ud_st[i] = (uint32_t)(x); } while (0)
#else
#define UD_ST(i) ((void)0)
#define UD_MAX(i, x) ((void)0)
#endif
static struct {
    int state;                             /* 1 started, 0 not, < 0 the last start's SD_E_* */
    uint32_t sectors, session, tag;
    uint8_t mode;                          /* a stream: 0 none, 1 read, 2 write */
    uint8_t planned, asked;                /* a read of n blocks (not to the end); its block's first packet asked for */
    uint32_t next, left;                   /* the stream's next block; blocks left of a planned read */
    uint32_t owed;                         /* blocks the READ(10) under way still sends (0: none under way) */
    uint32_t t0;                           /* plat_ms: the block asked for */
#if FM1B_UD_PROF
    uint32_t t0t;                          /* (UD_TICKS: the same) */
#endif
    uint32_t sense;                        /* the last sense: key << 16 | ASC << 8 | ASCQ */
} ud;

static void ud_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24), p[1] = (uint8_t)(v >> 16), p[2] = (uint8_t)(v >> 8), p[3] = (uint8_t)v;
}
static uint32_t ud_get_be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static int ud_lost(void)                   /* the drive gone: the card not started, every call an error until a start */
{
    if (ud.state == 1)
        UD_ST(UDS_LOST);
    ud.state = SD_E_NOCARD;
    ud.mode = 0;
    ud.owed = 0;
    ud.asked = 0;
    return SD_E_TIMEOUT;
}

static int ud_alive(void)                  /* the session the start found: 1 */
{
    if (ud.state == 1 && usb_msc_session() != ud.session)
        ud_lost();
    return ud.state == 1;
}

/* a command's wrapper (CBW): cb, its data length and direction */
static int ud_cbw(const uint8_t *cb, uint32_t cblen, uint32_t len, int in)
{
    uint32_t w[8], i;                      /* (on the stack: word-aligned, sent from there) */
    uint8_t *ud_cbw_b = (uint8_t *)w;
    for (i = 0; i < 8u; i++)
        w[i] = 0;
    UD_ST(UDS_CMDS);
    ud_cbw_b[0] = 'U', ud_cbw_b[1] = 'S', ud_cbw_b[2] = 'B', ud_cbw_b[3] = 'C';
    ud.tag++;
    ud_cbw_b[4] = (uint8_t)ud.tag, ud_cbw_b[5] = (uint8_t)(ud.tag >> 8);
    ud_cbw_b[6] = (uint8_t)(ud.tag >> 16), ud_cbw_b[7] = (uint8_t)(ud.tag >> 24);
    ud_cbw_b[8] = (uint8_t)len, ud_cbw_b[9] = (uint8_t)(len >> 8);
    ud_cbw_b[10] = (uint8_t)(len >> 16), ud_cbw_b[11] = (uint8_t)(len >> 24);
    ud_cbw_b[12] = in ? 0x80u : 0u;
    ud_cbw_b[14] = (uint8_t)cblen;
    for (i = 0; i < cblen; i++)
        ud_cbw_b[15 + i] = cb[i];
    return usb_msc_out(ud_cbw_b, 31);
}

/* the command's status wrapper (CSW): 0 passed, 1 failed, 2 phase error (the reset recovery done), < 0 the transport */
static int ud_csw(void)
{
    uint8_t ud_pk[16];
    int r = usb_msc_rx(ud_pk, 13, UD_WAIT_MS);
    if (r == USB_MSC_STALL) {              /* (a halted IN before the CSW: cleared, the CSW asked for again) */
        if ((r = usb_msc_clear(1)) < 0)
            return r;
        r = usb_msc_rx(ud_pk, 13, UD_WAIT_MS);
    }
    if (r < 0)
        return r;
    if (r != 13 || ud_pk[0] != 'U' || ud_pk[1] != 'S' || ud_pk[2] != 'B' || ud_pk[3] != 'S' ||
        ((uint32_t)ud_pk[4] | (uint32_t)ud_pk[5] << 8 | (uint32_t)ud_pk[6] << 16 | (uint32_t)ud_pk[7] << 24) != ud.tag ||
        ud_pk[12] > 1u) {                  /* out of step, or the drive's phase error */
        r = usb_msc_reset();
        return r < 0 ? r : 2;
    }
    return ud_pk[12];
}

/* a whole command, waited for: 0 passed, 1 failed, 2 phase error, < 0 the transport */
static int ud_cmd(const uint8_t *cb, uint32_t cblen, void *buf, uint32_t len, int in)
{
    int r = ud_cbw(cb, cblen, len, in);
    if (r < 0)
        return r;
    if (len) {
        r = in ? usb_msc_rx(buf, len, UD_WAIT_MS) : usb_msc_out(buf, len);
        if (r == USB_MSC_STALL)            /* the drive took or gave less: the halt cleared, then its CSW */
            r = usb_msc_clear((uint32_t)in);
        if (r < 0)
            return r;
    }
    return ud_csw();
}

static void ud_sense_read(void)            /* REQUEST SENSE: why the last command failed (it clears the condition) */
{
    static const uint8_t rs[6] = {0x03, 0, 0, 0, 18, 0};
    uint8_t d[18];                         /* (not ud_pk: the CSW lands there after the data) */
    ud.sense = 0;
    if (ud_cmd(rs, 6, d, 18, 1) == 0)
        ud.sense = (uint32_t)(d[2] & 15u) << 16 | (uint32_t)d[12] << 8 | d[13];
}

/* a command's result as an SD_E_*: the transport gone ends the card; a failure reads its sense */
static int ud_result(int r, int err)
{
    if (r == 0)
        return 0;
    if (r == USB_MSC_GONE)
        return ud_lost();
    if (r == 1)
        ud_sense_read();
    else if (r < 0 && usb_msc_reset() == USB_MSC_GONE)
        return ud_lost();
    return err;
}

static int ud_rw10(uint8_t op, uint32_t lba, void *buf, uint32_t n)
{
    uint8_t cb[10] = {op, 0, 0, 0, 0, 0, 0, (uint8_t)(n >> 8), (uint8_t)n, 0};
    ud_be32(cb + 2, lba);
    return ud_cmd(cb, 10, buf, n * 512u, op == 0x28);
}

static int ud_close(void);

static int ud_card_start(void)
{
    static const uint8_t tur[6] = {0};
    static const uint8_t rc[10] = {0x25};
    uint32_t t = plat_ms(), bs;
    uint8_t cap[8];
    int r;
    ud_close();
    ud.state = 0;
    ud.session = usb_msc_session();
    if (!ud.session)
        return ud.state = SD_E_NOCARD;
    for (;;) {                             /* TEST UNIT READY: a reader with no card in it says so here */
        r = ud_cmd(tur, 6, 0, 0, 0);
        if (r == 0)
            break;
        if (r == USB_MSC_GONE) {
            ud_lost();
            return SD_E_NOCARD;
        }
        ud.sense = 0;
        if (r == 1)
            ud_sense_read();
        else if (r < 0 && usb_msc_reset() == USB_MSC_GONE)
            return ud_lost(), SD_E_NOCARD;
        if (r == 1 && (ud.sense >> 16) == 2u && ((ud.sense >> 8) & 0xFFu) == 0x3Au)
            return ud.state = SD_E_NOCARD; /* NOT READY, MEDIUM NOT PRESENT */
        if (plat_ms() - t > UD_READY_MS)
            return ud.state = SD_E_INIT;
        if ((ud.sense >> 16) != 6u) {      /* (UNIT ATTENTION, a medium changed: asked again at once) */
            uint32_t t1 = plat_ms();
            while (plat_ms() - t1 < 50u)
                UD_IDLE();
        }
    }
    r = ud_cmd(rc, 10, cap, 8, 1);         /* READ CAPACITY(10) */
    if (r == USB_MSC_GONE) {
        ud_lost();
        return SD_E_NOCARD;
    }
    if (r)
        return ud.state = SD_E_INIT;
    bs = ud_get_be32(cap + 4);
    if (bs != 512u || ud_get_be32(cap) == 0xFFFFFFFFu)
        return ud.state = SD_E_CARD;       /* 4 KB sectors, or past 2 TB: not taken */
    ud.sectors = ud_get_be32(cap) + 1u;
    ud.state = 1;
    return 0;
}

static void ud_card_stop(void)
{
    ud_close();
    ud.state = 0;
    ud.sectors = 0;
}

static int ud_io(uint8_t op, uint32_t lba, void *buf, uint32_t n)
{
    int r, tries;
    ud_close();
    if (!ud_alive())
        return SD_E_STATE;
    if (lba >= ud.sectors || n > ud.sectors - lba)
        return SD_E_RANGE;
    while (n) {
        uint32_t k = n > 128u ? 128u : n;  /* (64 KB a command) */
        for (tries = 0;; tries++) {
            r = ud_result(ud_rw10(op, lba, buf, k), op == 0x28 ? SD_E_READ : SD_E_WRITE);
            if (!r)
                break;
            if (r == SD_E_TIMEOUT || tries)
                return r;
        }
        lba += k;
        buf = (uint8_t *)buf + k * 512u;
        n -= k;
    }
    return 0;
}
static int ud_read(uint32_t lba, void *buf, uint32_t n) { return ud_io(0x28, lba, buf, n); }
static int ud_write(uint32_t lba, const void *buf, uint32_t n) { return ud_io(0x2A, lba, (void *)buf, n); }

static int ud_close(void)
{
    uint32_t done, k, t;
    int r = 0;
    if (ud.mode == 1 && ud.owed && ud.state == 1) {   /* the command's blocks read to their end, then its CSW */
        k = ud.owed * 8u;                  /* packets still owed */
        if (ud.asked) {                    /* the block's first packet asked for: waited for */
            while ((r = usb_msc_rx_poll(64, &done)) == 0 && !done) {
                if (plat_ms() - ud.t0 > UD_WAIT_MS) {
                    r = USB_MSC_GONE;
                    break;
                }
                UD_IDLE();
            }
            k--;
        }
        ud.asked = 0;
        if (r >= 0) {
            r = 64;
            while (k) {                    /* (each packet left in the host's buffer: read, dropped) */
                usb_msc_rx_req(0, 0);
                t = plat_ms();
                while ((r = usb_msc_rx_poll(64, &done)) == 0 && !done)
                    if (plat_ms() - t > UD_WAIT_MS) {
                        r = USB_MSC_GONE;
                        break;
                    }
                if (r != 64)
                    break;
                k--;
            }
            if (r >= 0 && r != 64)
                r = USB_MSC_ERR;
            if (r >= 0)
                r = ud_csw();
        }
        ud.owed = 0;
        if (r == USB_MSC_GONE)
            ud_lost();
        else if (r < 0 && usb_msc_reset() == USB_MSC_GONE)
            ud_lost();
        r = 0;
    }
    ud.mode = 0;
    ud.owed = 0;
    ud.asked = 0;
    return r;
}

static int ud_read_open(uint32_t sector, uint32_t n)
{
    ud_close();
    if (!ud_alive())
        return SD_E_STATE;
    if (sector >= ud.sectors || n > ud.sectors - sector)
        return SD_E_RANGE;
    ud.mode = 1;
    ud.next = sector;
    ud.planned = n != 0;
    ud.left = n;
    return 0;
}

static int ud_stream_fail(int r)           /* a stream's read broken: over (the transport set right first) */
{
    UD_ST(UDS_ERRS);
    if (r == USB_MSC_STALL)
        UD_ST(UDS_STALLS);
    if (r != USB_MSC_GONE)
        UD_ST(UDS_RESETS);
    ud.owed = 0;
    ud.asked = 0;
    ud.mode = 0;
    if (r == USB_MSC_GONE)
        return ud_lost();
    if (usb_msc_reset() == USB_MSC_GONE)
        return ud_lost();
    return SD_E_READ;
}

static int ud_read_next(void *buf, uint32_t wait_us)
{
    uint32_t t0 = UD_TICKS(), done, k;
    int r;
    if (ud.mode != 1)
        return SD_E_STATE;
    if (!ud_alive())
        return SD_E_STATE;
    if (ud.next >= ud.sectors || (ud.planned && !ud.left))
        return SD_E_RANGE;
    if (!ud.owed) {                        /* a command for the next blocks */
        k = ud.planned && ud.left < UD_CHUNK ? ud.left : UD_CHUNK;
        if (k > ud.sectors - ud.next)
            k = ud.sectors - ud.next;
        {
            uint8_t cb[10] = {0x28, 0, 0, 0, 0, 0, 0, (uint8_t)(k >> 8), (uint8_t)k, 0};
            ud_be32(cb + 2, ud.next);
            if ((r = ud_cbw(cb, 10, k * 512u, 1)) < 0)
                return ud_stream_fail(r);
        }
        ud.owed = k;
    }
    if (!ud.asked) {                       /* the block's first packet asked for */
        usb_msc_rx_req(0, 0);              /* (into the host's buffer: the next call's buf may be another) */
        ud.asked = 1;
        ud.t0 = plat_ms();
#if FM1B_UD_PROF
        ud.t0t = UD_TICKS();
#endif
    }
    for (;;) {
        r = usb_msc_rx_poll(64, &done);
        if (r < 0)
            return ud_stream_fail(r);
        if (done)
            break;
        if (UD_TICKS() - t0 >= wait_us * UD_TICKS_PER_US) {
            if (plat_ms() - ud.t0 >= UD_SILENT_MS) {
                ud_stream_fail(USB_MSC_ERR);
                return SD_E_TIMEOUT;
            }
            UD_ST(UDS_BUSY);
            return SD_E_BUSY;
        }
    }
    ud.asked = 0;
#if FM1B_UD_PROF
    UD_MAX(UDS_WAIT, UD_TICKS() - ud.t0t);
#endif
    if (r != 64)
        return ud_stream_fail(USB_MSC_ERR);   /* (a short packet: the drive gave up the command) */
    {
        const uint8_t *pk = usb_msc_rx_buf();
        for (k = 0; k < 64u; k++)
            ((uint8_t *)buf)[k] = pk[k];
    }
    r = usb_msc_rx((uint8_t *)buf + 64, 448, UD_WAIT_MS);
    if (r != 448)
        return ud_stream_fail(r < 0 ? r : USB_MSC_ERR);
    ud.next++;
    if (ud.planned)
        ud.left--;
    UD_ST(UDS_BLOCKS);
    if (!--ud.owed) {                      /* the command's last block: its CSW */
        r = ud_csw();
        if (r) {
            ud.mode = 0;
            r = ud_result(r, SD_E_READ);
            return r;                      /* (the block read; the drive said the command failed: not trusted) */
        }
    }
    UD_MAX(UDS_HOLD, UD_TICKS() - t0);
    return 0;
}

static int ud_write_open(uint32_t sector)
{
    ud_close();
    if (!ud_alive())
        return SD_E_STATE;
    if (sector >= ud.sectors)
        return SD_E_RANGE;
    ud.mode = 2;
    ud.next = sector;
    return 0;
}

static int ud_write_next(const void *buf)  /* a block a WRITE(10), waited for */
{
    int r;
    if (ud.mode != 2)
        return SD_E_STATE;
    if (!ud_alive())
        return SD_E_STATE;
    if (ud.next >= ud.sectors) {
        ud.mode = 0;
        return SD_E_RANGE;
    }
    if (!buf)
        return 0;
    r = ud_result(ud_rw10(0x2A, ud.next, (void *)buf, 1), SD_E_WRITE);
    if (r) {
        ud.mode = 0;
        return r;
    }
    ud.next++;
    return 0;
}

static uint32_t ud_sectors(void) { return ud_alive() ? ud.sectors : 0; }
static int ud_state(void)
{
    ud_alive();
    return ud.state;
}

#if FM1B_SD_PROF
/* a test build's bench (plat_sd_bench with the USB drive selected): a READ(10) of k blocks, each block's packets
 * timed. hw 0: as a stream reads (its first packet asked for and polled, the other seven waited for); hw 2: each
 * block's eight packets waited for into one buffer. o[] as device/sd.c's: 7 the command, 0 the first block's wait,
 * 1 the later blocks' waits (6 their polls), 2 the rest of each block, 4 the CSW, 5 blocks */
static int ud_bench(uint32_t lba, uint32_t k, int hw, uint32_t *o)
{
    static uint8_t blk[512] __attribute__((aligned(4)));
    uint32_t t, b, done, polls;
    int r;
    ud_close();
    if (!ud_alive())
        return SD_E_STATE;
    if (lba >= ud.sectors || k > ud.sectors - lba || !k || k > 0xFFFFu)
        return SD_E_RANGE;
    {
        uint8_t cb[10] = {0x28, 0, 0, 0, 0, 0, 0, (uint8_t)(k >> 8), (uint8_t)k, 0};
        ud_be32(cb + 2, lba);
        t = UD_TICKS();
        r = ud_cbw(cb, 10, k * 512u, 1);
        o[7] += UD_TICKS() - t;
    }
    for (b = 0; b < k && r >= 0; b++) {
        t = UD_TICKS();
        if (hw == 2) {
            r = usb_msc_rx(blk, 512, UD_WAIT_MS);
            o[2] += UD_TICKS() - t;
            r = r == 512 ? 0 : r < 0 ? r : USB_MSC_ERR;
        } else {
            usb_msc_rx_req(0, 0);
            polls = 0;
            while ((r = usb_msc_rx_poll(64, &done)) == 0 && !done) {
                if (UD_TICKS() - t > UD_WAIT_MS * 1000u * UD_TICKS_PER_US) {
                    r = USB_MSC_GONE;
                    break;
                }
                polls++;
            }
            o[b ? 1 : 0] += UD_TICKS() - t;
            if (b)
                o[6] += polls;
            if (r != 64)
                r = r < 0 ? r : USB_MSC_ERR;
            else {
                t = UD_TICKS();
                r = usb_msc_rx(blk + 64, 448, UD_WAIT_MS);
                o[2] += UD_TICKS() - t;
                r = r == 448 ? 0 : r < 0 ? r : USB_MSC_ERR;
            }
        }
        o[5] += r == 0;
    }
    t = UD_TICKS();
    if (r >= 0)
        r = ud_csw();
    o[4] += UD_TICKS() - t;
    if (r)
        return ud_result(r, SD_E_READ);
    return 0;
}

#endif
#if FM1B_UD_PROF
void plat_drive_stats(uint32_t *v)         /* UDS_N values (plat.h) */
{
    for (uint32_t i = 0; i < UDS_N; i++)
        v[i] = ud_st[i];
}
#endif


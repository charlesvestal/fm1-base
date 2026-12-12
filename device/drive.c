/* SPDX-License-Identifier: MPL-2.0 */
/* The card's drive (fm1.toml usb_drive = true: FM1B_USB_DRIVE; plat.h plat_drive_*): plat_sd_* go to the m-card
 * (device/sd.c, its calls named mc_* here: unity.c) or to a USB drive (device/usbdisk.c, ud_*), as the app selected.
 * lib/sd_fs.c (FatFs, plat_sd_start) sits above both. plat_sd_info and disk mode stay the m-card's. */
static uint8_t drv_sel;                    /* PLAT_DRIVE_* */

void plat_drive_select(int drive)
{
    drive = drive == PLAT_DRIVE_USB;
    usb_host_prefer(drive ? UH_DEV_MSC : UH_DEV_MIDI);   /* (a hub's scan: the drive first, or a MIDI device first) */
    if (drive == drv_sel)
        return;
    plat_sd_stop();                        /* the files and the drive let go */
    drv_sel = (uint8_t)drive;
    usb_host_switch((uint32_t)drive);      /* a USB drive: the port a host; the m-card: a device again */
}
int plat_drive(void) { return drv_sel; }
int plat_drive_usb(void) { return usb_msc_ready() != 0; }

int plat_sd_read(uint32_t s, void *b, uint32_t n) { return drv_sel ? ud_read(s, b, n) : mc_sd_read(s, b, n); }
int plat_sd_write(uint32_t s, const void *b, uint32_t n) { return drv_sel ? ud_write(s, b, n) : mc_sd_write(s, b, n); }
int plat_sd_read_open(uint32_t s, uint32_t n) { return drv_sel ? ud_read_open(s, n) : mc_sd_read_open(s, n); }
int plat_sd_read_next(void *b, uint32_t w) { return drv_sel ? ud_read_next(b, w) : mc_sd_read_next(b, w); }
int plat_sd_write_open(uint32_t s) { return drv_sel ? ud_write_open(s) : mc_sd_write_open(s); }
int plat_sd_write_next(const void *b) { return drv_sel ? ud_write_next(b) : mc_sd_write_next(b); }
int plat_sd_close(void) { return drv_sel ? ud_close() : mc_sd_close(); }
uint32_t plat_sd_sectors(void) { return drv_sel ? ud_sectors() : mc_sd_sectors(); }
int plat_sd_state(void) { return drv_sel ? ud_state() : mc_sd_state(); }
static int sd_card_start(void) { return drv_sel ? ud_card_start() : mc_card_start(); }
#if FM1B_SD_PROF
int plat_sd_bench(uint32_t s, uint32_t k, int hw, uint32_t *o) { return drv_sel ? ud_bench(s, k, hw, o) : mc_sd_bench(s, k, hw, o); }
#endif
static void sd_card_stop(void)
{
    if (drv_sel)
        ud_card_stop();
    else
        mc_card_stop();
}

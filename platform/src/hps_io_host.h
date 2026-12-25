#ifndef KV260_HPS_IO_HOST_H
#define KV260_HPS_IO_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

/* Register offsets matching rtl/kv260_hps_io.sv (4 KB AXI4-Lite window) */
#define HPS_REG_STATUS_LO      0x000u
#define HPS_REG_STATUS_HI      0x004u
#define HPS_REG_JOY0           0x008u
#define HPS_REG_JOY1           0x00Cu
#define HPS_REG_JOY2           0x010u
#define HPS_REG_JOY3           0x014u
#define HPS_REG_PS2_KEY        0x018u
#define HPS_REG_MOUSE          0x01Cu
#define HPS_REG_IOCTL_CTRL     0x020u
#define HPS_REG_IOCTL_ADDR     0x024u
#define HPS_REG_IOCTL_DATA     0x028u
#define HPS_REG_IOCTL_WAIT     0x02Cu
#define HPS_REG_SD_LBA_0       0x030u
#define HPS_REG_SD_STATUS      0x034u
#define HPS_REG_SD_ACK         0x038u
#define HPS_REG_SD_LBA_1       0x03Cu
#define HPS_REG_SD_LBA_2       0x040u
#define HPS_REG_SD_LBA_3       0x044u
#define HPS_REG_IMG_SIZE_LO    0x048u
#define HPS_REG_IMG_SIZE_HI    0x04Cu
#define HPS_REG_IMG_MOUNT      0x050u
#define HPS_REG_RTC_LO         0x054u
#define HPS_REG_RTC_HI         0x058u
#define HPS_REG_TIMESTAMP      0x05Cu
#define HPS_REG_JOY_ANALOG_L01 0x060u
#define HPS_REG_JOY_ANALOG_L23 0x064u
#define HPS_REG_JOY_ANALOG_R01 0x068u
#define HPS_REG_JOY_ANALOG_R23 0x06Cu
#define HPS_REG_SPINNER_01     0x070u
#define HPS_REG_SPINNER_23     0x074u
#define HPS_REG_PADDLES        0x078u
#define HPS_REG_LIGHTGUN_XY    0x07Cu
#define HPS_REG_LIGHTGUN_TRIG  0x080u
#define HPS_REG_RUMBLE         0x084u
#define HPS_REG_UART_DATA      0x088u
#define HPS_REG_UART_STATUS    0x08Cu
#define HPS_REG_INFO_BK        0x090u
#define HPS_REG_EXT_CTRL       0x094u
#define HPS_REG_EXT_DATA       0x098u
#define HPS_REG_SD_BUFF_BASE   0x200u
#define HPS_SD_SECTOR_BYTES    512u
#define HPS_MAX_VD_SLOTS       4u

typedef struct {
    uint32_t (*read32)(void *ctx, uint32_t offset);
    void     (*write32)(void *ctx, uint32_t offset, uint32_t value);
    void     *ctx;
} hps_io_reg_ops_t;

typedef struct {
    FILE    *fp;
    uint64_t size_bytes;
    bool     mounted;
    bool     readonly;
    char     path[256];
} hps_io_vd_slot_t;

typedef struct {
    hps_io_reg_ops_t ops;
    hps_io_vd_slot_t slots[HPS_MAX_VD_SLOTS];
    uint8_t          ro_mask;
} hps_io_host_t;

typedef int (*hps_io_sram_read_fn)(void *ctx, uint8_t *buf, size_t max_len, size_t *out_len);

void hps_io_host_init(hps_io_host_t *h, hps_io_reg_ops_t ops);
void hps_io_host_close(hps_io_host_t *h);

/* RTC & Timestamp */
void hps_io_encode_rtc_bcd(const struct tm *tm_val, uint32_t *rtc_lo, uint32_t *rtc_hi);
int  hps_io_feed_rtc(hps_io_host_t *h, time_t now);

/* IOCTL ROM/Asset streaming & boot.rom / boot0..3.rom auto-loader */
int  hps_io_ioctl_stream_buf_ex(hps_io_host_t *h, uint8_t index, const uint8_t *data, size_t len, bool wide);
int  hps_io_ioctl_stream_file_ex(hps_io_host_t *h, uint8_t index, const char *path, bool wide);
int  hps_io_ioctl_stream_buf(hps_io_host_t *h, uint8_t index, const uint8_t *data, size_t len);
int  hps_io_ioctl_stream_file(hps_io_host_t *h, uint8_t index, const char *path);
int  hps_io_autoload_boot_roms(hps_io_host_t *h, const char *root_dir, const char *core_name);

/* Multi-slot Virtual Block Storage (VD=4) */
int  hps_io_mount_slot(hps_io_host_t *h, unsigned slot, const char *path, bool readonly);
int  hps_io_unmount_slot(hps_io_host_t *h, unsigned slot);
void hps_io_notify_mount(hps_io_host_t *h, unsigned slot, uint64_t size_bytes, bool readonly);
int  hps_io_poll_sd(hps_io_host_t *h);

/* 36-bit MiSTer EXT_BUS 4-phase CDC bridge (CD-ROM / hps_ext) */
void hps_io_ext_begin(hps_io_host_t *h, bool fpga);
int  hps_io_ext_xfer(hps_io_host_t *h, uint16_t din, uint16_t *dout);
void hps_io_ext_end(hps_io_host_t *h);

/* Atomic Backup RAM / NVRAM / Memory Card persistence */
int  hps_io_sram_save_atomic(const char *saves_root, const char *core_name,
                             const char *game_name, const uint8_t *data, size_t len);
int  hps_io_sram_restore(hps_io_host_t *h, const char *saves_root, const char *core_name,
                         const char *game_name, uint8_t ioctl_index, size_t *out_bytes);
int  hps_io_poll_backup(hps_io_host_t *h, const char *saves_root, const char *core_name,
                        const char *game_name, hps_io_sram_read_fn read_cb, void *read_ctx);

#endif /* KV260_HPS_IO_HOST_H */

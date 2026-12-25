#include "hps_io_host.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    uint32_t regs[0x100];
    uint8_t  sd_buff[512];
    uint8_t  ioctl_buf[4096];
    size_t   ioctl_pos[4];
    uint8_t  ioctl_idx;
    bool     ioctl_dl;
    uint32_t sd_lba[4];
    uint32_t sd_rd_mask;
    uint32_t sd_wr_mask;
    uint32_t sd_ack_count;
    uint32_t mount_pulses;
    uint32_t bk_dirty;
    uint32_t bk_ack_count;
} mock_hps_t;

static uint32_t mock_rd(void *ctx, uint32_t off) {
    mock_hps_t *m = (mock_hps_t *)ctx;
    if (off >= HPS_REG_SD_BUFF_BASE && off < HPS_REG_SD_BUFF_BASE + 512u) {
        uint32_t b = off - HPS_REG_SD_BUFF_BASE;
        return ((uint32_t)m->sd_buff[b+3] << 24) | ((uint32_t)m->sd_buff[b+2] << 16) |
               ((uint32_t)m->sd_buff[b+1] << 8)  |  (uint32_t)m->sd_buff[b+0];
    }
    switch (off) {
        case HPS_REG_SD_LBA_0: return m->sd_lba[0];
        case HPS_REG_SD_LBA_1: return m->sd_lba[1];
        case HPS_REG_SD_LBA_2: return m->sd_lba[2];
        case HPS_REG_SD_LBA_3: return m->sd_lba[3];
        case HPS_REG_SD_STATUS:
            return (m->sd_wr_mask << 8) | (m->sd_rd_mask << 4) |
                   ((m->sd_wr_mask & 1u) << 1) | (m->sd_rd_mask & 1u);
        case HPS_REG_INFO_BK:
            return (m->bk_dirty << 16);
        default:
            return (off / 4u < 0x100u) ? m->regs[off / 4u] : 0u;
    }
}

static void mock_wr(void *ctx, uint32_t off, uint32_t val) {
    mock_hps_t *m = (mock_hps_t *)ctx;
    if (off >= HPS_REG_SD_BUFF_BASE && off < HPS_REG_SD_BUFF_BASE + 512u) {
        uint32_t b = off - HPS_REG_SD_BUFF_BASE;
        m->sd_buff[b+0] = (uint8_t)(val & 0xFFu);
        m->sd_buff[b+1] = (uint8_t)((val >> 8) & 0xFFu);
        m->sd_buff[b+2] = (uint8_t)((val >> 16) & 0xFFu);
        m->sd_buff[b+3] = (uint8_t)((val >> 24) & 0xFFu);
        return;
    }
    if (off / 4u < 0x100u) m->regs[off / 4u] = val;
    if (off == HPS_REG_IOCTL_CTRL) {
        m->ioctl_dl  = (val & 1u) != 0u;
        m->ioctl_idx = (uint8_t)((val >> 8) & 0xFFu);
    } else if (off == HPS_REG_IOCTL_DATA && m->ioctl_dl) {
        uint8_t idx = m->ioctl_idx & 3u;
        size_t pos = m->ioctl_pos[idx];
        if (pos + 2 <= 1024u) {
            m->ioctl_buf[idx * 1024u + pos + 0] = (uint8_t)(val & 0xFFu);
            m->ioctl_buf[idx * 1024u + pos + 1] = (uint8_t)((val >> 8) & 0xFFu);
            m->ioctl_pos[idx] += 2;
        }
    } else if (off == HPS_REG_IMG_MOUNT) {
        m->mount_pulses |= (val & 0xFu);
    } else if (off == HPS_REG_SD_ACK && val != 0u) {
        m->sd_ack_count++;
        m->sd_rd_mask &= ~val;
        m->sd_wr_mask &= ~val;
    } else if (off == HPS_REG_INFO_BK && (val & 2u)) {
        m->bk_dirty = 0;
        m->bk_ack_count++;
    }
}

static int dummy_sram_reader(void *ctx, uint8_t *buf, size_t max_len, size_t *out_len) {
    (void)ctx;
    assert(max_len >= 64);
    for (size_t i = 0; i < 64; i++) buf[i] = (uint8_t)(0xA0u + i);
    *out_len = 64;
    return 0;
}

int main(void) {
    mock_hps_t m;
    memset(&m, 0, sizeof(m));
    hps_io_host_t h;
    hps_io_reg_ops_t ops = { mock_rd, mock_wr, &m };
    hps_io_host_init(&h, ops);

    /* 1. BCD RTC + Timestamp encoding */
    struct tm t;
    memset(&t, 0, sizeof(t));
    t.tm_year = 126; /* 2026 */
    t.tm_mon  = 11;  /* Dec */
    t.tm_mday = 25;
    t.tm_hour = 14;
    t.tm_min  = 37;
    t.tm_sec  = 59;
    t.tm_wday = 5;   /* Fri */
    uint32_t rlo = 0, rhi = 0;
    hps_io_encode_rtc_bcd(&t, &rlo, &rhi);
    assert(rlo == 0x25143759u);
    assert(rhi == 0x00052612u);
    assert(hps_io_feed_rtc(&h, (time_t)1798180000) == 0);
    assert(m.regs[HPS_REG_TIMESTAMP / 4u] == 1798180000u);
    printf("PASS 1: BCD RTC & Timestamp encoding exact\n");

    /* 2. boot.rom / boot1.rom auto-loader precedence */
    const char *tmp_root = "/tmp/test_hps_io_root";
    assert(system("rm -rf /tmp/test_hps_io_root && mkdir -p /tmp/test_hps_io_root/games/snes /tmp/test_hps_io_root/snes") == 0);
    FILE *f0 = fopen("/tmp/test_hps_io_root/games/snes/boot.rom", "wb");
    assert(f0);
    const uint8_t rom0[4] = { 0x11, 0x22, 0x33, 0x44 };
    assert(fwrite(rom0, 1, 4, f0) == 4);
    fclose(f0);
    FILE *f1 = fopen("/tmp/test_hps_io_root/snes/boot1.rom", "wb");
    assert(f1);
    const uint8_t rom1[4] = { 0xAA, 0xBB, 0xCC, 0xDD };
    assert(fwrite(rom1, 1, 4, f1) == 4);
    fclose(f1);

    int loaded = hps_io_autoload_boot_roms(&h, tmp_root, "snes");
    assert(loaded == 2);
    assert(m.ioctl_pos[0] == 4 && memcmp(&m.ioctl_buf[0], rom0, 4) == 0);
    assert(m.ioctl_pos[1] == 4 && memcmp(&m.ioctl_buf[1024], rom1, 4) == 0);
    printf("PASS 2: boot.rom + boot1.rom auto-loader precedence exact\n");

    /* 3. 4-slot Virtual Block Storage sector read & write round-trip */
    const char *img_path = "/tmp/test_hps_io_root/disk.img";
    FILE *df = fopen(img_path, "wb");
    assert(df);
    uint8_t init_sec[1024];
    for (int i = 0; i < 1024; i++) init_sec[i] = (uint8_t)(i & 0xFF);
    assert(fwrite(init_sec, 1, 1024, df) == 1024);
    fclose(df);

    assert(hps_io_mount_slot(&h, 2, img_path, false) == 0);
    assert((m.mount_pulses & (1u << 2)) != 0u);
    assert(m.regs[HPS_REG_IMG_SIZE_LO / 4u] == 1024u);

    /* Core requests READ of LBA 1 on slot 2 */
    m.sd_lba[2] = 1u;
    m.sd_rd_mask = (1u << 2);
    assert(hps_io_poll_sd(&h) == 1);
    for (int i = 0; i < 512; i++) assert(m.sd_buff[i] == (uint8_t)((512 + i) & 0xFF));

    /* Core modifies buffer and requests WRITE of LBA 0 on slot 2 */
    for (int i = 0; i < 512; i++) m.sd_buff[i] = (uint8_t)(0x5Au ^ (i & 0xFF));
    m.sd_lba[2] = 0u;
    m.sd_wr_mask = (1u << 2);
    assert(hps_io_poll_sd(&h) == 1);

    /* Re-read LBA 0 to confirm persisted to file */
    memset(m.sd_buff, 0, 512);
    m.sd_rd_mask = (1u << 2);
    assert(hps_io_poll_sd(&h) == 1);
    for (int i = 0; i < 512; i++) assert(m.sd_buff[i] == (uint8_t)(0x5Au ^ (i & 0xFF)));
    printf("PASS 3: Multi-slot SD 512-byte sector read/write round-trip exact\n");

    /* 4. Atomic Backup RAM autosave on bk_dirty + restore on boot */
    m.bk_dirty = 1u;
    assert(hps_io_poll_backup(&h, "/tmp/test_hps_io_root/saves", "snes", "chrono",
                              dummy_sram_reader, NULL) == 1);
    assert(m.bk_dirty == 0u && m.bk_ack_count == 1u);
    size_t restored = 0;
    m.ioctl_pos[2] = 0;
    assert(hps_io_sram_restore(&h, "/tmp/test_hps_io_root/saves", "snes", "chrono",
                               2u, &restored) == 0);
    assert(restored == 64u && m.ioctl_pos[2] == 64u);
    for (size_t i = 0; i < 64; i++) assert(m.ioctl_buf[2048 + i] == (uint8_t)(0xA0u + i));
    printf("PASS 4: Atomic SRAM autosave & restore exact\n");

    hps_io_host_close(&h);
    assert(system("rm -rf /tmp/test_hps_io_root") == 0);
    printf("ALL 4/4 test_hps_io_host TESTS PASSED!\n");
    return 0;
}

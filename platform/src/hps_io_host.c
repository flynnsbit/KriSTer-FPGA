#include "hps_io_host.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static inline uint32_t reg_rd(const hps_io_host_t *h, uint32_t off) {
    return h->ops.read32(h->ops.ctx, off);
}

static inline void reg_wr(const hps_io_host_t *h, uint32_t off, uint32_t val) {
    h->ops.write32(h->ops.ctx, off, val);
}

static uint32_t to_bcd(int v) {
    if (v < 0) v = 0;
    if (v > 99) v %= 100;
    return (uint32_t)(((v / 10) << 4) | (v % 10));
}

void hps_io_host_init(hps_io_host_t *h, hps_io_reg_ops_t ops) {
    memset(h, 0, sizeof(*h));
    h->ops = ops;
}

void hps_io_host_close(hps_io_host_t *h) {
    for (unsigned s = 0; s < HPS_MAX_VD_SLOTS; s++) {
        if (h->slots[s].fp) {
            fclose(h->slots[s].fp);
            h->slots[s].fp = NULL;
        }
        h->slots[s].mounted = false;
    }
}

void hps_io_encode_rtc_bcd(const struct tm *tm_val, uint32_t *rtc_lo, uint32_t *rtc_hi) {
    uint32_t sec = to_bcd(tm_val->tm_sec);
    uint32_t min = to_bcd(tm_val->tm_min);
    uint32_t hr  = to_bcd(tm_val->tm_hour);
    uint32_t day = to_bcd(tm_val->tm_mday);
    uint32_t mon = to_bcd(tm_val->tm_mon + 1);
    uint32_t yr  = to_bcd((tm_val->tm_year + 1900) % 100);
    uint32_t dow = to_bcd(tm_val->tm_wday);

    *rtc_lo = (day << 24) | (hr << 16) | (min << 8) | sec;
    *rtc_hi = (dow << 16) | (yr << 8) | mon;
}

int hps_io_feed_rtc(hps_io_host_t *h, time_t now) {
    struct tm tm_buf;
    if (!localtime_r(&now, &tm_buf)) return -1;
    uint32_t lo = 0, hi = 0;
    hps_io_encode_rtc_bcd(&tm_buf, &lo, &hi);
    reg_wr(h, HPS_REG_RTC_LO, lo);
    reg_wr(h, HPS_REG_RTC_HI, hi);
    reg_wr(h, HPS_REG_TIMESTAMP, (uint32_t)now);
    return 0;
}

static int ioctl_wait_ready(hps_io_host_t *h, uint32_t ctrl_idle) {
    unsigned tries = 0;
    /* Poll both bit 0 (core ioctl_wait) and bit 1 (4-phase CDC ioctl_busy) */
    while ((reg_rd(h, HPS_REG_IOCTL_WAIT) & 3u) != 0u) {
        if (++tries > 500000u) {
            reg_wr(h, HPS_REG_IOCTL_CTRL, ctrl_idle);
            return -ETIMEDOUT;
        }
    }
    return 0;
}

int hps_io_ioctl_stream_buf_ex(hps_io_host_t *h, uint8_t index, const uint8_t *data, size_t len, bool wide) {
    if (!h || (!data && len > 0)) return -1;
    uint32_t wide_bit  = wide ? 2u : 0u;
    uint32_t ctrl_dl   = ((uint32_t)index << 8) | wide_bit | 1u;
    uint32_t ctrl_idle = ((uint32_t)index << 8) | wide_bit;

    reg_wr(h, HPS_REG_IOCTL_ADDR, 0u);
    reg_wr(h, HPS_REG_IOCTL_CTRL, ctrl_dl);
    /* Allow ioctl_download 2-FF CDC to settle in core clk_sys before first write */
    (void)reg_rd(h, HPS_REG_IOCTL_CTRL);
    (void)reg_rd(h, HPS_REG_IOCTL_CTRL);

    if (!wide) {
        for (size_t i = 0; i < len; i++) {
            int rc = ioctl_wait_ready(h, ctrl_idle);
            if (rc != 0) return rc;
            reg_wr(h, HPS_REG_IOCTL_DATA, (uint32_t)data[i]);
            /* Settle reads so core ioctl_wait propagates back across 2-FF CDC */
            (void)reg_rd(h, HPS_REG_IOCTL_WAIT);
            (void)reg_rd(h, HPS_REG_IOCTL_WAIT);
            (void)reg_rd(h, HPS_REG_IOCTL_WAIT);
            rc = ioctl_wait_ready(h, ctrl_idle);
            if (rc != 0) return rc;
        }
    } else {
        for (size_t i = 0; i < len; i += 2) {
            int rc = ioctl_wait_ready(h, ctrl_idle);
            if (rc != 0) return rc;
            uint16_t word = (uint16_t)data[i];
            if (i + 1 < len) word |= (uint16_t)((uint16_t)data[i + 1] << 8);
            reg_wr(h, HPS_REG_IOCTL_DATA, (uint32_t)word);
            /* Settle reads so core ioctl_wait propagates back across 2-FF CDC */
            (void)reg_rd(h, HPS_REG_IOCTL_WAIT);
            (void)reg_rd(h, HPS_REG_IOCTL_WAIT);
            (void)reg_rd(h, HPS_REG_IOCTL_WAIT);
            rc = ioctl_wait_ready(h, ctrl_idle);
            if (rc != 0) return rc;
        }
    }

    /* Ensure final byte/word is committed in core clk_sys before dropping ioctl_download */
    (void)ioctl_wait_ready(h, ctrl_idle);
    reg_wr(h, HPS_REG_IOCTL_CTRL, ctrl_idle);
    return 0;
}

int hps_io_ioctl_stream_buf(hps_io_host_t *h, uint8_t index, const uint8_t *data, size_t len) {
    return hps_io_ioctl_stream_buf_ex(h, index, data, len, true);
}

int hps_io_ioctl_stream_file_ex(hps_io_host_t *h, uint8_t index, const char *path, bool wide) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return -ENOENT;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return -EIO; }
    long sz = ftell(fp);
    if (sz < 0) { fclose(fp); return -EIO; }
    rewind(fp);

    uint8_t *buf = NULL;
    if (sz > 0) {
        buf = (uint8_t *)malloc((size_t)sz);
        if (!buf) { fclose(fp); return -ENOMEM; }
        if (fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
            free(buf); fclose(fp); return -EIO;
        }
    }
    fclose(fp);
    int rc = hps_io_ioctl_stream_buf_ex(h, index, buf, (size_t)sz, wide);
    free(buf);
    return rc;
}

int hps_io_ioctl_stream_file(hps_io_host_t *h, uint8_t index, const char *path) {
    return hps_io_ioctl_stream_file_ex(h, index, path, true);
}

static bool file_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool find_boot_rom(const char *root_dir, const char *core_name,
                          const char *fname, char *out, size_t out_sz) {
    snprintf(out, out_sz, "%s/games/%s/%s", root_dir, core_name, fname);
    if (file_exists(out)) return true;
    snprintf(out, out_sz, "%s/%s/%s", root_dir, core_name, fname);
    if (file_exists(out)) return true;
    return false;
}

int hps_io_autoload_boot_roms(hps_io_host_t *h, const char *root_dir, const char *core_name) {
    if (!h || !root_dir || !core_name) return -1;
    int loaded = 0;
    char path[512];

    /* Index 0: boot.rom first, fallback to boot0.rom */
    if (find_boot_rom(root_dir, core_name, "boot.rom", path, sizeof(path)) ||
        find_boot_rom(root_dir, core_name, "boot0.rom", path, sizeof(path))) {
        int rc = hps_io_ioctl_stream_file(h, 0u, path);
        if (rc != 0) return rc;
        loaded++;
    }

    /* Indices 1..3: boot1.rom .. boot3.rom */
    for (uint8_t idx = 1; idx <= 3; idx++) {
        char fname[32];
        snprintf(fname, sizeof(fname), "boot%u.rom", (unsigned)idx);
        if (find_boot_rom(root_dir, core_name, fname, path, sizeof(path))) {
            int rc = hps_io_ioctl_stream_file(h, idx, path);
            if (rc != 0) return rc;
            loaded++;
        }
    }
    return loaded;
}

static uint32_t sd_lba_reg_for_slot(unsigned slot) {
    switch (slot) {
        case 0: return HPS_REG_SD_LBA_0;
        case 1: return HPS_REG_SD_LBA_1;
        case 2: return HPS_REG_SD_LBA_2;
        case 3: return HPS_REG_SD_LBA_3;
        default: return HPS_REG_SD_LBA_0;
    }
}

int hps_io_mount_slot(hps_io_host_t *h, unsigned slot, const char *path, bool readonly) {
    if (!h || slot >= HPS_MAX_VD_SLOTS || !path) return -EINVAL;
    if (h->slots[slot].fp) {
        fclose(h->slots[slot].fp);
        h->slots[slot].fp = NULL;
    }
    FILE *fp = fopen(path, readonly ? "rb" : "r+b");
    if (!fp && !readonly) {
        fp = fopen(path, "rb");
        if (fp) readonly = true;
    }
    if (!fp) return -ENOENT;

    struct stat st;
    if (fstat(fileno(fp), &st) != 0) { fclose(fp); return -EIO; }
    uint64_t sz = (uint64_t)st.st_size;

    h->slots[slot].fp         = fp;
    h->slots[slot].size_bytes = sz;
    h->slots[slot].mounted    = true;
    h->slots[slot].readonly   = readonly;
    snprintf(h->slots[slot].path, sizeof(h->slots[slot].path), "%s", path);

    if (readonly) h->ro_mask |= (uint8_t)(1u << slot);
    else          h->ro_mask &= (uint8_t)~(1u << slot);

    reg_wr(h, HPS_REG_IMG_SIZE_LO, (uint32_t)(sz & 0xFFFFFFFFULL));
    reg_wr(h, HPS_REG_IMG_SIZE_HI, (uint32_t)(sz >> 32));
    reg_wr(h, HPS_REG_IMG_MOUNT, ((uint32_t)h->ro_mask << 4) | (1u << slot));
    return 0;
}

int hps_io_unmount_slot(hps_io_host_t *h, unsigned slot) {
    if (!h || slot >= HPS_MAX_VD_SLOTS) return -EINVAL;
    if (h->slots[slot].fp) {
        fclose(h->slots[slot].fp);
        h->slots[slot].fp = NULL;
    }
    h->slots[slot].mounted    = false;
    h->slots[slot].size_bytes = 0;
    h->slots[slot].readonly   = false;
    h->slots[slot].path[0]    = '\0';
    h->ro_mask &= (uint8_t)~(1u << slot);

    reg_wr(h, HPS_REG_IMG_SIZE_LO, 0u);
    reg_wr(h, HPS_REG_IMG_SIZE_HI, 0u);
    reg_wr(h, HPS_REG_IMG_MOUNT, ((uint32_t)h->ro_mask << 4) | (1u << slot));
    return 0;
}

void hps_io_notify_mount(hps_io_host_t *h, unsigned slot, uint64_t size_bytes, bool readonly) {
    if (!h || slot >= HPS_MAX_VD_SLOTS) return;
    if (readonly) h->ro_mask |= (uint8_t)(1u << slot);
    else          h->ro_mask &= (uint8_t)~(1u << slot);
    reg_wr(h, HPS_REG_IMG_SIZE_LO, (uint32_t)(size_bytes & 0xFFFFFFFFULL));
    reg_wr(h, HPS_REG_IMG_SIZE_HI, (uint32_t)(size_bytes >> 32));
    reg_wr(h, HPS_REG_IMG_MOUNT, ((uint32_t)h->ro_mask << 4) | (1u << slot));
}

void hps_io_ext_begin(hps_io_host_t *h, bool fpga) {
    if (!h) return;
    uint32_t ctrl = 1u | (fpga ? 2u : 0u);
    reg_wr(h, HPS_REG_EXT_CTRL, ctrl);
    /* Dummy reads allow 2-FF CDC ext_enable to settle in core clk_sys before first strobe */
    (void)reg_rd(h, HPS_REG_EXT_CTRL);
    (void)reg_rd(h, HPS_REG_EXT_CTRL);
}

int hps_io_ext_xfer(hps_io_host_t *h, uint16_t din, uint16_t *dout) {
    if (!h) return -EINVAL;
    unsigned tries = 0;
    while ((reg_rd(h, HPS_REG_EXT_CTRL) & 4u) != 0u) {
        if (++tries > 200000u) return -ETIMEDOUT;
    }
    reg_wr(h, HPS_REG_EXT_DATA, (uint32_t)din);
    tries = 0;
    while ((reg_rd(h, HPS_REG_EXT_CTRL) & 4u) != 0u) {
        if (++tries > 200000u) return -ETIMEDOUT;
    }
    uint32_t v = reg_rd(h, HPS_REG_EXT_DATA);
    if (dout) *dout = (uint16_t)(v & 0xFFFFu);
    return 0;
}

void hps_io_ext_end(hps_io_host_t *h) {
    if (!h) return;
    reg_wr(h, HPS_REG_EXT_CTRL, 0u);
    (void)reg_rd(h, HPS_REG_EXT_CTRL);
    (void)reg_rd(h, HPS_REG_EXT_CTRL);
}

int hps_io_poll_sd(hps_io_host_t *h) {
    if (!h) return -EINVAL;
    uint32_t st = reg_rd(h, HPS_REG_SD_STATUS);
    uint32_t rd_mask = (st >> 4) & 0xFu;
    uint32_t wr_mask = (st >> 8) & 0xFu;
    int serviced = 0;

    for (unsigned slot = 0; slot < HPS_MAX_VD_SLOTS; slot++) {
        bool do_rd = ((rd_mask >> slot) & 1u) != 0u;
        bool do_wr = ((wr_mask >> slot) & 1u) != 0u;
        if (!do_rd && !do_wr) continue;

        hps_io_vd_slot_t *s = &h->slots[slot];
        uint32_t lba = reg_rd(h, sd_lba_reg_for_slot(slot));
        uint64_t byte_off = (uint64_t)lba * HPS_SD_SECTOR_BYTES;
        uint8_t sector[HPS_SD_SECTOR_BYTES];

        if (do_rd) {
            memset(sector, 0, sizeof(sector));
            if (s->mounted && s->fp && byte_off < s->size_bytes) {
                if (fseeko(s->fp, (off_t)byte_off, SEEK_SET) == 0) {
                    size_t avail = (size_t)(s->size_bytes - byte_off);
                    if (avail > HPS_SD_SECTOR_BYTES) avail = HPS_SD_SECTOR_BYTES;
                    size_t n = fread(sector, 1, avail, s->fp);
                    (void)n;
                }
            }
            for (unsigned w = 0; w < HPS_SD_SECTOR_BYTES / 4u; w++) {
                uint32_t v = ((uint32_t)sector[w * 4u + 3u] << 24) |
                             ((uint32_t)sector[w * 4u + 2u] << 16) |
                             ((uint32_t)sector[w * 4u + 1u] << 8)  |
                              (uint32_t)sector[w * 4u + 0u];
                reg_wr(h, HPS_REG_SD_BUFF_BASE + w * 4u, v);
            }
            reg_wr(h, HPS_REG_SD_ACK, 1u << slot);
            reg_wr(h, HPS_REG_SD_ACK, 0u);
            serviced++;
        } else if (do_wr) {
            for (unsigned w = 0; w < HPS_SD_SECTOR_BYTES / 4u; w++) {
                uint32_t v = reg_rd(h, HPS_REG_SD_BUFF_BASE + w * 4u);
                sector[w * 4u + 0u] = (uint8_t)(v & 0xFFu);
                sector[w * 4u + 1u] = (uint8_t)((v >> 8) & 0xFFu);
                sector[w * 4u + 2u] = (uint8_t)((v >> 16) & 0xFFu);
                sector[w * 4u + 3u] = (uint8_t)((v >> 24) & 0xFFu);
            }
            if (s->mounted && s->fp && !s->readonly &&
                byte_off + HPS_SD_SECTOR_BYTES <= s->size_bytes) {
                if (fseeko(s->fp, (off_t)byte_off, SEEK_SET) == 0) {
                    size_t n = fwrite(sector, 1, HPS_SD_SECTOR_BYTES, s->fp);
                    (void)n;
                    fflush(s->fp);
                }
            }
            reg_wr(h, HPS_REG_SD_ACK, 1u << slot);
            reg_wr(h, HPS_REG_SD_ACK, 0u);
            serviced++;
        }
    }
    return serviced;
}

static int mkdir_p(const char *path) {
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -errno;
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -errno;
    return 0;
}

int hps_io_sram_save_atomic(const char *saves_root, const char *core_name,
                            const char *game_name, const uint8_t *data, size_t len) {
    if (!saves_root || !core_name || !game_name || (!data && len > 0)) return -EINVAL;
    char dir[512], dst[512], tmp[528];
    snprintf(dir, sizeof(dir), "%s/%s", saves_root, core_name);
    int rc = mkdir_p(dir);
    if (rc != 0) return rc;

    snprintf(dst, sizeof(dst), "%s/%s.sav", dir, game_name);
    snprintf(tmp, sizeof(tmp), "%s.tmp", dst);

    FILE *fp = fopen(tmp, "wb");
    if (!fp) return -errno;
    if (len > 0 && fwrite(data, 1, len, fp) != len) {
        int e = errno;
        fclose(fp);
        unlink(tmp);
        return -e;
    }
    fflush(fp);
    fsync(fileno(fp));
    fclose(fp);

    if (rename(tmp, dst) != 0) {
        int e = errno;
        unlink(tmp);
        return -e;
    }
    return 0;
}

int hps_io_sram_restore(hps_io_host_t *h, const char *saves_root, const char *core_name,
                        const char *game_name, uint8_t ioctl_index, size_t *out_bytes) {
    if (!h || !saves_root || !core_name || !game_name) return -EINVAL;
    char path[512];
    snprintf(path, sizeof(path), "%s/%s/%s.sav", saves_root, core_name, game_name);
    struct stat st;
    if (stat(path, &st) != 0) return -ENOENT;
    int rc = hps_io_ioctl_stream_file(h, ioctl_index, path);
    if (rc == 0 && out_bytes) *out_bytes = (size_t)st.st_size;
    return rc;
}

int hps_io_poll_backup(hps_io_host_t *h, const char *saves_root, const char *core_name,
                       const char *game_name, hps_io_sram_read_fn read_cb, void *read_ctx) {
    if (!h || !read_cb) return -EINVAL;
    uint32_t ib = reg_rd(h, HPS_REG_INFO_BK);
    if (((ib >> 16) & 1u) == 0u) return 0; /* not dirty */

    uint8_t *buf = (uint8_t *)malloc(128u * 1024u);
    if (!buf) return -ENOMEM;
    size_t len = 0;
    int rc = read_cb(read_ctx, buf, 128u * 1024u, &len);
    if (rc == 0) {
        rc = hps_io_sram_save_atomic(saves_root, core_name, game_name, buf, len);
    }
    free(buf);
    if (rc == 0) {
        reg_wr(h, HPS_REG_INFO_BK, 2u); /* pulse bk_save_ack & clear bk_dirty */
        return 1;
    }
    return rc;
}

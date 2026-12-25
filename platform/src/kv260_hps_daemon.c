/*
 * kv260_hps_daemon.c - Standalone MiSTer HPS background service for KV260.
 *
 * Bridges Linux userspace to any kv260_sys_top MiSTer core mapped at 0x80000000:
 *   - Safe MMIO guard: verifies /sys/class/fpga_manager/fpga0/state == "operating"
 *     and GAMMA_STATUS (0x1000) magic 0x47414D00 before touching any registers.
 *   - Feeds live Linux RTC (BCD) + Unix Timestamp into kv260_hps_io v2 every 1 s.
 *   - Polls Linux /dev/input/event* gamepads/keyboards/mice via input_map at 120 Hz
 *     and injects joystick_0..3, dual-analog, ps2_key, ps2_mouse, and reset combo.
 *   - Auto-loads boot.rom / boot0..3.rom from <root>/games/<core>/ before releasing
 *     core reset (when present or requested).
 *   - Services 4-slot .vhd/.img/.dsk block reads/writes, .cue/.bin CD-ROM/CDDA,
 *     and atomic <root>/saves/<core>/<game>.sav SRAM autosave on bk_dirty.
 *   - Supports --dry-run (mock 16 KB register bank) and --once (single live pass).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sound/asound.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "hps_io_host.h"
#include "cdrom_cue.h"
#include "input_map.h"
#include "mister_ini.h"

#define KV260_MMIO_BASE      0x80000000u
#define KV260_MMIO_SIZE      0x4000u     /* 16 KB: 0x0000 HPS, 0x1000 GAMMA, 0x2000 SYS */
#define KV260_REG_GAMMA_STAT 0x100Cu
#define KV260_GAMMA_MAGIC    0x47414D00u
#define KV260_REG_ASCAL_CTRL 0x2010u
#define KV260_REG_ASCAL_MEAS 0x2014u
#define KV260_REG_EMU_DIAG   0x2018u
#define KV260_REG_AXI_ERR    0x201Cu
#define KV260_REG_CORE_FTIME 0x2020u
#define KV260_REG_CORE_FRAMES 0x2024u
#define KV260_REG_AUD_FIFO_DATA 0x2028u
#define KV260_REG_AUD_FIFO_STAT 0x202Cu
#define KV260_REG_AUD_PEAK      0x2030u
#define KV260_REG_HUD_CTRL      0x2034u
#define KV260_REG_LATENCY_0     0x2038u /* [15:0]=last_us, [31:16]=max_us */
#define KV260_REG_LATENCY_1     0x203Cu /* [15:0]=avg_us,  [31:16]=samples */
#define KV260_DEFAULT_SYS_CLK_HZ 50000000u
#define KV260_TELEMETRY_PATH "/run/kv260-core-telemetry.json"

#define DAEMON_MAX_INPUTS    4u

static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

/* ============================================================================
 * MMIO backend (live /dev/mem or --dry-run mock bank)
 * ============================================================================ */
typedef struct {
    bool               dry_run;
    int                mem_fd;
    volatile uint32_t *mmio;
    uint32_t           mock_regs[KV260_MMIO_SIZE / 4u];
} daemon_mmio_t;

static uint32_t mmio_read32(void *ctx, uint32_t offset) {
    daemon_mmio_t *m = (daemon_mmio_t *)ctx;
    if (offset >= KV260_MMIO_SIZE || (offset & 3u) != 0u) return 0u;
    if (m->dry_run) return m->mock_regs[offset >> 2];
    return m->mmio[offset >> 2];
}

static void mmio_write32(void *ctx, uint32_t offset, uint32_t value) {
    daemon_mmio_t *m = (daemon_mmio_t *)ctx;
    if (offset >= KV260_MMIO_SIZE || (offset & 3u) != 0u) return;
    if (m->dry_run) {
        m->mock_regs[offset >> 2] = value;
    } else {
        m->mmio[offset >> 2] = value;
    }
}

static bool fpga_is_operating(const char *state_path) {
    FILE *fp = fopen(state_path, "r");
    if (!fp) return false;
    char buf[64];
    bool ok = false;
    if (fgets(buf, sizeof(buf), fp) != NULL) {
        if (strncmp(buf, "operating", 9) == 0) ok = true;
    }
    fclose(fp);
    return ok;
}

static int daemon_mmio_open(daemon_mmio_t *m, bool dry_run, uint32_t base_addr,
                            const char *fpga_state_path) {
    memset(m, 0, sizeof(*m));
    m->dry_run = dry_run;
    m->mem_fd  = -1;

    if (dry_run) {
        m->mock_regs[KV260_REG_GAMMA_STAT >> 2] = KV260_GAMMA_MAGIC;
        m->mock_regs[KV260_REG_ASCAL_MEAS >> 2] = 0x000E0100u; /* 256x224 */
        m->mock_regs[KV260_REG_EMU_DIAG    >> 2] = 0xA55A5A0Fu;
        m->mock_regs[KV260_REG_AXI_ERR     >> 2] = 0x00000001u;
        m->mock_regs[KV260_REG_CORE_FTIME  >> 2] = 834167u; /* 59.94 Hz @ 50 MHz */
        m->mock_regs[KV260_REG_CORE_FRAMES >> 2] = 120u;
        m->mock_regs[KV260_REG_LATENCY_0   >> 2] = (420u << 16) | 185u;
        m->mock_regs[KV260_REG_LATENCY_1   >> 2] = (12u  << 16) | 210u;
        return 0;
    }

    if (!fpga_is_operating(fpga_state_path)) {
        fprintf(stderr, "kv260-hps-daemon: REFUSING /dev/mem map: %s is not 'operating'\n",
                fpga_state_path);
        return -1;
    }

    m->mem_fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (m->mem_fd < 0) {
        fprintf(stderr, "kv260-hps-daemon: open(/dev/mem) failed: %s\n", strerror(errno));
        return -1;
    }

    void *p = mmap(NULL, KV260_MMIO_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED,
                   m->mem_fd, (off_t)base_addr);
    if (p == MAP_FAILED) {
        fprintf(stderr, "kv260-hps-daemon: mmap(0x%08X) failed: %s\n",
                base_addr, strerror(errno));
        close(m->mem_fd);
        m->mem_fd = -1;
        return -1;
    }
    m->mmio = (volatile uint32_t *)p;

    uint32_t gamma_stat = mmio_read32(m, KV260_REG_GAMMA_STAT);
    if ((gamma_stat & 0xFFFFFF00u) != KV260_GAMMA_MAGIC) {
        fprintf(stderr,
                "kv260-hps-daemon: GAMMA_STATUS magic mismatch (got 0x%08X, expected 0x%08Xxx)\n",
                gamma_stat, KV260_GAMMA_MAGIC >> 8);
        munmap((void *)m->mmio, KV260_MMIO_SIZE);
        m->mmio = NULL;
        close(m->mem_fd);
        m->mem_fd = -1;
        return -1;
    }

    return 0;
}

static void daemon_mmio_close(daemon_mmio_t *m) {
    if (!m->dry_run && m->mmio) {
        munmap((void *)m->mmio, KV260_MMIO_SIZE);
        m->mmio = NULL;
    }
    if (m->mem_fd >= 0) {
        close(m->mem_fd);
        m->mem_fd = -1;
    }
}

/* ============================================================================
 * Evdev input poller (up to 4 players: joy0..3, dual-analog, PS/2 key & mouse)
 * ============================================================================ */
typedef struct {
    int         fd;
    input_map_t map;
    bool        is_keyboard;
    bool        is_mouse;
    uint32_t    raw_mask;
    int8_t      lx, ly, rx, ry;
    uint8_t     mouse_btn;
} daemon_in_slot_t;

typedef struct {
    daemon_in_slot_t slots[DAEMON_MAX_INPUTS];
    unsigned         count;
    bool             ps2_toggle;
    bool             mouse_toggle;
} daemon_inputs_t;

static void daemon_inputs_open(daemon_inputs_t *in, const char *input_dir,
                               const char *config_dir, const char *core_name) {
    memset(in, 0, sizeof(*in));
    for (unsigned i = 0; i < DAEMON_MAX_INPUTS; i++) in->slots[i].fd = -1;

    input_inventory_t inv;
    char maps_dir[320];
    snprintf(maps_dir, sizeof(maps_dir), "%s/inputs", config_dir);
    if (input_inventory_scan(&inv, input_dir, maps_dir) <= 0) return;

    for (int i = 0; i < inv.count && in->count < DAEMON_MAX_INPUTS; i++) {
        const input_device_info_t *d = &inv.devs[i];
        if (!d->is_gamepad && !d->is_keyboard && !d->is_mouse) continue;
        int fd = open(d->path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;

        daemon_in_slot_t *s = &in->slots[in->count++];
        s->fd          = fd;
        s->is_keyboard = d->is_keyboard;
        s->is_mouse    = d->is_mouse;
        input_map_load_for_core(&s->map, config_dir, core_name,
                                d->vendor, d->product, d->is_keyboard, d->name,
                                NULL, 0);
    }
}

static void daemon_inputs_close(daemon_inputs_t *in) {
    for (unsigned i = 0; i < in->count; i++) {
        if (in->slots[i].fd >= 0) {
            close(in->slots[i].fd);
            in->slots[i].fd = -1;
        }
    }
    in->count = 0;
}

static int8_t norm_to_i8(int v) {
    int s = (v * 127) / 1000;
    if (s > 127) s = 127;
    if (s < -127) s = -127;
    return (int8_t)s;
}

static void daemon_inputs_poll(daemon_inputs_t *in, hps_io_host_t *host, uint64_t t_ms) {
    if (in->count == 0) return;

    int8_t lx[4] = {0, 0, 0, 0}, ly[4] = {0, 0, 0, 0};
    int8_t rx[4] = {0, 0, 0, 0}, ry[4] = {0, 0, 0, 0};
    bool reset_triggered = false;

    for (unsigned i = 0; i < in->count; i++) {
        daemon_in_slot_t *s = &in->slots[i];
        if (s->fd < 0) continue;

        struct input_event ev;
        int mdx = 0, mdy = 0;
        bool mouse_dirty = false;

        while (read(s->fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
            if (ev.type == EV_KEY) {
                input_logical_btn_t b = input_map_lookup(&s->map, ev.code);
                if (b < MAP_BTN_COUNT) {
                    if (ev.value) s->raw_mask |= INPUT_BIT(b);
                    else          s->raw_mask &= ~INPUT_BIT(b);
                }
                if (s->is_keyboard && ev.code < 256) {
                    in->ps2_toggle = !in->ps2_toggle;
                    uint32_t ps2 = ((uint32_t)in->ps2_toggle << 10) |
                                   ((ev.value ? 1u : 0u) << 9) |
                                   ((uint32_t)ev.code & 0xFFu);
                    host->ops.write32(host->ops.ctx, HPS_REG_PS2_KEY, ps2);
                }
                if (s->is_mouse) {
                    if (ev.code == BTN_LEFT)   { if (ev.value) s->mouse_btn |= 1u; else s->mouse_btn &= ~1u; mouse_dirty = true; }
                    if (ev.code == BTN_RIGHT)  { if (ev.value) s->mouse_btn |= 2u; else s->mouse_btn &= ~2u; mouse_dirty = true; }
                    if (ev.code == BTN_MIDDLE) { if (ev.value) s->mouse_btn |= 4u; else s->mouse_btn &= ~4u; mouse_dirty = true; }
                }
            } else if (ev.type == EV_ABS) {
                int n = input_normalize_axis(&s->map, ev.value);
                if (ev.code == ABS_X || ev.code == ABS_HAT0X) {
                    s->lx = norm_to_i8(n);
                    int dir = input_axis_to_dir(&s->map, ev.value);
                    s->raw_mask &= ~(INPUT_BIT(MAP_LEFT) | INPUT_BIT(MAP_RIGHT));
                    if (dir < 0) s->raw_mask |= INPUT_BIT(MAP_LEFT);
                    if (dir > 0) s->raw_mask |= INPUT_BIT(MAP_RIGHT);
                } else if (ev.code == ABS_Y || ev.code == ABS_HAT0Y) {
                    s->ly = norm_to_i8(n);
                    int dir = input_axis_to_dir(&s->map, ev.value);
                    s->raw_mask &= ~(INPUT_BIT(MAP_UP) | INPUT_BIT(MAP_DOWN));
                    if (dir < 0) s->raw_mask |= INPUT_BIT(MAP_UP);
                    if (dir > 0) s->raw_mask |= INPUT_BIT(MAP_DOWN);
                } else if (ev.code == ABS_RX) {
                    s->rx = norm_to_i8(n);
                } else if (ev.code == ABS_RY) {
                    s->ry = norm_to_i8(n);
                }
            } else if (ev.type == EV_REL && s->is_mouse) {
                if (ev.code == REL_X) { mdx += ev.value; mouse_dirty = true; }
                if (ev.code == REL_Y) { mdy -= ev.value; mouse_dirty = true; }
            }
        }

        if (mouse_dirty) {
            if (mdx > 127) mdx = 127;
            if (mdx < -128) mdx = -128;
            if (mdy > 127) mdy = 127;
            if (mdy < -128) mdy = -128;
            in->mouse_toggle = !in->mouse_toggle;
            uint32_t mword = ((uint32_t)in->mouse_toggle << 24) |
                             (((uint32_t)(uint8_t)(int8_t)mdy) << 16) |
                             (((uint32_t)(uint8_t)(int8_t)mdx) << 8) |
                             (uint32_t)(s->mouse_btn & 0x07u);
            host->ops.write32(host->ops.ctx, HPS_REG_MOUSE, mword);
        }

        uint32_t eff = input_apply_turbo(s->raw_mask, s->map.turbo_mask, s->map.turbo_hz, t_ms);
        static const uint32_t joy_regs[4] = {
            HPS_REG_JOY0, HPS_REG_JOY1, HPS_REG_JOY2, HPS_REG_JOY3
        };
        host->ops.write32(host->ops.ctx, joy_regs[i], eff);

        lx[i] = s->lx; ly[i] = s->ly;
        rx[i] = s->rx; ry[i] = s->ry;

        if (input_check_reset_combo(s->raw_mask, s->map.reset_combo)) {
            reset_triggered = true;
        }
    }

    uint32_t l01 = ((uint32_t)(uint8_t)ly[1] << 24) | ((uint32_t)(uint8_t)lx[1] << 16) |
                   ((uint32_t)(uint8_t)ly[0] << 8)  |  (uint32_t)(uint8_t)lx[0];
    uint32_t l23 = ((uint32_t)(uint8_t)ly[3] << 24) | ((uint32_t)(uint8_t)lx[3] << 16) |
                   ((uint32_t)(uint8_t)ly[2] << 8)  |  (uint32_t)(uint8_t)lx[2];
    uint32_t r01 = ((uint32_t)(uint8_t)ry[1] << 24) | ((uint32_t)(uint8_t)rx[1] << 16) |
                   ((uint32_t)(uint8_t)ry[0] << 8)  |  (uint32_t)(uint8_t)rx[0];
    uint32_t r23 = ((uint32_t)(uint8_t)ry[3] << 24) | ((uint32_t)(uint8_t)rx[3] << 16) |
                   ((uint32_t)(uint8_t)ry[2] << 8)  |  (uint32_t)(uint8_t)rx[2];
    host->ops.write32(host->ops.ctx, HPS_REG_JOY_ANALOG_L01, l01);
    host->ops.write32(host->ops.ctx, HPS_REG_JOY_ANALOG_L23, l23);
    host->ops.write32(host->ops.ctx, HPS_REG_JOY_ANALOG_R01, r01);
    host->ops.write32(host->ops.ctx, HPS_REG_JOY_ANALOG_R23, r23);

    if (reset_triggered) {
        uint32_t st = host->ops.read32(host->ops.ctx, HPS_REG_STATUS_LO);
        host->ops.write32(host->ops.ctx, HPS_REG_STATUS_LO, st | 1u);
        usleep(5000);
        host->ops.write32(host->ops.ctx, HPS_REG_STATUS_LO, st & ~1u);
    }
}

/* Default SRAM read callback reads current 512-byte SD sector buffer window */
static int daemon_sram_read_cb(void *ctx, uint8_t *buf, size_t max_len, size_t *out_len) {
    hps_io_host_t *h = (hps_io_host_t *)ctx;
    size_t n = max_len < HPS_SD_SECTOR_BYTES ? max_len : HPS_SD_SECTOR_BYTES;
    for (size_t i = 0; i < n; i += 4u) {
        uint32_t w = h->ops.read32(h->ops.ctx, HPS_REG_SD_BUFF_BASE + (uint32_t)i);
        for (size_t b = 0; b < 4u && (i + b) < n; b++) {
            buf[i + b] = (uint8_t)((w >> (b * 8u)) & 0xFFu);
        }
    }
    *out_len = n;
    return 0;
}


/* ============================================================================
 * Low-latency 48 kHz stereo S16_LE ALSA DPDMA audio bridge (/dev/snd/pcmC0D0p)
 * Drains kv260_sys_top's 2048-frame URAM PCM FIFO (0x2028/0x202C) via raw
 * Linux kernel ioctls (zero libasound dependency).
 * ============================================================================ */
#define ALSA_PERIOD_FRAMES 256u
#define ALSA_PERIODS       4u
#define ALSA_BUFFER_FRAMES (ALSA_PERIOD_FRAMES * ALSA_PERIODS)

typedef struct {
    volatile bool  run;
    bool           started;
    daemon_mmio_t *mmio;
    pthread_t      tid;
    uint64_t       frames_written;
    uint32_t       xruns;
} daemon_alsa_t;

static void alsa_mask_set(struct snd_mask *m, unsigned int bit) {
    m->bits[bit / 32u] |= (1u << (bit % 32u));
}

static void alsa_interval_set(struct snd_interval *iv, unsigned int val) {
    iv->min = val; iv->max = val; iv->openmin = 0; iv->openmax = 0; iv->integer = 1; iv->empty = 0;
}

static int daemon_alsa_open_pcm(void) {
    int fd = open("/dev/snd/pcmC0D0p", O_RDWR);
    if (fd < 0) return -1;

    struct snd_pcm_hw_params hp;
    memset(&hp, 0, sizeof(hp));
    for (int i = 0; i <= SNDRV_PCM_HW_PARAM_LAST_MASK - SNDRV_PCM_HW_PARAM_FIRST_MASK; i++)
        memset(hp.masks[i].bits, 0xFF, sizeof(hp.masks[i].bits));
    for (int i = 0; i <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; i++) {
        hp.intervals[i].min = 0;
        hp.intervals[i].max = ~0u;
    }
    hp.rmask = ~0u;
    hp.cmask = 0;

    memset(&hp.masks[SNDRV_PCM_HW_PARAM_ACCESS - SNDRV_PCM_HW_PARAM_FIRST_MASK], 0, sizeof(struct snd_mask));
    alsa_mask_set(&hp.masks[SNDRV_PCM_HW_PARAM_ACCESS - SNDRV_PCM_HW_PARAM_FIRST_MASK], SNDRV_PCM_ACCESS_RW_INTERLEAVED);
    memset(&hp.masks[SNDRV_PCM_HW_PARAM_FORMAT - SNDRV_PCM_HW_PARAM_FIRST_MASK], 0, sizeof(struct snd_mask));
    alsa_mask_set(&hp.masks[SNDRV_PCM_HW_PARAM_FORMAT - SNDRV_PCM_HW_PARAM_FIRST_MASK], SNDRV_PCM_FORMAT_S16_LE);
    alsa_interval_set(&hp.intervals[SNDRV_PCM_HW_PARAM_CHANNELS - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL], 2u);
    alsa_interval_set(&hp.intervals[SNDRV_PCM_HW_PARAM_RATE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL], 48000u);
    alsa_interval_set(&hp.intervals[SNDRV_PCM_HW_PARAM_PERIOD_SIZE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL], ALSA_PERIOD_FRAMES);
    alsa_interval_set(&hp.intervals[SNDRV_PCM_HW_PARAM_PERIODS - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL], ALSA_PERIODS);

    if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &hp) < 0) { close(fd); return -1; }

    struct snd_pcm_sw_params sp;
    memset(&sp, 0, sizeof(sp));
    sp.tstamp_mode       = SNDRV_PCM_TSTAMP_NONE;
    sp.period_step       = 1;
    sp.avail_min         = ALSA_PERIOD_FRAMES;
    sp.start_threshold   = ALSA_PERIOD_FRAMES * 2u;
    sp.stop_threshold    = ALSA_BUFFER_FRAMES;
    sp.boundary          = ALSA_BUFFER_FRAMES * 1024u;
    if (ioctl(fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sp) < 0) { close(fd); return -1; }
    if (ioctl(fd, SNDRV_PCM_IOCTL_PREPARE) < 0) { close(fd); return -1; }
    return fd;
}

static void *daemon_alsa_thread(void *arg) {
    daemon_alsa_t *ctx = (daemon_alsa_t *)arg;
    struct sched_param sp = { .sched_priority = 40 };
    (void)pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);

    int fd = daemon_alsa_open_pcm();
    if (fd < 0) return NULL;

    /* Clear PL PCM FIFO before streaming */
    mmio_write32(ctx->mmio, KV260_REG_AUD_FIFO_STAT, 1u);

    uint32_t buf[ALSA_PERIOD_FRAMES];
    uint32_t last_sample = 0u;
    while (ctx->run) {
        uint32_t filled = 0u;
        while (filled < ALSA_PERIOD_FRAMES && ctx->run) {
            uint32_t stat = mmio_read32(ctx->mmio, KV260_REG_AUD_FIFO_STAT);
            uint32_t avail = stat & 0xFFFu;
            if (avail == 0u) {
                usleep(1000);
                continue;
            }
            uint32_t take = ALSA_PERIOD_FRAMES - filled;
            if (take > avail) take = avail;
            for (uint32_t i = 0; i < take; i++) {
                uint32_t w = mmio_read32(ctx->mmio, KV260_REG_AUD_FIFO_DATA);
                buf[filled++] = w;
                last_sample = w;
            }
        }
        if (!ctx->run) break;
        while (filled < ALSA_PERIOD_FRAMES) buf[filled++] = last_sample;

        struct snd_xferi x;
        memset(&x, 0, sizeof(x));
        x.buf    = buf;
        x.frames = ALSA_PERIOD_FRAMES;
        if (ioctl(fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) < 0) {
            if (errno == EPIPE || errno == ESTRPIPE) {
                ctx->xruns++;
                (void)ioctl(fd, SNDRV_PCM_IOCTL_PREPARE);
            } else {
                usleep(2000);
            }
        } else {
            ctx->frames_written += ALSA_PERIOD_FRAMES;
        }
    }
    (void)ioctl(fd, SNDRV_PCM_IOCTL_DROP);
    close(fd);
    return NULL;
}

static void write_telemetry_json(const char *path, const char *core_name,
                                 uint32_t ascal_meas, uint32_t ftime,
                                 uint32_t frames, double core_fps,
                                 uint32_t axi_err, uint32_t lat0, uint32_t lat1) {
    if (!path || !path[0]) return;
    char tmp[320];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *fp = fopen(tmp, "w");
    if (!fp) return;
    unsigned mw = ascal_meas & 0xFFFu;
    unsigned mh = (ascal_meas >> 12) & 0xFFFu;
    unsigned lat_last = lat0 & 0xFFFFu;
    unsigned lat_max  = (lat0 >> 16) & 0xFFFFu;
    unsigned lat_avg  = lat1 & 0xFFFFu;
    unsigned lat_cnt  = (lat1 >> 16) & 0xFFFFu;
    fprintf(fp,
            "{\"core\":\"%s\",\"core_fps\":%.2f,\"core_ftime_cycles\":%u,"
            "\"core_frames\":%u,\"core_res\":\"%ux%u\",\"axi_err\":%u,"
            "\"latency_us\":%u,\"latency_avg_us\":%u,\"latency_max_us\":%u,\"latency_samples\":%u}\n",
            core_name, core_fps, ftime, frames, mw, mh, axi_err,
            lat_last, lat_avg, lat_max, lat_cnt);
    fclose(fp);
    (void)rename(tmp, path);
}

static void usage(const char *prog) {
    fprintf(stderr,
            "Usage: %s [options]\n"
            "  --core <name>         Core name (default: template)\n"
            "  --base <hex>          AXI-Lite MMIO base (default: 0x80000000)\n"
            "  --sys-clk-hz <hz>     PL clk_sys Hz for FPS calc (default: 50000000)\n"
            "  --filter <0|1|2>      ASCAL filter: 0=Nearest, 1=Sharp-Bilinear, 2=Bilinear\n"
            "  --telemetry <path>    Live telemetry JSON path (default: /run/kv260-core-telemetry.json)\n"
            "  --game <name>         Game name for SRAM saves (default: default)\n"
            "  --root <dir>          MiSTer root dir (default: /media/fat)\n"
            "  --ini <path>          MiSTer.ini path (default: <root>/MiSTer.ini)\n"
            "  --input-dir <dir>     Linux evdev dir (default: /dev/input)\n"
            "  --slot0..3 <path>     Mount virtual disk image in slot 0..3\n"
            "  --cdrom <path.cue>    Open .cue/.bin CD-ROM/CDDA image\n"
            "  --autoload            Auto-load boot.rom / boot0..3.rom before release\n"
            "  --dry-run             Use mock 16 KB MMIO bank (no /dev/mem)\n"
            "  --once                Run one full service pass and exit\n"
            "  --verbose             Print detailed register/telemetry output\n",
            prog);
}

int main(int argc, char **argv) {
    const char *core_name  = "template";
    const char *game_name  = "default";
    const char *root_dir   = "/media/fat";
    const char *ini_path   = NULL;
    const char *input_dir  = "/dev/input";
    const char *cdrom_path = NULL;
    const char *slot_paths[HPS_MAX_VD_SLOTS] = { NULL, NULL, NULL, NULL };
    uint32_t mmio_base = KV260_MMIO_BASE;
    uint32_t sys_clk_hz = KV260_DEFAULT_SYS_CLK_HZ;
    int filter_mode = -1;
    const char *telemetry_path = NULL;
    bool dry_run  = false;
    bool once     = false;
    bool autoload = false;
    bool verbose  = false;
    bool no_audio = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--core") == 0 && i + 1 < argc) {
            core_name = argv[++i];
        } else if (strcmp(argv[i], "--base") == 0 && i + 1 < argc) {
            mmio_base = (uint32_t)strtoul(argv[++i], NULL, 0);
        } else if (strcmp(argv[i], "--sys-clk-hz") == 0 && i + 1 < argc) {
            sys_clk_hz = (uint32_t)strtoul(argv[++i], NULL, 0);
            if (sys_clk_hz == 0) sys_clk_hz = KV260_DEFAULT_SYS_CLK_HZ;
        } else if (strcmp(argv[i], "--filter") == 0 && i + 1 < argc) {
            filter_mode = atoi(argv[++i]) & 3;
        } else if (strcmp(argv[i], "--telemetry") == 0 && i + 1 < argc) {
            telemetry_path = argv[++i];
        } else if (strcmp(argv[i], "--game") == 0 && i + 1 < argc) {
            game_name = argv[++i];
        } else if (strcmp(argv[i], "--root") == 0 && i + 1 < argc) {
            root_dir = argv[++i];
        } else if (strcmp(argv[i], "--ini") == 0 && i + 1 < argc) {
            ini_path = argv[++i];
        } else if (strcmp(argv[i], "--input-dir") == 0 && i + 1 < argc) {
            input_dir = argv[++i];
        } else if (strcmp(argv[i], "--cdrom") == 0 && i + 1 < argc) {
            cdrom_path = argv[++i];
        } else if (strncmp(argv[i], "--slot", 6) == 0 && argv[i][6] >= '0' &&
                   argv[i][6] <= '3' && argv[i][7] == '\0' && i + 1 < argc) {
            int slot = argv[i][6] - '0'; slot_paths[slot] = argv[++i];
        } else if (strcmp(argv[i], "--autoload") == 0) {
            autoload = true;
        } else if (strcmp(argv[i], "--dry-run") == 0) {
            dry_run = true;
        } else if (strcmp(argv[i], "--once") == 0) {
            once = true;
        } else if (strcmp(argv[i], "--verbose") == 0) {
            verbose = true;
        } else if (strcmp(argv[i], "--no-audio") == 0) {
            no_audio = true;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            usage(argv[0]);
            return 2;
        }
    }

    signal(SIGINT,  on_signal);
    signal(SIGTERM, on_signal);

    /* Load MiSTer.ini (non-fatal if absent) */
    mister_ini_t ini;
    mister_ini_init(&ini);
    char ini_buf[320];
    if (!ini_path) {
        snprintf(ini_buf, sizeof(ini_buf), "%s/MiSTer.ini", root_dir);
        ini_path = ini_buf;
    }
    int ini_loaded = (mister_ini_load(&ini, ini_path) == 0);

    /* Open MMIO safely */
    daemon_mmio_t mmio;
    if (!telemetry_path && !dry_run) telemetry_path = KV260_TELEMETRY_PATH;
    if (daemon_mmio_open(&mmio, dry_run, mmio_base,
                         "/sys/class/fpga_manager/fpga0/state") != 0) {
        return 1;
    }

    hps_io_host_t host;
    hps_io_reg_ops_t ops = { mmio_read32, mmio_write32, &mmio };
    hps_io_host_init(&host, ops);

    /* Optional ASCAL filter_mode configuration (ASCAL_CTRL[5:4]) */
    if (filter_mode >= 0) {
        uint32_t ac = mmio_read32(&mmio, KV260_REG_ASCAL_CTRL);
        ac = (ac & ~0x30u) | (((uint32_t)filter_mode & 3u) << 4);
        mmio_write32(&mmio, KV260_REG_ASCAL_CTRL, ac);
    }

    /* Optional boot.rom / boot0..3.rom auto-loader */
    int boot_roms_loaded = 0;
    if (autoload) {
        uint32_t st = mmio_read32(&mmio, HPS_REG_STATUS_LO);
        mmio_write32(&mmio, HPS_REG_STATUS_LO, st | 1u); /* hold core reset */
        boot_roms_loaded = hps_io_autoload_boot_roms(&host, root_dir, core_name);
        mmio_write32(&mmio, HPS_REG_STATUS_LO, st & ~1u); /* release reset */
    }

    /* Mount any requested virtual disk slots */
    unsigned slots_mounted = 0;
    for (unsigned s = 0; s < HPS_MAX_VD_SLOTS; s++) {
        if (slot_paths[s]) {
            if (hps_io_mount_slot(&host, s, slot_paths[s], false) == 0) {
                slots_mounted++;
            } else {
                fprintf(stderr, "kv260-hps-daemon: failed to mount slot %u: %s\n",
                        s, slot_paths[s]);
            }
        }
    }

    /* Open optional .cue/.bin CD-ROM/CDDA image */
    cdrom_cue_t cd;
    bool cd_open = false;
    if (cdrom_path) {
        if (cdrom_cue_open(&cd, cdrom_path) == 0) {
            cd_open = true;
        } else {
            fprintf(stderr, "kv260-hps-daemon: failed to open cue: %s\n", cdrom_path);
        }
    }

    /* Open evdev input devices */
    char config_dir[320], saves_dir[320];
    snprintf(config_dir, sizeof(config_dir), "%s/config", root_dir);
    snprintf(saves_dir,  sizeof(saves_dir),  "%s/saves",  root_dir);

    daemon_inputs_t inputs;
    daemon_inputs_open(&inputs, input_dir, config_dir, core_name);

    /* Start live 48 kHz ALSA DPDMA audio bridge thread if live & /dev/snd/pcmC0D0p present */
    daemon_alsa_t alsa;
    memset(&alsa, 0, sizeof(alsa));
    if (!dry_run && !once && !no_audio && access("/dev/snd/pcmC0D0p", R_OK | W_OK) == 0) {
        alsa.run  = true;
        alsa.mmio = &mmio;
        if (pthread_create(&alsa.tid, NULL, daemon_alsa_thread, &alsa) == 0) {
            alsa.started = true;
        }
    }

    /* Main 120 Hz service loop (or single pass with --once / --dry-run) */
    uint64_t last_rtc_ms = 0;
    int sd_ops_total = 0;
    int bk_saves_total = 0;

    do {
        uint64_t t_ms = now_ms();

        /* 1 Hz live Linux RTC + Timestamp injection & Core-FPS telemetry snapshot */
        if (last_rtc_ms == 0 || (t_ms - last_rtc_ms) >= 1000ULL) {
            hps_io_feed_rtc(&host, time(NULL));
            if (telemetry_path) {
                uint32_t meas_now   = mmio_read32(&mmio, KV260_REG_ASCAL_MEAS);
                uint32_t ftime_now  = mmio_read32(&mmio, KV260_REG_CORE_FTIME);
                uint32_t frames_now = mmio_read32(&mmio, KV260_REG_CORE_FRAMES);
                uint32_t aerr_now   = mmio_read32(&mmio, KV260_REG_AXI_ERR);
                double fps_now = (ftime_now > 0u) ? ((double)sys_clk_hz / (double)ftime_now) : 0.0;
                uint32_t lat0_now   = mmio_read32(&mmio, KV260_REG_LATENCY_0);
                uint32_t lat1_now   = mmio_read32(&mmio, KV260_REG_LATENCY_1);
                write_telemetry_json(telemetry_path, core_name, meas_now, ftime_now,
                                     frames_now, fps_now, aerr_now, lat0_now, lat1_now);
            }
            last_rtc_ms = t_ms;
        }

        /* 120 Hz evdev input polling */
        daemon_inputs_poll(&inputs, &host, t_ms);

        /* Virtual SD block R/W service */
        int sd_rc = hps_io_poll_sd(&host);
        if (sd_rc > 0) sd_ops_total += sd_rc;

        /* Atomic SRAM autosave service */
        int bk_rc = hps_io_poll_backup(&host, saves_dir, core_name, game_name,
                                       daemon_sram_read_cb, &host);
        if (bk_rc > 0) bk_saves_total += bk_rc;

        if (once) break;
        usleep(8333); /* ~120 Hz */
    } while (!g_stop);

    /* Read final live status & print summary */
    uint32_t gamma_stat = mmio_read32(&mmio, KV260_REG_GAMMA_STAT);
    uint32_t ascal_meas = mmio_read32(&mmio, KV260_REG_ASCAL_MEAS);
    uint32_t emu_diag   = mmio_read32(&mmio, KV260_REG_EMU_DIAG);
    uint32_t axi_err    = mmio_read32(&mmio, KV260_REG_AXI_ERR);
    uint32_t core_ftime = mmio_read32(&mmio, KV260_REG_CORE_FTIME);
    uint32_t core_frms  = mmio_read32(&mmio, KV260_REG_CORE_FRAMES);
    double   core_fps   = (core_ftime > 0u) ? ((double)sys_clk_hz / (double)core_ftime) : 0.0;
    uint32_t rtc_lo     = mmio_read32(&mmio, HPS_REG_RTC_LO);
    uint32_t rtc_hi     = mmio_read32(&mmio, HPS_REG_RTC_HI);
    uint32_t ts_reg     = mmio_read32(&mmio, HPS_REG_TIMESTAMP);

    if (once || dry_run || verbose) {
        printf("kv260-hps-daemon: mode=%s core=%s ini=%d inputs=%u slots=%u boot_roms=%d "
               "cd_tracks=%u sd_ops=%d bk_saves=%d\n",
               dry_run ? "dry-run" : "live", core_name, ini_loaded, inputs.count,
               slots_mounted, boot_roms_loaded, cd_open ? cd.num_tracks : 0u,
               sd_ops_total, bk_saves_total);
        printf("  GAMMA_STATUS=0x%08X ASCAL_MEAS=0x%08X (%ux%u) EMU_DIAG=0x%08X AXI_ERR=0x%08X\n",
               gamma_stat, ascal_meas, ascal_meas & 0xFFFu, (ascal_meas >> 12) & 0xFFFu,
               emu_diag, axi_err);
        printf("  CORE_FTIME=%u CORE_FRAMES=%u CORE_FPS=%.2f Hz\n",
               core_ftime, core_frms, core_fps);
        printf("  RTC_LO=0x%08X RTC_HI=0x%08X TIMESTAMP=0x%08X\n",
               rtc_lo, rtc_hi, ts_reg);
    }

    if (alsa.started) {
        alsa.run = false;
        pthread_join(alsa.tid, NULL);
    }
    daemon_inputs_close(&inputs);
    if (cd_open) cdrom_cue_close(&cd);
    hps_io_host_close(&host);
    daemon_mmio_close(&mmio);
    return 0;
}

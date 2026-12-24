/*
 * dirtfox_kv260_loader.c - Kria KV260 PS Linux bring-up, ROM loader,
 * PS DisplayPort PL Live Video switcher, and dual-cabinet USB/HID gamepad bridge.
 *
 * Dual-cabinet mapping:
 *   js0 -> Cabinet 0 (left screen,  CAB_ID=1)
 *   js1 -> Cabinet 1 (right screen, CAB_ID=2)
 *
 * RTL btn bit layout (kv260_dirtfox_cab -> ns2_controls):
 *   [0] Right   [1] Left     [2] Down (Gear Up)  [3] Up (Gear Down)
 *   [4] B1 Accel [5] B2 Brake [6] B3 Gear Up     [7] Start
 *   [8] Coin    [9] Service  [10] B4 Gear Down
 * RTL analog_in layout:
 *   [7:0]  stick1 X (signed int8: -127 left .. 0 center .. +127 right)
 *   [15:8] stick1 Y (signed int8)
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <termios.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <linux/joystick.h>
#include <pthread.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sound/asound.h>
#include "../platform/src/core_osd.h"
#include "../platform/src/savestate.h"

/* PL AXI4-Lite control registers (M_AXI_HPM0_LPD) */
#define CTRL_BASE_PHYS      0x80000000UL
#define CTRL_MAP_SIZE       0x1000UL

#define REG_CTRL            (0x00 / 4)
#define REG_STATUS          (0x04 / 4)
#define REG_DL_ADDR         (0x08 / 4)
#define REG_DL_DATA         (0x0C / 4)
#define REG_CAB0_BTN        (0x10 / 4)
#define REG_CAB0_ANALOG     (0x14 / 4)
#define REG_CAB0_DSW        (0x18 / 4)
#define REG_CAB1_BTN        (0x20 / 4)
#define REG_CAB1_ANALOG     (0x24 / 4)
#define REG_CAB1_DSW        (0x28 / 4)

/* ZynqMP PS system registers */
#define CRL_APB_PHYS        0xFF5E0000UL
#define CRL_PL0_REF_CTRL    (0x0C0 / 4)
#define CRL_PL1_REF_CTRL    (0x0C4 / 4)

#define LPD_SLCR_AFI_PHYS   0xFF419000UL
#define AFIFM2_PHYS         0xFD380000UL
#define AFIFM3_PHYS         0xFD390000UL
#define AFIFM4_PHYS         0xFD3A0000UL
#define AFIFM5_PHYS         0xFD3B0000UL
#define AFIFM_RDCTRL        (0x00 / 4)
#define AFIFM_WRCTRL        (0x14 / 4)

/* ZynqMP DisplayPort Subsystem (zynqmp_dpsub) */
#define V_BLEND_PHYS        0xFD4AA000UL
#define AV_BUF_PHYS         0xFD4AB000UL

#define V_BLEND_SET_GLOBAL_ALPHA   (0x00C / 4)
#define V_BLEND_OUTPUT_VID_FMT     (0x014 / 4)
#define V_BLEND_LAYER0_CTRL        (0x018 / 4)
#define V_BLEND_LAYER1_CTRL        (0x01C / 4)
#define V_BLEND_IN1CSC_COEFF0      (0x044 / 4)
#define V_BLEND_IN1CSC_OFFSET0     (0x068 / 4)
#define V_BLEND_IN2CSC_COEFF0      (0x080 / 4)
#define V_BLEND_IN2CSC_OFFSET0     (0x0A4 / 4)

#define AV_BUF_OUTPUT              (0x070 / 4)
#define AV_BUF_CLK_SRC             (0x120 / 4)
#define AV_BUF_SRST_REG            (0x124 / 4)
#define AV_BUF_LIVE_VID_SF0        (0x218 / 4)
#define AV_BUF_LIVE_VID_CONFIG     (0x224 / 4)

/* ZynqMP DisplayPort TX + audio mixer (live audio from PL, 48 kHz stereo) */
#define DP_PHYS                    0xFD4A0000UL
#define DP_AUD_MIXER_PHYS          0xFD4AC000UL
#define DP_MAIN_STREAM_MISC0       (0x1A4 / 4)
#define DP_TX_AUDIO_CONTROL        (0x300 / 4)
#define DP_TX_AUDIO_CHANNELS       (0x304 / 4)
#define AUD_MIXER_VOLUME           (0x000 / 4)
#define AUD_MIXER_META_DATA        (0x004 / 4)
#define AUD_CH_STATUS0             (0x008 / 4)
#define AUD_SOFT_RESET             (0xC00 / 4)
#define AV_BUF_AUD1_MASK           0x30u   /* [5:4]: 0=PL live, 1=mem, 2=pattern, 3=disabled */
#define REG_CRT_CTRL        (0x6C / 4)
#define REG_AUDIO_CTRL             (0x48 / 4)
#define REG_AUDIO_PEAK             (0x4C / 4)
#define REG_AUDIO_STATUS           (0x50 / 4)
#define REG_AUDIO_FIFO_DATA        (0x54 / 4)
#define REG_AUDIO_FIFO_STAT        (0x58 / 4)

static volatile bool g_run = true;
static FILE *g_log = NULL;

static void on_sig(int s) { (void)s; g_run = false; }

static void df_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    fflush(stdout);
    if (g_log) {
        va_start(ap, fmt);
        vfprintf(g_log, fmt, ap);
        va_end(ap);
        fflush(g_log);
    }
}

static volatile uint32_t *map_page(int memfd, uint64_t phys) {
    void *p = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, memfd, (off_t)phys);
    if (p == MAP_FAILED) {
        df_log("ERROR: mmap(0x%08llx) failed: %s\n", (unsigned long long)phys, strerror(errno));
        return NULL;
    }
    return (volatile uint32_t *)p;
}

static int configure_ps_for_pl(int memfd) {
    volatile uint32_t *crl = map_page(memfd, CRL_APB_PHYS);
    if (!crl) return -1;
    uint32_t pl0 = crl[CRL_PL0_REF_CTRL];
    uint32_t pl1 = crl[CRL_PL1_REF_CTRL];
    df_log("CRL_APB: PL0_REF_CTRL=0x%08x PL1_REF_CTRL=0x%08x\n", pl0, pl1);
    if ((pl1 & (1u << 24)) == 0) {
        uint32_t div0 = (pl1 >> 8) & 0x3Fu;
        uint32_t new_pl1 = (div0 == 0) ? 0x01010F00u : (pl1 | (1u << 24));
        crl[CRL_PL1_REF_CTRL] = new_pl1;
        usleep(1000);
        df_log("CRL_APB: enabled PL1_REF_CTRL=0x%08x (readback=0x%08x)\n",
               new_pl1, crl[CRL_PL1_REF_CTRL]);
    }
    munmap((void *)crl, 0x1000);

    volatile uint32_t *lpd_afi = map_page(memfd, LPD_SLCR_AFI_PHYS);
    if (!lpd_afi) return -1;
    uint32_t afi_fs = lpd_afi[0];
    uint32_t new_afi_fs = afi_fs & ~(3u << 8);
    if (new_afi_fs != afi_fs) lpd_afi[0] = new_afi_fs;
    df_log("LPD_SLCR.AFI_FS: 0x%08x -> 0x%08x\n", afi_fs, lpd_afi[0]);
    munmap((void *)lpd_afi, 0x1000);

    const uint64_t afifm_bases[4] = { AFIFM2_PHYS, AFIFM3_PHYS, AFIFM4_PHYS, AFIFM5_PHYS };
    for (int i = 0; i < 4; i++) {
        volatile uint32_t *fm = map_page(memfd, afifm_bases[i]);
        if (!fm) return -1;
        uint32_t rd = fm[AFIFM_RDCTRL];
        uint32_t wr = fm[AFIFM_WRCTRL];
        fm[AFIFM_RDCTRL] = (rd & ~3u) | 1u;
        fm[AFIFM_WRCTRL] = (wr & ~3u) | 1u;
        df_log("AFIFM%d (HP%d): RD=0x%08x->0x%08x WR=0x%08x->0x%08x\n",
               i + 2, i, rd, fm[AFIFM_RDCTRL], wr, fm[AFIFM_WRCTRL]);
        munmap((void *)fm, 0x1000);
    }

    usleep(10000);
    return 0;
}

typedef struct {
    bool active;
    volatile uint32_t *blend;
    volatile uint32_t *avbuf;
    uint32_t av_output;
    uint32_t av_clk_src;
    uint32_t av_live_cfg;
    uint32_t av_live_sf[3];
    uint32_t bl_alpha;
    uint32_t bl_out_fmt;
    uint32_t bl_l0_ctrl;
    uint32_t bl_l1_ctrl;
    uint32_t bl_in1_coeff[9];
    uint32_t bl_in1_off[3];
    uint32_t bl_in2_coeff[9];
    uint32_t bl_in2_off[3];
} dp_live_state_t;

static int dp_enable_live_video(int memfd, dp_live_state_t *s) {
    memset(s, 0, sizeof(*s));
    s->blend = map_page(memfd, V_BLEND_PHYS);
    s->avbuf = map_page(memfd, AV_BUF_PHYS);
    if (!s->blend || !s->avbuf) return -1;

    s->av_output   = s->avbuf[AV_BUF_OUTPUT];
    s->av_clk_src  = s->avbuf[AV_BUF_CLK_SRC];
    s->av_live_cfg = s->avbuf[AV_BUF_LIVE_VID_CONFIG];
    for (int i = 0; i < 3; i++) s->av_live_sf[i] = s->avbuf[AV_BUF_LIVE_VID_SF0 + i];

    s->bl_alpha   = s->blend[V_BLEND_SET_GLOBAL_ALPHA];
    s->bl_out_fmt = s->blend[V_BLEND_OUTPUT_VID_FMT];
    s->bl_l0_ctrl = s->blend[V_BLEND_LAYER0_CTRL];
    s->bl_l1_ctrl = s->blend[V_BLEND_LAYER1_CTRL];
    for (int i = 0; i < 9; i++) s->bl_in1_coeff[i] = s->blend[V_BLEND_IN1CSC_COEFF0 + i];
    for (int i = 0; i < 3; i++) s->bl_in1_off[i]   = s->blend[V_BLEND_IN1CSC_OFFSET0 + i];
    for (int i = 0; i < 9; i++) s->bl_in2_coeff[i] = s->blend[V_BLEND_IN2CSC_COEFF0 + i];
    for (int i = 0; i < 3; i++) s->bl_in2_off[i]   = s->blend[V_BLEND_IN2CSC_OFFSET0 + i];

    df_log("DP pre-switch: AV_OUT=0x%08x CLK_SRC=0x%08x BL_ALPHA=0x%08x L0=0x%08x L1=0x%08x\n",
           s->av_output, s->av_clk_src, s->bl_alpha, s->bl_l0_ctrl, s->bl_l1_ctrl);

    s->avbuf[AV_BUF_SRST_REG] = 0x2u;
    s->avbuf[AV_BUF_CLK_SRC]  = 0x2u;
    s->avbuf[AV_BUF_LIVE_VID_CONFIG] = 0x1u;
    for (int i = 0; i < 3; i++) s->avbuf[AV_BUF_LIVE_VID_SF0 + i] = 0x10101u;
    s->avbuf[AV_BUF_OUTPUT] = 0x10u; /* VID1/2=PL live, AUD1=Memory (ALSA DPDMA) */

    s->blend[V_BLEND_OUTPUT_VID_FMT]   = 0x0u;
    s->blend[V_BLEND_LAYER0_CTRL]      = 0x2u;
    s->blend[V_BLEND_LAYER1_CTRL]      = 0x0u;
    s->blend[V_BLEND_SET_GLOBAL_ALPHA] = 0x1u;
    static const uint32_t id_csc[9] = { 0x1000, 0, 0,  0, 0x1000, 0,  0, 0, 0x1000 };
    for (int i = 0; i < 9; i++) {
        s->blend[V_BLEND_IN1CSC_COEFF0 + i] = id_csc[i];
        s->blend[V_BLEND_IN2CSC_COEFF0 + i] = 0;
    }
    for (int i = 0; i < 3; i++) {
        s->blend[V_BLEND_IN1CSC_OFFSET0 + i] = 0;
        s->blend[V_BLEND_IN2CSC_OFFSET0 + i] = 0;
    }

    usleep(1000);
    s->avbuf[AV_BUF_SRST_REG] = 0x0u;
    s->active = true;
    df_log("DP switched to PL Live Video (AV_OUT=0x%08x CLK_SRC=0x%08x)\n",
           s->avbuf[AV_BUF_OUTPUT], s->avbuf[AV_BUF_CLK_SRC]);
    return 0;
}

static void dp_restore_fb(dp_live_state_t *s) {
    if (!s->active) return;
    s->avbuf[AV_BUF_SRST_REG] = 0x2u;
    s->avbuf[AV_BUF_CLK_SRC]  = s->av_clk_src;
    s->avbuf[AV_BUF_LIVE_VID_CONFIG] = s->av_live_cfg;
    for (int i = 0; i < 3; i++) s->avbuf[AV_BUF_LIVE_VID_SF0 + i] = s->av_live_sf[i];
    s->avbuf[AV_BUF_OUTPUT] = s->av_output;

    s->blend[V_BLEND_OUTPUT_VID_FMT]   = s->bl_out_fmt;
    s->blend[V_BLEND_LAYER0_CTRL]      = s->bl_l0_ctrl;
    s->blend[V_BLEND_LAYER1_CTRL]      = s->bl_l1_ctrl;
    s->blend[V_BLEND_SET_GLOBAL_ALPHA] = s->bl_alpha;
    for (int i = 0; i < 9; i++) {
        s->blend[V_BLEND_IN1CSC_COEFF0 + i] = s->bl_in1_coeff[i];
        s->blend[V_BLEND_IN2CSC_COEFF0 + i] = s->bl_in2_coeff[i];
    }
    for (int i = 0; i < 3; i++) {
        s->blend[V_BLEND_IN1CSC_OFFSET0 + i] = s->bl_in1_off[i];
        s->blend[V_BLEND_IN2CSC_OFFSET0 + i] = s->bl_in2_off[i];
    }
    usleep(1000);
    s->avbuf[AV_BUF_SRST_REG] = 0x0u;
    munmap((void *)s->blend, 0x1000);
    munmap((void *)s->avbuf, 0x1000);
    s->active = false;
    df_log("DP restored to fb0.\n");
}

/* Low-latency ALSA DPDMA playback thread draining the PL 2048-frame 48 kHz
 * stereo S16_LE PCM FIFO (kv260_dp_audio: 0x54 DATA, 0x58 STATUS) directly to
 * /dev/snd/pcmC0D0p (zynqmp_dp_audio). Uses raw Linux ALSA ioctls (zero libasound). */
#define ALSA_PERIOD_FRAMES  256u
#define ALSA_PERIODS        4u
#define ALSA_BUFFER_FRAMES  (ALSA_PERIOD_FRAMES * ALSA_PERIODS)

typedef struct {
    volatile bool run;
    bool started;
    volatile uint32_t *regs;
    uint32_t audio_ctrl_init;
    pthread_t tid;
    uint64_t frames_written;
    uint32_t xruns;
} alsa_audio_ctx_t;

static void alsa_mask_set(struct snd_mask *m, unsigned int bit) {
    m->bits[bit / 32] |= (1u << (bit % 32));
}

static void alsa_interval_set(struct snd_interval *i, unsigned int val) {
    i->min = val; i->max = val; i->openmin = 0; i->openmax = 0; i->integer = 1; i->empty = 0;
}

static int alsa_open_pcm(void) {
    int fd = open("/dev/snd/pcmC0D0p", O_RDWR);
    if (fd < 0) {
        df_log("WARNING: open /dev/snd/pcmC0D0p failed: %s\n", strerror(errno));
        return -1;
    }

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

    alsa_interval_set(&hp.intervals[SNDRV_PCM_HW_PARAM_CHANNELS - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL], 2);
    alsa_interval_set(&hp.intervals[SNDRV_PCM_HW_PARAM_RATE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL], 48000);
    alsa_interval_set(&hp.intervals[SNDRV_PCM_HW_PARAM_PERIOD_SIZE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL], ALSA_PERIOD_FRAMES);
    alsa_interval_set(&hp.intervals[SNDRV_PCM_HW_PARAM_PERIODS - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL], ALSA_PERIODS);

    if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &hp) < 0) {
        df_log("WARNING: ALSA HW_PARAMS failed: %s\n", strerror(errno));
        close(fd);
        return -1;
    }

    struct snd_pcm_sw_params sp;
    memset(&sp, 0, sizeof(sp));
    sp.tstamp_mode = SNDRV_PCM_TSTAMP_NONE;
    sp.period_step = 1;
    sp.avail_min = ALSA_PERIOD_FRAMES;
    sp.start_threshold = ALSA_PERIOD_FRAMES * 2u;
    sp.stop_threshold = ALSA_BUFFER_FRAMES;
    sp.silence_threshold = 0;
    sp.silence_size = 0;
    sp.boundary = ALSA_BUFFER_FRAMES * 1024u;
    if (ioctl(fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sp) < 0) {
        df_log("WARNING: ALSA SW_PARAMS failed: %s\n", strerror(errno));
        close(fd);
        return -1;
    }
    if (ioctl(fd, SNDRV_PCM_IOCTL_PREPARE) < 0) {
        df_log("WARNING: ALSA PREPARE failed: %s\n", strerror(errno));
        close(fd);
        return -1;
    }
    return fd;
}

static void *alsa_audio_thread(void *arg) {
    alsa_audio_ctx_t *ctx = (alsa_audio_ctx_t *)arg;
    struct sched_param sp_rt;
    sp_rt.sched_priority = 20;
    (void)pthread_setschedparam(pthread_self(), SCHED_RR, &sp_rt);

    int fd = alsa_open_pcm();
    if (fd < 0) return NULL;

    /* Reset PL PCM FIFO cleanly so playback starts fresh with minimal latency */
    ctx->regs[REG_AUDIO_CTRL] = ctx->audio_ctrl_init | (1u << 5);
    df_log("ALSA pcmC0D0p streaming PL 48 kHz stereo PCM FIFO (%u-frame period, %u periods, ctrl=0x%x)\n",
           ALSA_PERIOD_FRAMES, ALSA_PERIODS, ctx->audio_ctrl_init);

    uint32_t buf[ALSA_PERIOD_FRAMES];
    while (ctx->run) {
        uint32_t st = ctx->regs[REG_AUDIO_FIFO_STAT];
        uint32_t cnt = st & 0xFFFu;
        if (cnt < ALSA_PERIOD_FRAMES) {
            usleep(1000);
            continue;
        }
        /* Gentle 1-frame slip if PL 48.0005 kHz drifts ahead of PS 48.0000 kHz */
        if (cnt > 768u) {
            (void)ctx->regs[REG_AUDIO_FIFO_DATA];
        }
        for (uint32_t i = 0; i < ALSA_PERIOD_FRAMES; i++) {
            buf[i] = ctx->regs[REG_AUDIO_FIFO_DATA];
        }

        uint32_t off = 0;
        while (off < ALSA_PERIOD_FRAMES && ctx->run) {
            struct snd_xferi x;
            x.result = 0;
            x.buf = &buf[off];
            x.frames = ALSA_PERIOD_FRAMES - off;
            if (ioctl(fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) < 0) {
                if (errno == EPIPE || errno == ESTRPIPE) {
                    ctx->xruns++;
                    ioctl(fd, SNDRV_PCM_IOCTL_PREPARE);
                    continue;
                }
                if (errno == EINTR) continue;
                df_log("WARNING: ALSA WRITEI_FRAMES error: %s\n", strerror(errno));
                ctx->run = false;
                break;
            }
            if (x.result > 0) {
                off += (uint32_t)x.result;
                ctx->frames_written += (uint64_t)x.result;
            }
        }
    }

    ioctl(fd, SNDRV_PCM_IOCTL_DROP);
    close(fd);
    return NULL;
}

static int alsa_audio_start(alsa_audio_ctx_t *ctx, volatile uint32_t *regs, uint32_t audio_ctrl_val) {
    memset(ctx, 0, sizeof(*ctx));
    ctx->regs = regs;
    ctx->audio_ctrl_init = audio_ctrl_val;
    ctx->run = true;
    if (pthread_create(&ctx->tid, NULL, alsa_audio_thread, ctx) != 0) {
        df_log("WARNING: failed to start ALSA audio thread\n");
        ctx->run = false;
        return -1;
    }
    ctx->started = true;
    return 0;
}

static void alsa_audio_stop(alsa_audio_ctx_t *ctx) {
    if (!ctx->started) return;
    ctx->run = false;
    pthread_join(ctx->tid, NULL);
    ctx->started = false;
    uint32_t st = ctx->regs[REG_AUDIO_FIFO_STAT];
    df_log("ALSA audio stopped: frames=%llu xruns=%u pl_fifo_ovf=%u\n",
           (unsigned long long)ctx->frames_written, ctx->xruns, (st >> 16) & 0xFFu);
}

static int stream_rom(volatile uint32_t *regs, const char *rom_path) {
    uint32_t st = 0;
    for (int tries = 0; tries < 50; tries++) {
        st = regs[REG_STATUS];
        if (st & 1u) break;
        usleep(10000);
    }
    df_log("Pre-load STATUS=0x%08x (pll_locked=%u, cfg_ok=%u, dl_wait=%u)\n",
           st, st & 1u, (st >> 1) & 1u, (st >> 2) & 1u);
    if ((st & 1u) == 0) {
        df_log("ERROR: PL MMCM not locked or AXI control slave unreachable! Aborting ROM load.\n");
        return -1;
    }

    FILE *f = fopen(rom_path, "rb");
    if (!f) { perror("fopen rom"); return -1; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = malloc((size_t)sz);
    if (!buf) { fclose(f); return -1; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) { free(buf); fclose(f); return -1; }
    fclose(f);

    df_log("Streaming %s (%ld bytes) into KV260 PL...\n", rom_path, sz);
    regs[REG_CTRL] = (1u << 0) | (1u << 2);
    for (long addr = 0; addr + 1 < sz; addr += 2) {
        unsigned guard = 0;
        while (regs[REG_STATUS] & (1u << 2)) {
            if (++guard > 2000000u) {
                df_log("ERROR: dl_wait timeout at addr=0x%lx STATUS=0x%08x\n", addr, regs[REG_STATUS]);
                free(buf);
                return -1;
            }
        }
        uint16_t word = (uint16_t)buf[addr] | ((uint16_t)buf[addr + 1] << 8);
        regs[REG_DL_ADDR] = (uint32_t)addr;
        regs[REG_DL_DATA] = (uint32_t)word;
    }
    regs[REG_CTRL] = (1u << 3);
    free(buf);

    usleep(150000);
    uint32_t st1 = regs[REG_STATUS];
    usleep(100000);
    uint32_t st2 = regs[REG_STATUS];
    df_log("ROM loaded. STATUS=0x%08x -> 0x%08x (pll_locked=%u, cfg_ok=%u, cab0_fc=%u->%u, cab1_fc=%u->%u)\n",
           st1, st2, st2 & 1u, (st2 >> 1) & 1u,
           (st1 >> 8) & 0xFFu, (st2 >> 8) & 0xFFu,
           (st1 >> 16) & 0xFFu, (st2 >> 16) & 0xFFu);
    return 0;
}


/* Automatically provision Cabinet 1 (right screen) as CAR TYPE = 2 YELLOW in
 * Dirt Fox's 8 KB NVRAM so Cab 0 (1 RED) and Cab 1 (2 YELLOW) link head-to-head
 * over the in-FPGA C139 ring on every cold boot without manual Test Menu setup.
 */
static void pulse_cab1_btn(volatile uint32_t *regs, uint32_t mask, useconds_t hold_us, useconds_t gap_us) {
    regs[REG_CAB1_BTN] = mask;
    usleep(hold_us);
    regs[REG_CAB1_BTN] = 0;
    usleep(gap_us);
}

static void auto_configure_cab1_car2(volatile uint32_t *regs) {
    df_log("Auto-configuring Cab 1 NVRAM -> CAR TYPE 2 YELLOW (2P linked head-to-head)...\n");
    regs[REG_CAB0_DSW] = 0xFF;
    regs[REG_CAB1_DSW] = 0xFF;
    regs[REG_CAB0_BTN] = 0;
    regs[REG_CAB1_BTN] = 0;

    /* Wait for both cabinets to finish POST & initialize default NVRAM */
    usleep(7500000);

    /* Open Namco System 2 GAME OPTIONS on Cab 1 ONLY (active-low bit 7 = Test Switch) */
    regs[REG_CAB1_DSW] = 0x7F;
    usleep(1200000);

    /* Cursor starts on RANK; Left (0x02) x2 -> ATTRACT -> CAR TYPE */
    pulse_cab1_btn(regs, 0x02, 120000, 250000);
    pulse_cab1_btn(regs, 0x02, 120000, 250000);

    /* GearUp (0x40) x1 -> CAR TYPE: 1 RED -> 2 YELLOW */
    pulse_cab1_btn(regs, 0x40, 120000, 250000);

    /* Exit Test Mode -> saves Cab 1 NVRAM and returns to normal mode */
    regs[REG_CAB1_DSW] = 0xFF;
    usleep(400000);

    /* Soft-reset both cabinets in lockstep (NVRAM retains Cab 0=1 RED, Cab 1=2 YELLOW) */
    regs[REG_CTRL] = (1u << 3) | (1u << 0);
    usleep(100000);
    regs[REG_CTRL] = (1u << 3);
    df_log("Cab 1 NVRAM provisioned (Cab 0 = 1 RED, Cab 1 = 2 YELLOW, C139 link enabled).\n");
}

typedef struct {
    const char *dev;
    int fd;
    uint32_t btn;
    int8_t stick_x;   /* signed -127..+127 for ns2_controls stick1[7:0] */
    int8_t stick_y;
} cab_pad_t;

static void try_open_pad(cab_pad_t *p, int cab_idx) {
    if (p->fd >= 0) return;
    p->fd = open(p->dev, O_RDONLY | O_NONBLOCK);
    if (p->fd >= 0) {
        char name[128] = "unknown";
        ioctl(p->fd, JSIOCGNAME(sizeof(name)), name);
        df_log("Cab %d controller connected: %s (%s)\n", cab_idx, p->dev, name);
    }
}

static void poll_pad(cab_pad_t *p, int cab_idx) {
    if (p->fd < 0) return;
    struct js_event ev;
    ssize_t n;
    while ((n = read(p->fd, &ev, sizeof(ev))) == (ssize_t)sizeof(ev)) {
        ev.type &= ~JS_EVENT_INIT;
        if (ev.type == JS_EVENT_AXIS) {
            if (ev.number == 0) {
                /* Left stick X -> signed int8 steering */
                int v = ev.value / 258;
                if (v < -127) v = -127;
                if (v > 127)  v = 127;
                p->stick_x = (int8_t)v;
            } else if (ev.number == 1) {
                int v = ev.value / 258;
                if (v < -127) v = -127;
                if (v > 127)  v = 127;
                p->stick_y = (int8_t)v;
            } else if (ev.number == 5) {
                /* Right trigger -> Accel (btn[4]) */
                if (ev.value > -16000) p->btn |= (1u << 4);
                else                   p->btn &= ~(1u << 4);
            } else if (ev.number == 2) {
                /* Left trigger -> Brake (btn[5]) */
                if (ev.value > -16000) p->btn |= (1u << 5);
                else                   p->btn &= ~(1u << 5);
            } else if (ev.number == 6) {
                /* D-pad X -> Right (bit 0) / Left (bit 1) */
                p->btn &= ~((1u << 0) | (1u << 1));
                if (ev.value > 8000)       p->btn |= (1u << 0);
                else if (ev.value < -8000) p->btn |= (1u << 1);
            } else if (ev.number == 7) {
                /* D-pad Y -> Down/Gear Up (bit 2) / Up/Gear Down (bit 3) */
                p->btn &= ~((1u << 2) | (1u << 3));
                if (ev.value > 8000)       p->btn |= (1u << 2);
                else if (ev.value < -8000) p->btn |= (1u << 3);
            }
        } else if (ev.type == JS_EVENT_BUTTON) {
            uint32_t mask = 0;
            if (ev.number == 0)      mask = (1u << 4);   /* A / Cross  -> Accel */
            else if (ev.number == 1) mask = (1u << 5);   /* B / Circle -> Brake */
            else if (ev.number == 2 || ev.number == 5) mask = (1u << 6);  /* X / RB -> Gear Up */
            else if (ev.number == 3 || ev.number == 4) mask = (1u << 10); /* Y / LB -> Gear Down */
            else if (ev.number == 7) mask = (1u << 7);   /* Start  -> Start */
            else if (ev.number == 6) mask = (1u << 8);   /* Select -> Coin */
            else if (ev.number == 8) mask = (1u << 9);   /* Guide  -> Service */
            if (ev.value) p->btn |= mask; else p->btn &= ~mask;
        }
    }
    if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
        df_log("Cab %d controller disconnected (%s)\n", cab_idx, p->dev);
        close(p->fd);
        p->fd = -1;
        p->btn = 0;
        p->stick_x = 0;
        p->stick_y = 0;
    }
}


/* Restore factory PS AXI widths (128-bit HP0..HP3) so z86_pc can run after Dirt Fox exits. */
static void restore_ps_axi_widths(int memfd) {
    volatile uint32_t *lpd_afi = map_page(memfd, LPD_SLCR_AFI_PHYS);
    if (lpd_afi) {
        uint32_t v = lpd_afi[0];
        lpd_afi[0] = (v & ~(3u << 8)) | (2u << 8);
        df_log("exit: LPD_SLCR.AFI_FS: 0x%08x -> 0x%08x\n", v, lpd_afi[0]);
        munmap((void *)lpd_afi, 0x1000);
    }
    const uint64_t afifm_bases[4] = { AFIFM2_PHYS, AFIFM3_PHYS, AFIFM4_PHYS, AFIFM5_PHYS };
    for (int i = 0; i < 4; i++) {
        volatile uint32_t *fm = map_page(memfd, afifm_bases[i]);
        if (!fm) continue;
        fm[AFIFM_RDCTRL] = (fm[AFIFM_RDCTRL] & ~3u);
        fm[AFIFM_WRCTRL] = (fm[AFIFM_WRCTRL] & ~3u);
        df_log("exit: AFIFM%d RD=0x%08x WR=0x%08x\n", i + 2, fm[AFIFM_RDCTRL], fm[AFIFM_WRCTRL]);
        munmap((void *)fm, 0x1000);
    }
}

static pid_t start_netd(const char *peers, const char *listen_port, const char *room, bool hw_ring) {
    const char *candidates[] = {
        "/opt/dirtfox-kv260/dirtfox-kv260-netd",
        "/usr/local/bin/dirtfox-kv260-netd",
        "./dirtfox-kv260-netd",
        "dirtfox-kv260-netd",
        NULL
    };
    const char *bin = candidates[3];
    for (int i = 0; i < 3; i++) {
        if (access(candidates[i], X_OK) == 0) { bin = candidates[i]; break; }
    }
    pid_t pid = fork();
    if (pid == 0) {
        const char *mode_flag = hw_ring ? "--ring" : "--vring";
        if (peers && *peers)
            execlp(bin, bin, mode_flag, "--listen-port", listen_port, "--room", room, "--peers", peers, (char *)NULL);
        else
            execlp(bin, bin, mode_flag, "--listen-port", listen_port, "--room", room, (char *)NULL);
        perror("exec dirtfox-kv260-netd");
        _exit(127);
    }
    if (pid > 0) {
        df_log("Started dirtfox-kv260-netd (pid=%d, mode=%s, listen=%s, peers=%s)\n",
               (int)pid, hw_ring ? "ring" : "vring", listen_port, (peers && *peers) ? peers : "local-2p");
    }
    return pid;
}

static volatile sig_atomic_t g_osd_toggle_sig = 0;
static void on_usr1(int sig) { (void)sig; g_osd_toggle_sig = 1; }

typedef struct {
    uint32_t magic;
    uint32_t audio_ctrl;
    uint32_t cab0_dsw;
    uint32_t cab1_dsw;
    uint32_t status_snap;
} dirtfox_kss_payload_t;

typedef struct {
    core_osd_t osd;
    int sel;
    int slot;
    uint32_t *audio_ctrl;
    uint32_t crt_ctrl;
    volatile uint32_t *regs;
    char msg[40];
} df_osd_ui_t;

static void df_osd_render(df_osd_ui_t *ui) {
    core_osd_clear(&ui->osd);
    core_osd_puts(&ui->osd, 0, 2, "KV260 MiSTer  -  DIRT FOX DUAL OSD", OSD_ATTR_CYAN);
    core_osd_puts(&ui->osd, 1, 2, "------------------------------------", OSD_ATTR_DIM);

    uint32_t ac = *ui->audio_ctrl;
    const char *amode = (ac & 2u) ? "Mute All" : (ac & 1u) ? "Blended Stereo" : "Split (L=C0 R=C1)";
    kss_slot_info_t slots[KSS_MAX_SLOTS];
    kss_list_slots("", "dirtfox", slots);

    core_osd_printf(&ui->osd, 3, 2, OSD_ATTR_WHITE, "Audio Mode   : %-19s", amode);
    core_osd_printf(&ui->osd, 4, 2, OSD_ATTR_WHITE, "Cab 0 (Left) : %-19s", (ac & 8u)  ? "Muted" : "On");
    core_osd_printf(&ui->osd, 5, 2, OSD_ATTR_WHITE, "Cab 1 (Right): %-19s", (ac & 16u) ? "Muted" : "On");
    core_osd_printf(&ui->osd, 6, 2, OSD_ATTR_WHITE, "Test Tones   : %-19s", (ac & 4u)  ? "On (1kHz/500Hz)" : "Off");
    static const char *snames[4] = { "Off", "25%", "50%", "75%" };
    static const char *mnames[4] = { "Off", "Aperture Grille", "Slot Mask", "Dot Triad" };
    core_osd_printf(&ui->osd, 7, 2, OSD_ATTR_CYAN,  "CRT Scanlines: %-19s", snames[ui->crt_ctrl & 3u]);
    core_osd_printf(&ui->osd, 8, 2, OSD_ATTR_CYAN,  "CRT Mask     : %-19s", mnames[(ui->crt_ctrl >> 2) & 3u]);
    core_osd_printf(&ui->osd, 9, 2, OSD_ATTR_WHITE, "State Slot   : Slot %d [%s]", ui->slot, slots[ui->slot].valid ? "Saved" : "Empty");
    core_osd_printf(&ui->osd,10, 2, OSD_ATTR_GREEN, "Save / Load  : Slot %d (.kss)", ui->slot);
    core_osd_puts  (&ui->osd,11, 2, "Reset Both Cabinets", OSD_ATTR_AMBER);
    core_osd_puts  (&ui->osd,12, 2, "Return to MiSTer Menu", OSD_ATTR_AMBER);

    if (ui->msg[0]) core_osd_puts(&ui->osd, 13, 2, ui->msg, OSD_ATTR_GREEN);
    core_osd_puts(&ui->osd, 14, 2, "Up/Dn: Move  Enter: Toggle/Run", OSD_ATTR_DIM);
    core_osd_puts(&ui->osd, 15, 2, "F12 / Guide / Esc: Close OSD", OSD_ATTR_DIM);

    core_osd_set_highlight(&ui->osd, 3 + ui->sel, true);
    core_osd_flush(&ui->osd);
}

static void df_osd_activate(df_osd_ui_t *ui) {
    uint32_t ac = *ui->audio_ctrl;
    ui->msg[0] = '\0';
    switch (ui->sel) {
    case 0:
        if (ac & 2u)      ac = (ac & ~3u);
        else if (ac & 1u) ac = (ac & ~3u) | 2u;
        else              ac = (ac & ~3u) | 1u;
        *ui->audio_ctrl = ac;
        ui->regs[REG_AUDIO_CTRL] = ac;
        snprintf(ui->msg, sizeof(ui->msg), "Audio mode updated");
        break;
    case 1:
        ac ^= 8u; *ui->audio_ctrl = ac; ui->regs[REG_AUDIO_CTRL] = ac;
        snprintf(ui->msg, sizeof(ui->msg), "Cab 0 audio: %s", (ac & 8u) ? "Muted" : "On");
        break;
    case 2:
        ac ^= 16u; *ui->audio_ctrl = ac; ui->regs[REG_AUDIO_CTRL] = ac;
        snprintf(ui->msg, sizeof(ui->msg), "Cab 1 audio: %s", (ac & 16u) ? "Muted" : "On");
        break;
    case 3:
        ac ^= 4u; *ui->audio_ctrl = ac; ui->regs[REG_AUDIO_CTRL] = ac;
        snprintf(ui->msg, sizeof(ui->msg), "Test tones: %s", (ac & 4u) ? "ON" : "OFF");
        break;
    case 4: {
        uint32_t s = ((ui->crt_ctrl & 3u) + 1u) & 3u;
        ui->crt_ctrl = (ui->crt_ctrl & ~0x33u) | s | (s ? 0x20u : 0u);
        ui->regs[REG_CRT_CTRL] = ui->crt_ctrl;
        snprintf(ui->msg, sizeof(ui->msg), "CRT Scanlines updated");
        break;
    }
    case 5: {
        uint32_t m = (((ui->crt_ctrl >> 2) & 3u) + 1u) & 3u;
        ui->crt_ctrl = (ui->crt_ctrl & ~0x0Cu) | (m << 2);
        ui->regs[REG_CRT_CTRL] = ui->crt_ctrl;
        snprintf(ui->msg, sizeof(ui->msg), "CRT Shadow Mask updated");
        break;
    }
    case 6:
        ui->slot = (ui->slot + 1) % KSS_MAX_SLOTS;
        break;
    case 7: {
        char p[256];
        kss_slot_path(p, sizeof(p), "", "dirtfox", (uint32_t)ui->slot);
        dirtfox_kss_payload_t pay = { 0x44465353u, ac, ui->regs[REG_CAB0_DSW], ui->regs[REG_CAB1_DSW], ui->regs[REG_STATUS] };
        if (kss_save(p, "dirtfox", (uint32_t)ui->slot, &pay, sizeof(pay)) == 0)
            snprintf(ui->msg, sizeof(ui->msg), "Saved Slot %d (CRC32 OK)", ui->slot);
        else
            snprintf(ui->msg, sizeof(ui->msg), "Save failed!");
        break;
    }
    case 8:
        ui->regs[REG_CTRL] = 1u;
        usleep(50000);
        ui->regs[REG_CTRL] = 8u;
        snprintf(ui->msg, sizeof(ui->msg), "Cabinets reset!");
        break;
    case 9:
        core_osd_set_visible(&ui->osd, false);
        g_run = false;
        return;
    }
    df_osd_render(ui);
}

int main(int argc, char **argv) {
    const char *rom_path = NULL;
    const char *net_peers = NULL;
    const char *net_port = "15101";
    const char *net_room = "dirtfox";
    bool net_hw_ring = false;
    bool force_reconfig_cab1 = false;
    bool no_audio = false;
    uint32_t audio_ctrl_val = 0; /* 0x48: [0]=blend, [1]=mute, [2]=test tones; default split L=Cab0/R=Cab1 */

    for (int i = 1; i < argc; i++) {
        if ((strcmp(argv[i], "--peer") == 0 || strcmp(argv[i], "--peers") == 0) && i + 1 < argc) {
            net_peers = argv[++i];
        } else if (strcmp(argv[i], "--listen-port") == 0 && i + 1 < argc) {
            net_port = argv[++i];
        } else if (strcmp(argv[i], "--room") == 0 && i + 1 < argc) {
            net_room = argv[++i];
        } else if (strcmp(argv[i], "--ring") == 0) {
            net_hw_ring = true;
        } else if (strcmp(argv[i], "--vring") == 0) {
            net_hw_ring = false;
        } else if (strcmp(argv[i], "--no-audio") == 0) {
            no_audio = true;
        } else if (strcmp(argv[i], "--audio-blend") == 0) {
            audio_ctrl_val |= 1u;
        } else if (strcmp(argv[i], "--audio-mute") == 0) {
            audio_ctrl_val |= 2u;
        } else if (strcmp(argv[i], "--audio-test") == 0) {
            audio_ctrl_val |= 4u;
        } else if (strcmp(argv[i], "--mute-cab0") == 0) {
            audio_ctrl_val |= 8u;
        } else if (strcmp(argv[i], "--mute-cab1") == 0) {
            audio_ctrl_val |= 16u;
        } else if (strcmp(argv[i], "--reconfig-cab1") == 0) {
            force_reconfig_cab1 = true;
        } else if (!rom_path && argv[i][0] != '-') {
            rom_path = argv[i];
        }
    }
    if (!rom_path) {
        fprintf(stderr, "Usage: %s <dirtfox.bin> [--peer <ip:port>] [--listen-port 15101] [--vring|--ring] [--room dirtfox] [--no-audio] [--audio-blend] [--audio-mute] [--audio-test]\n", argv[0]);
        return 1;
    }
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGUSR1, on_usr1);
    g_log = fopen("/tmp/dirtfox.log", "w");

    int memfd = open("/dev/mem", O_RDWR | O_SYNC);
    if (memfd < 0) { perror("open /dev/mem"); return 1; }

    if (configure_ps_for_pl(memfd) != 0) {
        close(memfd);
        return 1;
    }

    volatile uint32_t *regs = map_page(memfd, CTRL_BASE_PHYS);
    if (!regs) { close(memfd); return 1; }

    regs[REG_CAB0_DSW] = 0xFF;
    regs[REG_CAB1_DSW] = 0xFF;
    uint32_t pre_status = regs[REG_STATUS];
    bool cold_fpga = ((pre_status >> 1) & 1u) == 0;
    if (stream_rom(regs, rom_path) != 0) {
        munmap((void *)regs, CTRL_MAP_SIZE);
        close(memfd);
        return 1;
    }

    dp_live_state_t dp;
    alsa_audio_ctx_t aud;
    memset(&aud, 0, sizeof(aud));
    if (cold_fpga || force_reconfig_cab1) {
        auto_configure_cab1_car2(regs);
    } else {
        df_log("Warm FPGA reload (cfg_ok was 1): skipping auto_configure_cab1_car2 to preserve Cab 1 NVRAM (use --reconfig-cab1 to force).\n");
    }

    /* Always run dirtfox-kv260-netd so local 2P uses the FIFO-buffered C139 ring
     * (prevents lockstep TX/RX backpressure on the unbuffered direct wire). */
    pid_t netd_pid = start_netd(net_peers, net_port, net_room, net_hw_ring);

    if (dp_enable_live_video(memfd, &dp) != 0) {
        df_log("WARNING: DP live video switch failed; continuing.\n");
    }
    if (!no_audio) {
        regs[REG_AUDIO_CTRL] = audio_ctrl_val;
        alsa_audio_start(&aud, regs, audio_ctrl_val);
    }

    struct termios saved_tio;
    bool tio_ok = false;
    int stdin_flags = fcntl(STDIN_FILENO, F_GETFL, 0);
    if (isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &saved_tio) == 0) {
        struct termios raw = saved_tio;
        raw.c_lflag &= (tcflag_t)~(ICANON | ECHO);
        raw.c_cc[VMIN] = 0;
        raw.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSANOW, &raw);
        tio_ok = true;
    }
    if (stdin_flags >= 0) fcntl(STDIN_FILENO, F_SETFL, stdin_flags | O_NONBLOCK);

    cab_pad_t pads[2] = {
        { "/dev/input/js0", -1, 0, 0, 0 },
        { "/dev/input/js1", -1, 0, 0, 0 },
    };
    try_open_pad(&pads[0], 0);
    try_open_pad(&pads[1], 1);
    df_log("Controller bridge running (js0=%d, js1=%d; hot-plug enabled). Press Esc or Ctrl+C to exit.\n",
           pads[0].fd, pads[1].fd);

    df_osd_ui_t osd_ui;
    memset(&osd_ui, 0, sizeof(osd_ui));
    core_osd_init(&osd_ui.osd, regs);
    osd_ui.audio_ctrl = &audio_ctrl_val;
    osd_ui.regs = regs;

    unsigned tick = 0;
    uint32_t kb_btn[2] = {0, 0};
    unsigned kb_ttl[2] = {0, 0};
    int esc_seq = 0;
    bool prev_combo = false;
    while (g_run) {
        if (g_osd_toggle_sig) {
            g_osd_toggle_sig = 0;
            osd_ui.osd.open = !osd_ui.osd.open;
            if (osd_ui.osd.open) df_osd_render(&osd_ui);
            else core_osd_set_visible(&osd_ui.osd, false);
        }
        /* Optional IPC command file /tmp/dirtfox_osd_cmd for automated testing */
        if ((tick % 16u) == 0 && access("/tmp/dirtfox_osd_cmd", R_OK) == 0) {
            FILE *cf = fopen("/tmp/dirtfox_osd_cmd", "r");
            char cmd[32] = "";
            if (cf) { if (fgets(cmd, sizeof(cmd), cf)) {} fclose(cf); }
            unlink("/tmp/dirtfox_osd_cmd");
            if (strncmp(cmd, "open", 4) == 0) { osd_ui.osd.open = true; df_osd_render(&osd_ui); }
            else if (strncmp(cmd, "close", 5) == 0) { core_osd_set_visible(&osd_ui.osd, false); }
            else if (strncmp(cmd, "down", 4) == 0 && osd_ui.osd.open) { osd_ui.sel = (osd_ui.sel + 1) % 10; df_osd_render(&osd_ui); }
            else if (strncmp(cmd, "select", 6) == 0 && osd_ui.osd.open) { df_osd_activate(&osd_ui); }
            else if (strncmp(cmd, "crt_demo", 8) == 0) { osd_ui.crt_ctrl = 0x26u; regs[REG_CRT_CTRL] = 0x26u; osd_ui.osd.open = true; df_osd_render(&osd_ui); }
        }
        if ((tick++ % 125u) == 0) {
            try_open_pad(&pads[0], 0);
            try_open_pad(&pads[1], 1);
        }
        poll_pad(&pads[0], 0);
        poll_pad(&pads[1], 1);
        unsigned char ch = 0;
        /* Gamepad SELECT+START combo toggles OSD */
        bool combo = ((pads[0].btn & ((1u << 7) | (1u << 8))) == ((1u << 7) | (1u << 8)));
        if (combo && !prev_combo) {
            osd_ui.osd.open = !osd_ui.osd.open;
            if (osd_ui.osd.open) df_osd_render(&osd_ui);
            else core_osd_set_visible(&osd_ui.osd, false);
        }
        prev_combo = combo;

        while (read(STDIN_FILENO, &ch, 1) == 1) {
            if (esc_seq == 1) {
                if (ch == '[') { esc_seq = 2; continue; }
                esc_seq = 0;
                if (osd_ui.osd.open) { core_osd_set_visible(&osd_ui.osd, false); continue; }
                g_run = false; break;
            } else if (esc_seq == 2) {
                if (ch == '2') { esc_seq = 3; continue; }
                esc_seq = 0;
                if (osd_ui.osd.open) {
                    if (ch == 'A') { osd_ui.sel = (osd_ui.sel + 9) % 10; df_osd_render(&osd_ui); }
                    else if (ch == 'B') { osd_ui.sel = (osd_ui.sel + 1) % 10; df_osd_render(&osd_ui); }
                }
                continue;
            } else if (esc_seq == 3) {
                if (ch == '4') { esc_seq = 4; continue; }
                esc_seq = 0; continue;
            } else if (esc_seq == 4) {
                esc_seq = 0;
                if (ch == '~') { /* F12 */
                    osd_ui.osd.open = !osd_ui.osd.open;
                    if (osd_ui.osd.open) df_osd_render(&osd_ui);
                    else core_osd_set_visible(&osd_ui.osd, false);
                }
                continue;
            }
            if (ch == 0x1b) { esc_seq = 1; continue; }
            if (ch == 'o' || ch == 'O') {
                osd_ui.osd.open = !osd_ui.osd.open;
                if (osd_ui.osd.open) df_osd_render(&osd_ui);
                else core_osd_set_visible(&osd_ui.osd, false);
                continue;
            }
            if (osd_ui.osd.open) {
                if (ch == 'w' || ch == 'W' || ch == 'k') { osd_ui.sel = (osd_ui.sel + 9) % 10; df_osd_render(&osd_ui); }
                else if (ch == 's' || ch == 'S' || ch == 'j') { osd_ui.sel = (osd_ui.sel + 1) % 10; df_osd_render(&osd_ui); }
                else if (ch == '\r' || ch == '\n' || ch == ' ') { df_osd_activate(&osd_ui); }
                continue;
            }
            if (ch == 'q' || ch == 'Q') { g_run = false; break; }
            if (ch == '5') { kb_btn[0] |= (1u << 8); kb_ttl[0] = 15; }
            if (ch == '1') { kb_btn[0] |= (1u << 7); kb_ttl[0] = 15; }
            if (ch == '6') { kb_btn[1] |= (1u << 8); kb_ttl[1] = 15; }
            if (ch == '2') { kb_btn[1] |= (1u << 7); kb_ttl[1] = 15; }
        }
        if (esc_seq == 1) {
            esc_seq = 0;
            if (osd_ui.osd.open) core_osd_set_visible(&osd_ui.osd, false);
            else { g_run = false; break; }
        }
        for (int c = 0; c < 2; c++) {
            if (kb_ttl[c] > 0) {
                if (--kb_ttl[c] == 0) kb_btn[c] = 0;
            }
        }
        regs[REG_CAB0_BTN]    = pads[0].btn | kb_btn[0];
        regs[REG_CAB0_ANALOG] = (uint32_t)(uint8_t)pads[0].stick_x | ((uint32_t)(uint8_t)pads[0].stick_y << 8);
        regs[REG_CAB1_BTN]    = pads[1].btn | kb_btn[1];
        regs[REG_CAB1_ANALOG] = (uint32_t)(uint8_t)pads[1].stick_x | ((uint32_t)(uint8_t)pads[1].stick_y << 8);
        usleep(8000);
    }

    if (tio_ok) tcsetattr(STDIN_FILENO, TCSANOW, &saved_tio);
    if (stdin_flags >= 0) fcntl(STDIN_FILENO, F_SETFL, stdin_flags);
    if (netd_pid > 0) {
        kill(netd_pid, SIGTERM);
        waitpid(netd_pid, NULL, 0);
        df_log("Stopped dirtfox-kv260-netd (pid=%d)\n", (int)netd_pid);
    }
    core_osd_set_visible(&osd_ui.osd, false);
    alsa_audio_stop(&aud);
    dp_restore_fb(&dp);
    restore_ps_axi_widths(memfd);
    munmap((void *)regs, CTRL_MAP_SIZE);
    close(memfd);
    if (g_log) fclose(g_log);
    return 0;
}

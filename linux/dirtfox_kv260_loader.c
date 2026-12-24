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
    s->avbuf[AV_BUF_OUTPUT] = 0x30u;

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

int main(int argc, char **argv) {
    const char *rom_path = NULL;
    const char *net_peers = NULL;
    const char *net_port = "15101";
    const char *net_room = "dirtfox";
    bool net_hw_ring = false;
    bool force_reconfig_cab1 = false;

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
        } else if (strcmp(argv[i], "--reconfig-cab1") == 0) {
            force_reconfig_cab1 = true;
        } else if (!rom_path && argv[i][0] != '-') {
            rom_path = argv[i];
        }
    }
    if (!rom_path) {
        fprintf(stderr, "Usage: %s <dirtfox.bin> [--peer <ip:port>] [--listen-port 15101] [--vring|--ring] [--room dirtfox]\n", argv[0]);
        return 1;
    }
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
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

    unsigned tick = 0;
    uint32_t kb_btn[2] = {0, 0};
    unsigned kb_ttl[2] = {0, 0};
    while (g_run) {
        if ((tick++ % 125u) == 0) {
            try_open_pad(&pads[0], 0);
            try_open_pad(&pads[1], 1);
        }
        poll_pad(&pads[0], 0);
        poll_pad(&pads[1], 1);
        unsigned char ch = 0;
        while (read(STDIN_FILENO, &ch, 1) == 1) {
            if (ch == 0x1b || ch == 'q' || ch == 'Q') { g_run = false; break; }
            if (ch == '5') { kb_btn[0] |= (1u << 8); kb_ttl[0] = 15; }
            if (ch == '1') { kb_btn[0] |= (1u << 7); kb_ttl[0] = 15; }
            if (ch == '6') { kb_btn[1] |= (1u << 8); kb_ttl[1] = 15; }
            if (ch == '2') { kb_btn[1] |= (1u << 7); kb_ttl[1] = 15; }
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
    dp_restore_fb(&dp);
    restore_ps_axi_widths(memfd);
    munmap((void *)regs, CTRL_MAP_SIZE);
    close(memfd);
    if (g_log) fclose(g_log);
    return 0;
}

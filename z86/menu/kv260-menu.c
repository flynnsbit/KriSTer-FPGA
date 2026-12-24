/*
 * kv260-menu.c - MiSTer-style core selection menu for the AMD Kria KV260.
 *
 * Draws on the Linux framebuffer (/dev/fb0, PS DisplayPort -> HDMI via STDP4320),
 * reads a USB keyboard (console tty + evdev) and USB game controllers (evdev),
 * and launches either z86_pc (upstream z86-run, which loads its own bitstream)
 * or Dirt Fox (configfs device-tree overlay + dirtfox loader).
 *
 * Host test hooks (never needed on the board):
 *   KV260_MENU_FB=<file>      render into a 1920x1080x32 raw buffer file instead of /dev/fb0
 *   KV260_MENU_KEYS=<file>    read key bytes from a file/FIFO instead of the tty ("\x1b[A" etc.)
 *   KV260_MENU_INPUT_DIR=<d>  scan <d>/event* instead of /dev/input
 *   KV260_MENU_ROOT=<d>      prefix all firmware/ROM paths with <d>
 *   KV260_MENU_DRYRUN=1      log the launch command instead of executing it
 *   KV260_MENU_LOG=<file>    append actions to this log
 *   KV260_MENU_FRAMES=<file> dump the rendered frame (raw) after each redraw
 *   KV260_MENU_ONCE=1        exit after the first selection is handled
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <termios.h>
#include <signal.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
static int sel = 0;
static void rpath(char *out, size_t n, const char *p);

#define MAXW 1920
#define MAXH 1080

enum { ACT_NONE, ACT_UP, ACT_DOWN, ACT_SELECT, ACT_BACK, ACT_QUIT };

/* Menu entries: one per *.vhd in /root/z86-pc (sorted, case-insensitive), then Dirt Fox.
 * If no .vhd exists, a plain "z86_pc" entry (no disk) is shown instead. */
enum { K_Z86_DISK, K_Z86_NODISK, K_DIRTFOX };
struct core {
    char name[96];
    char desc[160];
    int kind;
    char disk[300];      /* absolute path of the .vhd (K_Z86_DISK) */
};
#define MAXCORES 64
static struct core cores[MAXCORES];
static int ncores = 0;
#define NCORES ncores

static int ci_cmp(const void *a, const void *b) { return strcasecmp(*(const char *const *)a, *(const char *const *)b); }

static void fmt_size(unsigned long long b, char *out, size_t n) {
    if (b >= 1024ULL * 1024 * 1024) snprintf(out, n, "%.1f GB", b / (1024.0 * 1024 * 1024));
    else snprintf(out, n, "%.0f MB", b / (1024.0 * 1024));
}

static void vhd_kind(const char *path, char *out, size_t n) {
    /* VHD footer: last 512 bytes, "conectix", disk type at offset 60 (2=fixed, 3=dynamic, 4=differencing) */
    snprintf(out, n, "raw/fixed image");
    FILE *f = fopen(path, "rb");
    if (!f) return;
    unsigned char ft[512];
    if (fseeko(f, -512, SEEK_END) == 0 && fread(ft, 1, 512, f) == 512 && memcmp(ft, "conectix", 8) == 0) {
        unsigned t = (ft[60] << 24) | (ft[61] << 16) | (ft[62] << 8) | ft[63];
        snprintf(out, n, t == 2 ? "fixed VHD" : t == 3 ? "dynamic VHD" : t == 4 ? "differencing VHD" : "VHD");
    }
    fclose(f);
}

static void add_entry(const char *name, const char *desc, int kind, const char *disk) {
    if (ncores >= MAXCORES) return;
    struct core *c = &cores[ncores++];
    snprintf(c->name, sizeof c->name, "%s", name);
    snprintf(c->desc, sizeof c->desc, "%s", desc);
    c->kind = kind;
    snprintf(c->disk, sizeof c->disk, "%s", disk ? disk : "");
}

static void build_menu(void) {
    char keep[96] = "";
    if (sel >= 0 && sel < ncores) snprintf(keep, sizeof keep, "%s", cores[sel].name);
    ncores = 0;
    char dir[600]; rpath(dir, sizeof dir, "/root/z86-pc");
    char *names[MAXCORES]; int nn = 0;
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) && nn < MAXCORES - 2) {
            size_t l = strlen(e->d_name);
            if (l > 4 && strcasecmp(e->d_name + l - 4, ".vhd") == 0) names[nn++] = strdup(e->d_name);
        }
        closedir(d);
    }
    qsort(names, nn, sizeof names[0], ci_cmp);
    for (int i = 0; i < nn; i++) {
        char path[900], rp[900], sz[32], kind[32], desc[160], nm[96];
        snprintf(rp, sizeof rp, "/root/z86-pc/%s", names[i]);
        rpath(path, sizeof path, rp);
        struct stat st; unsigned long long b = stat(path, &st) == 0 ? (unsigned long long)st.st_size : 0;
        fmt_size(b, sz, sizeof sz);
        vhd_kind(path, kind, sizeof kind);
        snprintf(nm, sizeof nm, "z86_pc: %.*s", (int)(strlen(names[i]) - 4), names[i]);
        snprintf(desc, sizeof desc, "%s, %s", sz, kind);
        add_entry(nm, desc, K_Z86_DISK, path);
        free(names[i]);
    }
    if (nn == 0) add_entry("z86_pc", "Pentium Pro-class PC (nand2mario z86_pc v0.2) - no disk image in /root/z86-pc", K_Z86_NODISK, NULL);
    add_entry("Dirt Fox", "Namco System 2 arcade, 1989", K_DIRTFOX, NULL);
    sel = 0;
    for (int i = 0; i < ncores; i++) if (keep[0] && strcmp(cores[i].name, keep) == 0) sel = i;
    if (sel >= ncores) sel = ncores - 1;
}

static const char *root_prefix = "";
static char logpath[512];
static int dryrun = 0, once = 0;

static void logmsg(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    if (logpath[0]) {
        FILE *f = fopen(logpath, "a");
        if (f) { vfprintf(f, fmt, ap); fputc('\n', f); fclose(f); }
    }
    va_end(ap);
}

static void rpath(char *out, size_t n, const char *p) { snprintf(out, n, "%s%s", root_prefix, p); }

/* ---------------- 8x8 font (public domain font8x8_basic, ASCII 32..127) ------------- */
static const uint8_t font8x8[96][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},{0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00},
    {0x36,0x36,0x00,0x00,0x00,0x00,0x00,0x00},{0x36,0x36,0x7F,0x36,0x7F,0x36,0x36,0x00},
    {0x0C,0x3E,0x03,0x1E,0x30,0x1F,0x0C,0x00},{0x00,0x63,0x33,0x18,0x0C,0x66,0x63,0x00},
    {0x1C,0x36,0x1C,0x6E,0x3B,0x33,0x6E,0x00},{0x06,0x06,0x03,0x00,0x00,0x00,0x00,0x00},
    {0x18,0x0C,0x06,0x06,0x06,0x0C,0x18,0x00},{0x06,0x0C,0x18,0x18,0x18,0x0C,0x06,0x00},
    {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00},{0x00,0x0C,0x0C,0x3F,0x0C,0x0C,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x06},{0x00,0x00,0x00,0x3F,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x00},{0x60,0x30,0x18,0x0C,0x06,0x03,0x01,0x00},
    {0x3E,0x63,0x73,0x7B,0x6F,0x67,0x3E,0x00},{0x0C,0x0E,0x0C,0x0C,0x0C,0x0C,0x3F,0x00},
    {0x1E,0x33,0x30,0x1C,0x06,0x33,0x3F,0x00},{0x1E,0x33,0x30,0x1C,0x30,0x33,0x1E,0x00},
    {0x38,0x3C,0x36,0x33,0x7F,0x30,0x78,0x00},{0x3F,0x03,0x1F,0x30,0x30,0x33,0x1E,0x00},
    {0x1C,0x06,0x03,0x1F,0x33,0x33,0x1E,0x00},{0x3F,0x33,0x30,0x18,0x0C,0x0C,0x0C,0x00},
    {0x1E,0x33,0x33,0x1E,0x33,0x33,0x1E,0x00},{0x1E,0x33,0x33,0x3E,0x30,0x18,0x0E,0x00},
    {0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x00},{0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x06},
    {0x18,0x0C,0x06,0x03,0x06,0x0C,0x18,0x00},{0x00,0x00,0x3F,0x00,0x00,0x3F,0x00,0x00},
    {0x06,0x0C,0x18,0x30,0x18,0x0C,0x06,0x00},{0x1E,0x33,0x30,0x18,0x0C,0x00,0x0C,0x00},
    {0x3E,0x63,0x7B,0x7B,0x7B,0x03,0x1E,0x00},{0x0C,0x1E,0x33,0x33,0x3F,0x33,0x33,0x00},
    {0x3F,0x66,0x66,0x3E,0x66,0x66,0x3F,0x00},{0x3C,0x66,0x03,0x03,0x03,0x66,0x3C,0x00},
    {0x1F,0x36,0x66,0x66,0x66,0x36,0x1F,0x00},{0x7F,0x46,0x16,0x1E,0x16,0x46,0x7F,0x00},
    {0x7F,0x46,0x16,0x1E,0x16,0x06,0x0F,0x00},{0x3C,0x66,0x03,0x03,0x73,0x66,0x7C,0x00},
    {0x33,0x33,0x33,0x3F,0x33,0x33,0x33,0x00},{0x1E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00},
    {0x78,0x30,0x30,0x30,0x33,0x33,0x1E,0x00},{0x67,0x66,0x36,0x1E,0x36,0x66,0x67,0x00},
    {0x0F,0x06,0x06,0x06,0x46,0x66,0x7F,0x00},{0x63,0x77,0x7F,0x7F,0x6B,0x63,0x63,0x00},
    {0x63,0x67,0x6F,0x7B,0x73,0x63,0x63,0x00},{0x1C,0x36,0x63,0x63,0x63,0x36,0x1C,0x00},
    {0x3F,0x66,0x66,0x3E,0x06,0x06,0x0F,0x00},{0x1E,0x33,0x33,0x33,0x3B,0x1E,0x38,0x00},
    {0x3F,0x66,0x66,0x3E,0x36,0x66,0x67,0x00},{0x1E,0x33,0x07,0x0E,0x38,0x33,0x1E,0x00},
    {0x3F,0x2D,0x0C,0x0C,0x0C,0x0C,0x1E,0x00},{0x33,0x33,0x33,0x33,0x33,0x33,0x3F,0x00},
    {0x33,0x33,0x33,0x33,0x33,0x1E,0x0C,0x00},{0x63,0x63,0x63,0x6B,0x7F,0x77,0x63,0x00},
    {0x63,0x63,0x36,0x1C,0x1C,0x36,0x63,0x00},{0x33,0x33,0x33,0x1E,0x0C,0x0C,0x1E,0x00},
    {0x7F,0x63,0x31,0x18,0x4C,0x66,0x7F,0x00},{0x1E,0x06,0x06,0x06,0x06,0x06,0x1E,0x00},
    {0x03,0x06,0x0C,0x18,0x30,0x60,0x40,0x00},{0x1E,0x18,0x18,0x18,0x18,0x18,0x1E,0x00},
    {0x08,0x1C,0x36,0x63,0x00,0x00,0x00,0x00},{0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF},
    {0x0C,0x0C,0x18,0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x1E,0x30,0x3E,0x33,0x6E,0x00},
    {0x07,0x06,0x06,0x3E,0x66,0x66,0x3B,0x00},{0x00,0x00,0x1E,0x33,0x03,0x33,0x1E,0x00},
    {0x38,0x30,0x30,0x3E,0x33,0x33,0x6E,0x00},{0x00,0x00,0x1E,0x33,0x3F,0x03,0x1E,0x00},
    {0x1C,0x36,0x06,0x0F,0x06,0x06,0x0F,0x00},{0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x1F},
    {0x07,0x06,0x36,0x6E,0x66,0x66,0x67,0x00},{0x0C,0x00,0x0E,0x0C,0x0C,0x0C,0x1E,0x00},
    {0x30,0x00,0x30,0x30,0x30,0x33,0x33,0x1E},{0x07,0x06,0x66,0x36,0x1E,0x36,0x67,0x00},
    {0x0E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00},{0x00,0x00,0x33,0x7F,0x7F,0x6B,0x63,0x00},
    {0x00,0x00,0x1F,0x33,0x33,0x33,0x33,0x00},{0x00,0x00,0x1E,0x33,0x33,0x33,0x1E,0x00},
    {0x00,0x00,0x3B,0x66,0x66,0x3E,0x06,0x0F},{0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x78},
    {0x00,0x00,0x3B,0x6E,0x66,0x06,0x0F,0x00},{0x00,0x00,0x3E,0x03,0x1E,0x30,0x1F,0x00},
    {0x08,0x0C,0x3E,0x0C,0x0C,0x2C,0x18,0x00},{0x00,0x00,0x33,0x33,0x33,0x33,0x6E,0x00},
    {0x00,0x00,0x33,0x33,0x33,0x1E,0x0C,0x00},{0x00,0x00,0x63,0x6B,0x7F,0x7F,0x36,0x00},
    {0x00,0x00,0x63,0x36,0x1C,0x36,0x63,0x00},{0x00,0x00,0x33,0x33,0x33,0x3E,0x30,0x1F},
    {0x00,0x00,0x3F,0x19,0x0C,0x26,0x3F,0x00},{0x38,0x0C,0x0C,0x07,0x0C,0x0C,0x38,0x00},
    {0x18,0x18,0x18,0x00,0x18,0x18,0x18,0x00},{0x07,0x0C,0x0C,0x38,0x0C,0x0C,0x07,0x00},
    {0x6E,0x3B,0x00,0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
};

/* ---------------- framebuffer ---------------- */
static int fb_fd = -1;
static uint8_t *fb_mem = NULL;
static uint32_t fbw = 1920, fbh = 1080, fbbpp = 32, fbstride = 1920 * 4;
static size_t fbsize = 0;
static int fake_fb = 0;
static const char *frames_path = NULL;

static uint32_t pack(uint8_t r, uint8_t g, uint8_t b) {
    if (fbbpp == 16) return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
    return (r << 16) | (g << 8) | b;
}

static void putpx(int x, int y, uint32_t c) {
    if (x < 0 || y < 0 || (uint32_t)x >= fbw || (uint32_t)y >= fbh) return;
    uint8_t *p = fb_mem + (size_t)y * fbstride + (size_t)x * (fbbpp / 8);
    if (fbbpp == 16) { p[0] = c & 0xff; p[1] = c >> 8; }
    else { p[0] = c & 0xff; p[1] = (c >> 8) & 0xff; p[2] = (c >> 16) & 0xff; if (fbbpp == 32) p[3] = 0; }
}

static void fillrect(int x, int y, int w, int h, uint32_t c) {
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) putpx(x + i, y + j, c);
}

static void drawchar(int x, int y, char ch, int s, uint32_t c) {
    unsigned u = (unsigned char)ch;
    if (u < 32 || u > 127) u = '?';
    const uint8_t *g = font8x8[u - 32];
    for (int row = 0; row < 8; row++)
        for (int col = 0; col < 8; col++)
            if (g[row] & (1 << col)) fillrect(x + col * s, y + row * s, s, s, c);
}

static void drawtext(int x, int y, const char *t, int s, uint32_t c) {
    for (; *t; t++, x += 8 * s) drawchar(x, y, *t, s, c);
}

static int textwidth(const char *t, int s) { return (int)strlen(t) * 8 * s; }

static int fb_open(void) {
    const char *fake = getenv("KV260_MENU_FB");
    if (fake) {
        fake_fb = 1;
        fbw = 1920; fbh = 1080; fbbpp = 32; fbstride = fbw * 4;
        fbsize = (size_t)fbstride * fbh;
        fb_fd = open(fake, O_RDWR | O_CREAT, 0644);
        if (fb_fd < 0) return -1;
        if (ftruncate(fb_fd, fbsize) != 0) return -1;
    } else {
        fb_fd = open("/dev/fb0", O_RDWR);
        if (fb_fd < 0) return -1;
        struct fb_var_screeninfo v; struct fb_fix_screeninfo f;
        if (ioctl(fb_fd, FBIOGET_VSCREENINFO, &v) || ioctl(fb_fd, FBIOGET_FSCREENINFO, &f)) return -1;
        fbw = v.xres; fbh = v.yres; fbbpp = v.bits_per_pixel; fbstride = f.line_length;
        if (fbbpp != 16 && fbbpp != 24 && fbbpp != 32) { fprintf(stderr, "unsupported bpp %u\n", fbbpp); return -1; }
        fbsize = f.smem_len ? f.smem_len : (size_t)fbstride * fbh;
    }
    fb_mem = mmap(NULL, fbsize, PROT_READ | PROT_WRITE, MAP_SHARED, fb_fd, 0);
    if (fb_mem == MAP_FAILED) { fb_mem = NULL; return -1; }
    logmsg("fb: %ux%u bpp=%u stride=%u fake=%d", fbw, fbh, fbbpp, fbstride, fake_fb);
    return 0;
}


/* z86/Dirt Fox overlays unregister and re-create /dev/fb0; an old fd/mmap then points at the
 * deleted framebuffer and redraws are invisible. Re-open and re-map fb0 after a core exits. */
static void fb_reopen(void) {
    if (fake_fb || getenv("KV260_MENU_FB")) return;
    if (fb_mem) { munmap(fb_mem, fbsize); fb_mem = NULL; }
    if (fb_fd >= 0) { close(fb_fd); fb_fd = -1; }
    for (int i = 0; i < 30; i++) {
        if (fb_open() == 0) return;
        if (fb_fd >= 0) { close(fb_fd); fb_fd = -1; }
        usleep(100000);
    }
    logmsg("fb_reopen: /dev/fb0 not available");
}

static void fb_dump(void) {
    if (!frames_path || !fb_mem) return;
    FILE *f = fopen(frames_path, "wb");
    if (f) { fwrite(fb_mem, 1, fbsize, f); fclose(f); }
}

/* ---------------- core availability ---------------- */
static int exists(const char *p) { char b[600]; rpath(b, sizeof b, p); return access(b, F_OK) == 0; }

static const char *dirtfox_rom(void) {
    static const char *cands[] = {
        "/opt/dirtfox-kv260/dirtfox.bin",
        "/opt/dirtfox-kv260/dirtfox_en.bin",
        "/opt/dirtfox-kv260/dirtfoxj.bin",
    };
    for (unsigned i = 0; i < 3; i++) if (exists(cands[i])) return cands[i];
    return NULL;
}

static int core_ready(int idx, char *why, size_t n) {
    if (cores[idx].kind != K_DIRTFOX) {
        int ok = exists("/usr/bin/z86-run") && exists("/lib/firmware/z86-pc/kv260/z86_pc.bit.bin")
              && exists("/lib/firmware/z86-pc/kv260/z86_pc.dtbo");
        if (ok && cores[idx].kind == K_Z86_DISK && access(cores[idx].disk, R_OK) != 0) ok = 0;
        snprintf(why, n, ok ? "ready" : "missing");
        return ok;
    } else {
        int bit = exists("/lib/firmware/dirtfox-kv260/dirtfox-kv260.bit.bin");
        int dtbo = exists("/lib/firmware/dirtfox-kv260/dirtfox-kv260.dtbo");
        const char *rom = dirtfox_rom();
        if (bit && dtbo && rom) { snprintf(why, n, "ready"); return 1; }
        snprintf(why, n, "not installed");
        return 0;
    }
}

/* ---------------- drawing ---------------- */
static char status[160] = "";

static void render(void) {
    if (!fb_mem) return;
    uint32_t bg = pack(8, 12, 40), title = pack(255, 220, 60), white = pack(230, 230, 230);
    uint32_t grey = pack(140, 140, 150), hilite = pack(40, 80, 170), red = pack(230, 80, 80), green = pack(80, 220, 120);
    int s = fbw >= 1280 ? 4 : 2;
    fillrect(0, 0, fbw, fbh, bg);
    fillrect(0, 0, fbw, 6 * s, title);
    const char *t = "KV260  CORE  MENU";
    drawtext((fbw - textwidth(t, s * 2)) / 2, 60 * s / 2, t, s * 2, title);
    const char *sub = "Select a core and press Enter / A";
    drawtext((fbw - textwidth(sub, s)) / 2, 60 * s / 2 + 20 * s, sub, s, grey);

    int bx = fbw / 6, bw = fbw - 2 * bx;
    int by = 60 * s / 2 + 20 * s + 22 * s;
    int bottom = fbh - 48 * s;
    int vis_max = 6;
    int bh = 26 * s, gap = 8 * s;
    int fit = (bottom - by + gap) / (bh + gap);
    int vis = fit < vis_max ? fit : vis_max;
    if (vis > ncores) vis = ncores;
    if (vis < 1) vis = 1;
    int first = 0;
    if (ncores > vis) { first = sel - vis / 2; if (first < 0) first = 0; if (first > ncores - vis) first = ncores - vis; }
    for (int vi = 0; vi < vis; vi++) {
        int i = first + vi;
        int y = by + vi * (bh + gap);
        char why[80];
        int ready = core_ready(i, why, sizeof why);
        if (i == sel) fillrect(bx, y, bw, bh, hilite);
        fillrect(bx, y, bw, 2, grey); fillrect(bx, y + bh - 2, bw, 2, grey);
        char line[128];
        snprintf(line, sizeof line, "%s %s", i == sel ? ">" : " ", cores[i].name);
        drawtext(bx + 4 * s, y + 4 * s, line, s * 3 / 2, i == sel ? white : grey);
        drawtext(bx + 8 * s, y + 17 * s, cores[i].desc, s, grey);
        drawtext(bx + bw - textwidth(why, s) - 4 * s, y + 17 * s, why, s, ready ? green : red);
    }
    if (ncores > vis) {
        char more[64];
        snprintf(more, sizeof more, "%d/%d%s%s", sel + 1, ncores, first > 0 ? "  ^ more" : "", first + vis < ncores ? "  v more" : "");
        drawtext(fbw - bx - textwidth(more, s), by - 12 * s, more, s, grey);
    }
    if (status[0]) drawtext((fbw - textwidth(status, s)) / 2, fbh - 40 * s, status, s, white);
    const char *help = "Up/Down: move     Enter / A: start     Esc / B: back";
    drawtext((fbw - textwidth(help, s)) / 2, fbh - 20 * s, help, s, grey);
    if (!fake_fb) { /* make sure fbcon cursor doesn't blink over us */ }
    fb_dump();
}

/* ---------------- input ---------------- */
#define MAXEV 32
static int evfd[MAXEV]; static int nev = 0;
static struct termios saved_tio; static int tio_saved = 0;
static int keyfd = STDIN_FILENO;

static int kd_tty = -1;
static void kd_graphics(int on) {
    if (kd_tty < 0) return;
    if (ioctl(kd_tty, KDSETMODE, on ? KD_GRAPHICS : KD_TEXT) < 0) logmsg("KDSETMODE failed: %s", strerror(errno));
}

static void restore_tty(void) {
    kd_graphics(0);
    if (tio_saved) tcsetattr(STDIN_FILENO, TCSANOW, &saved_tio);
    if (!getenv("KV260_MENU_FB")) { printf("\033[?25h"); fflush(stdout); }
}

static void open_evdevs(void) {
    const char *dir = getenv("KV260_MENU_INPUT_DIR");
    if (!dir) dir = "/dev/input";
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && nev < MAXEV) {
        if (strncmp(e->d_name, "event", 5)) continue;
        char p[600]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        int fd = open(p, O_RDONLY | O_NONBLOCK);
        if (fd >= 0) evfd[nev++] = fd;
    }
    closedir(d);
    logmsg("evdev: opened %d input devices", nev);
}

static int key_to_action(int c, int *esc_state) {
    /* esc_state: 0 normal, 1 got ESC, 2 got ESC [ or ESC O */
    if (*esc_state == 1) {
        if (c == '[' || c == 'O') { *esc_state = 2; return ACT_NONE; }
        *esc_state = 0; return ACT_BACK;
    }
    if (*esc_state == 2) {
        *esc_state = 0;
        if (c == 'A' || c == 'D') return ACT_UP;
        if (c == 'B' || c == 'C') return ACT_DOWN;
        return ACT_NONE;
    }
    switch (c) {
    case 0x1b: *esc_state = 1; return ACT_NONE;
    case '\r': case '\n': case ' ': return ACT_SELECT;
    case 'w': case 'W': case 'k': return ACT_UP;
    case 's': case 'S': case 'j': return ACT_DOWN;
    case 'q': return ACT_QUIT;
    }
    return ACT_NONE;
}

static int ev_to_action(const struct input_event *ev) {
    if (ev->type == EV_KEY && ev->value == 1) {
        switch (ev->code) {
        case KEY_UP: case KEY_LEFT: case BTN_DPAD_UP: case BTN_DPAD_LEFT: return ACT_UP;
        case KEY_DOWN: case KEY_RIGHT: case BTN_DPAD_DOWN: case BTN_DPAD_RIGHT: return ACT_DOWN;
        case KEY_ENTER: case KEY_KPENTER: case KEY_SPACE:
        case BTN_SOUTH: case BTN_EAST: case BTN_START: case BTN_TRIGGER: case BTN_THUMB: return ACT_SELECT;
        case KEY_ESC: case KEY_BACKSPACE: case BTN_SELECT: case BTN_MODE: return ACT_BACK;
        }
    } else if (ev->type == EV_ABS && (ev->code == ABS_HAT0Y || ev->code == ABS_Y)) {
        if (ev->value < (ev->code == ABS_Y ? -8000 : 0)) return ACT_UP;
        if (ev->value > (ev->code == ABS_Y ? 8000 : 0)) return ACT_DOWN;
    }
    return ACT_NONE;
}

/* ---------------- launching ---------------- */
static void unblank(void) {
    if (getenv("KV260_MENU_FB")) return;
    int fd = open("/sys/class/graphics/fb0/blank", O_WRONLY);
    if (fd >= 0) { if (write(fd, "0", 1) < 0) {} close(fd); }
}

static int run_child(char *const argv[]) {
    char cmd[512] = "";
    for (int i = 0; argv[i]; i++) { strncat(cmd, argv[i], sizeof cmd - strlen(cmd) - 2); strcat(cmd, " "); }
    logmsg("launch: %s%s", dryrun ? "(dryrun) " : "", cmd);
    if (dryrun) return 0;
    pid_t pid = fork();
    if (pid == 0) {
        restore_tty();
        execv(argv[0], argv);
        perror(argv[0]);
        _exit(127);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    /* re-enter raw mode on the console */
    if (tio_saved) {
        struct termios t = saved_tio; cfmakeraw(&t); t.c_cc[VMIN] = 0; t.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSANOW, &t);
    }
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static void overlay_remove(const char *name) {
    char p[600]; snprintf(p, sizeof p, "%s/sys/kernel/config/device-tree/overlays/%s", root_prefix, name);
    rmdir(p);
}

static int overlay_apply(const char *name, const char *dtbo_fw) {
    char dir[600], f[700], src[600];
    snprintf(dir, sizeof dir, "%s/sys/kernel/config/device-tree/overlays/%s", root_prefix, name);
    rmdir(dir);
    if (mkdir(dir, 0755) != 0) { logmsg("overlay mkdir %s failed: %s", dir, strerror(errno)); return -1; }
    rpath(src, sizeof src, dtbo_fw);
    snprintf(f, sizeof f, "%s/path", dir);
    int fd = open(f, O_WRONLY);
    if (fd >= 0) {
        /* kernel resolves "path" relative to /lib/firmware */
        if (write(fd, dtbo_fw + strlen("/lib/firmware/"), strlen(dtbo_fw) - strlen("/lib/firmware/")) < 0) { close(fd); return -1; }
        close(fd);
    } else {
        snprintf(f, sizeof f, "%s/dtbo", dir);
        fd = open(f, O_WRONLY);
        if (fd < 0) return -1;
        FILE *in = fopen(src, "rb");
        if (!in) { close(fd); return -1; }
        char buf[4096]; size_t n;
        while ((n = fread(buf, 1, sizeof buf, in)) > 0) if (write(fd, buf, n) < 0) break;
        fclose(in); close(fd);
    }
    snprintf(f, sizeof f, "%s/status", dir);
    fd = open(f, O_RDONLY);
    if (fd >= 0) { char s[8] = ""; if (read(fd, s, sizeof s) < 0) {} close(fd); if (s[0] == '0') return -1; }
    return 0;
}

static void launch(int idx) {
    char why[80];
    if (!core_ready(idx, why, sizeof why)) {
        snprintf(status, sizeof status, "%s: %s", cores[idx].name, why);
        logmsg("select %s refused: %s", cores[idx].name, why);
        return;
    }
    snprintf(status, sizeof status, "Starting %s ...", cores[idx].name);
    render();
    if (cores[idx].kind != K_DIRTFOX) {
        overlay_remove("dirtfox-kv260");
        /* wrapper restores PS AXI widths left narrowed by Dirt Fox and keeps /dev/dri/card0 present */
        char z[600];
        if (exists("/usr/local/bin/z86-kv260-launch")) rpath(z, sizeof z, "/usr/local/bin/z86-kv260-launch");
        else rpath(z, sizeof z, "/usr/bin/z86-run");
        int rc;
        if (cores[idx].kind == K_Z86_DISK) {
            /* --ram-mb 64: eXo menus / Win3x want more than the 16 MB default */
            char *a[] = { z, cores[idx].disk, "--ram-mb", "64", NULL }; rc = run_child(a);
        }
        else { char *a[] = { z, NULL }; rc = run_child(a); }
        snprintf(status, sizeof status, "%s exited (status %d)", cores[idx].name, rc);
    } else {
        char z[600]; rpath(z, sizeof z, "/usr/bin/z86-run");
        char *stop[] = { z, "--unload", NULL };
        if (exists("/usr/bin/z86-run")) run_child(stop);
        int rc = overlay_apply("dirtfox-kv260", "/lib/firmware/dirtfox-kv260/dirtfox-kv260.dtbo");
        logmsg("dirtfox overlay apply rc=%d", rc);
        if (rc != 0 && !dryrun) { snprintf(status, sizeof status, "Dirt Fox: FPGA overlay failed"); return; }
        char loader[600], rom[600];
        rpath(loader, sizeof loader, "/opt/dirtfox-kv260/dirtfox_kv260_loader");
        rpath(rom, sizeof rom, dirtfox_rom());
        char *a[] = { loader, rom, NULL };
        rc = run_child(a);
        snprintf(status, sizeof status, "Dirt Fox exited (status %d)", rc);
    }
    fb_reopen();
    unblank();
    kd_graphics(1);
}

/* ---------------- main loop ---------------- */
int main(void) {
    const char *e;
    if ((e = getenv("KV260_MENU_ROOT"))) root_prefix = e;
    if ((e = getenv("KV260_MENU_LOG"))) snprintf(logpath, sizeof logpath, "%s", e);
    if (getenv("KV260_MENU_DRYRUN")) dryrun = 1;
    if (getenv("KV260_MENU_ONCE")) once = 1;
    frames_path = getenv("KV260_MENU_FRAMES");
    signal(SIGPIPE, SIG_IGN);

    if (fb_open() != 0) { logmsg("no framebuffer (%s); text fallback", strerror(errno)); fprintf(stderr, "kv260-menu: no /dev/fb0, using text output\n"); }

    const char *keys = getenv("KV260_MENU_KEYS");
    if (keys) { keyfd = open(keys, O_RDONLY | O_NONBLOCK); if (keyfd < 0) keyfd = -1; }
    else if (isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &saved_tio) == 0) {
        tio_saved = 1;
        struct termios t = saved_tio; cfmakeraw(&t); t.c_cc[VMIN] = 0; t.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSANOW, &t);
        printf("\033[?25l"); fflush(stdout);
    }
    if (!getenv("KV260_MENU_FB")) {
        kd_tty = open("/dev/tty1", O_RDWR);
        if (kd_tty < 0 && isatty(STDIN_FILENO)) kd_tty = dup(STDIN_FILENO);
        kd_graphics(1);
    }
    open_evdevs();
    build_menu();
    logmsg("menu start sel=%d (%s) entries=%d", sel, cores[sel].name, ncores);
    render();

    int esc_state = 0; int running = 1;
    while (running) {
        struct pollfd p[MAXEV + 1]; int np = 0; int keyidx = -1;
        if (keyfd >= 0) { p[np].fd = keyfd; p[np].events = POLLIN; keyidx = np; np++; }
        int evbase = np;
        for (int i = 0; i < nev; i++) { p[np].fd = evfd[i]; p[np].events = POLLIN; np++; }
        int timeout = esc_state ? 300 : 1000;
        int pr = poll(p, np, timeout);
        int q[64]; int nq = 0;
        if (pr == 0 && esc_state == 1) { esc_state = 0; q[nq++] = ACT_BACK; }
        if (keyidx >= 0 && (p[keyidx].revents & (POLLIN | POLLHUP))) {
            unsigned char buf[32]; ssize_t n = read(keyfd, buf, sizeof buf);
            if (n <= 0 && keys && (p[keyidx].revents & POLLHUP) && !getenv("KV260_MENU_INPUT_DIR")) running = 0;
            for (ssize_t i = 0; i < n && nq < 64; i++) { int a = key_to_action(buf[i], &esc_state); if (a != ACT_NONE) q[nq++] = a; }
        }
        for (int i = 0; i < nev; i++) {
            if (!(p[evbase + i].revents & POLLIN)) continue;
            struct input_event ev;
            while (read(evfd[i], &ev, sizeof ev) == sizeof ev) { int a = ev_to_action(&ev); if (a != ACT_NONE && nq < 64) q[nq++] = a; }
        }
        for (int qi = 0; qi < nq && running; qi++) {
        int act = q[qi];
        status[0] = 0;
        build_menu();
        if (act == ACT_UP) sel = (sel + ncores - 1) % ncores;
        else if (act == ACT_DOWN) sel = (sel + 1) % ncores;
        else if (act == ACT_SELECT) { logmsg("cursor=%d %s", sel, cores[sel].name); launch(sel); build_menu(); if (once) running = 0; }
        else if (act == ACT_QUIT) running = 0;
        logmsg("action=%d sel=%d %s", act, sel, cores[sel].name);
        render();
        if (!fb_mem) { printf("\n"); for (int i = 0; i < ncores; i++) printf("[%c] %s\n", i == sel ? '>' : ' ', cores[i].name); }
        }
    }
    restore_tty();
    logmsg("menu exit");
    return 0;
}

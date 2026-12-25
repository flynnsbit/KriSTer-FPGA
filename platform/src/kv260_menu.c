/*
 * kv260_menu.c - MiSTer-inspired 1080p framebuffer platform menu for AMD Kria KV260.
 *
 * Tabs:
 *   1. Cores        - Drop-in .kvcore manifests grouped by category + bootcore auto-boot
 *   2. Core Options - Edit & persist /media/fat/MiSTer.ini & /media/fat/config/<core>.cfg
 *   3. Scripts      - Run /media/fat/Scripts (.sh) in live scrolling 1080p console view
 *   4. Controllers  - Live USB/BT evdev inventory, P1/P2 slots, .map save, bt_pair.sh
 *   5. System       - System Info, Audio Test, SMB, LAN Status, NVRAM Backup, Reload, Reboot, Power Off
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "mister_ini.h"
#include "core_manifest.h"
#include "input_map.h"
#include "hw_telemetry.h"
#include "png_writer.h"
#include "fb_ui.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

enum {
    TAB_CORES = 0,
    TAB_SCALER,
    TAB_OPTIONS,
    TAB_SCRIPTS,
    TAB_CONTROLLERS,
    TAB_SYSTEM,
    TAB_COUNT
};

static const char *tab_names[TAB_COUNT] = {
    "Cores", "Video & Scaler", "Options", "Scripts", "Controllers", "System"
};

enum {
    ACT_NONE = 0,
    ACT_UP,
    ACT_DOWN,
    ACT_LEFT,
    ACT_RIGHT,
    ACT_SELECT,
    ACT_BACK,
    ACT_TAB_NEXT,
    ACT_QUIT
};

#define MAX_SCRIPTS 64
#define MAX_EVDEVS  32
#define TERM_LINES  36
#define TERM_COLS   112

static const char *root_prefix = "";
static char logpath[512] = "";
static bool dryrun = false;
static bool once_mode = false;

static fb_ctx_t fb;
static mister_ini_t ini;
static core_catalog_t catalog;
static input_inventory_t inputs;

static char scripts[MAX_SCRIPTS][128];
static int nscripts = 0;

static int cur_tab = TAB_CORES;
static int tab_sel[TAB_COUNT] = { 0, 0, 0, 0, 0, 0 };
static double g_live_core_fps = 0.0;
static time_t g_live_fps_ts = 0;
static char status_msg[256] = "";

/* Bootcore countdown state */
static int boot_countdown = 0;
static int boot_target_idx = -1;
static time_t last_tick = 0;
static hw_telemetry_t telem;
static char telem_bar[128] = "";
static char fav_ids[64][64];
static int  fav_count = 0;
static char recent_ids[32][64];
static int  recent_count = 0;
static const char *cat_filters[] = { "All", "Arcade", "Computer", "Console", "System", "Favorites", "Recents" };
#define NCAT_FILTERS 7
static int  cat_filter_idx = 0;
static input_hotplug_t hotplug;
static char toast_msg[160] = "";
static time_t toast_until = 0;

static void rpath(char *out, size_t n, const char *p);
static void ensure_dir(const char *p);
static bool is_favorite(const char *id) {
    for (int i = 0; i < fav_count; i++) if (strcmp(fav_ids[i], id) == 0) return true;
    return false;
}
static void load_favorites(void) {
    fav_count = 0;
    char p[512]; rpath(p, sizeof(p), "/media/fat/config/favorites.txt");
    FILE *f = fopen(p, "r"); if (!f) return;
    char line[96];
    while (fav_count < 64 && fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        if (n > 0) snprintf(fav_ids[fav_count++], 64, "%s", line);
    }
    fclose(f);
}
static void toggle_favorite(const char *id) {
    for (int i = 0; i < fav_count; i++) {
        if (strcmp(fav_ids[i], id) == 0) {
            for (int j = i; j + 1 < fav_count; j++) memcpy(fav_ids[j], fav_ids[j + 1], 64);
            fav_count--;
            goto save;
        }
    }
    if (fav_count < 64) snprintf(fav_ids[fav_count++], 64, "%s", id);
save:;
    ensure_dir("/media/fat/config");
    char p[512]; rpath(p, sizeof(p), "/media/fat/config/favorites.txt");
    FILE *f = fopen(p, "w");
    if (f) { for (int i = 0; i < fav_count; i++) fprintf(f, "%s\n", fav_ids[i]); fclose(f); }
}
static bool is_recent(const char *id) {
    for (int i = 0; i < recent_count; i++) if (strcmp(recent_ids[i], id) == 0) return true;
    return false;
}
static void load_recents(void) {
    recent_count = 0;
    char p[512]; rpath(p, sizeof(p), "/media/fat/config/recents.txt");
    FILE *f = fopen(p, "r"); if (!f) return;
    char line[96];
    while (recent_count < 32 && fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        if (n > 0) snprintf(recent_ids[recent_count++], 64, "%s", line);
    }
    fclose(f);
}
static void record_recent(const char *id) {
    if (!id || !id[0]) return;
    int pos = -1;
    for (int i = 0; i < recent_count; i++) if (strcmp(recent_ids[i], id) == 0) { pos = i; break; }
    if (pos > 0) {
        char tmp[64]; snprintf(tmp, sizeof(tmp), "%s", recent_ids[pos]);
        for (int i = pos; i > 0; i--) memcpy(recent_ids[i], recent_ids[i - 1], 64);
        memcpy(recent_ids[0], tmp, 64);
    } else if (pos < 0) {
        int lim = (recent_count < 32) ? recent_count : 31;
        for (int i = lim; i > 0; i--) memcpy(recent_ids[i], recent_ids[i - 1], 64);
        snprintf(recent_ids[0], 64, "%s", id);
        if (recent_count < 32) recent_count++;
    }
    ensure_dir("/media/fat");
    ensure_dir("/media/fat/config");
    char p[512]; rpath(p, sizeof(p), "/media/fat/config/recents.txt");
    FILE *f = fopen(p, "w");
    if (f) { for (int i = 0; i < recent_count; i++) fprintf(f, "%s\n", recent_ids[i]); fclose(f); }
}
static int filtered_cores(int *out_idx, int max_out) {
    int n = 0;
    const char *flt = cat_filters[cat_filter_idx];
    for (int i = 0; i < catalog.entry_count && n < max_out; i++) {
        const core_menu_entry_t *e = &catalog.entries[i];
        bool ok = false;
        if (strcmp(flt, "All") == 0) ok = true;
        else if (strcmp(flt, "Favorites") == 0) ok = is_favorite(e->id);
        else if (strcmp(flt, "Recents") == 0) ok = is_recent(e->id);
        else ok = (strcasecmp(e->category, flt) == 0);
        if (ok) out_idx[n++] = i;
    }
    return n;
}
static void show_toast(const char *msg) {
    snprintf(toast_msg, sizeof(toast_msg), "%s", msg);
    toast_until = time(NULL) + 3;
}
static void take_screenshot(void) {
    ensure_dir("/media/fat/screenshots");
    char rel[128], p[512];
    snprintf(rel, sizeof(rel), "/media/fat/screenshots/menu_%ld.png", (long)time(NULL));
    rpath(p, sizeof(p), rel);
    size_t plen = 0;
    uint8_t *png = png_capture_fb0("/dev/fb0", &plen);
    if (png) { FILE *f = fopen(p, "wb"); if (f) { fwrite(png, 1, plen, f); fclose(f); } free(png); }
}

/* Input / TTY state */
static int evfd[MAX_EVDEVS];
static int nev = 0;
static struct termios saved_tio;
static bool tio_saved = false;
static int keyfd = STDIN_FILENO;
static int kd_tty = -1;

static void logmsg(const char *fmt, ...) {
    if (!logpath[0]) return;
    FILE *f = fopen(logpath, "a");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    fputc('\n', f);
    va_end(ap);
    fclose(f);
}

static void rpath(char *out, size_t n, const char *p) {
    snprintf(out, n, "%s%s", root_prefix, p);
}

static bool path_exists(const char *p) {
    char full[600];
    rpath(full, sizeof(full), p);
    return access(full, F_OK) == 0;
}

static void ensure_dir(const char *p) {
    char full[600];
    rpath(full, sizeof(full), p);
    mkdir(full, 0755);
}

static int ci_str_cmp(const void *a, const void *b) {
    return strcasecmp((const char *)a, (const char *)b);
}

/* ---------------- Core Options Model ---------------- */
typedef struct {
    const char *label;
    const char *section;
    const char *key;
    const char *cfg_file; /* NULL = MiSTer.ini only, else /media/fat/config/<cfg_file> */
    const char *choices[8];
    int nchoices;
    const char *def;
} opt_item_t;

static const opt_item_t opt_items[] = {
    { "Global: Auto-Boot Core",     "MiSTer",  "bootcore",         NULL,          { "none", "dirtfox", "z86_pc", "mister_breakout", "mister_template" }, 5, "none" },
    { "Global: Boot Timeout (sec)", "MiSTer",  "bootcore_timeout", NULL,          { "0", "3", "5", "10" },         4, "0" },
    { "Global: Menu Theme",         "MiSTer",  "menu_theme",       NULL,          { "mister", "amber", "classic" },3, "mister" },
    { "Global: Video Mode",         "MiSTer",  "video_mode",       NULL,          { "720p60", "1080p60", "1440p60", "4k30" }, 4, "1080p60" },
    { "Global: Direct Video (CRT)", "MiSTer",  "direct_video",     NULL,          { "0", "1" },                    2, "0" },
    { "Global: Direct Video Mode",  "MiSTer",  "direct_video_mode",NULL,          { "1920x240p60", "2560x240p60", "1440x480i60", "640x480p60" }, 4, "1920x240p60" },
    { "Global: VScale Mode",        "MiSTer",  "vscale_mode",      NULL,          { "0", "1", "2", "3", "4", "5" }, 6, "0" },
    { "Global: VGA Scaler",         "MiSTer",  "vga_scaler",       NULL,          { "0", "1" },                    2, "0" },
    { "Global: Aspect Ratio",       "MiSTer",  "aspect_ratio",     NULL,          { "auto", "4:3", "16:9", "integer" }, 4, "auto" },
    { "Global: Boot Debug (Logs)",  "MiSTer",  "boot_debug",       NULL,          { "0", "1" },                    2, "0" },
    { "Global: CRT Scanlines",      "MiSTer",  "scanlines",        NULL,          { "0", "25", "50", "75" },       4, "0" },
    { "Global: CRT Shadow Mask",    "MiSTer",  "shadow_mask",      NULL,          { "off", "grille", "slot", "triad" }, 4, "off" },
    { "Global: Default Audio Mode", "MiSTer",  "audio_mode",       NULL,          { "split", "blend", "mute" },    3, "split" },
    { "Global: SMB Auto-Mount",     "MiSTer",  "smb_enabled",      NULL,          { "0", "1" },                    2, "0" },
    { "Dirt Fox: HDMI Audio Mode",  "dirtfox", "audio_mode",       "dirtfox.cfg", { "split", "blend", "mute", "mute_cab0", "mute_cab1" }, 5, "split" },
    { "Dirt Fox: LAN Link Mode",    "dirtfox", "lan_mode",         "dirtfox.cfg", { "local2p", "vring", "ring" },  3, "local2p" },
    { "Dirt Fox: Reconfig Cab 1",   "dirtfox", "reconfig_cab1",    "dirtfox.cfg", { "0", "1" },                    2, "0" },
    { "z86_pc: System RAM (MB)",    "z86_pc",  "ram_mb",           "z86_pc.cfg",  { "16", "32", "64", "128" },     4, "64" },
};
#define NOPTS ((int)(sizeof(opt_items) / sizeof(opt_items[0])))

/* ---------------- Video & Scaler Sub-Menu Items ---------------- */
static const opt_item_t scaler_items[] = {
    { "Scaler Filter (ascal)",      "MiSTer", "scaler_filter", NULL, { "nearest", "sharp_bilinear", "bilinear" }, 3, "sharp_bilinear" },
    { "Hardware TATE Rotation",     "MiSTer", "tate_rotate",   NULL, { "0", "90", "180", "270" },                 4, "0" },
    { "CRT Scanlines (%)",          "MiSTer", "scanlines",     NULL, { "0", "25", "50", "75" },                   4, "0" },
    { "CRT Shadow Mask",            "MiSTer", "shadow_mask",   NULL, { "off", "grille", "slot", "triad" },        4, "off" },
    { "Controller Input + FPS HUD", "MiSTer", "input_hud",     NULL, { "0", "1" },                                2, "0" },
    { "HDMI Output Mode",           "MiSTer", "video_mode",    NULL, { "720p60", "1080p60", "1440p60", "4k30" },  4, "1080p60" },
    { "Aspect Ratio",               "MiSTer", "aspect_ratio",  NULL, { "auto", "4:3", "16:9", "integer" },        4, "auto" },
};
#define NSCALER_OPTS ((int)(sizeof(scaler_items) / sizeof(scaler_items[0])))

/* Lightweight local HTTP helper to apply /api/scaler & poll /api/status (127.0.0.1:8080) */
static int local_http_req(const char *method, const char *path, const char *body,
                          char *resp, size_t resp_cap) {
    if (dryrun) return -1;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct timeval tv = { 0, 120000 }; /* 120 ms timeout */
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(8080);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        close(fd);
        return -1;
    }
    char req[512];
    int rlen;
    if (body && body[0]) {
        rlen = snprintf(req, sizeof(req),
            "%s %s HTTP/1.0\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n\r\n%s",
            method, path, strlen(body), body);
    } else {
        rlen = snprintf(req, sizeof(req),
            "%s %s HTTP/1.0\r\nHost: 127.0.0.1\r\n\r\n", method, path);
    }
    if (rlen <= 0 || send(fd, req, (size_t)rlen, 0) < 0) { close(fd); return -1; }
    if (resp && resp_cap > 1) {
        size_t got = 0;
        ssize_t n;
        while (got + 1 < resp_cap && (n = recv(fd, resp + got, resp_cap - 1 - got, 0)) > 0)
            got += (size_t)n;
        resp[got] = '\0';
    }
    close(fd);
    return 0;
}

static void poll_live_core_fps(void) {
    time_t now = time(NULL);
    if (now == g_live_fps_ts) return;
    g_live_fps_ts = now;
    char resp[1024];
    if (local_http_req("GET", "/api/status", NULL, resp, sizeof(resp)) == 0) {
        const char *p = strstr(resp, "\"core_fps\":");
        if (p) {
            g_live_core_fps = atof(p + 11);
        }
    }
}

/* ---------------- System Menu Items ---------------- */
enum {
    SYS_INFO = 0,
    SYS_BOOT_DEBUG,
    SYS_VIDEO_MODE,
    SYS_UPDATE_CORES,
    SYS_AUDIO_TEST,
    SYS_SMB,
    SYS_LAN_STATUS,
    SYS_NVRAM_BACKUP,
    SYS_SCREENSHOTS,
    SYS_RELOAD,
    SYS_REBOOT,
    SYS_POWEROFF,
    SYS_COUNT
};

static const struct { const char *name; const char *desc; const char *script; } sys_items[SYS_COUNT] = {
    { "System Information",     "ZynqMP board, CPU/RAM/disk, FPGA, power, USB & inputs", "system_info.sh" },
    { "Toggle Boot Debug Logs", "Hide/show Linux boot messages on HDMI (boot_debug)",    NULL },
    { "Display Video Modes",    "Check EDID modes (720p60/1080p60/1440p60/4k30)",        NULL },
    { "Update Cores (Check)",   "Check GitHub manifest for core & platform updates",     "update_cores.sh" },
    { "HDMI Audio L/R Test",    "48 kHz DisplayPort Left (1 kHz) / Right (500 Hz) test", "audio_test.sh" },
    { "SMB / CIFS ROM Shares",  "Check or mount network ROM shares from smb.conf",       "network_smb.sh" },
    { "Dirt Fox LAN Link",      "Check 2P/3P netd daemon status and peer diagnostics",   "lan_link_status.sh" },
    { "NVRAM Backup / List",    "Snapshot /media/fat/config/nvram/ with timestamp",      "nvram_backup.sh" },
    { "Screenshot Gallery",     "Browse /media/fat/screenshots/*.png captures",          NULL },
    { "Reload Menu & Cores",    "Rescan .kvcore manifests, MiSTer.ini, scripts, inputs", NULL },
    { "Reboot KV260",           "Cleanly restart the Kria KV260 Linux & FPGA",           NULL },
    { "Power Off KV260",        "Sync filesystems and halt the Kria KV260",              NULL },
};

/* ---------------- Data Reload ---------------- */
static void load_config_all(void) {
    char ini_path[600];
    rpath(ini_path, sizeof(ini_path), "/media/fat/MiSTer.ini");
    if (mister_ini_load(&ini, ini_path) != 0) {
        mister_ini_init(&ini);
        mister_ini_set(&ini, "MiSTer", "bootcore", "none");
        mister_ini_set(&ini, "MiSTer", "bootcore_timeout", "0");
        mister_ini_set(&ini, "MiSTer", "menu_theme", "mister");
        mister_ini_set(&ini, "MiSTer", "audio_mode", "split");
        mister_ini_set(&ini, "MiSTer", "smb_enabled", "0");
    }
    char cfg[600];
    rpath(cfg, sizeof(cfg), "/media/fat/config/dirtfox.cfg");
    mister_ini_load_cfg(&ini, "dirtfox", cfg);
    rpath(cfg, sizeof(cfg), "/media/fat/config/z86_pc.cfg");
    mister_ini_load_cfg(&ini, "z86_pc", cfg);

    fb_ui_set_theme(&fb, mister_ini_get(&ini, "MiSTer", "menu_theme", "mister"));
}

static void scan_scripts(void) {
    nscripts = 0;
    char dir[600];
    rpath(dir, sizeof(dir), "/media/fat/Scripts");
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && nscripts < MAX_SCRIPTS) {
        size_t l = strlen(e->d_name);
        if (l > 3 && strcasecmp(e->d_name + l - 3, ".sh") == 0) {
            snprintf(scripts[nscripts++], sizeof(scripts[0]), "%s", e->d_name);
        }
    }
    closedir(d);
    if (nscripts > 1) qsort(scripts, (size_t)nscripts, sizeof(scripts[0]), ci_str_cmp);
}

static void scan_inputs_all(void) {
    const char *idir = getenv("KV260_MENU_INPUT_DIR");
    char mdir[600];
    rpath(mdir, sizeof(mdir), "/media/fat/config/inputs");
    input_inventory_scan(&inputs, idir ? idir : "/dev/input", mdir);
}

static void reload_all(void) {
    load_config_all();
    load_favorites();
    load_recents();
    core_catalog_scan(&catalog, root_prefix, "/media/fat");
    scan_scripts();
    scan_inputs_all();
    for (int t = 0; t < TAB_COUNT; t++) {
        if (tab_sel[t] < 0) tab_sel[t] = 0;
    }
    if (catalog.entry_count > 0 && tab_sel[TAB_CORES] >= catalog.entry_count) {
        tab_sel[TAB_CORES] = catalog.entry_count - 1;
    }
    if (nscripts > 0 && tab_sel[TAB_SCRIPTS] >= nscripts) {
        tab_sel[TAB_SCRIPTS] = nscripts - 1;
    }
}

/* ---------------- TTY / Evdev Input ---------------- */
static void kd_graphics(bool on) {
    if (kd_tty < 0) return;
    ioctl(kd_tty, KDSETMODE, on ? KD_GRAPHICS : KD_TEXT);
}

static void restore_tty(void) {
    kd_graphics(false);
    if (tio_saved) tcsetattr(STDIN_FILENO, TCSANOW, &saved_tio);
    if (!fb.fake) {
        printf("\033[?25h");
        fflush(stdout);
    }
}

static void unblank_fb(void) {
    if (fb.fake) return;
    int fd = open("/sys/class/graphics/fb0/blank", O_WRONLY);
    if (fd >= 0) {
        if (write(fd, "0", 1) < 0) {}
        close(fd);
    }
}

static void open_evdevs(void) {
    for (int i = 0; i < nev; i++) close(evfd[i]);
    nev = 0;
    const char *dir = getenv("KV260_MENU_INPUT_DIR");
    if (!dir || !dir[0]) dir = "/dev/input";
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && nev < MAX_EVDEVS) {
        if (strncmp(e->d_name, "event", 5) != 0) continue;
        char p[512];
        snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
        int fd = open(p, O_RDONLY | O_NONBLOCK);
        if (fd >= 0) evfd[nev++] = fd;
    }
    closedir(d);
}

static int key_to_action(int c, int *esc_state) {
    if (*esc_state == 1) {
        if (c == '[' || c == 'O') { *esc_state = 2; return ACT_NONE; }
        *esc_state = 0;
        return ACT_BACK;
    }
    if (*esc_state == 2) {
        *esc_state = 0;
        if (c == 'A') return ACT_UP;
        if (c == 'B') return ACT_DOWN;
        if (c == 'C') return ACT_RIGHT;
        if (c == 'D') return ACT_LEFT;
        return ACT_NONE;
    }
    switch (c) {
    case 0x1b: *esc_state = 1; return ACT_NONE;
    case '\t': return ACT_TAB_NEXT;
    case '\r': case '\n': case ' ': return ACT_SELECT;
    case 'w': case 'W': case 'k': return ACT_UP;
    case 's': case 'S': case 'j': return ACT_DOWN;
    case 'a': case 'A': case 'h': return ACT_LEFT;
    case 'd': case 'D': case 'l': return ACT_RIGHT;
    case '[': cat_filter_idx = (cat_filter_idx + NCAT_FILTERS - 1) % NCAT_FILTERS; tab_sel[TAB_CORES] = 0; return ACT_NONE;
    case ']': cat_filter_idx = (cat_filter_idx + 1) % NCAT_FILTERS; tab_sel[TAB_CORES] = 0; return ACT_NONE;
    case 'f': case 'F':
        if (cur_tab == TAB_CORES) {
            int idx_map[CORE_MAX_ENTRIES]; int nvis = filtered_cores(idx_map, CORE_MAX_ENTRIES);
            if (tab_sel[TAB_CORES] >= 0 && tab_sel[TAB_CORES] < nvis) {
                const char *cid = catalog.entries[idx_map[tab_sel[TAB_CORES]]].id;
                toggle_favorite(cid);
                show_toast(is_favorite(cid) ? "Added to Favorites" : "Removed from Favorites");
            }
        }
        return ACT_NONE;
    case 'p': case 'P': take_screenshot(); show_toast("Screenshot saved!"); return ACT_NONE;
    case 'q': case 'Q': return ACT_QUIT;
    }
    return ACT_NONE;
}

static int ev_to_action(const struct input_event *ev) {
    if (ev->type == EV_KEY && ev->value == 1) {
        switch (ev->code) {
        case KEY_UP: case BTN_DPAD_UP: return ACT_UP;
        case KEY_DOWN: case BTN_DPAD_DOWN: return ACT_DOWN;
        case KEY_LEFT: case BTN_DPAD_LEFT: case BTN_TL: return ACT_LEFT;
        case KEY_RIGHT: case BTN_DPAD_RIGHT: case BTN_TR: return ACT_RIGHT;
        case KEY_TAB: return ACT_TAB_NEXT;
        case KEY_ENTER: case KEY_KPENTER: case KEY_SPACE:
        case BTN_SOUTH: case BTN_START: case BTN_TRIGGER: return ACT_SELECT;
        case KEY_ESC: case KEY_BACKSPACE: case BTN_EAST: case BTN_SELECT: case BTN_MODE: return ACT_BACK;
        }
    } else if (ev->type == EV_ABS) {
        if (ev->code == ABS_HAT0Y || ev->code == ABS_Y) {
            if (ev->value < (ev->code == ABS_Y ? -12000 : 0)) return ACT_UP;
            if (ev->value > (ev->code == ABS_Y ? 12000 : 0)) return ACT_DOWN;
        } else if (ev->code == ABS_HAT0X || ev->code == ABS_X) {
            if (ev->value < (ev->code == ABS_X ? -12000 : 0)) return ACT_LEFT;
            if (ev->value > (ev->code == ABS_X ? 12000 : 0)) return ACT_RIGHT;
        }
    }
    return ACT_NONE;
}

/* ---------------- Rendering ---------------- */
static void draw_header(void) {
    fb_ui_clear(&fb, fb.theme.bg);
    /* Top bar */
    fb_ui_fill_rect(&fb, 0, 0, (int)fb.w, 108, fb.theme.panel);
    fb_ui_fill_rect(&fb, 0, 106, (int)fb.w, 3, fb.theme.accent);

    fb_ui_draw_text(&fb, 44, 26, "KV260 MiSTer v4", 4, fb.theme.accent);
    hw_telemetry_read(&telem, NULL);
    hw_telemetry_format_bar(&telem, telem_bar, sizeof(telem_bar));
    fb_ui_draw_text(&fb, 48, 68, telem_bar[0] ? telem_bar : "AMD Kria ZynqMP FPGA Platform  |  /media/fat", 2, fb.theme.text_dim);

    if (toast_msg[0] && time(NULL) <= toast_until) {
        int tw = fb_ui_text_width(toast_msg, 2) + 32;
        int tx0 = (int)fb.w - tw - 36;
        fb_ui_fill_rect(&fb, tx0, 114, tw, 36, fb.theme.accent_bg);
        fb_ui_draw_border(&fb, tx0, 114, tw, 36, 2, fb.theme.accent);
        fb_ui_draw_text(&fb, tx0 + 16, 124, toast_msg, 2, fb.theme.text);
    }
    /* Tab strip on right (6 tabs fit comfortably across 1920px) */
    int tx = 660;
    for (int t = 0; t < TAB_COUNT; t++) {
        int tw = fb_ui_text_width(tab_names[t], 2) + 26;
        bool active = (t == cur_tab);
        fb_ui_fill_rect(&fb, tx, 28, tw, 52, active ? fb.theme.accent_bg : fb.theme.panel_alt);
        fb_ui_draw_border(&fb, tx, 28, tw, 52, 2, active ? fb.theme.accent : fb.theme.border);
        fb_ui_draw_text(&fb, tx + 13, 46, tab_names[t], 2, active ? fb.theme.text : fb.theme.text_dim);
        tx += tw + 10;
    }
}

static void draw_footer(const char *help) {
    int fy = (int)fb.h - 92;
    fb_ui_fill_rect(&fb, 0, fy, (int)fb.w, 92, fb.theme.panel);
    fb_ui_fill_rect(&fb, 0, fy, (int)fb.w, 2, fb.theme.border);

    if (boot_countdown > 0 && boot_target_idx >= 0 && boot_target_idx < catalog.entry_count) {
        char msg[200];
        snprintf(msg, sizeof(msg), "Auto-booting %s in %ds (press any key to cancel)...",
                 catalog.entries[boot_target_idx].name, boot_countdown);
        fb_ui_draw_text(&fb, 48, fy + 16, msg, 2, fb.theme.warn);
    } else if (status_msg[0]) {
        fb_ui_draw_text_max(&fb, 48, fy + 16, status_msg, 2, fb.theme.ok, (int)fb.w - 96);
    } else {
        poll_live_core_fps();
        char pwr_s[48], fps_s[48], info[240];
        if (telem.has_power) snprintf(pwr_s, sizeof(pwr_s), "%.2fW", telem.power_w);
        else                 snprintf(pwr_s, sizeof(pwr_s), "N/A");
        if (g_live_core_fps > 0.5) snprintf(fps_s, sizeof(fps_s), "%.2f Hz", g_live_core_fps);
        else                       snprintf(fps_s, sizeof(fps_s), "60.00 Hz (menu)");
        snprintf(info, sizeof(info),
                 "Cores: %d  |  Inputs: %d  |  INA260: %s  |  Core FPS: %s  |  Scaler: %s  TATE: %s deg",
                 catalog.entry_count, inputs.count, pwr_s, fps_s,
                 mister_ini_get(&ini, "MiSTer", "scaler_filter", "sharp_bilinear"),
                 mister_ini_get(&ini, "MiSTer", "tate_rotate", "0"));
        fb_ui_draw_text_max(&fb, 48, fy + 16, info, 2, fb.theme.text_dim, (int)fb.w - 96);
    }
    fb_ui_draw_text(&fb, 48, fy + 54, help, 2, fb.theme.text_dim);
}

static void render_cores_tab(void) {
    int bx = 64, by = 136, bw = (int)fb.w - 128, bh = (int)fb.h - 252;
    fb_ui_fill_rect(&fb, bx, by, bw, bh, fb.theme.panel);
    fb_ui_draw_border(&fb, bx, by, bw, bh, 2, fb.theme.border);

    /* Category / Favorites / Recents filter bar */
    int fx = bx + 20, fy = by + 14;
    for (int f = 0; f < NCAT_FILTERS; f++) {
        int fw = fb_ui_text_width(cat_filters[f], 2) + 28;
        bool act = (f == cat_filter_idx);
        fb_ui_fill_rect(&fb, fx, fy, fw, 36, act ? fb.theme.accent_bg : fb.theme.panel_alt);
        fb_ui_draw_border(&fb, fx, fy, fw, 36, 2, act ? fb.theme.accent : fb.theme.border);
        fb_ui_draw_text(&fb, fx + 14, fy + 10, cat_filters[f], 2, act ? fb.theme.text : fb.theme.text_dim);
        fx += fw + 10;
    }
    const char *wp = mister_ini_get(&ini, "MiSTer", "wallpaper", "/media/fat/menu.png");
    if (path_exists(wp)) {
        fb_ui_draw_text(&fb, bx + bw - 240, fy + 10, "[Wallpaper Active]", 2, fb.theme.ok);
    }

    int idx_map[CORE_MAX_ENTRIES];
    int nvis = filtered_cores(idx_map, CORE_MAX_ENTRIES);
    if (nvis == 0) {
        fb_ui_draw_text(&fb, bx + 40, by + 76, "No cores match this filter. Press [ or ] to switch folder/category.", 2, fb.theme.warn);
        return;
    }

    int row_h = 80;
    int max_vis = (bh - 76) / row_h;
    int sel = tab_sel[TAB_CORES];
    if (sel >= nvis) sel = tab_sel[TAB_CORES] = nvis - 1;
    int first = (sel >= max_vis) ? (sel - max_vis + 1) : 0;

    for (int v = 0; v < max_vis && first + v < nvis; v++) {
        int ci = idx_map[first + v];
        const core_menu_entry_t *ent = &catalog.entries[ci];
        int ry = by + 64 + v * row_h;
        bool is_sel = (first + v == sel);

        fb_ui_fill_rect(&fb, bx + 16, ry, bw - 32, row_h - 8, is_sel ? fb.theme.accent_bg : fb.theme.panel_alt);
        if (is_sel) fb_ui_draw_border(&fb, bx + 16, ry, bw - 32, row_h - 8, 2, fb.theme.accent);

        const char *icon = "[SYS]";
        if (strcasecmp(ent->category, "Arcade") == 0)   icon = "[ARC]";
        else if (strcasecmp(ent->category, "Computer") == 0) icon = "[PC] ";
        else if (strcasecmp(ent->category, "Console") == 0)  icon = "[CON]";
        char badge[64];
        snprintf(badge, sizeof(badge), "%s%s %s", is_favorite(ent->id) ? "* " : "  ", icon, ent->category);
        fb_ui_draw_text(&fb, bx + 28, ry + 26, badge, 2, is_sel ? fb.theme.accent : fb.theme.text_dim);

        fb_ui_draw_text_max(&fb, bx + 300, ry + 10, ent->name, 3, fb.theme.text, bw - 350);
        fb_ui_draw_text_max(&fb, bx + 300, ry + 44, ent->description, 2, fb.theme.text_dim, bw - 350);
    }
}

static void render_scaler_tab(void) {
    int bx = 64, by = 136, bw = (int)fb.w - 128, bh = (int)fb.h - 252;
    fb_ui_fill_rect(&fb, bx, by, bw, bh, fb.theme.panel);
    fb_ui_draw_border(&fb, bx, by, bw, bh, 2, fb.theme.border);

    fb_ui_draw_text(&fb, bx + 32, by + 18,
                    "Video & Scaler Settings (Persists to MiSTer.ini + Live /api/scaler Apply)",
                    2, fb.theme.accent);

    int row_h = 68;
    int sel = tab_sel[TAB_SCALER];
    for (int i = 0; i < NSCALER_OPTS; i++) {
        int ry = by + 58 + i * row_h;
        bool is_sel = (i == sel);
        fb_ui_fill_rect(&fb, bx + 20, ry, bw - 40, row_h - 10, is_sel ? fb.theme.accent_bg : fb.theme.panel_alt);
        if (is_sel) fb_ui_draw_border(&fb, bx + 20, ry, bw - 40, row_h - 10, 2, fb.theme.accent);

        const char *val = mister_ini_get(&ini, scaler_items[i].section, scaler_items[i].key, scaler_items[i].def);
        fb_ui_draw_text(&fb, bx + 40, ry + 18, scaler_items[i].label, 3, fb.theme.text);

        char vbuf[96];
        if (strcmp(scaler_items[i].key, "input_hud") == 0)
            snprintf(vbuf, sizeof(vbuf), "<  %s  >", strcmp(val, "1") == 0 ? "ON" : "OFF");
        else if (strcmp(scaler_items[i].key, "tate_rotate") == 0)
            snprintf(vbuf, sizeof(vbuf), "<  %s deg  >", val);
        else if (strcmp(scaler_items[i].key, "scanlines") == 0)
            snprintf(vbuf, sizeof(vbuf), "<  %s%%  >", val);
        else
            snprintf(vbuf, sizeof(vbuf), "<  %s  >", val);
        int vw = fb_ui_text_width(vbuf, 3);
        fb_ui_draw_text(&fb, bx + bw - 56 - vw, ry + 18, vbuf, 3, is_sel ? fb.theme.accent : fb.theme.ok);
    }
}

static void handle_scaler_cycle(int idx) {
    if (idx < 0 || idx >= NSCALER_OPTS) return;
    const opt_item_t *o = &scaler_items[idx];
    const char *cur = mister_ini_get(&ini, o->section, o->key, o->def);
    int pos = 0;
    for (int i = 0; i < o->nchoices; i++) {
        if (strcasecmp(cur, o->choices[i]) == 0) { pos = i; break; }
    }
    const char *next = o->choices[(pos + 1) % o->nchoices];
    mister_ini_set(&ini, o->section, o->key, next);

    ensure_dir("/media/fat");
    char ini_path[600];
    rpath(ini_path, sizeof(ini_path), "/media/fat/MiSTer.ini");
    mister_ini_save(&ini, ini_path);

    /* Apply live via local kv260-webui POST /api/scaler */
    char body[256];
    snprintf(body, sizeof(body),
             "{\"filter\":\"%s\",\"rotate\":\"%s\",\"scanlines\":\"%s\",\"input_hud\":\"%s\"}",
             mister_ini_get(&ini, "MiSTer", "scaler_filter", "sharp_bilinear"),
             mister_ini_get(&ini, "MiSTer", "tate_rotate", "0"),
             mister_ini_get(&ini, "MiSTer", "scanlines", "0"),
             mister_ini_get(&ini, "MiSTer", "input_hud", "0"));
    int rc = local_http_req("POST", "/api/scaler", body, NULL, 0);
    snprintf(status_msg, sizeof(status_msg), "Scaler: %s = %s (%s)",
             o->key, next, (rc == 0) ? "saved + applied live" : "saved to MiSTer.ini");
    logmsg("scaler: %s=%s live=%d", o->key, next, (rc == 0) ? 1 : 0);
}

static void render_options_tab(void) {
    int bx = 64, by = 136, bw = (int)fb.w - 128, bh = (int)fb.h - 252;
    fb_ui_fill_rect(&fb, bx, by, bw, bh, fb.theme.panel);
    fb_ui_draw_border(&fb, bx, by, bw, bh, 2, fb.theme.border);

    fb_ui_draw_text(&fb, bx + 32, by + 18, "Persistent Settings (/media/fat/MiSTer.ini & /media/fat/config/<core>.cfg)", 2, fb.theme.accent);

    int row_h = 56;
    int max_vis = (bh - 70) / row_h;
    int sel = tab_sel[TAB_OPTIONS];
    int first = (sel >= max_vis) ? (sel - max_vis + 1) : 0;
    for (int v = 0; v < max_vis && first + v < NOPTS; v++) {
        int i = first + v;
        int ry = by + 54 + v * row_h;
        bool is_sel = (i == sel);
        fb_ui_fill_rect(&fb, bx + 20, ry, bw - 40, row_h - 8, is_sel ? fb.theme.accent_bg : fb.theme.panel_alt);
        if (is_sel) fb_ui_draw_border(&fb, bx + 20, ry, bw - 40, row_h - 8, 2, fb.theme.accent);

        const char *val = mister_ini_get(&ini, opt_items[i].section, opt_items[i].key, opt_items[i].def);
        fb_ui_draw_text(&fb, bx + 40, ry + 20, opt_items[i].label, 2, fb.theme.text);

        char vbuf[96];
        snprintf(vbuf, sizeof(vbuf), "<  %s  >", val);
        int vw = fb_ui_text_width(vbuf, 2);
        fb_ui_draw_text(&fb, bx + bw - 56 - vw, ry + 20, vbuf, 2, is_sel ? fb.theme.accent : fb.theme.ok);
    }
}

static void render_scripts_tab(void) {
    int bx = 64, by = 136, bw = (int)fb.w - 128, bh = (int)fb.h - 252;
    fb_ui_fill_rect(&fb, bx, by, bw, bh, fb.theme.panel);
    fb_ui_draw_border(&fb, bx, by, bw, bh, 2, fb.theme.border);

    fb_ui_draw_text(&fb, bx + 32, by + 18, "MiSTer Utility Scripts (/media/fat/Scripts/*.sh)", 2, fb.theme.accent);

    if (nscripts == 0) {
        fb_ui_draw_text(&fb, bx + 32, by + 70, "No scripts found in /media/fat/Scripts/.", 2, fb.theme.warn);
        return;
    }

    int row_h = 68;
    int max_vis = (bh - 80) / row_h;
    int sel = tab_sel[TAB_SCRIPTS];
    int first = (sel >= max_vis) ? (sel - max_vis + 1) : 0;

    for (int v = 0; v < max_vis && first + v < nscripts; v++) {
        int i = first + v;
        int ry = by + 58 + v * row_h;
        bool is_sel = (i == sel);
        fb_ui_fill_rect(&fb, bx + 20, ry, bw - 40, row_h - 8, is_sel ? fb.theme.accent_bg : fb.theme.panel_alt);
        if (is_sel) fb_ui_draw_border(&fb, bx + 20, ry, bw - 40, row_h - 8, 2, fb.theme.accent);

        fb_ui_draw_text(&fb, bx + 40, ry + 18, scripts[i], 3, fb.theme.text);
        fb_ui_draw_text(&fb, bx + bw - 260, ry + 22, "[Enter: Run]", 2, is_sel ? fb.theme.accent : fb.theme.text_dim);
    }
}

static void render_controllers_tab(void) {
    int bx = 64, by = 136, bw = (int)fb.w - 128, bh = (int)fb.h - 252;
    fb_ui_fill_rect(&fb, bx, by, bw, bh, fb.theme.panel);
    fb_ui_draw_border(&fb, bx, by, bw, bh, 2, fb.theme.border);

    fb_ui_draw_text(&fb, bx + 32, by + 18, "Connected USB & Bluetooth Input Devices (/media/fat/config/inputs/)", 2, fb.theme.accent);

    /* Action rows at top */
    static const char *actions[5] = {
        "Interactive Gamepad / Keyboard Remap Wizard (MiSTer .map)",
        "Launch Bluetooth Controller Pairing (bt_pair.sh)",
        "Swap Player 1 / Player 2 Controller Slots",
        "Save Default MiSTer .map for P1 Device",
        "Rescan USB & Bluetooth Controllers"
    };
    int sel = tab_sel[TAB_CONTROLLERS];
    for (int i = 0; i < 5; i++) {
        int ry = by + 52 + i * 50;
        bool is_sel = (i == sel);
        fb_ui_fill_rect(&fb, bx + 20, ry, bw - 40, 48, is_sel ? fb.theme.accent_bg : fb.theme.panel_alt);
        if (is_sel) fb_ui_draw_border(&fb, bx + 20, ry, bw - 40, 48, 2, fb.theme.accent);
        fb_ui_draw_text(&fb, bx + 40, ry + 15, actions[i], 2, fb.theme.text);
    }

    int dy = by + 312;
    fb_ui_draw_text(&fb, bx + 32, dy, "Detected evdev Devices:", 2, fb.theme.accent);
    dy += 34;

    if (inputs.count == 0) {
        fb_ui_draw_text(&fb, bx + 32, dy, "(no /dev/input/event* devices found)", 2, fb.theme.text_dim);
        return;
    }

    int max_show = 7;
    for (int i = 0; i < inputs.count && i < max_show; i++) {
        const input_device_info_t *d = &inputs.devs[i];
        char line[220];
        const char *slot_s = d->slot == 1 ? "[P1]" : d->slot == 2 ? "[P2]" : "[--]";
        const char *kind_s = d->is_gamepad ? "Gamepad" : d->is_keyboard ? "Keyboard" : "HID";
        snprintf(line, sizeof(line), "%s %-9s %-9s %04x:%04x  %-34.34s %s",
                 slot_s, input_bus_name(d->bustype), kind_s,
                 (unsigned)d->vendor, (unsigned)d->product,
                 d->name, d->has_map ? "[MAP SAVED]" : "");
        fb_ui_draw_text_max(&fb, bx + 32, dy + i * 36, line, 2,
                            d->slot ? fb.theme.ok : fb.theme.text_dim, bw - 64);
    }
}

static void render_system_tab(void) {
    int bx = 64, by = 136, bw = (int)fb.w - 128, bh = (int)fb.h - 252;
    fb_ui_fill_rect(&fb, bx, by, bw, bh, fb.theme.panel);
    fb_ui_draw_border(&fb, bx, by, bw, bh, 2, fb.theme.border);

    int row_h = 72;
    int max_vis = (bh - 32) / row_h;
    int sel = tab_sel[TAB_SYSTEM];
    int first = (sel >= max_vis) ? (sel - max_vis + 1) : 0;
    for (int v = 0; v < max_vis && first + v < SYS_COUNT; v++) {
        int i = first + v;
        int ry = by + 16 + v * row_h;
        bool is_sel = (i == sel);
        fb_ui_fill_rect(&fb, bx + 20, ry, bw - 40, row_h - 8, is_sel ? fb.theme.accent_bg : fb.theme.panel_alt);
        if (is_sel) fb_ui_draw_border(&fb, bx + 20, ry, bw - 40, row_h - 8, 2, fb.theme.accent);
        fb_ui_draw_text(&fb, bx + 40, ry + 12, sys_items[i].name, 3, fb.theme.text);
        fb_ui_draw_text(&fb, bx + 40, ry + 44, sys_items[i].desc, 2, fb.theme.text_dim);
    }
}

static void render(void) {
    if (!fb.mem) return;
    draw_header();
    switch (cur_tab) {
    case TAB_CORES:
        render_cores_tab();
        draw_footer("Up/Down: core   [/]: filter   F: favorite   P: screenshot   Tab: switch tab   Enter/A: launch");
        break;
    case TAB_SCALER:
        render_scaler_tab();
        draw_footer("Up/Down: select setting   Enter/A: cycle, save & apply live (/api/scaler)   Tab: switch tab");
        break;
    case TAB_OPTIONS:
        render_options_tab();
        draw_footer("Up/Down: select option   Enter/A: cycle & save to MiSTer.ini   Left/Right or Tab: switch tab");
        break;
    case TAB_SCRIPTS:
        render_scripts_tab();
        draw_footer("Up/Down: select script   Enter/A: run in live console   Left/Right or Tab: switch tab");
        break;
    case TAB_CONTROLLERS:
        render_controllers_tab();
        draw_footer("Up/Down: select action   Enter/A: execute   Left/Right or Tab: switch tab");
        break;
    case TAB_SYSTEM:
        render_system_tab();
        draw_footer("Up/Down: select item   Enter/A: execute   Left/Right or Tab: switch tab");
        break;
    }
    fb_ui_dump_frame(&fb);
}

/* ---------------- Live Framebuffer Script Console ---------------- */
static void render_console(const char *title, char lines[TERM_LINES][TERM_COLS], int nlines, bool finished, int rc) {
    if (!fb.mem) return;
    fb_ui_clear(&fb, fb.theme.term_bg);
    fb_ui_fill_rect(&fb, 0, 0, (int)fb.w, 72, fb.theme.panel);
    fb_ui_fill_rect(&fb, 0, 70, (int)fb.w, 3, fb.theme.accent);
    char hdr[180];
    snprintf(hdr, sizeof(hdr), "Script Console: %s", title);
    fb_ui_draw_text_max(&fb, 36, 22, hdr, 3, fb.theme.accent, (int)fb.w - 72);

    int y = 92;
    for (int i = 0; i < nlines && i < TERM_LINES; i++) {
        fb_ui_draw_text_max(&fb, 36, y + i * 24, lines[i], 2, fb.theme.term_fg, (int)fb.w - 72);
    }

    int fy = (int)fb.h - 68;
    fb_ui_fill_rect(&fb, 0, fy, (int)fb.w, 68, fb.theme.panel);
    fb_ui_fill_rect(&fb, 0, fy, (int)fb.w, 2, fb.theme.border);
    if (finished) {
        char fmsg[160];
        snprintf(fmsg, sizeof(fmsg), "Finished (exit=%d). Press any key or gamepad button to return to menu...", rc);
        fb_ui_draw_text(&fb, 36, fy + 22, fmsg, 2, rc == 0 ? fb.theme.ok : fb.theme.warn);
    } else {
        fb_ui_draw_text(&fb, 36, fy + 22, "Running script...", 2, fb.theme.text_dim);
    }
    fb_ui_dump_frame(&fb);
}

static void term_push_line(char lines[TERM_LINES][TERM_COLS], int *nlines, const char *raw) {
    char clean[TERM_COLS];
    int o = 0;
    bool in_esc = false;
    for (const char *p = raw; *p && o < TERM_COLS - 1; p++) {
        if (*p == 0x1b) { in_esc = true; continue; }
        if (in_esc) {
            if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) in_esc = false;
            continue;
        }
        if (*p == '\t') {
            int sp = 4 - (o % 4);
            while (sp-- > 0 && o < TERM_COLS - 1) clean[o++] = ' ';
        } else if ((unsigned char)*p >= 32 && (unsigned char)*p < 127) {
            clean[o++] = *p;
        }
    }
    clean[o] = '\0';

    if (*nlines < TERM_LINES) {
        snprintf(lines[*nlines], TERM_COLS, "%s", clean);
        (*nlines)++;
    } else {
        memmove(lines[0], lines[1], (TERM_LINES - 1) * TERM_COLS);
        snprintf(lines[TERM_LINES - 1], TERM_COLS, "%s", clean);
    }
}

static void wait_any_key(void) {
    if (once_mode || dryrun) return;
    int esc = 0;
    while (1) {
        struct pollfd p[MAX_EVDEVS + 1];
        int np = 0, kidx = -1;
        if (keyfd >= 0) { p[np].fd = keyfd; p[np].events = POLLIN; kidx = np++; }
        int eb = np;
        for (int i = 0; i < nev; i++) { p[np].fd = evfd[i]; p[np].events = POLLIN; np++; }
        if (poll(p, (nfds_t)np, 500) <= 0) continue;
        if (kidx >= 0 && (p[kidx].revents & POLLIN)) {
            unsigned char b[16];
            if (read(keyfd, b, sizeof(b)) > 0) { (void)esc; return; }
        }
        for (int i = 0; i < nev; i++) {
            if (!(p[eb + i].revents & POLLIN)) continue;
            struct input_event ev;
            while (read(evfd[i], &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
                if (ev.type == EV_KEY && ev.value == 1) return;
            }
        }
    }
}

static void run_script_console(const char *script_name) {
    char full[600];
    snprintf(full, sizeof(full), "%s/media/fat/Scripts/%s", root_prefix, script_name);
    logmsg("script: %s%s", dryrun ? "(dryrun) " : "", full);

    char lines[TERM_LINES][TERM_COLS];
    memset(lines, 0, sizeof(lines));
    int nlines = 0;
    term_push_line(lines, &nlines, full);
    render_console(script_name, lines, nlines, false, 0);

    if (access(full, R_OK) != 0) {
        term_push_line(lines, &nlines, "ERROR: Script not found.");
        render_console(script_name, lines, nlines, true, 127);
        wait_any_key();
        return;
    }

    int pfd[2];
    if (pipe(pfd) != 0) return;

    pid_t pid = fork();
    if (pid == 0) {
        close(pfd[0]);
        dup2(pfd[1], STDOUT_FILENO);
        dup2(pfd[1], STDERR_FILENO);
        close(pfd[1]);
        setenv("KV260_MENU_NONINTERACTIVE", "1", 1);
        if (root_prefix[0]) setenv("KV260_FAT_ROOT", root_prefix, 1);
        execl("/bin/sh", "sh", full, (char *)NULL);
        _exit(127);
    }
    close(pfd[1]);

    FILE *fp = fdopen(pfd[0], "r");
    char buf[512];
    while (fp && fgets(buf, sizeof(buf), fp)) {
        term_push_line(lines, &nlines, buf);
        render_console(script_name, lines, nlines, false, 0);
    }
    if (fp) fclose(fp);
    else close(pfd[0]);

    int st = 0;
    waitpid(pid, &st, 0);
    int rc = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
    render_console(script_name, lines, nlines, true, rc);
    snprintf(status_msg, sizeof(status_msg), "Script %s exited (%d)", script_name, rc);
    wait_any_key();
}

/* ---------------- Core Launching ---------------- */
static int run_child(char *const argv[]) {
    char cmd[512] = "";
    for (int i = 0; argv[i]; i++) {
        strncat(cmd, argv[i], sizeof(cmd) - strlen(cmd) - 2);
        strcat(cmd, " ");
    }
    logmsg("launch: %s%s", dryrun ? "(dryrun) " : "", cmd);
    if (dryrun) return 0;

    pid_t pid = fork();
    if (pid == 0) {
        input_hotplug_close(&hotplug);
    restore_tty();
        execv(argv[0], argv);
        perror(argv[0]);
        _exit(127);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    if (tio_saved) {
        struct termios t = saved_tio;
        cfmakeraw(&t);
        t.c_cc[VMIN] = 0;
        t.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSANOW, &t);
    }
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static void launch_core_entry(int idx) {
    if (idx < 0 || idx >= catalog.entry_count) return;
    const core_menu_entry_t *ent = &catalog.entries[idx];
    const core_manifest_t *m = &catalog.items[ent->manifest_idx];

    snprintf(status_msg, sizeof(status_msg), "Starting %s...", ent->name);
    render();

    char runner[600];
    if (path_exists("/usr/local/bin/kv260-core-run")) {
        rpath(runner, sizeof(runner), "/usr/local/bin/kv260-core-run");
        char *a[] = { runner, (char *)m->manifest_path, (char *)(ent->disk[0] ? ent->disk : ""), NULL };
        int rc = run_child(a);
        snprintf(status_msg, sizeof(status_msg), "%s exited (status %d)", ent->name, rc);
    } else {
        char launcher[600];
        rpath(launcher, sizeof(launcher), m->launcher);
        char *a[] = { launcher, (char *)(ent->disk[0] ? ent->disk : NULL), NULL };
        int rc = run_child(a);
        snprintf(status_msg, sizeof(status_msg), "%s exited (status %d)", ent->name, rc);
    }

    fb_ui_reopen(&fb);
    unblank_fb();
    kd_graphics(true);
    open_evdevs();
    input_hotplug_init(&hotplug, "/dev/input");
}

/* ---------------- Actions ---------------- */
static void handle_option_cycle(int idx) {
    if (idx < 0 || idx >= NOPTS) return;
    const opt_item_t *o = &opt_items[idx];
    const char *cur = mister_ini_get(&ini, o->section, o->key, o->def);
    int pos = 0;
    for (int i = 0; i < o->nchoices; i++) {
        if (strcasecmp(cur, o->choices[i]) == 0) { pos = i; break; }
    }
    const char *next = o->choices[(pos + 1) % o->nchoices];
    mister_ini_set(&ini, o->section, o->key, next);

    ensure_dir("/media/fat");
    ensure_dir("/media/fat/config");
    char ini_path[600];
    rpath(ini_path, sizeof(ini_path), "/media/fat/MiSTer.ini");
    mister_ini_save(&ini, ini_path);

    if (o->cfg_file) {
        char cfg_path[600], rel[160];
        snprintf(rel, sizeof(rel), "/media/fat/config/%s", o->cfg_file);
        rpath(cfg_path, sizeof(cfg_path), rel);
        mister_ini_save_cfg(&ini, o->section, cfg_path);
    }
    if (strcmp(o->key, "menu_theme") == 0) {
        fb_ui_set_theme(&fb, next);
    }
    if (!dryrun && (strcmp(o->key, "boot_debug") == 0 || strcmp(o->key, "video_mode") == 0) &&
        path_exists("/usr/local/bin/kv260-boot-config")) {
        char bc[600];
        rpath(bc, sizeof(bc), "/usr/local/bin/kv260-boot-config");
        char *a[] = { bc, "--apply", NULL };
        run_child(a);
    }
    snprintf(status_msg, sizeof(status_msg), "Saved [%s] %s = %s", o->section, o->key, next);
    logmsg("option: [%s] %s=%s", o->section, o->key, next);
}

static void run_remap_wizard(void) {
    uint16_t vid = 0x0000, pid = 0x0000;
    bool is_kbd = true;
    const char *dname = "Keyboard / Default";
    if (inputs.p1_idx >= 0 && inputs.p1_idx < inputs.count) {
        const input_device_info_t *d = &inputs.devs[inputs.p1_idx];
        vid = d->vendor; pid = d->product; is_kbd = d->is_keyboard && !d->is_gamepad; dname = d->name;
    }
    input_map_t m;
    if (is_kbd) input_map_keyboard_defaults(&m, vid, pid, dname);
    else input_map_defaults(&m, vid, pid, dname);

    for (int step = 0; step < MAP_BTN_COUNT; step++) {
        if (fb.mem) {
            int mx = 360, my = 260, mw = (int)fb.w - 720, mh = 420;
            fb_ui_fill_rect(&fb, mx, my, mw, mh, fb.theme.panel);
            fb_ui_draw_border(&fb, mx, my, mw, mh, 3, fb.theme.accent);
            fb_ui_draw_text(&fb, mx + 40, my + 32, "MiSTer Interactive Input Remap Wizard", 3, fb.theme.accent);
            char devline[160];
            snprintf(devline, sizeof(devline), "Device: %s (%04x:%04x)", dname, (unsigned)vid, (unsigned)pid);
            fb_ui_draw_text_max(&fb, mx + 40, my + 86, devline, 2, fb.theme.text_dim, mw - 80);
            char prompt[160];
            snprintf(prompt, sizeof(prompt), "Step %d/%d: Press button/key for  [ %s ]",
                     step + 1, (int)MAP_BTN_COUNT, input_btn_name((input_logical_btn_t)step));
            fb_ui_draw_text(&fb, mx + 40, my + 160, prompt, 3, fb.theme.text);
            char curcode[96];
            snprintf(curcode, sizeof(curcode), "Current evdev code: %d", m.codes[step]);
            fb_ui_draw_text(&fb, mx + 40, my + 224, curcode, 2, fb.theme.ok);
            fb_ui_draw_text(&fb, mx + 40, my + 310, "Space: Skip   Backspace: Clear   Esc: Cancel & Discard", 2, fb.theme.text_dim);
            fb_ui_dump_frame(&fb);
        }
        if (once_mode || dryrun) break;
        bool done = false, cancel = false;
        while (!done) {
            struct pollfd p[MAX_EVDEVS + 1];
            int np = 0, kidx = -1;
            if (keyfd >= 0) { p[np].fd = keyfd; p[np].events = POLLIN; kidx = np++; }
            int eb = np;
            for (int i = 0; i < nev; i++) { p[np].fd = evfd[i]; p[np].events = POLLIN; np++; }
            if (poll(p, (nfds_t)np, 200) <= 0) continue;
            if (kidx >= 0 && (p[kidx].revents & POLLIN)) {
                unsigned char ch = 0;
                if (read(keyfd, &ch, 1) == 1) {
                    if (ch == 0x1b) { cancel = true; done = true; }
                    else if (ch == ' ') { done = true; }
                    else if (ch == 0x7f || ch == 0x08) { m.codes[step] = -1; done = true; }
                }
            }
            for (int i = 0; i < nev && !done; i++) {
                if (!(p[eb + i].revents & POLLIN)) continue;
                struct input_event ev;
                if (read(evfd[i], &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
                    if (ev.type == EV_KEY && ev.value == 1) {
                        if (ev.code == KEY_ESC) { cancel = true; done = true; }
                        else if (ev.code == KEY_SPACE) { done = true; }
                        else if (ev.code == KEY_BACKSPACE) { m.codes[step] = -1; done = true; }
                        else { m.codes[step] = (int)ev.code; done = true; }
                    }
                }
            }
        }
        if (cancel) {
            snprintf(status_msg, sizeof(status_msg), "Input remap cancelled");
            return;
        }
    }
    ensure_dir("/media/fat");
    ensure_dir("/media/fat/config");
    ensure_dir("/media/fat/config/inputs");
    char mdir[600], mpath[700];
    rpath(mdir, sizeof(mdir), "/media/fat/config/inputs");
    input_map_path(mpath, sizeof(mpath), mdir, vid, pid);
    if (input_map_save(&m, mpath) == 0) {
        scan_inputs_all();
        snprintf(status_msg, sizeof(status_msg), "Remap saved to input_%04x_%04x.map", (unsigned)vid, (unsigned)pid);
        show_toast("Controller map saved!");
    } else {
        snprintf(status_msg, sizeof(status_msg), "Failed to save remapped profile");
    }
}

static void handle_controller_action(int idx) {
    if (idx == 0) {
        run_remap_wizard();
    } else if (idx == 1) {
        run_script_console("bt_pair.sh");
        scan_inputs_all();
    } else if (idx == 2) {
        input_inventory_swap_p1_p2(&inputs);
        snprintf(status_msg, sizeof(status_msg), "Swapped P1 / P2 controller slots");
    } else if (idx == 3) {
        if (inputs.p1_idx >= 0 && inputs.p1_idx < inputs.count) {
            const input_device_info_t *d = &inputs.devs[inputs.p1_idx];
            input_map_t m;
            input_map_defaults(&m, d->vendor, d->product, d->name);
            ensure_dir("/media/fat");
            ensure_dir("/media/fat/config");
            ensure_dir("/media/fat/config/inputs");
            char mdir[600], mpath[700];
            rpath(mdir, sizeof(mdir), "/media/fat/config/inputs");
            input_map_path(mpath, sizeof(mpath), mdir, d->vendor, d->product);
            if (input_map_save(&m, mpath) == 0) {
                scan_inputs_all();
                snprintf(status_msg, sizeof(status_msg), "Saved %04x:%04x map", d->vendor, d->product);
            } else {
                snprintf(status_msg, sizeof(status_msg), "Failed to save controller map");
            }
        } else {
            snprintf(status_msg, sizeof(status_msg), "No P1 controller detected");
        }
    } else if (idx == 4) {
        open_evdevs();
        scan_inputs_all();
        snprintf(status_msg, sizeof(status_msg), "Rescanned inputs: %d device(s)", inputs.count);
    }
}

static void handle_system_action(int idx) {
    if (idx < 0 || idx >= SYS_COUNT) return;
    if (sys_items[idx].script) {
        run_script_console(sys_items[idx].script);
        return;
    }
    if (idx == SYS_BOOT_DEBUG) {
        const char *cur = mister_ini_get(&ini, "MiSTer", "boot_debug", "0");
        const char *nxt = (strcmp(cur, "1") == 0) ? "0" : "1";
        mister_ini_set(&ini, "MiSTer", "boot_debug", nxt);
        ensure_dir("/media/fat");
        char ini_path[600];
        rpath(ini_path, sizeof(ini_path), "/media/fat/MiSTer.ini");
        mister_ini_save(&ini, ini_path);
        if (!dryrun && path_exists("/usr/local/bin/kv260-boot-config")) {
            char bc[600];
            rpath(bc, sizeof(bc), "/usr/local/bin/kv260-boot-config");
            char *a[] = { bc, "--apply", NULL };
            run_child(a);
        }
        snprintf(status_msg, sizeof(status_msg), "Boot Debug set to %s (%s on next reboot)",
                 nxt, strcmp(nxt, "1") == 0 ? "VERBOSE HDMI" : "QUIET HDMI");
        return;
    }
    if (idx == SYS_VIDEO_MODE) {
        if (path_exists("/usr/local/bin/kv260-video-mode")) {
            char vm[600];
            rpath(vm, sizeof(vm), "/usr/local/bin/kv260-video-mode");
            char *a[] = { vm, "--status", NULL };
            if (!dryrun) run_child(a);
            snprintf(status_msg, sizeof(status_msg), "Video mode: %s (edit in Core Options)",
                     mister_ini_get(&ini, "MiSTer", "video_mode", "1080p60"));
        } else {
            snprintf(status_msg, sizeof(status_msg), "Video mode: %s",
                     mister_ini_get(&ini, "MiSTer", "video_mode", "1080p60"));
        }
        return;
    }
    if (idx == SYS_SCREENSHOTS) {
        char lines[TERM_LINES][TERM_COLS];
        int nl = 0;
        char sdir[600]; rpath(sdir, sizeof(sdir), "/media/fat/screenshots");
        DIR *d = opendir(sdir);
        if (!d) {
            term_push_line(lines, &nl, "No /media/fat/screenshots directory found yet. Press P in menu to capture one.");
        } else {
            struct dirent *de;
            while ((de = readdir(d)) != NULL && nl < TERM_LINES) {
                if (!strstr(de->d_name, ".png")) continue;
                char fp[768]; snprintf(fp, sizeof(fp), "%s/%s", sdir, de->d_name);
                struct stat st;
                unsigned long kb = (stat(fp, &st) == 0) ? (unsigned long)(st.st_size / 1024) : 0;
                char row[TERM_COLS];
                snprintf(row, sizeof(row), "  %-48s  (%lu KB)", de->d_name, kb);
                term_push_line(lines, &nl, row);
            }
            closedir(d);
            if (nl == 0) term_push_line(lines, &nl, "(no .png screenshots captured yet)");
        }
        render_console("Screenshot Gallery (/media/fat/screenshots)", lines, nl, true, 0);
        wait_any_key();
        return;
    }
    if (idx == SYS_RELOAD) {
        reload_all();
        snprintf(status_msg, sizeof(status_msg), "Reloaded manifests, MiSTer.ini, scripts & inputs");
    } else if (idx == SYS_REBOOT) {
        logmsg("system: reboot");
        if (!dryrun) {
            char *a[] = { "/sbin/reboot", NULL };
            run_child(a);
        }
    } else if (idx == SYS_POWEROFF) {
        logmsg("system: poweroff");
        if (!dryrun) {
            char *a[] = { "/sbin/poweroff", NULL };
            run_child(a);
        }
    }
}

static int tab_item_count(int t) {
    switch (t) {
    case TAB_CORES: { int tmp[CORE_MAX_ENTRIES]; return filtered_cores(tmp, CORE_MAX_ENTRIES); }
    case TAB_SCALER:      return NSCALER_OPTS;
    case TAB_OPTIONS:     return NOPTS;
    case TAB_SCRIPTS:     return nscripts;
    case TAB_CONTROLLERS: return 5;
    case TAB_SYSTEM:      return SYS_COUNT;
    default:              return 0;
    }
}

int main(void) {
    const char *e;
    if ((e = getenv("KV260_MENU_ROOT")) && e[0]) root_prefix = e;
    if ((e = getenv("KV260_MENU_LOG")) && e[0]) snprintf(logpath, sizeof(logpath), "%s", e);
    if (getenv("KV260_MENU_DRYRUN")) dryrun = true;
    if (getenv("KV260_MENU_ONCE")) once_mode = true;
    if ((e = getenv("KV260_MENU_START_TAB")) && e[0]) {
        int t = atoi(e);
        if (t >= 0 && t < TAB_COUNT) cur_tab = t;
    }
    signal(SIGPIPE, SIG_IGN);

    if (fb_ui_open(&fb) != 0) {
        logmsg("no framebuffer (%s); headless text mode", strerror(errno));
    }

    const char *keys = getenv("KV260_MENU_KEYS");
    if (keys && keys[0]) {
        keyfd = open(keys, O_RDONLY | O_NONBLOCK);
        if (keyfd < 0) keyfd = -1;
    } else if (isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &saved_tio) == 0) {
        tio_saved = true;
        struct termios t = saved_tio;
        cfmakeraw(&t);
        t.c_cc[VMIN] = 0;
        t.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSANOW, &t);
        printf("\033[?25l");
        fflush(stdout);
    }

    if (!fb.fake) {
        kd_tty = open("/dev/tty1", O_RDWR);
        if (kd_tty < 0 && isatty(STDIN_FILENO)) kd_tty = dup(STDIN_FILENO);
        kd_graphics(true);
    }

    open_evdevs();
    reload_all();

    /* Optional direct script run hook for testing / automation */
    if ((e = getenv("KV260_MENU_RUN_SCRIPT")) && e[0]) {
        run_script_console(e);
        restore_tty();
        fb_ui_close(&fb);
        return 0;
    }

    /* Setup bootcore countdown if configured */
    const char *bc = mister_ini_get(&ini, "MiSTer", "bootcore", "none");
    int bto = mister_ini_get_int(&ini, "MiSTer", "bootcore_timeout", 0);
    if (bc && bc[0] && strcasecmp(bc, "none") != 0 && bto > 0) {
        for (int i = 0; i < catalog.entry_count; i++) {
            if (strcasecmp(catalog.entries[i].id, bc) == 0 ||
                strncasecmp(catalog.entries[i].id, bc, strlen(bc)) == 0) {
                boot_target_idx = i;
                boot_countdown = bto;
                last_tick = time(NULL);
                break;
            }
        }
    }

    logmsg("menu start tab=%d cores=%d scripts=%d inputs=%d",
           cur_tab, catalog.entry_count, nscripts, inputs.count);
    render();

    if (once_mode && (!keys || !keys[0])) {
        restore_tty();
        fb_ui_close(&fb);
        return 0;
    }

    int esc_state = 0;
    bool running = true;
    while (running) {
        struct pollfd p[MAX_EVDEVS + 1];
        int np = 0, kidx = -1;
        if (keyfd >= 0) { p[np].fd = keyfd; p[np].events = POLLIN; kidx = np++; }
        int eb = np;
        for (int i = 0; i < nev; i++) { p[np].fd = evfd[i]; p[np].events = POLLIN; np++; }

        int timeout = esc_state ? 250 : 500;
        int pr = poll(p, (nfds_t)np, timeout);

        int q[64];
        int nq = 0;
        if (pr == 0 && esc_state == 1) { esc_state = 0; q[nq++] = ACT_BACK; }

        if (kidx >= 0 && (p[kidx].revents & (POLLIN | POLLHUP))) {
            unsigned char buf[32];
            ssize_t n = read(keyfd, buf, sizeof(buf));
            if (n <= 0 && keys && (p[kidx].revents & POLLHUP)) running = false;
            for (ssize_t i = 0; i < n && nq < 64; i++) {
                int a = key_to_action(buf[i], &esc_state);
                if (a != ACT_NONE) q[nq++] = a;
            }
        }
        for (int i = 0; i < nev; i++) {
            if (!(p[eb + i].revents & POLLIN)) continue;
            struct input_event ev;
            while (read(evfd[i], &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
                int a = ev_to_action(&ev);
                if (a != ACT_NONE && nq < 64) q[nq++] = a;
            }
        }

        if (nq > 0 && boot_countdown > 0) {
            boot_countdown = 0;
            snprintf(status_msg, sizeof(status_msg), "Auto-boot cancelled");
        }

        if (boot_countdown > 0 && boot_target_idx >= 0) {
            time_t now = time(NULL);
            if (now != last_tick) {
                last_tick = now;
                boot_countdown--;
                if (boot_countdown <= 0) {
                    launch_core_entry(boot_target_idx);
                    if (once_mode) running = false;
                }
                render();
            }
        }

        for (int qi = 0; qi < nq && running; qi++) {
            int act = q[qi];
            status_msg[0] = '\0';
            int cnt = tab_item_count(cur_tab);

            if (act == ACT_LEFT) {
                cur_tab = (cur_tab + TAB_COUNT - 1) % TAB_COUNT;
                if (cur_tab == TAB_CONTROLLERS) scan_inputs_all();
            } else if (act == ACT_RIGHT || act == ACT_TAB_NEXT) {
                cur_tab = (cur_tab + 1) % TAB_COUNT;
                if (cur_tab == TAB_CONTROLLERS) scan_inputs_all();
            } else if (act == ACT_UP && cnt > 0) {
                tab_sel[cur_tab] = (tab_sel[cur_tab] + cnt - 1) % cnt;
            } else if (act == ACT_DOWN && cnt > 0) {
                tab_sel[cur_tab] = (tab_sel[cur_tab] + 1) % cnt;
            } else if (act == ACT_SELECT) {
                if (cur_tab == TAB_CORES) {
                    int idx_map[CORE_MAX_ENTRIES];
                    int nvis = filtered_cores(idx_map, CORE_MAX_ENTRIES);
                    if (tab_sel[TAB_CORES] >= 0 && tab_sel[TAB_CORES] < nvis) {
                        int real_idx = idx_map[tab_sel[TAB_CORES]];
                        record_recent(catalog.entries[real_idx].id);
                        launch_core_entry(real_idx);
                    }
                    if (once_mode) running = false;
                } else if (cur_tab == TAB_SCALER) {
                    handle_scaler_cycle(tab_sel[TAB_SCALER]);
                } else if (cur_tab == TAB_OPTIONS) {
                    handle_option_cycle(tab_sel[TAB_OPTIONS]);
                } else if (cur_tab == TAB_SCRIPTS && nscripts > 0) {
                    run_script_console(scripts[tab_sel[TAB_SCRIPTS]]);
                    if (once_mode) running = false;
                } else if (cur_tab == TAB_CONTROLLERS) {
                    handle_controller_action(tab_sel[TAB_CONTROLLERS]);
                } else if (cur_tab == TAB_SYSTEM) {
                    handle_system_action(tab_sel[TAB_SYSTEM]);
                    if (once_mode) running = false;
                }
            } else if (act == ACT_BACK) {
                if (cur_tab != TAB_CORES) cur_tab = TAB_CORES;
            } else if (act == ACT_QUIT) {
                running = false;
            }
            render();
        }
    }

    restore_tty();
    fb_ui_close(&fb);
    logmsg("menu exit");
    return 0;
}

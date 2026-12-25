/* kv260_webui.c - Zero-dep C HTTP/1.1 Companion Web Control Plane (v6) for KV260 MiSTer. */
#define _GNU_SOURCE
#include "core_manifest.h"
#include "hw_telemetry.h"
#include "mister_ini.h"
#include "input_map.h"
#include "png_writer.h"
#include "hps_io_host.h"
#include "cdrom_cue.h"
#include "cdrom_chd.h"
#include "cheats.h"
#include "savestate.h"
#include "rewind_ring.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static uint32_t g_hps_shadow_regs[256];
static uint32_t webui_hps_read32(void *ctx, uint32_t offset) {
    (void)ctx;
    uint32_t idx = (offset >> 2) & 0xFFu;
    return g_hps_shadow_regs[idx];
}
static void webui_hps_write32(void *ctx, uint32_t offset, uint32_t value) {
    (void)ctx;
    uint32_t idx = (offset >> 2) & 0xFFu;
    g_hps_shadow_regs[idx] = value;
}

static hps_io_host_t g_hps;
static cdrom_cue_t   g_cdrom;
static cdrom_chd_t   g_chd;
static bool          g_cdrom_mounted = false;
static bool          g_cdrom_is_chd  = false;
static char          g_cdrom_path[256] = "";
static cheat_list_t  g_cheats;
static rewind_ring_t g_rewind;
static bool          g_rewind_ready = false;
static char          g_rewind_core[64] = "mister_breakout";
#define WEBUI_STATE_SIZE 4096u

#define WEBUI_MMIO_BASE      0x80000000u
#define WEBUI_MMIO_SIZE      0x4000u
#define WEBUI_REG_GAMMA_STAT 0x100Cu
#define WEBUI_GAMMA_MAGIC    0x47414D00u
#define WEBUI_REG_CRT_CTRL   0x2000u
#define WEBUI_REG_ASCAL_CTRL 0x2010u
#define WEBUI_REG_HUD_CTRL   0x2034u
#define WEBUI_REG_LATENCY_0  0x2038u
#define WEBUI_REG_LATENCY_1  0x203Cu

static bool is_safe_core_id(const char *s) {
    if (!s || !s[0] || strlen(s) >= 48) return false;
    for (const char *p = s; *p; p++) {
        if (!(isalnum((unsigned char)*p) || *p == '_' || *p == '-')) return false;
    }
    return true;
}

static void webui_get_query_param(const char *query, const char *key, char *out, size_t n) {
    out[0] = '\0';
    if (!query || !*query || !key) return;
    size_t klen = strlen(key);
    const char *p = query;
    while (*p) {
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            p += klen + 1;
            size_t i = 0;
            while (*p && *p != '&' && i + 1 < n) out[i++] = *p++;
            out[i] = '\0';
            return;
        }
        while (*p && *p != '&') p++;
        if (*p == '&') p++;
    }
}

static void webui_default_core(char *out, size_t n) {
    snprintf(out, n, "%s", g_rewind_core);
    FILE *fp = fopen("/run/kv260-core-telemetry.json", "r");
    if (!fp) return;
    char buf[512];
    size_t rd = fread(buf, 1, sizeof(buf) - 1, fp);
    fclose(fp);
    buf[rd] = '\0';
    const char *k = strstr(buf, "\"core\":\"");
    if (k) {
        k += 8;
        char tmp[64];
        size_t i = 0;
        while (*k && *k != '"' && i + 1 < sizeof(tmp)) tmp[i++] = *k++;
        tmp[i] = '\0';
        if (is_safe_core_id(tmp)) snprintf(out, n, "%s", tmp);
    }
}

static void webui_mkdir_p_simple(const char *dir) {
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", dir);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            (void)mkdir(tmp, 0755);
            *p = '/';
        }
    }
    (void)mkdir(tmp, 0755);
}

static bool webui_fpga_operating(void);

static void webui_capture_state(const char *core_id, uint8_t out[WEBUI_STATE_SIZE]) {
    memset(out, 0, WEBUI_STATE_SIZE);
    uint64_t ts = (uint64_t)time(NULL);
    snprintf((char *)out, 128, "KV260_STATE_V1 core=%s ts=%llu", core_id, (unsigned long long)ts);
    uint32_t *w = (uint32_t *)(out + 128);
    w[0] = 0x4B565354u; /* KVST */
    w[1] = (uint32_t)(ts & 0xFFFFFFFFu);
    w[2] = g_hps_shadow_regs[0];
    w[3] = g_hps_shadow_regs[1];
    if (webui_fpga_operating()) {
        int fd = open("/dev/mem", O_RDONLY | O_SYNC);
        if (fd >= 0) {
            void *p = mmap(NULL, WEBUI_MMIO_SIZE, PROT_READ, MAP_SHARED, fd, WEBUI_MMIO_BASE);
            if (p != MAP_FAILED) {
                volatile uint32_t *mmio = (volatile uint32_t *)p;
                if ((mmio[WEBUI_REG_GAMMA_STAT >> 2] & 0xFFFFFF00u) == WEBUI_GAMMA_MAGIC) {
                    w[4] = mmio[WEBUI_REG_CRT_CTRL >> 2];
                    w[5] = mmio[WEBUI_REG_ASCAL_CTRL >> 2];
                    w[6] = mmio[0x2018u >> 2];
                    w[7] = mmio[0x2024u >> 2];
                }
                munmap(p, WEBUI_MMIO_SIZE);
            }
            close(fd);
        }
    }
}

static bool webui_fpga_operating(void) {
    FILE *fp = fopen("/sys/class/fpga_manager/fpga0/state", "r");
    if (!fp) return false;
    char buf[64];
    bool ok = (fgets(buf, sizeof(buf), fp) != NULL && strncmp(buf, "operating", 9) == 0);
    fclose(fp);
    return ok;
}

static bool webui_apply_scaler_mmio(bool allow_live, uint32_t ascal_ctrl, int scanlines_code, int hud_en) {
    if (!allow_live) return false;
    struct stat tst;
    if (stat("/run/kv260-core-telemetry.json", &tst) != 0 || (time(NULL) - tst.st_mtime) > 10)
        return false;
    if (!webui_fpga_operating()) return false;
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) return false;
    void *p = mmap(NULL, WEBUI_MMIO_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)WEBUI_MMIO_BASE);
    if (p == MAP_FAILED) { close(fd); return false; }
    volatile uint32_t *mmio = (volatile uint32_t *)p;
    uint32_t gstat = mmio[WEBUI_REG_GAMMA_STAT >> 2];
    bool ok = false;
    if ((gstat & 0xFFFFFF00u) == WEBUI_GAMMA_MAGIC) {
        mmio[WEBUI_REG_ASCAL_CTRL >> 2] = ascal_ctrl;
        if (scanlines_code >= 0 && scanlines_code <= 3) {
            uint32_t cur_crt = mmio[WEBUI_REG_CRT_CTRL >> 2];
            mmio[WEBUI_REG_CRT_CTRL >> 2] = (cur_crt & ~0x3u) | (uint32_t)(scanlines_code & 3);
        }
        if (hud_en >= 0) {
            uint32_t cur_hud = mmio[WEBUI_REG_HUD_CTRL >> 2];
            mmio[WEBUI_REG_HUD_CTRL >> 2] = (cur_hud & ~0x3u) | (uint32_t)(hud_en & 1);
        }
        ok = true;
    }
    munmap(p, WEBUI_MMIO_SIZE);
    close(fd);
    return ok;
}

static void webui_read_latency_telemetry(unsigned *lat_us, unsigned *lat_avg_us,
                                         unsigned *lat_max_us, unsigned *lat_samples) {
    *lat_us = 0; *lat_avg_us = 0; *lat_max_us = 0; *lat_samples = 0;
    struct stat tst;
    if (stat("/run/kv260-core-telemetry.json", &tst) == 0 && (time(NULL) - tst.st_mtime) <= 10) {
        FILE *tf = fopen("/run/kv260-core-telemetry.json", "r");
        if (tf) {
            char tbuf[512];
            if (fgets(tbuf, sizeof(tbuf), tf)) {
                const char *p;
                if ((p = strstr(tbuf, "\"latency_us\":")) != NULL)      *lat_us      = (unsigned)strtoul(p + 13, NULL, 10);
                if ((p = strstr(tbuf, "\"latency_avg_us\":")) != NULL)  *lat_avg_us  = (unsigned)strtoul(p + 17, NULL, 10);
                if ((p = strstr(tbuf, "\"latency_max_us\":")) != NULL)  *lat_max_us  = (unsigned)strtoul(p + 17, NULL, 10);
                if ((p = strstr(tbuf, "\"latency_samples\":")) != NULL) *lat_samples = (unsigned)strtoul(p + 18, NULL, 10);
            }
            fclose(tf);
        }
    }
}

static bool is_safe_relpath(const char *s) {
    if (!s || !*s || strlen(s) > 200) return false;
    if (s[0] == '/' || strstr(s, "..") || strchr(s, '\\')) return false;
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (!(isalnum(c) || c == '_' || c == '-' || c == '.' || c == '/')) return false;
    }
    return true;
}

static bool has_media_ext(const char *s) {
    const char *ext = strrchr(s, '.');
    if (!ext) return false;
    return strcmp(ext, ".vhd") == 0 || strcmp(ext, ".img") == 0 ||
           strcmp(ext, ".dsk") == 0 || strcmp(ext, ".iso") == 0 ||
           strcmp(ext, ".bin") == 0 || strcmp(ext, ".cue") == 0 ||
           strcmp(ext, ".chd") == 0;
}

static const char *cd_track_type_str(cdrom_track_type_t t) {
    switch (t) {
        case CD_TRACK_AUDIO:      return "AUDIO";
        case CD_TRACK_MODE1_2048: return "MODE1/2048";
        case CD_TRACK_MODE1_2352: return "MODE1/2352";
        case CD_TRACK_MODE2_2352: return "MODE2/2352";
        default:                  return "UNKNOWN";
    }
}


static volatile sig_atomic_t g_run = 1;
static volatile sig_atomic_t g_rec_run = 1;
static pid_t g_rec_pid = -1;
static char  g_rec_session[64] = "";
static char  g_root[256] = "";
static char  g_sysfs[256] = "";

static void on_sig(int s) { (void)s; g_run = 0; }
static void on_rec_sig(int s) { (void)s; g_rec_run = 0; }

static void on_sigchld(int s) {
    (void)s;
    int saved = errno;
    pid_t p;
    while ((p = waitpid(-1, NULL, WNOHANG)) > 0) {
        if (p == g_rec_pid) {
            g_rec_pid = -1;
            g_rec_session[0] = '\0';
        }
    }
    errno = saved;
}

static void rpath(char *out, size_t sz, const char *abs_p) {
    if (g_root[0]) snprintf(out, sz, "%s%s", g_root, abs_p);
    else snprintf(out, sz, "%s", abs_p);
}

static bool is_safe_ident(const char *s) {
    if (!s || !*s || strlen(s) > 96) return false;
    if (strstr(s, "..") || strchr(s, '/') || strchr(s, '\\')) return false;
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (!(isalnum(c) || c == '_' || c == '-' || c == '.')) return false;
    }
    return true;
}

static void json_get_str(const char *json, const char *key, char *out, size_t n) {
    out[0] = '\0';
    if (!json || !key) return;
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return;
    p = strchr(p + strlen(pat), ':');
    if (!p) return;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '"') return;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < n) { out[i++] = *p++; }
    out[i] = '\0';
}

static void json_escape(char *dst, size_t dsz, const char *src) {
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 2 < dsz; i++) {
        char c = src[i];
        if (c == '"' || c == '\\') { dst[j++] = '\\'; dst[j++] = c; }
        else if (c == '\n') { dst[j++] = '\\'; dst[j++] = 'n'; }
        else if (c == '\r') { dst[j++] = '\\'; dst[j++] = 'r'; }
        else if ((unsigned char)c >= 0x20) { dst[j++] = c; }
    }
    dst[j] = '\0';
}

static bool send_all(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    while (len > 0) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n <= 0) return false;
        p += n; len -= (size_t)n;
    }
    return true;
}

static void send_resp(int fd, int code, const char *status, const char *ctype, const void *body, size_t blen) {
    char hdr[512];
    int hl = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
        code, status, ctype, blen);
    send_all(fd, hdr, (size_t)hl);
    if (body && blen > 0) send_all(fd, body, blen);
}

static bool extract_param(const char *body, const char *key, char *out, size_t osz) {
    if (!body || !key || !out) return false;
    out[0] = '\0';
    char jpat[80];
    snprintf(jpat, sizeof(jpat), "\"%s\"", key);
    const char *p = strstr(body, jpat);
    if (p) {
        p += strlen(jpat);
        while (*p && (*p == ' ' || *p == ':')) p++;
        if (*p == '"') {
            p++;
            size_t j = 0;
            while (*p && *p != '"' && j + 1 < osz) out[j++] = *p++;
            out[j] = '\0';
            return true;
        }
    }
    char fpat[80];
    snprintf(fpat, sizeof(fpat), "%s=", key);
    p = strstr(body, fpat);
    if (p) {
        p += strlen(fpat);
        size_t j = 0;
        while (*p && *p != '&' && *p != '\r' && *p != '\n' && j + 1 < osz) out[j++] = *p++;
        out[j] = '\0';
        return true;
    }
    return false;
}

static void detect_active_core(char *out, size_t osz) {
    snprintf(out, osz, "kv260-menu");
    if (g_root[0]) return;
    FILE *f = popen("pidof dirtfox_kv260_loader >/dev/null 2>&1 && echo dirtfox_dual || echo kv260-menu", "r");
    if (f) {
        if (fgets(out, (int)osz, f)) {
            size_t n = strlen(out);
            while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r')) out[--n] = '\0';
        }
        pclose(f);
    }
}

static uint8_t *capture_frame_png(size_t *out_len, uint32_t seq) {
    if (g_root[0]) {
        uint8_t rgb[16 * 16 * 3];
        uint8_t v = (uint8_t)(0x40u + ((seq * 13u) & 0x7Fu));
        memset(rgb, v, sizeof(rgb));
        return png_encode_rgb24(rgb, 16, 16, out_len);
    }
    return png_capture_fb0("/dev/fb0", out_len);
}

static bool vcu_device_present(void) {
    return (access("/dev/allegroIP", F_OK) == 0 || access("/dev/allegroDecodeIP", F_OK) == 0);
}

static void write_rec_manifest(const char *sdir, const char *session, const char *status,
                               long started_epoch, int frames) {
    char mp[640], tmp[680];
    snprintf(mp, sizeof(mp), "%s/manifest.json", sdir);
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", mp, (int)getpid());
    FILE *f = fopen(tmp, "wb");
    if (!f) return;
    fprintf(f, "{\"session\":\"%s\",\"fps\":5,\"started_epoch\":%ld,\"status\":\"%s\",\"frames\":%d,\"vcu_hw\":%s}\n",
            session, started_epoch, status, frames, vcu_device_present() ? "true" : "false");
    fflush(f);
    fclose(f);
    rename(tmp, mp);
}

static int count_session_frames(const char *sdir, uint64_t *total_bytes) {
    DIR *d = opendir(sdir);
    if (!d) return 0;
    int cnt = 0;
    uint64_t bytes = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        size_t l = strlen(e->d_name);
        if (l > 4 && strcmp(e->d_name + l - 4, ".png") == 0) {
            cnt++;
            if (total_bytes) {
                char fp[768];
                snprintf(fp, sizeof(fp), "%s/%s", sdir, e->d_name);
                struct stat st;
                if (stat(fp, &st) == 0) bytes += (uint64_t)st.st_size;
            }
        }
    }
    closedir(d);
    if (total_bytes) *total_bytes = bytes;
    return cnt;
}

static const char *INDEX_HTML =
    "<!DOCTYPE html><html lang='en'><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>KV260 MiSTer Control Plane</title>"
    "<style>body{margin:0;font-family:system-ui,-apple-system,sans-serif;background:#0b1220;color:#e6f1ff;padding:16px}"
    "h1{color:#00e5ff;margin:0 0 12px;font-size:1.35rem}"
    ".grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(280px,1fr));gap:14px;max-width:1100px;margin:auto}"
    ".card{background:#121c30;border:1px solid #1f3354;border-radius:10px;padding:14px}"
    ".card h2{margin:0 0 10px;font-size:1rem;color:#7dd3fc;border-bottom:1px solid #1f3354;padding-bottom:6px}"
    ".stat{display:flex;justify-content:space-between;padding:4px 0;font-size:.92rem}"
    "button{background:#0284c7;color:#fff;border:0;border-radius:6px;padding:7px 12px;cursor:pointer;font-weight:600;margin:3px}"
    "button.warn{background:#dc2626}button.ok{background:#059669}"
    "select{background:#0b1220;color:#e6f1ff;border:1px solid #334155;border-radius:5px;padding:5px}"
    "img{width:100%;border-radius:6px;border:1px solid #1f3354;background:#000}"
    "pre{background:#070c16;padding:8px;border-radius:6px;overflow:auto;max-height:180px;font-size:.8rem;color:#a7f3d0}</style></head>"
    "<body><div style='max-width:1100px;margin:auto'><h1>KV260 MiSTer Platform - Companion WebUI</h1><div class='grid'>"
    "<div class='card'><h2>Live Hardware Telemetry</h2><div id='corebadge' style='margin-bottom:8px;padding:6px 10px;border-radius:6px;background:#0f2942;border:1px solid #38bdf8;font-size:.9rem;font-weight:700;color:#7dd3fc'>Core Telemetry: idle</div><div id='telemetry'>Loading...</div></div>"
    "<div class='card'><h2>Live Scaler &amp; Hardware TATE</h2>"
    "<div class='stat'><span>Scaler Filter</span><div><button onclick=setScaler('nearest',null,null)>Nearest</button><button class='ok' onclick=setScaler('sharp_bilinear',null,null)>Sharp-Bilinear</button><button onclick=setScaler('bilinear',null,null)>Bilinear</button></div></div>"
    "<div class='stat'><span>TATE Rotation</span><div><button onclick=setScaler(null,'0',null)>0&deg;</button><button onclick=setScaler(null,'90',null)>90&deg;</button><button onclick=setScaler(null,'180',null)>180&deg;</button><button onclick=setScaler(null,'270',null)>270&deg;</button></div></div>"
    "<div class='stat'><span>CRT Scanlines</span><div><button onclick=setScaler(null,null,'0')>Off</button><button onclick=setScaler(null,null,'25')>25%</button><button onclick=setScaler(null,null,'50')>50%</button><button onclick=setScaler(null,null,'75')>75%</button></div></div>"
    "<pre id='sc_out'>Loading scaler state...</pre></div>"
    "<div class='card'><h2>Cores &amp; Launch</h2><div id='cores'>Loading...</div><div style='margin-top:8px'><button class='warn' onclick='stopCore()'>Stop Core / Menu</button></div></div>"
    "<div class='card'><h2>Live View &amp; Record</h2><img id='shot' src='/api/screenshot.png' alt='KV260'>"
    "<div style='margin-top:6px'><button onclick='refreshShot()'>Snapshot</button>"
    "<button class='ok' id='sbtn' onclick='toggleStream()'>Start Live Stream</button>"
    "<button class='warn' id='rbtn' onclick='toggleRec()'>Start Recording</button></div>"
    "<div id='recs' style='margin-top:6px;font-size:.85rem'></div></div>"
    "<div class='card'><h2>Multi-Cabinet LAN Peers</h2><div id='peers'>Loading...</div></div>"
    "<div class='card'><h2>MiSTer.ini Quick Settings</h2><div id='ini'>Loading...</div></div>"
    "<div class='card'><h2>Scripts Console</h2><div id='scripts'></div><pre id='sout'>Ready.</pre></div>"
    "<div class='card'><h2>Connected Inputs</h2><div id='inputs'>Loading...</div></div>"
    "<div class='card'><h2>Cheats / Save States / Rewind</h2>"
    "<div id='ssbar'><button onclick=ssOp('save',1)>Save 1</button><button onclick=ssOp('load',1)>Load 1</button>"
    "<button onclick=ssOp('save',2)>Save 2</button><button onclick=ssOp('load',2)>Load 2</button>"
    "<button onclick=rwStep()>Rewind Step</button></div>"
    "<pre id='rwout'>Rewind ring ready.</pre><div id='cheats'>Loading cheats...</div></div>"
    "<div class='card'><h2>Direct Video (15kHz CRT)</h2><div id='dv'><button onclick=setDV('0','1920x240p60')>HDMI 1080p (Off)</button>"
    "<button onclick=setDV('1','1920x240p60')>240p Super-Res</button><button onclick=setDV('1','1440x480i60')>480i Interlaced</button></div>"
    "<pre id='dvout'>EDID guard active.</pre></div>"
    "</div></div><script>"
    "var streaming=false,recording=false;"
    "async function j(u,o){var r=await fetch(u,o);return r.json();}"
    "function refreshShot(){streaming=false;document.getElementById('sbtn').textContent='Start Live Stream';document.getElementById('shot').src='/api/screenshot.png?t='+Date.now();}"
    "function toggleStream(){streaming=!streaming;var b=document.getElementById('sbtn');var im=document.getElementById('shot');"
    "if(streaming){b.textContent='Stop Live Stream';im.src='/api/stream?t='+Date.now();}else{b.textContent='Start Live Stream';im.src='/api/screenshot.png?t='+Date.now();}}"
    "async function toggleRec(){var r=await j(recording?'/api/record/stop':'/api/record/start',{method:'POST'});loadRecs();}"
    "async function ssOp(act,slot){var r=await j('/api/savestate',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({action:act,slot:String(slot)})});document.getElementById('rwout').textContent=JSON.stringify(r);loadRewind();}"
    "async function rwStep(){var r=await j('/api/rewind',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({action:'step',steps:'1'})});document.getElementById('rwout').textContent=JSON.stringify(r);}"
    "async function loadRewind(){var d=await j('/api/rewind');document.getElementById('rwout').textContent='Rewind: '+d.frames_buffered+' frames ('+d.rewind_seconds.toFixed(1)+'s), ratio '+d.compression_ratio.toFixed(2)+'x';}"
    "async function loadRecs(){var d=await j('/api/recordings');recording=!!d.recording;"
    "document.getElementById('rbtn').textContent=recording?'Stop Recording ('+d.active_session+')':'Start Recording';"
    "var h=d.recordings.slice(0,5).map(function(x){return '<div class=stat><span>'+x.session+'</span><b>'+x.frames+' frames</b></div>';}).join('');"
    "document.getElementById('recs').innerHTML=h||'No recordings yet.';}"
    "async function loadPeers(){var d=await j('/api/peers');"
    "document.getElementById('peers').innerHTML=d.peers&&d.peers.length?d.peers.map(function(p){"
    "return '<div class=stat><span>'+p.host+(p.self?' (this KV260)':'')+' - '+p.core+'</span><b>'+p.ip+':'+p.link_port+' ('+p.cabs+'P)</b></div>';}).join(''):'No LAN peers discovered yet.';}"
    "async function loadStatus(){var s=await j('/api/status');"
    "var p=s.has_power?(s.power_w.toFixed(2)+' W ('+s.voltage_v.toFixed(2)+'V / '+s.current_a.toFixed(2)+'A)'):'N/A';"
    "var t=s.has_temp?(s.die_temp_c.toFixed(1)+' C'):'N/A';"
    "var cb=document.getElementById('corebadge');if(cb){var fps=(s.core_fps&&s.core_fps>0)?(s.core_fps.toFixed(2)+' FPS'):'idle';var res=s.core_res||'--';var pw=s.has_power?(s.power_w.toFixed(2)+' W'):'N/A';cb.textContent='Core: '+s.active_core+' | '+fps+' | '+res+' | '+s.core_frames+' frames | '+pw;}"
    "document.getElementById('telemetry').innerHTML='<div class=stat><span>Active</span><b>'+s.active_core+'</b></div>'"
    "+'<div class=stat><span>Board Power</span><b>'+p+'</b></div>'"
    "+'<div class=stat><span>Die Temp</span><b>'+t+'</b></div>'"
    "+'<div class=stat><span>RAM</span><b>'+s.mem_used_mb+' / '+s.mem_total_mb+' MB</b></div>'"
    "+'<div class=stat><span>CPU Load</span><b>'+s.load1.toFixed(2)+'</b></div>'"
    "+'<div class=stat><span>Video / Boot</span><b>'+s.video_mode+' / debug='+s.boot_debug+'</b></div>';}"
    "async function loadCores(){var c=await j('/api/cores');document.getElementById('cores').innerHTML=c.cores.map(function(x){return '<div class=stat><span>'+x.name+'</span><button onclick=launch(\''+x.id+'\')>Launch</button></div>';}).join('');}"
    "async function launch(id){await j('/api/launch',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({id:id})});loadStatus();setTimeout(refreshShot,2000);}"
    "async function stopCore(){await j('/api/stop',{method:'POST'});loadStatus();setTimeout(refreshShot,1500);}"
    "async function setIni(k,v){await j('/api/ini',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({key:k,value:v})});loadStatus();}"
    "async function loadIni(){var d=await j('/api/ini');var opts=[['video_mode',['720p60','1080p60','1440p60','4k30']],['boot_debug',['0','1']],['scanlines',['0','25','50','75']],['shadow_mask',['off','grille','slot','triad']]];"
    "document.getElementById('ini').innerHTML=opts.map(function(o){var k=o[0],vs=o[1];return '<div class=stat><span>'+k+'</span><select onchange=setIni(\''+k+'\',this.value)>'+vs.map(function(v){return '<option'+(d[k]==v?' selected':'')+'>'+v+'</option>';}).join('')+'</select></div>';}).join('');}"
    "async function loadScripts(){var s=await j('/api/scripts');document.getElementById('scripts').innerHTML=s.scripts.map(function(n){return '<button onclick=runScr(\''+n+'\')>'+n+'</button>';}).join('');}"
    "async function runScr(n){document.getElementById('sout').textContent='Running '+n+'...';var r=await j('/api/scripts/run',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({script:n})});document.getElementById('sout').textContent=r.output||'(no output)';}"
    "async function loadInputs(){var d=await j('/api/inputs');document.getElementById('inputs').innerHTML=d.devices.length?d.devices.map(function(x){return '<div class=stat><span>'+x.name+'</span><b>P'+x.slot+' '+x.bus+'</b></div>';}).join(''):'No USB/BT controllers detected.';}"
    "async function setDV(en,m){var r=await j('/api/direct_video',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({direct_video:en,direct_video_mode:m})});document.getElementById('dvout').textContent=JSON.stringify(r);loadStatus();}"
    "async function loadScaler(){var d=await j('/api/scaler');document.getElementById('sc_out').textContent='Filter: '+d.filter+' | TATE: '+d.rotate+' deg | Scanlines: '+d.scanlines+'%';}"
    "async function setScaler(f,r,sl){var b={};if(f!==null)b.filter=f;if(r!==null)b.rotate=r;if(sl!==null)b.scanlines=sl;var res=await j('/api/scaler',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(b)});document.getElementById('sc_out').textContent='Filter: '+res.filter+' | TATE: '+res.rotate+' deg | Scanlines: '+res.scanlines+'% | live='+res.live_applied;loadStatus();}"
    "loadStatus();loadCores();loadIni();loadScripts();loadInputs();loadRecs();loadPeers();loadScaler();"
    "setInterval(function(){loadStatus();loadPeers();loadRecs();},5000);</script></body></html>";

static void handle_stream_child(int cfd, const char *query) {
    int max_frames = 0;
    if (query && strstr(query, "max_frames=")) {
        max_frames = atoi(strstr(query, "max_frames=") + 11);
    }
    const char *hdr =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n\r\n";
    if (!send_all(cfd, hdr, strlen(hdr))) return;

    uint32_t seq = 0;
    while (g_run) {
        size_t plen = 0;
        uint8_t *png = capture_frame_png(&plen, seq++);
        if (!png) { usleep(200000); continue; }
        char part[160];
        int pl = snprintf(part, sizeof(part),
            "--frame\r\nContent-Type: image/png\r\nContent-Length: %zu\r\n\r\n", plen);
        bool ok = send_all(cfd, part, (size_t)pl) &&
                  send_all(cfd, png, plen) &&
                  send_all(cfd, "\r\n", 2);
        free(png);
        if (!ok) break;
        if (max_frames > 0 && (int)seq >= max_frames) break;
        usleep(200000); /* ~5 fps */
    }
}

static void handle_client(int cfd, int sfd) {
    char req[8192];
    ssize_t n = recv(cfd, req, sizeof(req) - 1, 0);
    if (n <= 0) return;
    req[n] = '\0';

    char method[16] = "", path[256] = "";
    if (sscanf(req, "%15s %255s", method, path) != 2) {
        send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"bad request\"}", 23);
        return;
    }
    const char *query = "";
    char *q = strchr(path, '?');
    if (q) { *q = '\0'; query = q + 1; }
    if (strstr(path, "..")) {
        send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"path traversal rejected\"}", 35);
        return;
    }
    const char *body = strstr(req, "\r\n\r\n");
    body = body ? (body + 4) : "";

    char ini_path[512];
    rpath(ini_path, sizeof(ini_path), "/media/fat/MiSTer.ini");
    mister_ini_t ini;
    mister_ini_init(&ini);
    mister_ini_load(&ini, ini_path);

    if (strcmp(method, "GET") == 0 && strcmp(path, "/") == 0) {
        send_resp(cfd, 200, "OK", "text/html; charset=utf-8", INDEX_HTML, strlen(INDEX_HTML));
        return;
    }
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/stream") == 0) {
        pid_t pid = fork();
        if (pid == 0) {
            close(sfd);
            struct timeval tv = { 5, 0 };
            setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            handle_stream_child(cfd, query);
            close(cfd);
            _exit(0);
        }
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/record/start") == 0) {
        if (g_rec_pid > 0 && kill(g_rec_pid, 0) == 0) {
            char out[256];
            int ol = snprintf(out, sizeof(out), "{\"ok\":true,\"recording\":true,\"session\":\"%s\"}", g_rec_session);
            send_resp(cfd, 200, "OK", "application/json", out, (size_t)ol);
            return;
        }
        char rec_root[512], sdir[640], sess[64];
        rpath(rec_root, sizeof(rec_root), "/media/fat/recordings");
        mkdir(rec_root, 0755);
        time_t now = time(NULL);
        struct tm tm_now;
        localtime_r(&now, &tm_now);
        snprintf(sess, sizeof(sess), "rec_%04d%02d%02d_%02d%02d%02d",
                 tm_now.tm_year + 1900, tm_now.tm_mon + 1, tm_now.tm_mday,
                 tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec);
        snprintf(sdir, sizeof(sdir), "%s/%s", rec_root, sess);
        mkdir(sdir, 0755);
        write_rec_manifest(sdir, sess, "recording", (long)now, 0);

        pid_t pid = fork();
        if (pid == 0) {
            close(sfd);
            close(cfd);
            g_rec_run = 1;
            signal(SIGTERM, on_rec_sig);
            signal(SIGINT, on_rec_sig);
            int frame_idx = 0;
            while (g_rec_run && frame_idx < 3600) {
                size_t plen = 0;
                uint8_t *png = capture_frame_png(&plen, (uint32_t)frame_idx);
                if (png) {
                    char fp[768];
                    snprintf(fp, sizeof(fp), "%s/frame_%06d.png", sdir, ++frame_idx);
                    FILE *f = fopen(fp, "wb");
                    if (f) { fwrite(png, 1, plen, f); fclose(f); }
                    free(png);
                }
                if ((frame_idx % 5) == 0) write_rec_manifest(sdir, sess, "recording", (long)now, frame_idx);
                usleep(200000);
            }
            write_rec_manifest(sdir, sess, "stopped", (long)now, frame_idx);
            _exit(0);
        }
        if (pid < 0) {
            send_resp(cfd, 500, "Error", "application/json", "{\"error\":\"fork failed\"}", 23);
            return;
        }
        g_rec_pid = pid;
        snprintf(g_rec_session, sizeof(g_rec_session), "%s", sess);
        char out[256];
        int ol = snprintf(out, sizeof(out), "{\"ok\":true,\"recording\":true,\"session\":\"%s\"}", sess);
        send_resp(cfd, 200, "OK", "application/json", out, (size_t)ol);
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/record/stop") == 0) {
        char sess[64];
        snprintf(sess, sizeof(sess), "%s", g_rec_session);
        if (g_rec_pid > 0) {
            pid_t p = g_rec_pid;
            kill(p, SIGTERM);
            for (int i = 0; i < 20 && g_rec_pid == p; i++) usleep(50000);
            g_rec_pid = -1;
            g_rec_session[0] = '\0';
        }
        int frames = 0;
        if (sess[0]) {
            char rec_root[512], sdir[640];
            rpath(rec_root, sizeof(rec_root), "/media/fat/recordings");
            snprintf(sdir, sizeof(sdir), "%s/%s", rec_root, sess);
            frames = count_session_frames(sdir, NULL);
        }
        char out[256];
        int ol = snprintf(out, sizeof(out), "{\"ok\":true,\"recording\":false,\"session\":\"%s\",\"frames\":%d}", sess, frames);
        send_resp(cfd, 200, "OK", "application/json", out, (size_t)ol);
        return;
    }
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/recordings") == 0) {
        bool rec_active = (g_rec_pid > 0 && kill(g_rec_pid, 0) == 0);
        char rec_root[512];
        rpath(rec_root, sizeof(rec_root), "/media/fat/recordings");
        char out[8192];
        size_t pos = (size_t)snprintf(out, sizeof(out),
            "{\"recording\":%s,\"active_session\":\"%s\",\"vcu_available\":%s,"
            "\"vcu_note\":\"6.18.0-z86 kernel has CONFIG_MEDIA_SUPPORT=n (no /dev/allegro*); pure-C fb0 PNG stream & recorder active\","
            "\"recordings\":[",
            rec_active ? "true" : "false", rec_active ? g_rec_session : "",
            vcu_device_present() ? "true" : "false");
        DIR *d = opendir(rec_root);
        int cnt = 0;
        if (d) {
            struct dirent *e;
            while ((e = readdir(d)) != NULL && pos + 200 < sizeof(out)) {
                if (strncmp(e->d_name, "rec_", 4) != 0 || !is_safe_ident(e->d_name)) continue;
                char sdir[640];
                snprintf(sdir, sizeof(sdir), "%s/%s", rec_root, e->d_name);
                uint64_t bytes = 0;
                int frames = count_session_frames(sdir, &bytes);
                pos += (size_t)snprintf(out + pos, sizeof(out) - pos,
                    "%s{\"session\":\"%s\",\"frames\":%d,\"bytes\":%llu}",
                    cnt++ ? "," : "", e->d_name, frames, (unsigned long long)bytes);
            }
            closedir(d);
        }
        pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "]}");
        send_resp(cfd, 200, "OK", "application/json", out, pos);
        return;
    }
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/peers") == 0) {
        char ppath[512];
        rpath(ppath, sizeof(ppath), "/run/kv260_lan_peers.json");
        FILE *f = fopen(ppath, "rb");
        if (f) {
            char buf[8192];
            size_t r = fread(buf, 1, sizeof(buf) - 1, f);
            fclose(f);
            if (r > 0) {
                buf[r] = '\0';
                send_resp(cfd, 200, "OK", "application/json", buf, r);
                return;
            }
        }
        const char *empty = "{\"proto\":\"kv260_mister_v1\",\"udp_port\":31390,\"count\":0,\"peers\":[]}";
        send_resp(cfd, 200, "OK", "application/json", empty, strlen(empty));
        return;
    }
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/status") == 0) {
        hw_telemetry_t t;
        hw_telemetry_read(&t, g_sysfs[0] ? g_sysfs : NULL);
        char active[64];
        detect_active_core(active, sizeof(active));
        uint32_t used = (t.mem_total_mb >= t.mem_avail_mb) ? (t.mem_total_mb - t.mem_avail_mb) : 0;
        double core_fps = 0.0;
        unsigned core_frames = 0;
        char core_res[32] = "";
        struct stat tst;
        if (stat("/run/kv260-core-telemetry.json", &tst) == 0 && (time(NULL) - tst.st_mtime) <= 10) {
            FILE *tf = fopen("/run/kv260-core-telemetry.json", "r");
            if (tf) {
                char tbuf[256];
                if (fgets(tbuf, sizeof(tbuf), tf)) {
                    const char *p;
                    if ((p = strstr(tbuf, "\"core_fps\":")) != NULL) core_fps = atof(p + 11);
                    if ((p = strstr(tbuf, "\"core_frames\":")) != NULL) core_frames = (unsigned)strtoul(p + 14, NULL, 10);
                    if ((p = strstr(tbuf, "\"core_res\":\"")) != NULL) {
                        p += 12;
                        size_t ri = 0;
                        while (p[ri] && p[ri] != '"' && ri + 1 < sizeof(core_res)) { core_res[ri] = p[ri]; ri++; }
                        core_res[ri] = '\0';
                    }
                }
                fclose(tf);
            }
        }
        unsigned lat_us = 0, lat_avg_us = 0, lat_max_us = 0, lat_samples = 0;
        webui_read_latency_telemetry(&lat_us, &lat_avg_us, &lat_max_us, &lat_samples);
        char out[1536];
        int ol = snprintf(out, sizeof(out),
            "{\"active_core\":\"%s\",\"core_fps\":%.2f,\"core_frames\":%u,\"core_res\":\"%s\","
            "\"latency_us\":%u,\"latency_avg_us\":%u,\"latency_max_us\":%u,\"latency_samples\":%u,"
            "\"has_temp\":%s,\"die_temp_c\":%.2f,"
            "\"has_power\":%s,\"power_w\":%.3f,\"voltage_v\":%.3f,\"current_a\":%.3f,"
            "\"load1\":%.2f,\"mem_used_mb\":%u,\"mem_total_mb\":%u,\"uptime_sec\":%llu,"
            "\"ip\":\"%s\",\"video_mode\":\"%s\",\"boot_debug\":\"%s\","
            "\"scanlines\":\"%s\",\"shadow_mask\":\"%s\",\"direct_video\":\"%s\",\"direct_video_mode\":\"%s\",\"vscale_mode\":\"%s\",\"vga_scaler\":\"%s\"}",
            active, core_fps, core_frames, core_res, lat_us, lat_avg_us, lat_max_us, lat_samples, t.has_temp ? "true" : "false", t.die_temp_c,
            t.has_power ? "true" : "false", t.power_w, t.voltage_v, t.current_a,
            t.load1, used, t.mem_total_mb, (unsigned long long)t.uptime_sec, t.ip_addr,
            mister_ini_get(&ini, "MiSTer", "video_mode", "1080p60"),
            mister_ini_get(&ini, "MiSTer", "boot_debug", "0"),
            mister_ini_get(&ini, "MiSTer", "scanlines", "0"),
            mister_ini_get(&ini, "MiSTer", "shadow_mask", "off"),
            mister_ini_get(&ini, "MiSTer", "direct_video", "0"),
            mister_ini_get(&ini, "MiSTer", "direct_video_mode", "1920x240p60"),
            mister_ini_get(&ini, "MiSTer", "vscale_mode", "0"),
            mister_ini_get(&ini, "MiSTer", "vga_scaler", "0"));
        send_resp(cfd, 200, "OK", "application/json", out, (size_t)ol);
        return;
    }
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/cores") == 0) {
        core_catalog_t cat;
        core_catalog_scan(&cat, g_root, "/media/fat");
        char out[8192];
        size_t pos = (size_t)snprintf(out, sizeof(out), "{\"count\":%d,\"cores\":[", cat.count);
        for (int i = 0; i < cat.count && pos + 256 < sizeof(out); i++) {
            char en[128], ed[128];
            json_escape(en, sizeof(en), cat.items[i].name);
            json_escape(ed, sizeof(ed), cat.items[i].category);
            pos += (size_t)snprintf(out + pos, sizeof(out) - pos,
                "%s{\"id\":\"%s\",\"name\":\"%s\",\"category\":\"%s\"}",
                (i > 0) ? "," : "", cat.items[i].id, en, ed);
        }
        pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "]}");
        send_resp(cfd, 200, "OK", "application/json", out, pos);
        return;
    }
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/ini") == 0) {
        char out[1024];
        int ol = snprintf(out, sizeof(out),
            "{\"video_mode\":\"%s\",\"aspect_ratio\":\"%s\",\"boot_debug\":\"%s\","
            "\"menu_theme\":\"%s\",\"audio_mode\":\"%s\",\"scanlines\":\"%s\","
            "\"shadow_mask\":\"%s\",\"webui_port\":\"%s\"}",
            mister_ini_get(&ini, "MiSTer", "video_mode", "1080p60"),
            mister_ini_get(&ini, "MiSTer", "aspect_ratio", "auto"),
            mister_ini_get(&ini, "MiSTer", "boot_debug", "0"),
            mister_ini_get(&ini, "MiSTer", "menu_theme", "mister"),
            mister_ini_get(&ini, "MiSTer", "audio_mode", "split"),
            mister_ini_get(&ini, "MiSTer", "scanlines", "0"),
            mister_ini_get(&ini, "MiSTer", "shadow_mask", "off"),
            mister_ini_get(&ini, "MiSTer", "webui_port", "8080"));
        send_resp(cfd, 200, "OK", "application/json", out, (size_t)ol);
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/ini") == 0) {
        char k[64], v[64];
        if (!extract_param(body, "key", k, sizeof(k)) || !extract_param(body, "value", v, sizeof(v)) ||
            !is_safe_ident(k) || !is_safe_ident(v)) {
            send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"invalid key or value\"}", 32);
            return;
        }
        mister_ini_set(&ini, "MiSTer", k, v);
        mister_ini_save(&ini, ini_path);
        if (!g_root[0] && (strcmp(k, "boot_debug") == 0 || strcmp(k, "video_mode") == 0)) {
            pid_t pid = fork();
            if (pid == 0) { char *a[] = { "/usr/local/bin/kv260-boot-config", "--apply", NULL }; execv(a[0], a); _exit(127); }
            if (pid > 0) waitpid(pid, NULL, 0);
        }
        send_resp(cfd, 200, "OK", "application/json", "{\"ok\":true}", 11);
        return;
    }
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/screenshot.png") == 0) {
        size_t plen = 0;
        uint8_t *png = capture_frame_png(&plen, 0);
        if (!png) {
            send_resp(cfd, 503, "Unavailable", "application/json", "{\"error\":\"fb0 unavailable\"}", 27);
            return;
        }
        send_resp(cfd, 200, "OK", "image/png", png, plen);
        free(png);
        return;
    }
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/scripts") == 0) {
        char sdir[512]; rpath(sdir, sizeof(sdir), "/media/fat/Scripts");
        DIR *d = opendir(sdir);
        char out[4096];
        size_t pos = (size_t)snprintf(out, sizeof(out), "{\"scripts\":[");
        int cnt = 0;
        if (d) {
            struct dirent *e;
            while ((e = readdir(d)) != NULL && pos + 128 < sizeof(out)) {
                size_t l = strlen(e->d_name);
                if (l > 3 && strcmp(e->d_name + l - 3, ".sh") == 0 && is_safe_ident(e->d_name)) {
                    pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "%s\"%s\"", cnt++ ? "," : "", e->d_name);
                }
            }
            closedir(d);
        }
        pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "]}");
        send_resp(cfd, 200, "OK", "application/json", out, pos);
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/scripts/run") == 0) {
        char scr[128];
        if (!extract_param(body, "script", scr, sizeof(scr)) || !is_safe_ident(scr)) {
            send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"invalid script name\"}", 31);
            return;
        }
        size_t sl = strlen(scr);
        if (sl <= 3 || strcmp(scr + sl - 3, ".sh") != 0) {
            send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"must end in .sh\"}", 27);
            return;
        }
        char sp[512];
        snprintf(sp, sizeof(sp), "%s/media/fat/Scripts/%s", g_root, scr);
        if (access(sp, R_OK) != 0) {
            send_resp(cfd, 404, "Not Found", "application/json", "{\"error\":\"script not found\"}", 28);
            return;
        }
        int pfd[2];
        if (pipe(pfd) != 0) { send_resp(cfd, 500, "Error", "application/json", "{\"error\":\"pipe\"}", 16); return; }
        pid_t pid = fork();
        if (pid == 0) {
            close(pfd[0]); dup2(pfd[1], STDOUT_FILENO); dup2(pfd[1], STDERR_FILENO); close(pfd[1]);
            char *a[] = { "/bin/sh", sp, NULL }; execv(a[0], a); _exit(127);
        }
        close(pfd[1]);
        char raw[3072]; size_t got = 0; ssize_t r;
        while (got + 1 < sizeof(raw) && (r = read(pfd[0], raw + got, sizeof(raw) - 1 - got)) > 0) got += (size_t)r;
        raw[got] = '\0'; close(pfd[0]);
        int st = 0; if (pid > 0) waitpid(pid, &st, 0);
        char esc[6400]; json_escape(esc, sizeof(esc), raw);
        char out[7000];
        int ol = snprintf(out, sizeof(out), "{\"ok\":true,\"exit_code\":%d,\"output\":\"%s\"}", WEXITSTATUS(st), esc);
        send_resp(cfd, 200, "OK", "application/json", out, (size_t)ol);
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/launch") == 0) {
        char id[128];
        if (!extract_param(body, "id", id, sizeof(id)) || !is_safe_ident(id)) {
            send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"invalid core id\"}", 27);
            return;
        }
        core_catalog_t cat; core_catalog_scan(&cat, g_root, "/media/fat");
        const core_manifest_t *found = NULL;
        for (int i = 0; i < cat.count; i++) if (strcmp(cat.items[i].id, id) == 0) { found = &cat.items[i]; break; }
        if (!found) {
            send_resp(cfd, 404, "Not Found", "application/json", "{\"error\":\"core not found\"}", 26);
            return;
        }
        if (!g_root[0]) {
            pid_t pid = fork();
            if (pid == 0) {
                char *a[] = { "/usr/local/bin/kv260-core-run", (char *)found->manifest_path, NULL };
                execv(a[0], a); _exit(127);
            }
        }
        send_resp(cfd, 200, "OK", "application/json", "{\"ok\":true,\"launched\":true}", 27);
        return;
    }
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/inputs") == 0) {
        input_inventory_t inv;
        char mdir[512]; rpath(mdir, sizeof(mdir), "/media/fat/config/inputs");
        input_inventory_scan(&inv, "/dev/input", mdir);
        char out[8192];
        size_t pos = (size_t)snprintf(out, sizeof(out), "{\"count\":%d,\"p1\":%d,\"p2\":%d,\"devices\":[",
                                      inv.count, inv.p1_idx, inv.p2_idx);
        for (int i = 0; i < inv.count && pos + 320 < sizeof(out); i++) {
            char en[160]; json_escape(en, sizeof(en), inv.devs[i].name);
            pos += (size_t)snprintf(out + pos, sizeof(out) - pos,
                "%s{\"path\":\"%s\",\"name\":\"%s\",\"bus\":\"%s\",\"vid\":\"%04x\",\"pid\":\"%04x\","
                "\"gamepad\":%s,\"keyboard\":%s,\"mouse\":%s,\"slot\":%d,\"has_map\":%s}",
                (i > 0) ? "," : "", inv.devs[i].path, en, input_bus_name(inv.devs[i].bustype),
                (unsigned)inv.devs[i].vendor, (unsigned)inv.devs[i].product,
                inv.devs[i].is_gamepad ? "true" : "false",
                inv.devs[i].is_keyboard ? "true" : "false",
                inv.devs[i].is_mouse ? "true" : "false",
                inv.devs[i].slot, inv.devs[i].has_map ? "true" : "false");
        }
        pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "]}");
        send_resp(cfd, 200, "OK", "application/json", out, pos);
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/direct_video") == 0) {
        char en[16] = "", mode[32] = "";
        json_get_str(body, "direct_video", en, sizeof(en));
        json_get_str(body, "direct_video_mode", mode, sizeof(mode));
        if ((en[0] && strcmp(en, "0") != 0 && strcmp(en, "1") != 0) ||
            (mode[0] && strcmp(mode, "1920x240p60") != 0 && strcmp(mode, "2560x240p60") != 0 &&
             strcmp(mode, "1440x480i60") != 0 && strcmp(mode, "640x480p60") != 0)) {
            send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"invalid direct_video param\"}", 37);
            return;
        }
        mister_ini_t dv_ini; mister_ini_init(&dv_ini); mister_ini_load(&dv_ini, ini_path);
        if (en[0]) mister_ini_set(&dv_ini, "MiSTer", "direct_video", en);
        if (mode[0]) mister_ini_set(&dv_ini, "MiSTer", "direct_video_mode", mode);
        mister_ini_save(&dv_ini, ini_path);
        char out[256];
        int ol = snprintf(out, sizeof(out),
            "{\"ok\":true,\"direct_video\":\"%s\",\"direct_video_mode\":\"%s\",\"edid_guard\":\"dry_run_safe\"}",
            mister_ini_get(&dv_ini, "MiSTer", "direct_video", "0"),
            mister_ini_get(&dv_ini, "MiSTer", "direct_video_mode", "1920x240p60"));
        send_resp(cfd, 200, "OK", "application/json", out, (size_t)ol);
        return;
    }
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/scaler") == 0) {
        mister_ini_t sc_ini; mister_ini_init(&sc_ini); mister_ini_load(&sc_ini, ini_path);
        unsigned lat_us = 0, lat_avg_us = 0, lat_max_us = 0, lat_samples = 0;
        webui_read_latency_telemetry(&lat_us, &lat_avg_us, &lat_max_us, &lat_samples);
        char out[448];
        int ol = snprintf(out, sizeof(out),
            "{\"filter\":\"%s\",\"rotate\":\"%s\",\"scanlines\":\"%s\",\"input_hud\":\"%s\","
            "\"latency_us\":%u,\"latency_avg_us\":%u,\"latency_max_us\":%u,\"latency_samples\":%u}",
            mister_ini_get(&sc_ini, "MiSTer", "scaler_filter", "sharp_bilinear"),
            mister_ini_get(&sc_ini, "MiSTer", "tate_rotate", "0"),
            mister_ini_get(&sc_ini, "MiSTer", "scanlines", "0"),
            mister_ini_get(&sc_ini, "MiSTer", "input_hud", "0"),
            lat_us, lat_avg_us, lat_max_us, lat_samples);
        send_resp(cfd, 200, "OK", "application/json", out, (size_t)ol);
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/scaler") == 0) {
        char flt[32] = "", rot[16] = "", sl[16] = "", hud[16] = "";
        json_get_str(body, "filter", flt, sizeof(flt));
        json_get_str(body, "rotate", rot, sizeof(rot));
        json_get_str(body, "scanlines", sl, sizeof(sl));
        json_get_str(body, "input_hud", hud, sizeof(hud));
        if ((flt[0] && strcmp(flt, "nearest") != 0 && strcmp(flt, "sharp_bilinear") != 0 && strcmp(flt, "bilinear") != 0) ||
            (rot[0] && strcmp(rot, "0") != 0 && strcmp(rot, "90") != 0 && strcmp(rot, "180") != 0 && strcmp(rot, "270") != 0) ||
            (sl[0]  && strcmp(sl,  "0") != 0 && strcmp(sl,  "25") != 0 && strcmp(sl,  "50") != 0 && strcmp(sl,  "75") != 0) ||
            (hud[0] && strcmp(hud, "0") != 0 && strcmp(hud, "1") != 0)) {
            send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"invalid scaler param\"}", 32);
            return;
        }
        mister_ini_t sc_ini; mister_ini_init(&sc_ini); mister_ini_load(&sc_ini, ini_path);
        if (flt[0]) mister_ini_set(&sc_ini, "MiSTer", "scaler_filter", flt);
        if (rot[0]) mister_ini_set(&sc_ini, "MiSTer", "tate_rotate", rot);
        if (sl[0])  mister_ini_set(&sc_ini, "MiSTer", "scanlines", sl);
        if (hud[0]) mister_ini_set(&sc_ini, "MiSTer", "input_hud", hud);
        mister_ini_save(&sc_ini, ini_path);

        const char *ef = mister_ini_get(&sc_ini, "MiSTer", "scaler_filter", "sharp_bilinear");
        const char *er = mister_ini_get(&sc_ini, "MiSTer", "tate_rotate", "0");
        const char *es = mister_ini_get(&sc_ini, "MiSTer", "scanlines", "0");
        uint32_t fcode = (strcmp(ef, "sharp_bilinear") == 0) ? 1u : (strcmp(ef, "bilinear") == 0) ? 2u : 0u;
        uint32_t rcode = (strcmp(er, "90") == 0) ? 1u : (strcmp(er, "180") == 0) ? 2u : (strcmp(er, "270") == 0) ? 3u : 0u;
        int scode      = (strcmp(es, "25") == 0) ? 1  : (strcmp(es, "50") == 0) ? 2  : (strcmp(es, "75") == 0) ? 3  : 0;
        const char *eh = mister_ini_get(&sc_ini, "MiSTer", "input_hud", "0");
        int hcode = (strcmp(eh, "1") == 0) ? 1 : 0;
        uint32_t ascal_ctrl = (fcode << 4) | 0x04u | (rcode & 3u);
        bool live_ok = webui_apply_scaler_mmio(!g_root[0], ascal_ctrl, scode, hcode);

        char out[320];
        int ol = snprintf(out, sizeof(out),
            "{\"ok\":true,\"filter\":\"%s\",\"rotate\":\"%s\",\"scanlines\":\"%s\",\"input_hud\":\"%s\",\"ascal_ctrl\":\"0x%02X\",\"live_applied\":%s}",
            ef, er, es, eh, ascal_ctrl, live_ok ? "true" : "false");
        send_resp(cfd, 200, "OK", "application/json", out, (size_t)ol);
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/upload") == 0) {
        const char *qs = query[0] ? query : NULL;
        char dir[32] = "", name[128] = "";
        if (qs) {
            const char *dp = strstr(qs, "dir=");
            const char *np = strstr(qs, "name=");
            if (dp) {
                dp += 4; size_t i = 0;
                while (dp[i] && dp[i] != '&' && i + 1 < sizeof(dir)) { dir[i] = dp[i]; i++; }
                dir[i] = '\0';
            }
            if (np) {
                np += 5; size_t i = 0;
                while (np[i] && np[i] != '&' && i + 1 < sizeof(name)) { name[i] = np[i]; i++; }
                name[i] = '\0';
            }
        }
        bool dir_ok = (strcmp(dir, "cores") == 0 || strcmp(dir, "cheats") == 0 ||
                       strcmp(dir, "games") == 0 || strcmp(dir, "config") == 0 ||
                       strcmp(dir, "Scripts") == 0);
        const char *ext = strrchr(name, '.');
        bool ext_ok = ext && (strcmp(ext, ".vhd") == 0 || strcmp(ext, ".mra") == 0 ||
                              strcmp(ext, ".cht") == 0 || strcmp(ext, ".kvcore") == 0 ||
                              strcmp(ext, ".map") == 0 || strcmp(ext, ".sh") == 0);
        if (!dir_ok || !ext_ok || !is_safe_ident(name)) {
            send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"rejected dir or filename\"}", 37);
            return;
        }
        char dpath[512], fpath[700], tpath[768];
        char rel[256];
        snprintf(rel, sizeof(rel), "/media/fat/%s", dir);
        rpath(dpath, sizeof(dpath), rel);
        mkdir(dpath, 0755);
        snprintf(fpath, sizeof(fpath), "%s/%s", dpath, name);
        snprintf(tpath, sizeof(tpath), "%s.tmp.%d", fpath, (int)getpid());
        FILE *f = fopen(tpath, "wb");
        if (!f) {
            send_resp(cfd, 500, "Internal Server Error", "application/json", "{\"error\":\"write failed\"}", 24);
            return;
        }
        size_t blen = strlen(body);
        fwrite(body, 1, blen, f);
        fflush(f); fclose(f);
        if (rename(tpath, fpath) != 0) { unlink(tpath); send_resp(cfd, 500, "Error", "application/json", "{\"error\":\"rename failed\"}", 25); return; }
        char out[256];
        int ol = snprintf(out, sizeof(out), "{\"ok\":true,\"dir\":\"%s\",\"name\":\"%s\",\"bytes\":%zu}", dir, name, blen);
        send_resp(cfd, 200, "OK", "application/json", out, (size_t)ol);
        return;
    }
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/media") == 0) {
        char out[8192];
        size_t pos = 0;
        pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "{\"slots\":[");
        for (unsigned i = 0; i < HPS_MAX_VD_SLOTS; i++) {
            char ep[320];
            json_escape(ep, sizeof(ep), g_hps.slots[i].path);
            pos += (size_t)snprintf(out + pos, sizeof(out) - pos,
                "%s{\"slot\":%u,\"mounted\":%s,\"readonly\":%s,\"size_bytes\":%llu,\"path\":\"%s\"}",
                i ? "," : "", i,
                g_hps.slots[i].mounted ? "true" : "false",
                g_hps.slots[i].readonly ? "true" : "false",
                (unsigned long long)g_hps.slots[i].size_bytes, ep);
        }
        char cpath[320];
        json_escape(cpath, sizeof(cpath), g_cdrom_path);
        unsigned ntrk = g_cdrom_mounted ? (g_cdrom_is_chd ? g_chd.num_tracks : g_cdrom.num_tracks) : 0u;
        uint32_t lout = g_cdrom_mounted ? (g_cdrom_is_chd ? g_chd.leadout_lba : g_cdrom.leadout_lba) : 0u;
        const char *fmt = !g_cdrom_mounted ? "none" : (g_cdrom_is_chd ? "chd" : "cue");
        pos += (size_t)snprintf(out + pos, sizeof(out) - pos,
            "],\"cdrom\":{\"mounted\":%s,\"format\":\"%s\",\"path\":\"%s\",\"num_tracks\":%u,\"leadout_lba\":%u,\"tracks\":[",
            g_cdrom_mounted ? "true" : "false", fmt, cpath, ntrk, lout);
        if (g_cdrom_mounted && !g_cdrom_is_chd) {
            for (unsigned t = 0; t < g_cdrom.num_tracks && pos + 160 < sizeof(out); t++) {
                const cdrom_track_t *tr = &g_cdrom.tracks[t];
                pos += (size_t)snprintf(out + pos, sizeof(out) - pos,
                    "%s{\"number\":%u,\"type\":\"%s\",\"start_lba\":%u,\"length_lba\":%u,\"sector_size\":%u}",
                    t ? "," : "", (unsigned)tr->number, cd_track_type_str(tr->type),
                    tr->start_lba, tr->length_lba, (unsigned)tr->sector_size);
            }
        } else if (g_cdrom_mounted && g_cdrom_is_chd) {
            for (unsigned t = 0; t < g_chd.num_tracks && pos + 160 < sizeof(out); t++) {
                const chd_track_t *tr = &g_chd.tracks[t];
                pos += (size_t)snprintf(out + pos, sizeof(out) - pos,
                    "%s{\"number\":%u,\"type\":\"%s\",\"start_lba\":%u,\"length_lba\":%u,\"sector_size\":%u}",
                    t ? "," : "", (unsigned)tr->number, cd_track_type_str(tr->type),
                    tr->start_lba, tr->length_lba, (unsigned)tr->sector_size);
            }
        }
        pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "]}}");
        send_resp(cfd, 200, "OK", "application/json", out, pos);
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/media") == 0) {
        char action[32], slot_s[16], relp[220], ro_s[16];
        action[0] = slot_s[0] = relp[0] = ro_s[0] = '\0';
        json_get_str(body, "action", action, sizeof(action));
        json_get_str(body, "slot", slot_s, sizeof(slot_s));
        json_get_str(body, "path", relp, sizeof(relp));
        json_get_str(body, "readonly", ro_s, sizeof(ro_s));

        if (strcmp(action, "mount") == 0) {
            unsigned slot = (unsigned)atoi(slot_s);
            if (slot >= HPS_MAX_VD_SLOTS || !is_safe_relpath(relp) || !has_media_ext(relp)) {
                send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"invalid slot or media path\"}", 38);
                return;
            }
            char full[512], rel[300];
            snprintf(rel, sizeof(rel), "/media/fat/%s", relp);
            rpath(full, sizeof(full), rel);
            bool ro = (strcmp(ro_s, "1") == 0 || strcmp(ro_s, "true") == 0);
            if (hps_io_mount_slot(&g_hps, slot, full, ro) != 0) {
                send_resp(cfd, 404, "Not Found", "application/json", "{\"error\":\"mount failed\"}", 24);
                return;
            }
            char out[256];
            int ol = snprintf(out, sizeof(out),
                "{\"ok\":true,\"slot\":%u,\"mounted\":true,\"size_bytes\":%llu}",
                slot, (unsigned long long)g_hps.slots[slot].size_bytes);
            send_resp(cfd, 200, "OK", "application/json", out, (size_t)ol);
            return;
        }
        if (strcmp(action, "unmount") == 0) {
            unsigned slot = (unsigned)atoi(slot_s);
            if (slot >= HPS_MAX_VD_SLOTS) {
                send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"invalid slot\"}", 24);
                return;
            }
            hps_io_unmount_slot(&g_hps, slot);
            char out[128];
            int ol = snprintf(out, sizeof(out), "{\"ok\":true,\"slot\":%u,\"mounted\":false}", slot);
            send_resp(cfd, 200, "OK", "application/json", out, (size_t)ol);
            return;
        }
        if (strcmp(action, "mount_cue") == 0 || strcmp(action, "mount_chd") == 0 || strcmp(action, "mount_cd") == 0) {
            if (!is_safe_relpath(relp) || !has_media_ext(relp)) {
                send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"invalid cdrom path\"}", 30);
                return;
            }
            char full[512], rel[300];
            snprintf(rel, sizeof(rel), "/media/fat/%s", relp);
            rpath(full, sizeof(full), rel);
            if (g_cdrom_mounted) {
                if (g_cdrom_is_chd) cdrom_chd_close(&g_chd);
                else cdrom_cue_close(&g_cdrom);
                g_cdrom_mounted = false;
                g_cdrom_is_chd = false;
            }
            const char *ext = strrchr(relp, '.');
            bool want_chd = (strcmp(action, "mount_chd") == 0) || (ext && strcmp(ext, ".chd") == 0);
            if (want_chd) {
                if (cdrom_chd_open(&g_chd, full) != 0) {
                    send_resp(cfd, 404, "Not Found", "application/json", "{\"error\":\"chd open failed\"}", 27);
                    return;
                }
                g_cdrom_mounted = true;
                g_cdrom_is_chd = true;
                snprintf(g_cdrom_path, sizeof(g_cdrom_path), "%s", relp);
                char fcc[5];
                cdrom_chd_fourcc_str(g_chd.hdr.compressors[0], fcc);
                char out[320];
                int ol = snprintf(out, sizeof(out),
                    "{\"ok\":true,\"mounted\":true,\"format\":\"chd\",\"codec\":\"%s\",\"hunk_bytes\":%u,\"num_tracks\":%u,\"leadout_lba\":%u}",
                    fcc, g_chd.hdr.hunk_bytes, g_chd.num_tracks, g_chd.leadout_lba);
                send_resp(cfd, 200, "OK", "application/json", out, (size_t)ol);
                return;
            }
            if (cdrom_cue_open(&g_cdrom, full) != 0) {
                send_resp(cfd, 404, "Not Found", "application/json", "{\"error\":\"cue open failed\"}", 27);
                return;
            }
            g_cdrom_mounted = true;
            g_cdrom_is_chd = false;
            snprintf(g_cdrom_path, sizeof(g_cdrom_path), "%s", relp);
            char out[256];
            int ol = snprintf(out, sizeof(out),
                "{\"ok\":true,\"mounted\":true,\"format\":\"cue\",\"num_tracks\":%u,\"leadout_lba\":%u}",
                g_cdrom.num_tracks, g_cdrom.leadout_lba);
            send_resp(cfd, 200, "OK", "application/json", out, (size_t)ol);
            return;
        }
        if (strcmp(action, "unmount_cue") == 0 || strcmp(action, "unmount_chd") == 0 || strcmp(action, "unmount_cd") == 0) {
            if (g_cdrom_mounted) {
                if (g_cdrom_is_chd) cdrom_chd_close(&g_chd);
                else cdrom_cue_close(&g_cdrom);
                g_cdrom_mounted = false;
                g_cdrom_is_chd = false;
            }
            g_cdrom_path[0] = '\0';
            send_resp(cfd, 200, "OK", "application/json", "{\"ok\":true,\"mounted\":false}", 27);
            return;
        }
        send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"unknown media action\"}", 32);
        return;
    }
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/saves") == 0) {
        char sroot[512];
        rpath(sroot, sizeof(sroot), "/media/fat/saves");
        char out[8192];
        size_t pos = 0;
        pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "{\"saves\":[");
        bool first = true;
        DIR *d = opendir(sroot);
        if (d) {
            struct dirent *ce;
            while ((ce = readdir(d)) != NULL && pos + 256 < sizeof(out)) {
                if (ce->d_name[0] == '.') continue;
                char cdir[700];
                snprintf(cdir, sizeof(cdir), "%s/%s", sroot, ce->d_name);
                DIR *cd = opendir(cdir);
                if (!cd) continue;
                struct dirent *fe;
                while ((fe = readdir(cd)) != NULL && pos + 256 < sizeof(out)) {
                    if (fe->d_name[0] == '.') continue;
                    char fpath[900];
                    snprintf(fpath, sizeof(fpath), "%s/%s", cdir, fe->d_name);
                    struct stat st;
                    if (stat(fpath, &st) != 0 || !S_ISREG(st.st_mode)) continue;
                    char ec[128], ef[160];
                    json_escape(ec, sizeof(ec), ce->d_name);
                    json_escape(ef, sizeof(ef), fe->d_name);
                    pos += (size_t)snprintf(out + pos, sizeof(out) - pos,
                        "%s{\"core\":\"%s\",\"file\":\"%s\",\"bytes\":%llu}",
                        first ? "" : ",", ec, ef, (unsigned long long)st.st_size);
                    first = false;
                }
                closedir(cd);
            }
            closedir(d);
        }
        pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "]}");
        send_resp(cfd, 200, "OK", "application/json", out, pos);
        return;
    }
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/cheats") == 0) {
        char core[64];
        webui_get_query_param(query, "core", core, sizeof(core));
        if (!core[0]) webui_default_core(core, sizeof(core));
        if (!is_safe_core_id(core)) {
            send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"invalid core id\"}", 27);
            return;
        }
        char cht_path[512], state_path[540];
        snprintf(cht_path, sizeof(cht_path), "%s/media/fat/cheats/%s.cht", g_root, core);
        snprintf(state_path, sizeof(state_path), "%s.state", cht_path);
        memset(&g_cheats, 0, sizeof(g_cheats));
        bool loaded = (cheats_load_file(&g_cheats, cht_path) >= 0);
        if (loaded) (void)cheats_load_state(&g_cheats, state_path);

        char out[8192];
        size_t pos = 0;
        char ec[96], ep[300];
        json_escape(ec, sizeof(ec), core);
        json_escape(ep, sizeof(ep), cht_path);
        pos += (size_t)snprintf(out + pos, sizeof(out) - pos,
            "{\"core\":\"%s\",\"path\":\"%s\",\"loaded\":%s,\"count\":%d,\"cheats\":[",
            ec, ep, loaded ? "true" : "false", g_cheats.count);
        for (int i = 0; i < g_cheats.count && pos + 256 < sizeof(out); i++) {
            char en[128];
            json_escape(en, sizeof(en), g_cheats.items[i].name);
            pos += (size_t)snprintf(out + pos, sizeof(out) - pos,
                "%s{\"index\":%d,\"name\":\"%s\",\"addr\":\"0x%08x\",\"value\":\"0x%08x\",\"enabled\":%s}",
                i ? "," : "", i, en, g_cheats.items[i].addr, g_cheats.items[i].value,
                g_cheats.items[i].enabled ? "true" : "false");
        }
        pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "]}");
        send_resp(cfd, 200, "OK", "application/json", out, pos);
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/cheats") == 0) {
        char action[32] = "", core[64] = "", idx_s[16] = "", file_rel[128] = "";
        json_get_str(body, "action", action, sizeof(action));
        json_get_str(body, "core", core, sizeof(core));
        json_get_str(body, "index", idx_s, sizeof(idx_s));
        json_get_str(body, "file", file_rel, sizeof(file_rel));
        if (!core[0]) webui_default_core(core, sizeof(core));
        if (!is_safe_core_id(core) || strstr(file_rel, "..") || strchr(file_rel, '/')) {
            send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"invalid core or file\"}", 32);
            return;
        }
        char cdir[512], cht_path[560], state_path[580];
        snprintf(cdir, sizeof(cdir), "%s/media/fat/cheats", g_root);
        snprintf(cht_path, sizeof(cht_path), "%s/%s", cdir, file_rel[0] ? file_rel : "");
        if (!file_rel[0]) snprintf(cht_path, sizeof(cht_path), "%s/%s.cht", cdir, core);
        snprintf(state_path, sizeof(state_path), "%s.state", cht_path);

        if (strcmp(action, "load") == 0) {
            memset(&g_cheats, 0, sizeof(g_cheats));
            if (cheats_load_file(&g_cheats, cht_path) < 0) {
                send_resp(cfd, 404, "Not Found", "application/json", "{\"error\":\"cheat file not found\"}", 32);
                return;
            }
            (void)cheats_load_state(&g_cheats, state_path);
            char out[256];
            int n = snprintf(out, sizeof(out), "{\"ok\":true,\"action\":\"load\",\"core\":\"%s\",\"count\":%d}", core, g_cheats.count);
            send_resp(cfd, 200, "OK", "application/json", out, (size_t)n);
            return;
        }
        if (strcmp(action, "toggle") == 0) {
            if (g_cheats.count == 0) {
                (void)cheats_load_file(&g_cheats, cht_path);
                (void)cheats_load_state(&g_cheats, state_path);
            }
            int idx = atoi(idx_s);
            int st = cheats_toggle(&g_cheats, idx);
            if (st < 0) {
                send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"invalid cheat index\"}", 31);
                return;
            }
            webui_mkdir_p_simple(cdir);
            (void)cheats_save_state(&g_cheats, state_path);
            uint8_t pkt[CHEATS_MAX * 16];
            int pbytes = cheats_serialize_packets(&g_cheats, pkt, sizeof(pkt));
            char out[256];
            int n = snprintf(out, sizeof(out),
                "{\"ok\":true,\"action\":\"toggle\",\"core\":\"%s\",\"index\":%d,\"enabled\":%s,\"packet_bytes\":%d}",
                core, idx, st ? "true" : "false", pbytes > 0 ? pbytes : 0);
            send_resp(cfd, 200, "OK", "application/json", out, (size_t)n);
            return;
        }
        send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"unknown cheats action\"}", 33);
        return;
    }
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/savestate") == 0) {
        char core[64];
        webui_get_query_param(query, "core", core, sizeof(core));
        if (!core[0]) webui_default_core(core, sizeof(core));
        if (!is_safe_core_id(core)) {
            send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"invalid core id\"}", 27);
            return;
        }
        kss_slot_info_t slots[KSS_MAX_SLOTS];
        kss_list_slots(g_root, core, slots);
        char out[2048];
        size_t pos = 0;
        char ec[96];
        json_escape(ec, sizeof(ec), core);
        pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "{\"core\":\"%s\",\"slots\":[", ec);
        for (int i = 0; i < KSS_MAX_SLOTS; i++) {
            pos += (size_t)snprintf(out + pos, sizeof(out) - pos,
                "%s{\"slot\":%d,\"exists\":%s,\"valid\":%s,\"timestamp\":%llu,\"size\":%u}",
                i ? "," : "", i + 1,
                slots[i].exists ? "true" : "false",
                slots[i].valid ? "true" : "false",
                (unsigned long long)slots[i].timestamp,
                slots[i].payload_len);
        }
        pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "]}");
        send_resp(cfd, 200, "OK", "application/json", out, pos);
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/savestate") == 0) {
        char action[32] = "", core[64] = "", slot_s[16] = "";
        json_get_str(body, "action", action, sizeof(action));
        json_get_str(body, "core", core, sizeof(core));
        json_get_str(body, "slot", slot_s, sizeof(slot_s));
        if (!core[0]) webui_default_core(core, sizeof(core));
        int slot_ui = atoi(slot_s);
        if (!is_safe_core_id(core) || slot_ui < 1 || slot_ui > KSS_MAX_SLOTS) {
            send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"invalid core or slot (1..4)\"}", 39);
            return;
        }
        uint32_t slot0 = (uint32_t)(slot_ui - 1);
        char spath[512], sdir[512];
        kss_slot_path(spath, sizeof(spath), g_root, core, slot0);
        snprintf(sdir, sizeof(sdir), "%s/media/fat/savestates/%s", g_root, core);

        if (strcmp(action, "save") == 0) {
            webui_mkdir_p_simple(sdir);
            uint8_t state[WEBUI_STATE_SIZE];
            webui_capture_state(core, state);
            if (kss_save(spath, core, slot0, state, WEBUI_STATE_SIZE) != 0) {
                send_resp(cfd, 500, "Internal Server Error", "application/json", "{\"error\":\"kss_save failed\"}", 27);
                return;
            }
            if (g_rewind_ready) {
                snprintf(g_rewind_core, sizeof(g_rewind_core), "%s", core);
                (void)rewind_ring_push(&g_rewind, state, WEBUI_STATE_SIZE);
            }
            char out[256];
            int n = snprintf(out, sizeof(out),
                "{\"ok\":true,\"action\":\"save\",\"core\":\"%s\",\"slot\":%d,\"size\":%u}",
                core, slot_ui, (unsigned)WEBUI_STATE_SIZE);
            send_resp(cfd, 200, "OK", "application/json", out, (size_t)n);
            return;
        }
        if (strcmp(action, "load") == 0) {
            uint8_t state[WEBUI_STATE_SIZE];
            uint32_t out_len = 0;
            kss_header_t hdr;
            if (kss_load(spath, core, state, WEBUI_STATE_SIZE, &out_len, &hdr) != 0) {
                send_resp(cfd, 404, "Not Found", "application/json", "{\"error\":\"savestate not found or crc fail\"}", 43);
                return;
            }
            char out[256];
            int n = snprintf(out, sizeof(out),
                "{\"ok\":true,\"action\":\"load\",\"core\":\"%s\",\"slot\":%d,\"size\":%u,\"timestamp\":%llu,\"crc_ok\":true}",
                core, slot_ui, out_len, (unsigned long long)hdr.timestamp);
            send_resp(cfd, 200, "OK", "application/json", out, (size_t)n);
            return;
        }
        send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"unknown savestate action\"}", 36);
        return;
    }
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/rewind") == 0) {
        rewind_stats_t st;
        memset(&st, 0, sizeof(st));
        if (g_rewind_ready) rewind_ring_stats(&g_rewind, &st);
        char out[512];
        int n = snprintf(out, sizeof(out),
            "{\"enabled\":%s,\"core\":\"%s\",\"frames_buffered\":%zu,\"keyframes_buffered\":%zu,"
            "\"bytes_used\":%zu,\"bytes_capacity\":%zu,\"compression_ratio\":%.2f,\"rewind_seconds\":%.2f}",
            g_rewind_ready ? "true" : "false", g_rewind_core,
            st.frames_buffered, st.keyframes_buffered,
            st.bytes_used, st.bytes_capacity,
            st.compression_ratio, st.rewind_seconds);
        send_resp(cfd, 200, "OK", "application/json", out, (size_t)n);
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/rewind") == 0) {
        if (!g_rewind_ready) {
            send_resp(cfd, 503, "Service Unavailable", "application/json", "{\"error\":\"rewind ring unavailable\"}", 35);
            return;
        }
        char action[32] = "", steps_s[16] = "", core[64] = "";
        json_get_str(body, "action", action, sizeof(action));
        json_get_str(body, "steps", steps_s, sizeof(steps_s));
        json_get_str(body, "core", core, sizeof(core));
        if (!core[0]) webui_default_core(core, sizeof(core));
        if (!is_safe_core_id(core)) {
            send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"invalid core id\"}", 27);
            return;
        }
        if (strcmp(action, "push") == 0) {
            uint8_t state[WEBUI_STATE_SIZE];
            webui_capture_state(core, state);
            snprintf(g_rewind_core, sizeof(g_rewind_core), "%s", core);
            int rc = rewind_ring_push(&g_rewind, state, WEBUI_STATE_SIZE);
            rewind_stats_t st;
            rewind_ring_stats(&g_rewind, &st);
            char out[384];
            int n = snprintf(out, sizeof(out),
                "{\"ok\":%s,\"action\":\"push\",\"frames_buffered\":%zu,\"compression_ratio\":%.2f,\"rewind_seconds\":%.2f}",
                rc == REWIND_OK ? "true" : "false", st.frames_buffered, st.compression_ratio, st.rewind_seconds);
            send_resp(cfd, 200, "OK", "application/json", out, (size_t)n);
            return;
        }
        if (strcmp(action, "step") == 0) {
            int steps = steps_s[0] ? atoi(steps_s) : 1;
            if (steps < 1) steps = 1;
            uint8_t state[WEBUI_STATE_SIZE];
            int rc = REWIND_ERR_EMPTY;
            for (int k = 0; k < steps; k++) {
                rc = rewind_ring_pop(&g_rewind, state, WEBUI_STATE_SIZE);
                if (rc != REWIND_OK) break;
            }
            if (rc != REWIND_OK) {
                send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"rewind buffer empty\"}", 31);
                return;
            }
            rewind_stats_t st;
            rewind_ring_stats(&g_rewind, &st);
            char out[384];
            int n = snprintf(out, sizeof(out),
                "{\"ok\":true,\"action\":\"step\",\"steps\":%d,\"restored_bytes\":%u,\"frames_buffered\":%zu,\"rewind_seconds\":%.2f}",
                steps, (unsigned)WEBUI_STATE_SIZE, st.frames_buffered, st.rewind_seconds);
            send_resp(cfd, 200, "OK", "application/json", out, (size_t)n);
            return;
        }
        if (strcmp(action, "reset") == 0) {
            rewind_ring_reset(&g_rewind);
            send_resp(cfd, 200, "OK", "application/json", "{\"ok\":true,\"action\":\"reset\",\"frames_buffered\":0}", 50);
            return;
        }
        send_resp(cfd, 400, "Bad Request", "application/json", "{\"error\":\"unknown rewind action\"}", 33);
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/stop") == 0) {
        if (!g_root[0]) { if (system("killall -TERM dirtfox_kv260_loader 2>/dev/null || true") < 0) {} }
        send_resp(cfd, 200, "OK", "application/json", "{\"ok\":true,\"stopped\":true}", 26);
        return;
    }
    send_resp(cfd, 404, "Not Found", "application/json", "{\"error\":\"not found\"}", 21);
}

int main(int argc, char **argv) {
    int port = 8080;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) port = atoi(argv[++i]);
        else if (strcmp(argv[i], "--root") == 0 && i + 1 < argc) snprintf(g_root, sizeof(g_root), "%s", argv[++i]);
        else if (strcmp(argv[i], "--sysfs") == 0 && i + 1 < argc) snprintf(g_sysfs, sizeof(g_sysfs), "%s", argv[++i]);
    }
    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa_term;
    memset(&sa_term, 0, sizeof(sa_term));
    sa_term.sa_handler = on_sig;
    sa_term.sa_flags = 0; /* no SA_RESTART so accept() wakes immediately on SIGTERM/SIGINT */
    sigaction(SIGINT, &sa_term, NULL);
    sigaction(SIGTERM, &sa_term, NULL);
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sigchld;
    sa.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    sigaction(SIGCHLD, &sa, NULL);

    int sfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sfd < 0) { perror("socket"); return 1; }
    int opt = 1; setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in addr; memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET; addr.sin_port = htons((uint16_t)port); addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sfd, (struct sockaddr *)&addr, sizeof(addr)) != 0) { perror("bind"); close(sfd); return 1; }
    if (listen(sfd, 16) != 0) { perror("listen"); close(sfd); return 1; }
    hps_io_reg_ops_t hps_ops = { webui_hps_read32, webui_hps_write32, NULL };
    hps_io_host_init(&g_hps, hps_ops);
    if (rewind_ring_init(&g_rewind, WEBUI_STATE_SIZE, 4u * 1024u * 1024u, REWIND_DEFAULT_KEYFRAME_INT, 60.0) == REWIND_OK) {
        g_rewind_ready = true;
    }
    printf("kv260-webui v6 listening on port %d\n", port); fflush(stdout);
    while (g_run) {
        struct sockaddr_in ca; socklen_t cl = sizeof(ca);
        int cfd = accept(sfd, (struct sockaddr *)&ca, &cl);
        if (cfd < 0) { if (errno == EINTR) continue; break; }
        struct timeval tv = { 3, 0 };
        setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        handle_client(cfd, sfd);
        close(cfd);
    }
    if (g_rec_pid > 0) kill(g_rec_pid, SIGTERM);
    if (g_cdrom_mounted) { if (g_cdrom_is_chd) cdrom_chd_close(&g_chd); else cdrom_cue_close(&g_cdrom); }
    if (g_rewind_ready) rewind_ring_free(&g_rewind);
    hps_io_host_close(&g_hps);
    close(sfd); return 0;
}

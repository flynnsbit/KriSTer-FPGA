/* kv260_webui.c - Zero-dep C HTTP/1.1 Companion Web Control Plane for KV260 MiSTer. */
#define _GNU_SOURCE
#include "core_manifest.h"
#include "hw_telemetry.h"
#include "mister_ini.h"
#include "input_map.h"
#include "png_writer.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

static volatile sig_atomic_t g_run = 1;
static char g_root[256] = "";
static char g_sysfs[256] = "";

static void on_sig(int s) { (void)s; g_run = 0; }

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
        else if (c == '\r') { continue; }
        else if ((unsigned char)c >= 32) { dst[j++] = c; }
    }
    dst[j] = '\0';
}

static void send_all(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    while (len > 0) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n <= 0) break;
        p += n; len -= (size_t)n;
    }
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

static const char *INDEX_HTML = "<!DOCTYPE html><html lang='en'><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'><title>KV260 MiSTer Control Plane</title><style>body{margin:0;font-family:system-ui,-apple-system,sans-serif;background:#0b1220;color:#e6f1ff;padding:16px}h1{color:#00e5ff;margin:0 0 12px;font-size:1.35rem}.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(280px,1fr));gap:14px;max-width:1100px;margin:auto}.card{background:#121c30;border:1px solid #1f3354;border-radius:10px;padding:14px}.card h2{margin:0 0 10px;font-size:1rem;color:#7dd3fc;border-bottom:1px solid #1f3354;padding-bottom:6px}.stat{display:flex;justify-content:space-between;padding:4px 0;font-size:.92rem}button{background:#0284c7;color:#fff;border:0;border-radius:6px;padding:7px 12px;cursor:pointer;font-weight:600;margin:3px}button.warn{background:#dc2626}select{background:#0b1220;color:#e6f1ff;border:1px solid #334155;border-radius:5px;padding:5px}img{width:100%;border-radius:6px;border:1px solid #1f3354;background:#000}pre{background:#070c16;padding:8px;border-radius:6px;overflow:auto;max-height:180px;font-size:.8rem;color:#a7f3d0}</style></head><body><div style='max-width:1100px;margin:auto'><h1>KV260 MiSTer Platform - Companion WebUI</h1><div class='grid'><div class='card'><h2>Live Hardware Telemetry</h2><div id='telemetry'>Loading...</div></div><div class='card'><h2>Cores &amp; Launch</h2><div id='cores'>Loading...</div><div style='margin-top:8px'><button class='warn' onclick='stopCore()'>Stop Core / Menu</button></div></div><div class='card'><h2>Live Screen Capture</h2><img id='shot' src='/api/screenshot.png' alt='KV260'><div style='margin-top:6px'><button onclick='refreshShot()'>Refresh Screenshot</button></div></div><div class='card'><h2>MiSTer.ini Quick Settings</h2><div id='ini'>Loading...</div></div><div class='card'><h2>Scripts Console</h2><div id='scripts'></div><pre id='sout'>Ready.</pre></div><div class='card'><h2>Connected Inputs</h2><div id='inputs'>Loading...</div></div><div class='card'><h2>Direct Video (15kHz CRT)</h2><div id='dv'><button onclick=setDV('0','1920x240p60')>HDMI 1080p (Off)</button><button onclick=setDV('1','1920x240p60')>240p Super-Res</button><button onclick=setDV('1','1440x480i60')>480i Interlaced</button></div><pre id='dvout'>EDID guard active.</pre></div></div></div><script>async function j(u,o){var r=await fetch(u,o);return r.json();}function refreshShot(){document.getElementById('shot').src='/api/screenshot.png?t='+Date.now();}async function loadStatus(){var s=await j('/api/status');var p=s.has_power?(s.power_w.toFixed(2)+' W ('+s.voltage_v.toFixed(2)+'V / '+s.current_a.toFixed(2)+'A)'):'N/A';var t=s.has_temp?(s.die_temp_c.toFixed(1)+' C'):'N/A';document.getElementById('telemetry').innerHTML='<div class=stat><span>Active</span><b>'+s.active_core+'</b></div>'+'<div class=stat><span>Board Power</span><b>'+p+'</b></div>'+'<div class=stat><span>Die Temp</span><b>'+t+'</b></div>'+'<div class=stat><span>RAM</span><b>'+s.mem_used_mb+' / '+s.mem_total_mb+' MB</b></div>'+'<div class=stat><span>CPU Load</span><b>'+s.load1.toFixed(2)+'</b></div>'+'<div class=stat><span>Video / Boot</span><b>'+s.video_mode+' / debug='+s.boot_debug+'</b></div>';}async function loadCores(){var c=await j('/api/cores');document.getElementById('cores').innerHTML=c.cores.map(function(x){return '<div class=stat><span>'+x.name+'</span><button onclick=launch(\\''+x.id+'\\')>Launch</button></div>';}).join('');}async function launch(id){await j('/api/launch',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({id:id})});loadStatus();setTimeout(refreshShot,2000);}async function stopCore(){await j('/api/stop',{method:'POST'});loadStatus();setTimeout(refreshShot,1500);}async function setIni(k,v){await j('/api/ini',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({key:k,value:v})});loadStatus();}async function loadIni(){var d=await j('/api/ini');var opts=[['video_mode',['720p60','1080p60','1440p60','4k30']],['boot_debug',['0','1']],['scanlines',['0','25','50','75']],['shadow_mask',['off','grille','slot','triad']]];document.getElementById('ini').innerHTML=opts.map(function(o){var k=o[0],vs=o[1];return '<div class=stat><span>'+k+'</span><select onchange=setIni(\\''+k+'\\',this.value)>'+vs.map(function(v){return '<option'+(d[k]==v?' selected':'')+'>'+v+'</option>';}).join('')+'</select></div>';}).join('');}async function loadScripts(){var s=await j('/api/scripts');document.getElementById('scripts').innerHTML=s.scripts.map(function(n){return '<button onclick=runScr(\\''+n+'\\')>'+n+'</button>';}).join('');}async function runScr(n){document.getElementById('sout').textContent='Running '+n+'...';var r=await j('/api/scripts/run',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({script:n})});document.getElementById('sout').textContent=r.output||'(no output)';}async function loadInputs(){var d=await j('/api/inputs');document.getElementById('inputs').innerHTML=d.devices.length?d.devices.map(function(x){return '<div class=stat><span>'+x.name+'</span><b>P'+x.slot+' '+x.bus+'</b></div>';}).join(''):'No USB/BT controllers detected.';}async function setDV(en,m){var r=await j('/api/direct_video',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({direct_video:en,direct_video_mode:m})});document.getElementById('dvout').textContent=JSON.stringify(r);loadStatus();}loadStatus();loadCores();loadIni();loadScripts();loadInputs();setInterval(loadStatus,5000);</script></body></html>";

static void handle_client(int cfd) {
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
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/status") == 0) {
        hw_telemetry_t t;
        hw_telemetry_read(&t, g_sysfs[0] ? g_sysfs : NULL);
        char active[64];
        detect_active_core(active, sizeof(active));
        uint32_t used = (t.mem_total_mb >= t.mem_avail_mb) ? (t.mem_total_mb - t.mem_avail_mb) : 0;
        char out[1024];
        int ol = snprintf(out, sizeof(out),
            "{\"active_core\":\"%s\",\"has_temp\":%s,\"die_temp_c\":%.2f,"
            "\"has_power\":%s,\"power_w\":%.3f,\"voltage_v\":%.3f,\"current_a\":%.3f,"
            "\"load1\":%.2f,\"mem_used_mb\":%u,\"mem_total_mb\":%u,\"uptime_sec\":%llu,"
            "\"ip\":\"%s\",\"video_mode\":\"%s\",\"boot_debug\":\"%s\","
            "\"scanlines\":\"%s\",\"shadow_mask\":\"%s\",\"direct_video\":\"%s\",\"direct_video_mode\":\"%s\",\"vscale_mode\":\"%s\",\"vga_scaler\":\"%s\"}",
            active, t.has_temp ? "true" : "false", t.die_temp_c,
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
        uint8_t *png = NULL;
        if (g_root[0]) {
            uint8_t rgb[16 * 16 * 3]; memset(rgb, 0x40, sizeof(rgb));
            png = png_encode_rgb24(rgb, 16, 16, &plen);
        } else {
            png = png_capture_fb0("/dev/fb0", &plen);
        }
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
            if (pid == 0) { char *a[] = { "/usr/local/bin/kv260-core-run", (char *)found->manifest_path, NULL }; execv(a[0], a); _exit(127); }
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
        char ip[512]; rpath(ip, sizeof(ip), "/media/fat/MiSTer.ini");
        mister_ini_t ini; mister_ini_init(&ini); mister_ini_load(&ini, ip);
        if (en[0]) mister_ini_set(&ini, "MiSTer", "direct_video", en);
        if (mode[0]) mister_ini_set(&ini, "MiSTer", "direct_video_mode", mode);
        mister_ini_save(&ini, ip);
        char out[256];
        int ol = snprintf(out, sizeof(out),
            "{\"ok\":true,\"direct_video\":\"%s\",\"direct_video_mode\":\"%s\",\"edid_guard\":\"dry_run_safe\"}",
            mister_ini_get(&ini, "MiSTer", "direct_video", "0"),
            mister_ini_get(&ini, "MiSTer", "direct_video_mode", "1920x240p60"));
        send_resp(cfd, 200, "OK", "application/json", out, (size_t)ol);
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/upload") == 0) {
        const char *q = query[0] ? query : NULL;
        char dir[32] = "", name[128] = "";
        if (q) {
            const char *dp = strstr(q, "dir=");
            const char *np = strstr(q, "name=");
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
    signal(SIGINT, on_sig); signal(SIGTERM, on_sig); signal(SIGPIPE, SIG_IGN);
    int sfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sfd < 0) { perror("socket"); return 1; }
    int opt = 1; setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in addr; memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET; addr.sin_port = htons((uint16_t)port); addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sfd, (struct sockaddr *)&addr, sizeof(addr)) != 0) { perror("bind"); close(sfd); return 1; }
    if (listen(sfd, 16) != 0) { perror("listen"); close(sfd); return 1; }
    printf("kv260-webui listening on port %d\n", port); fflush(stdout);
    while (g_run) {
        struct sockaddr_in ca; socklen_t cl = sizeof(ca);
        int cfd = accept(sfd, (struct sockaddr *)&ca, &cl);
        if (cfd < 0) { if (errno == EINTR) continue; break; }
        struct timeval tv = { 3, 0 };
        setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        handle_client(cfd); close(cfd);
    }
    close(sfd); return 0;
}

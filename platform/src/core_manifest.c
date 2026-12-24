/*
 * core_manifest.c - Drop-in .kvcore manifest scanner for KV260 MiSTer platform.
 */
#define _GNU_SOURCE
#include "core_manifest.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

static void trim(char *s) {
    char *p = s;
    while (*p && isspace((unsigned char)*p)) p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
}

static int category_rank(const char *cat) {
    if (strcasecmp(cat, "Arcade") == 0) return 0;
    if (strcasecmp(cat, "Computer") == 0) return 1;
    if (strcasecmp(cat, "Console") == 0) return 2;
    if (strcasecmp(cat, "Utility") == 0) return 3;
    return 4;
}

static int manifest_cmp(const void *a, const void *b) {
    const core_manifest_t *ma = (const core_manifest_t *)a;
    const core_manifest_t *mb = (const core_manifest_t *)b;
    int ra = category_rank(ma->category);
    int rb = category_rank(mb->category);
    if (ra != rb) return ra - rb;
    return strcasecmp(ma->name, mb->name);
}

static int str_ci_cmp(const void *a, const void *b) {
    return strcasecmp(*(const char *const *)a, *(const char *const *)b);
}

static void fmt_size(unsigned long long b, char *out, size_t n) {
    if (b >= 1024ULL * 1024 * 1024) snprintf(out, n, "%.1f GB", b / (1024.0 * 1024 * 1024));
    else snprintf(out, n, "%.0f MB", b / (1024.0 * 1024));
}

void core_vhd_kind(const char *path, char *out, size_t n) {
    snprintf(out, n, "raw/fixed image");
    FILE *f = fopen(path, "rb");
    if (!f) return;
    unsigned char ft[512];
    if (fseeko(f, -512, SEEK_END) == 0 && fread(ft, 1, 512, f) == 512 &&
        memcmp(ft, "conectix", 8) == 0) {
        unsigned t = ((unsigned)ft[60] << 24) | ((unsigned)ft[61] << 16) |
                     ((unsigned)ft[62] << 8)  | (unsigned)ft[63];
        snprintf(out, n, t == 2 ? "fixed VHD" : t == 3 ? "dynamic VHD" :
                         t == 4 ? "differencing VHD" : "VHD");
    }
    fclose(f);
}

int core_manifest_parse(const char *path, const char *default_category, core_manifest_t *out) {
    if (!path || !out) return -1;
    FILE *f = fopen(path, "r");
    if (!f) return -1;

    memset(out, 0, sizeof(*out));
    out->enabled = true;
    snprintf(out->category, sizeof(out->category), "%s",
             (default_category && default_category[0]) ? default_category : "Utility");
    snprintf(out->manifest_path, sizeof(out->manifest_path), "%s", path);

    char line[512];
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
        trim(line);
        if (!line[0] || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char k[64], v[300];
        snprintf(k, sizeof(k), "%s", line);
        snprintf(v, sizeof(v), "%s", eq + 1);
        trim(k);
        trim(v);
        size_t vn = strlen(v);
        if (vn >= 2 && v[0] == '"' && v[vn - 1] == '"') {
            memmove(v, v + 1, vn - 2);
            v[vn - 2] = '\0';
        }

        if (strcasecmp(k, "id") == 0) snprintf(out->id, sizeof(out->id), "%s", v);
        else if (strcasecmp(k, "name") == 0) snprintf(out->name, sizeof(out->name), "%s", v);
        else if (strcasecmp(k, "category") == 0) snprintf(out->category, sizeof(out->category), "%s", v);
        else if (strcasecmp(k, "description") == 0) snprintf(out->description, sizeof(out->description), "%s", v);
        else if (strcasecmp(k, "bitstream") == 0) snprintf(out->bitstream, sizeof(out->bitstream), "%s", v);
        else if (strcasecmp(k, "dtbo") == 0) snprintf(out->dtbo, sizeof(out->dtbo), "%s", v);
        else if (strcasecmp(k, "overlay") == 0) snprintf(out->overlay, sizeof(out->overlay), "%s", v);
        else if (strcasecmp(k, "launcher") == 0) snprintf(out->launcher, sizeof(out->launcher), "%s", v);
        else if (strcasecmp(k, "args") == 0) snprintf(out->args, sizeof(out->args), "%s", v);
        else if (strcasecmp(k, "rom") == 0) snprintf(out->rom, sizeof(out->rom), "%s", v);
        else if (strcasecmp(k, "vhd_dir") == 0) snprintf(out->vhd_dir, sizeof(out->vhd_dir), "%s", v);
        else if (strcasecmp(k, "nvram_dir") == 0) snprintf(out->nvram_dir, sizeof(out->nvram_dir), "%s", v);
        else if (strcasecmp(k, "config_section") == 0) snprintf(out->config_section, sizeof(out->config_section), "%s", v);
        else if (strcasecmp(k, "auto_vhd_scan") == 0) {
            out->auto_vhd_scan = (strcasecmp(v, "1") == 0 || strcasecmp(v, "true") == 0 || strcasecmp(v, "yes") == 0);
        } else if (strcasecmp(k, "enabled") == 0) {
            out->enabled = !(strcasecmp(v, "0") == 0 || strcasecmp(v, "false") == 0 || strcasecmp(v, "no") == 0);
        }
    }
    fclose(f);

    /* Minimum required fields: id, name, launcher */
    if (!out->id[0] || !out->name[0] || !out->launcher[0]) return -1;
    if (!out->config_section[0]) snprintf(out->config_section, sizeof(out->config_section), "%s", out->id);
    return 0;
}

static bool has_id(const core_catalog_t *cat, const char *id) {
    for (int i = 0; i < cat->count; i++) {
        if (strcasecmp(cat->items[i].id, id) == 0) return true;
    }
    return false;
}

static void scan_dir(core_catalog_t *cat, const char *dir_path, const char *default_cat) {
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && cat->count < CORE_MAX_MANIFESTS) {
        size_t n = strlen(e->d_name);
        if (n < 8 || strcasecmp(e->d_name + n - 7, ".kvcore") != 0) continue;
        char full[512];
        snprintf(full, sizeof(full), "%s/%s", dir_path, e->d_name);
        core_manifest_t m;
        if (core_manifest_parse(full, default_cat, &m) == 0 && m.enabled && !has_id(cat, m.id)) {
            cat->items[cat->count++] = m;
        }
    }
    closedir(d);
}

int core_catalog_scan(core_catalog_t *cat, const char *root_prefix, const char *fat_rel) {
    if (!cat) return -1;
    memset(cat, 0, sizeof(*cat));
    const char *rp = root_prefix ? root_prefix : "";
    const char *fr = (fat_rel && fat_rel[0]) ? fat_rel : "/media/fat";

    static const struct { const char *sub; const char *cat; } dirs[] = {
        { "_Arcade",   "Arcade"   },
        { "_Computer", "Computer" },
        { "_Console",  "Console"  },
        { "_Utility",  "Utility"  },
        { "cores",     "Utility"  },
    };
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        char p[512];
        snprintf(p, sizeof(p), "%s%s/%s", rp, fr, dirs[i].sub);
        scan_dir(cat, p, dirs[i].cat);
    }

    qsort(cat->items, (size_t)cat->count, sizeof(core_manifest_t), manifest_cmp);

    /* Build menu entries (expanding auto_vhd_scan cores) */
    for (int i = 0; i < cat->count && cat->entry_count < CORE_MAX_ENTRIES; i++) {
        const core_manifest_t *m = &cat->items[i];
        if (m->auto_vhd_scan && m->vhd_dir[0]) {
            char vdir[512];
            snprintf(vdir, sizeof(vdir), "%s%s", rp, m->vhd_dir);
            DIR *d = opendir(vdir);
            char *vhds[64];
            int nv = 0;
            if (d) {
                struct dirent *e;
                while ((e = readdir(d)) && nv < 64) {
                    size_t l = strlen(e->d_name);
                    if (l > 4 && strcasecmp(e->d_name + l - 4, ".vhd") == 0) {
                        vhds[nv++] = strdup(e->d_name);
                    }
                }
                closedir(d);
            }
            if (nv > 0) {
                qsort(vhds, (size_t)nv, sizeof(vhds[0]), str_ci_cmp);
                for (int j = 0; j < nv && cat->entry_count < CORE_MAX_ENTRIES; j++) {
                    core_menu_entry_t *ent = &cat->entries[cat->entry_count++];
                    memset(ent, 0, sizeof(*ent));
                    char stem[96];
                    snprintf(stem, sizeof(stem), "%s", vhds[j]);
                    size_t sl = strlen(stem);
                    if (sl > 4) stem[sl - 4] = '\0';

                    char host_path[600];
                    snprintf(host_path, sizeof(host_path), "%s/%s", vdir, vhds[j]);
                    struct stat st;
                    char sz[32] = "?", kind[32] = "VHD";
                    if (stat(host_path, &st) == 0) fmt_size((unsigned long long)st.st_size, sz, sizeof(sz));
                    core_vhd_kind(host_path, kind, sizeof(kind));

                    snprintf(ent->id, sizeof(ent->id), "%s:%s", m->id, stem);
                    snprintf(ent->name, sizeof(ent->name), "%s - %s", m->name, stem);
                    snprintf(ent->category, sizeof(ent->category), "%s", m->category);
                    snprintf(ent->description, sizeof(ent->description), "%s (%s, %s)",
                             m->description[0] ? m->description : "VHD image", sz, kind);
                    snprintf(ent->disk, sizeof(ent->disk), "%s/%s", m->vhd_dir, vhds[j]);
                    ent->manifest_idx = i;
                    free(vhds[j]);
                }
                continue;
            }
        }

        core_menu_entry_t *ent = &cat->entries[cat->entry_count++];
        memset(ent, 0, sizeof(*ent));
        snprintf(ent->id, sizeof(ent->id), "%s", m->id);
        snprintf(ent->name, sizeof(ent->name), "%s", m->name);
        snprintf(ent->category, sizeof(ent->category), "%s", m->category);
        snprintf(ent->description, sizeof(ent->description), "%s", m->description);
        snprintf(ent->disk, sizeof(ent->disk), "%s", m->rom);
        ent->manifest_idx = i;
    }

    return cat->entry_count;
}

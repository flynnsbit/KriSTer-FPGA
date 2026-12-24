/*
 * mister_ini.c - MiSTer.ini and per-core .cfg parser/writer for KV260.
 */
#define _GNU_SOURCE
#include "mister_ini.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static void trim_inplace(char *s) {
    if (!s) return;
    char *p = s;
    while (*p && isspace((unsigned char)*p)) p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
}

static void strip_inline_comment(char *s) {
    /* Strip trailing ; or # comments unless inside quotes */
    bool in_quote = false;
    for (size_t i = 0; s[i]; i++) {
        if (s[i] == '"') {
            in_quote = !in_quote;
        } else if (!in_quote && (s[i] == ';' || s[i] == '#')) {
            if (i == 0 || isspace((unsigned char)s[i - 1])) {
                s[i] = '\0';
                break;
            }
        }
    }
    trim_inplace(s);
    /* Unquote if wrapped in matching double quotes */
    size_t n = strlen(s);
    if (n >= 2 && s[0] == '"' && s[n - 1] == '"') {
        memmove(s, s + 1, n - 2);
        s[n - 2] = '\0';
    }
}

void mister_ini_init(mister_ini_t *ini) {
    if (!ini) return;
    memset(ini, 0, sizeof(*ini));
}

static int parse_file(mister_ini_t *ini, const char *path, const char *forced_section, bool overlay) {
    if (!ini || !path) return -1;
    FILE *f = fopen(path, "r");
    if (!f) return -1;

    char cur_sec[MISTER_INI_SEC_LEN];
    snprintf(cur_sec, sizeof(cur_sec), "%s", forced_section ? forced_section : "MiSTer");

    char line[512];
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';

        char work[512];
        snprintf(work, sizeof(work), "%s", line);
        trim_inplace(work);

        if (work[0] == '\0' || work[0] == '#' || work[0] == ';') {
            if (!overlay && ini->count < MISTER_INI_MAX_ENTRIES) {
                mister_ini_entry_t *e = &ini->entries[ini->count++];
                memset(e, 0, sizeof(*e));
                snprintf(e->section, sizeof(e->section), "%s", cur_sec);
                snprintf(e->raw, sizeof(e->raw), "%s", line);
                e->is_kv = false;
            }
            continue;
        }

        if (!forced_section && work[0] == '[') {
            char *rb = strchr(work, ']');
            if (rb) {
                *rb = '\0';
                char sec[MISTER_INI_SEC_LEN];
                snprintf(sec, sizeof(sec), "%s", work + 1);
                trim_inplace(sec);
                if (sec[0]) snprintf(cur_sec, sizeof(cur_sec), "%s", sec);
                if (!overlay && ini->count < MISTER_INI_MAX_ENTRIES) {
                    mister_ini_entry_t *e = &ini->entries[ini->count++];
                    memset(e, 0, sizeof(*e));
                    snprintf(e->section, sizeof(e->section), "%s", cur_sec);
                    snprintf(e->raw, sizeof(e->raw), "[%s]", cur_sec);
                    e->is_kv = false;
                }
                continue;
            }
        }

        char *eq = strchr(work, '=');
        if (!eq) continue;
        *eq = '\0';
        char k[MISTER_INI_KEY_LEN], v[MISTER_INI_VAL_LEN];
        snprintf(k, sizeof(k), "%s", work);
        snprintf(v, sizeof(v), "%s", eq + 1);
        trim_inplace(k);
        strip_inline_comment(v);
        if (!k[0]) continue;

        if (overlay) {
            mister_ini_set(ini, cur_sec, k, v);
        } else if (ini->count < MISTER_INI_MAX_ENTRIES) {
            /* Update existing in same section if duplicate, else append */
            bool updated = false;
            for (int i = 0; i < ini->count; i++) {
                if (ini->entries[i].is_kv &&
                    strcasecmp(ini->entries[i].section, cur_sec) == 0 &&
                    strcasecmp(ini->entries[i].key, k) == 0) {
                    snprintf(ini->entries[i].value, sizeof(ini->entries[i].value), "%s", v);
                    updated = true;
                    break;
                }
            }
            if (!updated) {
                mister_ini_entry_t *e = &ini->entries[ini->count++];
                memset(e, 0, sizeof(*e));
                snprintf(e->section, sizeof(e->section), "%s", cur_sec);
                snprintf(e->key, sizeof(e->key), "%s", k);
                snprintf(e->value, sizeof(e->value), "%s", v);
                e->is_kv = true;
            }
        }
    }

    fclose(f);
    return 0;
}

int mister_ini_load(mister_ini_t *ini, const char *path) {
    mister_ini_init(ini);
    return parse_file(ini, path, NULL, false);
}

int mister_ini_load_cfg(mister_ini_t *ini, const char *section, const char *path) {
    if (!ini || !section || !path) return -1;
    return parse_file(ini, path, section, true);
}

const char *mister_ini_get(const mister_ini_t *ini, const char *section,
                           const char *key, const char *def) {
    if (!ini || !section || !key) return def;
    for (int i = 0; i < ini->count; i++) {
        const mister_ini_entry_t *e = &ini->entries[i];
        if (e->is_kv &&
            strcasecmp(e->section, section) == 0 &&
            strcasecmp(e->key, key) == 0) {
            return e->value;
        }
    }
    return def;
}

const char *mister_ini_get_resolved(const mister_ini_t *ini, const char *core_section,
                                    const char *key, const char *def) {
    if (core_section && core_section[0]) {
        const char *v = mister_ini_get(ini, core_section, key, NULL);
        if (v) return v;
    }
    return mister_ini_get(ini, "MiSTer", key, def);
}

int mister_ini_get_int(const mister_ini_t *ini, const char *section,
                       const char *key, int def) {
    const char *v = mister_ini_get(ini, section, key, NULL);
    if (!v || !v[0]) return def;
    char *end = NULL;
    long n = strtol(v, &end, 10);
    if (end == v) return def;
    return (int)n;
}

bool mister_ini_get_bool(const mister_ini_t *ini, const char *section,
                         const char *key, bool def) {
    const char *v = mister_ini_get(ini, section, key, NULL);
    if (!v || !v[0]) return def;
    if (strcasecmp(v, "1") == 0 || strcasecmp(v, "true") == 0 ||
        strcasecmp(v, "yes") == 0 || strcasecmp(v, "on") == 0) return true;
    if (strcasecmp(v, "0") == 0 || strcasecmp(v, "false") == 0 ||
        strcasecmp(v, "no") == 0 || strcasecmp(v, "off") == 0) return false;
    return def;
}

int mister_ini_set(mister_ini_t *ini, const char *section,
                   const char *key, const char *value) {
    if (!ini || !section || !key || !value) return -1;

    int last_in_sec = -1;
    bool has_sec_hdr = false;
    for (int i = 0; i < ini->count; i++) {
        mister_ini_entry_t *e = &ini->entries[i];
        if (strcasecmp(e->section, section) == 0) {
            last_in_sec = i;
            if (!e->is_kv && e->raw[0] == '[') has_sec_hdr = true;
            if (e->is_kv && strcasecmp(e->key, key) == 0) {
                snprintf(e->value, sizeof(e->value), "%s", value);
                return 0;
            }
        }
    }

    if (last_in_sec >= 0 && has_sec_hdr) {
        if (ini->count >= MISTER_INI_MAX_ENTRIES) return -1;
        int pos = last_in_sec + 1;
        if (pos < ini->count) {
            memmove(&ini->entries[pos + 1], &ini->entries[pos],
                    (size_t)(ini->count - pos) * sizeof(mister_ini_entry_t));
        }
        mister_ini_entry_t *e = &ini->entries[pos];
        memset(e, 0, sizeof(*e));
        snprintf(e->section, sizeof(e->section), "%s", section);
        snprintf(e->key, sizeof(e->key), "%s", key);
        snprintf(e->value, sizeof(e->value), "%s", value);
        e->is_kv = true;
        ini->count++;
        return 0;
    }

    /* Append new section header + entry */
    if (ini->count + 2 > MISTER_INI_MAX_ENTRIES) return -1;
    mister_ini_entry_t *hdr = &ini->entries[ini->count++];
    memset(hdr, 0, sizeof(*hdr));
    snprintf(hdr->section, sizeof(hdr->section), "%s", section);
    snprintf(hdr->raw, sizeof(hdr->raw), "[%s]", section);
    hdr->is_kv = false;

    mister_ini_entry_t *e = &ini->entries[ini->count++];
    memset(e, 0, sizeof(*e));
    snprintf(e->section, sizeof(e->section), "%s", section);
    snprintf(e->key, sizeof(e->key), "%s", key);
    snprintf(e->value, sizeof(e->value), "%s", value);
    e->is_kv = true;
    return 0;
}

int mister_ini_set_int(mister_ini_t *ini, const char *section,
                       const char *key, int value) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%d", value);
    return mister_ini_set(ini, section, key, buf);
}

int mister_ini_save(const mister_ini_t *ini, const char *path) {
    if (!ini || !path) return -1;
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    FILE *f = fopen(tmp, "w");
    if (!f) return -1;

    char cur_sec[MISTER_INI_SEC_LEN] = "";
    for (int i = 0; i < ini->count; i++) {
        const mister_ini_entry_t *e = &ini->entries[i];
        if (!e->is_kv) {
            fprintf(f, "%s\n", e->raw);
            if (e->raw[0] == '[') snprintf(cur_sec, sizeof(cur_sec), "%s", e->section);
        } else {
            if (strcasecmp(cur_sec, e->section) != 0) {
                fprintf(f, "[%s]\n", e->section);
                snprintf(cur_sec, sizeof(cur_sec), "%s", e->section);
            }
            fprintf(f, "%s=%s\n", e->key, e->value);
        }
    }

    if (fflush(f) != 0 || fclose(f) != 0) {
        unlink(tmp);
        return -1;
    }
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

int mister_ini_save_cfg(const mister_ini_t *ini, const char *section, const char *path) {
    if (!ini || !section || !path) return -1;
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    FILE *f = fopen(tmp, "w");
    if (!f) return -1;

    fprintf(f, "# KV260 per-core config for [%s]\n", section);
    for (int i = 0; i < ini->count; i++) {
        const mister_ini_entry_t *e = &ini->entries[i];
        if (e->is_kv && strcasecmp(e->section, section) == 0) {
            fprintf(f, "%s=%s\n", e->key, e->value);
        }
    }

    if (fflush(f) != 0 || fclose(f) != 0) {
        unlink(tmp);
        return -1;
    }
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

const char *mister_ini_get_core(const mister_ini_t *ini, const char *core_section,
                                const char *key, const char *default_val) {
    if (ini && core_section && core_section[0]) {
        const char *v = mister_ini_get(ini, core_section, key, NULL);
        if (v) return v;
    }
    return mister_ini_get(ini, "MiSTer", key, default_val);
}

void mister_ini_profile_path(char *out, size_t out_sz, const char *fat_root, int profile) {
    const char *r = (fat_root && fat_root[0]) ? fat_root : "";
    if (profile >= 1 && profile <= 3)
        snprintf(out, out_sz, "%s/media/fat/MiSTer_alt_%d.ini", r, profile);
    else
        snprintf(out, out_sz, "%s/media/fat/MiSTer.ini", r);
}

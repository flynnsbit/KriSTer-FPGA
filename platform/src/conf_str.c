/*
 * conf_str.c - Upstream MiSTer CONF_STR parser + 64-bit status word + .cfg persistence.
 */
#define _GNU_SOURCE
#include "conf_str.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int parse_bit_idx(const char *s, int *adv) {
    if (!s || !*s) return -1;
    if (isdigit((unsigned char)s[0])) {
        if (isdigit((unsigned char)s[1])) {
            *adv = 2;
            return (s[0] - '0') * 10 + (s[1] - '0');
        }
        *adv = 1;
        return s[0] - '0';
    }
    char c = (char)toupper((unsigned char)s[0]);
    if (c >= 'A' && c <= 'V') { /* MiSTer hex/base32 bit index A=10..V=31 */
        *adv = 1;
        return 10 + (c - 'A');
    }
    return -1;
}

static const char *parse_bit_range(const char *p, int *lo, int *hi) {
    *lo = 0; *hi = 0;
    if (*p == '[') {
        p++;
        char *end = NULL;
        long a = strtol(p, &end, 10);
        if (end && end > p) {
            *lo = (int)a; *hi = (int)a;
            p = end;
            if (*p == ':') {
                p++;
                long b = strtol(p, &end, 10);
                if (end && end > p) { *hi = (int)b; p = end; }
            }
        }
        if (*p == ']') p++;
        if (*lo > *hi) { int t = *lo; *lo = *hi; *hi = t; }
        return p;
    }
    int adv = 0;
    int a = parse_bit_idx(p, &adv);
    if (a >= 0) {
        *lo = a; *hi = a;
        p += adv;
        if (*p != ',' && *p != '\0') {
            int adv2 = 0;
            int b = parse_bit_idx(p, &adv2);
            if (b >= 0) { *hi = b; p += adv2; }
        }
    }
    if (*lo > *hi) { int t = *lo; *lo = *hi; *hi = t; }
    return p;
}

static void copy_trim(char *dst, size_t dsz, const char *src, size_t len) {
    while (len > 0 && isspace((unsigned char)*src)) { src++; len--; }
    while (len > 0 && isspace((unsigned char)src[len - 1])) len--;
    if (len >= dsz) len = dsz - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

int conf_str_parse(conf_str_t *cs, const char *str) {
    if (!cs || !str) return -1;
    memset(cs, 0, sizeof(*cs));

    const char *p = str;
    bool first = true;
    while (*p) {
        const char *semi = strchr(p, ';');
        size_t tlen = semi ? (size_t)(semi - p) : strlen(p);
        const char *next = semi ? (semi + 1) : (p + tlen);

        while (tlen > 0 && isspace((unsigned char)*p)) { p++; tlen--; }
        if (tlen == 0) { p = next; continue; }

        if (first) {
            first = false;
            copy_trim(cs->core_name, sizeof(cs->core_name), p, tlen);
            p = next;
            continue;
        }
        if (cs->num_items >= CONF_MAX_ITEMS) break;

        char tok[512];
        if (tlen >= sizeof(tok)) tlen = sizeof(tok) - 1;
        memcpy(tok, p, tlen);
        tok[tlen] = '\0';

        conf_item_t *it = &cs->items[cs->num_items];
        memset(it, 0, sizeof(*it));
        const char *q = tok;

        /* Optional page prefix P1..P9 */
        if ((q[0] == 'P' || q[0] == 'p') && q[1] >= '1' && q[1] <= '9') {
            int pg = q[1] - '0';
            if (q[2] == ',') {
                it->kind = CONF_ITEM_PAGE;
                it->page = 0;
                it->target_page = pg;
                copy_trim(it->label, sizeof(it->label), q + 3, strlen(q + 3));
                cs->num_items++;
                p = next;
                continue;
            }
            it->page = pg;
            q += 2;
        }

        if (strcmp(q, "-") == 0) {
            it->kind = CONF_ITEM_SEP;
            cs->num_items++;
        } else if (strcmp(q, "DIP") == 0) {
            it->kind = CONF_ITEM_DIP;
            snprintf(it->label, sizeof(it->label), "DIP Switches");
            cs->num_items++;
        } else if (q[0] == 'O' || q[0] == 'o') {
            it->kind = CONF_ITEM_OPTION;
            q = parse_bit_range(q + 1, &it->bit_lo, &it->bit_hi);
            if (*q == ',') q++;
            const char *c = strchr(q, ',');
            if (c) {
                copy_trim(it->label, sizeof(it->label), q, (size_t)(c - q));
                q = c + 1;
                while (*q && it->num_opts < CONF_MAX_OPTS) {
                    const char *nc = strchr(q, ',');
                    size_t ol = nc ? (size_t)(nc - q) : strlen(q);
                    copy_trim(it->opts[it->num_opts], CONF_OPT_LEN, q, ol);
                    it->num_opts++;
                    q = nc ? (nc + 1) : (q + ol);
                }
            } else {
                copy_trim(it->label, sizeof(it->label), q, strlen(q));
            }
            cs->num_items++;
        } else if (q[0] == 'T' || q[0] == 't') {
            it->kind = CONF_ITEM_TOGGLE;
            q = parse_bit_range(q + 1, &it->bit_lo, &it->bit_hi);
            if (*q == ',') q++;
            copy_trim(it->label, sizeof(it->label), q, strlen(q));
            cs->num_items++;
        } else if (q[0] == 'F' || q[0] == 'S') {
            it->kind = CONF_ITEM_FILE;
            const char *c1 = strchr(q, ',');
            if (c1) {
                const char *c2 = strchr(c1 + 1, ',');
                if (c2) {
                    copy_trim(it->ext, sizeof(it->ext), c1 + 1, (size_t)(c2 - (c1 + 1)));
                    copy_trim(it->label, sizeof(it->label), c2 + 1, strlen(c2 + 1));
                } else {
                    copy_trim(it->ext, sizeof(it->ext), c1 + 1, strlen(c1 + 1));
                    char ex[24]; memcpy(ex, it->ext, sizeof(ex)); snprintf(it->label, sizeof(it->label), "Load %s", ex);
                }
            }
            cs->num_items++;
        }
        p = next;
    }
    return 0;
}

uint32_t conf_str_get_opt(const conf_str_t *cs, const conf_item_t *it) {
    if (!cs || !it || it->bit_lo < 0 || it->bit_hi > 63 || it->bit_hi < it->bit_lo) return 0;
    int width = it->bit_hi - it->bit_lo + 1;
    uint64_t mask = (width >= 64) ? ~0ULL : ((1ULL << width) - 1ULL);
    return (uint32_t)((cs->status >> it->bit_lo) & mask);
}

void conf_str_set_opt(conf_str_t *cs, const conf_item_t *it, uint32_t val) {
    if (!cs || !it || it->bit_lo < 0 || it->bit_hi > 63 || it->bit_hi < it->bit_lo) return;
    int width = it->bit_hi - it->bit_lo + 1;
    uint64_t mask = (width >= 64) ? ~0ULL : ((1ULL << width) - 1ULL);
    cs->status = (cs->status & ~(mask << it->bit_lo)) | (((uint64_t)val & mask) << it->bit_lo);
}

uint32_t conf_str_cycle_opt(conf_str_t *cs, const conf_item_t *it, int dir) {
    if (!cs || !it || it->num_opts <= 0) return 0;
    uint32_t cur = conf_str_get_opt(cs, it);
    int n = it->num_opts;
    int nxt = ((int)cur + (dir >= 0 ? 1 : -1) + n) % n;
    conf_str_set_opt(cs, it, (uint32_t)nxt);
    return (uint32_t)nxt;
}

void conf_str_pulse_toggle(conf_str_t *cs, const conf_item_t *it, bool high) {
    if (!cs || !it || it->bit_lo < 0 || it->bit_lo > 63) return;
    if (high) cs->status |=  (1ULL << it->bit_lo);
    else      cs->status &= ~(1ULL << it->bit_lo);
}

int conf_str_save_cfg(const conf_str_t *cs, const char *path) {
    if (!cs || !path) return -1;
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f) return -1;
    fprintf(f, "core=%s\nstatus=0x%016llx\n", cs->core_name, (unsigned long long)cs->status);
    fclose(f);
    return rename(tmp, path);
}

int conf_str_load_cfg(conf_str_t *cs, const char *path) {
    if (!cs || !path) return -1;
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "status=", 7) == 0) {
            cs->status = strtoull(line + 7, NULL, 0);
        }
    }
    fclose(f);
    return 0;
}

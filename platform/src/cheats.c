#include "cheats.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char *trim(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = '\0';
    return s;
}

static bool parse_hex_tuple(const char *spec, cheat_entry_t *ce) {
    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%s", spec);
    char *p1 = tmp;
    char *p2 = strchr(p1, ':');
    if (!p2) p2 = strchr(p1, ',');
    if (!p2) return false;
    *p2++ = '\0';
    char *p3 = strchr(p2, ':');
    if (!p3) p3 = strchr(p2, ',');
    char *p4 = NULL;
    if (p3) {
        *p3++ = '\0';
        p4 = strchr(p3, ':');
        if (!p4) p4 = strchr(p3, ',');
        if (p4) *p4++ = '\0';
    }
    ce->addr = (uint32_t)strtoul(trim(p1), NULL, 16);
    ce->value = (uint32_t)strtoul(trim(p2), NULL, 16);
    if (p3 && *trim(p3)) {
        ce->compare = (uint32_t)strtoul(trim(p3), NULL, 16);
        ce->has_compare = true;
    } else {
        ce->compare = 0;
        ce->has_compare = false;
    }
    ce->mask = (p4 && *trim(p4)) ? (uint32_t)strtoul(trim(p4), NULL, 16) : 0xFFu;
    return true;
}

int cheats_load_file(cheat_list_t *list, const char *path) {
    if (!list || !path) return -1;
    memset(list, 0, sizeof(*list));
    snprintf(list->source_path, sizeof(list->source_path), "%s", path);

    FILE *f = fopen(path, "r");
    if (!f) return -1;

    char line[256];
    while (fgets(line, sizeof(line), f) && list->count < CHEATS_MAX) {
        char *p = trim(line);
        if (!*p || *p == '#' || *p == ';' || *p == '[') continue;
        char *eq = strchr(p, '=');
        if (!eq) continue;
        *eq++ = '\0';
        char *key = trim(p);
        char *val = trim(eq);
        if (!*key || !*val) continue;

        /* Skip metadata keys */
        if (strcasecmp(key, "cheats") == 0) continue;

        cheat_entry_t ce;
        memset(&ce, 0, sizeof(ce));
        snprintf(ce.name, sizeof(ce.name), "%s", key);
        if (parse_hex_tuple(val, &ce)) {
            list->items[list->count++] = ce;
        }
    }
    fclose(f);
    return list->count;
}

int cheats_toggle(cheat_list_t *list, int idx) {
    if (!list || idx < 0 || idx >= list->count) return -1;
    list->items[idx].enabled = !list->items[idx].enabled;
    return list->items[idx].enabled ? 1 : 0;
}

int cheats_save_state(const cheat_list_t *list, const char *state_path) {
    if (!list || !state_path) return -1;
    char tmp[300];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", state_path, (int)getpid());
    FILE *f = fopen(tmp, "w");
    if (!f) return -1;
    for (int i = 0; i < list->count; i++) {
        if (list->items[i].enabled) fprintf(f, "%s=1\n", list->items[i].name);
    }
    fflush(f);
    fsync(fileno(f));
    fclose(f);
    if (rename(tmp, state_path) != 0) { unlink(tmp); return -1; }
    return 0;
}

int cheats_load_state(cheat_list_t *list, const char *state_path) {
    if (!list || !state_path) return -1;
    FILE *f = fopen(state_path, "r");
    if (!f) return -1;
    char line[160];
    while (fgets(line, sizeof(line), f)) {
        char *p = trim(line);
        char *eq = strchr(p, '=');
        if (!eq) continue;
        *eq++ = '\0';
        char *k = trim(p);
        int on = atoi(trim(eq));
        for (int i = 0; i < list->count; i++) {
            if (strcmp(list->items[i].name, k) == 0) list->items[i].enabled = (on != 0);
        }
    }
    fclose(f);
    return 0;
}

static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

int cheats_serialize_packets(const cheat_list_t *list, uint8_t *out, size_t max_bytes) {
    if (!list || !out) return -1;
    size_t pos = 0;
    for (int i = 0; i < list->count; i++) {
        if (!list->items[i].enabled) continue;
        if (pos + 16 > max_bytes) return -1;
        uint32_t flags = 1u | (list->items[i].has_compare ? 2u : 0u) | ((list->items[i].mask & 0xFFu) << 8);
        put_le32(out + pos + 0,  list->items[i].addr);
        put_le32(out + pos + 4,  list->items[i].value);
        put_le32(out + pos + 8,  list->items[i].compare);
        put_le32(out + pos + 12, flags);
        pos += 16;
    }
    return (int)pos;
}

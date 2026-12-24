/*
 * lanlink.c - Multi-Cabinet LAN Link Auto-Discovery Protocol & Peer Table.
 */
#include "lanlink.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void json_esc(char *dst, size_t dsz, const char *src) {
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 2 < dsz; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') { dst[j++] = '\\'; dst[j++] = (char)c; }
        else if (c >= 0x20 && c < 0x7F) { dst[j++] = (char)c; }
    }
    dst[j] = '\0';
}

static bool json_get_s(const char *json, const char *key, char *out, size_t osz) {
    out[0] = '\0';
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p = strchr(p + strlen(pat), ':');
    if (!p) return false;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '"') return false;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < osz) {
        if (*p == '\\' && p[1]) p++;
        out[i++] = *p++;
    }
    out[i] = '\0';
    return true;
}

static bool json_get_i(const char *json, const char *key, int *out) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p = strchr(p + strlen(pat), ':');
    if (!p) return false;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (!(*p == '-' || isdigit((unsigned char)*p))) return false;
    *out = atoi(p);
    return true;
}

void lanlink_table_init(lanlink_table_t *t, int udp_port) {
    if (!t) return;
    memset(t, 0, sizeof(*t));
    t->udp_port = (udp_port > 0) ? udp_port : LANLINK_DEFAULT_PORT;
}

size_t lanlink_beacon_encode(const lanlink_peer_t *p, char *out, size_t out_sz) {
    if (!p || !out || out_sz == 0) return 0;
    char eh[128], ei[96], ec[128];
    json_esc(eh, sizeof(eh), p->host);
    json_esc(ei, sizeof(ei), p->ip);
    json_esc(ec, sizeof(ec), p->core);
    int n = snprintf(out, out_sz,
        "{\"proto\":\"%s\",\"host\":\"%s\",\"ip\":\"%s\",\"core\":\"%s\",\"cabs\":%d,\"link_port\":%d}",
        LANLINK_PROTO_ID, eh, ei, ec, p->cabs, p->link_port);
    return (n > 0 && (size_t)n < out_sz) ? (size_t)n : 0;
}

bool lanlink_beacon_decode(const char *json, const char *src_ip, lanlink_peer_t *out) {
    if (!json || !out) return false;
    memset(out, 0, sizeof(*out));
    if (!json_get_s(json, "proto", out->proto, sizeof(out->proto))) return false;
    if (strcmp(out->proto, LANLINK_PROTO_ID) != 0) return false;
    if (!json_get_s(json, "host", out->host, sizeof(out->host)) || !out->host[0]) return false;
    json_get_s(json, "ip", out->ip, sizeof(out->ip));
    if (!out->ip[0] && src_ip && src_ip[0]) snprintf(out->ip, sizeof(out->ip), "%s", src_ip);
    if (!out->ip[0]) return false;
    if (!json_get_s(json, "core", out->core, sizeof(out->core))) snprintf(out->core, sizeof(out->core), "unknown");
    if (!json_get_i(json, "cabs", &out->cabs) || out->cabs < 0 || out->cabs > 16) out->cabs = 1;
    if (!json_get_i(json, "link_port", &out->link_port) || out->link_port < 0 || out->link_port > 65535) out->link_port = 15101;
    return true;
}

bool lanlink_table_upsert(lanlink_table_t *t, const lanlink_peer_t *p, int64_t now_s) {
    if (!t || !p || !p->ip[0]) return false;
    for (int i = 0; i < t->count; i++) {
        if (strcmp(t->peers[i].ip, p->ip) == 0 && strcmp(t->peers[i].host, p->host) == 0) {
            bool changed = (strcmp(t->peers[i].core, p->core) != 0 ||
                            t->peers[i].cabs != p->cabs ||
                            t->peers[i].link_port != p->link_port);
            t->peers[i] = *p;
            t->peers[i].last_seen_s = now_s;
            return changed;
        }
    }
    if (t->count >= LANLINK_MAX_PEERS) return false;
    t->peers[t->count] = *p;
    t->peers[t->count].last_seen_s = now_s;
    t->count++;
    return true;
}

int lanlink_table_expire(lanlink_table_t *t, int64_t now_s, int ttl_s) {
    if (!t || ttl_s <= 0) return 0;
    int removed = 0;
    int w = 0;
    for (int i = 0; i < t->count; i++) {
        if (!t->peers[i].is_self && (now_s - t->peers[i].last_seen_s) > (int64_t)ttl_s) {
            removed++;
        } else {
            if (w != i) t->peers[w] = t->peers[i];
            w++;
        }
    }
    t->count = w;
    return removed;
}

size_t lanlink_table_to_json(const lanlink_table_t *t, int64_t now_s, char *out, size_t out_sz) {
    if (!t || !out || out_sz == 0) return 0;
    size_t pos = (size_t)snprintf(out, out_sz,
        "{\"proto\":\"%s\",\"udp_port\":%d,\"count\":%d,\"peers\":[",
        LANLINK_PROTO_ID, t->udp_port, t->count);
    for (int i = 0; i < t->count && pos + 256 < out_sz; i++) {
        const lanlink_peer_t *p = &t->peers[i];
        char eh[128], ei[96], ec[128];
        json_esc(eh, sizeof(eh), p->host);
        json_esc(ei, sizeof(ei), p->ip);
        json_esc(ec, sizeof(ec), p->core);
        int64_t age = now_s - p->last_seen_s;
        if (age < 0) age = 0;
        pos += (size_t)snprintf(out + pos, out_sz - pos,
            "%s{\"host\":\"%s\",\"ip\":\"%s\",\"core\":\"%s\","
            "\"cabs\":%d,\"link_port\":%d,\"age_s\":%lld,\"self\":%s}",
            (i > 0) ? "," : "", eh, ei, ec, p->cabs, p->link_port,
            (long long)age, p->is_self ? "true" : "false");
    }
    pos += (size_t)snprintf(out + pos, out_sz - pos, "]}");
    return pos;
}

int lanlink_table_write_file(const lanlink_table_t *t, int64_t now_s, const char *path) {
    if (!t || !path || !*path) return -1;
    char json[8192];
    size_t n = lanlink_table_to_json(t, now_s, json, sizeof(json));
    if (n == 0) return -1;
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;
    fwrite(json, 1, n, f);
    fputc('\n', f);
    fflush(f);
    fclose(f);
    if (rename(tmp, path) != 0) { unlink(tmp); return -1; }
    return 0;
}

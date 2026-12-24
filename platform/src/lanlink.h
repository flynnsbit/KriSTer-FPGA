/*
 * lanlink.h - Multi-Cabinet LAN Link Auto-Discovery Protocol & Peer Table.
 * Generalizes Dirt Fox C139 LAN ring discovery to any linked arcade/console core.
 */
#ifndef KV260_LANLINK_H
#define KV260_LANLINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LANLINK_PROTO_ID       "kv260_mister_v1"
#define LANLINK_DEFAULT_PORT   31390
#define LANLINK_DEFAULT_TTL_S  10
#define LANLINK_MAX_PEERS      32

typedef struct {
    char     proto[32];
    char     host[64];
    char     ip[48];
    char     core[64];
    int      cabs;
    int      link_port;
    int64_t  last_seen_s;
    bool     is_self;
} lanlink_peer_t;

typedef struct {
    lanlink_peer_t peers[LANLINK_MAX_PEERS];
    int            count;
    int            udp_port;
} lanlink_table_t;

void   lanlink_table_init(lanlink_table_t *t, int udp_port);
size_t lanlink_beacon_encode(const lanlink_peer_t *p, char *out, size_t out_sz);
bool   lanlink_beacon_decode(const char *json, const char *src_ip, lanlink_peer_t *out);
bool   lanlink_table_upsert(lanlink_table_t *t, const lanlink_peer_t *p, int64_t now_s);
int    lanlink_table_expire(lanlink_table_t *t, int64_t now_s, int ttl_s);
size_t lanlink_table_to_json(const lanlink_table_t *t, int64_t now_s, char *out, size_t out_sz);
int    lanlink_table_write_file(const lanlink_table_t *t, int64_t now_s, const char *path);

#endif /* KV260_LANLINK_H */

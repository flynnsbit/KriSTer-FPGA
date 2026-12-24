/* test_lanlink.c - Unit tests for KV260 Multi-Cabinet LAN Link Auto-Discovery */
#include "../src/lanlink.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(void) {
    /* 1. Beacon encode/decode round-trip */
    lanlink_peer_t p1 = {0};
    snprintf(p1.proto, sizeof(p1.proto), "%s", LANLINK_PROTO_ID);
    snprintf(p1.host, sizeof(p1.host), "z86-kv260");
    snprintf(p1.ip, sizeof(p1.ip), "10.0.0.10");
    snprintf(p1.core, sizeof(p1.core), "dirtfox_dual");
    p1.cabs = 2;
    p1.link_port = 15101;
    p1.is_self = true;

    char pkt[512];
    size_t n = lanlink_beacon_encode(&p1, pkt, sizeof(pkt));
    assert(n > 0);
    lanlink_peer_t dec;
    assert(lanlink_beacon_decode(pkt, "10.0.0.99", &dec));
    assert(strcmp(dec.host, "z86-kv260") == 0);
    assert(strcmp(dec.ip, "10.0.0.10") == 0);
    assert(strcmp(dec.core, "dirtfox_dual") == 0);
    assert(dec.cabs == 2 && dec.link_port == 15101);
    printf("PASS 1: beacon encode/decode round-trip exact\n");

    /* 2. Reject invalid protocol / missing fields */
    assert(!lanlink_beacon_decode("{\"proto\":\"wrong\",\"host\":\"a\"}", "10.0.0.2", &dec));
    assert(!lanlink_beacon_decode("not json at all", "10.0.0.2", &dec));
    /* Fallback to src_ip when ip omitted */
    assert(lanlink_beacon_decode("{\"proto\":\"kv260_mister_v1\",\"host\":\"mister-cab\",\"core\":\"dirtfox\"}", "10.0.0.20", &dec));
    assert(strcmp(dec.ip, "10.0.0.20") == 0);
    printf("PASS 2: malformed beacon rejection + src_ip fallback\n");

    /* 3. Peer table upsert, update, and 10s TTL expiry */
    lanlink_table_t tbl;
    lanlink_table_init(&tbl, LANLINK_DEFAULT_PORT);
    assert(lanlink_table_upsert(&tbl, &p1, 100));
    lanlink_peer_t p2 = dec;
    p2.is_self = false;
    p2.cabs = 1;
    assert(lanlink_table_upsert(&tbl, &p2, 100));
    assert(tbl.count == 2);

    /* At t=108, p2 is still alive (age 8 <= 10) */
    assert(lanlink_table_expire(&tbl, 108, 10) == 0);
    assert(tbl.count == 2);

    /* At t=111, p2 expires (age 11 > 10), self survives */
    assert(lanlink_table_expire(&tbl, 111, 10) == 1);
    assert(tbl.count == 1);
    assert(strcmp(tbl.peers[0].host, "z86-kv260") == 0);
    printf("PASS 3: peer upsert + 10s TTL expiry exact\n");

    /* 4. JSON serialization & atomic file write */
    char json[2048];
    size_t jn = lanlink_table_to_json(&tbl, 112, json, sizeof(json));
    assert(jn > 0);
    assert(strstr(json, "\"proto\":\"kv260_mister_v1\"") != NULL);
    assert(strstr(json, "\"udp_port\":31390") != NULL);
    assert(strstr(json, "\"host\":\"z86-kv260\"") != NULL);
    const char *tmpf = "/tmp/test_lanlink_peers.json";
    assert(lanlink_table_write_file(&tbl, 112, tmpf) == 0);
    unlink(tmpf);
    printf("PASS 4: JSON serialization & atomic file write exact\n");
    printf("ALL 4/4 test_lanlink TESTS PASSED!\n");
    return 0;
}

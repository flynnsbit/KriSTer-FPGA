/*
 * kv260_lanlink.c - Zero-dep UDP broadcast peer discovery & heartbeat daemon.
 * Broadcasts JSON beacons on UDP 31390 every 2s and maintains /run/kv260_lan_peers.json.
 */
#define _GNU_SOURCE
#include "lanlink.h"

#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t g_run = 1;
static void on_sig(int s) { (void)s; g_run = 0; }

static int64_t monotonic_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec;
}

static void detect_local_ip(char *out, size_t osz) {
    snprintf(out, osz, "127.0.0.1");
    struct ifaddrs *ifaddr = NULL;
    if (getifaddrs(&ifaddr) != 0) return;
    for (struct ifaddrs *ifa = ifaddr; ifa; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
        if (ifa->ifa_flags & IFF_LOOPBACK) continue;
        if (!(ifa->ifa_flags & IFF_UP)) continue;
        struct sockaddr_in *sin = (struct sockaddr_in *)ifa->ifa_addr;
        inet_ntop(AF_INET, &sin->sin_addr, out, (socklen_t)osz);
        break;
    }
    freeifaddrs(ifaddr);
}

static void detect_active_core(char *out, size_t osz) {
    snprintf(out, osz, "kv260-menu");
    FILE *f = popen("pidof dirtfox_kv260_loader >/dev/null 2>&1 && echo dirtfox_dual || echo kv260-menu", "r");
    if (f) {
        if (fgets(out, (int)osz, f)) {
            size_t n = strlen(out);
            while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r')) out[--n] = '\0';
        }
        pclose(f);
    }
}

int main(int argc, char **argv) {
    int port = LANLINK_DEFAULT_PORT;
    int interval_s = 2;
    int ttl_s = LANLINK_DEFAULT_TTL_S;
    int link_port = 15101;
    int cabs = 2;
    const char *out_path = "/run/kv260_lan_peers.json";
    bool once = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) port = atoi(argv[++i]);
        else if (strcmp(argv[i], "--interval") == 0 && i + 1 < argc) interval_s = atoi(argv[++i]);
        else if (strcmp(argv[i], "--ttl") == 0 && i + 1 < argc) ttl_s = atoi(argv[++i]);
        else if (strcmp(argv[i], "--link-port") == 0 && i + 1 < argc) link_port = atoi(argv[++i]);
        else if (strcmp(argv[i], "--cabs") == 0 && i + 1 < argc) cabs = atoi(argv[++i]);
        else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) out_path = argv[++i];
        else if (strcmp(argv[i], "--once") == 0) once = true;
    }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) { perror("socket"); return 1; }
    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &opt, sizeof(opt));

    struct sockaddr_in bind_addr;
    memset(&bind_addr, 0, sizeof(bind_addr));
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_port = htons((uint16_t)port);
    bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) != 0) {
        perror("bind");
        close(fd);
        return 1;
    }

    struct sockaddr_in bcast_addr;
    memset(&bcast_addr, 0, sizeof(bcast_addr));
    bcast_addr.sin_family = AF_INET;
    bcast_addr.sin_port = htons((uint16_t)port);
    bcast_addr.sin_addr.s_addr = htonl(INADDR_BROADCAST);

    lanlink_table_t tbl;
    lanlink_table_init(&tbl, port);

    lanlink_peer_t self;
    memset(&self, 0, sizeof(self));
    snprintf(self.proto, sizeof(self.proto), "%s", LANLINK_PROTO_ID);
    if (gethostname(self.host, sizeof(self.host) - 1) != 0) snprintf(self.host, sizeof(self.host), "kv260");
    self.cabs = cabs;
    self.link_port = link_port;
    self.is_self = true;

    int64_t last_tx = 0;
    printf("kv260-lanlink listening on UDP %d -> %s\n", port, out_path);
    fflush(stdout);

    while (g_run) {
        int64_t now = monotonic_s();
        if (last_tx == 0 || (now - last_tx) >= interval_s) {
            detect_local_ip(self.ip, sizeof(self.ip));
            detect_active_core(self.core, sizeof(self.core));
            self.last_seen_s = now;
            lanlink_table_upsert(&tbl, &self, now);
            lanlink_table_expire(&tbl, now, ttl_s);

            char pkt[512];
            size_t plen = lanlink_beacon_encode(&self, pkt, sizeof(pkt));
            if (plen > 0) {
                (void)sendto(fd, pkt, plen, 0, (struct sockaddr *)&bcast_addr, sizeof(bcast_addr));
            }
            lanlink_table_write_file(&tbl, now, out_path);
            last_tx = now;
            if (once) break;
        }

        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(fd, &rfds);
        struct timeval tv = { 0, 500000 };
        int rc = select(fd + 1, &rfds, NULL, NULL, &tv);
        if (rc > 0 && FD_ISSET(fd, &rfds)) {
            char rx[1024];
            struct sockaddr_in sa;
            socklen_t sl = sizeof(sa);
            ssize_t n = recvfrom(fd, rx, sizeof(rx) - 1, 0, (struct sockaddr *)&sa, &sl);
            if (n > 0) {
                rx[n] = '\0';
                char src_ip[48];
                inet_ntop(AF_INET, &sa.sin_addr, src_ip, sizeof(src_ip));
                lanlink_peer_t peer;
                if (lanlink_beacon_decode(rx, src_ip, &peer)) {
                    if (strcmp(peer.ip, self.ip) == 0 && strcmp(peer.host, self.host) == 0) {
                        peer.is_self = true;
                    }
                    int64_t tnow = monotonic_s();
                    if (lanlink_table_upsert(&tbl, &peer, tnow)) {
                        lanlink_table_write_file(&tbl, tnow, out_path);
                    }
                }
            }
        }
    }

    close(fd);
    return 0;
}

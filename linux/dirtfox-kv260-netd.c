/*
 * dirtfox-kv260-netd.c - KV260 C139 LAN UDP Relay Daemon (3P/4P with MiSTer)
 *
 * Bridges KV260 PL AXI4-Lite C139 TX/RX FIFOs (base 0x80000000) <-> LAN UDP
 * using the exact wire protocol of MiSTer's dirtfox-netd (magic "DF", ver 1,
 * FNV-1a room hash, per-cab seq, IEEE 802.3 CRC32).
 *
 * Modes:
 *   --vring (default): Internet Mesh / Virtual Ring compatible with stock MiSTer
 *     (OSD: Network Link=Internet Mesh, Cabinet ID=3; stock dirtfox-netd with self-echo).
 *     Sends heartbeats for cab_id=1 & cab_id=2 so MiSTer sees 2 active peers (hops=3),
 *     and self-echoes local frames into KV260 RX FIFO with hops = frame[3] + active_peers.
 *   --ring: True Hardware Token Ring compatible with MiSTer
 *     (OSD: Network Link=HW Ring, Cabinet ID=3; dirtfox-netd --no-self-echo).
 *     Transparently bridges KV260 Cab 1 TX FIFO -> UDP -> MiSTer -> UDP -> KV260 Cab 0 RX FIFO.
 *
 * UART Backpressure Protection:
 *   MiSTer's /dev/ttyS1 runs at 921,600 baud (~92 KB/s) and already carries MiSTer's
 *   own self-echo (~42 KB/s). Unthrottled 2-cabinet KV260 C139 traffic (~1,160 frames/s
 *   = ~82 KB/s) saturates MiSTer's 4096-byte ttyS1 TX queue and blocks stock dirtfox-netd
 *   inside write_all(). Per-origin UDP TX pacing (--tx-rate, default 120 Hz/cab, max 200 Hz
 *   on payload change) keeps KV260->MiSTer traffic at ~17-28 KB/s (2-3x Dirt Fox's 60 Hz
 *   game tick) while never saturating MiSTer's UART.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

/* PL AXI4-Lite control registers (M_AXI_HPM0_LPD, base 0x80000000) */
#define CTRL_BASE_PHYS      0x80000000UL
#define CTRL_MAP_SIZE       0x1000UL

#define REG_CTRL            (0x00 / 4)
#define REG_C139_CTRL       (0x30 / 4)
#define REG_C139_STATUS     (0x34 / 4)
#define REG_C139_TX_PEEK    (0x38 / 4)
#define REG_C139_TX_POP     (0x3C / 4)
#define REG_C139_RX_PUSH    (0x40 / 4)
#define REG_C139_COUNTERS   (0x44 / 4)

#define RX_FIFO_DEPTH       512u
#define WIRE_HDR_LEN        15u
#define WIRE_CRC_LEN        4u
#define MAX_C139_FRAME      512u
#define MAX_TARGETS         8
#define MAX_PEERS           16

static volatile sig_atomic_t g_stop = 0;
static void on_sig(int s) { (void)s; g_stop = 1; }

static uint64_t now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)(ts.tv_nsec / 1000L);
}

static uint64_t now_ms(void) {
    return now_us() / 1000ULL;
}

static uint32_t crc32_calc(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
    }
    return ~crc;
}

static uint32_t fnv1a_32(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) {
        h ^= (uint8_t)*s;
        h *= 16777619u;
    }
    return h;
}

static void put_u16(uint8_t *p, uint16_t x) {
    p[0] = (uint8_t)(x & 0xFFu);
    p[1] = (uint8_t)((x >> 8) & 0xFFu);
}
static void put_u32(uint8_t *p, uint32_t x) {
    p[0] = (uint8_t)(x & 0xFFu);
    p[1] = (uint8_t)((x >> 8) & 0xFFu);
    p[2] = (uint8_t)((x >> 16) & 0xFFu);
    p[3] = (uint8_t)((x >> 24) & 0xFFu);
}
static uint16_t get_u16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static uint32_t get_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static size_t build_udp_pkt(uint8_t *out, uint8_t flags, uint32_t room_hash,
                            uint8_t cab_id, uint32_t seq,
                            const uint8_t *payload, uint16_t plen) {
    out[0] = 'D';
    out[1] = 'F';
    out[2] = 1;
    out[3] = flags;
    put_u32(out + 4, room_hash);
    out[8] = cab_id;
    put_u32(out + 9, seq);
    put_u16(out + 13, plen);
    if (plen > 0 && payload) memcpy(out + WIRE_HDR_LEN, payload, plen);
    uint32_t crc = crc32_calc(out, WIRE_HDR_LEN + plen);
    put_u32(out + WIRE_HDR_LEN + plen, crc);
    return WIRE_HDR_LEN + plen + WIRE_CRC_LEN;
}

static bool resolve_addr(const char *hostport, struct sockaddr_in *out) {
    const char *colon = strrchr(hostport, ':');
    char host[128];
    const char *port = "15103";
    if (colon) {
        size_t hlen = (size_t)(colon - hostport);
        if (hlen == 0 || hlen >= sizeof(host)) return false;
        memcpy(host, hostport, hlen);
        host[hlen] = '\0';
        port = colon + 1;
    } else {
        if (strlen(hostport) >= sizeof(host)) return false;
        strcpy(host, hostport);
    }
    memset(out, 0, sizeof(*out));
    out->sin_family = AF_INET;
    int pnum = atoi(port);
    if (pnum <= 0 || pnum > 65535) return false;
    out->sin_port = htons((uint16_t)pnum);
    if (inet_pton(AF_INET, host, &out->sin_addr) != 1) return false;
    return true;
}

static int open_udp(uint16_t port) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    fcntl(fd, F_SETFL, O_NONBLOCK);
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = INADDR_ANY;
    sin.sin_port = htons(port);
    if (bind(fd, (struct sockaddr *)&sin, sizeof(sin)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

typedef struct {
    bool     used;
    uint8_t  src_id;
    uint32_t last_seq;
    bool     has_seq;
    uint64_t last_seen;
} peer_state_t;

typedef struct {
    uint64_t last_udp_us;
    size_t   last_len;
    uint8_t  last_frame[MAX_C139_FRAME];
} tx_pace_t;

static peer_state_t *find_or_add_peer(peer_state_t *peers, uint8_t src_id) {
    for (int i = 0; i < MAX_PEERS; i++) {
        if (peers[i].used && peers[i].src_id == src_id) return &peers[i];
    }
    for (int i = 0; i < MAX_PEERS; i++) {
        if (!peers[i].used) {
            memset(&peers[i], 0, sizeof(peers[i]));
            peers[i].used = true;
            peers[i].src_id = src_id;
            return &peers[i];
        }
    }
    return NULL;
}

static uint8_t count_active_peers(const peer_state_t *peers, uint64_t now) {
    uint8_t active = 0;
    for (int i = 0; i < MAX_PEERS; i++) {
        if (peers[i].used && (now - peers[i].last_seen) < 1500ULL) active++;
    }
    return active;
}

/*
 * Atomic whole-frame push into KV260 RX FIFO:
 * Checks free space for the ENTIRE frame before writing byte 0 so we never
 * leave a partial frame without EOF, never hang if PL isn't draining, and
 * always honor g_stop promptly.
 */
static bool push_frame_to_rx_fifo(volatile uint32_t *regs, const uint8_t *fr, size_t len) {
    if (len == 0 || len > RX_FIFO_DEPTH) return false;
    for (int spin = 0; spin < 200; spin++) {
        if (g_stop) return false;
        uint32_t st = regs[REG_C139_STATUS];
        uint32_t rx_used = (st >> 16) & 0x3FFu;
        if (rx_used <= RX_FIFO_DEPTH && (RX_FIFO_DEPTH - rx_used) >= len) {
            for (size_t i = 0; i < len; i++) {
                uint32_t word = (uint32_t)fr[i];
                if (i == 0)       word |= (1u << 8); /* SOF */
                if (i + 1 == len) word |= (1u << 9); /* EOF */
                regs[REG_C139_RX_PUSH] = word;
            }
            return true;
        }
        usleep(10);
    }
    return false;
}

static void usage(const char *prog) {
    fprintf(stderr,
        "Usage: %s [options]\n"
        "  --peers <ip:port[,...]>  Remote MiSTer peer(s) (e.g. <mister-ip>:15103)\n"
        "  --relay <ip:port>        UDP room relay server\n"
        "  --listen-port <port>     Local UDP port (default: 15101)\n"
        "  --room <name>            Room name (default: dirtfox)\n"
        "  --vring                  Internet Mesh / Virtual Ring mode (default, stock MiSTer)\n"
        "  --ring                   True HW Token Ring mode (MiSTer HW Ring + --no-self-echo)\n"
        "  --redundancy <n>         UDP packet copies per frame (default: 1)\n"
        "  --tx-rate <hz>           Max steady UDP TX rate per local cab in Hz (default: 60, 0=unpaced)\n"
        "  --stats-interval <sec>   Periodic stats print interval (default: 5, 0=off)\n",
        prog);
}

int main(int argc, char **argv) {
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);

    uint16_t listen_port = 15101;
    const char *room = "dirtfox";
    bool vring_mode = true;
    int redundancy = 1;
    int tx_rate_hz = 60;
    int stats_sec = 5;
    struct sockaddr_in targets[MAX_TARGETS];
    int n_targets = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--listen-port") == 0 && i + 1 < argc) {
            listen_port = (uint16_t)atoi(argv[++i]);
        } else if (strcmp(a, "--room") == 0 && i + 1 < argc) {
            room = argv[++i];
        } else if (strcmp(a, "--vring") == 0) {
            vring_mode = true;
        } else if (strcmp(a, "--ring") == 0) {
            vring_mode = false;
        } else if (strcmp(a, "--redundancy") == 0 && i + 1 < argc) {
            redundancy = atoi(argv[++i]);
            if (redundancy < 1) redundancy = 1;
        } else if (strcmp(a, "--tx-rate") == 0 && i + 1 < argc) {
            tx_rate_hz = atoi(argv[++i]);
            if (tx_rate_hz < 0) tx_rate_hz = 0;
        } else if (strcmp(a, "--stats-interval") == 0 && i + 1 < argc) {
            stats_sec = atoi(argv[++i]);
        } else if ((strcmp(a, "--peers") == 0 || strcmp(a, "--peer") == 0 || strcmp(a, "--relay") == 0) && i + 1 < argc) {
            char *list = strdup(argv[++i]);
            char *tok = strtok(list, ",");
            while (tok && n_targets < MAX_TARGETS) {
                if (*tok) {
                    if (!resolve_addr(tok, &targets[n_targets])) {
                        fprintf(stderr, "dirtfox-kv260-netd: bad peer address: %s\n", tok);
                        free(list);
                        return 1;
                    }
                    n_targets++;
                }
                tok = strtok(NULL, ",");
            }
            free(list);
        } else if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            usage(argv[0]);
            return 0;
        }
    }

    int memfd = open("/dev/mem", O_RDWR | O_SYNC);
    if (memfd < 0) { perror("open /dev/mem"); return 1; }
    void *map = mmap(NULL, CTRL_MAP_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, memfd, CTRL_BASE_PHYS);
    if (map == MAP_FAILED) { perror("mmap 0x80000000"); close(memfd); return 1; }
    volatile uint32_t *regs = (volatile uint32_t *)map;

    int ufd = open_udp(listen_port);
    if (ufd < 0) {
        perror("open_udp");
        munmap(map, CTRL_MAP_SIZE);
        close(memfd);
        return 1;
    }

    /* Enable external LAN bridge + clear FIFOs; ensure c139_link_en is set */
    regs[REG_CTRL] = regs[REG_CTRL] | (1u << 3);
    regs[REG_C139_CTRL] = 0x7u; /* lan_mode=1, tx_fifo_clr=1, rx_fifo_clr=1 */
    regs[REG_C139_COUNTERS] = 1u;

    uint32_t room_hash = fnv1a_32(room);
    /* Seed tx_seq from monotonic ms so restarting kv netd stays ahead of stock MiSTer last_seq */
    uint32_t seq_seed = (uint32_t)(now_ms() & 0x3FFFFFFFu) + 1u;
    uint32_t tx_seq[256];
    for (int i = 0; i < 256; i++) tx_seq[i] = seq_seed;

    peer_state_t peers[MAX_PEERS];
    memset(peers, 0, sizeof(peers));

    tx_pace_t pace[256];
    memset(pace, 0, sizeof(pace));

    const uint64_t steady_interval_us = (tx_rate_hz > 0) ? (1000000ULL / (uint64_t)tx_rate_hz) : 0ULL;
    const uint64_t change_interval_us = (tx_rate_hz > 0) ? (1000000ULL / (uint64_t)(tx_rate_hz < 90 ? 90 : tx_rate_hz)) : 0ULL;

    uint8_t tx_frame[MAX_C139_FRAME];
    size_t  tx_len = 0;
    bool    tx_in_frame = false;

    uint8_t pkt_buf[WIRE_HDR_LEN + MAX_C139_FRAME + WIRE_CRC_LEN];
    uint8_t rbuf[1024];

    uint64_t stat_tx = 0, stat_tx_paced = 0, stat_rx = 0, stat_rx_drop = 0;
    uint64_t stat_dups = 0, stat_crc = 0, stat_echo = 0;
    uint64_t last_hb = 0, last_stat = now_ms();

    fprintf(stderr, "dirtfox-kv260-netd: mode=%s udp=:%u targets=%d room=%s redundancy=%d tx_rate=%dHz\n",
            vring_mode ? "vring" : "ring", listen_port, n_targets, room, redundancy, tx_rate_hz);

    while (!g_stop) {
        struct pollfd pfd = { ufd, POLLIN, 0 };
        int pr = poll(&pfd, 1, 1);
        uint64_t t_us = now_us();
        uint64_t now  = t_us / 1000ULL;

        /* 1. Periodic heartbeat (200 ms) for both local cabinets (cab_id=1 and cab_id=2) */
        if (now - last_hb >= 200ULL) {
            last_hb = now;
            for (uint8_t cid = 1; cid <= 2; cid++) {
                size_t n = build_udp_pkt(pkt_buf, 1, room_hash, cid, 0, NULL, 0);
                for (int t = 0; t < n_targets; t++) {
                    sendto(ufd, pkt_buf, n, 0, (const struct sockaddr *)&targets[t], sizeof(targets[t]));
                }
            }
        }

        /* 2. Drain KV260 TX FIFO (non-destructive PEEK + POP) */
        for (int burst = 0; burst < 512 && !g_stop; burst++) {
            uint32_t pk = regs[REG_C139_TX_PEEK];
            if ((pk & 0x8000u) == 0) break;
            regs[REG_C139_TX_POP] = 1u;

            uint8_t b   = (uint8_t)(pk & 0xFFu);
            bool    sof = ((pk >> 8) & 1u) != 0;
            bool    eof = ((pk >> 9) & 1u) != 0;

            if (sof) {
                tx_len = 0;
                tx_in_frame = true;
            }
            if (tx_in_frame && tx_len < MAX_C139_FRAME) {
                tx_frame[tx_len++] = b;
            }
            if (eof && tx_in_frame) {
                tx_in_frame = false;
                if (tx_len >= 4) {
                    uint8_t origin = tx_frame[0];
                    bool is_local = (origin == 1 || origin == 2);

                    if (!vring_mode || is_local) {
                        uint8_t hdr_cab = is_local ? origin : 1;
                        tx_pace_t *tp = &pace[hdr_cab];
                        bool changed = (tx_len != tp->last_len) ||
                                       (memcmp(tx_frame, tp->last_frame, tx_len) != 0);
                        uint64_t dt_us = t_us - tp->last_udp_us;
                        uint64_t min_us = changed ? change_interval_us : steady_interval_us;

                        if (min_us == 0 || dt_us >= min_us) {
                            size_t n = build_udp_pkt(pkt_buf, 0, room_hash, hdr_cab,
                                                     tx_seq[hdr_cab]++, tx_frame, (uint16_t)tx_len);
                            for (int r = 0; r < redundancy; r++) {
                                for (int t = 0; t < n_targets; t++) {
                                    sendto(ufd, pkt_buf, n, 0, (const struct sockaddr *)&targets[t], sizeof(targets[t]));
                                }
                            }
                            tp->last_udp_us = t_us;
                            tp->last_len = tx_len;
                            memcpy(tp->last_frame, tx_frame, tx_len);
                            stat_tx++;
                        } else {
                            stat_tx_paced++;
                        }

                        if (vring_mode && is_local) {
                            uint8_t active = count_active_peers(peers, now);
                            uint8_t echo[MAX_C139_FRAME];
                            memcpy(echo, tx_frame, tx_len);
                            echo[3] = (uint8_t)(tx_frame[3] + active);
                            if (push_frame_to_rx_fifo(regs, echo, tx_len)) stat_echo++;
                            else stat_rx_drop++;
                        }
                    }
                }
                tx_len = 0;
            }
        }

        /* 3. Receive UDP packets from MiSTer peer(s) -> dedupe -> push to KV260 RX FIFO */
        if (pr > 0 && (pfd.revents & POLLIN)) {
            for (int rx_burst = 0; rx_burst < 64 && !g_stop; rx_burst++) {
                ssize_t n = recvfrom(ufd, rbuf, sizeof(rbuf), 0, NULL, NULL);
                if (n <= 0) break;
                if ((size_t)n < WIRE_HDR_LEN + WIRE_CRC_LEN) continue;
                if (rbuf[0] != 'D' || rbuf[1] != 'F' || rbuf[2] != 1) continue;
                uint32_t got_crc = get_u32(rbuf + n - WIRE_CRC_LEN);
                uint32_t exp_crc = crc32_calc(rbuf, (size_t)n - WIRE_CRC_LEN);
                if (got_crc != exp_crc) { stat_crc++; continue; }

                uint8_t  flags  = rbuf[3];
                uint32_t rhash  = get_u32(rbuf + 4);
                uint8_t  src_id = rbuf[8];
                uint32_t seq    = get_u32(rbuf + 9);
                uint16_t plen   = get_u16(rbuf + 13);
                if (rhash != room_hash || src_id == 1 || src_id == 2) continue;
                if (WIRE_HDR_LEN + plen + WIRE_CRC_LEN != (size_t)n) continue;

                peer_state_t *ps = find_or_add_peer(peers, src_id);
                if (!ps) continue;
                bool timed_out = ps->has_seq && (now - ps->last_seen) > 1500ULL;
                ps->last_seen = now;
                if (flags == 1) continue; /* heartbeat */

                /* Handle peer restart (seq reset back to 1) or timeout cleanly */
                if (timed_out || (ps->has_seq && seq <= 16u && ps->last_seq > 64u)) {
                    ps->has_seq = false;
                }
                if (ps->has_seq && (int32_t)(seq - ps->last_seq) <= 0) {
                    stat_dups++;
                    continue;
                }
                ps->last_seq = seq;
                ps->has_seq = true;

                if (plen >= 4 && plen <= MAX_C139_FRAME) {
                    if (push_frame_to_rx_fifo(regs, rbuf + WIRE_HDR_LEN, plen)) stat_rx++;
                    else stat_rx_drop++;
                }
            }
        }

        if (stats_sec > 0 && (now - last_stat) >= (uint64_t)stats_sec * 1000ULL) {
            last_stat = now;
            uint32_t cnt = regs[REG_C139_COUNTERS];
            uint32_t st  = regs[REG_C139_STATUS];
            fprintf(stderr,
                "dirtfox-kv260-netd[%s]: peers=%u tx=%llu paced=%llu rx=%llu rx_drop=%llu echo=%llu dups=%llu crc=%llu "
                "fifo(tx=%u,rx=%u) err(tx_ovf=%u,tx_udf=%u,rx_ovf=%u) pl_fr=%u\n",
                vring_mode ? "vring" : "ring", count_active_peers(peers, now),
                (unsigned long long)stat_tx, (unsigned long long)stat_tx_paced,
                (unsigned long long)stat_rx, (unsigned long long)stat_rx_drop,
                (unsigned long long)stat_echo, (unsigned long long)stat_dups,
                (unsigned long long)stat_crc,
                st & 0x3FFu, (st >> 16) & 0x3FFu,
                cnt & 0xFFu, (cnt >> 8) & 0xFFu, (cnt >> 16) & 0xFFu, (cnt >> 24) & 0xFFu);
        }
    }

    /* Restore closed 2-cab internal ring cleanly on exit */
    regs[REG_C139_CTRL] = 0x6u; /* lan_mode=0, tx_fifo_clr=1, rx_fifo_clr=1 */
    fprintf(stderr, "dirtfox-kv260-netd exit: restored internal 2P ring (tx=%llu paced=%llu rx=%llu rx_drop=%llu echo=%llu)\n",
            (unsigned long long)stat_tx, (unsigned long long)stat_tx_paced,
            (unsigned long long)stat_rx, (unsigned long long)stat_rx_drop,
            (unsigned long long)stat_echo);
    close(ufd);
    munmap(map, CTRL_MAP_SIZE);
    close(memfd);
    return 0;
}

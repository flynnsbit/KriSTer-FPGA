/*
 * kv260_dvd_daemon.c - ARM64 companion daemon for MiSTer_DVD v0.12.0 on KV260
 *
 * Streams 2048-byte DVD-Video ISO/VOB/MPG sectors over the KV260 HPS_IO AXI-Lite
 * tunnel (0x8000_0000), syncs Unix RTC TIMESTAMP, maps USB gamepad/keyboard events
 * to MiSTer_DVD joystick_0/ps2_key, and optionally bridges 48 kHz PCM FIFO audio.
 *
 * Build (static ARM64):
 *   aarch64-linux-gnu-gcc -static -O2 -Wall -Wextra -Werror kv260_dvd_daemon.c -o kv260-dvd-daemon
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MMIO_SIZE         0x4000u

/* HPS_IO window (0x0000..0x0FFF) */
#define REG_STATUS_LO     0x0000u
#define REG_STATUS_HI     0x0004u
#define REG_JOY0          0x0008u
#define REG_PS2_KEY       0x0018u
#define REG_IMG_MOUNT     0x0040u
#define REG_IMG_SIZE_LO   0x0044u
#define REG_IMG_SIZE_HI   0x0048u
#define REG_SD_LBA        0x0050u
#define REG_SD_STAT       0x0060u
#define REG_SD_CMD        0x0064u
#define REG_SD_PUSH       0x0068u
#define REG_TIMESTAMP_LO  0x0078u
#define REG_TIMESTAMP_HI  0x007Cu
#define REG_STATUS_2      0x0094u
#define REG_STATUS_3      0x0098u
#define REG_DVD_HPS_ID    0x009Cu

/* Platform sys window (0x2000..0x2FFF) */
#define REG_ASCAL_CTRL    0x2010u
#define REG_ASCAL_MEAS    0x2014u
#define REG_EMU_DIAG      0x2018u
#define REG_CORE_FTIME    0x2020u
#define REG_CORE_FRAMES   0x2024u
#define REG_PCM_DATA      0x2028u
#define REG_PCM_STAT      0x202Cu
#define REG_AUD_PEAK      0x2030u

static volatile sig_atomic_t g_stop = 0;

static void on_sig(int sig) {
    (void)sig;
    g_stop = 1;
}

static inline uint32_t rd32(volatile uint32_t *base, uint32_t off) {
    return base[off >> 2];
}

static inline void wr32(volatile uint32_t *base, uint32_t off, uint32_t val) {
    base[off >> 2] = val;
}

static void push_sector(volatile uint32_t *mmio, const uint8_t buf[2048]) {
    wr32(mmio, REG_SD_CMD, 0x02u); /* reset write pointer */
    for (int i = 0; i < 512; i++) {
        uint32_t w = (uint32_t)buf[i * 4 + 0]
                   | ((uint32_t)buf[i * 4 + 1] << 8)
                   | ((uint32_t)buf[i * 4 + 2] << 16)
                   | ((uint32_t)buf[i * 4 + 3] << 24);
        wr32(mmio, REG_SD_PUSH, w);
    }
    wr32(mmio, REG_SD_CMD, 0x01u); /* start 2048B stream + sd_ack */
}

static int open_input_dev(void) {
    char path[64];
    for (int i = 0; i < 16; i++) {
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd >= 0) {
            unsigned long evbit = 0;
            if (ioctl(fd, EVIOCGBIT(0, sizeof(evbit)), &evbit) >= 0 &&
                (evbit & (1UL << EV_KEY))) {
                return fd;
            }
            close(fd);
        }
    }
    return -1;
}

static void update_joy_from_key(uint32_t *joy, uint16_t code, int pressed) {
    uint32_t mask = 0;
    switch (code) {
        case KEY_RIGHT: case BTN_DPAD_RIGHT: mask = (1u << 0); break;
        case KEY_LEFT:  case BTN_DPAD_LEFT:  mask = (1u << 1); break;
        case KEY_DOWN:  case BTN_DPAD_DOWN:  mask = (1u << 2); break;
        case KEY_UP:    case BTN_DPAD_UP:    mask = (1u << 3); break;
        case KEY_ENTER: case BTN_SOUTH:      mask = (1u << 4); break; /* Select / OK */
        case KEY_SPACE: case BTN_EAST:       mask = (1u << 5); break; /* Play / Pause */
        case KEY_ESC:   case BTN_WEST:       mask = (1u << 6); break; /* Stop */
        case KEY_M:     case BTN_NORTH:      mask = (1u << 7); break; /* Menu */
        case KEY_T:     case BTN_START:      mask = (1u << 8); break; /* Title Menu */
        case KEY_PAGEDOWN: case BTN_TR:      mask = (1u << 9); break; /* Next Chapter */
        case KEY_PAGEUP:   case BTN_TL:      mask = (1u << 10); break;/* Prev Chapter */
        default: return;
    }
    if (pressed) *joy |= mask;
    else         *joy &= ~mask;
}

static void usage(const char *argv0) {
    fprintf(stderr,
        "Usage: %s [--base 0x80000000] [--iso /path/to/disc.iso] [--oneshot] [--no-audio]\n",
        argv0);
}

int main(int argc, char **argv) {
    uint64_t phys_base = 0x80000000ULL;
    const char *iso_path = NULL;
    int oneshot = 0;
    int enable_audio = 1;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--base") == 0 && i + 1 < argc) {
            phys_base = strtoull(argv[++i], NULL, 0);
        } else if (strcmp(argv[i], "--iso") == 0 && i + 1 < argc) {
            iso_path = argv[++i];
        } else if (strcmp(argv[i], "--oneshot") == 0) {
            oneshot = 1;
        } else if (strcmp(argv[i], "--no-audio") == 0) {
            enable_audio = 0;
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage(argv[0]);
            return 0;
        }
    }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);

    int mem_fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (mem_fd < 0) {
        perror("open(/dev/mem)");
        return 1;
    }
    void *map = mmap(NULL, MMIO_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, mem_fd, (off_t)phys_base);
    if (map == MAP_FAILED) {
        perror("mmap");
        close(mem_fd);
        return 1;
    }
    volatile uint32_t *mmio = (volatile uint32_t *)map;

    uint32_t hps_id = rd32(mmio, REG_DVD_HPS_ID);
    uint32_t diag   = rd32(mmio, REG_EMU_DIAG);
    uint32_t meas   = rd32(mmio, REG_ASCAL_MEAS);
    uint32_t ftime  = rd32(mmio, REG_CORE_FTIME);
    uint32_t frames = rd32(mmio, REG_CORE_FRAMES);

    double fps = (ftime > 0) ? (49152542.0 / (double)ftime) : 0.0;
    printf("kv260-dvd-daemon: HPS_ID=0x%08X EMU_DIAG=0x%08X MEAS=%ux%u FRAMES=%u FPS=%.2f\n",
           hps_id, diag, meas & 0xFFFu, (meas >> 12) & 0xFFFu, frames, fps);
    fflush(stdout);

    /* Sync Unix timestamp for DVD-VM entropy seed */
    uint64_t now = (uint64_t)time(NULL);
    wr32(mmio, REG_TIMESTAMP_LO, (uint32_t)(now & 0xFFFFFFFFu));
    wr32(mmio, REG_TIMESTAMP_HI, (uint32_t)((now >> 32) & 1u));

    if (oneshot) {
        munmap(map, MMIO_SIZE);
        close(mem_fd);
        return (hps_id == 0x44564432u && (diag >> 16) == 0xD7D0u) ? 0 : 2;
    }

    int iso_fd = -1;
    uint64_t iso_size = 0;
    if (iso_path) {
        iso_fd = open(iso_path, O_RDONLY);
        if (iso_fd < 0) {
            fprintf(stderr, "kv260-dvd-daemon: cannot open ISO %s: %s\n", iso_path, strerror(errno));
        } else {
            struct stat st;
            if (fstat(iso_fd, &st) == 0) {
                iso_size = (uint64_t)st.st_size;
            }
            if (iso_size == 0) {
                off_t end = lseek(iso_fd, 0, SEEK_END);
                if (end > 0) iso_size = (uint64_t)end;
            }
            wr32(mmio, REG_IMG_SIZE_LO, (uint32_t)(iso_size & 0xFFFFFFFFu));
            wr32(mmio, REG_IMG_SIZE_HI, (uint32_t)(iso_size >> 32));
            wr32(mmio, REG_IMG_MOUNT,   0x03u); /* mount slot 0, readonly */
            printf("kv260-dvd-daemon: mounted %s (%llu bytes)\n",
                   iso_path, (unsigned long long)iso_size);
            fflush(stdout);
        }
    }

    int in_fd = open_input_dev();
    FILE *aplay = NULL;
    if (enable_audio) {
        aplay = popen("aplay -q -t raw -f S16_LE -r 48000 -c 2 -D hw:0,0 2>/dev/null", "w");
    }

    uint32_t joy0 = 0;
    uint8_t sec_buf[2048];
    uint32_t pcm_batch[256];
    uint64_t sectors_served = 0;

    while (!g_stop) {
        int did_work = 0;

        /* 1. Serve 2048-byte DVD ISO sector reads on demand */
        if (iso_fd >= 0) {
            uint32_t sd_stat = rd32(mmio, REG_SD_STAT);
            if ((sd_stat & 0x03u) == 0x01u) { /* sd_rd=1 && !ss_busy */
                uint32_t lba = rd32(mmio, REG_SD_LBA);
                memset(sec_buf, 0, sizeof(sec_buf));
                ssize_t n = pread(iso_fd, sec_buf, sizeof(sec_buf), (off_t)((uint64_t)lba * 2048ULL));
                (void)n;
                push_sector(mmio, sec_buf);
                sectors_served++;
                did_work = 1;
            }
        }

        /* 2. Poll USB gamepad / keyboard input */
        if (in_fd >= 0) {
            struct input_event ev;
            uint32_t prev_joy = joy0;
            while (read(in_fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
                if (ev.type == EV_KEY && (ev.value == 0 || ev.value == 1)) {
                    update_joy_from_key(&joy0, ev.code, ev.value);
                }
            }
            if (joy0 != prev_joy) {
                wr32(mmio, REG_JOY0, joy0);
                did_work = 1;
            }
        }

        /* 3. Drain 48 kHz PCM FIFO to ALSA DPDMA */
        if (aplay) {
            uint32_t pstat = rd32(mmio, REG_PCM_STAT);
            uint32_t cnt = pstat & 0xFFFu;
            if (cnt >= 128u) {
                uint32_t n = (cnt > 256u) ? 256u : cnt;
                for (uint32_t i = 0; i < n; i++) {
                    pcm_batch[i] = rd32(mmio, REG_PCM_DATA);
                }
                if (fwrite(pcm_batch, sizeof(uint32_t), n, aplay) != n) {
                    pclose(aplay);
                    aplay = NULL;
                }
                did_work = 1;
            }
        }

        if (!did_work) {
            usleep(500);
        }
    }

    printf("kv260-dvd-daemon: exiting (sectors_served=%llu)\n", (unsigned long long)sectors_served);
    if (aplay) pclose(aplay);
    if (in_fd >= 0) close(in_fd);
    if (iso_fd >= 0) close(iso_fd);
    munmap(map, MMIO_SIZE);
    close(mem_fd);
    return 0;
}

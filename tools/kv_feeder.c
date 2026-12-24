/* kv_feeder: read 1920x1080 rgb24 frames (KV260 dual-cab HDMI capture) from stdin,
 * crop each cabinet panel (left x=272, right x=976, y=108, 672x864 = 3x 224x288),
 * 3x3-average downsample to 224x288 and publish as 0x00BBGGRR into
 * /dev/shm/dfkv_fb0 and /dev/shm/dfkv_fb1 (layout: u32 seq, u32 pad, pixels[288][224]). */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#define W 1920
#define H 1080
#define FW 224
#define FH 288
typedef struct { volatile uint32_t seq; uint32_t pad; uint32_t px[FH][FW]; } shm_t;
int main(void) {
    shm_t *s[2];
    for (int c = 0; c < 2; c++) {
        char p[64]; snprintf(p, sizeof p, "/dev/shm/dfkv_fb%d", c);
        int fd = open(p, O_RDWR | O_CREAT, 0666);
        if (fd < 0 || ftruncate(fd, sizeof(shm_t)) < 0) { perror("shm"); return 1; }
        s[c] = mmap(NULL, sizeof(shm_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
    }
    static uint8_t buf[W * H * 3];
    const int x0[2] = {272, 976}, y0 = 108;
    unsigned long n = 0;
    for (;;) {
        size_t got = 0;
        while (got < sizeof buf) {
            ssize_t r = fread(buf + got, 1, sizeof buf - got, stdin);
            if (r <= 0) { fprintf(stderr, "feeder: eof after %lu frames\n", n); return 0; }
            got += r;
        }
        for (int c = 0; c < 2; c++) {
            s[c]->seq |= 1u; /* odd = writing */
            __sync_synchronize();
            for (int y = 0; y < FH; y++) for (int x = 0; x < FW; x++) {
                unsigned R = 0, G = 0, B = 0;
                for (int dy = 0; dy < 3; dy++) for (int dx = 0; dx < 3; dx++) {
                    const uint8_t *p = buf + (((y0 + y * 3 + dy) * W) + x0[c] + x * 3 + dx) * 3;
                    R += p[0]; G += p[1]; B += p[2];
                }
                s[c]->px[y][x] = ((B / 9) << 16) | ((G / 9) << 8) | (R / 9);
            }
            __sync_synchronize();
            s[c]->seq = (s[c]->seq + 1u) & ~1u;
        }
        n++;
    }
}

#include <stdio.h>
#include <stdint.h>
#include <math.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
int main(void) {
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("open"); return 1; }
    volatile uint32_t *m = mmap(NULL, 0x1000, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0xA0040000);
    if (m == MAP_FAILED) { perror("mmap"); return 1; }
    m[0x08/4] = 0x00000001u; /* run = 1 */
    usleep(5000);
    m[0x9C/4] = 0x3u; /* enable + flush */
    usleep(5000);
    m[0x9C/4] = 0x1u; /* enable */
    int total = 48000 * 30;
    for (int i = 0; i < total; i++) {
        while ((m[0x98/4] & 0x1fffu) > 3800u) usleep(500);
        int16_t s = (int16_t)(16000.0 * sin(2.0 * M_PI * 445.0 * (double)i / 48000.0));
        uint16_t u = (uint16_t)s;
        m[0x94/4] = ((uint32_t)u << 16) | (uint32_t)u;
    }
    m[0x9C/4] = 0x0u;
    m[0x08/4] = 0x0u;
    return 0;
}

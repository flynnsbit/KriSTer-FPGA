#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sound/asound.h>
static void set_mask(struct snd_pcm_hw_params *p, int var, unsigned int val) {
    struct snd_mask *m = &p->masks[var - SNDRV_PCM_HW_PARAM_FIRST_MASK];
    memset(m, 0, sizeof(*m));
    m->bits[val / 32] = 1u << (val % 32);
}
static void set_int(struct snd_pcm_hw_params *p, int var, unsigned int min, unsigned int max) {
    struct snd_interval *i = &p->intervals[var - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
    i->min = min; i->max = max; i->openmin = 0; i->openmax = 0; i->integer = 1; i->empty = 0;
}
int main(void) {
    int fd = open("/dev/snd/pcmC0D0p", O_RDWR);
    if (fd < 0) { perror("open pcmC0D0p"); return 1; }
    struct snd_pcm_hw_params hp;
    memset(&hp, 0, sizeof(hp));
    hp.rmask = ~0U;
    for (int v = SNDRV_PCM_HW_PARAM_FIRST_MASK; v <= SNDRV_PCM_HW_PARAM_LAST_MASK; v++) {
        struct snd_mask *m = &hp.masks[v - SNDRV_PCM_HW_PARAM_FIRST_MASK];
        memset(m, 0xff, sizeof(*m));
    }
    for (int v = SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; v <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL; v++) {
        struct snd_interval *i = &hp.intervals[v - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
        i->min = 0; i->max = ~0U; i->openmin = 0; i->openmax = 0; i->integer = 0; i->empty = 0;
    }
    set_mask(&hp, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
    set_mask(&hp, SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE);
    set_int(&hp, SNDRV_PCM_HW_PARAM_CHANNELS, 2, 2);
    set_int(&hp, SNDRV_PCM_HW_PARAM_RATE, 48000, 48000);
    set_int(&hp, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, 1024, 1024);
    set_int(&hp, SNDRV_PCM_HW_PARAM_PERIODS, 4, 4);
    if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &hp) < 0) { perror("HW_PARAMS"); return 1; }
    struct snd_pcm_sw_params sp;
    memset(&sp, 0, sizeof(sp));
    sp.tstamp_mode = SNDRV_PCM_TSTAMP_NONE;
    sp.period_step = 1;
    sp.avail_min = 1024;
    sp.start_threshold = 1024;
    sp.stop_threshold = 4096;
    sp.boundary = 1073741824;
    if (ioctl(fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sp) < 0) { perror("SW_PARAMS"); return 1; }
    if (ioctl(fd, SNDRV_PCM_IOCTL_PREPARE) < 0) { perror("PREPARE"); return 1; }
    int16_t buf[2048];
    int idx = 0;
    for (int blk = 0; blk < 200; blk++) {
        for (int i = 0; i < 1024; i++, idx++) {
            int16_t s = (int16_t)(16000.0 * sin(2.0 * M_PI * 445.0 * (double)idx / 48000.0));
            buf[2*i] = s; buf[2*i+1] = s;
        }
        struct snd_xferi x = { .result = 0, .buf = buf, .frames = 1024 };
        if (ioctl(fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) < 0) { perror("WRITEI"); break; }
    }
    ioctl(fd, SNDRV_PCM_IOCTL_DRAIN);
    close(fd);
    printf("PS_SINE_DONE\n");
    return 0;
}

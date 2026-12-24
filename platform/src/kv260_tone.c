/*
 * kv260_tone.c - Zero-dependency 48 kHz S16_LE stereo ALSA kernel-ioctl tone
 * generator for KV260 DisplayPort/HDMI audio_test.sh.
 *
 * Uses /dev/snd/pcmC0D0p directly (no libasound required on Buildroot).
 * Usage: kv260-tone [left|right|both] [seconds]
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <sound/asound.h>

static void set_mask(struct snd_pcm_hw_params *p, int var, unsigned int bit) {
    struct snd_mask *m = &p->masks[var - SNDRV_PCM_HW_PARAM_FIRST_MASK];
    memset(m, 0, sizeof(*m));
    m->bits[bit / 32] = 1u << (bit % 32);
}

static void set_interval(struct snd_pcm_hw_params *p, int var, unsigned int val) {
    struct snd_interval *i = &p->intervals[var - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
    i->min = val;
    i->max = val;
    i->openmin = 0;
    i->openmax = 0;
    i->integer = 1;
    i->empty = 0;
}

static void init_hw_params(struct snd_pcm_hw_params *p) {
    memset(p, 0, sizeof(*p));
    for (int v = SNDRV_PCM_HW_PARAM_FIRST_MASK; v <= SNDRV_PCM_HW_PARAM_LAST_MASK; v++) {
        memset(&p->masks[v - SNDRV_PCM_HW_PARAM_FIRST_MASK], 0xff, sizeof(struct snd_mask));
    }
    for (int v = SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; v <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL; v++) {
        struct snd_interval *i = &p->intervals[v - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
        i->min = 0;
        i->max = ~0u;
    }
    p->rmask = ~0u;
    p->cmask = 0;
    p->info = ~0u;
}

int main(int argc, char **argv) {
    const char *mode = (argc > 1) ? argv[1] : "both";
    int secs = (argc > 2) ? atoi(argv[2]) : 2;
    if (secs < 1) secs = 1;
    if (secs > 10) secs = 10;

    int play_l = (strcmp(mode, "left") == 0 || strcmp(mode, "both") == 0);
    int play_r = (strcmp(mode, "right") == 0 || strcmp(mode, "both") == 0);

    int fd = open("/dev/snd/pcmC0D0p", O_RDWR);
    if (fd < 0) {
        fprintf(stderr, "kv260-tone: cannot open /dev/snd/pcmC0D0p: %s\n", strerror(errno));
        return 1;
    }

    struct snd_pcm_hw_params hw;
    init_hw_params(&hw);
    set_mask(&hw, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
    set_mask(&hw, SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE);
    set_mask(&hw, SNDRV_PCM_HW_PARAM_SUBFORMAT, SNDRV_PCM_SUBFORMAT_STD);
    set_interval(&hw, SNDRV_PCM_HW_PARAM_CHANNELS, 2);
    set_interval(&hw, SNDRV_PCM_HW_PARAM_RATE, 48000);
    set_interval(&hw, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, 1024);
    set_interval(&hw, SNDRV_PCM_HW_PARAM_PERIODS, 4);

    if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &hw) < 0) {
        fprintf(stderr, "kv260-tone: HW_PARAMS failed: %s\n", strerror(errno));
        close(fd);
        return 1;
    }

    struct snd_pcm_sw_params sw;
    memset(&sw, 0, sizeof(sw));
    sw.tstamp_mode = SNDRV_PCM_TSTAMP_NONE;
    sw.period_step = 1;
    sw.avail_min = 1024;
    sw.start_threshold = 1024;
    sw.stop_threshold = 4096;
    sw.boundary = 1024UL * 1024UL * 64UL;
    ioctl(fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sw);
    ioctl(fd, SNDRV_PCM_IOCTL_PREPARE);

    int16_t buf[1024 * 2];
    int total_frames = secs * 48000;
    int pos = 0;
    const double two_pi = 6.283185307179586;

    while (pos < total_frames) {
        int chunk = total_frames - pos;
        if (chunk > 1024) chunk = 1024;
        for (int i = 0; i < chunk; i++) {
            double t = (double)(pos + i) / 48000.0;
            buf[i * 2 + 0] = play_l ? (int16_t)(10000.0 * sin(two_pi * 1000.0 * t)) : 0;
            buf[i * 2 + 1] = play_r ? (int16_t)(10000.0 * sin(two_pi * 500.0 * t))  : 0;
        }
        struct snd_xferi x;
        memset(&x, 0, sizeof(x));
        x.buf = buf;
        x.frames = (snd_pcm_uframes_t)chunk;
        if (ioctl(fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) < 0) {
            if (errno == EPIPE) {
                ioctl(fd, SNDRV_PCM_IOCTL_PREPARE);
                continue;
            }
            break;
        }
        pos += chunk;
    }

    ioctl(fd, SNDRV_PCM_IOCTL_DRAIN);
    close(fd);
    return 0;
}

/*
 * png_writer.c - Zero-dependency pure-C PNG encoder (zlib stored blocks + Adler32 + IEEE CRC32).
 */
#define _GNU_SOURCE
#include "png_writer.h"

#include <fcntl.h>
#include <linux/fb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)(v);
}

static uint32_t crc32_buf(const uint8_t *d, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= d[i];
        for (int b = 0; b < 8; b++) c = (c >> 1) ^ (0xEDB88320u & -(c & 1u));
    }
    return c ^ 0xFFFFFFFFu;
}

static uint32_t adler32_buf(const uint8_t *d, size_t n) {
    uint32_t s1 = 1, s2 = 0;
    for (size_t i = 0; i < n; i++) {
        s1 = (s1 + d[i]) % 65521u;
        s2 = (s2 + s1) % 65521u;
    }
    return (s2 << 16) | s1;
}

static size_t append_chunk(uint8_t *dst, const char type[4], const uint8_t *data, uint32_t len) {
    put_be32(dst, len);
    memcpy(dst + 4, type, 4);
    if (len && data) memcpy(dst + 8, data, len);
    uint32_t crc = crc32_buf(dst + 4, 4u + len);
    put_be32(dst + 8 + len, crc);
    return 12u + len;
}

uint8_t *png_encode_rgb24(const uint8_t *rgb, int w, int h, size_t *out_len) {
    if (!rgb || w <= 0 || h <= 0 || !out_len) return NULL;
    size_t row_bytes = (size_t)w * 3u + 1u;
    size_t raw_len = row_bytes * (size_t)h;
    uint8_t *raw = (uint8_t *)malloc(raw_len);
    if (!raw) return NULL;
    for (int y = 0; y < h; y++) {
        raw[(size_t)y * row_bytes] = 0;
        memcpy(raw + (size_t)y * row_bytes + 1u, rgb + (size_t)y * (size_t)w * 3u, (size_t)w * 3u);
    }

    size_t nblocks = (raw_len + 65534u) / 65535u;
    if (nblocks == 0) nblocks = 1;
    size_t zlen = 2u + nblocks * 5u + raw_len + 4u;
    uint8_t *zbuf = (uint8_t *)malloc(zlen);
    if (!zbuf) { free(raw); return NULL; }

    size_t zp = 0;
    zbuf[zp++] = 0x78; zbuf[zp++] = 0x01;
    size_t rem = raw_len, off = 0;
    while (rem > 0 || off == 0) {
        uint16_t blen = (rem > 65535u) ? 65535u : (uint16_t)rem;
        uint8_t bfinal = (rem <= 65535u) ? 1u : 0u;
        zbuf[zp++] = bfinal;
        zbuf[zp++] = (uint8_t)(blen & 0xFFu);
        zbuf[zp++] = (uint8_t)(blen >> 8);
        uint16_t nlen = (uint16_t)(~blen);
        zbuf[zp++] = (uint8_t)(nlen & 0xFFu);
        zbuf[zp++] = (uint8_t)(nlen >> 8);
        if (blen) memcpy(zbuf + zp, raw + off, blen);
        zp += blen; off += blen; rem -= blen;
        if (rem == 0) break;
    }
    put_be32(zbuf + zp, adler32_buf(raw, raw_len));
    zp += 4u;
    free(raw);

    size_t png_cap = 8u + (12u + 13u) + (12u + zp) + 12u;
    uint8_t *png = (uint8_t *)malloc(png_cap);
    if (!png) { free(zbuf); return NULL; }

    static const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    memcpy(png, sig, 8);
    size_t pos = 8;

    uint8_t ihdr[13];
    put_be32(ihdr, (uint32_t)w);
    put_be32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    pos += append_chunk(png + pos, "IHDR", ihdr, 13);
    pos += append_chunk(png + pos, "IDAT", zbuf, (uint32_t)zp);
    pos += append_chunk(png + pos, "IEND", NULL, 0);
    free(zbuf);

    *out_len = pos;
    return png;
}

int png_write_rgb24_file(const char *path, const uint8_t *rgb, int w, int h) {
    if (!path || !rgb) return -1;
    size_t len = 0;
    uint8_t *png = png_encode_rgb24(rgb, w, h, &len);
    if (!png) return -1;
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) { free(png); return -1; }
    int ok = (fwrite(png, 1, len, f) == len) ? 0 : -1;
    fclose(f);
    free(png);
    if (ok != 0) { unlink(tmp); return -1; }
    return rename(tmp, path);
}

uint8_t *png_capture_fb0(const char *fb_path, size_t *out_len) {
    const char *dev = (fb_path && fb_path[0]) ? fb_path : "/dev/fb0";
    int fd = open(dev, O_RDONLY);
    if (fd < 0) return NULL;
    struct fb_var_screeninfo vinfo;
    struct fb_fix_screeninfo finfo;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &vinfo) != 0 || ioctl(fd, FBIOGET_FSCREENINFO, &finfo) != 0) {
        close(fd);
        return NULL;
    }
    int w = (int)vinfo.xres, h = (int)vinfo.yres;
    if (w <= 0 || h <= 0 || w > 3840 || h > 2160) { close(fd); return NULL; }
    size_t fb_sz = (size_t)finfo.line_length * (size_t)h;
    uint8_t *map = (uint8_t *)mmap(NULL, fb_sz, PROT_READ, MAP_SHARED, fd, 0);
    if (map == MAP_FAILED) { close(fd); return NULL; }

    int step = (w >= 1920) ? 2 : 1;
    int ow = w / step, oh = h / step;
    uint8_t *rgb = (uint8_t *)malloc((size_t)ow * (size_t)oh * 3u);
    if (!rgb) { munmap(map, fb_sz); close(fd); return NULL; }

    for (int y = 0; y < oh; y++) {
        const uint8_t *row = map + (size_t)(y * step) * finfo.line_length;
        for (int x = 0; x < ow; x++) {
            uint8_t r = 0, g = 0, b = 0;
            int sx = x * step;
            if (vinfo.bits_per_pixel == 16) {
                uint16_t px = ((const uint16_t *)row)[sx];
                r = (uint8_t)(((px >> 11) & 0x1Fu) * 255u / 31u);
                g = (uint8_t)(((px >> 5)  & 0x3Fu) * 255u / 63u);
                b = (uint8_t)((px & 0x1Fu) * 255u / 31u);
            } else if (vinfo.bits_per_pixel == 32) {
                uint32_t px = ((const uint32_t *)row)[sx];
                r = (uint8_t)((px >> 16) & 0xFFu);
                g = (uint8_t)((px >> 8)  & 0xFFu);
                b = (uint8_t)(px & 0xFFu);
            }
            size_t di = ((size_t)y * (size_t)ow + (size_t)x) * 3u;
            rgb[di] = r; rgb[di + 1] = g; rgb[di + 2] = b;
        }
    }
    munmap(map, fb_sz);
    close(fd);
    uint8_t *png = png_encode_rgb24(rgb, ow, oh, out_len);
    free(rgb);
    return png;
}

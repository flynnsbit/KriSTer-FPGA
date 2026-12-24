/*
 * png_writer.h - Zero-dependency pure-C PNG encoder (RGB24 / RGB565 / ARGB32).
 */
#ifndef KV260_PNG_WRITER_H
#define KV260_PNG_WRITER_H

#include <stdint.h>
#include <stddef.h>

uint8_t *png_encode_rgb24(const uint8_t *rgb, int w, int h, size_t *out_len);
int      png_write_rgb24_file(const char *path, const uint8_t *rgb, int w, int h);
uint8_t *png_capture_fb0(const char *fb_path, size_t *out_len);

#endif /* KV260_PNG_WRITER_H */

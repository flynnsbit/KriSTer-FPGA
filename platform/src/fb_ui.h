/*
 * fb_ui.h - Lightweight 1080p Linux framebuffer UI renderer for KV260 MiSTer Menu.
 *
 * Supports real /dev/fb0 (16bpp RGB565, 24bpp, 32bpp XRGB8888) and headless
 * KV260_MENU_FB raw buffer files for shift-left host testing.
 */
#ifndef KV260_FB_UI_H
#define KV260_FB_UI_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    uint32_t bg;
    uint32_t panel;
    uint32_t panel_alt;
    uint32_t border;
    uint32_t accent;
    uint32_t accent_bg;
    uint32_t text;
    uint32_t text_dim;
    uint32_t ok;
    uint32_t warn;
    uint32_t term_bg;
    uint32_t term_fg;
} fb_theme_t;

typedef struct {
    int fd;
    uint8_t *mem;
    uint32_t w;
    uint32_t h;
    uint32_t bpp;
    uint32_t stride;
    size_t size;
    bool fake;
    const char *frames_path;
    fb_theme_t theme;
} fb_ctx_t;

int  fb_ui_open(fb_ctx_t *fb);
void fb_ui_reopen(fb_ctx_t *fb);
void fb_ui_close(fb_ctx_t *fb);
void fb_ui_set_theme(fb_ctx_t *fb, const char *name);
uint32_t fb_ui_pack(const fb_ctx_t *fb, uint8_t r, uint8_t g, uint8_t b);

void fb_ui_clear(fb_ctx_t *fb, uint32_t c);
void fb_ui_fill_rect(fb_ctx_t *fb, int x, int y, int w, int h, uint32_t c);
void fb_ui_draw_border(fb_ctx_t *fb, int x, int y, int w, int h, int thick, uint32_t c);
void fb_ui_draw_text(fb_ctx_t *fb, int x, int y, const char *s, int scale, uint32_t c);
void fb_ui_draw_text_max(fb_ctx_t *fb, int x, int y, const char *s, int scale, uint32_t c, int max_px);
int  fb_ui_text_width(const char *s, int scale);
void fb_ui_dump_frame(const fb_ctx_t *fb);

#endif /* KV260_FB_UI_H */

/*
 * core_osd.c - Reusable C driver for KV260 PL AXI-Lite 40x16 OSD Overlay.
 */
#define _GNU_SOURCE
#include "core_osd.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void core_osd_init(core_osd_t *osd, volatile uint32_t *regs) {
    if (!osd) return;
    memset(osd, 0, sizeof(*osd));
    osd->regs = regs;
    osd->open = false;
    osd->hi_row = 0;
    osd->hi_en = false;
    osd->alpha_mode = 0;
    core_osd_clear(osd);
}

void core_osd_clear(core_osd_t *osd) {
    if (!osd) return;
    for (int i = 0; i < OSD_ROWS * OSD_COLS; i++) {
        osd->cells[i] = (uint16_t)' ';
    }
}

void core_osd_puts(core_osd_t *osd, int row, int col, const char *s, uint8_t attr) {
    if (!osd || !s || row < 0 || row >= OSD_ROWS) return;
    int idx = row * OSD_COLS + col;
    for (int c = col; *s && c < OSD_COLS; c++, s++, idx++) {
        if (c < 0) continue;
        unsigned char ch = (unsigned char)*s;
        if (ch < 32 || ch > 126) ch = ' ';
        osd->cells[idx] = (uint16_t)(((uint16_t)attr << 8) | ch);
    }
}

void core_osd_printf(core_osd_t *osd, int row, int col, uint8_t attr, const char *fmt, ...) {
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    core_osd_puts(osd, row, col, buf, attr);
}

void core_osd_set_highlight(core_osd_t *osd, int row, bool en) {
    if (!osd) return;
    if (row < 0) row = 0;
    if (row >= OSD_ROWS) row = OSD_ROWS - 1;
    osd->hi_row = row;
    osd->hi_en = en;
}

static uint32_t build_ctrl(const core_osd_t *osd) {
    return (osd->open ? 1u : 0u) |
           (((uint32_t)(osd->hi_row & 0xF)) << 1) |
           (osd->hi_en ? (1u << 5) : 0u) |
           (((uint32_t)(osd->alpha_mode & 0x3)) << 6);
}

void core_osd_flush(core_osd_t *osd) {
    if (!osd || !osd->regs) return;
    osd->regs[OSD_REG_ADDR] = 0;
    for (int i = 0; i < OSD_ROWS * OSD_COLS; i++) {
        osd->regs[OSD_REG_DATA] = (uint32_t)osd->cells[i];
    }
    osd->regs[OSD_REG_CTRL] = build_ctrl(osd);
}

void core_osd_set_visible(core_osd_t *osd, bool visible) {
    if (!osd) return;
    osd->open = visible;
    if (osd->regs) osd->regs[OSD_REG_CTRL] = build_ctrl(osd);
}

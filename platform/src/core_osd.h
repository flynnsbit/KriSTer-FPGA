/*
 * core_osd.h - Reusable C driver for KV260 PL AXI-Lite 40x16 OSD Overlay.
 *
 * AXI-Lite registers (word offsets from PL ctrl base 0x80000000):
 *   0x60 OSD_CTRL: [0]=en, [4:1]=hi_row, [5]=hi_en, [7:6]=alpha_mode
 *   0x64 OSD_ADDR: [9:0]=cell_addr (0..639, auto-increments on OSD_DATA write)
 *   0x68 OSD_DATA: [7:0]=ASCII char, [15:8]=attr
 */
#ifndef KV260_CORE_OSD_H
#define KV260_CORE_OSD_H

#include <stdbool.h>
#include <stdint.h>

#define OSD_COLS 40
#define OSD_ROWS 16

#define OSD_REG_CTRL (0x60 / 4)
#define OSD_REG_ADDR (0x64 / 4)
#define OSD_REG_DATA (0x68 / 4)

#define OSD_ATTR_WHITE 0u
#define OSD_ATTR_CYAN  1u
#define OSD_ATTR_DIM   2u
#define OSD_ATTR_GREEN 3u
#define OSD_ATTR_AMBER 4u

typedef struct {
    volatile uint32_t *regs;
    bool open;
    int  hi_row;
    bool hi_en;
    uint8_t alpha_mode;
    uint16_t cells[OSD_ROWS * OSD_COLS];
} core_osd_t;

void core_osd_init(core_osd_t *osd, volatile uint32_t *regs);
void core_osd_clear(core_osd_t *osd);
void core_osd_puts(core_osd_t *osd, int row, int col, const char *s, uint8_t attr);
void core_osd_printf(core_osd_t *osd, int row, int col, uint8_t attr, const char *fmt, ...);
void core_osd_set_highlight(core_osd_t *osd, int row, bool en);
void core_osd_flush(core_osd_t *osd);
void core_osd_set_visible(core_osd_t *osd, bool visible);

#endif /* KV260_CORE_OSD_H */

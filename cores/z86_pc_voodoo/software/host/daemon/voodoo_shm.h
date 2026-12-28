/* voodoo_shm.h - 3dfx Voodoo1 shared-DDR4 command FIFO ABI (KV260 PS <-> PL)
 * See voodoo_shm_spec.md. Little-endian, all offsets in bytes from the slice base.
 * SPDX-License-Identifier: MIT
 */
#ifndef VOODOO_SHM_H
#define VOODOO_SHM_H
#include <stdint.h>

/* Physical placement inside the 512 MB reserved PL window 0x40000000-0x5fffffff.
 * Documented KriSTer users: 0x40000000-0x41ffffff DDRAM (HP0), 0x42000000-0x43ffffff
 * SDRAM bridge (HP1), 0x50000000 + 32 MB SDRAM on some cores (PSX etc.).
 * The top 16 MB is unused by any documented core. */
#define VSHM_PL_WINDOW_BASE   0x40000000u
#define VSHM_PL_WINDOW_END    0x5FFFFFFFu
#define VSHM_PHYS_BASE        0x5F000000u
#define VSHM_SIZE             0x01000000u   /* 16 MB */

#define VSHM_MAGIC            0x31584456u   /* "VDX1" little-endian */
#define VSHM_VERSION          1u

/* Slice layout */
#define VSHM_HDR_OFF          0x00000000u   /* 64 KB control/status header (one page+) */
#define VSHM_HDR_SIZE         0x00010000u
#define VSHM_RING_OFF         0x00010000u   /* 9 MB - 64 KB command ring */
#define VSHM_RING_SIZE        0x009F0000u
#define VSHM_TMU0_OFF         0x00A00000u   /* 4 MB TMU0 texture download mirror */
#define VSHM_TMU0_SIZE        0x00400000u
#define VSHM_LFB_OFF          0x00E00000u   /* 2 MB LFB shadow */
#define VSHM_LFB_SIZE         0x00200000u
#define VSHM_RING_ENTRIES     (VSHM_RING_SIZE / 8u)  /* 1,310,720 */

/* SST-1 BAR0 (16 MB) decode, byte offsets */
#define SST_REG_BASE          0x000000u
#define SST_LFB_BASE          0x400000u
#define SST_TEX_BASE          0x800000u
#define SST_TEX1_BASE         0xC00000u

/* SST-1 registers (byte offsets within the register area; reg = (off >> 2) & 0xff).
 * Chip select: byte offset bits [13:10] = FBI, TMU0, TMU1, TMU2 (0 = all). */
#define SST_status            0x000
#define SST_vertexAx          0x008
#define SST_vertexAy          0x00c
#define SST_vertexBx          0x010
#define SST_vertexBy          0x014
#define SST_vertexCx          0x018
#define SST_vertexCy          0x01c
#define SST_startR            0x020
#define SST_startG            0x024
#define SST_startB            0x028
#define SST_startZ            0x02c
#define SST_startA            0x030
#define SST_startS            0x034
#define SST_startT            0x038
#define SST_startW            0x03c
#define SST_dRdX              0x040
#define SST_dWdX              0x05c
#define SST_dRdY              0x060
#define SST_dWdY              0x07c
#define SST_triangleCMD       0x080
#define SST_fvertexAx         0x088
#define SST_fvertexAy         0x08c
#define SST_dZdX              0x04c
#define SST_dZdY              0x06c
#define SST_dAdX              0x050
#define SST_dAdY              0x070
#define SST_dSdX              0x054
#define SST_dTdX              0x058
#define SST_dSdY              0x074
#define SST_dTdY              0x078
#define SST_fstartR           0x0a0
#define SST_fdRdX             0x0c0
#define SST_fdWdY             0x0fc
#define SST_ftriangleCMD      0x100
#define SST_fbzColorPath      0x104
#define SST_fogMode           0x108
#define SST_alphaMode         0x10c
#define SST_fbzMode           0x110
#define SST_lfbMode           0x114
#define SST_clipLeftRight     0x118
#define SST_clipLowYHighY     0x11c
#define SST_nopCMD            0x120
#define SST_fastfillCMD       0x124
#define SST_swapbufferCMD     0x128
#define SST_fogColor          0x12c
#define SST_zaColor           0x130
#define SST_chromaKey         0x134
#define SST_stipple           0x140
#define SST_color0            0x144
#define SST_color1            0x148
#define SST_fogTable          0x160
#define SST_fbiInit4          0x200
#define SST_videoDimensions   0x20c
#define SST_fbiInit0          0x210
#define SST_fbiInit1          0x214
#define SST_fbiInit2          0x218
#define SST_fbiInit3          0x21c
#define SST_textureMode       0x300
#define SST_tLOD              0x304
#define SST_tDetail           0x308
#define SST_texBaseAddr       0x30c
#define SST_texBaseAddr_1     0x310
#define SST_texBaseAddr_2     0x314
#define SST_texBaseAddr_3_8   0x318

/* Control/status header. Producer-owned and consumer-owned indices sit on
 * separate 64-byte cache lines. Indices are free-running u32 entry counters;
 * slot = index % ring_entries. */
typedef struct {
    /* line 0: static configuration (written once by the owner/daemon at init) */
    uint32_t magic;          /* 0x00 VSHM_MAGIC */
    uint32_t version;        /* 0x04 VSHM_VERSION */
    uint32_t hdr_size;       /* 0x08 */
    uint32_t slice_size;     /* 0x0c */
    uint32_t ring_off;       /* 0x10 */
    uint32_t ring_entries;   /* 0x14 */
    uint32_t tmu0_off;       /* 0x18 */
    uint32_t tmu0_size;      /* 0x1c */
    uint32_t lfb_off;        /* 0x20 */
    uint32_t lfb_size;       /* 0x24 */
    uint32_t fb_width;       /* 0x28 Voodoo resolution, default 640 */
    uint32_t fb_height;      /* 0x2c default 480 */
    uint32_t flags;          /* 0x30 bit0 producer_is_pl, bit1 tmu_direct_writes */
    uint32_t _r0[3];
    /* line 1: producer (PL) owned */
    uint32_t head;           /* 0x40 next free slot; publish AFTER writing entries */
    uint32_t prod_dropped;   /* 0x44 writes dropped because ring was full */
    uint32_t prod_heartbeat; /* 0x48 */
    uint32_t _r1[13];
    /* line 2: consumer (PS daemon) owned */
    uint32_t tail;           /* 0x80 next entry to consume */
    uint32_t cons_cmds;      /* 0x84 entries consumed */
    uint32_t cons_heartbeat; /* 0x88 */
    uint32_t gl_errors;      /* 0x8c */
    uint32_t _r2[12];
    /* line 3: frame / display state (daemon writes, PL/loader reads) */
    uint32_t frame_count;    /* 0xc0 swapbufferCMD count */
    uint32_t swap_pending;   /* 0xc4 */
    uint32_t voodoo_active;  /* 0xc8 1 = guest enabled Voodoo output (fbiInit0 passthru off) */
    uint32_t sst_status;     /* 0xcc SST-1 status mirror */
    uint32_t triangles;      /* 0xd0 */
    uint32_t tex_generation; /* 0xd4 bumped on TMU mirror direct writes */
    uint32_t _r3[10];
    /* line 4: init register mirrors */
    uint32_t fbiInit[5];     /* 0x100 fbiInit0..fbiInit4 */
    uint32_t _r4[11];
} vshm_hdr_t;

typedef struct { uint32_t offset; uint32_t value; } vshm_entry_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(vshm_hdr_t) == 0x140, "hdr size");
_Static_assert(__builtin_offsetof(vshm_hdr_t, head) == 0x40, "head line");
_Static_assert(__builtin_offsetof(vshm_hdr_t, tail) == 0x80, "tail line");
_Static_assert(__builtin_offsetof(vshm_hdr_t, frame_count) == 0xc0, "frame line");
_Static_assert(__builtin_offsetof(vshm_hdr_t, fbiInit) == 0x100, "init line");
#endif

static inline void vshm_init_header(vshm_hdr_t *h) {
    h->magic = VSHM_MAGIC; h->version = VSHM_VERSION;
    h->hdr_size = VSHM_HDR_SIZE; h->slice_size = VSHM_SIZE;
    h->ring_off = VSHM_RING_OFF; h->ring_entries = VSHM_RING_ENTRIES;
    h->tmu0_off = VSHM_TMU0_OFF; h->tmu0_size = VSHM_TMU0_SIZE;
    h->lfb_off = VSHM_LFB_OFF; h->lfb_size = VSHM_LFB_SIZE;
    h->fb_width = 640; h->fb_height = 480;
}
#endif

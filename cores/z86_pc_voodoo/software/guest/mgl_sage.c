/* mgl_sage.c - Clean freestanding MiniGL-over-Voodoo-FIFO guest driver (GL_SAGE.DXE)
 *
 * Compiles to 32-bit i386 freestanding ELF object (converted to DJGPP DXE3 by elf2dxe3.py)
 * with ZERO libc/libm dependencies — imports only the 5 Glide3x lifecycle functions from
 * glide3x.dxe: grGlideInit, grSstSelect, grSstWinOpen, grSstWinClose, grGlideShutdown.
 *
 * When compiled with -DMGL_HOST_TEST, prefixes exported GL/SAGE entry points with guest_
 * and routes packet writes to mgl_host_emit_u32() for offline verification.
 */
#include <stdint.h>
#include <stddef.h>
#include "mgl_proto.h"

/* OpenGL 1.1 typedefs */
typedef unsigned int   GLenum;
typedef unsigned char  GLboolean;
typedef unsigned int   GLbitfield;
typedef signed char    GLbyte;
typedef short          GLshort;
typedef int            GLint;
typedef int            GLsizei;
typedef unsigned char  GLubyte;
typedef unsigned short GLushort;
typedef unsigned int   GLuint;
typedef float          GLfloat;
typedef float          GLclampf;
typedef double         GLdouble;
typedef double         GLclampd;
typedef void           GLvoid;

#ifdef MGL_HOST_TEST
#define MGL_API(name) guest_##name
extern void mgl_host_emit_u32(uint32_t val);
#else
#define MGL_API(name) name
/* The ONLY 5 external imports, resolved from dependency "glide3x.dxe" */
extern void     grGlideInit(void);
extern void     grSstSelect(int which_sst);
extern uint32_t grSstWinOpen(uint32_t hwnd, uint32_t res, uint32_t refresh,
                             uint32_t color_fmt, uint32_t origin,
                             int n_col_bufs, int n_aux_bufs);
extern int      grSstWinClose(uint32_t ctx);
extern void     grGlideShutdown(void);
#endif

/* ---------------- Freestanding helpers (zero libc/libm) ---------------- */
static void mgl_memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n >= 4u) {
        uint32_t w;
        const uint8_t *ps = s;
        w = (uint32_t)ps[0] | ((uint32_t)ps[1] << 8)
          | ((uint32_t)ps[2] << 16) | ((uint32_t)ps[3] << 24);
        d[0] = (uint8_t)w;
        d[1] = (uint8_t)(w >> 8);
        d[2] = (uint8_t)(w >> 16);
        d[3] = (uint8_t)(w >> 24);
        d += 4; s += 4; n -= 4u;
    }
    while (n--) *d++ = *s++;
}

static void mgl_memset(void *dst, int c, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    uint8_t b = (uint8_t)c;
    while (n--) *d++ = b;
}

static int mgl_strcmp(const char *a, const char *b) {
    while (*a && (*a == *b)) { a++; b++; }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

static inline uint32_t f2u(float f) {
    union { float f; uint32_t u; } u;
    u.f = f;
    return u.u;
}

static float mgl_sqrtf(float x) {
    if (x <= 0.0f) return 0.0f;
    union { float f; uint32_t u; } u;
    u.f = x;
    /* Bit-level initial estimate, then 4 Newton-Raphson iterations in double */
    u.u = 0x1fbd1df5u + (u.u >> 1);
    double g = (double)u.f;
    double xd = (double)x;
    g = 0.5 * (g + xd / g);
    g = 0.5 * (g + xd / g);
    g = 0.5 * (g + xd / g);
    g = 0.5 * (g + xd / g);
    return (float)g;
}

static void mgl_sincos_deg(float deg, float *out_s, float *out_c) {
    /* Reduce angle in degrees into [-180, 180] then quadrant-fold into [-45, 45] */
    double d = (double)deg;
    /* Modulo 360 without fmod/libm */
    double q = (double)(int32_t)(d * (1.0 / 360.0));
    d -= q * 360.0;
    while (d > 180.0) d -= 360.0;
    while (d < -180.0) d += 360.0;

    /* Quadrant reduction to [-45, 45] degrees */
    int quad = 0;
    if (d > 135.0) { d -= 180.0; quad = 2; }
    else if (d < -135.0) { d += 180.0; quad = 2; }
    else if (d > 45.0) { d -= 90.0; quad = 1; }
    else if (d < -45.0) { d += 90.0; quad = 3; }

    /* Now |d| <= 45 deg => |x| <= pi/4 = 0.7853981633974483 */
    double x = d * 0.017453292519943295769;
    double x2 = x * x;
    /* Degree-9 Taylor for sin(x) and degree-10 Taylor for cos(x): error < 1e-10 */
    double sx = x * (1.0 - x2 * (1.0 / 6.0) * (1.0 - x2 * (1.0 / 20.0) *
                (1.0 - x2 * (1.0 / 42.0) * (1.0 - x2 * (1.0 / 72.0)))));
    double cx = 1.0 - x2 * 0.5 * (1.0 - x2 * (1.0 / 12.0) *
                (1.0 - x2 * (1.0 / 30.0) * (1.0 - x2 * (1.0 / 56.0) *
                (1.0 - x2 * (1.0 / 90.0)))));

    double rs, rc;
    switch (quad) {
    case 0:  rs =  sx; rc =  cx; break;
    case 1:  rs =  cx; rc = -sx; break;
    case 2:  rs = -sx; rc = -cx; break;
    default: rs = -cx; rc =  sx; break;
    }
    *out_s = (float)rs;
    *out_c = (float)rc;
}

static inline uint8_t clamp_u8_f(float v) {
    if (v <= 0.0f) return 0u;
    if (v >= 1.0f) return 255u;
    return (uint8_t)(v * 255.0f + 0.5f);
}

static inline int32_t round_param_f(float v) {
    return (v >= 0.0f) ? (int32_t)(v + 0.5f) : (int32_t)(v - 0.5f);
}

/* ---------------- Low-level PCI + DPMI + BAR0[0x1f0] transport ---------------- */
static uint16_t bar0_sel = 0;
#ifndef MGL_HOST_TEST
static uint32_t bar0_phys = 0;
#endif
static uint32_t glide_ctx = 0;
static int      glide_inited = 0;
static int      win_open = 0;
static uint32_t static_ctx_obj = 0x53414745u; /* "SAGE" */

#ifndef MGL_HOST_TEST
static inline void io_outl(uint16_t port, uint32_t val) {
    __asm__ volatile("outl %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint32_t io_inl(uint16_t port) {
    uint32_t val;
    __asm__ volatile("inl %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static uint32_t pci_find_voodoo_bar0(void) {
    for (uint32_t dev = 0; dev < 32u; dev++) {
        uint32_t base = 0x80000000u | (dev << 11);
        io_outl(0x0CF8u, base | 0x00u);
        uint32_t id = io_inl(0x0CFCu);
        if ((id & 0xFFFFu) == 0x121Au) {
            io_outl(0x0CF8u, base | 0x10u);
            uint32_t bar0 = io_inl(0x0CFCu) & ~0xFu;
            if (bar0 != 0u) return bar0;
        }
    }
    return 0u;
}

static uint16_t dpmi_map_bar0(uint32_t phys, uint32_t size) {
    uint16_t bx = (uint16_t)(phys >> 16);
    uint16_t cx = (uint16_t)(phys & 0xFFFFu);
    uint16_t si = (uint16_t)(size >> 16);
    uint16_t di = (uint16_t)(size & 0xFFFFu);
    uint8_t cf = 0;

    /* DPMI 0x0800: Physical Address Mapping (BX:CX = phys, SI:DI = size -> BX:CX = linear) */
    __asm__ volatile(
        "movw $0x0800, %%ax\n\t"
        "int $0x31\n\t"
        "setc %0"
        : "=qm"(cf), "+b"(bx), "+c"(cx)
        : "S"(si), "D"(di)
        : "eax", "cc"
    );
    if (cf) return 0;
    uint32_t linear = ((uint32_t)bx << 16) | (uint32_t)cx;

    /* DPMI 0x0000: Allocate 1 LDT descriptor (CX = 1 -> AX = selector) */
    uint16_t sel = 0;
    __asm__ volatile(
        "movw $0x0000, %%ax\n\t"
        "movw $1, %%cx\n\t"
        "int $0x31\n\t"
        "setc %0"
        : "=qm"(cf), "=a"(sel)
        :
        : "ecx", "cc"
    );
    if (cf || sel == 0) return 0;

    /* DPMI 0x0007: Set Segment Base Address (BX = sel, CX:DX = linear) */
    uint16_t lin_hi = (uint16_t)(linear >> 16);
    uint16_t lin_lo = (uint16_t)(linear & 0xFFFFu);
    __asm__ volatile(
        "movw $0x0007, %%ax\n\t"
        "int $0x31\n\t"
        "setc %0"
        : "=qm"(cf)
        : "b"(sel), "c"(lin_hi), "d"(lin_lo)
        : "eax", "cc"
    );
    if (cf) return 0;

    /* DPMI 0x0008: Set Segment Limit (BX = sel, CX:DX = limit = size - 1) */
    uint32_t lim = size - 1u;
    uint16_t lim_hi = (uint16_t)(lim >> 16);
    uint16_t lim_lo = (uint16_t)(lim & 0xFFFFu);
    __asm__ volatile(
        "movw $0x0008, %%ax\n\t"
        "int $0x31\n\t"
        "setc %0"
        : "=qm"(cf)
        : "b"(sel), "c"(lim_hi), "d"(lim_lo)
        : "eax", "cc"
    );
    if (cf) return 0;

    return sel;
}

static inline uint16_t mgl_fs_enter(void) {
    uint16_t saved;
    __asm__ volatile(
        "movw %%fs, %0\n\t"
        "movw %1, %%fs"
        : "=&r"(saved)
        : "r"(bar0_sel)
        : "memory"
    );
    return saved;
}

static inline void mgl_fs_leave(uint16_t saved) {
    __asm__ volatile(
        "movw %0, %%fs"
        :
        : "r"(saved)
        : "memory"
    );
}

static inline void mgl_port_wr(uint32_t val) {
    __asm__ volatile(
        "movl %0, %%fs:0x1f0"
        :
        : "r"(val)
        : "memory"
    );
}
#else
static inline uint16_t mgl_fs_enter(void) { return 0; }
static inline void mgl_fs_leave(uint16_t saved) { (void)saved; }
static inline void mgl_port_wr(uint32_t val) { mgl_host_emit_u32(val); }
#endif

static inline int mgl_can_emit(void) {
#ifdef MGL_HOST_TEST
    return 1;
#else
    return bar0_sel != 0;
#endif
}

static void emit_pkt(uint32_t op, const uint32_t *payload, uint32_t n) {
    if (!mgl_can_emit()) return;
    uint16_t fs = mgl_fs_enter();
    mgl_port_wr(MGL_HDR(op));
    mgl_port_wr(n);
    for (uint32_t i = 0; i < n; i++) {
        mgl_port_wr(payload[i]);
    }
    mgl_fs_leave(fs);
}

static void emit_pkt1(uint32_t op, uint32_t a0) {
    uint32_t p[1] = { a0 };
    emit_pkt(op, p, 1u);
}

static void emit_pkt2(uint32_t op, uint32_t a0, uint32_t a1) {
    uint32_t p[2] = { a0, a1 };
    emit_pkt(op, p, 2u);
}

static void emit_pkt3(uint32_t op, uint32_t a0, uint32_t a1, uint32_t a2) {
    uint32_t p[3] = { a0, a1, a2 };
    emit_pkt(op, p, 3u);
}

static void emit_pkt4(uint32_t op, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    uint32_t p[4] = { a0, a1, a2, a3 };
    emit_pkt(op, p, 4u);
}

/* ---------------- Guest OpenGL 1.1 State ---------------- */
#define MV_STACK_DEPTH   32
#define PROJ_STACK_DEPTH 8
#define TEX_STACK_DEPTH  4
#define VBUF_CAP         256

typedef struct {
    float    x, y, z;
    float    u0, v0;
    float    u1, v1;
    uint32_t rgba;
} MglVert;

static float    mv_stack[MV_STACK_DEPTH][16];
static float    proj_stack[PROJ_STACK_DEPTH][16];
static float    tex_stack[TEX_STACK_DEPTH][16];
static int      mv_top = 0, proj_top = 0, tex_top = 0;
static uint32_t cur_mat_slot = MGL_MAT_MODELVIEW;
static uint8_t  mat_dirty[3] = { 1, 1, 1 };

static MglVert  vbuf[VBUF_CAP];
static uint32_t vcount = 0;
static int      in_begin = 0;
static GLenum   begin_mode = GL_TRIANGLES;
static uint8_t  draw_uses_mt = 0;
static MglVert  line_loop_first;
static uint8_t  line_loop_has_first = 0;

static float    cur_u0 = 0.0f, cur_v0 = 0.0f;
static float    cur_u1 = 0.0f, cur_v1 = 0.0f;
static uint32_t cur_rgba = 0xFFFFFFFFu;

static GLint    vp_rect[4] = { 0, 0, 640, 480 };
static float    depth_range[2] = { 0.0f, 1.0f };
static uint8_t  depth_mask_val = 1;
static GLenum   depth_func_val = GL_LESS;
static GLint    unpack_align = 4;
static GLint    pack_align = 4;
static uint32_t active_unit = 0;
static uint32_t bound_tex[2] = { 0xFFFFFFFFu, 0xFFFFFFFFu };
static uint32_t next_tex_id = 1;

static uint8_t  cap_cull = 0;
static uint8_t  cap_depth = 0;
static uint8_t  cap_alpha = 0;
static uint8_t  cap_blend = 0;
static uint8_t  cap_scissor = 0;
static uint8_t  cap_tex2d[2] = { 0, 0 };
static uint8_t  cap_stencil = 0;
static uint8_t  cap_fog = 0;
static uint8_t  cap_dither = 1;

static void mat_set_identity(float m[16]) {
    mgl_memset(m, 0, 16u * sizeof(float));
    m[0] = 1.0f; m[5] = 1.0f; m[10] = 1.0f; m[15] = 1.0f;
}

static float *mat_current(void) {
    if (cur_mat_slot == MGL_MAT_MODELVIEW) return mv_stack[mv_top];
    if (cur_mat_slot == MGL_MAT_PROJECTION) return proj_stack[proj_top];
    return tex_stack[tex_top];
}

static void mat_mul(float out[16], const float a[16], const float b[16]) {
    float r[16];
    for (int col = 0; col < 4; col++) {
        float b0 = b[col * 4 + 0];
        float b1 = b[col * 4 + 1];
        float b2 = b[col * 4 + 2];
        float b3 = b[col * 4 + 3];
        for (int row = 0; row < 4; row++) {
            r[col * 4 + row] = a[0 + row] * b0
                             + a[4 + row] * b1
                             + a[8 + row] * b2
                             + a[12 + row] * b3;
        }
    }
    mgl_memcpy(out, r, sizeof(r));
}

static void flush_dirty_matrices(void) {
    for (uint32_t s = 0; s < 3u; s++) {
        if (!mat_dirty[s]) continue;
        const float *m = (s == MGL_MAT_MODELVIEW) ? mv_stack[mv_top]
                       : (s == MGL_MAT_PROJECTION) ? proj_stack[proj_top]
                       : tex_stack[tex_top];
        uint32_t pkt[17];
        pkt[0] = s;
        for (int i = 0; i < 16; i++) pkt[1 + i] = f2u(m[i]);
        emit_pkt(MGL_OP_MATRIX, pkt, 17u);
        mat_dirty[s] = 0;
    }
}

static void guest_reset_state(int w, int h) {
    mv_top = 0; proj_top = 0; tex_top = 0;
    mat_set_identity(mv_stack[0]);
    mat_set_identity(proj_stack[0]);
    mat_set_identity(tex_stack[0]);
    cur_mat_slot = MGL_MAT_MODELVIEW;
    mat_dirty[0] = mat_dirty[1] = mat_dirty[2] = 1;

    vcount = 0;
    in_begin = 0;
    begin_mode = GL_TRIANGLES;
    draw_uses_mt = 0;
    line_loop_has_first = 0;

    cur_u0 = cur_v0 = 0.0f;
    cur_u1 = cur_v1 = 0.0f;
    cur_rgba = 0xFFFFFFFFu;

    vp_rect[0] = 0; vp_rect[1] = 0;
    vp_rect[2] = w; vp_rect[3] = h;
    depth_range[0] = 0.0f; depth_range[1] = 1.0f;
    depth_mask_val = 1;
    depth_func_val = GL_LESS;
    unpack_align = 4;
    pack_align = 4;
    active_unit = 0;
    bound_tex[0] = 0xFFFFFFFFu;
    bound_tex[1] = 0xFFFFFFFFu;
    next_tex_id = 1;

    cap_cull = 0; cap_depth = 0; cap_alpha = 0; cap_blend = 0;
    cap_scissor = 0; cap_tex2d[0] = 0; cap_tex2d[1] = 0;
    cap_stencil = 0; cap_fog = 0; cap_dither = 1;
}

static void emit_draw_chunk(GLenum mode, uint32_t count) {
    if (count == 0u || !mgl_can_emit()) return;
    flush_dirty_matrices();

    int use_mt = (draw_uses_mt || cap_tex2d[1]) ? 1 : 0;
    uint32_t op = use_mt ? MGL_OP_DRAW_MT : MGL_OP_DRAW;
    uint32_t stride = use_mt ? 8u : 6u;
    uint32_t ndwords = 2u + count * stride;

    uint16_t fs = mgl_fs_enter();
    mgl_port_wr(MGL_HDR(op));
    mgl_port_wr(ndwords);
    mgl_port_wr((uint32_t)mode);
    mgl_port_wr(count);
    if (!use_mt) {
        for (uint32_t i = 0; i < count; i++) {
            const MglVert *v = &vbuf[i];
            mgl_port_wr(f2u(v->x));
            mgl_port_wr(f2u(v->y));
            mgl_port_wr(f2u(v->z));
            mgl_port_wr(f2u(v->u0));
            mgl_port_wr(f2u(v->v0));
            mgl_port_wr(v->rgba);
        }
    } else {
        for (uint32_t i = 0; i < count; i++) {
            const MglVert *v = &vbuf[i];
            mgl_port_wr(f2u(v->x));
            mgl_port_wr(f2u(v->y));
            mgl_port_wr(f2u(v->z));
            mgl_port_wr(f2u(v->u0));
            mgl_port_wr(f2u(v->v0));
            mgl_port_wr(f2u(v->u1));
            mgl_port_wr(f2u(v->v1));
            mgl_port_wr(v->rgba);
        }
    }
    mgl_fs_leave(fs);
}

static void flush_vbuf_mid(void) {
    /* Called when vcount == VBUF_CAP (256) inside glBegin..glEnd */
    switch (begin_mode) {
    case GL_POINTS:
        emit_draw_chunk(GL_POINTS, vcount);
        vcount = 0;
        break;
    case GL_LINES:
        emit_draw_chunk(GL_LINES, vcount & ~1u);
        vcount = 0;
        break;
    case GL_TRIANGLES: {
        uint32_t emit_n = (vcount / 3u) * 3u; /* 255 */
        uint32_t rem = vcount - emit_n;       /* 1 */
        emit_draw_chunk(GL_TRIANGLES, emit_n);
        for (uint32_t i = 0; i < rem; i++) vbuf[i] = vbuf[emit_n + i];
        vcount = rem;
        break;
    }
    case GL_QUADS:
        emit_draw_chunk(GL_QUADS, vcount & ~3u); /* 256 */
        vcount = 0;
        break;
    case GL_TRIANGLE_STRIP: {
        /* 256 is even => 254 triangles (even) => winding parity preserved */
        emit_draw_chunk(GL_TRIANGLE_STRIP, vcount);
        vbuf[0] = vbuf[vcount - 2u];
        vbuf[1] = vbuf[vcount - 1u];
        vcount = 2u;
        break;
    }
    case GL_TRIANGLE_FAN:
    case GL_POLYGON: {
        emit_draw_chunk(begin_mode, vcount);
        /* Keep hub vbuf[0] and last edge vertex vbuf[vcount - 1] */
        vbuf[1] = vbuf[vcount - 1u];
        vcount = 2u;
        break;
    }
    case GL_QUAD_STRIP: {
        emit_draw_chunk(GL_QUAD_STRIP, vcount & ~1u);
        vbuf[0] = vbuf[vcount - 2u];
        vbuf[1] = vbuf[vcount - 1u];
        vcount = 2u;
        break;
    }
    case GL_LINE_STRIP:
        emit_draw_chunk(GL_LINE_STRIP, vcount);
        vbuf[0] = vbuf[vcount - 1u];
        vcount = 1u;
        break;
    case GL_LINE_LOOP:
        if (!line_loop_has_first) {
            line_loop_first = vbuf[0];
            line_loop_has_first = 1;
        }
        emit_draw_chunk(GL_LINE_STRIP, vcount);
        vbuf[0] = vbuf[vcount - 1u];
        vcount = 1u;
        break;
    default:
        emit_draw_chunk(begin_mode, vcount);
        vcount = 0;
        break;
    }
}

static inline void push_vertex(float x, float y, float z) {
    if (!in_begin) return;
    if (vcount >= VBUF_CAP) flush_vbuf_mid();
    MglVert *v = &vbuf[vcount++];
    v->x = x; v->y = y; v->z = z;
    v->u0 = cur_u0; v->v0 = cur_v0;
    v->u1 = cur_u1; v->v1 = cur_v1;
    v->rgba = cur_rgba;
}

/* ---------------- Pixel byte-size calculation ---------------- */
static uint32_t tex_image_nbytes(GLsizei width, GLsizei height, GLenum format,
                                 GLenum type, uint32_t align) {
    if (width <= 0 || height <= 0) return 0u;
    uint32_t comps = 4u;
    switch (format) {
    case GL_RGBA: case GL_BGRA: comps = 4u; break;
    case GL_RGB:  case GL_BGR:  comps = 3u; break;
    case GL_LUMINANCE_ALPHA:    comps = 2u; break;
    case GL_LUMINANCE: case GL_ALPHA: case GL_INTENSITY: comps = 1u; break;
    default: comps = 4u; break;
    }
    uint32_t bpp = comps;
    if (type == GL_UNSIGNED_SHORT_4_4_4_4 ||
        type == GL_UNSIGNED_SHORT_5_5_5_1 ||
        type == GL_UNSIGNED_SHORT_5_6_5) {
        bpp = 2u;
    }
    uint32_t row_raw = (uint32_t)width * bpp;
    if (align != 1u && align != 2u && align != 4u && align != 8u) align = 4u;
    uint32_t row_stride = (row_raw + align - 1u) & ~(align - 1u);
    /* OpenGL 1.1: last row has no trailing alignment padding */
    return (uint32_t)(height - 1) * row_stride + row_raw;
}

static void emit_raw_bytes_u32(const uint8_t *src, uint32_t nbytes) {
    uint32_t full = nbytes >> 2;
    for (uint32_t i = 0; i < full; i++) {
        const uint8_t *p = src + (i << 2);
        uint32_t w = (uint32_t)p[0]
                   | ((uint32_t)p[1] << 8)
                   | ((uint32_t)p[2] << 16)
                   | ((uint32_t)p[3] << 24);
        mgl_port_wr(w);
    }
    uint32_t rem = nbytes & 3u;
    if (rem) {
        const uint8_t *p = src + (full << 2);
        uint32_t w = 0u;
        for (uint32_t j = 0; j < rem; j++) w |= ((uint32_t)p[j] << (j * 8u));
        mgl_port_wr(w);
    }
}

/* ---------------- SAGE Lifecycle API ---------------- */
int MGL_API(sage_init)(void) {
#ifndef MGL_HOST_TEST
    if (!glide_inited) {
        grGlideInit();
        grSstSelect(0);
        glide_inited = 1;
    }
    if (bar0_sel == 0) {
        bar0_phys = pci_find_voodoo_bar0();
        if (bar0_phys != 0u) {
            bar0_sel = dpmi_map_bar0(bar0_phys, 0x4000u);
        }
    }
    if (bar0_sel == 0) return -1;
#else
    glide_inited = 1;
    bar0_sel = 1;
#endif
    return 16;
}

void *MGL_API(sage_open)(int db_flag, int red, int green, int blue,
                         int alpha, int depth, int stencil, int samples) {
    (void)db_flag; (void)red; (void)green; (void)blue;
    (void)alpha; (void)depth; (void)stencil; (void)samples;
    return (void *)&static_ctx_obj;
}

int MGL_API(sage_bind)(void *ctx, void *win, int w, int h) {
    if (!ctx || !win) {
        if (win_open) {
#ifndef MGL_HOST_TEST
            grSstWinClose(glide_ctx);
#endif
            glide_ctx = 0;
            win_open = 0;
        }
        return 0;
    }
    if (!win_open) {
        int bw = (w > 0) ? w : 640;
        int bh = (h > 0) ? h : 480;
#ifndef MGL_HOST_TEST
        uint32_t res = 7u; /* GR_RESOLUTION_640x480 */
        if (bw == 320 && bh == 200) res = 0u;
        else if (bw == 320 && bh == 240) res = 1u;
        else if (bw == 512 && bh == 384) res = 3u;
        else if (bw == 640 && bh == 400) res = 6u;
        else if (bw == 800 && bh == 600) res = 8u;
        glide_ctx = grSstWinOpen(0u, res, 0u, 0u, 0u, 2, 1);
#else
        glide_ctx = 1u;
#endif
        win_open = 1;
        guest_reset_state(bw, bh);
        emit_pkt2(MGL_OP_INIT, (uint32_t)bw, (uint32_t)bh);
        emit_pkt4(MGL_OP_VIEWPORT, 0u, 0u, (uint32_t)bw, (uint32_t)bh);
    }
    return 0;
}

void MGL_API(sage_shut)(void *ctx) {
    (void)ctx;
    if (win_open) {
#ifndef MGL_HOST_TEST
        grSstWinClose(glide_ctx);
#endif
        glide_ctx = 0;
        win_open = 0;
    }
}

void MGL_API(sage_fini)(void) {
    if (win_open) {
#ifndef MGL_HOST_TEST
        grSstWinClose(glide_ctx);
#endif
        glide_ctx = 0;
        win_open = 0;
    }
    if (glide_inited) {
#ifndef MGL_HOST_TEST
        grGlideShutdown();
#endif
        glide_inited = 0;
    }
}

void MGL_API(sage_swap)(int interval) {
    emit_pkt1(MGL_OP_SWAP, (uint32_t)interval);
}

/* ---------------- OpenGL 1.1 API ---------------- */
void MGL_API(glAlphaFunc)(GLenum func, GLclampf ref) {
    emit_pkt2(MGL_OP_ALPHA_FUNC, (uint32_t)func, f2u(ref));
}

void MGL_API(glBegin)(GLenum mode) {
    in_begin = 1;
    begin_mode = mode;
    vcount = 0;
    draw_uses_mt = 0;
    line_loop_has_first = 0;
}

void MGL_API(glEnd)(void) {
    if (!in_begin) return;
    if (begin_mode == GL_LINE_LOOP && line_loop_has_first) {
        if (vcount < VBUF_CAP) {
            vbuf[vcount++] = line_loop_first;
            emit_draw_chunk(GL_LINE_STRIP, vcount);
        } else {
            emit_draw_chunk(GL_LINE_STRIP, vcount);
            vbuf[0] = vbuf[vcount - 1u];
            vbuf[1] = line_loop_first;
            emit_draw_chunk(GL_LINES, 2u);
        }
    } else if (vcount > 0u) {
        emit_draw_chunk(begin_mode, vcount);
    }
    vcount = 0;
    in_begin = 0;
    line_loop_has_first = 0;
}

void MGL_API(glBindTexture)(GLenum target, GLuint texture) {
    if (target != GL_TEXTURE_2D) return;
    uint32_t u = active_unit & 1u;
    if (bound_tex[u] == texture) return;
    bound_tex[u] = texture;
    emit_pkt2(MGL_OP_BIND_TEX, u, (uint32_t)texture);
}

void MGL_API(glBlendFunc)(GLenum sfactor, GLenum dfactor) {
    emit_pkt2(MGL_OP_BLEND_FUNC, (uint32_t)sfactor, (uint32_t)dfactor);
}

void MGL_API(glClear)(GLbitfield mask) {
    emit_pkt1(MGL_OP_CLEAR, (uint32_t)mask);
}

void MGL_API(glClearColor)(GLclampf r, GLclampf g, GLclampf b, GLclampf a) {
    emit_pkt4(MGL_OP_CLEAR_COLOR, f2u(r), f2u(g), f2u(b), f2u(a));
}

void MGL_API(glClearDepth)(GLclampd depth) {
    emit_pkt1(MGL_OP_CLEAR_DEPTH, f2u((float)depth));
}

void MGL_API(glClearStencil)(GLint s) {
    (void)s;
}

void MGL_API(glColor3f)(GLfloat r, GLfloat g, GLfloat b) {
    uint32_t cr = clamp_u8_f(r);
    uint32_t cg = clamp_u8_f(g);
    uint32_t cb = clamp_u8_f(b);
    cur_rgba = cr | (cg << 8) | (cb << 16) | 0xFF000000u;
}

void MGL_API(glColor3fv)(const GLfloat *v) {
    if (!v) return;
    MGL_API(glColor3f)(v[0], v[1], v[2]);
}

void MGL_API(glColor3ub)(GLubyte r, GLubyte g, GLubyte b) {
    cur_rgba = (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | 0xFF000000u;
}

void MGL_API(glColor3ubv)(const GLubyte *v) {
    if (!v) return;
    MGL_API(glColor3ub)(v[0], v[1], v[2]);
}

void MGL_API(glColor4f)(GLfloat r, GLfloat g, GLfloat b, GLfloat a) {
    uint32_t cr = clamp_u8_f(r);
    uint32_t cg = clamp_u8_f(g);
    uint32_t cb = clamp_u8_f(b);
    uint32_t ca = clamp_u8_f(a);
    cur_rgba = cr | (cg << 8) | (cb << 16) | (ca << 24);
}

void MGL_API(glColor4fv)(const GLfloat *v) {
    if (!v) return;
    MGL_API(glColor4f)(v[0], v[1], v[2], v[3]);
}

void MGL_API(glColor4ub)(GLubyte r, GLubyte g, GLubyte b, GLubyte a) {
    cur_rgba = (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | ((uint32_t)a << 24);
}

void MGL_API(glColor4ubv)(const GLubyte *v) {
    if (!v) return;
    MGL_API(glColor4ub)(v[0], v[1], v[2], v[3]);
}

void MGL_API(glColorMask)(GLboolean r, GLboolean g, GLboolean b, GLboolean a) {
    emit_pkt4(MGL_OP_COLOR_MASK, r ? 1u : 0u, g ? 1u : 0u, b ? 1u : 0u, a ? 1u : 0u);
}

void MGL_API(glCullFace)(GLenum mode) {
    emit_pkt1(MGL_OP_CULL_FACE, (uint32_t)mode);
}

void MGL_API(glFrontFace)(GLenum mode) {
    emit_pkt1(MGL_OP_FRONT_FACE, (uint32_t)mode);
}

void MGL_API(glDeleteTextures)(GLsizei n, const GLuint *textures) {
    if (n <= 0 || !textures || !mgl_can_emit()) return;
    for (GLsizei i = 0; i < n; i++) {
        if (bound_tex[0] == textures[i]) bound_tex[0] = 0xFFFFFFFFu;
        if (bound_tex[1] == textures[i]) bound_tex[1] = 0xFFFFFFFFu;
    }
    uint32_t cnt = (uint32_t)n;
    uint16_t fs = mgl_fs_enter();
    mgl_port_wr(MGL_HDR(MGL_OP_DEL_TEX));
    mgl_port_wr(1u + cnt);
    mgl_port_wr(cnt);
    for (uint32_t i = 0; i < cnt; i++) mgl_port_wr(textures[i]);
    mgl_fs_leave(fs);
}

void MGL_API(glDepthFunc)(GLenum func) {
    depth_func_val = func;
    emit_pkt1(MGL_OP_DEPTH_FUNC, (uint32_t)func);
}

void MGL_API(glDepthMask)(GLboolean flag) {
    depth_mask_val = flag ? 1u : 0u;
    emit_pkt1(MGL_OP_DEPTH_MASK, depth_mask_val);
}

void MGL_API(glDepthRange)(GLclampd zNear, GLclampd zFar) {
    float zn = (float)zNear;
    float zf = (float)zFar;
    depth_range[0] = zn;
    depth_range[1] = zf;
    emit_pkt2(MGL_OP_DEPTH_RANGE, f2u(zn), f2u(zf));
}

static void set_cap(GLenum cap, uint8_t en) {
    switch (cap) {
    case GL_CULL_FACE:    cap_cull = en; break;
    case GL_DEPTH_TEST:   cap_depth = en; break;
    case GL_ALPHA_TEST:   cap_alpha = en; break;
    case GL_BLEND:        cap_blend = en; break;
    case GL_SCISSOR_TEST: cap_scissor = en; break;
    case GL_TEXTURE_2D:   cap_tex2d[active_unit & 1u] = en; break;
    case GL_STENCIL_TEST: cap_stencil = en; break;
    case GL_FOG:          cap_fog = en; break;
    case GL_DITHER:       cap_dither = en; break;
    default: break;
    }
    emit_pkt2(MGL_OP_ENABLE, (uint32_t)cap, (uint32_t)en);
}

void MGL_API(glEnable)(GLenum cap) {
    set_cap(cap, 1u);
}

void MGL_API(glDisable)(GLenum cap) {
    set_cap(cap, 0u);
}

void MGL_API(glDrawBuffer)(GLenum mode) { (void)mode; }
void MGL_API(glFinish)(void)            {}
void MGL_API(glFlush)(void)             {}

void MGL_API(glFrustum)(GLdouble left, GLdouble right, GLdouble bottom,
                        GLdouble top, GLdouble zNear, GLdouble zFar) {
    double rl = right - left;
    double tb = top - bottom;
    double fn = zFar - zNear;
    if (rl == 0.0 || tb == 0.0 || fn == 0.0) return;

    float m[16];
    mgl_memset(m, 0, sizeof(m));
    m[0]  = (float)((2.0 * zNear) / rl);
    m[5]  = (float)((2.0 * zNear) / tb);
    m[8]  = (float)((right + left) / rl);
    m[9]  = (float)((top + bottom) / tb);
    m[10] = (float)(-(zFar + zNear) / fn);
    m[11] = -1.0f;
    m[14] = (float)((-2.0 * zFar * zNear) / fn);

    float *cur = mat_current();
    mat_mul(cur, cur, m);
    mat_dirty[cur_mat_slot] = 1;
}

void MGL_API(glOrtho)(GLdouble left, GLdouble right, GLdouble bottom,
                      GLdouble top, GLdouble zNear, GLdouble zFar) {
    double rl = right - left;
    double tb = top - bottom;
    double fn = zFar - zNear;
    if (rl == 0.0 || tb == 0.0 || fn == 0.0) return;

    float m[16];
    mgl_memset(m, 0, sizeof(m));
    m[0]  = (float)(2.0 / rl);
    m[5]  = (float)(2.0 / tb);
    m[10] = (float)(-2.0 / fn);
    m[12] = (float)(-(right + left) / rl);
    m[13] = (float)(-(top + bottom) / tb);
    m[14] = (float)(-(zFar + zNear) / fn);
    m[15] = 1.0f;

    float *cur = mat_current();
    mat_mul(cur, cur, m);
    mat_dirty[cur_mat_slot] = 1;
}

void MGL_API(glGenTextures)(GLsizei n, GLuint *textures) {
    if (n <= 0 || !textures) return;
    for (GLsizei i = 0; i < n; i++) {
        textures[i] = next_tex_id++;
    }
}

GLenum MGL_API(glGetError)(void) {
    return GL_NO_ERROR;
}

void MGL_API(glGetFloatv)(GLenum pname, GLfloat *params) {
    if (!params) return;
    switch (pname) {
    case GL_MODELVIEW_MATRIX:
        mgl_memcpy(params, mv_stack[mv_top], 16u * sizeof(float));
        break;
    case GL_PROJECTION_MATRIX:
        mgl_memcpy(params, proj_stack[proj_top], 16u * sizeof(float));
        break;
    case GL_TEXTURE_MATRIX:
        mgl_memcpy(params, tex_stack[tex_top], 16u * sizeof(float));
        break;
    case GL_DEPTH_RANGE:
        params[0] = depth_range[0];
        params[1] = depth_range[1];
        break;
    case GL_VIEWPORT:
        params[0] = (float)vp_rect[0];
        params[1] = (float)vp_rect[1];
        params[2] = (float)vp_rect[2];
        params[3] = (float)vp_rect[3];
        break;
    default:
        params[0] = 0.0f;
        break;
    }
}

void MGL_API(glGetIntegerv)(GLenum pname, GLint *params) {
    if (!params) return;
    switch (pname) {
    case GL_MAX_TEXTURE_SIZE:
        params[0] = 256;
        break;
    case GL_MAX_TEXTURE_UNITS_ARB:
        params[0] = 2;
        break;
    case GL_VIEWPORT:
        params[0] = vp_rect[0];
        params[1] = vp_rect[1];
        params[2] = vp_rect[2];
        params[3] = vp_rect[3];
        break;
    case GL_DEPTH_WRITEMASK:
        params[0] = (GLint)depth_mask_val;
        break;
    case GL_DEPTH_FUNC:
        params[0] = (GLint)depth_func_val;
        break;
    case GL_MATRIX_MODE:
        params[0] = (cur_mat_slot == MGL_MAT_MODELVIEW) ? GL_MODELVIEW
                  : (cur_mat_slot == MGL_MAT_PROJECTION) ? GL_PROJECTION
                  : GL_TEXTURE;
        break;
    case GL_UNPACK_ALIGNMENT:
        params[0] = unpack_align;
        break;
    case GL_PACK_ALIGNMENT:
        params[0] = pack_align;
        break;
    case GL_RED_BITS:   params[0] = 5; break;
    case GL_GREEN_BITS: params[0] = 6; break;
    case GL_BLUE_BITS:  params[0] = 5; break;
    case GL_ALPHA_BITS: params[0] = 0; break;
    case GL_DEPTH_BITS: params[0] = 16; break;
    case GL_STENCIL_BITS: params[0] = 0; break;
    default:
        params[0] = 0;
        break;
    }
}

const GLubyte *MGL_API(glGetString)(GLenum name) {
    switch (name) {
    case GL_VENDOR:     return (const GLubyte *)"3dfx Interactive / MiniGL";
    case GL_RENDERER:   return (const GLubyte *)"SAGE Glide Voodoo1-MiniGL";
    case GL_VERSION:    return (const GLubyte *)"1.1";
    case GL_EXTENSIONS: return (const GLubyte *)"";
    default:            return (const GLubyte *)"";
    }
}

void MGL_API(glHint)(GLenum target, GLenum mode) {
    (void)target; (void)mode;
}

GLboolean MGL_API(glIsEnabled)(GLenum cap) {
    switch (cap) {
    case GL_CULL_FACE:    return cap_cull;
    case GL_DEPTH_TEST:   return cap_depth;
    case GL_ALPHA_TEST:   return cap_alpha;
    case GL_BLEND:        return cap_blend;
    case GL_SCISSOR_TEST: return cap_scissor;
    case GL_TEXTURE_2D:   return cap_tex2d[active_unit & 1u];
    case GL_STENCIL_TEST: return cap_stencil;
    case GL_FOG:          return cap_fog;
    case GL_DITHER:       return cap_dither;
    default:              return GL_FALSE;
    }
}

void MGL_API(glLoadIdentity)(void) {
    mat_set_identity(mat_current());
    mat_dirty[cur_mat_slot] = 1;
}

void MGL_API(glLoadMatrixf)(const GLfloat *m) {
    if (!m) return;
    mgl_memcpy(mat_current(), m, 16u * sizeof(float));
    mat_dirty[cur_mat_slot] = 1;
}

void MGL_API(glMatrixMode)(GLenum mode) {
    if (mode == GL_MODELVIEW) cur_mat_slot = MGL_MAT_MODELVIEW;
    else if (mode == GL_PROJECTION) cur_mat_slot = MGL_MAT_PROJECTION;
    else if (mode == GL_TEXTURE) cur_mat_slot = MGL_MAT_TEXTURE;
}

void MGL_API(glMultMatrixf)(const GLfloat *m) {
    if (!m) return;
    float *cur = mat_current();
    mat_mul(cur, cur, m);
    mat_dirty[cur_mat_slot] = 1;
}

void MGL_API(glPushMatrix)(void) {
    if (cur_mat_slot == MGL_MAT_MODELVIEW) {
        if (mv_top + 1 < MV_STACK_DEPTH) {
            mgl_memcpy(mv_stack[mv_top + 1], mv_stack[mv_top], 16u * sizeof(float));
            mv_top++;
        }
    } else if (cur_mat_slot == MGL_MAT_PROJECTION) {
        if (proj_top + 1 < PROJ_STACK_DEPTH) {
            mgl_memcpy(proj_stack[proj_top + 1], proj_stack[proj_top], 16u * sizeof(float));
            proj_top++;
        }
    } else {
        if (tex_top + 1 < TEX_STACK_DEPTH) {
            mgl_memcpy(tex_stack[tex_top + 1], tex_stack[tex_top], 16u * sizeof(float));
            tex_top++;
        }
    }
}

void MGL_API(glPopMatrix)(void) {
    if (cur_mat_slot == MGL_MAT_MODELVIEW) {
        if (mv_top > 0) { mv_top--; mat_dirty[MGL_MAT_MODELVIEW] = 1; }
    } else if (cur_mat_slot == MGL_MAT_PROJECTION) {
        if (proj_top > 0) { proj_top--; mat_dirty[MGL_MAT_PROJECTION] = 1; }
    } else {
        if (tex_top > 0) { tex_top--; mat_dirty[MGL_MAT_TEXTURE] = 1; }
    }
}

void MGL_API(glRotatef)(GLfloat angle, GLfloat x, GLfloat y, GLfloat z) {
    float len = mgl_sqrtf(x * x + y * y + z * z);
    if (len == 0.0f) return;
    float inv = 1.0f / len;
    x *= inv; y *= inv; z *= inv;

    float s, c;
    mgl_sincos_deg(angle, &s, &c);
    float t = 1.0f - c;

    float r[16];
    r[0]  = x * x * t + c;
    r[1]  = y * x * t + z * s;
    r[2]  = x * z * t - y * s;
    r[3]  = 0.0f;

    r[4]  = x * y * t - z * s;
    r[5]  = y * y * t + c;
    r[6]  = y * z * t + x * s;
    r[7]  = 0.0f;

    r[8]  = x * z * t + y * s;
    r[9]  = y * z * t - x * s;
    r[10] = z * z * t + c;
    r[11] = 0.0f;

    r[12] = 0.0f;
    r[13] = 0.0f;
    r[14] = 0.0f;
    r[15] = 1.0f;

    float *cur = mat_current();
    mat_mul(cur, cur, r);
    mat_dirty[cur_mat_slot] = 1;
}

void MGL_API(glScalef)(GLfloat x, GLfloat y, GLfloat z) {
    float *m = mat_current();
    for (int row = 0; row < 4; row++) {
        m[0 + row] *= x;
        m[4 + row] *= y;
        m[8 + row] *= z;
    }
    mat_dirty[cur_mat_slot] = 1;
}

void MGL_API(glTranslatef)(GLfloat x, GLfloat y, GLfloat z) {
    float *m = mat_current();
    for (int row = 0; row < 4; row++) {
        m[12 + row] += m[0 + row] * x + m[4 + row] * y + m[8 + row] * z;
    }
    mat_dirty[cur_mat_slot] = 1;
}

void MGL_API(glPixelStorei)(GLenum pname, GLint param) {
    if (pname == GL_UNPACK_ALIGNMENT) {
        if (param == 1 || param == 2 || param == 4 || param == 8) unpack_align = param;
    } else if (pname == GL_PACK_ALIGNMENT) {
        if (param == 1 || param == 2 || param == 4 || param == 8) pack_align = param;
    }
}

void MGL_API(glPolygonMode)(GLenum face, GLenum mode) {
    emit_pkt2(MGL_OP_POLYGON_MODE, (uint32_t)face, (uint32_t)mode);
}

void MGL_API(glReadBuffer)(GLenum mode) { (void)mode; }

void MGL_API(glReadPixels)(GLint x, GLint y, GLsizei w, GLsizei h,
                           GLenum fmt, GLenum type, void *pixels) {
    (void)x; (void)y;
    if (!pixels || w <= 0 || h <= 0) return;
    uint32_t nb = tex_image_nbytes(w, h, fmt, type, (uint32_t)pack_align);
    mgl_memset(pixels, 0, (size_t)nb);
}

void MGL_API(glScissor)(GLint x, GLint y, GLsizei w, GLsizei h) {
    emit_pkt4(MGL_OP_SCISSOR, (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h);
}

void MGL_API(glShadeModel)(GLenum mode) {
    emit_pkt1(MGL_OP_SHADE_MODEL, (uint32_t)mode);
}

void MGL_API(glStencilFunc)(GLenum func, GLint ref, GLuint mask) {
    (void)func; (void)ref; (void)mask;
}

void MGL_API(glStencilOp)(GLenum fail, GLenum zfail, GLenum zpass) {
    (void)fail; (void)zfail; (void)zpass;
}

void MGL_API(glTexCoord2f)(GLfloat s, GLfloat t) {
    cur_u0 = s;
    cur_v0 = t;
}

void MGL_API(glTexCoord2fv)(const GLfloat *v) {
    if (!v) return;
    cur_u0 = v[0];
    cur_v0 = v[1];
}

void MGL_API(glTexEnvi)(GLenum target, GLenum pname, GLint param) {
    (void)target;
    emit_pkt3(MGL_OP_TEX_ENV, active_unit & 1u, (uint32_t)pname, (uint32_t)param);
}

void MGL_API(glTexEnvf)(GLenum target, GLenum pname, GLfloat param) {
    MGL_API(glTexEnvi)(target, pname, round_param_f(param));
}

void MGL_API(glTexParameteri)(GLenum target, GLenum pname, GLint param) {
    if (target != GL_TEXTURE_2D) return;
    emit_pkt3(MGL_OP_TEX_PARAM, active_unit & 1u, (uint32_t)pname, (uint32_t)param);
}

void MGL_API(glTexParameterf)(GLenum target, GLenum pname, GLfloat param) {
    MGL_API(glTexParameteri)(target, pname, round_param_f(param));
}

void MGL_API(glTexImage2D)(GLenum target, GLint level, GLint internalformat,
                           GLsizei width, GLsizei height, GLint border,
                           GLenum format, GLenum type, const void *pixels) {
    (void)border;
    if (target != GL_TEXTURE_2D || !mgl_can_emit()) return;
    if (width < 0 || height < 0 || level < 0) return;

    uint32_t align = (uint32_t)unpack_align;
    uint32_t nbytes = (pixels != NULL) ? tex_image_nbytes(width, height, format, type, align) : 0u;
    uint32_t ndwords = (nbytes + 3u) >> 2;
    if (9u + ndwords > MGL_MAX_PAYLOAD_DWORDS) return;

    uint16_t fs = mgl_fs_enter();
    mgl_port_wr(MGL_HDR(MGL_OP_TEX_IMAGE2D));
    mgl_port_wr(9u + ndwords);
    mgl_port_wr(active_unit & 1u);
    mgl_port_wr((uint32_t)level);
    mgl_port_wr((uint32_t)internalformat);
    mgl_port_wr((uint32_t)width);
    mgl_port_wr((uint32_t)height);
    mgl_port_wr((uint32_t)format);
    mgl_port_wr((uint32_t)type);
    mgl_port_wr(align);
    mgl_port_wr(nbytes);
    if (nbytes > 0u) emit_raw_bytes_u32((const uint8_t *)pixels, nbytes);
    mgl_fs_leave(fs);
}

void MGL_API(glTexSubImage2D)(GLenum target, GLint level, GLint xoffset, GLint yoffset,
                              GLsizei width, GLsizei height, GLenum format, GLenum type,
                              const void *pixels) {
    if (target != GL_TEXTURE_2D || !pixels || !mgl_can_emit()) return;
    if (width <= 0 || height <= 0 || level < 0) return;

    uint32_t align = (uint32_t)unpack_align;
    uint32_t nbytes = tex_image_nbytes(width, height, format, type, align);
    uint32_t ndwords = (nbytes + 3u) >> 2;
    if (10u + ndwords > MGL_MAX_PAYLOAD_DWORDS) return;

    uint16_t fs = mgl_fs_enter();
    mgl_port_wr(MGL_HDR(MGL_OP_TEX_SUBIMAGE2D));
    mgl_port_wr(10u + ndwords);
    mgl_port_wr(active_unit & 1u);
    mgl_port_wr((uint32_t)level);
    mgl_port_wr((uint32_t)xoffset);
    mgl_port_wr((uint32_t)yoffset);
    mgl_port_wr((uint32_t)width);
    mgl_port_wr((uint32_t)height);
    mgl_port_wr((uint32_t)format);
    mgl_port_wr((uint32_t)type);
    mgl_port_wr(align);
    mgl_port_wr(nbytes);
    emit_raw_bytes_u32((const uint8_t *)pixels, nbytes);
    mgl_fs_leave(fs);
}

void MGL_API(glVertex2f)(GLfloat x, GLfloat y) {
    push_vertex(x, y, 0.0f);
}

void MGL_API(glVertex2fv)(const GLfloat *v) {
    if (!v) return;
    push_vertex(v[0], v[1], 0.0f);
}

void MGL_API(glVertex2i)(GLint x, GLint y) {
    push_vertex((float)x, (float)y, 0.0f);
}

void MGL_API(glVertex3f)(GLfloat x, GLfloat y, GLfloat z) {
    push_vertex(x, y, z);
}

void MGL_API(glVertex3fv)(const GLfloat *v) {
    if (!v) return;
    push_vertex(v[0], v[1], v[2]);
}

void MGL_API(glViewport)(GLint x, GLint y, GLsizei w, GLsizei h) {
    vp_rect[0] = x; vp_rect[1] = y;
    vp_rect[2] = w; vp_rect[3] = h;
    emit_pkt4(MGL_OP_VIEWPORT, (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h);
}

void MGL_API(glActiveTextureARB)(GLenum texture) {
    uint32_t u = (texture >= GL_TEXTURE0_ARB) ? (texture - GL_TEXTURE0_ARB) : 0u;
    if (u > 1u) u = 1u;
    active_unit = u;
    emit_pkt1(MGL_OP_ACTIVE_TEX, u);
}

void MGL_API(glMultiTexCoord2fARB)(GLenum target, GLfloat s, GLfloat t) {
    uint32_t u = (target >= GL_TEXTURE0_ARB) ? (target - GL_TEXTURE0_ARB) : 0u;
    if (u == 0u) {
        cur_u0 = s; cur_v0 = t;
    } else {
        cur_u1 = s; cur_v1 = t;
        draw_uses_mt = 1;
    }
}

void MGL_API(glMultiTexCoord2fvARB)(GLenum target, const GLfloat *v) {
    if (!v) return;
    MGL_API(glMultiTexCoord2fARB)(target, v[0], v[1]);
}

/* ---------------- _sage_GetProcAddress ---------------- */
typedef struct {
    const char *name;
    void       *fn;
} MglProcEnt;

#define PROC_ENT(sym) { #sym, (void *)&MGL_API(sym) }

static const MglProcEnt proc_table[] = {
    PROC_ENT(glAlphaFunc),
    PROC_ENT(glBegin),
    PROC_ENT(glBindTexture),
    PROC_ENT(glBlendFunc),
    PROC_ENT(glClear),
    PROC_ENT(glClearColor),
    PROC_ENT(glClearDepth),
    PROC_ENT(glClearStencil),
    PROC_ENT(glColor3f),
    PROC_ENT(glColor3fv),
    PROC_ENT(glColor3ub),
    PROC_ENT(glColor3ubv),
    PROC_ENT(glColor4f),
    PROC_ENT(glColor4fv),
    PROC_ENT(glColor4ub),
    PROC_ENT(glColor4ubv),
    PROC_ENT(glColorMask),
    PROC_ENT(glCullFace),
    PROC_ENT(glDeleteTextures),
    PROC_ENT(glDepthFunc),
    PROC_ENT(glDepthMask),
    PROC_ENT(glDepthRange),
    PROC_ENT(glDisable),
    PROC_ENT(glDrawBuffer),
    PROC_ENT(glEnable),
    PROC_ENT(glEnd),
    PROC_ENT(glFinish),
    PROC_ENT(glFlush),
    PROC_ENT(glFrontFace),
    PROC_ENT(glFrustum),
    PROC_ENT(glGenTextures),
    PROC_ENT(glGetError),
    PROC_ENT(glGetFloatv),
    PROC_ENT(glGetIntegerv),
    PROC_ENT(glGetString),
    PROC_ENT(glHint),
    PROC_ENT(glIsEnabled),
    PROC_ENT(glLoadIdentity),
    PROC_ENT(glLoadMatrixf),
    PROC_ENT(glMatrixMode),
    PROC_ENT(glMultMatrixf),
    PROC_ENT(glOrtho),
    PROC_ENT(glPixelStorei),
    PROC_ENT(glPolygonMode),
    PROC_ENT(glPopMatrix),
    PROC_ENT(glPushMatrix),
    PROC_ENT(glReadBuffer),
    PROC_ENT(glReadPixels),
    PROC_ENT(glRotatef),
    PROC_ENT(glScalef),
    PROC_ENT(glScissor),
    PROC_ENT(glShadeModel),
    PROC_ENT(glStencilFunc),
    PROC_ENT(glStencilOp),
    PROC_ENT(glTexCoord2f),
    PROC_ENT(glTexCoord2fv),
    PROC_ENT(glTexEnvf),
    PROC_ENT(glTexEnvi),
    PROC_ENT(glTexImage2D),
    PROC_ENT(glTexParameterf),
    PROC_ENT(glTexParameteri),
    PROC_ENT(glTexSubImage2D),
    PROC_ENT(glTranslatef),
    PROC_ENT(glVertex2f),
    PROC_ENT(glVertex2fv),
    PROC_ENT(glVertex2i),
    PROC_ENT(glVertex3f),
    PROC_ENT(glVertex3fv),
    PROC_ENT(glViewport),
    PROC_ENT(glActiveTextureARB),
    PROC_ENT(glMultiTexCoord2fARB),
    PROC_ENT(glMultiTexCoord2fvARB),
    { "glActiveTexture",      (void *)&MGL_API(glActiveTextureARB) },
    { "glMultiTexCoord2f",    (void *)&MGL_API(glMultiTexCoord2fARB) },
    { "glMultiTexCoord2fv",   (void *)&MGL_API(glMultiTexCoord2fvARB) },
    { NULL, NULL }
};

void *MGL_API(sage_GetProcAddress)(const char *name) {
    if (!name) return NULL;
    if (name[0] == '_') name++;
    for (int i = 0; proc_table[i].name != NULL; i++) {
        if (mgl_strcmp(name, proc_table[i].name) == 0) {
            return proc_table[i].fn;
        }
    }
    return NULL;
}

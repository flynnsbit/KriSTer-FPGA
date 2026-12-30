/* voodoo_daemon.c - 3dfx Voodoo1 (SST-1) register/FIFO -> OpenGL ES 2.0 translator
 * Runs on the KV260 PS (Cortex-A53) against Mesa Lima on the Mali-400 MP2.
 * Input: the shared slice defined in voodoo_shm.h, either file-backed (--shm)
 * or physical reserved DDR4 via /dev/mem (--phys, guarded by /proc/iomem).
 * Renders offscreen to a 640x480 FBO (surfaceless EGL); optional PNG dump.
 */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <math.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <dirent.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#include "voodoo_shm.h"
#include "drm_scanout.h"
#include <signal.h>
#include <sys/select.h>
#ifndef GL_RGBA8_OES
#define GL_RGBA8_OES 0x8058
#endif

static int W = 640, H = 480;
static float cached_inv_w2 = 2.0f / 640.0f, cached_inv_h2 = 2.0f / 480.0f;
static int verbose = 0;

/* ---------------- SST-1 state ---------------- */
static uint32_t fbi[256], tmu[256];
static float fbi_flt[256], tmu_flt[256];
static uint8_t fbi_is_flt[256], tmu_is_flt[256];
static uint8_t *tmu_mem, *lfb_mem;
static uint8_t *tmu_phys = NULL;   /* Phase 5G: TMU0 RAM as the chip stores it (download offset + texBaseAddr*8) */
static uint8_t *lfb_phys = NULL;   /* Phase 8: PS-cached 2 MB LFB shadow (eliminates uncached /dev/mem reads & PL race) */
#define SST_trexInit1 0x320
/* Voodoo1 TMU config strap word reported when trexInit1 bit 18 (send TMU config) is set:
 * rev 1 in bits 2:0, no TMU1 (bit 6), no TMU2 (bit 13). Same value DOSBox uses for Voodoo 1. */
#define VOODOO_TMU_CONFIG 0x00000011u
static uint32_t tex_dirty = 1;
static uint32_t n_tri = 0, n_fill = 0, n_swap = 0, session_swaps = 0, n_texw = 0, n_lfbw = 0, n_unknown = 0, n_alt_remap = 0;
static uint32_t gl_err_count = 0;

static inline int32_t sext(uint32_t v, int bits) { v &= (1u << bits) - 1; uint32_t m = 1u << (bits - 1); return (int32_t)((v ^ m) - m); }
static inline float fbits(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }

/* float vertex -> 12.4 (same conversion the SST-1 does for ftriangleCMD) */
static int32_t float_to_fx(uint32_t data, int frac) {
    int raw_exp = (int)((data >> 23) & 0xff);
    if (raw_exp == 0) return 0;
    int exponent = raw_exp - 127 - 23 + frac;
    uint32_t mant = (data & 0x7fffffu) | 0x800000u;
    int32_t result;
    if (exponent < 0) {
        result = (exponent > -32) ? (int32_t)(mant >> -exponent) : 0;
    } else if (exponent < 8) {
        result = (int32_t)(mant << exponent);
    } else {
        result = 0x7fffffff;
    }
    return (data & 0x80000000u) ? -result : result;
}

#define VF 13
static void decode_texture(void);

static inline int clz64(uint64_t v) { return v ? __builtin_clzll(v) : 64; }
static inline int compute_wfloat(int64_t iterw) {
    if (iterw <= 0) return 0xffff;
    int exp = clz64((uint64_t)iterw) - 16;
    if (exp < 0) return 0;
    if (exp >= 16) return 0xffff;
    return ((exp << 12) | (int)(((iterw >> (35 - exp)) ^ 0x1fff))) + 1;
}
static inline int32_t fast_lrintf_i32(float x) {
#if defined(__aarch64__)
    int64_t r;
    __asm__("fcvtns %x0, %s1" : "=r"(r) : "w"(x));
    return (int32_t)r;
#else
    return (int32_t)lrintf(x);
#endif
}
static inline float fog_table_factor(int32_t wreg) {
    int64_t iterw = (int64_t)wreg << 16;
    int fog_depth = compute_wfloat(iterw);
    if (fog_depth < 0) fog_depth = 0;
    if (fog_depth > 0xffff) fog_depth = 0xffff;
    int idx = fog_depth >> 10;
    uint32_t word = fbi[(SST_fogTable >> 2) + (idx >> 1)];
    uint32_t ent = (idx & 1) ? (word >> 16) : (word & 0xffff);
    int blend = (ent >> 8) & 0xff;
    int delta = ent & 0xff;
    int deltaval = delta * ((fog_depth >> 2) & 0xff);
    deltaval >>= 8;
    int fogblend = blend + deltaval + 1;
    if (fogblend > 255) fogblend = 255;
    if (fogblend < 0) fogblend = 0;
    return (float)fogblend * (1.0f / 255.0f);
}

static void apply_triangle_state(void);
static void flush_batch(void);
static void tex_cache_init(void);
/* ---------------- GL ---------------- */
static GLuint prog, fbo, color_rb, depth_rb, tex_obj, vbo;
static int opt_batch = 1, opt_cache = 1, opt_spec = 1, opt_finish = 0;
#define VBO_RING_BYTES (2u * 1024u * 1024u)
static PFNGLMAPBUFFERRANGEEXTPROC pfn_map_buffer_range = NULL;
static PFNGLUNMAPBUFFEROESPROC pfn_unmap_buffer = NULL;
static int use_vbo_ring = 0;
static int vbo_ring_inited = 0;
static uint32_t vbo_vtx_off = 0;
static int vbo_attribs_bound = 0;
static int ring_is_wc = 0;
static uint32_t active_pal_key(uint32_t fmt, int which);
static int tmu_direct = 0, lfb_direct = 0;
static int use_drm = 0, drm_vsync = 0;
static int swap_wait_vsync = 0;
static GLuint scan_tex = 0;
static GLint u_mode, u_tex, u_texsize, u_persp, u_color0, u_color1, u_chroma, u_chromakey;
static GLint u_fog, u_fogcolor, u_atest, u_texen, u_tm, u_cp;
static GLint a_pos, a_col, a_st, a_zw, a_fog;
static int tex_w = 256, tex_h = 256;

static const char *vs_src =
"attribute vec4 a_pos;\n"
"attribute vec4 a_col;\n"
"attribute vec2 a_st;\n"
"attribute vec2 a_zw;\n"
"attribute float a_fog;\n"
"varying vec4 v_col;\n"
"varying vec2 v_st;\n"
"varying vec2 v_zw;\n"
"varying float v_fog;\n"
"void main(){ gl_Position=a_pos; v_col=a_col; v_st=a_st; v_zw=a_zw; v_fog=a_fog; }\n";

/* u_mode: 0 = triangle, 1 = flat fill (color1) */
static const char *fs_src =
"precision highp float;\n"
"varying vec4 v_col;\n"
"varying vec2 v_st;\n"
"varying vec2 v_zw;\n"
"varying float v_fog;\n"
"uniform int u_mode;\n"
"uniform sampler2D u_tex;\n"
"uniform vec2 u_texsize;\n"
"uniform vec4 u_sendcfg;\n"   /* x: trexInit1 bit18 send TMU config; yzw: config RGB */
"uniform int u_persp;\n"
"uniform int u_texen;\n"
"uniform vec4 u_color0;\n"
"uniform vec4 u_color1;\n"
"uniform int u_chroma;\n"
"uniform vec3 u_chromakey;\n"
"uniform int u_fog;\n"       /* bit0 enable, bit1 add, bit2 mult, bit3 constant */
"uniform vec3 u_fogcolor;\n"
"uniform vec2 u_atest;\n"    /* x: func (-1 disabled), y: ref */
"uniform vec4 u_tm;\n"       /* texture combine: x zero_other, y sub_clocal, z mselect, w reverse; packed adds in ... */
"uniform vec4 u_tm2;\n"
"uniform vec4 u_cp;\n"       /* colorpath rgb: rgbselect, localselect, zero_other, sub_clocal */
"uniform vec4 u_cp2;\n"      /* mselect, reverse, add, invert */
"uniform vec4 u_cpa;\n"      /* alpha: aselect, localselect, zero_other, sub_clocal */
"uniform vec4 u_cpa2;\n"
"uniform vec4 u_tma;\n"
"uniform vec4 u_tma2;\n"
"vec4 comb_tmu(vec4 other, vec4 local, vec4 p, vec4 p2){\n"
"  vec4 c = (p.z > 0.5) ? vec4(0.0) : other;\n"
"  if (p.w > 0.5) c = c - local;\n"
"  vec4 m = vec4(0.0);\n"
"  float ms = p2.x;\n"
"  if (ms > 0.5 && ms < 1.5) m = local;\n"
"  else if (ms > 1.5 && ms < 2.5) m = vec4(other.a);\n"
"  else if (ms > 2.5 && ms < 3.5) m = vec4(local.a);\n"
"  if (p2.y < 0.5) m = vec4(1.0) - m;\n"
"  c = c * m;\n"
"  if (p2.z > 0.5 && p2.z < 1.5) c = c + local;\n"
"  else if (p2.z > 1.5) c = c + vec4(local.a);\n"
"  if (p2.w > 0.5) c = vec4(1.0) - c;\n"
"  return c;\n"
"}\n"
"vec4 comb(vec4 other, vec4 local, vec4 p, vec4 p2, vec4 texel){\n"
"  vec4 c = (p.z > 0.5) ? vec4(0.0) : other;\n"
"  if (p.w > 0.5) c = c - local;\n"
"  vec4 m = vec4(0.0);\n"
"  float ms = p2.x;\n"
"  if (ms > 0.5 && ms < 1.5) m = local;\n"
"  else if (ms > 1.5 && ms < 2.5) m = vec4(other.a);\n"
"  else if (ms > 2.5 && ms < 3.5) m = vec4(local.a);\n"
"  else if (ms > 3.5 && ms < 4.5) m = vec4(texel.a);\n"
"  else if (ms > 4.5) m = texel;\n"
"  if (p2.y < 0.5) m = vec4(1.0) - m;\n"
"  c = c * m;\n"
"  if (p2.z > 0.5 && p2.z < 1.5) c = c + local;\n"
"  else if (p2.z > 1.5) c = c + vec4(local.a);\n"
"  if (p2.w > 0.5) c = vec4(1.0) - c;\n"
"  return c;\n"
"}\n"
"void main(){\n"
"  if (u_mode == 1) { gl_FragColor = u_color1; return; }\n"
"  vec4 texel = vec4(1.0);\n"
"  if (u_texen == 1) {\n"
"    texel = texture2D(u_tex, v_st / u_texsize);\n"
"    vec4 tin = vec4(0.0);\n"
"    vec4 tc = comb_tmu(tin, texel, u_tm, u_tm2);\n"
"    vec4 ta = comb_tmu(tin, texel, u_tma, u_tma2);\n"
"    texel = vec4(tc.rgb, ta.a);\n"
"    if (u_sendcfg.x > 0.5) texel = vec4(u_sendcfg.yzw, 1.0);\n"
"  }\n"
"  vec4 it = clamp(v_col, 0.0, 1.0);\n"
"  vec4 other = it;\n"
"  if (u_cp.x > 0.5 && u_cp.x < 1.5) other = texel;\n"
"  else if (u_cp.x > 1.5) other = u_color1;\n"
"  if (u_cpa.x < 0.5) other.a = it.a;\n"
"  else if (u_cpa.x < 1.5) other.a = texel.a;\n"
"  else other.a = u_color1.a;\n"
"  vec4 local = (u_cp.y > 1.5) ? ((texel.a >= 0.5) ? u_color0 : it) : ((u_cp.y < 0.5) ? it : u_color0);\n"
"  if (u_cpa.y < 0.5) local.a = it.a;\n"
"  else if (u_cpa.y < 1.5) local.a = u_color0.a;\n"
"  else if (u_cpa.y < 2.5) local.a = clamp(v_zw.x, 0.0, 1.0);\n"
"  else local.a = clamp(v_zw.y, 0.0, 1.0);\n"
"  vec4 c = comb(other, local, u_cp, u_cp2, texel);\n"
"  vec4 a = comb(other, local, u_cpa, u_cpa2, texel);\n"
"  vec4 col = vec4(clamp(c.rgb, 0.0, 1.0), clamp(a.a, 0.0, 1.0));\n"
"  if (u_chroma == 1 && max(abs(col.r - u_chromakey.r), max(abs(col.g - u_chromakey.g), abs(col.b - u_chromakey.b))) < (0.5 / 255.0)) discard;\n"
"  if (u_atest.x >= 0.0) {\n"
"    float A = col.a * 255.0; float R = u_atest.y; float f = u_atest.x; bool pass = true;\n"
"    if (f < 0.5) pass = false;\n"
"    else if (f < 1.5) pass = A < R;\n"
"    else if (f < 2.5) pass = abs(A - R) < 0.5;\n"
"    else if (f < 3.5) pass = A <= R;\n"
"    else if (f < 4.5) pass = A > R;\n"
"    else if (f < 5.5) pass = abs(A - R) >= 0.5;\n"
"    else if (f < 6.5) pass = A >= R;\n"
"    if (!pass) discard;\n"
"  }\n"
"  if ((u_fog - 2 * (u_fog / 2)) == 1) {\n"
"    float ff = clamp(v_fog, 0.0, 1.0);\n"
"    if (u_fog >= 8) { col.rgb = u_fogcolor; }\n"
"    else {\n"
"      if ((((u_fog / 2) - 2 * ((u_fog / 2) / 2))) == 0) col.rgb = col.rgb * (1.0 - ff);\n"
"      if ((((u_fog / 4) - 2 * ((u_fog / 4) / 2))) == 0) col.rgb = col.rgb + u_fogcolor * ff;\n"
"    }\n"
"  }\n"
"  gl_FragColor = col;\n"
"}\n";
static GLint u_tm2, u_cp2, u_cpa, u_cpa2, u_tma, u_tma2, u_sendcfg;

static void check_gl(const char *where) {
    GLenum e;
    while ((e = glGetError()) != GL_NO_ERROR) { gl_err_count++; fprintf(stderr, "GL error 0x%x at %s\n", e, where); }
}
static GLuint compile(GLenum type, const char *src) {
    GLuint s = glCreateShader(type); glShaderSource(s, 1, &src, NULL); glCompileShader(s);
    GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[2048]; glGetShaderInfoLog(s, sizeof log, NULL, log); fprintf(stderr, "shader compile failed: %s\n", log); exit(2); }
    return s;
}
static EGLDisplay edpy; static EGLSurface esurf; static EGLContext ectx;
static void gl_init(void) {
    PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    edpy = gpd ? gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL) : eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint maj, min;
    if (edpy == EGL_NO_DISPLAY || !eglInitialize(edpy, &maj, &min)) { fprintf(stderr, "eglInitialize failed 0x%x\n", eglGetError()); exit(2); }
    eglBindAPI(EGL_OPENGL_ES_API);
    EGLint ca[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE };
    EGLConfig cfg; EGLint n = 0;
    if (!eglChooseConfig(edpy, ca, &cfg, 1, &n) || n < 1) { fprintf(stderr, "eglChooseConfig failed\n"); exit(2); }
    EGLint pb[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
    esurf = eglCreatePbufferSurface(edpy, cfg, pb);
    EGLint ctxa[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    ectx = eglCreateContext(edpy, cfg, EGL_NO_CONTEXT, ctxa);
    if (!eglMakeCurrent(edpy, esurf, esurf, ectx)) { fprintf(stderr, "eglMakeCurrent failed\n"); exit(2); }
    printf("EGL %d.%d vendor=%s GL_RENDERER=%s GL_VERSION=%s\n", maj, min, eglQueryString(edpy, EGL_VENDOR), glGetString(GL_RENDERER), glGetString(GL_VERSION));

    glGenRenderbuffers(1, &color_rb); glBindRenderbuffer(GL_RENDERBUFFER, color_rb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8_OES, W, H);
#ifndef GL_DEPTH24_STENCIL8_OES
#define GL_DEPTH24_STENCIL8_OES 0x88F0
#endif
#ifndef GL_DEPTH_COMPONENT24_OES
#define GL_DEPTH_COMPONENT24_OES 0x81A6
#endif
    glGenRenderbuffers(1, &depth_rb); glBindRenderbuffer(GL_RENDERBUFFER, depth_rb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8_OES, W, H);
    glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color_rb);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth_rb);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glBindRenderbuffer(GL_RENDERBUFFER, depth_rb);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24_OES, W, H);
    }
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glBindRenderbuffer(GL_RENDERBUFFER, depth_rb);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, W, H);
    }
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA4, W, H);
        glBindRenderbuffer(GL_RENDERBUFFER, color_rb);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8_OES, W, H);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { fprintf(stderr, "FBO incomplete 0x%x\n", glCheckFramebufferStatus(GL_FRAMEBUFFER)); exit(2); }
    }
    glViewport(0, 0, W, H);
    cached_inv_w2 = 2.0f / (float)W;
    cached_inv_h2 = 2.0f / (float)H;
    prog = glCreateProgram();
    glAttachShader(prog, compile(GL_VERTEX_SHADER, vs_src));
    glAttachShader(prog, compile(GL_FRAGMENT_SHADER, fs_src));
    glBindAttribLocation(prog, 0, "a_pos"); glBindAttribLocation(prog, 1, "a_col"); glBindAttribLocation(prog, 2, "a_st");
    glBindAttribLocation(prog, 3, "a_zw"); glBindAttribLocation(prog, 4, "a_fog");
    glLinkProgram(prog);
    GLint ok; glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) { char log[2048]; glGetProgramInfoLog(prog, sizeof log, NULL, log); fprintf(stderr, "link failed %s\n", log); exit(2); }
    glUseProgram(prog);
#define U(x) u_##x = glGetUniformLocation(prog, "u_" #x)
    U(mode); U(tex); U(texsize); U(persp); U(color0); U(color1); U(chroma); U(chromakey); U(fog); U(fogcolor); U(atest); U(texen);
    u_tm = glGetUniformLocation(prog, "u_tm"); u_tm2 = glGetUniformLocation(prog, "u_tm2");
    u_cp = glGetUniformLocation(prog, "u_cp"); u_cp2 = glGetUniformLocation(prog, "u_cp2");
    u_cpa = glGetUniformLocation(prog, "u_cpa"); u_cpa2 = glGetUniformLocation(prog, "u_cpa2");
    u_tma = glGetUniformLocation(prog, "u_tma"); u_tma2 = glGetUniformLocation(prog, "u_tma2");
    u_sendcfg = glGetUniformLocation(prog, "u_sendcfg");
#undef U
    a_pos = glGetAttribLocation(prog, "a_pos"); a_col = glGetAttribLocation(prog, "a_col");
    a_st = glGetAttribLocation(prog, "a_st"); a_zw = glGetAttribLocation(prog, "a_zw"); a_fog = glGetAttribLocation(prog, "a_fog");
    glUniform1i(u_tex, 0);
    glGenTextures(1, &tex_obj); glBindTexture(GL_TEXTURE_2D, tex_obj);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glDisable(GL_DITHER);
    glGenBuffers(1, &vbo); glBindBuffer(GL_ARRAY_BUFFER, vbo);
    {
        const char *exts = (const char *)glGetString(GL_EXTENSIONS);
        const char *no_ring = getenv("VOODOO_NO_VBO_RING");
        if ((!no_ring || no_ring[0] != '1') && exts &&
            strstr(exts, "GL_EXT_map_buffer_range") && strstr(exts, "GL_OES_mapbuffer")) {
            pfn_map_buffer_range = (PFNGLMAPBUFFERRANGEEXTPROC)eglGetProcAddress("glMapBufferRangeEXT");
            pfn_unmap_buffer = (PFNGLUNMAPBUFFEROESPROC)eglGetProcAddress("glUnmapBufferOES");
            if (pfn_map_buffer_range && pfn_unmap_buffer) {
                glBufferData(GL_ARRAY_BUFFER, VBO_RING_BYTES, NULL, GL_STREAM_DRAW);
                use_vbo_ring = 1;
                vbo_ring_inited = 1;
                vbo_vtx_off = 0;
                vbo_attribs_bound = 0;
            }
        }
    }
    tex_cache_init();
    glEnableVertexAttribArray(0); glEnableVertexAttribArray(1); glEnableVertexAttribArray(2); glEnableVertexAttribArray(3); glEnableVertexAttribArray(4);
    glClearColor(0, 0, 0, 0); glClearDepthf(1.0f); glDepthMask(GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    check_gl("init");
}


/* ---------------- shader specialization (Mali-400 friendly) ----------------
 * The generic fragment shader evaluates the SST-1 combiners, alpha test, chroma
 * key and fog with per-pixel branches and ~20 uniform compares. Mali-400 (Utgard)
 * has no real dynamic branching, so every pixel pays for every path. Instead we
 * generate a straight-line shader for each distinct *mode* combination and cache
 * the linked programs. Colours/refs stay uniforms so value changes don't recompile. */
typedef struct {
    GLuint prog;
    GLint tex, texsize, color0, color1, chromakey, fogcolor, alpharef, sendcfg;
    int u_valid;
    int u_tw, u_th;
    uint32_t u_c0, u_c1, u_ck, u_fg, u_ar, u_sc;
} prog_info;
#define MAX_PROGS 256
static prog_info pcache[MAX_PROGS];
static uint64_t pkeys[MAX_PROGS];
static int n_progs = 0, prog_compiles = 0;
static prog_info *cur_pi = NULL;
static prog_info *last_prog_pi = NULL;
static uint32_t last_pk_cp, last_pk_fbz, last_pk_am, last_pk_fog, last_pk_tm;

typedef struct {
    int texen, persp, chroma, fog, fogadd, fogmult, fogconst, atest /* -1 none */;
    int cp_rgb, cp_a, cp_loc, cp_loc_ovr, cpa_loc, cp_zero, cp_sub, cp_m, cp_rev, cp_add, cp_inv;
    int cpa_zero, cpa_sub, cpa_m, cpa_rev, cpa_add, cpa_inv;
    int tc_zero, tc_sub, tc_m, tc_rev, tc_add, tc_inv;
    int tca_zero, tca_sub, tca_m, tca_rev, tca_add, tca_inv;
} shader_key;

static uint64_t shader_key_hash(const shader_key *k) {
    const int *p = (const int *)k; uint64_t h = 1469598103934665603ULL;
    for (unsigned i = 0; i < sizeof *k / sizeof(int); i++) { h ^= (uint64_t)(uint32_t)p[i]; h *= 1099511628211ULL; }
    return h;
}
static void make_key(shader_key *k) {
    uint32_t fbz = fbi[SST_fbzMode >> 2], cp = fbi[SST_fbzColorPath >> 2], am = fbi[SST_alphaMode >> 2];
    uint32_t fog = fbi[SST_fogMode >> 2], tm = tmu[SST_textureMode >> 2];
    memset(k, 0, sizeof *k);
    k->texen = (cp >> 27) & 1;
    k->persp = 0; /* perspective correction is performed per-vertex via gl_Position.w */
    k->chroma = (fbz >> 1) & 1;
    k->fog = fog & 1; k->fogadd = (fog >> 1) & 1; k->fogmult = (fog >> 2) & 1; k->fogconst = (fog >> 5) & 1;
    {
        int af = (am & 1) ? (int)((am >> 1) & 7) : -1;
        k->atest = (af == 7) ? -1 : af; /* GR_CMP_ALWAYS == disabled */
    }
    k->cp_rgb = cp & 3; k->cp_a = (cp >> 2) & 3; k->cp_loc = (cp >> 4) & 1; k->cp_loc_ovr = (cp >> 7) & 1; k->cpa_loc = (cp >> 5) & 3;
    k->cp_zero = (cp >> 8) & 1; k->cp_sub = (cp >> 9) & 1; k->cp_m = (cp >> 10) & 7; k->cp_rev = (cp >> 13) & 1;
    k->cp_add = (cp >> 14) & 3; k->cp_inv = (cp >> 16) & 1;
    k->cpa_zero = (cp >> 17) & 1; k->cpa_sub = (cp >> 18) & 1; k->cpa_m = (cp >> 19) & 7; k->cpa_rev = (cp >> 22) & 1;
    k->cpa_add = (cp >> 23) & 3; k->cpa_inv = (cp >> 25) & 1;
    k->tc_zero = (tm >> 12) & 1; k->tc_sub = (tm >> 13) & 1; k->tc_m = (tm >> 14) & 7; k->tc_rev = (tm >> 17) & 1;
    k->tc_add = (tm >> 18) & 3; k->tc_inv = (tm >> 20) & 1;
    k->tca_zero = (tm >> 21) & 1; k->tca_sub = (tm >> 22) & 1; k->tca_m = (tm >> 23) & 7; k->tca_rev = (tm >> 26) & 1;
    k->tca_add = (tm >> 27) & 3; k->tca_inv = (tm >> 29) & 1;
}

/* emit c = comb(other, local, ...) exactly as the uber-shader computes it */
static void emit_comb_impl(char *b, size_t n, const char *dst, const char *other, const char *local,
                           int zero_other, int sub, const char *m, int rev, int add, int inv) {
    size_t l = strlen(b);
    l += snprintf(b + l, n - l, "  { vec4 c = %s;\n", zero_other ? "vec4(0.0)" : other);
    if (sub) l += snprintf(b + l, n - l, "    c = c - %s;\n", local);
    if (!rev) l += snprintf(b + l, n - l, "    c = c * (vec4(1.0) - %s);\n", m);
    else l += snprintf(b + l, n - l, "    c = c * %s;\n", m);
    if (add == 1) l += snprintf(b + l, n - l, "    c = c + %s;\n", local);
    else if (add >= 2) l += snprintf(b + l, n - l, "    c = c + vec4(%s.a);\n", local);
    if (inv) l += snprintf(b + l, n - l, "    c = vec4(1.0) - c;\n");
    snprintf(b + l, n - l, "    %s = c; }\n", dst);
}
static void emit_comb(char *b, size_t n, const char *dst, const char *other, const char *local,
                      int zero_other, int sub, int msel, int rev, int add, int inv, int is_tmu) {
    char m[64];
    if (is_tmu) {
        /* SST-1 TMU tc_mselect / tca_mselect:
         * 0=zero, 1=c_local, 2=a_other, 3=a_local, 4=detail_factor, 5=lod_frac */
        switch (msel) {
        case 1: snprintf(m, sizeof m, "%s", local); break;
        case 2: snprintf(m, sizeof m, "vec4(%s.a)", other); break;
        case 3: snprintf(m, sizeof m, "vec4(%s.a)", local); break;
        default: snprintf(m, sizeof m, "vec4(0.0)"); break;
        }
    } else {
        switch (msel) {
        case 1: snprintf(m, sizeof m, "%s", local); break;
        case 2: snprintf(m, sizeof m, "vec4(%s.a)", other); break;
        case 3: snprintf(m, sizeof m, "vec4(%s.a)", local); break;
        case 4: snprintf(m, sizeof m, "vec4(texel.a)"); break;
        case 5: case 6: case 7: snprintf(m, sizeof m, "texel"); break;
        default: snprintf(m, sizeof m, "vec4(0.0)"); break;
        }
    }
    emit_comb_impl(b, n, dst, other, local, zero_other, sub, m, rev, add, inv);
}

static GLuint build_specialized(const shader_key *k) {
    static char b[8192];
    size_t l = 0;
    l += snprintf(b + l, sizeof b - l,
        "precision highp float;\n"
        "varying vec4 v_col;\n"
        "varying vec2 v_st;\n"
        "varying vec2 v_zw;\n"
        "varying float v_fog;\n"
        "uniform sampler2D u_tex;\n"
        "uniform vec2 u_texsize;\n"
        "uniform vec4 u_sendcfg;\n"
        "uniform vec4 u_color0;\n"
        "uniform vec4 u_color1;\n"
        "uniform vec3 u_chromakey;\n"
        "uniform vec3 u_fogcolor;\n"
        "uniform float u_alpharef;\n"
        "void main(){\n  vec4 tc, ta, cc, ca;\n");
    if (k->texen) {
        l += snprintf(b + l, sizeof b - l, "  vec4 texel = texture2D(u_tex, v_st / u_texsize);\n");
        emit_comb(b, sizeof b, "tc", "vec4(0.0)", "texel", k->tc_zero, k->tc_sub, k->tc_m, k->tc_rev, k->tc_add, k->tc_inv, 1);
        emit_comb(b, sizeof b, "ta", "vec4(0.0)", "texel", k->tca_zero, k->tca_sub, k->tca_m, k->tca_rev, k->tca_add, k->tca_inv, 1);
        l = strlen(b);
        l += snprintf(b + l, sizeof b - l, "  texel = vec4(tc.rgb, ta.a);\n");
        l += snprintf(b + l, sizeof b - l, "  if (u_sendcfg.x > 0.5) texel = vec4(u_sendcfg.yzw, 1.0);\n");
    } else {
        l += snprintf(b + l, sizeof b - l, "  vec4 texel = vec4(1.0);\n");
    }
    l += snprintf(b + l, sizeof b - l, "  vec4 it = clamp(v_col, 0.0, 1.0);\n");
    const char *oth = k->cp_rgb == 0 ? "it" : k->cp_rgb == 1 ? "texel" : "u_color1";
    l += snprintf(b + l, sizeof b - l, "  vec4 other = %s;\n", oth);
    if (k->cp_a == 0) l += snprintf(b + l, sizeof b - l, "  other.a = it.a;\n");
    else if (k->cp_a == 1) l += snprintf(b + l, sizeof b - l, "  other.a = texel.a;\n");
    else l += snprintf(b + l, sizeof b - l, "  other.a = u_color1.a;\n");
    if (k->cp_loc_ovr)
        l += snprintf(b + l, sizeof b - l, "  vec4 local = (texel.a >= 0.5) ? u_color0 : it;\n");
    else
        l += snprintf(b + l, sizeof b - l, "  vec4 local = %s;\n", k->cp_loc == 0 ? "it" : "u_color0");
    if (k->cpa_loc == 0) l += snprintf(b + l, sizeof b - l, "  local.a = it.a;\n");
    else if (k->cpa_loc == 1) l += snprintf(b + l, sizeof b - l, "  local.a = u_color0.a;\n");
    else if (k->cpa_loc == 2) l += snprintf(b + l, sizeof b - l, "  local.a = clamp(v_zw.x, 0.0, 1.0);\n");
    else l += snprintf(b + l, sizeof b - l, "  local.a = clamp(v_zw.y, 0.0, 1.0);\n");
    emit_comb(b, sizeof b, "cc", "other", "local", k->cp_zero, k->cp_sub, k->cp_m, k->cp_rev, k->cp_add, k->cp_inv, 0);
    emit_comb(b, sizeof b, "ca", "other", "local", k->cpa_zero, k->cpa_sub, k->cpa_m, k->cpa_rev, k->cpa_add, k->cpa_inv, 0);
    l = strlen(b);
    l += snprintf(b + l, sizeof b - l, "  vec4 col = vec4(clamp(cc.rgb, 0.0, 1.0), clamp(ca.a, 0.0, 1.0));\n");
    if (k->chroma) l += snprintf(b + l, sizeof b - l, "  if (max(abs(col.r - u_chromakey.r), max(abs(col.g - u_chromakey.g), abs(col.b - u_chromakey.b))) < (0.5 / 255.0)) discard;\n");
    if (k->atest >= 0) {
        l += snprintf(b + l, sizeof b - l, "  float A = col.a * 255.0; float R = u_alpharef;\n");
        switch (k->atest) {
        case 0: l += snprintf(b + l, sizeof b - l, "  discard;\n"); break;
        case 1: l += snprintf(b + l, sizeof b - l, "  if (!(A < R)) discard;\n"); break;
        case 2: l += snprintf(b + l, sizeof b - l, "  if (!(abs(A - R) < 0.5)) discard;\n"); break;
        case 3: l += snprintf(b + l, sizeof b - l, "  if (!(A <= R)) discard;\n"); break;
        case 4: l += snprintf(b + l, sizeof b - l, "  if (!(A > R)) discard;\n"); break;
        case 5: l += snprintf(b + l, sizeof b - l, "  if (!(abs(A - R) >= 0.5)) discard;\n"); break;
        case 6: l += snprintf(b + l, sizeof b - l, "  if (!(A >= R)) discard;\n"); break;
        default: break; /* 7 = always */
        }
    }
    if (k->fog) {
        if (k->fogconst) l += snprintf(b + l, sizeof b - l, "  col.rgb = u_fogcolor;\n");
        else {
            l += snprintf(b + l, sizeof b - l, "  float ff = clamp(v_fog, 0.0, 1.0);\n");
            if (!k->fogadd) l += snprintf(b + l, sizeof b - l, "  col.rgb = col.rgb * (1.0 - ff);\n");
            if (!k->fogmult) l += snprintf(b + l, sizeof b - l, "  col.rgb = col.rgb + u_fogcolor * ff;\n");
        }
    }
    snprintf(b + l, sizeof b - l, "  gl_FragColor = col;\n}\n");
    GLuint p = glCreateProgram();
    glAttachShader(p, compile(GL_VERTEX_SHADER, vs_src));
    glAttachShader(p, compile(GL_FRAGMENT_SHADER, b));
    glBindAttribLocation(p, 0, "a_pos"); glBindAttribLocation(p, 1, "a_col"); glBindAttribLocation(p, 2, "a_st");
    glBindAttribLocation(p, 3, "a_zw"); glBindAttribLocation(p, 4, "a_fog");
    glLinkProgram(p);
    GLint ok; glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { char log[2048]; glGetProgramInfoLog(p, sizeof log, NULL, log); fprintf(stderr, "specialized link failed %s\n%s\n", log, b); exit(2); }
    glUseProgram(p);
    glUniform1i(glGetUniformLocation(p, "u_tex"), 0);
    prog_compiles++;
    if (verbose) printf("specialized shader #%d texen=%d persp=%d blend-state atest=%d fog=%d\n", prog_compiles, k->texen, k->persp, k->atest, k->fog);
    return p;
}
static prog_info *get_program(void) {
    uint32_t fbz = fbi[SST_fbzMode >> 2] & 2u;
    uint32_t cp  = fbi[SST_fbzColorPath >> 2] & 0x0bffffffu;
    uint32_t am  = fbi[SST_alphaMode >> 2] & 0xfu;
    if ((am & 1u) == 0u || ((am >> 1) & 7u) == 7u) am = 0u;
    uint32_t fog = (fbi[SST_fogMode >> 2] & 1u) ? (fbi[SST_fogMode >> 2] & 0x27u) : 0u;
    uint32_t tm  = (cp & (1u << 27)) ? (tmu[SST_textureMode >> 2] & 0x3ffff000u) : 0u;
    if (last_prog_pi && cp == last_pk_cp && fbz == last_pk_fbz && am == last_pk_am &&
        fog == last_pk_fog && tm == last_pk_tm) {
        return last_prog_pi;
    }
    shader_key k; make_key(&k);
    uint64_t h = shader_key_hash(&k);
    for (int i = 0; i < n_progs; i++) {
        if (pkeys[i] == h) {
            last_prog_pi = &pcache[i];
            last_pk_cp = cp; last_pk_fbz = fbz; last_pk_am = am; last_pk_fog = fog; last_pk_tm = tm;
            return last_prog_pi;
        }
    }
    if (n_progs == MAX_PROGS) {
        glDeleteProgram(pcache[0].prog);
        memmove(pcache, pcache + 1, sizeof(prog_info) * (MAX_PROGS - 1));
        memmove(pkeys, pkeys + 1, sizeof(uint64_t) * (MAX_PROGS - 1));
        n_progs--;
        cur_pi = NULL;
        last_prog_pi = NULL;
    }
    prog_info *pi = &pcache[n_progs];
    memset(pi, 0, sizeof *pi);
    pi->prog = build_specialized(&k);
    pi->tex = glGetUniformLocation(pi->prog, "u_tex");
    pi->texsize = glGetUniformLocation(pi->prog, "u_texsize");
    pi->color0 = glGetUniformLocation(pi->prog, "u_color0");
    pi->color1 = glGetUniformLocation(pi->prog, "u_color1");
    pi->chromakey = glGetUniformLocation(pi->prog, "u_chromakey");
    pi->fogcolor = glGetUniformLocation(pi->prog, "u_fogcolor");
    pi->alpharef = glGetUniformLocation(pi->prog, "u_alpharef");
    pi->sendcfg = glGetUniformLocation(pi->prog, "u_sendcfg");
    pkeys[n_progs++] = h;
    last_prog_pi = pi;
    last_pk_cp = cp; last_pk_fbz = fbz; last_pk_am = am; last_pk_fog = fog; last_pk_tm = tm;
    return pi;
}



/* ---------------- dirty-tracked TMU0 texture cache ---------------- */
/* Phase 9 v5: SST-1 packed physical TMU layout + 256B page-exact dirty tracking + 2048-slot hash LRU cache */
#define TMU_PAGE_SHIFT 8
#define TMU_PAGE_COUNT (VSHM_TMU0_SIZE >> TMU_PAGE_SHIFT)
static uint32_t tmu_page_epoch[TMU_PAGE_COUNT];

typedef struct {
    uint32_t lod_off[9];
    int lod_w[9], lod_h[9];
    int lod_mem_w[9], lod_mem_h[9];
    int bpp_shift, aspect, swider, lododd, lodsplit, multibase;
} sst_tex_layout_t;

static sst_tex_layout_t cached_tex_layout;
static int tex_layout_dirty = 1;

static void sst_compute_tex_layout(sst_tex_layout_t *L) {
    uint32_t tm = tmu[SST_textureMode >> 2], tl = tmu[SST_tLOD >> 2];
    uint32_t fmt = (tm >> 8) & 0xfu;
    L->bpp_shift = (fmt >= 8) ? 1 : 0;
    L->aspect    = (int)((tl >> 21) & 3u);
    L->swider    = (int)((tl >> 20) & 1u);
    L->lododd    = (int)((tl >> 18) & 1u);
    L->lodsplit  = (int)((tl >> 19) & 1u);
    L->multibase = (int)((tl >> 24) & 1u);
    uint32_t offset = (tmu[SST_texBaseAddr >> 2] & 0x7ffffu) << 3;
    for (int l = 0; l <= 8; l++) {
        if (L->multibase) {
            if (l == 1)      offset = (tmu[SST_texBaseAddr_1   >> 2] & 0x7ffffu) << 3;
            else if (l == 2) offset = (tmu[SST_texBaseAddr_2   >> 2] & 0x7ffffu) << 3;
            else if (l == 3) offset = (tmu[SST_texBaseAddr_3_8 >> 2] & 0x7ffffu) << 3;
        }
        L->lod_off[l] = offset & (VSHM_TMU0_SIZE - 1);
        int wsh = 8 - l - (L->swider ? 0 : L->aspect);
        int hsh = 8 - l - (L->swider ? L->aspect : 0);
        int wl = (wsh > 0) ? (1 << wsh) : 1;
        int hl = (hsh > 0) ? (1 << hsh) : 1;
        /* SST-1 TMU hardware pads every LOD in RAM to at least 2x2 texels (matches GLIDE2X.OVL table) */
        int mem_w = (wl < 2) ? 2 : wl;
        int mem_h = (hl < 2) ? 2 : hl;
        L->lod_w[l] = wl;
        L->lod_h[l] = hl;
        L->lod_mem_w[l] = mem_w;
        L->lod_mem_h[l] = mem_h;
        if (!L->lodsplit || ((l & 1) == L->lododd))
            offset += (uint32_t)(mem_w * mem_h) << L->bpp_shift;
    }
}

static int sst_active_lod(uint32_t tl) {
    int lod = (int)((tl & 0x3fu) >> 2);
    int lodmax = (int)(((tl >> 6) & 0x3fu) >> 2);
    if (lod > 8) lod = 8;
    if (lodmax > 8) lodmax = 8;
    if (lod > lodmax) lod = lodmax;
    int lodsplit = (int)((tl >> 19) & 1u), lododd = (int)((tl >> 18) & 1u);
    if (lodsplit && ((lod & 1) != lododd)) lod = (lod < 8) ? (lod + 1) : (lod - 1);
    return lod;
}

static uint32_t tmu_epoch = 1;
static inline int tmu_range_dirty(uint32_t base, uint32_t len, uint32_t seen_epoch) {
    if (seen_epoch == tmu_epoch) return 0;
    uint32_t pages = ((base & ((1u << TMU_PAGE_SHIFT) - 1)) + len + (1u << TMU_PAGE_SHIFT) - 1) >> TMU_PAGE_SHIFT;
    uint32_t p0 = base >> TMU_PAGE_SHIFT;
    for (uint32_t i = 0; i < pages; i++) {
        if (tmu_page_epoch[(p0 + i) & (TMU_PAGE_COUNT - 1)] > seen_epoch) return 1;
    }
    return 0;
}

#define TEX_CACHE_N 2048
#define TEX_HASH_SZ 4096
typedef struct {
    int valid;
    uint32_t key[4];       /* fmt/ncc, (w<<16)|h, phys_base, pal_gen(if pal) */
    uint64_t chash0, chash1; /* 128-bit content hash of raw texels at active LOD */
    uint32_t phys_bytes;   /* active LOD byte length in TMU RAM */
    uint32_t seen_epoch;   /* global tmu_epoch at decode / last clean check */
    uint64_t last_used;    /* monotonic LRU clock */
    uint32_t last_swap;    /* n_swap when last bound */
    uint32_t sampler_bits; /* cached filter/wrap bits */
    GLuint tex;
    int tw, th;            /* S/T coordinate span (tex_w, tex_h) */
    int alloc_w, alloc_h;
    GLenum alloc_glfmt;
    int16_t lru_prev, lru_next;
    uint8_t in_thash;
    uint8_t in_chash;
} texcache_entry;

static texcache_entry tcache[TEX_CACHE_N];
static int16_t thash[TEX_HASH_SZ];
static int16_t chash_tab[TEX_HASH_SZ];
static int thash_inited = 0;
static int tcache_used = 0;
static int lru_head = -1, lru_tail = -1;
static uint64_t tex_lru_clock = 0;
static int cur_tex_slot = -1;
static uint32_t tex_cache_hits = 0, tex_cache_misses = 0, tex_revalidations = 0;
static uint32_t tex_content_rekeys = 0, tex_false_dirty_skips = 0, tex_subimage_reuses = 0;
static int last_bind_slot = -1;
static uint32_t last_bind_tm, last_bind_tl, last_bind_tb0, last_bind_tb1, last_bind_tb2, last_bind_tb3;
static uint32_t last_bind_pal, last_bind_epoch;

static void thash_ensure_init(void);
static void tex_cache_init(void) {
    for (int i = 0; i < TEX_CACHE_N; i++) {
        tcache[i].tex = 0;
        tcache[i].valid = 0;
        tcache[i].alloc_w = 0;
        tcache[i].alloc_h = 0;
        tcache[i].alloc_glfmt = 0;
        tcache[i].lru_prev = -1;
        tcache[i].lru_next = -1;
        tcache[i].in_thash = 0;
        tcache[i].in_chash = 0;
    }
    tcache_used = 0;
    lru_head = lru_tail = -1;
    last_bind_slot = -1;
    thash_inited = 0;
    thash_ensure_init();
}

static void decode_texture_into(texcache_entry *ent, int reuse_subimage, const sst_tex_layout_t *L, int lod);

static inline uint32_t tex_key_hash(uint32_t k0, uint32_t k1, uint32_t k2, uint32_t k3) {
    uint32_t h = k2 * 2654435761u ^ (k1 * 2246822519u) ^ (k0 * 3266489917u) ^ k3;
    return (h ^ (h >> 16)) & (TEX_HASH_SZ - 1);
}
static inline uint32_t tex_ckey_hash(uint32_t k0, uint32_t k1, uint64_t h0, uint64_t h1, uint32_t k3) {
    uint64_t h = h0 ^ (h1 * 0x9e3779b97f4a7c15ULL) ^ ((uint64_t)k0 << 32) ^ ((uint64_t)k1 * 2246822519ULL) ^ (uint64_t)k3;
    h ^= h >> 33;
    return (uint32_t)(h ^ (h >> 16)) & (TEX_HASH_SZ - 1);
}
static void thash_ensure_init(void) {
    if (!thash_inited) {
        for (int i = 0; i < TEX_HASH_SZ; i++) { thash[i] = -1; chash_tab[i] = -1; }
        thash_inited = 1;
    }
}
static inline int thash_lookup(uint32_t k0, uint32_t k1, uint32_t k2, uint32_t k3) {
    uint32_t h = tex_key_hash(k0, k1, k2, k3);
    for (uint32_t i = 0; i < TEX_HASH_SZ; i++) {
        int s = thash[(h + i) & (TEX_HASH_SZ - 1)];
        if (s < 0) return -1;
        if (tcache[s].valid && tcache[s].key[0] == k0 && tcache[s].key[1] == k1 &&
            tcache[s].key[2] == k2 && tcache[s].key[3] == k3) return s;
    }
    return -1;
}
static inline void thash_insert(int s) {
    uint32_t h = tex_key_hash(tcache[s].key[0], tcache[s].key[1], tcache[s].key[2], tcache[s].key[3]);
    while (thash[h] >= 0) h = (h + 1u) & (TEX_HASH_SZ - 1);
    thash[h] = (int16_t)s;
    tcache[s].in_thash = 1;
}
static void thash_remove_slot(int target) {
    if (!tcache[target].in_thash) return;
    const uint32_t mask = TEX_HASH_SZ - 1;
    uint32_t hole = tex_key_hash(tcache[target].key[0], tcache[target].key[1],
                                 tcache[target].key[2], tcache[target].key[3]);
    for (uint32_t i = 0; i < TEX_HASH_SZ; i++) {
        int s = thash[hole];
        if (s < 0) { tcache[target].in_thash = 0; return; }
        if (s == target) break;
        hole = (hole + 1u) & mask;
    }
    if (thash[hole] != target) { tcache[target].in_thash = 0; return; }
    uint32_t j = hole;
    for (;;) {
        j = (j + 1u) & mask;
        int ns = thash[j];
        if (ns < 0) { thash[hole] = -1; tcache[target].in_thash = 0; return; }
        uint32_t ideal = tex_key_hash(tcache[ns].key[0], tcache[ns].key[1],
                                      tcache[ns].key[2], tcache[ns].key[3]);
        if (((j - ideal) & mask) >= ((j - hole) & mask)) {
            thash[hole] = (int16_t)ns;
            hole = j;
        }
    }
}
static inline void chash_insert(int s) {
    uint32_t h = tex_ckey_hash(tcache[s].key[0], tcache[s].key[1],
                               tcache[s].chash0, tcache[s].chash1, tcache[s].key[3]);
    while (chash_tab[h] >= 0) h = (h + 1u) & (TEX_HASH_SZ - 1);
    chash_tab[h] = (int16_t)s;
    tcache[s].in_chash = 1;
}
static void chash_remove_slot(int target) {
    if (!tcache[target].in_chash) return;
    const uint32_t mask = TEX_HASH_SZ - 1;
    uint32_t hole = tex_ckey_hash(tcache[target].key[0], tcache[target].key[1],
                                  tcache[target].chash0, tcache[target].chash1, tcache[target].key[3]);
    for (uint32_t i = 0; i < TEX_HASH_SZ; i++) {
        int s = chash_tab[hole];
        if (s < 0) { tcache[target].in_chash = 0; return; }
        if (s == target) break;
        hole = (hole + 1u) & mask;
    }
    if (chash_tab[hole] != target) { tcache[target].in_chash = 0; return; }
    uint32_t j = hole;
    for (;;) {
        j = (j + 1u) & mask;
        int ns = chash_tab[j];
        if (ns < 0) { chash_tab[hole] = -1; tcache[target].in_chash = 0; return; }
        uint32_t ideal = tex_ckey_hash(tcache[ns].key[0], tcache[ns].key[1],
                                       tcache[ns].chash0, tcache[ns].chash1, tcache[ns].key[3]);
        if (((j - ideal) & mask) >= ((j - hole) & mask)) {
            chash_tab[hole] = (int16_t)ns;
            hole = j;
        }
    }
}
/* Find a valid cache entry with identical (k0, k1, chash0, chash1, k3) that is either
 * detached (in_thash == 0) or whose old TMU address has since been overwritten (dirty).
 * Re-keying such an entry avoids decode + GL upload when circular TMU allocators (Blood 3dfx)
 * evict a tile from 2 MB TMU RAM and re-download it later (at the same or a new phys_base). */
static int chash_lookup_reusable(uint32_t k0, uint32_t k1, uint64_t h0, uint64_t h1, uint32_t k3, int exclude_slot) {
    uint32_t h = tex_ckey_hash(k0, k1, h0, h1, k3);
    for (uint32_t i = 0; i < TEX_HASH_SZ; i++) {
        int s = chash_tab[(h + i) & (TEX_HASH_SZ - 1)];
        if (s < 0) return -1;
        if (s == exclude_slot || !tcache[s].valid) continue;
        if (tcache[s].key[0] == k0 && tcache[s].key[1] == k1 &&
            tcache[s].key[3] == k3 && tcache[s].chash0 == h0 && tcache[s].chash1 == h1) {
            if (!tcache[s].in_thash ||
                tmu_range_dirty(tcache[s].key[2], tcache[s].phys_bytes, tcache[s].seen_epoch))
                return s;
        }
    }
    return -1;
}
static void tex_content_hash128(const sst_tex_layout_t *L, int lod, uint64_t *out0, uint64_t *out1) {
    int w = L->lod_w[lod], h = L->lod_h[lod];
    uint32_t base = L->lod_off[lod];
    uint32_t row_bytes = (uint32_t)L->lod_mem_w[lod] << L->bpp_shift;
    uint32_t valid_bytes = (uint32_t)w << L->bpp_shift;
    int contig = ((uint64_t)base + (uint64_t)h * row_bytes <= (uint64_t)VSHM_TMU0_SIZE);
    uint64_t h0 = 0xcbf29ce484222325ULL ^ ((uint64_t)w << 32) ^ (uint64_t)h;
    uint64_t h1 = 0x9e3779b97f4a7c15ULL ^ ((uint64_t)L->bpp_shift << 16);
    if (__builtin_expect(contig && row_bytes == valid_bytes, 1)) {
        const uint8_t *p = tmu_phys + base;
        size_t len = (size_t)h * valid_bytes;
        size_t i = 0;
        for (; i + 16 <= len; i += 16) {
            uint64_t w0, w1;
            memcpy(&w0, p + i, 8);
            memcpy(&w1, p + i + 8, 8);
            h0 = (h0 ^ w0) * 0x100000001b3ULL;
            h1 = (h1 ^ w1) * 0xbf58476d1ce4e5b9ULL;
        }
        for (; i + 8 <= len; i += 8) {
            uint64_t w0;
            memcpy(&w0, p + i, 8);
            h0 = (h0 ^ w0) * 0x100000001b3ULL;
        }
        for (; i < len; i++) {
            h1 = (h1 ^ p[i]) * 0x100000001b3ULL;
        }
    } else {
        for (int t = 0; t < h; t++) {
            uint32_t row_off = base + (uint32_t)t * row_bytes;
            for (uint32_t s = 0; s < valid_bytes; s++) {
                uint8_t b = tmu_phys[(row_off + s) & (VSHM_TMU0_SIZE - 1)];
                h0 = (h0 ^ b) * 0x100000001b3ULL;
                h1 = (h1 ^ (uint64_t)b) * 0xbf58476d1ce4e5b9ULL;
            }
        }
    }
    h0 ^= h0 >> 33; h0 *= 0xff51afd7ed558ccdULL; h0 ^= h0 >> 33;
    h1 ^= h1 >> 30; h1 *= 0xbf58476d1ce4e5b9ULL; h1 ^= h1 >> 27;
    *out0 = h0 ^ (h1 >> 17);
    *out1 = h1 ^ (h0 << 13);
}
static inline void lru_unlink(int s) {
    int p = tcache[s].lru_prev, nx = tcache[s].lru_next;
    if (p >= 0) tcache[p].lru_next = (int16_t)nx;
    else if (lru_head == s) lru_head = nx;
    if (nx >= 0) tcache[nx].lru_prev = (int16_t)p;
    else if (lru_tail == s) lru_tail = p;
    tcache[s].lru_prev = -1;
    tcache[s].lru_next = -1;
}
static inline void lru_push_front(int s) {
    tcache[s].lru_prev = -1;
    tcache[s].lru_next = (int16_t)lru_head;
    if (lru_head >= 0) tcache[lru_head].lru_prev = (int16_t)s;
    else lru_tail = s;
    lru_head = s;
}
static inline void lru_push_back(int s) {
    tcache[s].lru_next = -1;
    tcache[s].lru_prev = (int16_t)lru_tail;
    if (lru_tail >= 0) tcache[lru_tail].lru_next = (int16_t)s;
    else lru_head = s;
    lru_tail = s;
}
static inline void lru_touch(int s) {
    if (s == lru_head) return;
    if (tcache[s].lru_prev >= 0 || tcache[s].lru_next >= 0 || lru_tail == s)
        lru_unlink(s);
    lru_push_front(s);
}
static int tex_pick_victim_lru(int want_w, int want_h, GLenum want_glfmt) {
    if (tcache_used < TEX_CACHE_N) {
        int s = tcache_used++;
        tcache[s].lru_prev = -1;
        tcache[s].lru_next = -1;
        return s;
    }
    int lru_match = -1;
    int lru_diff_swap = -1;
    int cur = lru_tail;
    for (int steps = 0; cur >= 0 && steps < 64; steps++, cur = tcache[cur].lru_prev) {
        if (!tcache[cur].valid) return cur;
        if (tcache[cur].last_swap != n_swap) {
            if (lru_diff_swap < 0) lru_diff_swap = cur;
            if (tcache[cur].alloc_w == want_w && tcache[cur].alloc_h == want_h &&
                tcache[cur].alloc_glfmt == want_glfmt) {
                lru_match = cur;
                break;
            }
        }
    }
    if (lru_match >= 0) return lru_match;
    if (lru_diff_swap >= 0) return lru_diff_swap;
    return (lru_tail >= 0) ? lru_tail : 0;
}

static int texture_bind_cached(void) {
    thash_ensure_init();
    uint32_t tm = tmu[SST_textureMode >> 2], tl = tmu[SST_tLOD >> 2];
    uint32_t fmt = (tm >> 8) & 0xfu;
    int uses_pal = (fmt == 1 || fmt == 5 || fmt == 6 || fmt == 9 || fmt == 14);
    uint32_t k3 = uses_pal ? active_pal_key(fmt, (int)((tm >> 5) & 1u)) : 0u;
    uint32_t tb0 = tmu[SST_texBaseAddr >> 2];
    uint32_t tb1 = tmu[SST_texBaseAddr_1 >> 2];
    uint32_t tb2 = tmu[SST_texBaseAddr_2 >> 2];
    uint32_t tb3 = tmu[SST_texBaseAddr_3_8 >> 2];

    if (__builtin_expect(cur_tex_slot >= 0 && cur_tex_slot == last_bind_slot &&
                         tcache[cur_tex_slot].valid &&
                         tm == last_bind_tm && tl == last_bind_tl &&
                         tb0 == last_bind_tb0 && k3 == last_bind_pal &&
                         last_bind_epoch == tmu_epoch &&
                         (!(tl & (1u << 24)) || (tb1 == last_bind_tb1 && tb2 == last_bind_tb2 && tb3 == last_bind_tb3)), 1)) {
        tex_cache_hits++;
        tcache[cur_tex_slot].last_used = ++tex_lru_clock;
        tcache[cur_tex_slot].last_swap = n_swap;
        lru_touch(cur_tex_slot);
        tex_w = tcache[cur_tex_slot].tw;
        tex_h = tcache[cur_tex_slot].th;
        return cur_tex_slot;
    }

    if (tex_layout_dirty) {
        sst_compute_tex_layout(&cached_tex_layout);
        tex_layout_dirty = 0;
    }
    const sst_tex_layout_t *L = &cached_tex_layout;
    int lod = sst_active_lod(tl);
    uint32_t phys_base = L->lod_off[lod];
    uint32_t phys_bytes = (uint32_t)(L->lod_mem_w[lod] * L->lod_mem_h[lod]) << L->bpp_shift;
    uint32_t k0 = (tm & ((0xfu << 8) | 0x20u)) | ((uint32_t)L->aspect << 16) | ((uint32_t)L->swider << 18);
    uint32_t k1 = ((uint32_t)L->lod_w[lod] << 16) | (uint32_t)L->lod_h[lod];
    uint32_t k2 = phys_base;
    uint32_t samp = tm & (0x6u | 0xc0u);

    int slot = thash_lookup(k0, k1, k2, k3);
    if (slot >= 0 && !tmu_range_dirty(phys_base, phys_bytes, tcache[slot].seen_epoch)) {
        tcache[slot].seen_epoch = tmu_epoch;
        tex_cache_hits++;
    } else {
        uint64_t h0, h1;
        tex_content_hash128(L, lod, &h0, &h1);
        if (slot >= 0 && tcache[slot].chash0 == h0 && tcache[slot].chash1 == h1) {
            /* False-dirty page (adjacent texture in same 256B page or identical re-upload) */
            tcache[slot].seen_epoch = tmu_epoch;
            tex_cache_hits++;
            tex_false_dirty_skips++;
        } else {
            /* If an old texture occupied phys_base in thash, detach it from thash rather than
             * destroying its decoded GL texture so it remains reusable via chash_tab if the
             * guest's 2 MB circular TMU allocator re-downloads it later! */
            int prev_at_addr = slot;
            if (prev_at_addr >= 0) {
                thash_remove_slot(prev_at_addr);
            }
            int cs = chash_lookup_reusable(k0, k1, h0, h1, k3, prev_at_addr);
            if (cs >= 0) {
                /* Circular TMU re-key: exact same (fmt, dims, content, pal) back in TMU RAM */
                if (tcache[cs].in_thash) thash_remove_slot(cs);
                tcache[cs].key[2] = k2;
                tcache[cs].phys_bytes = phys_bytes;
                tcache[cs].seen_epoch = tmu_epoch;
                thash_insert(cs);
                slot = cs;
                tex_cache_hits++;
                tex_content_rekeys++;
            } else {
                int reuse_sub = 0;
                GLenum want_glfmt = (fmt == 10u) ? GL_RGB : GL_RGBA;
                slot = tex_pick_victim_lru(L->lod_w[lod], L->lod_h[lod], want_glfmt);
                if (tcache[slot].valid) {
                    if (tcache[slot].in_thash) thash_remove_slot(slot);
                    if (tcache[slot].in_chash) chash_remove_slot(slot);
                    reuse_sub = (tcache[slot].last_swap != n_swap);
                }
                if (prev_at_addr >= 0) tex_revalidations++;
                else tex_cache_misses++;
                if (!tcache[slot].tex) glGenTextures(1, &tcache[slot].tex);
                glBindTexture(GL_TEXTURE_2D, tcache[slot].tex);
                cur_tex_slot = slot;
                decode_texture_into(&tcache[slot], reuse_sub, L, lod);
                tcache[slot].valid = 1;
                tcache[slot].key[0] = k0; tcache[slot].key[1] = k1;
                tcache[slot].key[2] = k2; tcache[slot].key[3] = k3;
                tcache[slot].chash0 = h0; tcache[slot].chash1 = h1;
                tcache[slot].phys_bytes = phys_bytes;
                tcache[slot].seen_epoch = tmu_epoch;
                tcache[slot].sampler_bits = ~samp;
                thash_insert(slot);
                chash_insert(slot);
            }
        }
    }
    if (cur_tex_slot != slot) { glBindTexture(GL_TEXTURE_2D, tcache[slot].tex); cur_tex_slot = slot; }
    if (tcache[slot].sampler_bits != samp) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, ((samp >> 2) & 1) ? GL_LINEAR : GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, ((samp >> 1) & 1) ? GL_LINEAR : GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (samp & 0x40u) ? GL_CLAMP_TO_EDGE : GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (samp & 0x80u) ? GL_CLAMP_TO_EDGE : GL_REPEAT);
        tcache[slot].sampler_bits = samp;
    }
    tcache[slot].last_used = ++tex_lru_clock;
    tcache[slot].last_swap = n_swap;
    lru_touch(slot);
    tex_w = tcache[slot].tw; tex_h = tcache[slot].th;
    last_bind_slot = slot;
    last_bind_tm = tm; last_bind_tl = tl;
    last_bind_tb0 = tb0; last_bind_tb1 = tb1; last_bind_tb2 = tb2; last_bind_tb3 = tb3;
    last_bind_pal = k3; last_bind_epoch = tmu_epoch;
    return slot;
}
/* ---------------- triangle batching ---------------- */
#define BATCH_MAX_TRIS 2048
static float batch[BATCH_MAX_TRIS * 3 * VF];
static int batch_tris = 0;
static uint32_t n_batches = 0, n_draws = 0;
static int batch_state_pending = 0;
static double now_ms(void);
static double prof_flush_ms = 0.0;
static void flush_pending(void) {
    if (batch_tris) {
        double tf0 = now_ms();
        if (batch_state_pending) { apply_triangle_state(); batch_state_pending = 0; }
        flush_batch();
        prof_flush_ms += (now_ms() - tf0);
    }
}

static void flush_batch(void) {
    if (!batch_tris) return;
    uint32_t nv = (uint32_t)batch_tris * 3u;
    size_t bytes = (size_t)nv * VF * sizeof(float);
    if (use_vbo_ring) {
        size_t off_bytes = (size_t)vbo_vtx_off * VF * sizeof(float);
        if (!vbo_ring_inited || off_bytes + bytes > VBO_RING_BYTES) {
            glBindBuffer(GL_ARRAY_BUFFER, vbo);
            glBufferData(GL_ARRAY_BUFFER, VBO_RING_BYTES, NULL, GL_STREAM_DRAW);
            vbo_vtx_off = 0;
            off_bytes = 0;
            vbo_ring_inited = 1;
            vbo_attribs_bound = 0;
        }
        if (!vbo_attribs_bound) {
            glBindBuffer(GL_ARRAY_BUFFER, vbo);
            glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, VF * 4, (void *)0);
            glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, VF * 4, (void *)(4 * 4));
            glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, VF * 4, (void *)(8 * 4));
            glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, VF * 4, (void *)(10 * 4));
            glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, VF * 4, (void *)(12 * 4));
            vbo_attribs_bound = 1;
        }
        void *ptr = pfn_map_buffer_range(GL_ARRAY_BUFFER, (GLintptr)off_bytes, (GLsizeiptr)bytes,
                                         GL_MAP_WRITE_BIT_EXT | GL_MAP_UNSYNCHRONIZED_BIT_EXT);
        if (ptr) {
            memcpy(ptr, batch, bytes);
            pfn_unmap_buffer(GL_ARRAY_BUFFER);
            glDrawArrays(GL_TRIANGLES, (GLint)vbo_vtx_off, (GLsizei)nv);
            vbo_vtx_off += nv;
            n_batches++;
            batch_tris = 0;
            return;
        }
    }
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, bytes, batch, GL_STREAM_DRAW);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, VF * 4, (void *)0);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, VF * 4, (void *)(4 * 4));
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, VF * 4, (void *)(8 * 4));
    glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, VF * 4, (void *)(10 * 4));
    glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, VF * 4, (void *)(12 * 4));
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)nv);
    vbo_attribs_bound = 0;
    n_batches++;
    batch_tris = 0;
}



static uint8_t pal[256][4];
static uint8_t pal_argb[256][4];
static uint8_t ncc_lut[2][256][4];
static uint32_t ncc_regs[24];
static int ncc_dirty[2] = {1, 1};
static int pal_hash_dirty = 1, pal_argb_hash_dirty = 1, pal_argb_decode_dirty = 1, ncc_hash_dirty[2] = {1, 1};
static uint32_t pal_hash_val = 0, pal_argb_hash_val = 0, ncc_hash_val[2] = {0, 0};

static void ensure_pal_argb(void) {
    if (!pal_argb_decode_dirty && !pal_argb_hash_dirty) return;
    static const uint8_t u6[64] = {
        0,4,8,12,16,20,24,28,32,36,40,44,48,52,56,60,
        64,68,72,76,80,85,89,93,97,101,105,109,113,117,121,125,
        129,133,137,141,145,149,153,157,161,165,170,174,178,182,186,190,
        194,198,202,206,210,214,218,222,226,230,234,238,242,246,250,255
    };
    for (int i = 0; i < 256; i++) {
        uint32_t d = ((uint32_t)pal[i][0] << 16) | ((uint32_t)pal[i][1] << 8) | (uint32_t)pal[i][2];
        pal_argb[i][3] = u6[(d >> 18) & 0x3fu];
        pal_argb[i][0] = u6[(d >> 12) & 0x3fu];
        pal_argb[i][1] = u6[(d >> 6)  & 0x3fu];
        pal_argb[i][2] = u6[d & 0x3fu];
    }
    pal_argb_decode_dirty = 0;
}

static uint32_t fnv1a32(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h1 = 1469598103934665603ULL, h2 = 0x9e3779b97f4a7c15ULL;
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        uint64_t w0, w1;
        memcpy(&w0, p + i, 8);
        memcpy(&w1, p + i + 8, 8);
        h1 = (h1 ^ w0) * 1099511628211ULL;
        h2 = (h2 ^ w1) * 0xbf58476d1ce4e5b9ULL;
    }
    uint64_t h = h1 ^ (h2 >> 17) ^ (h2 << 13);
    for (; i < len; i++) { h ^= p[i]; h *= 1099511628211ULL; }
    return (uint32_t)(h ^ (h >> 32));
}
static uint32_t active_pal_key(uint32_t fmt, int which) {
    if (fmt == 1 || fmt == 9) {
        int w = which & 1;
        if (ncc_hash_dirty[w]) {
            ncc_hash_val[w] = fnv1a32(&ncc_regs[12 * w], 12 * sizeof(uint32_t));
            ncc_hash_dirty[w] = 0;
        }
        return ncc_hash_val[w];
    }
    if (fmt == 6) {
        if (pal_argb_hash_dirty || pal_argb_decode_dirty) {
            ensure_pal_argb();
            pal_argb_hash_val = fnv1a32(pal_argb, sizeof pal_argb);
            pal_argb_hash_dirty = 0;
        }
        return pal_argb_hash_val;
    }
    if (pal_hash_dirty) {
        pal_hash_val = fnv1a32(pal, sizeof pal);
        pal_hash_dirty = 0;
    }
    return pal_hash_val;
}
static int lfb_dirty = 0;
static int lfb_x0 = 640, lfb_y0 = 480, lfb_x1 = 0, lfb_y1 = 0;
static uint8_t lfb_gen[1024 * 1024];
static uint8_t lfb_row_gen[1024];
static uint16_t lfb_row_x0[1024], lfb_row_x1[1024];
static uint32_t lfb_rgb565_lut[65536];
static int lfb_rgb565_lut_ready = 0;
static uint8_t cur_lfb_gen = 1;
static uint32_t lfb_written_px = 0;
static uint32_t lfb_fast565_hits = 0, lfb_sparse_hits = 0;
static void lfb_mark_dirty(uint32_t off, uint32_t o);
static void lfb_composite(void);
static inline void lfb_reset_dirty(void) {
    lfb_dirty = 0;
    lfb_x0 = W; lfb_y0 = H; lfb_x1 = 0; lfb_y1 = 0;
    lfb_written_px = 0;
    cur_lfb_gen++;
    if (cur_lfb_gen == 0) {
        memset(lfb_gen, 0, sizeof lfb_gen);
        memset(lfb_row_gen, 0, sizeof lfb_row_gen);
        cur_lfb_gen = 1;
    }
}

static int sext9(int v) { v &= 0x1ff; return (v & 0x100) ? v - 0x200 : v; }
static void compute_ncc(int which) {
    const uint32_t *regs = &ncc_regs[12 * which];
    const uint8_t *ybase = (const uint8_t *)regs;
    for (int index = 0; index < 256; index++) {
        int y = ybase[(index >> 4) & 0xf];
        uint32_t ii = regs[4 + ((index >> 2) & 3)];
        uint32_t q = regs[8 + (index & 3)];
        int r = y + sext9((int)(ii >> 18)) + sext9((int)(q >> 18));
        int g = y + sext9((int)(ii >> 9)) + sext9((int)(q >> 9));
        int b = y + sext9((int)ii) + sext9((int)q);
        if (r < 0) r = 0;
        if (r > 255) r = 255;
        if (g < 0) g = 0;
        if (g > 255) g = 255;
        if (b < 0) b = 0;
        if (b > 255) b = 255;
        ncc_lut[which][index][0] = (uint8_t)r;
        ncc_lut[which][index][1] = (uint8_t)g;
        ncc_lut[which][index][2] = (uint8_t)b;
        ncc_lut[which][index][3] = 255;
    }
    ncc_dirty[which] = 0;
}
static inline uint32_t pal_pack_word(uint32_t data) {
    /* data[23:0] = R8:G8:B8 -> little-endian RGBA8888 = R | (G<<8) | (B<<16) | 0xff000000 */
    return ((data >> 16) & 0xffu) | (data & 0x0000ff00u) | ((data & 0xffu) << 16) | 0xff000000u;
}
static void ncc_write(uint32_t byteoff, uint32_t data) {
    uint32_t regindex = (byteoff - 0x324) >> 2;
    if (regindex >= 24) return;
    if ((data & 0x80000000u) && regindex >= 4 && regindex < 12) {
        int index = (int)(((data >> 24) & 0x7fu) << 1) | (int)(regindex & 1u);
        uint32_t want = pal_pack_word(data);
        uint32_t cur;
        memcpy(&cur, pal[index], 4);
        if (cur == want) return;
        if (batch_tris && ((fbi[SST_fbzColorPath >> 2] >> 27) & 1u)) {
            uint32_t fmt = (tmu[SST_textureMode >> 2] >> 8) & 0xfu;
            if (fmt == 5u || fmt == 6u || fmt == 14u) flush_pending();
        }
        memcpy(pal[index], &want, 4);
        pal_hash_dirty = 1;
        pal_argb_hash_dirty = 1;
        pal_argb_decode_dirty = 1;
        tex_dirty = 1;
        return;
    }
    if (ncc_regs[regindex] != data) {
        if (batch_tris && ((fbi[SST_fbzColorPath >> 2] >> 27) & 1u)) {
            uint32_t fmt = (tmu[SST_textureMode >> 2] >> 8) & 0xfu;
            if (fmt == 1u || fmt == 9u) flush_pending();
        }
        ncc_regs[regindex] = data;
        ncc_dirty[regindex / 12] = 1;
        ncc_hash_dirty[regindex / 12] = 1;
        tex_dirty = 1;
    }
}
/* ---------------- texture decode ---------------- */
static uint32_t tex_uploads = 0;
static void decode_texture_into(texcache_entry *ent, int reuse_subimage, const sst_tex_layout_t *L, int lod) {
    uint32_t tm = tmu[SST_textureMode >> 2];
    uint32_t fmt = (tm >> 8) & 0xfu;
    int w = L->lod_w[lod], h = L->lod_h[lod];
    uint32_t base = L->lod_off[lod];
    uint32_t row_bytes = (uint32_t)L->lod_mem_w[lod] << L->bpp_shift;
    static uint8_t rgba[256 * 256 * 4];
    int contig = ((uint64_t)base + (uint64_t)h * row_bytes <= (uint64_t)VSHM_TMU0_SIZE);

    if (fmt == 10u) {
        const void *src_ptr;
        if (contig && row_bytes == (uint32_t)w * 2u) {
            src_ptr = tmu_phys + base;
        } else {
            uint16_t *dst16 = (uint16_t *)rgba;
            for (int t = 0; t < h; t++) {
                uint32_t row_off = base + (uint32_t)t * row_bytes;
                for (int s = 0; s < w; s++) {
                    uint32_t p = (row_off + (uint32_t)s * 2u) & (VSHM_TMU0_SIZE - 1);
                    dst16[t * w + s] = (uint16_t)(tmu_phys[p] | (tmu_phys[(p + 1) & (VSHM_TMU0_SIZE - 1)] << 8));
                }
            }
            src_ptr = dst16;
        }
        if (ent && reuse_subimage && ent->alloc_w == w && ent->alloc_h == h && ent->alloc_glfmt == GL_RGB) {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, src_ptr);
            tex_subimage_reuses++;
        } else {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, src_ptr);
            if (ent) { ent->alloc_w = w; ent->alloc_h = h; ent->alloc_glfmt = GL_RGB; }
        }
        tex_w = L->swider ? 256 : (256 >> L->aspect);
        tex_h = L->swider ? (256 >> L->aspect) : 256;
        if (ent) { ent->tw = tex_w; ent->th = tex_h; }
        tex_dirty = 0; tex_uploads++;
        return;
    }

    if (L->bpp_shift == 0) {
        int which = (tm >> 5) & 1;
        if (fmt == 1 && ncc_dirty[which]) compute_ncc(which);
        if (fmt == 6) ensure_pal_argb();
        if (contig && (fmt == 1 || fmt == 5 || fmt == 6)) {
            uint32_t lut32[256];
            const void *src_lut = (fmt == 5) ? (const void *)pal : (fmt == 6) ? (const void *)pal_argb : (const void *)ncc_lut[which];
            memcpy(lut32, src_lut, sizeof lut32);
            for (int t = 0; t < h; t++) {
                const uint8_t *src = tmu_phys + base + (uint32_t)t * row_bytes;
                uint32_t *dst = (uint32_t *)&rgba[t * w * 4];
                int s = 0;
                for (; s + 4 <= w; s += 4) {
                    dst[s]     = lut32[src[s]];
                    dst[s + 1] = lut32[src[s + 1]];
                    dst[s + 2] = lut32[src[s + 2]];
                    dst[s + 3] = lut32[src[s + 3]];
                }
                for (; s < w; s++) dst[s] = lut32[src[s]];
            }
        } else {
            for (int t = 0; t < h; t++) {
                uint32_t row_off = base + (uint32_t)t * row_bytes;
                uint8_t *o = &rgba[t * w * 4];
                for (int s = 0; s < w; s++, o += 4) {
                    uint8_t v = tmu_phys[(row_off + (uint32_t)s) & (VSHM_TMU0_SIZE - 1)];
                    if (fmt == 1)      { memcpy(o, ncc_lut[which][v], 4); }
                    else if (fmt == 5) { memcpy(o, pal[v], 4); }
                    else if (fmt == 6) { memcpy(o, pal_argb[v], 4); }
                    else if (fmt == 2 || fmt == 3) { o[0] = o[1] = o[2] = o[3] = v; }
                    else if (fmt == 4) { uint8_t i = (uint8_t)((v & 0xf) * 17); o[0] = o[1] = o[2] = i; o[3] = (uint8_t)((v >> 4) * 17); }
                    else if (fmt == 0) { uint8_t r3 = (v >> 5) & 7, g3 = (v >> 2) & 7, b2 = v & 3; o[0] = (r3 << 5) | (r3 << 2) | (r3 >> 1); o[1] = (g3 << 5) | (g3 << 2) | (g3 >> 1); o[2] = (b2 << 6) | (b2 << 4) | (b2 << 2) | b2; o[3] = 255; }
                    else               { o[0] = o[1] = o[2] = v; o[3] = 255; }
                }
            }
        }
    } else {
        int which = (tm >> 5) & 1;
        if (fmt == 9 && ncc_dirty[which]) compute_ncc(which);
        if (contig && fmt == 14u) {
            uint32_t lut_rgb[256];
            for (int i = 0; i < 256; i++) {
                uint32_t p32;
                memcpy(&p32, pal[i], 4);
                lut_rgb[i] = p32 & 0x00ffffffu;
            }
            for (int t = 0; t < h; t++) {
                const uint8_t *src = tmu_phys + base + (uint32_t)t * row_bytes;
                uint32_t *dst = (uint32_t *)&rgba[t * w * 4];
                int s = 0;
                for (; s + 4 <= w; s += 4) {
                    uint32_t p01, p23;
                    memcpy(&p01, src + s * 2, 4);
                    memcpy(&p23, src + s * 2 + 4, 4);
                    dst[s]     = lut_rgb[p01 & 0xffu]         | ((p01 & 0xff00u) << 16);
                    dst[s + 1] = lut_rgb[(p01 >> 16) & 0xffu] | (p01 & 0xff000000u);
                    dst[s + 2] = lut_rgb[p23 & 0xffu]         | ((p23 & 0xff00u) << 16);
                    dst[s + 3] = lut_rgb[(p23 >> 16) & 0xffu] | (p23 & 0xff000000u);
                }
                for (; s < w; s++) {
                    uint16_t v; memcpy(&v, src + s * 2, 2);
                    dst[s] = lut_rgb[v & 0xffu] | ((uint32_t)(v >> 8) << 24);
                }
            }
        } else if (contig && fmt == 11u) {
            for (int t = 0; t < h; t++) {
                const uint8_t *src = tmu_phys + base + (uint32_t)t * row_bytes;
                uint32_t *dst = (uint32_t *)&rgba[t * w * 4];
                for (int s = 0; s < w; s++) {
                    uint16_t v; memcpy(&v, src + s * 2, 2);
                    uint32_t r5 = (v >> 10) & 31u, g5 = (v >> 5) & 31u, b5 = v & 31u;
                    dst[s] = ((r5 << 3) | (r5 >> 2)) | (((g5 << 3) | (g5 >> 2)) << 8) |
                             (((b5 << 3) | (b5 >> 2)) << 16) | ((v & 0x8000u) ? 0xff000000u : 0u);
                }
            }
        } else if (contig && fmt == 12u) {
            for (int t = 0; t < h; t++) {
                const uint8_t *src = tmu_phys + base + (uint32_t)t * row_bytes;
                uint32_t *dst = (uint32_t *)&rgba[t * w * 4];
                for (int s = 0; s < w; s++) {
                    uint16_t v; memcpy(&v, src + s * 2, 2);
                    uint32_t r = ((v >> 8) & 15u) * 17u;
                    uint32_t g = ((v >> 4) & 15u) * 17u;
                    uint32_t b = (v & 15u) * 17u;
                    uint32_t a = ((v >> 12) & 15u) * 17u;
                    dst[s] = r | (g << 8) | (b << 16) | (a << 24);
                }
            }
        } else {
            for (int t = 0; t < h; t++) {
                uint32_t row_off = base + (uint32_t)t * row_bytes;
                uint8_t *o = &rgba[t * w * 4];
                for (int s = 0; s < w; s++, o += 4) {
                    uint32_t p = (row_off + (uint32_t)s * 2u) & (VSHM_TMU0_SIZE - 1);
                    uint16_t v = (uint16_t)(tmu_phys[p] | (tmu_phys[(p + 1) & (VSHM_TMU0_SIZE - 1)] << 8));
                    if (fmt == 11) {
                        uint32_t r5 = (v >> 10) & 31, g5 = (v >> 5) & 31, b5 = v & 31;
                        o[0] = (uint8_t)((r5 << 3) | (r5 >> 2));
                        o[1] = (uint8_t)((g5 << 3) | (g5 >> 2));
                        o[2] = (uint8_t)((b5 << 3) | (b5 >> 2));
                        o[3] = (v & 0x8000) ? 255 : 0;
                    } else if (fmt == 12) {
                        o[0] = (uint8_t)(((v >> 8) & 15) * 17);
                        o[1] = (uint8_t)(((v >> 4) & 15) * 17);
                        o[2] = (uint8_t)((v & 15) * 17);
                        o[3] = (uint8_t)(((v >> 12) & 15) * 17);
                    } else if (fmt == 8) {
                        uint8_t c = (uint8_t)(v & 0xff), r3 = (c >> 5) & 7, g3 = (c >> 2) & 7, b2 = c & 3;
                        o[0] = (r3 << 5) | (r3 << 2) | (r3 >> 1);
                        o[1] = (g3 << 5) | (g3 << 2) | (g3 >> 1);
                        o[2] = (b2 << 6) | (b2 << 4) | (b2 << 2) | b2;
                        o[3] = (uint8_t)(v >> 8);
                    } else if (fmt == 9) {
                        uint8_t idx = (uint8_t)(v & 0xff);
                        o[0] = ncc_lut[which][idx][0]; o[1] = ncc_lut[which][idx][1]; o[2] = ncc_lut[which][idx][2];
                        o[3] = (uint8_t)(v >> 8);
                    } else if (fmt == 13) {
                        uint8_t i = (uint8_t)(v & 0xff);
                        o[0] = o[1] = o[2] = i; o[3] = (uint8_t)(v >> 8);
                    } else if (fmt == 14) {
                        uint8_t i = (uint8_t)(v & 0xff);
                        o[0] = pal[i][0]; o[1] = pal[i][1]; o[2] = pal[i][2]; o[3] = (uint8_t)(v >> 8);
                    } else {
                        uint32_t r5 = (v >> 11) & 31, g6 = (v >> 5) & 63, b5 = v & 31;
                        o[0] = (uint8_t)((r5 << 3) | (r5 >> 2));
                        o[1] = (uint8_t)((g6 << 2) | (g6 >> 4));
                        o[2] = (uint8_t)((b5 << 3) | (b5 >> 2));
                        o[3] = 255;
                    }
                }
            }
        }
    }
    if (ent && reuse_subimage && ent->alloc_w == w && ent->alloc_h == h && ent->alloc_glfmt == GL_RGBA) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        tex_subimage_reuses++;
    } else {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        if (ent) { ent->alloc_w = w; ent->alloc_h = h; ent->alloc_glfmt = GL_RGBA; }
    }
    tex_w = L->swider ? 256 : (256 >> L->aspect);
    tex_h = L->swider ? (256 >> L->aspect) : 256;
    if (ent) { ent->tw = tex_w; ent->th = tex_h; }
    tex_dirty = 0; tex_uploads++;
}
static void decode_texture(void) {
    uint32_t tm = tmu[SST_textureMode >> 2], tl = tmu[SST_tLOD >> 2];
    sst_tex_layout_t L;
    sst_compute_tex_layout(&L);
    decode_texture_into(NULL, 0, &L, sst_active_lod(tl));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, ((tm >> 2) & 1) ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, ((tm >> 1) & 1) ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (tm & 0x40) ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (tm & 0x80) ? GL_CLAMP_TO_EDGE : GL_REPEAT);
}

/* ---------------- state application ---------------- */
static int origin_bottom(void) { return (fbi[SST_fbzMode >> 2] >> 17) & 1; }
static void apply_clip(void) {
    uint32_t fbz = fbi[SST_fbzMode >> 2];
    if (!(fbz & 1)) { glDisable(GL_SCISSOR_TEST); return; }
    uint32_t lr = fbi[SST_clipLeftRight >> 2], lh = fbi[SST_clipLowYHighY >> 2];
    int left = (lr >> 16) & 0x3ff, right = lr & 0x3ff, top = (lh >> 16) & 0x3ff, bot = lh & 0x3ff;
    if (right > W) right = W;
    if (bot > H) bot = H;
    if (right < left) right = left;
    if (bot < top) bot = top;
    int y = origin_bottom() ? top : (H - bot);
    glEnable(GL_SCISSOR_TEST);
    glScissor(left, y, right - left, bot - top);
}
static GLenum cmp_func(uint32_t f) {
    static const GLenum m[8] = { GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS };
    return m[f & 7];
}
static GLenum blend_src(uint32_t f) {
    switch (f & 15) {
    case 0: return GL_ZERO; case 1: return GL_SRC_ALPHA; case 2: return GL_DST_COLOR; case 3: return GL_DST_ALPHA;
    case 4: return GL_ONE; case 5: return GL_ONE_MINUS_SRC_ALPHA; case 6: return GL_ONE_MINUS_DST_COLOR; case 7: return GL_ONE_MINUS_DST_ALPHA;
    case 15: return GL_SRC_ALPHA_SATURATE; default: return GL_ZERO; }
}
static GLenum blend_dst(uint32_t f) {
    switch (f & 15) {
    case 0: return GL_ZERO; case 1: return GL_SRC_ALPHA; case 2: return GL_SRC_COLOR; case 3: return GL_DST_ALPHA;
    case 4: return GL_ONE; case 5: return GL_ONE_MINUS_SRC_ALPHA; case 6: return GL_ONE_MINUS_SRC_COLOR; case 7: return GL_ONE_MINUS_DST_ALPHA;
    default: return GL_ZERO; }
}
static void col4(uint32_t c, float *o) { o[0] = ((c >> 16) & 255) / 255.f; o[1] = ((c >> 8) & 255) / 255.f; o[2] = (c & 255) / 255.f; o[3] = (c >> 24) / 255.f; }

/* trexInit1 bit 18: TMU outputs its configuration strap word instead of a texel (Glide getTmuConfigData) */
static void set_sendcfg(GLint loc) {
    uint32_t cfg = VOODOO_TMU_CONFIG;
    int on = (tmu[SST_trexInit1 >> 2] >> 18) & 1;
    glUniform4f(loc, on ? 1.f : 0.f, ((cfg >> 16) & 255) / 255.f, ((cfg >> 8) & 255) / 255.f, (cfg & 255) / 255.f);
}
static int gl_state_valid = 0;
static uint32_t gl_last_fbz = 0, gl_last_am = 0, gl_last_za = 0;
static uint32_t gl_last_clr = 0, gl_last_cy = 0;

static void apply_triangle_state(void) {
    uint32_t fbz = fbi[SST_fbzMode >> 2], cp = fbi[SST_fbzColorPath >> 2], am = fbi[SST_alphaMode >> 2];
    uint32_t fog = fbi[SST_fogMode >> 2], tm = tmu[SST_textureMode >> 2];
    uint32_t za = fbi[SST_zaColor >> 2];
    uint32_t clr = fbi[SST_clipLeftRight >> 2], cy = fbi[SST_clipLowYHighY >> 2];
    uint32_t clip_bits = (fbz & 1u) ? (fbz & (1u | (1u << 17))) : 0u;
    uint32_t last_clip_bits = (gl_last_fbz & 1u) ? (gl_last_fbz & (1u | (1u << 17))) : 0u;
    if (!gl_state_valid || clip_bits != last_clip_bits || ((fbz & 1u) && (clr != gl_last_clr || cy != gl_last_cy))) {
        apply_clip();
        gl_last_clr = clr;
        gl_last_cy = cy;
    }
    if (!gl_state_valid || ((fbz ^ gl_last_fbz) & 0x000506f0u) || (((fbz >> 16) & 1) && (za != gl_last_za))) {
        int depth_en = (fbz >> 4) & 1;
        if (depth_en) { glEnable(GL_DEPTH_TEST); glDepthFunc(cmp_func(fbz >> 5)); } else glDisable(GL_DEPTH_TEST);
        glDepthMask(((fbz >> 10) & 1) ? GL_TRUE : GL_FALSE);
        if ((fbz >> 16) & 1) {
            int16_t bias = (int16_t)(za & 0xffffu);
            glEnable(GL_POLYGON_OFFSET_FILL);
            glPolygonOffset(0.0f, (float)bias);
        } else {
            glDisable(GL_POLYGON_OFFSET_FILL);
        }
        GLboolean rgbw = ((fbz >> 9) & 1) ? GL_TRUE : GL_FALSE;
        GLboolean aw = ((fbz >> 18) & 1) ? GL_TRUE : GL_FALSE;
        glColorMask(rgbw, rgbw, rgbw, aw);
        gl_last_za = za;
    }
    gl_last_fbz = fbz;
    uint32_t blend_eff = (am & 0x10u) ? (am & 0x00ffff10u) : 0u;
    uint32_t last_blend_eff = (gl_last_am & 0x10u) ? (gl_last_am & 0x00ffff10u) : 0u;
    if (!gl_state_valid || blend_eff != last_blend_eff) {
        if (am & 0x10u) {
            glEnable(GL_BLEND);
            glBlendFuncSeparate(blend_src(am >> 8), blend_dst(am >> 12), blend_src(am >> 16), blend_dst(am >> 20));
        } else glDisable(GL_BLEND);
        gl_last_am = am;
    }
    if (!gl_state_valid) vbo_attribs_bound = 0;
    gl_state_valid = 1;
    int texen = (cp >> 27) & 1;
    if (texen) {
        if (opt_cache) texture_bind_cached();
        else if (tex_dirty) { glBindTexture(GL_TEXTURE_2D, tex_obj); decode_texture(); }
    }
    float c[4];
    if (opt_spec) {
        prog_info *pi = get_program();
        if (cur_pi != pi) { glUseProgram(pi->prog); cur_pi = pi; }
        int uv = pi->u_valid;
        if (texen && pi->texsize >= 0 && (!uv || pi->u_tw != tex_w || pi->u_th != tex_h)) {
            glUniform2f(pi->texsize, (float)tex_w, (float)tex_h);
            pi->u_tw = tex_w; pi->u_th = tex_h;
        }
        uint32_t sc = (tmu[SST_trexInit1 >> 2] >> 18) & 1u;
        if (pi->sendcfg >= 0 && (!uv || pi->u_sc != sc)) {
            set_sendcfg(pi->sendcfg);
            pi->u_sc = sc;
        }
        uint32_t c0 = fbi[SST_color0 >> 2];
        if (pi->color0 >= 0 && (!uv || pi->u_c0 != c0)) {
            col4(c0, c); glUniform4fv(pi->color0, 1, c);
            pi->u_c0 = c0;
        }
        uint32_t c1 = fbi[SST_color1 >> 2];
        if (pi->color1 >= 0 && (!uv || pi->u_c1 != c1)) {
            col4(c1, c); glUniform4fv(pi->color1, 1, c);
            pi->u_c1 = c1;
        }
        uint32_t ck = fbi[SST_chromaKey >> 2];
        if (pi->chromakey >= 0 && (!uv || pi->u_ck != ck)) {
            col4(ck, c); glUniform3f(pi->chromakey, c[0], c[1], c[2]);
            pi->u_ck = ck;
        }
        uint32_t fg = fbi[SST_fogColor >> 2];
        if (pi->fogcolor >= 0 && (!uv || pi->u_fg != fg)) {
            col4(fg, c); glUniform3f(pi->fogcolor, c[0], c[1], c[2]);
            pi->u_fg = fg;
        }
        uint32_t ar = am >> 24;
        if (pi->alpharef >= 0 && (!uv || pi->u_ar != ar)) {
            glUniform1f(pi->alpharef, (float)ar);
            pi->u_ar = ar;
        }
        pi->u_valid = 1;
        return;
    }
    /* Phase 5G: lfb_composite() leaves lfb_prog bound; the uber-shader path must rebind prog even if no specialized program was ever used */
    if (cur_pi || !opt_spec) { glUseProgram(prog); cur_pi = NULL; }
    glUniform1i(u_mode, 0);
    glUniform1i(u_texen, texen);
    glUniform1i(u_persp, tm & 1);
    glUniform2f(u_texsize, (float)tex_w, (float)tex_h);
    set_sendcfg(u_sendcfg);
    col4(fbi[SST_color0 >> 2], c); glUniform4fv(u_color0, 1, c);
    col4(fbi[SST_color1 >> 2], c); glUniform4fv(u_color1, 1, c);
    col4(fbi[SST_chromaKey >> 2], c); glUniform3f(u_chromakey, c[0], c[1], c[2]);
    glUniform1i(u_chroma, (fbz >> 1) & 1);
    col4(fbi[SST_fogColor >> 2], c); glUniform3f(u_fogcolor, c[0], c[1], c[2]);
    int fogu = (fog & 1) | (((fog >> 1) & 1) << 1) | (((fog >> 2) & 1) << 2) | (((fog >> 5) & 1) << 3);
    glUniform1i(u_fog, fogu);
    if (am & 1) glUniform2f(u_atest, (float)((am >> 1) & 7), (float)(am >> 24)); else glUniform2f(u_atest, -1.f, 0.f);
    glUniform4f(u_cp, (float)(cp & 3), ((cp >> 7) & 1) ? 2.f : (float)((cp >> 4) & 1), (float)((cp >> 8) & 1), (float)((cp >> 9) & 1));
    glUniform4f(u_cp2, (float)((cp >> 10) & 7), (float)((cp >> 13) & 1), (float)((cp >> 14) & 3), (float)((cp >> 16) & 1));
    glUniform4f(u_cpa, (float)((cp >> 2) & 3), (float)((cp >> 5) & 3), (float)((cp >> 17) & 1), (float)((cp >> 18) & 1));
    glUniform4f(u_cpa2, (float)((cp >> 19) & 7), (float)((cp >> 22) & 1), (float)((cp >> 23) & 3), (float)((cp >> 25) & 1));
    glUniform4f(u_tm, 0.f, 0.f, (float)((tm >> 12) & 1), (float)((tm >> 13) & 1));
    glUniform4f(u_tm2, (float)((tm >> 14) & 7), (float)((tm >> 17) & 1), (float)((tm >> 18) & 3), (float)((tm >> 20) & 1));
    glUniform4f(u_tma, 0.f, 0.f, (float)((tm >> 21) & 1), (float)((tm >> 22) & 1));
    glUniform4f(u_tma2, (float)((tm >> 23) & 7), (float)((tm >> 26) & 1), (float)((tm >> 27) & 3), (float)((tm >> 29) & 1));
}

static inline float read_fbi_param(uint32_t byteoff, int bits, float inv_scale) {
    (void)bits; (void)inv_scale;
    return fbi_flt[byteoff >> 2];
}
static inline float read_tmu_param(uint32_t byteoff, float inv_scale) {
    (void)inv_scale;
    return tmu_flt[byteoff >> 2];
}

typedef struct {
    float x, y;
    float r, g, b, a;
    float z, fbi_w, tmu_w, s, t;
} tri_vtx_t;

static inline float *alloc_gl_tri(void) {
    if (__builtin_expect(opt_batch, 1)) {
        if (__builtin_expect(batch_tris == BATCH_MAX_TRIS, 0)) flush_pending();
        if (batch_tris == 0) batch_state_pending = 1;
        return &batch[batch_tris * 3 * VF];
    }
    return NULL;
}

static __attribute__((noinline)) void draw_single_tri_unbatched(const float v[3 * VF]) {
    apply_triangle_state();
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, 3 * VF * sizeof(float), v, GL_STREAM_DRAW);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, VF * 4, (void *)0);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, VF * 4, (void *)(4 * 4));
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, VF * 4, (void *)(8 * 4));
    glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, VF * 4, (void *)(10 * 4));
    glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, VF * 4, (void *)(12 * 4));
    glDrawArrays(GL_TRIANGLES, 0, 3);
    n_draws++;
}

static inline void finish_gl_tri(const float v[3 * VF]) {
    if (__builtin_expect(opt_batch, 1)) {
        batch_tris++;
    } else {
        draw_single_tri_unbatched(v);
    }
}

static inline __attribute__((always_inline)) void emit_gl_vtx(float *o,
                               float x, float y, float r, float g, float b, float a,
                               float z, float fbi_w, float tmu_w, float s, float t,
                               float max_oow, float inv_w2, float inv_h2, float fh,
                               int ob, int wbuf, int depth_active, int persp, int fog_en, int zalpha,
                               int need_rgb, int need_a) {
    const float inv_255 = 1.0f / 255.0f;
    const float inv_65535 = 1.0f / 65535.0f;
    float yy = ob ? y : (fh - y);
    float ndc_x = x * inv_w2 - 1.0f;
    float ndc_y = yy * inv_h2 - 1.0f;
    float z_norm, ndc_z;
    if (wbuf) {
        float w_clamped = fbi_w;
        if (w_clamped < 0.0f) w_clamped = 0.0f;
        if (w_clamped > 2.0f) w_clamped = 2.0f;
        z_norm = 1.0f - 0.5f * w_clamped;
    } else {
        float zc = z;
        if (zc < 0.0f) zc = 0.0f;
        if (zc > 65535.0f) zc = 65535.0f;
        z_norm = zc * inv_65535;
    }
    if (!depth_active) {
        /* When depth test and depth write are both disabled (e.g. Descent II painter's
         * algorithm), keep clip-space z dead center (0.0) so gl_Position.z = +/-w_clip
         * cannot trigger Mali-400 near/far clip-plane rejection under 1-ULP rounding. */
        ndc_z = 0.0f;
    } else {
        ndc_z = z_norm * 2.0f - 1.0f;
        /* Keep strictly inside (-1, +1) so ndc_z * w_clip never grazes +/- w_clip. */
        if (ndc_z < -0.9999f) ndc_z = -0.9999f;
        if (ndc_z >  0.9999f) ndc_z =  0.9999f;
    }
    if (persp) {
        float inv_tmu_w = 1.0f / tmu_w;
        float w_clip = max_oow * inv_tmu_w;
        if (w_clip < 1.0f) w_clip = 1.0f;
        if (w_clip > 65536.0f) w_clip = 65536.0f;
        o[0] = ndc_x * w_clip;
        o[1] = ndc_y * w_clip;
        o[2] = ndc_z * w_clip;
        o[3] = w_clip;
        o[8] = s * inv_tmu_w;
        o[9] = t * inv_tmu_w;
    } else {
        o[0] = ndc_x;
        o[1] = ndc_y;
        o[2] = ndc_z;
        o[3] = 1.0f;
        o[8] = s;
        o[9] = t;
    }
    if (need_rgb) {
        o[4] = r * inv_255;
        o[5] = g * inv_255;
        o[6] = b * inv_255;
    } else {
        o[4] = 0.0f; o[5] = 0.0f; o[6] = 0.0f;
    }
    float fa = need_a ? (a * inv_255) : 0.0f;
    o[7] = fa;
    o[10] = z_norm;
    o[11] = fbi_w;
    if (fog_en) {
        if (zalpha == 0) {
            int32_t wreg = fast_lrintf_i32(fbi_w * 1073741824.0f);
            o[12] = fog_table_factor(wreg);
        } else if (zalpha == 2) {
            o[12] = z_norm;
        } else {
            o[12] = fa;
        }
    } else {
        o[12] = fa;
    }
}

static __attribute__((noinline)) void draw_triangle_slow(
    const tri_vtx_t in_poly[3],
    int ob, int wbuf, int depth_active, int persp, int fog_en, int zalpha, int need_rgb, int need_a,
    float inv_w2, float inv_h2, float fh) {
    tri_vtx_t poly[6];
    int n_poly = 3;
    poly[0] = in_poly[0]; poly[1] = in_poly[1]; poly[2] = in_poly[2];
    if (persp) {
        const float wmin = 1e-6f;
        if ((poly[0].tmu_w < wmin) || (poly[1].tmu_w < wmin) || (poly[2].tmu_w < wmin)) {
            tri_vtx_t out[6];
            int n_out = 0;
            for (int i = 0; i < n_poly; i++) {
                const tri_vtx_t *a = &poly[i];
                const tri_vtx_t *b = &poly[(i + 1) % n_poly];
                int in_a = (a->tmu_w >= wmin);
                int in_b = (b->tmu_w >= wmin);
                if (in_a) out[n_out++] = *a;
                if (in_a != in_b) {
                    float frac = (wmin - a->tmu_w) / (b->tmu_w - a->tmu_w);
                    tri_vtx_t c;
                    c.x = a->x + frac * (b->x - a->x);
                    c.y = a->y + frac * (b->y - a->y);
                    c.r = a->r + frac * (b->r - a->r);
                    c.g = a->g + frac * (b->g - a->g);
                    c.b = a->b + frac * (b->b - a->b);
                    c.a = a->a + frac * (b->a - a->a);
                    c.z = a->z + frac * (b->z - a->z);
                    c.fbi_w = a->fbi_w + frac * (b->fbi_w - a->fbi_w);
                    c.tmu_w = wmin;
                    c.s = a->s + frac * (b->s - a->s);
                    c.t = a->t + frac * (b->t - a->t);
                    out[n_out++] = c;
                }
            }
            if (n_out < 3) { n_tri++; return; }
            memcpy(poly, out, (size_t)n_out * sizeof(tri_vtx_t));
            n_poly = n_out;
        }
    }
    float max_oow = 1.0f;
    if (persp) {
        max_oow = poly[0].tmu_w;
        for (int i = 1; i < n_poly; i++) if (poly[i].tmu_w > max_oow) max_oow = poly[i].tmu_w;
        if (max_oow < 1e-6f) max_oow = 1e-6f;
    }
    for (int t = 1; t < n_poly - 1; t++) {
        const tri_vtx_t *tv[3] = { &poly[0], &poly[t], &poly[t + 1] };
        float v_stack[3 * VF];
        float *dst_v = alloc_gl_tri();
        if (!dst_v) dst_v = v_stack;
        for (int i = 0; i < 3; i++) {
            const tri_vtx_t *p = tv[i];
            emit_gl_vtx(&dst_v[i * VF], p->x, p->y, p->r, p->g, p->b, p->a,
                        p->z, p->fbi_w, p->tmu_w, p->s, p->t,
                        max_oow, inv_w2, inv_h2, fh, ob, wbuf, depth_active, persp, fog_en, zalpha, need_rgb, need_a);
        }
        finish_gl_tri(dst_v);
    }
    n_tri++;
}

/* vertex attribute layout: pos4 col4 st2 zw2 fog1 = 13 floats */
static void draw_triangle(int flt) {
    (void)flt;
    if (__builtin_expect(lfb_dirty, 0)) lfb_composite();
    uint32_t cp = fbi[SST_fbzColorPath >> 2];
    uint32_t fbz_tri = fbi[SST_fbzMode >> 2];
    uint32_t tm = tmu[SST_textureMode >> 2];
    uint32_t fm = fbi[SST_fogMode >> 2];
    int texen = (cp >> 27) & 1;
    int persp = texen && (tm & 1);
    int wbuf = (fbz_tri >> 3) & 1;
    int depth_active = ((fbz_tri >> 4) & 1) | ((fbz_tri >> 10) & 1);
    int ob = (fbz_tri >> 17) & 1;
    int cpa_loc = (cp >> 5) & 3;
    const float inv_w2 = cached_inv_w2;
    const float inv_h2 = cached_inv_h2;
    const float fh = (float)H;
    const int fog_en = (fm & 1);
    const int zalpha = (fm >> 3) & 3;
    const int need_z = (depth_active && !wbuf) || cpa_loc == 2 || (fog_en && zalpha == 2);
    const int need_fbi_w = (depth_active && wbuf) || cpa_loc == 3 || (fog_en && zalpha == 0);
    const int need_rgb = ((cp & 3u) == 0u) || (((cp >> 4) & 1u) == 0u) || (((cp >> 7) & 1u) != 0u);
    const int need_a = (((cp >> 2) & 3u) == 0u) || (cpa_loc == 0) || (fog_en && zalpha != 0 && zalpha != 2);

    float ax  = fbi_flt[SST_vertexAx >> 2];
    float ay  = fbi_flt[SST_vertexAy >> 2];
    float vx1 = fbi_flt[SST_vertexBx >> 2];
    float vy1 = fbi_flt[SST_vertexBy >> 2];
    float vx2 = fbi_flt[SST_vertexCx >> 2];
    float vy2 = fbi_flt[SST_vertexCy >> 2];
    float dx1 = vx1 - ax, dy1 = vy1 - ay;
    float dx2 = vx2 - ax, dy2 = vy2 - ay;

    float r0 = 0.0f, g0 = 0.0f, b0 = 0.0f, a0 = 0.0f;
    float r1 = 0.0f, g1 = 0.0f, b1 = 0.0f, a1 = 0.0f;
    float r2 = 0.0f, g2 = 0.0f, b2 = 0.0f, a2 = 0.0f;
    if (need_rgb) {
        r0 = fbi_flt[SST_startR >> 2];
        g0 = fbi_flt[SST_startG >> 2];
        b0 = fbi_flt[SST_startB >> 2];
        float dRdx = fbi_flt[SST_dRdX >> 2],       dRdy = fbi_flt[SST_dRdY >> 2];
        float dGdx = fbi_flt[(SST_dRdX + 4) >> 2], dGdy = fbi_flt[(SST_dRdY + 4) >> 2];
        float dBdx = fbi_flt[(SST_dRdX + 8) >> 2], dBdy = fbi_flt[(SST_dRdY + 8) >> 2];
        r1 = r0 + dRdx * dx1 + dRdy * dy1; r2 = r0 + dRdx * dx2 + dRdy * dy2;
        g1 = g0 + dGdx * dx1 + dGdy * dy1; g2 = g0 + dGdx * dx2 + dGdy * dy2;
        b1 = b0 + dBdx * dx1 + dBdy * dy1; b2 = b0 + dBdx * dx2 + dBdy * dy2;
    }
    if (need_a) {
        a0 = fbi_flt[SST_startA >> 2];
        float dAdx = fbi_flt[(SST_dRdX + 16) >> 2], dAdy = fbi_flt[(SST_dRdY + 16) >> 2];
        a1 = a0 + dAdx * dx1 + dAdy * dy1;
        a2 = a0 + dAdx * dx2 + dAdy * dy2;
    }
    float z0 = 0.0f, z1 = 0.0f, z2 = 0.0f;
    if (need_z) {
        z0 = fbi_flt[SST_startZ >> 2];
        float dZdx = fbi_flt[SST_dZdX >> 2], dZdy = fbi_flt[SST_dZdY >> 2];
        z1 = z0 + dZdx * dx1 + dZdy * dy1;
        z2 = z0 + dZdx * dx2 + dZdy * dy2;
    }
    float fw0 = 0.0f, fw1 = 0.0f, fw2 = 0.0f;
    if (need_fbi_w) {
        fw0 = fbi_flt[SST_startW >> 2];
        float dWdx = fbi_flt[SST_dWdX >> 2], dWdy = fbi_flt[SST_dWdY >> 2];
        fw1 = fw0 + dWdx * dx1 + dWdy * dy1;
        fw2 = fw0 + dWdx * dx2 + dWdy * dy2;
    }
    float s0 = 0.0f, t0 = 0.0f, s1 = 0.0f, t1 = 0.0f, s2 = 0.0f, t2 = 0.0f;
    float tw0 = 1.0f, tw1 = 1.0f, tw2 = 1.0f;
    if (texen) {
        s0 = tmu_flt[SST_startS >> 2];
        t0 = tmu_flt[SST_startT >> 2];
        float dSdx = tmu_flt[SST_dSdX >> 2], dSdy = tmu_flt[SST_dSdY >> 2];
        float dTdx = tmu_flt[SST_dTdX >> 2], dTdy = tmu_flt[SST_dTdY >> 2];
        s1 = s0 + dSdx * dx1 + dSdy * dy1; s2 = s0 + dSdx * dx2 + dSdy * dy2;
        t1 = t0 + dTdx * dx1 + dTdy * dy1; t2 = t0 + dTdx * dx2 + dTdy * dy2;
        if (persp) {
            tw0 = tmu_flt[SST_startW >> 2];
            float tdWdx = tmu_flt[SST_dWdX >> 2], tdWdy = tmu_flt[SST_dWdY >> 2];
            tw1 = tw0 + tdWdx * dx1 + tdWdy * dy1;
            tw2 = tw0 + tdWdx * dx2 + tdWdy * dy2;
        }
    }

    const float wmin = 1e-6f;
    int need_clip = persp && ((tw0 < wmin) || (tw1 < wmin) || (tw2 < wmin));
    if (__builtin_expect(!need_clip && opt_batch, 1)) {
        float max_oow = 1.0f;
        if (persp) {
            max_oow = tw0;
            if (tw1 > max_oow) max_oow = tw1;
            if (tw2 > max_oow) max_oow = tw2;
        }
        float *dst_v = alloc_gl_tri();
        emit_gl_vtx(&dst_v[0],      ax,  ay,  r0, g0, b0, a0, z0, fw0, tw0, s0, t0,
                    max_oow, inv_w2, inv_h2, fh, ob, wbuf, depth_active, persp, fog_en, zalpha, need_rgb, need_a);
        emit_gl_vtx(&dst_v[VF],     vx1, vy1, r1, g1, b1, a1, z1, fw1, tw1, s1, t1,
                    max_oow, inv_w2, inv_h2, fh, ob, wbuf, depth_active, persp, fog_en, zalpha, need_rgb, need_a);
        emit_gl_vtx(&dst_v[2 * VF], vx2, vy2, r2, g2, b2, a2, z2, fw2, tw2, s2, t2,
                    max_oow, inv_w2, inv_h2, fh, ob, wbuf, depth_active, persp, fog_en, zalpha, need_rgb, need_a);
        batch_tris++;
        n_tri++;
    } else {
        tri_vtx_t poly[3] = {
            { ax,  ay,  r0, g0, b0, a0, z0, fw0, tw0, s0, t0 },
            { vx1, vy1, r1, g1, b1, a1, z1, fw1, tw1, s1, t1 },
            { vx2, vy2, r2, g2, b2, a2, z2, fw2, tw2, s2, t2 }
        };
        draw_triangle_slow(poly, ob, wbuf, depth_active, persp, fog_en, zalpha, need_rgb, need_a, inv_w2, inv_h2, fh);
    }
    if (__builtin_expect(verbose, 0))
        printf("tri%s A(%.2f,%.2f) B(%.2f,%.2f) C(%.2f,%.2f)\n", flt ? "F" : "", ax/16.0, ay/16.0, vx1/16.0, vy1/16.0, vx2/16.0, vy2/16.0);
}

static void lfb_sync_mark(int x0, int y0, int x1, int y1);
static void fastfill(void) {
    flush_pending();
    if (lfb_dirty) lfb_composite();
    gl_state_valid = 0;
    uint32_t fbz = fbi[SST_fbzMode >> 2];
    apply_clip();
    float c[4]; col4(fbi[SST_color1 >> 2], c);
    uint32_t za = fbi[SST_zaColor >> 2];
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    GLbitfield m = 0;
    if ((fbz >> 9) & 1) { glClearColor(c[0], c[1], c[2], ((za >> 24) & 255) / 255.f); m |= GL_COLOR_BUFFER_BIT; }
    if ((fbz >> 10) & 1) { glClearDepthf((za & 0xffff) / 65535.f); m |= GL_DEPTH_BUFFER_BIT; }
    if (m) glClear(m);
    if ((fbz >> 9) & 1) lfb_sync_mark(0, 0, W, H);
    n_fill++;
}

/* ---------------- PNG (stored deflate) ---------------- */
static uint32_t crc_tab[256]; static int crc_init = 0;
static uint32_t crc32b(uint32_t c, const uint8_t *p, size_t n) {
    if (!crc_init) { for (uint32_t i = 0; i < 256; i++) { uint32_t x = i; for (int k = 0; k < 8; k++) x = (x & 1) ? 0xedb88320u ^ (x >> 1) : x >> 1; crc_tab[i] = x; } crc_init = 1; }
    c ^= 0xffffffffu; for (size_t i = 0; i < n; i++) c = crc_tab[(c ^ p[i]) & 255] ^ (c >> 8); return c ^ 0xffffffffu;
}
static void be32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static void chunk(FILE *f, const char *t, const uint8_t *d, uint32_t n) {
    uint8_t b[4]; be32(b, n); fwrite(b, 1, 4, f); fwrite(t, 1, 4, f); if (n) fwrite(d, 1, n, f);
    uint32_t c = crc32b(0, (const uint8_t *)t, 4); if (n) c = crc32b(c, d, n); be32(b, c); fwrite(b, 1, 4, f);
}
static uint8_t *readback = NULL;
static double readback_png(const char *path) {
    struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0);
    if (!readback) readback = malloc((size_t)W * H * 4);
    glFinish();
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, readback);
    if (path) {
        size_t raw_n = (size_t)H * (1 + W * 3);
        uint8_t *raw = malloc(raw_n);
        for (int y = 0; y < H; y++) {
            uint8_t *dst = raw + (size_t)y * (1 + W * 3); dst[0] = 0;
            const uint8_t *src = readback + (size_t)(H - 1 - y) * W * 4;
            for (int x = 0; x < W; x++) { dst[1 + x * 3] = src[x * 4]; dst[2 + x * 3] = src[x * 4 + 1]; dst[3 + x * 3] = src[x * 4 + 2]; }
        }
        /* zlib stream with stored blocks */
        size_t nblk = (raw_n + 65534) / 65535;
        size_t zn = 2 + raw_n + 5 * nblk + 4;
        uint8_t *z = malloc(zn); size_t zp = 0;
        z[zp++] = 0x78; z[zp++] = 0x01;
        size_t off = 0;
        while (off < raw_n) {
            size_t n = raw_n - off; if (n > 65535) n = 65535;
            z[zp++] = (off + n >= raw_n) ? 1 : 0; z[zp++] = n & 255; z[zp++] = n >> 8; z[zp++] = ~n & 255; z[zp++] = (~n >> 8) & 255;
            memcpy(z + zp, raw + off, n); zp += n; off += n;
        }
        uint32_t a = 1, b = 0; for (size_t i = 0; i < raw_n; i++) { a = (a + raw[i]) % 65521; b = (b + a) % 65521; }
        be32(z + zp, (b << 16) | a); zp += 4;
        FILE *f = fopen(path, "wb");
        if (f) {
            fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
            uint8_t ih[13]; be32(ih, W); be32(ih + 4, H); ih[8] = 8; ih[9] = 2; ih[10] = ih[11] = ih[12] = 0;
            chunk(f, "IHDR", ih, 13); chunk(f, "IDAT", z, (uint32_t)zp); chunk(f, "IEND", NULL, 0); fclose(f);
        } else perror(path);
        free(raw); free(z);
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    return (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
}

/* ---------------- command processing ---------------- */

/* Device memory (/dev/mem O_SYNC) faults on unaligned/vector accesses used by libc memset/memcpy.
 * Use aligned 32-bit volatile accesses for anything inside the shared slice. */
static void dev_zero32(void *dst, size_t n) {
    volatile uint32_t *d = (volatile uint32_t *)dst;
    for (size_t i = 0; i < n / 4; i++) d[i] = 0;
}
static __attribute__((unused)) void dev_copy_from(void *dst, const volatile void *src, size_t n) {
    uint8_t *d = dst; const volatile uint8_t *s = src;
    uintptr_t a = (uintptr_t)s;
    while (n && (a & 3)) { *d++ = *s++; a++; n--; }
    while (n >= 4) { uint32_t w = *(const volatile uint32_t *)s; memcpy(d, &w, 4); d += 4; s += 4; n -= 4; }
    while (n) { *d++ = *s++; n--; }
}
static void dev_copy_to(volatile void *dst, const void *src, size_t n) {
    volatile uint8_t *d = dst; const uint8_t *s = src;
    uintptr_t a = (uintptr_t)d;
    while (n && (a & 3)) { *d++ = *s++; a++; n--; }
    while (n >= 4) { uint32_t w; memcpy(&w, s, 4); *(volatile uint32_t *)d = w; d += 4; s += 4; n -= 4; }
    while (n) { *d++ = *s++; n--; }
}
static __attribute__((unused)) uint32_t dev_rd32(const volatile void *src) {
    uintptr_t a = (uintptr_t)src;
    if ((a & 3) == 0) return *(const volatile uint32_t *)src;
    uint32_t base = *(const volatile uint32_t *)(a & ~(uintptr_t)3);
    uint32_t next = *(const volatile uint32_t *)((a & ~(uintptr_t)3) + 4);
    unsigned sh = (a & 3) * 8;
    return (base >> sh) | (next << (32 - sh));
}

static vshm_hdr_t *hdr;
static const char *png_path = NULL;
static int swap_seen_in_pass = 0;
static int live_mode = 0, live_shown = -1, live_force = -1, fbi0_seen = 0, drm_presented = 0;
static int mgl_active;
static volatile sig_atomic_t live_stop = 0;
static void live_sig(int s) { (void)s; live_stop = 1; }
static uint32_t hist_reg[1024], hist_lfb = 0, hist_tex = 0, hist_other = 0, live_logged = 0;
static FILE *live_log = NULL;
static void live_visibility(void) {
    if (!use_drm) return;
    /* Never raise plane 37 alpha before drm_scanout_present() replaces saved_fb
     * (MiSTer menu) with a rendered scanout buffer. Once fbiInit0 has been seen,
     * follow real SST-1 passthrough control (fbiInit0 bit 0) so switching back
     * to VGA/SVGA/FMV drops plane 37 alpha to 0 and reveals VID1 live VGA. */
    int want;
    if (live_force >= 0) {
        want = live_force;
    } else if (!drm_presented) {
        want = 0;
    } else if (fbi0_seen) {
        want = (hdr->voodoo_active || mgl_active) ? 1 : 0;
    } else {
        want = (mgl_active || n_swap > 0 || n_tri > 0) ? 1 : 0;
    }
    if (want != live_shown) {
        drm_scanout_set_alpha(want ? 65535 : 0);
        live_shown = want;
        printf("live: plane37 alpha=%d (voodoo_active=%u fbiInit0=0x%08x presented=%d)\n", want ? 65535 : 0, hdr->voodoo_active, hdr->fbiInit[0], drm_presented);
        fflush(stdout);
    }
}
static void live_count(const vshm_entry_t *e) {
    uint32_t o = e->offset & 0xFFFFFF;
    if (o < SST_LFB_BASE) hist_reg[(o >> 2) & 0x3ff]++;
    else if (o < SST_TEX_BASE) hist_lfb++;
    else if (o < 0x1000000) hist_tex++;
    else hist_other++;
    if (live_log && live_logged < 500) { fprintf(live_log, "%u %06x %08x\n", live_logged, o, e->value); live_logged++; if (live_logged == 500) fflush(live_log); }
}
static int is_param_reg(uint32_t byteoff) {
    /* vertex / iterated-parameter registers and the triangle commands do not change pipeline state */
    if (byteoff >= SST_vertexAx && byteoff <= SST_dWdY) return 1;
    if (byteoff >= SST_fvertexAx && byteoff <= SST_fdWdY) return 1;
    if (byteoff == SST_triangleCMD || byteoff == SST_ftriangleCMD) return 1;
    return 0;
}

/* ---------------- Phase 5F: rendered-pixel writeback into the DDR4 LFB shadow ----------------
 * Glide init (initSumTables / getTmuConfigData / TMU sense) renders triangles and reads the
 * pixels back through the LFB with 32-bit reads. The guest reads the shadow at 0x5FE00000
 * (stride 2048 bytes, RGB565 little-endian), so on nopCMD after a draw we copy the dirty
 * bounding box of the GL framebuffer into the shadow, applying the Voodoo 4x4/2x2 dither.
 * The ring tail is published only after this copy and a memory barrier. */
static int lfb_sync_dirty = 0;
static int lfb_sync_force = 0;
static int ds_x0 = 1 << 20, ds_y0 = 1 << 20, ds_x1 = -1, ds_y1 = -1;
static uint8_t *lfb_sync_buf = NULL;
static uint32_t n_lfb_sync = 0, n_nop_cmds = 0;
static int no_vsync = 0;
static int need_tail_sync = 0;
static double prof_blit_ms = 0.0, prof_present_ms = 0.0;
static double prof_ring_rd_ms = 0.0, prof_parse_ms = 0.0, prof_idle_ms = 0.0;
static uint32_t prof_max_lag = 0, prof_swaps_with_lag = 0;
#define PACE_MAX_SAMPLES 4096
static double pace_dt[PACE_MAX_SAMPLES];
static uint32_t pace_n = 0;
static double last_swap_ts = 0.0;
static void pace_record(double now) {
    if (last_swap_ts > 0.0 && n_swap >= 2) {
        double dt = now - last_swap_ts;
        if (dt < 5000.0 && pace_n < PACE_MAX_SAMPLES) pace_dt[pace_n++] = dt;
    }
    last_swap_ts = now;
}
static int cmp_double(const void *a, const void *b) {
    double da = *(const double *)a, db = *(const double *)b;
    return (da > db) - (da < db);
}
static void pace_print(void) {
    if (pace_n == 0) return;
    qsort(pace_dt, pace_n, sizeof(double), cmp_double);
    double sum = 0;
    for (uint32_t i = 0; i < pace_n; i++) sum += pace_dt[i];
    uint32_t i50 = (uint32_t)(pace_n * 0.50); if (i50 >= pace_n) i50 = pace_n - 1;
    uint32_t i95 = (uint32_t)(pace_n * 0.95); if (i95 >= pace_n) i95 = pace_n - 1;
    uint32_t i99 = (uint32_t)(pace_n * 0.99); if (i99 >= pace_n) i99 = pace_n - 1;
    printf("pace: n=%u avg=%.2f p50=%.2f p95=%.2f p99=%.2f max=%.2f ms (eff_fps=%.2f)\n",
           pace_n, sum / pace_n, pace_dt[i50], pace_dt[i95], pace_dt[i99], pace_dt[pace_n - 1],
           sum > 0 ? (1000.0 * pace_n / sum) : 0.0);
}
static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec * 1e-6;
}
#define DAEMON_ALIVE_FLAG 0x100u   /* header flags bit 8: daemon running and consuming */

static const uint8_t vd_dither4[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
static const uint8_t vd_dither2[16] = { 8, 10, 8, 10, 11, 9, 11, 9, 8, 10, 8, 10, 11, 9, 11, 9 };

static void lfb_sync_mark(int x0, int y0, int x1, int y1) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > W) x1 = W;
    if (y1 > H) y1 = H;
    if (x1 <= x0 || y1 <= y0) return;
    if (x0 < ds_x0) ds_x0 = x0;
    if (y0 < ds_y0) ds_y0 = y0;
    if (x1 > ds_x1) ds_x1 = x1;
    if (y1 > ds_y1) ds_y1 = y1;
    lfb_sync_dirty = 1;
}

static void lfb_sync_mark_triangle(int flt) {
    int32_t vx[3], vy[3];
    for (int i = 0; i < 3; i++) {
        vx[i] = sext(fbi[(SST_vertexAx >> 2) + 2 * i], 16);
        vy[i] = sext(fbi[(SST_vertexAy >> 2) + 2 * i], 16);
    }
    (void)flt;
    int32_t minx = vx[0], maxx = vx[0], miny = vy[0], maxy = vy[0];
    for (int i = 1; i < 3; i++) {
        if (vx[i] < minx) minx = vx[i];
        if (vx[i] > maxx) maxx = vx[i];
        if (vy[i] < miny) miny = vy[i];
        if (vy[i] > maxy) maxy = vy[i];
    }
    /* 12.4 vertex coords; expand by one pixel for fill-rule / rounding */
    int x0 = (minx >> 4) - 1, y0 = (miny >> 4) - 1;
    int x1 = (maxx >> 4) + 2, y1 = (maxy >> 4) + 2;
    uint32_t fbz = fbi[SST_fbzMode >> 2];
    if (fbz & 1) {
        uint32_t lr = fbi[SST_clipLeftRight >> 2], lh = fbi[SST_clipLowYHighY >> 2];
        int left = (lr >> 16) & 0x3ff, right = lr & 0x3ff, top = (lh >> 16) & 0x3ff, bot = lh & 0x3ff;
        if (x0 < left) x0 = left;
        if (x1 > right) x1 = right;
        if (y0 < top) y0 = top;
        if (y1 > bot) y1 = bot;
    }
    lfb_sync_mark(x0, y0, x1, y1);
}

static uint16_t voodoo_rgb565(int r, int g, int b, int x, int y, uint32_t fbz) {
    if (r < 0) r = 0;
    if (r > 255) r = 255;
    if (g < 0) g = 0;
    if (g > 255) g = 255;
    if (b < 0) b = 0;
    if (b > 255) b = 255;
    int r5, g6, b5;
    if (fbz & 0x100) { /* SST_ENDITHER */
        int d = (fbz & 0x800) ? vd_dither2[(y & 3) * 4 + (x & 3)] : vd_dither4[(y & 3) * 4 + (x & 3)];
        r5 = ((r << 1) - (r >> 4) + (r >> 7) + d) >> 4;
        g6 = ((g << 2) - (g >> 4) + (g >> 6) + d) >> 4;
        b5 = ((b << 1) - (b >> 4) + (b >> 7) + d) >> 4;
        if (r5 > 31) r5 = 31;
        if (g6 > 63) g6 = 63;
        if (b5 > 31) b5 = 31;
    } else {
        r5 = r >> 3; g6 = g >> 2; b5 = b >> 3;
    }
    return (uint16_t)((r5 << 11) | (g6 << 5) | b5);
}

static void lfb_shadow_store16(uint32_t off, uint16_t v) {
    /* aligned 32-bit read-modify-write (device memory faults on 16-bit accesses) */
    volatile uint32_t *w = (volatile uint32_t *)(lfb_mem + (off & ~3u));
    uint32_t cur = *w;
    if (off & 2) cur = (cur & 0x0000ffffu) | ((uint32_t)v << 16);
    else         cur = (cur & 0xffff0000u) | v;
    *w = cur;
    if (lfb_phys && off + 2u <= VSHM_LFB_SIZE) memcpy(lfb_phys + off, &v, 2);
}

static void lfb_sync_to_shadow(void) {
    n_nop_cmds++;
    /* Phase 5N: during active 3D gameplay (session_swaps > 0), skip expensive glFinish+glReadPixels
     * LFB shadow readback. Reset session_swaps on fbiInit0 shutdown (1->0) and force-allow when
     * trexInit1 bit 18 (send_tmu_config) is asserted so Glide re-initialization (e.g. SW3DFX after
     * 3dfx splash) still gets accurate getTmuConfigData()/sst1InitGetTmuMemory() LFB readback. */
    if (session_swaps > 0 && !lfb_sync_force) {
        lfb_sync_dirty = 0;
        if (lfb_dirty) { flush_pending(); lfb_composite(); }
        return;
    }
    lfb_sync_force = 0;
    /* Guard SST_LFB_READBUF == 2 (aux/depth buffer, lfbMode[7:6] == 2, e.g. lfbMode=0x8F
     * during Glide sst1InitGetFbiMemory() 4 MB probe): never overwrite depth-probe words in
     * lfb_mem with RGB565 color readback. */
    if (((fbi[SST_lfbMode >> 2] >> 6) & 3u) == 2u) {
        lfb_sync_dirty = 0;
        ds_x0 = ds_y0 = 1 << 20; ds_x1 = ds_y1 = -1;
        return;
    }
    if (!lfb_sync_dirty) {
        if (lfb_dirty) { flush_pending(); lfb_composite(); }
        return;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, W, H);
    cached_inv_w2 = 2.0f / (float)W;
    cached_inv_h2 = 2.0f / (float)H;
    flush_pending();
    /* CPU LFB writes not yet composited into GL must land first so they are not lost */
    if (lfb_dirty) lfb_composite();
    int x0 = ds_x0, y0 = ds_y0, x1 = ds_x1, y1 = ds_y1;
    lfb_sync_dirty = 0;
    ds_x0 = ds_y0 = 1 << 20; ds_x1 = ds_y1 = -1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > W) x1 = W;
    if (y1 > H) y1 = H;
    if (x1 <= x0 || y1 <= y0) return;
    int ob = origin_bottom();
    int dw = x1 - x0, dh = y1 - y0;
    if (!lfb_sync_buf) lfb_sync_buf = malloc((size_t)W * H * 4);
    if (!lfb_sync_buf) return;
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFinish();
    /* GL rows are bottom-up. Voodoo y is top-down unless fbzMode origin_bottom. */
    int gy0 = ob ? y0 : (H - y1);
    glReadPixels(x0, gy0, dw, dh, GL_RGBA, GL_UNSIGNED_BYTE, lfb_sync_buf);
    uint32_t fbz = fbi[SST_fbzMode >> 2];
    for (int y = y0; y < y1; y++) {
        int row = ob ? (y - y0) : (y1 - 1 - y);
        for (int x = x0; x < x1; x++) {
            const uint8_t *p = lfb_sync_buf + ((size_t)row * dw + (x - x0)) * 4;
            uint16_t v = voodoo_rgb565(p[0], p[1], p[2], x, y, fbz);
            uint32_t off = (uint32_t)y * 2048u + (uint32_t)x * 2u;
            if (off + 2 <= VSHM_LFB_SIZE) lfb_shadow_store16(off, v);
        }
    }
    n_lfb_sync++;
    if (verbose || n_lfb_sync <= 8) {
        int top_row = ob ? 0 : (dh - 1);
        const uint8_t *p0 = lfb_sync_buf + (size_t)top_row * dw * 4;
        uint16_t px0 = voodoo_rgb565(p0[0], p0[1], p0[2], x0, y0, fbz);
        printf("lfb_sync #%u box=(%d,%d)-(%d,%d) px0=0x%04x fbz=0x%08x\n", n_lfb_sync, x0, y0, x1, y1, px0, fbz);
        fflush(stdout);
    }
}

/* ---- Track 1 vertex passthrough (GLIDE3X shim), ported from voodoo_daemon_live.6sw ----
 * Data port 0x1e0, commit port 0x1e4. Packet:
 *   magic 0x56545831, mask, then for each of 3 vertices: x, y, then attrs
 *   whose mask bit is set, in bit order:
 *   0 R, 1 G, 2 B, 3 A, 4 Z, 5 TMU S, 6 TMU T, 7 TMU W, 8 FBI S, 9 FBI T, 10 FBI W.
 * x/y carry the same 786432 snap bias as normal float vertex writes.
 */
#define VP_MAGIC 0x56545831u
static uint32_t vp_buf[64];
static int vp_n = 0, vp_active = 0;
static uint32_t n_vp_tris = 0, n_vp_bad = 0;

static double vp_unbias(uint32_t bits) {
    float fv; memcpy(&fv, &bits, 4);
    double dv = isfinite(fv) ? (double)fv : 0.0;
    if (dv >= 524288.0 && dv < 1048576.0) dv -= 786432.0;
    return dv;
}
static double vp_f(uint32_t bits) {
    float fv; memcpy(&fv, &bits, 4);
    return isfinite(fv) ? (double)fv : 0.0;
}
static void vp_set_fbi(uint32_t start, double v) {
    uint32_t r = start >> 2;
    fbi_flt[r] = v; fbi_is_flt[r] = 1;
}
static void vp_set_tmu(uint32_t start, double v) {
    uint32_t r = start >> 2;
    tmu_flt[r] = v; tmu_is_flt[r] = 1;
}
static void vp_grad(double ax, double ay, double bx, double by, double cx, double cy,
                    double va, double vb, double vc, double *ddx, double *ddy) {
    double dx1 = bx - ax, dy1 = by - ay, dx2 = cx - ax, dy2 = cy - ay;
    double det = dx1 * dy2 - dx2 * dy1;
    if (det == 0.0) { *ddx = 0.0; *ddy = 0.0; return; }
    *ddx = ((vb - va) * dy2 - (vc - va) * dy1) / det;
    *ddy = (dx1 * (vc - va) - dx2 * (vb - va)) / det;
}

static void vp_commit(void) {
    if (!vp_active || vp_n < 2) { vp_active = 0; vp_n = 0; return; }
    uint32_t mask = vp_buf[1];
    int nattr = 0;
    for (int b = 0; b < 11; b++) if (mask & (1u << b)) nattr++;
    int need = 2 + 3 * (2 + nattr);
    if (vp_n != need || (mask >> 11)) { n_vp_bad++; vp_active = 0; vp_n = 0; return; }
    double vx[3], vy[3], attr[3][11];
    int idx = 2;
    for (int i = 0; i < 3; i++) {
        vx[i] = vp_unbias(vp_buf[idx++]);
        vy[i] = vp_unbias(vp_buf[idx++]);
        for (int b = 0; b < 11; b++) {
            if (mask & (1u << b)) attr[i][b] = vp_f(vp_buf[idx++]);
            else attr[i][b] = 0.0;
        }
    }
    vp_set_fbi(SST_vertexAx, vx[0]); vp_set_fbi(SST_vertexAy, vy[0]);
    vp_set_fbi(SST_vertexAx + 8, vx[1]); vp_set_fbi(SST_vertexAy + 8, vy[1]);
    vp_set_fbi(SST_vertexAx + 16, vx[2]); vp_set_fbi(SST_vertexAy + 16, vy[2]);
    /* draw_triangle reads the fixed-point shadow indices (float reg - 0x80). */
    static const uint32_t fbi_start[11] = {
        0x020, 0x024, 0x028, 0x030, 0x02c, 0, 0, 0, 0x034, 0x038, 0x03c
    };
    for (int b = 0; b < 11; b++) {
        if (!(mask & (1u << b))) continue;
        double ddx, ddy;
        vp_grad(vx[0], vy[0], vx[1], vy[1], vx[2], vy[2], attr[0][b], attr[1][b], attr[2][b], &ddx, &ddy);
        if (b <= 4 || b >= 8) {
            uint32_t st = fbi_start[b];
            vp_set_fbi(st, attr[0][b]);
            vp_set_fbi(st + 0x20, ddx);
            vp_set_fbi(st + 0x40, ddy);
        }
        if (b >= 5 && b <= 7) {
            uint32_t st = 0x034 + (uint32_t)(b - 5) * 4;
            vp_set_tmu(st, attr[0][b]);
            vp_set_tmu(st + 0x20, ddx);
            vp_set_tmu(st + 0x40, ddy);
        }
    }
    if (batch_tris && !is_param_reg(SST_ftriangleCMD)) flush_pending();
    draw_triangle(1);
    if (session_swaps == 0 || lfb_sync_force) lfb_sync_mark_triangle(1);
    n_vp_tris++;
    vp_active = 0; vp_n = 0;
}

static int vp_reg(uint32_t byteoff, uint32_t val) {
    if (byteoff == 0x1e0) {
        if (!vp_active) {
            if (val != VP_MAGIC) return 1; /* swallow stray data-port writes */
            vp_active = 1; vp_n = 0;
        }
        if (vp_n < 64) vp_buf[vp_n++] = val;
        else { n_vp_bad++; vp_active = 0; vp_n = 0; }
        return 1;
    }
    if (byteoff == 0x1e4) {
        if (val == VP_MAGIC) vp_commit();
        else { vp_active = 0; vp_n = 0; }
        return 1;
    }
    return 0;
}

#include "mgl_backend.inc"

static const uint8_t sst_alt_lut[64] = {
    0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,
    0x08,0x10,0x18, 0x09,0x11,0x19, 0x0a,0x12,0x1a, 0x0b,0x13,0x1b,
    0x0c,0x14,0x1c, 0x0d,0x15,0x1d, 0x0e,0x16,0x1e, 0x0f,0x17,0x1f,
    0x20,0x21,0x22,0x23,0x24,0x25,0x26,0x27,
    0x28,0x30,0x38, 0x29,0x31,0x39, 0x2a,0x32,0x3a, 0x2b,0x33,0x3b,
    0x2c,0x34,0x3c, 0x2d,0x35,0x3d, 0x2e,0x36,0x3e, 0x2f,0x37,0x3f
};
/* bit0=vtx(0x02..0x07), bit1=tmu(0x0d..0x0f,0x15..0x17,0x1d..0x1f), bit2=fbi(all non-tmu + W) */
static const uint8_t sst_flt_flags[32] = {
    0,0, 5,5,5,5,5,5, 4,4,4,4,4, 2,2,6, 4,4,4,4,4, 2,2,6, 4,4,4,4,4, 2,2,6
};

static inline uint32_t eff_alpha_mode(uint32_t am) {
    uint32_t e = am & 0x10u; /* blend enable */
    if (am & 0x10u) e |= (am & 0x00ffff00u);
    if (am & 0x01u) {
        uint32_t fn = (am >> 1) & 7u;
        if (fn != 7u) { /* GR_CMP_ALWAYS is a no-op just like atest disabled */
            e |= 0x01u | (fn << 1);
            if (fn != 0u) e |= (am & 0xff000000u);
        }
    }
    return e;
}
static inline uint32_t eff_fbz_mode_gl(uint32_t fbz) {
    uint32_t e = fbz & 0x00050613u; /* bits 0(clip),1(chroma),4(depth),9(rgbw),10(zw),16(bias),18(aw) */
    if (fbz & 0x01u) e |= (fbz & (1u << 17)); /* origin_bottom affects scissor */
    if (fbz & 0x10u) e |= (fbz & 0x000000e0u); /* depthFunc bits 7:5 */
    return e;
}
static inline uint32_t eff_fog_mode_gl(uint32_t fm) {
    if (!(fm & 1u)) return 0u;
    if (fm & 0x20u) return 0x21u; /* fogconst ignores fogadd/fogmult */
    return fm & 0x07u;
}
static inline uint32_t eff_tex_mode_gl(uint32_t tm) {
    uint32_t fmt = (tm >> 8) & 0xfu;
    uint32_t e = tm & 0x3fffffc6u; /* filter(2:1), wrap(7:6), fmt(11:8), TMU combiners(29:12) */
    if (fmt == 1u || fmt == 9u) e |= (tm & 0x20u); /* nccTableSelect only used by NCC */
    return e;
}
static inline uint32_t eff_tlod_gl(uint32_t tl) {
    return (uint32_t)sst_active_lod(tl) | ((tl & 0x017c0000u) >> 14);
}

static __attribute__((noinline)) void reg_write_slow(uint32_t reg, uint32_t chips, uint32_t val) {
    uint32_t byteoff = reg << 2;
    if (vp_reg(byteoff, val)) return;
    if (mgl_reg(byteoff, val)) return;
    if (byteoff >= 0x300) {
        if (chips & 2) {
            if (byteoff >= 0x324 && byteoff < 0x324 + 24*4) {
                ncc_write(byteoff, val);
                tmu[reg] = val;
                return;
            }
            uint32_t prev = tmu[reg];
            if (prev == val) return;
            if (byteoff == SST_tDetail) { tmu[reg] = val; return; }
            if (byteoff >= SST_texBaseAddr_1 && byteoff <= SST_texBaseAddr_3_8 &&
                !((tmu[SST_tLOD >> 2] >> 24) & 1u)) {
                tmu[reg] = val;
                tex_layout_dirty = 1;
                return;
            }
            int need_flush = 1;
            int need_layout = (byteoff <= SST_texBaseAddr_3_8);
            if (byteoff == SST_textureMode) {
                if (eff_tex_mode_gl(prev) == eff_tex_mode_gl(val)) need_flush = 0;
                if (((prev >> 8) & 0xfu) == ((val >> 8) & 0xfu)) need_layout = 0;
            } else if (byteoff == SST_tLOD) {
                if (eff_tlod_gl(prev) == eff_tlod_gl(val)) {
                    need_flush = 0;
                    need_layout = 0;
                }
            }
            if (need_flush && batch_tris && ((fbi[SST_fbzColorPath >> 2] >> 27) & 1)) flush_pending();
            tmu[reg] = val;
            if (byteoff == SST_trexInit1 && (val & (1u << 18))) lfb_sync_force = 1;
            if (need_layout) { tex_dirty = 1; tex_layout_dirty = 1; }
            else if (need_flush && byteoff <= SST_texBaseAddr_3_8) tex_dirty = 1;
        }
        return;
    }
    if (byteoff == SST_fbzColorPath || byteoff == SST_fogMode || byteoff == SST_alphaMode ||
        byteoff == SST_fbzMode || byteoff == SST_clipLeftRight || byteoff == SST_clipLowYHighY ||
        byteoff == SST_fogColor || byteoff == SST_chromaKey || byteoff == SST_color0 || byteoff == SST_color1 ||
        byteoff == SST_lfbMode || byteoff == SST_zaColor || byteoff == SST_stipple) {
        if (!(chips & 1)) return;
        uint32_t prev = fbi[reg];
        if (prev == val) return;
        if (batch_tris) {
            int need_flush = 1;
            if (byteoff == SST_lfbMode || byteoff == SST_stipple) need_flush = 0;
            else if (byteoff == SST_alphaMode && eff_alpha_mode(prev) == eff_alpha_mode(val)) need_flush = 0;
            else if (byteoff == SST_fbzMode && eff_fbz_mode_gl(prev) == eff_fbz_mode_gl(val)) need_flush = 0;
            else if (byteoff == SST_fogMode && eff_fog_mode_gl(prev) == eff_fog_mode_gl(val)) need_flush = 0;
            else if (byteoff == SST_fbzColorPath && ((prev ^ val) & 0x0bffffffu) == 0u) need_flush = 0;
            else if ((byteoff == SST_clipLeftRight || byteoff == SST_clipLowYHighY) && !(fbi[SST_fbzMode >> 2] & 1u)) need_flush = 0;
            else if (byteoff == SST_fogColor) {
                uint32_t fm = fbi[SST_fogMode >> 2];
                if (!(fm & 1u) || (!(fm & 0x20u) && (fm & 4u))) need_flush = 0;
            }
            else if (byteoff == SST_chromaKey && !(fbi[SST_fbzMode >> 2] & 2u)) need_flush = 0;
            else if (byteoff == SST_zaColor && !((fbi[SST_fbzMode >> 2] >> 16) & 1u)) need_flush = 0;
            else if (byteoff == SST_color0) {
                uint32_t cp = fbi[SST_fbzColorPath >> 2];
                if (!((cp >> 4) & 1u) && !((cp >> 7) & 1u) && (((cp >> 5) & 3u) != 1u)) need_flush = 0;
            } else if (byteoff == SST_color1) {
                uint32_t cp = fbi[SST_fbzColorPath >> 2];
                if ((cp & 3u) != 2u && (((cp >> 2) & 3u) != 2u)) need_flush = 0;
            }
            if (need_flush) flush_pending();
        }
        if (lfb_dirty && (byteoff == SST_lfbMode || byteoff == SST_fbzMode ||
                          byteoff == SST_chromaKey || byteoff == SST_clipLeftRight ||
                          byteoff == SST_clipLowYHighY)) {
            lfb_composite();
        }
        fbi[reg] = val; fbi_is_flt[reg] = 0;
        return;
    }
    if (byteoff >= SST_fogTable && byteoff < SST_fogTable + 0x80) {
        if ((chips & 1) && fbi[reg] == val) return;
        if (batch_tris && (fbi[SST_fogMode >> 2] & 1u)) flush_pending();
        if (chips & 1) { fbi[reg] = val; fbi_is_flt[reg] = 0; }
        return;
    }
    if (batch_tris && !is_param_reg(byteoff)) flush_pending();
    if (byteoff >= 0x200 && byteoff < 0x300) {
        fbi[reg] = val;
        if (byteoff >= SST_fbiInit0 && byteoff <= SST_fbiInit3) hdr->fbiInit[(byteoff - SST_fbiInit0) >> 2] = val;
        if (byteoff == SST_fbiInit4) hdr->fbiInit[4] = val;
        if (byteoff == SST_fbiInit0) {
            uint32_t prev_act = hdr->voodoo_active;
            uint32_t act = (val & 1) ? 1u : 0u;
            hdr->voodoo_active = act;
            fbi0_seen = 1;
            if (!act) {
                drm_presented = 0;
                if (prev_act) {
                    /* Glide shutdown (fbiInit0[0] 1->0): re-enable init-time LFB readback for
                     * the next Glide session (e.g. SW3DFX re-init after 3dfx splash). */
                    session_swaps = 0;
                    lfb_sync_force = 0;
                    lfb_sync_dirty = 0;
                    ds_x0 = ds_y0 = 1 << 20; ds_x1 = ds_y1 = -1;
                    lfb_reset_dirty();
                }
            }
            if (live_mode) live_visibility();
        }
        return;
    }
    int is_tmu_iter = (byteoff >= SST_startS && byteoff <= SST_startW) || (byteoff >= SST_dSdX && byteoff <= SST_dWdX) || (byteoff >= SST_dSdY && byteoff <= SST_dWdY)
                   || (byteoff >= 0x0b4 && byteoff <= 0x0bc) || (byteoff >= 0x0d4 && byteoff <= 0x0dc) || (byteoff >= 0x0f4 && byteoff <= 0x0fc);
    if (byteoff >= SST_fvertexAx && byteoff <= SST_fdWdY && !(byteoff == SST_ftriangleCMD)) {
        /* float parameter bank: only compute fixed-point shadow during init (n_swap == 0,
         * when lfb_sync_mark_triangle may inspect fbi[]); steady-state draw_triangle reads *_flt. */
        uint32_t fixed = byteoff - 0x80;
        float fv;
        memcpy(&fv, &val, 4);
        double dv = isfinite(fv) ? (double)fv : 0.0;
        /* Glide 2.x adds 786432.0f (3 << 18) to float vertex coords to snap to 12.4 fixed-point,
         * relying on Voodoo1's 16-bit fixed-point conversion wrapping off the 3<<18 bias. */
        if (fixed >= SST_vertexAx && fixed <= SST_vertexCy && dv >= 524288.0 && dv < 1048576.0)
            dv -= 786432.0;
        uint32_t cv = 0;
        int need_fx = (session_swaps == 0 || lfb_sync_force);
        if (need_fx) {
            int frac = 4;
            if (fixed >= SST_startR && fixed <= SST_startA) frac = 12;
            else if (fixed >= SST_dRdX && fixed <= SST_dAdX) frac = 12;
            else if (fixed >= SST_dRdY && fixed <= SST_dAdY) frac = 12;
            else if (fixed == SST_startZ || fixed == SST_dZdX || fixed == SST_dZdY) frac = 12;
            else if (fixed == SST_startS || fixed == SST_startT || fixed == SST_dSdX || fixed == SST_dTdX || fixed == SST_dSdY || fixed == SST_dTdY) frac = 18;
            else if (fixed == SST_startW || fixed == SST_dWdX || fixed == SST_dWdY) frac = 30;
            cv = (uint32_t)float_to_fx(val, frac);
        }
        uint32_t fr = fixed >> 2;
        if (is_tmu_iter) {
            if (chips & 2) {
                if (need_fx) tmu[fr] = cv;
                tmu_flt[fr] = (float)dv;
                tmu_is_flt[fr] = 1;
            }
            if (fixed == SST_startW || fixed == SST_dWdX || fixed == SST_dWdY) {
                if (chips & 1) {
                    if (need_fx) fbi[fr] = cv;
                    fbi_flt[fr] = (float)dv;
                    fbi_is_flt[fr] = 1;
                }
            }
        } else if (chips & 1) {
            if (need_fx) fbi[fr] = cv;
            fbi_flt[fr] = (float)dv;
            fbi_is_flt[fr] = 1;
        }
        return;
    }
    switch (byteoff) {
    case SST_triangleCMD: draw_triangle(0); if (session_swaps == 0 || lfb_sync_force) lfb_sync_mark_triangle(0); return;
    case SST_ftriangleCMD: draw_triangle(1); if (session_swaps == 0 || lfb_sync_force) lfb_sync_mark_triangle(1); return;
    case SST_fastfillCMD: fastfill(); return;
    case SST_swapbufferCMD:
        swap_wait_vsync = (val & 1) ? 1 : 0;
        flush_pending();
        lfb_composite();
        if (use_drm) {
            double tb0 = now_ms();
            drm_scanout_blit(scan_tex, W, H);
            double tb1 = now_ms();
            drm_scanout_present(no_vsync ? 0 : (drm_vsync || swap_wait_vsync));
            double tb2 = now_ms();
            drm_presented = 1;
            if (live_mode) live_visibility();
            prof_blit_ms += (tb1 - tb0);
            prof_present_ms += (tb2 - tb1);
            if (n_swap == 0)
                drm_scanout_probe(n_swap + 1);
            if (n_swap < 2)
                printf("swap %u fbzMode=0x%08x origin_bottom=%d lfbMode=0x%08x vsync=%d\n", n_swap + 1, fbi[SST_fbzMode >> 2], origin_bottom(), fbi[SST_lfbMode >> 2], no_vsync ? 0 : (drm_vsync || swap_wait_vsync));
            glBindFramebuffer(GL_FRAMEBUFFER, fbo);
            glViewport(0, 0, W, H);
            cur_pi = NULL;
            cur_tex_slot = -1;
            gl_state_valid = 0;
            vbo_attribs_bound = 0;
            glEnableVertexAttribArray(1);
            glEnableVertexAttribArray(2);
            glEnableVertexAttribArray(3);
            glEnableVertexAttribArray(4);
        }
        else if (opt_finish) glFinish(); else glFlush();
        pace_record(now_ms());
        n_swap++; session_swaps++; swap_seen_in_pass = 1;
        hdr->frame_count = n_swap; hdr->swap_pending = 0;
        need_tail_sync = 1;
        return;
    case SST_nopCMD: lfb_sync_to_shadow(); need_tail_sync = 1; return;
    default: break;
    }
    /* Integer vertex / iterator registers (0x008..0x07c): keep *_flt[] in sync
     * so draw_triangle() reads *_flt[] directly with zero *_is_flt[] branches! */
    if (byteoff >= SST_vertexAx && byteoff <= SST_dWdY) {
        if (is_tmu_iter) {
            float fv = (byteoff == SST_startW || byteoff == SST_dWdX || byteoff == SST_dWdY)
                       ? ((float)(int32_t)val * (1.0f / 1073741824.0f))
                       : ((float)(int32_t)val * (1.0f / 262144.0f));
            if (chips & 2) { tmu[reg] = val; tmu_flt[reg] = fv; tmu_is_flt[reg] = 0; }
            if ((byteoff == SST_startW || byteoff == SST_dWdX || byteoff == SST_dWdY) && (chips & 1)) {
                fbi[reg] = val; fbi_flt[reg] = fv; fbi_is_flt[reg] = 0;
            }
            return;
        }
        if (chips & 1) {
            float fv;
            if (byteoff <= SST_vertexCy) fv = (float)sext(val, 16) * (1.0f / 16.0f);
            else if (byteoff == SST_startZ || byteoff == SST_dZdX || byteoff == SST_dZdY) fv = (float)(int32_t)val * (1.0f / 4096.0f);
            else fv = (float)sext(val, 24) * (1.0f / 4096.0f);
            fbi[reg] = val; fbi_flt[reg] = fv; fbi_is_flt[reg] = 0;
        }
        return;
    }
    if (chips & 1) {
        if (byteoff == SST_lfbMode && lfb_dirty && fbi[reg] != val) lfb_composite();
        fbi[reg] = val; fbi_is_flt[reg] = 0;
    }
    if (byteoff >= SST_fogTable && byteoff < SST_fogTable + 0x80) return;
    if (byteoff > SST_dWdY && byteoff != SST_triangleCMD && verbose > 1) n_unknown++;
}

static inline void reg_write(uint32_t off, uint32_t val) {
    uint32_t reg = (off >> 2) & 0xffu;
    uint32_t chips = (off >> 10) & 0xfu;
    if (chips == 0) chips = 0xfu;
    if ((off & 0x200000u) && (fbi[SST_fbiInit3 >> 2] & 1u)) {
        if ((reg & 0xc0u) == 0u && (reg & 0x18u) != 0u) {
            reg = sst_alt_lut[reg];
            n_alt_remap++;
        }
    }
    if (__builtin_expect((reg - 0x22u) <= 29u && session_swaps > 0 && !lfb_sync_force, 1)) {
        uint32_t fr = reg - 0x20u;
        uint8_t fl = sst_flt_flags[fr];
        float fv; memcpy(&fv, &val, 4);
        float dv = ((val & 0x7f800000u) != 0x7f800000u) ? fv : 0.0f;
        if ((fl & 1u) && dv >= 524288.0f && dv < 1048576.0f) dv -= 786432.0f;
        if ((fl & 2u) && (chips & 2u)) tmu_flt[fr] = dv;
        if ((fl & 4u) && (chips & 1u)) fbi_flt[fr] = dv;
        return;
    }
    if (__builtin_expect(reg == (SST_ftriangleCMD >> 2), 0)) {
        draw_triangle(1);
        if (__builtin_expect(session_swaps == 0 || lfb_sync_force, 0)) lfb_sync_mark_triangle(1);
        return;
    }
    if (__builtin_expect(reg == (SST_triangleCMD >> 2), 0)) {
        draw_triangle(0);
        if (__builtin_expect(session_swaps == 0 || lfb_sync_force, 0)) lfb_sync_mark_triangle(0);
        return;
    }
    reg_write_slow(reg, chips, val);
}
static GLuint lfb_tex = 0, lfb_tex565 = 0, lfb_prog = 0, lfb_vbo = 0;
static GLint lfb_tex_loc = -1;
static int lfb_tex_w = 0, lfb_tex_h = 0;
static int lfb_tex565_w = 0, lfb_tex565_h = 0;
static uint8_t *lfb_rgba = NULL;
static size_t lfb_rgba_cap = 0;
static uint16_t *lfb_565 = NULL;
static size_t lfb_565_cap = 0;
static double prof_lfb_ms = 0.0;

static inline int lfb_is_32bit_fmt(int fmt) {
    return (fmt == 4 || fmt == 5 || fmt == 12 || fmt == 13 || fmt == 14);
}

static inline uint32_t lfb_rgb565_to_rgba32(uint16_t v) {
    uint32_t r = (uint32_t)((v >> 11) & 31u); r = (r << 3) | (r >> 2);
    uint32_t g = (uint32_t)((v >> 5)  & 63u); g = (g << 2) | (g >> 4);
    uint32_t b = (uint32_t)(v & 31u);         b = (b << 3) | (b >> 2);
    return r | (g << 8) | (b << 16) | 0xff000000u;
}

static inline uint32_t lfb_rgb1555_to_rgba32(uint16_t v, int has_alpha) {
    uint32_t r = (uint32_t)((v >> 10) & 31u); r = (r << 3) | (r >> 2);
    uint32_t g = (uint32_t)((v >> 5)  & 31u); g = (g << 3) | (g >> 2);
    uint32_t b = (uint32_t)(v & 31u);         b = (b << 3) | (b >> 2);
    uint32_t a = (has_alpha && !(v & 0x8000u)) ? 0u : 255u;
    return r | (g << 8) | (b << 16) | (a << 24);
}

static void lfb_mark_dirty(uint32_t off, uint32_t o) {
    (void)off;
    if (o >= VSHM_LFB_SIZE) return;
    int fmt = (int)(fbi[SST_lfbMode >> 2] & 0xfu);
    int x, y, span;
    if (lfb_is_32bit_fmt(fmt)) {
        /* SST-1 32-bit LFB formats (4, 5, 12, 13, 14): 4096-byte stride (1024 px * 4 B) */
        x = (int)((o & 4095u) >> 2);
        y = (int)(o >> 12);
        span = 1;
    } else {
        /* SST-1 16-bit LFB formats (0, 1, 2): 2048-byte stride (1024 px * 2 B) */
        x = (int)((o & 2047u) >> 1);
        y = (int)(o >> 11);
        span = ((o & 3u) == 0u) ? 2 : 1;
    }
    if ((uint32_t)x >= (uint32_t)W || (uint32_t)y >= (uint32_t)H ||
        (uint32_t)x >= 1024u || (uint32_t)y >= 1024u) return;
    if (x < lfb_x0) lfb_x0 = x;
    if (y < lfb_y0) lfb_y0 = y;
    int rx = x + span;
    if (rx > W) rx = W;
    if (rx > 1024) rx = 1024;
    if (rx > lfb_x1) lfb_x1 = rx;
    if (y + 1 > lfb_y1) lfb_y1 = y + 1;
    uint32_t gidx = ((uint32_t)y << 10) | (uint32_t)x;
    uint8_t gen = cur_lfb_gen;
    if (lfb_gen[gidx] != gen) {
        lfb_gen[gidx] = gen;
        lfb_written_px++;
    }
    if (rx > x + 1 && lfb_gen[gidx + 1u] != gen) {
        lfb_gen[gidx + 1u] = gen;
        lfb_written_px++;
    }
    if (lfb_row_gen[y] != gen) {
        lfb_row_gen[y] = gen;
        lfb_row_x0[y] = (uint16_t)x;
        lfb_row_x1[y] = (uint16_t)rx;
    } else {
        if (x < (int)lfb_row_x0[y]) lfb_row_x0[y] = (uint16_t)x;
        if (rx > (int)lfb_row_x1[y]) lfb_row_x1[y] = (uint16_t)rx;
    }
    lfb_dirty = 1;
}

static void lfb_composite(void) {
    if (!lfb_dirty) return;
    double tl0 = now_ms();
    gl_state_valid = 0;
    vbo_attribs_bound = 0;
    uint32_t lm = fbi[SST_lfbMode >> 2];
    int fmt = (int)(lm & 0xfu);
    int wbuf = (int)((lm >> 4) & 3u);
    int pipe_en = (int)((lm >> 8) & 1u);
    int lanes = (int)((lm >> 9) & 3u);
    int yorig = (int)((lm >> 13) & 1u);
    int x0 = lfb_x0, y0 = lfb_y0, x1 = lfb_x1, y1 = lfb_y1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > W) x1 = W;
    if (y1 > H) y1 = H;
    if (x1 > 1024) x1 = 1024;
    if (y1 > 1024) y1 = 1024;
    if (x1 <= x0 || y1 <= y0 || fmt == 15 || wbuf == 2 || !lfb_phys) {
        lfb_reset_dirty();
        return;
    }
    int dw = x1 - x0, dh = y1 - y0;
    int fbz_chroma_en = (int)((fbi[SST_fbzMode >> 2] >> 1) & 1u);
    int chroma_en = pipe_en && fbz_chroma_en;
    int full_cover = (lfb_written_px >= (uint32_t)dw * (uint32_t)dh);
    int use_565 = (fmt == 0) && full_cover && !chroma_en;
    if (!lfb_rgb565_lut_ready) {
        for (uint32_t v = 0; v < 65536u; v++) lfb_rgb565_lut[v] = lfb_rgb565_to_rgba32((uint16_t)v);
        lfb_rgb565_lut_ready = 1;
    }

    /* Partition [y0, y1) into tight dirty horizontal bands (bridging <=12 empty rows)
     * so sparse top+bottom HUDs (Carmageddon, Furcol) skip empty 3D viewport rows. */
    typedef struct { int bx0, by0, bx1, by1; } lfb_band_t;
    lfb_band_t bands[32];
    int nbands = 0;
    uint8_t gen = cur_lfb_gen;
    if (use_565) {
        bands[0].bx0 = x0; bands[0].by0 = y0; bands[0].bx1 = x1; bands[0].by1 = y1;
        nbands = 1;
    } else {
        int y = y0;
        while (y < y1) {
            while (y < y1 && lfb_row_gen[y] != gen) y++;
            if (y >= y1) break;
            int by0 = y, by1 = y + 1;
            int bx0 = lfb_row_x0[y], bx1 = lfb_row_x1[y];
            int gap = 0;
            y++;
            while (y < y1) {
                if (lfb_row_gen[y] == gen) {
                    if ((int)lfb_row_x0[y] < bx0) bx0 = lfb_row_x0[y];
                    if ((int)lfb_row_x1[y] > bx1) bx1 = lfb_row_x1[y];
                    by1 = y + 1;
                    gap = 0;
                } else {
                    gap++;
                    if (gap > 12 && nbands < 31) break;
                }
                y++;
            }
            if (bx0 < x0) bx0 = x0;
            if (bx1 > x1) bx1 = x1;
            if (bx1 > bx0 && by1 > by0) {
                bands[nbands].bx0 = bx0; bands[nbands].by0 = by0;
                bands[nbands].bx1 = bx1; bands[nbands].by1 = by1;
                nbands++;
            }
        }
        if (nbands == 0) {
            lfb_reset_dirty();
            return;
        }
    }

    if (!lfb_prog) {
        const char *vs = "attribute vec2 a_pos; attribute vec2 a_uv; varying vec2 v_uv; void main(){ gl_Position=vec4(a_pos,0.0,1.0); v_uv=a_uv; }\n";
        const char *fs = "precision mediump float; varying vec2 v_uv; uniform sampler2D u_tex; void main(){ gl_FragColor = texture2D(u_tex, v_uv); }\n";
        GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
        lfb_prog = glCreateProgram();
        glAttachShader(lfb_prog, v); glAttachShader(lfb_prog, f);
        glBindAttribLocation(lfb_prog, 0, "a_pos");
        glBindAttribLocation(lfb_prog, 1, "a_uv");
        glLinkProgram(lfb_prog);
        GLint ok = 0; glGetProgramiv(lfb_prog, GL_LINK_STATUS, &ok);
        if (!ok) {
            char log[512]; glGetProgramInfoLog(lfb_prog, sizeof log, NULL, log);
            fprintf(stderr, "lfb link: %s\n", log);
        }
        glDeleteShader(v); glDeleteShader(f);
        lfb_tex_loc = glGetUniformLocation(lfb_prog, "u_tex");
        glGenTextures(1, &lfb_tex);
        glGenTextures(1, &lfb_tex565);
        glGenBuffers(1, &lfb_vbo);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, W, H);
    cached_inv_w2 = 2.0f / (float)W;
    cached_inv_h2 = 2.0f / (float)H;
    glActiveTexture(GL_TEXTURE0);
    if (use_565) {
        glBindTexture(GL_TEXTURE_2D, lfb_tex565);
        if (lfb_tex565_w != W || lfb_tex565_h != H) {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, W, H, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, NULL);
            lfb_tex565_w = W; lfb_tex565_h = H;
        }
        size_t need565 = (size_t)dw * (size_t)dh * 2u;
        if (need565 > lfb_565_cap) {
            uint16_t *nb = realloc(lfb_565, need565);
            if (!nb) return;
            lfb_565 = nb;
            lfb_565_cap = need565;
        }
        size_t row_copy = (size_t)dw * 2u;
        for (int y = y0; y < y1; y++) {
            uint32_t row = (uint32_t)y * 2048u;
            uint16_t *dst = lfb_565 + (size_t)(y - y0) * (size_t)dw;
            if (row + (uint32_t)x1 * 2u > VSHM_LFB_SIZE) {
                memset(dst, 0, row_copy);
            } else {
                memcpy(dst, lfb_phys + row + (uint32_t)x0 * 2u, row_copy);
            }
        }
        glTexSubImage2D(GL_TEXTURE_2D, 0, x0, y0, dw, dh, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, lfb_565);
    } else {
        glBindTexture(GL_TEXTURE_2D, lfb_tex);
        if (lfb_tex_w != W || lfb_tex_h != H) {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            lfb_tex_w = W; lfb_tex_h = H;
        }
        uint32_t ck = fbi[SST_chromaKey >> 2];
        uint32_t ck_r = (ck >> 16) & 0xffu, ck_g = (ck >> 8) & 0xffu, ck_b = ck & 0xffu;
        uint32_t ck_rgba_rgb = ck_r | (ck_g << 8) | (ck_b << 16);
        int ck_is_raw565 = ((ck_r & 7u) == 0u && (ck_g & 3u) == 0u && (ck_b & 7u) == 0u);
        uint16_t ck565 = (uint16_t)(((ck_r >> 3) << 11) | ((ck_g >> 2) << 5) | (ck_b >> 3));
        int ck_is_raw555 = ((ck_r & 7u) == 0u && (ck_g & 7u) == 0u && (ck_b & 7u) == 0u);
        uint16_t ck555 = (uint16_t)(((ck_r >> 3) << 10) | ((ck_g >> 3) << 5) | (ck_b >> 3));

        for (int bi = 0; bi < nbands; bi++) {
            int bx0 = bands[bi].bx0, by0 = bands[bi].by0, bx1 = bands[bi].bx1, by1 = bands[bi].by1;
            int bw = bx1 - bx0, bh = by1 - by0;
            size_t need = (size_t)bw * (size_t)bh * 4u;
            if (need > lfb_rgba_cap) {
                uint8_t *nb = realloc(lfb_rgba, need);
                if (!nb) return;
                lfb_rgba = nb;
                lfb_rgba_cap = need;
            }
            if (fmt == 0) {
                for (int y = by0; y < by1; y++) {
                    uint32_t *dst = (uint32_t *)(lfb_rgba + (size_t)(y - by0) * (size_t)bw * 4u);
                    if (lfb_row_gen[y] != gen) {
                        memset(dst, 0, (size_t)bw * 4u);
                        continue;
                    }
                    uint32_t row = (uint32_t)y * 2048u;
                    const uint8_t *grow = lfb_gen + ((uint32_t)y << 10);
                    const uint16_t *srow = (row + (uint32_t)bx1 * 2u <= VSHM_LFB_SIZE)
                                           ? (const uint16_t *)(lfb_phys + row) : NULL;
                    if (!chroma_en && srow) {
                        for (int x = bx0; x < bx1; x++) {
                            *dst++ = (grow[x] == gen) ? lfb_rgb565_lut[srow[x]] : 0x00000000u;
                        }
                    } else {
                        for (int x = bx0; x < bx1; x++) {
                            if (grow[x] != gen) { *dst++ = 0x00000000u; continue; }
                            uint16_t v = srow ? srow[x] : 0;
                            uint32_t px = lfb_rgb565_lut[v];
                            if (chroma_en && (((px & 0x00ffffffu) == ck_rgba_rgb) || (ck_is_raw565 && v == ck565)))
                                px = 0x00000000u;
                            *dst++ = px;
                        }
                    }
                }
            } else if (fmt == 4 || fmt == 5) {
                for (int y = by0; y < by1; y++) {
                    uint32_t *dst = (uint32_t *)(lfb_rgba + (size_t)(y - by0) * (size_t)bw * 4u);
                    if (lfb_row_gen[y] != gen) { memset(dst, 0, (size_t)bw * 4u); continue; }
                    uint32_t row = (uint32_t)y * 4096u;
                    const uint8_t *grow = lfb_gen + ((uint32_t)y << 10);
                    for (int x = bx0; x < bx1; x++) {
                        if (grow[x] != gen) { *dst++ = 0x00000000u; continue; }
                        uint32_t p = row + (uint32_t)x * 4u;
                        uint32_t v = 0;
                        if (p + 4u <= VSHM_LFB_SIZE) memcpy(&v, lfb_phys + p, 4);
                        uint32_t r, g, b, a;
                        if (lanes == 1) { a = (v >> 24) & 0xffu; b = (v >> 16) & 0xffu; g = (v >> 8) & 0xffu; r = v & 0xffu; }
                        else if (lanes == 2) { r = (v >> 24) & 0xffu; g = (v >> 16) & 0xffu; b = (v >> 8) & 0xffu; a = v & 0xffu; }
                        else if (lanes == 3) { b = (v >> 24) & 0xffu; g = (v >> 16) & 0xffu; r = (v >> 8) & 0xffu; a = v & 0xffu; }
                        else { a = (v >> 24) & 0xffu; r = (v >> 16) & 0xffu; g = (v >> 8) & 0xffu; b = v & 0xffu; }
                        if (fmt == 4 || !pipe_en) a = 0xffu;
                        uint32_t px = r | (g << 8) | (b << 16) | (a << 24);
                        if (chroma_en && ((px & 0x00ffffffu) == ck_rgba_rgb)) px = 0x00000000u;
                        *dst++ = px;
                    }
                }
            } else if (fmt == 12 || fmt == 13 || fmt == 14) {
                for (int y = by0; y < by1; y++) {
                    uint32_t *dst = (uint32_t *)(lfb_rgba + (size_t)(y - by0) * (size_t)bw * 4u);
                    if (lfb_row_gen[y] != gen) { memset(dst, 0, (size_t)bw * 4u); continue; }
                    uint32_t row = (uint32_t)y * 4096u;
                    const uint8_t *grow = lfb_gen + ((uint32_t)y << 10);
                    for (int x = bx0; x < bx1; x++) {
                        if (grow[x] != gen) { *dst++ = 0x00000000u; continue; }
                        uint32_t p = row + (uint32_t)x * 4u;
                        uint32_t v = 0;
                        if (p + 4u <= VSHM_LFB_SIZE) memcpy(&v, lfb_phys + p, 4);
                        uint16_t c = (uint16_t)(v & 0xffffu);
                        uint32_t px;
                        if (fmt == 12) {
                            px = lfb_rgb565_lut[c];
                            if (chroma_en && (((px & 0x00ffffffu) == ck_rgba_rgb) || (ck_is_raw565 && c == ck565)))
                                px = 0x00000000u;
                        } else {
                            px = lfb_rgb1555_to_rgba32(c, (fmt == 14) && pipe_en);
                            if (chroma_en && (((px & 0x00ffffffu) == ck_rgba_rgb) || (ck_is_raw555 && (c & 0x7fffu) == ck555)))
                                px = 0x00000000u;
                        }
                        *dst++ = px;
                    }
                }
            } else {
                int has_a = (fmt == 2) && pipe_en;
                for (int y = by0; y < by1; y++) {
                    uint32_t *dst = (uint32_t *)(lfb_rgba + (size_t)(y - by0) * (size_t)bw * 4u);
                    if (lfb_row_gen[y] != gen) { memset(dst, 0, (size_t)bw * 4u); continue; }
                    uint32_t row = (uint32_t)y * 2048u;
                    const uint8_t *grow = lfb_gen + ((uint32_t)y << 10);
                    for (int x = bx0; x < bx1; x++) {
                        if (grow[x] != gen) { *dst++ = 0x00000000u; continue; }
                        uint32_t p = row + (uint32_t)x * 2u;
                        uint16_t v = 0;
                        if (p + 2u <= VSHM_LFB_SIZE) memcpy(&v, lfb_phys + p, 2);
                        uint32_t px = lfb_rgb1555_to_rgba32(v, has_a);
                        if (chroma_en && (((px & 0x00ffffffu) == ck_rgba_rgb) || (ck_is_raw555 && (v & 0x7fffu) == ck555)))
                            px = 0x00000000u;
                        *dst++ = px;
                    }
                }
            }
            glTexSubImage2D(GL_TEXTURE_2D, 0, bx0, by0, bw, bh, GL_RGBA, GL_UNSIGNED_BYTE, lfb_rgba);
        }
    }
    glUseProgram(lfb_prog);
    glUniform1i(lfb_tex_loc, 0);
    glDisable(GL_DEPTH_TEST);
    if (use_565) {
        glDisable(GL_BLEND);
        lfb_fast565_hits++;
    } else {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        lfb_sparse_hits++;
    }
    glDisable(GL_POLYGON_OFFSET_FILL);
    if (pipe_en && (fbi[SST_fbzMode >> 2] & 1u)) {
        uint32_t lr = fbi[SST_clipLeftRight >> 2], lh = fbi[SST_clipLowYHighY >> 2];
        int cl = (int)((lr >> 16) & 0x3ffu), cr = (int)(lr & 0x3ffu);
        int ct = (int)((lh >> 16) & 0x3ffu), cb = (int)(lh & 0x3ffu);
        if (cr > cl && cb > ct) apply_clip();
        else glDisable(GL_SCISSOR_TEST);
    } else {
        glDisable(GL_SCISSOR_TEST);
    }
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    float q_all[32 * 24];
    int qf = 0;
    for (int bi = 0; bi < nbands; bi++) {
        int bx0 = bands[bi].bx0, by0 = bands[bi].by0, bx1 = bands[bi].bx1, by1 = bands[bi].by1;
        float xL = 2.0f * (float)bx0 / (float)W - 1.0f, xR = 2.0f * (float)bx1 / (float)W - 1.0f;
        float u0 = (float)bx0 / (float)W, u1 = (float)bx1 / (float)W;
        float v0 = (float)by0 / (float)H, v1 = (float)by1 / (float)H;
        float yLow, yHigh, vLow, vHigh;
        if (yorig) {
            yLow  = 2.0f * (float)by0 / (float)H - 1.0f;
            yHigh = 2.0f * (float)by1 / (float)H - 1.0f;
            vLow  = v0;
            vHigh = v1;
        } else {
            yLow  = 1.0f - 2.0f * (float)by1 / (float)H;
            yHigh = 1.0f - 2.0f * (float)by0 / (float)H;
            vLow  = v1;
            vHigh = v0;
        }
        q_all[qf++] = xL; q_all[qf++] = yLow;  q_all[qf++] = u0; q_all[qf++] = vLow;
        q_all[qf++] = xR; q_all[qf++] = yLow;  q_all[qf++] = u1; q_all[qf++] = vLow;
        q_all[qf++] = xL; q_all[qf++] = yHigh; q_all[qf++] = u0; q_all[qf++] = vHigh;
        q_all[qf++] = xR; q_all[qf++] = yLow;  q_all[qf++] = u1; q_all[qf++] = vLow;
        q_all[qf++] = xR; q_all[qf++] = yHigh; q_all[qf++] = u1; q_all[qf++] = vHigh;
        q_all[qf++] = xL; q_all[qf++] = yHigh; q_all[qf++] = u0; q_all[qf++] = vHigh;
    }
    glBindBuffer(GL_ARRAY_BUFFER, lfb_vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)qf * sizeof(float)), q_all, GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glDisableVertexAttribArray(2);
    glDisableVertexAttribArray(3);
    glDisableVertexAttribArray(4);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, (void *)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, (void *)8);
    glDrawArrays(GL_TRIANGLES, 0, nbands * 6);
    if (!use_565) glDisable(GL_BLEND);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    glEnableVertexAttribArray(3);
    glEnableVertexAttribArray(4);
    cur_pi = NULL;
    cur_tex_slot = -1;
    gl_state_valid = 0;
    vbo_attribs_bound = 0;
    lfb_reset_dirty();
    prof_lfb_ms += (now_ms() - tl0);
}

static inline void lfb_write(uint32_t off, uint32_t val) {
    if (batch_tris) flush_pending();
    uint32_t o = off - SST_LFB_BASE;
    n_lfbw++;
    if (o >= VSHM_LFB_SIZE) return;
    if (!lfb_phys) lfb_phys = calloc(1, VSHM_LFB_SIZE);
    uint32_t lm = fbi[SST_lfbMode >> 2];
    uint32_t fmt = lm & 0xfu;
    uint32_t wbuf = (lm >> 4) & 3u;
    if ((o & 3u) == 0u) {
        uint32_t wval = val;
        if (lm & (1u << 12)) wval = __builtin_bswap32(wval);     /* byteSwizzleWrites */
        if (lm & (1u << 11)) wval = (wval >> 16) | (wval << 16); /* wordSwapWrites */
        if (o + 4u <= VSHM_LFB_SIZE) {
            if (lfb_phys) memcpy(lfb_phys + o, &wval, 4);
            if (!lfb_direct) dev_copy_to(lfb_mem + o, &val, 4);
        }
    } else if ((o & 3u) == 2u) {
        /* 16-bit write at odd halfword (mmio_be == 4'b1100): pixel is in PCI lane [31:16] */
        uint16_t raw16 = (uint16_t)(val >> 16);
        uint16_t h = (lm & (1u << 12)) ? (uint16_t)((raw16 >> 8) | (raw16 << 8)) : raw16;
        if (o + 2u <= VSHM_LFB_SIZE) {
            if (lfb_phys) memcpy(lfb_phys + o, &h, 2);
            if (!lfb_direct) lfb_shadow_store16(o, raw16);
        }
    } else {
        uint8_t b = (uint8_t)(val >> ((o & 3u) * 8u));
        if (lfb_phys) lfb_phys[o] = b;
        if (!lfb_direct) dev_copy_to(lfb_mem + o, &b, 1);
    }
    /* Skip compositing depth-only LFB writes (SST_LFB_ZZ, fmt == 15, e.g. 4 MB FBI probe)
     * or aux/depth-buffer target writes (writeBufSelect == 2) onto the color FBO; the
     * direct PL mirror already holds the probe words for guest readback. */
    if (fmt == 15u || wbuf == 2u) return;
    lfb_mark_dirty(off, o);
}
/* Phase 5G: SST-1 texture downloads are addressed by the swizzled download offset in the BAR,
 * and the TMU stores the data at lodoffset[lod] + ..., where lodoffset[0] = texBaseAddr * 8.
 * The PL mirror stores downloads at the raw BAR offset (no texBaseAddr), which is only correct
 * while texBaseAddr == 0. Glide's tmuMemSize() sense() writes texel 0 with texBaseAddr = 2 MB,
 * 1 MB and 0, so the daemon rebuilds the physical TMU image from the ring entries itself. */
static inline void tex_write(uint32_t off, uint32_t val) {
    if (batch_tris && ((fbi[SST_fbzColorPath >> 2] >> 27) & 1)) flush_pending();
    uint32_t tmunum = (off >> 21) & 3;
    n_texw++;
    if (tmunum != 0) return;
    uint32_t tm = tmu[SST_textureMode >> 2], tl = tmu[SST_tLOD >> 2];
    if (tl & (1u << 25)) val = __builtin_bswap32(val);
    if (tl & (1u << 26)) val = (val >> 16) | (val << 16);
    uint32_t dl = (off - SST_TEX_BASE) & 0x1fffffu;
    uint32_t lod = (dl >> 17) & 0xfu;
    if (lod > 8) return;
    uint32_t t = (dl >> 9) & 0xffu;

    if (tex_layout_dirty) {
        sst_compute_tex_layout(&cached_tex_layout);
        tex_layout_dirty = 0;
    }
    const sst_tex_layout_t *L = &cached_tex_layout;
    if (L->lodsplit && (((int)lod & 1) != L->lododd)) return;
    if ((int)t >= L->lod_h[lod]) return;

    uint32_t row_stride = (uint32_t)L->lod_mem_w[lod] << L->bpp_shift;
    uint32_t valid_row_bytes = (uint32_t)L->lod_w[lod] << L->bpp_shift;
    uint32_t col_bytes;
    if (L->bpp_shift == 1) {
        col_bytes = dl & 0x1fcu;
    } else if (tm & 0x80000000u) {
        col_bytes = dl & 0xfcu;
    } else {
        col_bytes = (dl & 0x1f8u) >> 1;
    }
    if (col_bytes >= valid_row_bytes) return;

    uint32_t nbytes = valid_row_bytes - col_bytes;
    if (nbytes > 4) nbytes = 4;
    uint32_t dst = (L->lod_off[lod] + t * row_stride + col_bytes) & (VSHM_TMU0_SIZE - 1);

    int changed = 0;
    if (nbytes == 4 && (dst & 3u) == 0) {
        uint32_t prev;
        memcpy(&prev, &tmu_phys[dst], 4);
        if (prev != val) {
            memcpy(&tmu_phys[dst], &val, 4);
            changed = 1;
        }
    } else {
        uint8_t bytes[4] = { (uint8_t)val, (uint8_t)(val >> 8), (uint8_t)(val >> 16), (uint8_t)(val >> 24) };
        for (uint32_t i = 0; i < nbytes; i++) {
            uint32_t idx = (dst + i) & (VSHM_TMU0_SIZE - 1);
            if (tmu_phys[idx] != bytes[i]) {
                tmu_phys[idx] = bytes[i];
                changed = 1;
            }
        }
    }
    if (changed) {
        tmu_epoch++;
        tmu_page_epoch[dst >> TMU_PAGE_SHIFT] = tmu_epoch;
        tmu_page_epoch[((dst + nbytes - 1) & (VSHM_TMU0_SIZE - 1)) >> TMU_PAGE_SHIFT] = tmu_epoch;
        tex_dirty = 1;
    }
}
static inline void dma_rmb(void) {
#if defined(__aarch64__)
    __asm__ volatile("dmb oshld" ::: "memory");
#else
    __sync_synchronize();
#endif
}
static inline void dma_wmb_flush(void) {
#if defined(__aarch64__)
    __asm__ volatile("dsb oshst" ::: "memory");
#else
    __sync_synchronize();
#endif
}
static inline void publish_tail(uint32_t t) {
#if defined(__aarch64__)
    __asm__ volatile("dmb oshst" ::: "memory");
    __atomic_store_n(&hdr->tail, t, __ATOMIC_RELAXED);
    __asm__ volatile("dsb oshst" ::: "memory");
#else
    __atomic_store_n(&hdr->tail, t, __ATOMIC_RELEASE);
#endif
}
static inline void ring_copy_u64(uint64_t *dst, const volatile uint64_t *src, uint32_t cnt) {
    uint32_t k = 0;
#if defined(__aarch64__)
    if (cnt && (((uintptr_t)src) & 15u)) { dst[0] = src[0]; k = 1u; }
    if (ring_is_wc) {
        for (; k + 8u <= cnt; k += 8u) {
            uint64_t a0, a1, a2, a3, a4, a5, a6, a7;
            __asm__ volatile(
                "prfm pldl1strm, [%8, #128]\n\t"
                "ldp %0, %1, [%8]\n\t"
                "ldp %2, %3, [%8, #16]\n\t"
                "ldp %4, %5, [%8, #32]\n\t"
                "ldp %6, %7, [%8, #48]"
                : "=&r"(a0), "=&r"(a1), "=&r"(a2), "=&r"(a3),
                  "=&r"(a4), "=&r"(a5), "=&r"(a6), "=&r"(a7)
                : "r"(src + k) : "memory");
            dst[k] = a0; dst[k+1u] = a1; dst[k+2u] = a2; dst[k+3u] = a3;
            dst[k+4u] = a4; dst[k+5u] = a5; dst[k+6u] = a6; dst[k+7u] = a7;
        }
    } else {
        for (; k + 8u <= cnt; k += 8u) {
            uint64_t a0, a1, a2, a3, a4, a5, a6, a7;
            __asm__ volatile(
                "ldp %0, %1, [%8]\n\t"
                "ldp %2, %3, [%8, #16]\n\t"
                "ldp %4, %5, [%8, #32]\n\t"
                "ldp %6, %7, [%8, #48]"
                : "=&r"(a0), "=&r"(a1), "=&r"(a2), "=&r"(a3),
                  "=&r"(a4), "=&r"(a5), "=&r"(a6), "=&r"(a7)
                : "r"(src + k) : "memory");
            dst[k] = a0; dst[k+1u] = a1; dst[k+2u] = a2; dst[k+3u] = a3;
            dst[k+4u] = a4; dst[k+5u] = a5; dst[k+6u] = a6; dst[k+7u] = a7;
        }
    }
    for (; k + 2u <= cnt; k += 2u) {
        uint64_t a0, a1;
        __asm__ volatile("ldp %0, %1, [%2]" : "=&r"(a0), "=&r"(a1) : "r"(src + k) : "memory");
        dst[k] = a0; dst[k+1u] = a1;
    }
#endif
    for (; k < cnt; k++) dst[k] = src[k];
}
static inline void process_entry(const vshm_entry_t *e) {
    if (__builtin_expect(live_mode && (verbose || live_log != NULL), 0)) live_count(e);
    uint32_t off = e->offset & 0xffffff;
    if (off < SST_LFB_BASE) reg_write(off, e->value);
    else if (off < SST_TEX_BASE) lfb_write(off, e->value);
    else tex_write(off, e->value);
}

/* ---------------- memory backends ---------------- */
static int iomem_reserved_ok(void) {
    FILE *f = fopen("/proc/iomem", "r"); if (!f) return 0;
    char line[256]; int ok = 0;
    while (fgets(line, sizeof line, f)) {
        unsigned long long a, b; char name[128] = "";
        if (sscanf(line, " %llx-%llx : %127[^\n]", &a, &b, name) >= 2)
            if (a <= VSHM_PL_WINDOW_BASE && b >= VSHM_PL_WINDOW_END && strstr(name, "reserved")) ok = 1;
    }
    fclose(f); return ok;
}

static int read_sysfs_ull(const char *path, unsigned long long *out) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int ok = (fscanf(f, " %llx", out) == 1);
    fclose(f);
    return ok;
}

/* Try mapping phys..phys+VSHM_SIZE via a UIO device exposing Normal-NC (pgprot_writecombine),
 * e.g. z86_uio_plddr map1 (0x40000000..0x4FFFFFFF, 256 MiB, sub-slice at 0x4E000000) or
 * an optional dedicated map2 ("voodoo-shm"). */
static uint8_t *try_map_uio_wc(uint64_t phys, char *desc, size_t desc_sz) {
    const char *no_uio = getenv("VOODOO_NO_UIO");
    if (no_uio && no_uio[0] == '1') return NULL;
    DIR *d = opendir("/sys/class/uio");
    if (!d) return NULL;
    long pgsz = sysconf(_SC_PAGESIZE);
    if (pgsz <= 0) pgsz = 4096;
    struct dirent *de;
    uint8_t *res = NULL;
    while ((de = readdir(d)) != NULL && !res) {
        if (strncmp(de->d_name, "uio", 3) != 0) continue;
        /* map0 on z86_uio_plddr is Device-nGnRE registers; Normal-NC maps are mi >= 1. */
        for (int mi = 1; mi < 5; mi++) {
            char p_addr[320], p_size[320], devpath[300];
            snprintf(p_addr, sizeof p_addr, "/sys/class/uio/%s/maps/map%d/addr", de->d_name, mi);
            snprintf(p_size, sizeof p_size, "/sys/class/uio/%s/maps/map%d/size", de->d_name, mi);
            unsigned long long maddr = 0, msize = 0;
            if (!read_sysfs_ull(p_addr, &maddr) || !read_sysfs_ull(p_size, &msize)) continue;
            if (phys < maddr) continue;
            uint64_t off = phys - maddr;
            if (off > msize || VSHM_SIZE > msize - off) continue;
            if ((off & ((uint64_t)pgsz - 1u)) != 0) continue;
            snprintf(devpath, sizeof devpath, "/dev/%s", de->d_name);
            int fd = open(devpath, O_RDWR);
            if (fd < 0) continue;
            size_t map_len = (size_t)(off + VSHM_SIZE);
            uint8_t *m = mmap(NULL, map_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)mi * (off_t)pgsz);
            if (m == MAP_FAILED && map_len < (size_t)msize) {
                map_len = (size_t)msize;
                m = mmap(NULL, map_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)mi * (off_t)pgsz);
            }
            close(fd);
            if (m != MAP_FAILED) {
                res = m + off;
                snprintf(desc, desc_sz, "%s map%d (Normal-NC/WC, base=0x%llx size=0x%llx off=0x%llx map_len=0x%zx)",
                         devpath, mi, maddr, msize, (unsigned long long)off, map_len);
                break;
            }
        }
    }
    closedir(d);
    return res;
}

static void consume_ring_chunk(const uint64_t *chunk, uint32_t cnt, int even_only, int log_active,
                               uint32_t *tail_p, uint32_t *consumed_p, uint32_t *b_p, uint32_t *next_tail_b_p) {
    uint32_t tail = *tail_p, consumed_live = *consumed_p, b = *b_p, next_tail_b = *next_tail_b_p;
    for (uint32_t k = 0; k < cnt; ) {
        uint64_t raw = chunk[k];
        uint32_t off = (uint32_t)raw & 0xffffffu;
        if (__builtin_expect(!even_only && !log_active, 1)) {
            if (off < SST_LFB_BASE) {
                uint32_t alt_en = fbi[SST_fbiInit3 >> 2] & 1u;
                uint32_t reg = (off >> 2) & 0xffu;
                if ((off & 0x200000u) && alt_en && (reg & 0xc0u) == 0u && (reg & 0x18u) != 0u) {
                    reg = sst_alt_lut[reg];
                }
                /* Inline fast burst for steady-state float vertex/iterator writes + alt_remap + ftriangleCMD */
                if (__builtin_expect(((reg - 0x22u) <= 29u || reg == (SST_ftriangleCMD >> 2)) &&
                                     session_swaps > 0 && !lfb_sync_force, 1)) {
                    uint32_t k0 = k;
                    uint32_t alt_cnt = 0;
                    while (k < cnt) {
                        uint64_t r2 = chunk[k];
                        uint32_t o2 = (uint32_t)r2 & 0xffffffu;
                        if (__builtin_expect(o2 >= SST_LFB_BASE, 0)) break;
                        uint32_t rg2 = (o2 >> 2) & 0xffu;
                        if ((o2 & 0x200000u) && alt_en && (rg2 & 0xc0u) == 0u && (rg2 & 0x18u) != 0u) {
                            rg2 = sst_alt_lut[rg2];
                            alt_cnt++;
                        }
                        if (__builtin_expect((rg2 - 0x22u) <= 29u, 1)) {
                            uint32_t v2 = (uint32_t)(r2 >> 32);
                            uint32_t chips = (o2 >> 10) & 0xfu;
                            if (chips == 0) chips = 0xfu;
                            uint32_t fr = rg2 - 0x20u;
                            uint8_t fl = sst_flt_flags[fr];
                            float fv; memcpy(&fv, &v2, 4);
                            float dv = ((v2 & 0x7f800000u) != 0x7f800000u) ? fv : 0.0f;
                            if ((fl & 1u) && dv >= 524288.0f && dv < 1048576.0f) dv -= 786432.0f;
                            if ((fl & 2u) && (chips & 2u)) tmu_flt[fr] = dv;
                            if ((fl & 4u) && (chips & 1u)) fbi_flt[fr] = dv;
                            k++;
                        } else if (rg2 == (SST_ftriangleCMD >> 2)) {
                            draw_triangle(1);
                            k++;
                        } else {
                            /* Undo alt_cnt for this non-matching entry (reg_write will count it) */
                            if ((o2 & 0x200000u) && alt_en && (((o2 >> 2) & 0xffu) & 0xc0u) == 0u &&
                                ((((o2 >> 2) & 0xffu) & 0x18u) != 0u)) alt_cnt--;
                            break;
                        }
                    }
                    uint32_t run = k - k0;
                    n_alt_remap += alt_cnt;
                    tail += run;
                    consumed_live += run;
                    b += run;
                    if (b >= next_tail_b) {
                        publish_tail(tail);
                        next_tail_b = b + 2048u;
                    }
                    continue;
                }
                /* Inline fast burst for 256-entry palette downloads (nccTable0[4..11] = 0x334..0x350) */
                if (__builtin_expect((reg - 0xcdu) <= 7u, 0)) {
                    uint32_t chips = (off >> 10) & 0xfu;
                    if (chips == 0) chips = 0xfu;
                    uint32_t v0 = (uint32_t)(raw >> 32);
                    if ((chips & 2u) && (v0 & 0x80000000u)) {
                        uint32_t k0 = k;
                        int any_chg = 0;
                        int flushed_pal = 0;
                        int cur_uses_pal = ((fbi[SST_fbzColorPath >> 2] >> 27) & 1u) != 0u;
                        if (cur_uses_pal) {
                            uint32_t fmt = (tmu[SST_textureMode >> 2] >> 8) & 0xfu;
                            cur_uses_pal = (fmt == 5u || fmt == 6u || fmt == 14u);
                        }
                        while (k < cnt) {
                            uint64_t r2 = chunk[k];
                            uint32_t o2 = (uint32_t)r2 & 0xffffffu;
                            if (__builtin_expect(o2 >= SST_LFB_BASE, 0)) break;
                            uint32_t rg2 = (o2 >> 2) & 0xffu;
                            if (__builtin_expect((rg2 - 0xcdu) > 7u, 0)) break;
                            uint32_t c2 = (o2 >> 10) & 0xfu;
                            if (c2 == 0) c2 = 0xfu;
                            uint32_t v2 = (uint32_t)(r2 >> 32);
                            if (__builtin_expect(!(c2 & 2u) || !(v2 & 0x80000000u), 0)) break;
                            int index = (int)(((v2 >> 24) & 0x7fu) << 1) | (int)((rg2 - 0xcdu) & 1u);
                            uint32_t want = pal_pack_word(v2);
                            uint32_t cur;
                            memcpy(&cur, pal[index], 4);
                            if (cur != want) {
                                if (!flushed_pal && batch_tris && cur_uses_pal) {
                                    flush_pending();
                                    flushed_pal = 1;
                                }
                                memcpy(pal[index], &want, 4);
                                any_chg = 1;
                            }
                            tmu[rg2] = v2;
                            k++;
                        }
                        if (any_chg) {
                            pal_hash_dirty = 1;
                            pal_argb_hash_dirty = 1;
                            pal_argb_decode_dirty = 1;
                            tex_dirty = 1;
                        }
                        uint32_t run = k - k0;
                        tail += run;
                        consumed_live += run;
                        b += run;
                        if (b >= next_tail_b) {
                            publish_tail(tail);
                            next_tail_b = b + 2048u;
                        }
                        continue;
                    }
                }
            } else if (off < SST_TEX_BASE) {
                /* Inline fast path for contiguous 16-bit LFB write bursts (Carmageddon, D2) */
                uint32_t lm = fbi[SST_lfbMode >> 2];
                uint32_t fmt = lm & 0xfu;
                uint32_t wbuf = (lm >> 4) & 3u;
                if (lfb_direct && ((lm & 0x1800u) == 0u) && fmt <= 2u && wbuf != 2u) {
                    if (batch_tris) flush_pending();
                    if (!lfb_phys) lfb_phys = calloc(1, VSHM_LFB_SIZE);
                    uint8_t *lp = lfb_phys;
                    uint8_t *lg = lfb_gen;
                    uint8_t gen = cur_lfb_gen;
                    uint16_t gen2 = (uint16_t)gen | ((uint16_t)gen << 8);
                    uint32_t wpx = lfb_written_px;
                    int lx0 = lfb_x0, ly0 = lfb_y0, lx1 = lfb_x1, ly1 = lfb_y1;
                    int ld = lfb_dirty;
                    int ww = W, hh = H;
                    uint32_t k0 = k;
                    while (k < cnt) {
                        uint64_t r2 = chunk[k];
                        uint32_t o2 = (uint32_t)r2 & 0xffffffu;
                        if (__builtin_expect(o2 < SST_LFB_BASE || o2 >= SST_TEX_BASE, 0)) break;
                        uint32_t rel = o2 - SST_LFB_BASE;
                        uint32_t v2 = (uint32_t)(r2 >> 32);
                        if (__builtin_expect((rel & 3u) == 0u && rel + 4u <= VSHM_LFB_SIZE, 1)) {
                            memcpy(lp + rel, &v2, 4);
                            int x = (int)((rel & 2047u) >> 1);
                            int y = (int)(rel >> 11);
                            if (__builtin_expect((uint32_t)x < (uint32_t)ww && (uint32_t)y < (uint32_t)hh &&
                                                 (uint32_t)x < 1024u && (uint32_t)y < 1024u, 1)) {
                                if (x < lx0) lx0 = x;
                                if (y < ly0) ly0 = y;
                                int rx = x + 2;
                                if (rx > ww) rx = ww;
                                if (rx > 1024) rx = 1024;
                                if (rx > lx1) lx1 = rx;
                                if (y + 1 > ly1) ly1 = y + 1;
                                uint32_t gidx = ((uint32_t)y << 10) | (uint32_t)x;
                                uint16_t prev2;
                                memcpy(&prev2, lg + gidx, 2);
                                if (__builtin_expect(prev2 != gen2, 1)) {
                                    if (__builtin_expect(rx > x + 1, 1)) {
                                        memcpy(lg + gidx, &gen2, 2);
                                        wpx += (uint32_t)((prev2 & 0xffu) != gen) + (uint32_t)((prev2 >> 8) != gen);
                                    } else if ((prev2 & 0xffu) != gen) {
                                        lg[gidx] = gen;
                                        wpx++;
                                    }
                                }
                                ld = 1;
                            }
                        } else {
                            if (lx1 > ww) lx1 = ww;
                            lfb_x0 = lx0; lfb_y0 = ly0; lfb_x1 = lx1; lfb_y1 = ly1; lfb_dirty = ld;
                            lfb_written_px = wpx;
                            lfb_write(o2, v2);
                            n_lfbw--; /* counted by run below */
                            lx0 = lfb_x0; ly0 = lfb_y0; lx1 = lfb_x1; ly1 = lfb_y1; ld = lfb_dirty;
                            wpx = lfb_written_px;
                            gen = cur_lfb_gen;
                            gen2 = (uint16_t)gen | ((uint16_t)gen << 8);
                        }
                        k++;
                    }
                    uint32_t run = k - k0;
                    if (lx1 > ww) lx1 = ww;
                    lfb_x0 = lx0; lfb_y0 = ly0; lfb_x1 = lx1; lfb_y1 = ly1; lfb_dirty = ld;
                    lfb_written_px = wpx;
                    n_lfbw += run;
                    tail += run;
                    consumed_live += run;
                    b += run;
                    if (b >= next_tail_b) {
                        publish_tail(tail);
                        next_tail_b = b + 2048u;
                    }
                    continue;
                }
            } else {
                /* Inline fast burst for contiguous TMU texture downloads (Blood, Quake, SW, Carma) */
                if (batch_tris && ((fbi[SST_fbzColorPath >> 2] >> 27) & 1u)) flush_pending();
                if (tex_layout_dirty) {
                    sst_compute_tex_layout(&cached_tex_layout);
                    tex_layout_dirty = 0;
                }
                const sst_tex_layout_t *L = &cached_tex_layout;
                uint32_t tm = tmu[SST_textureMode >> 2], tl = tmu[SST_tLOD >> 2];
                uint32_t swap_bits = (tl >> 25) & 3u;
                int bpp_shift = L->bpp_shift;
                int t8_linear = (tm & 0x80000000u) != 0u;
                int lodsplit = L->lodsplit, lododd = L->lododd;
                uint8_t *tp = tmu_phys;
                uint32_t *pe = tmu_page_epoch;
                uint32_t new_epoch = tmu_epoch + 1u;
                int any_changed = 0;
                uint32_t k0 = k;
                while (k < cnt) {
                    uint64_t r2 = chunk[k];
                    uint32_t o2 = (uint32_t)r2 & 0xffffffu;
                    if (__builtin_expect(o2 < SST_TEX_BASE, 0)) break;
                    uint32_t tmunum = (o2 >> 21) & 3u;
                    if (__builtin_expect(tmunum == 0u, 1)) {
                        uint32_t dl = (o2 - SST_TEX_BASE) & 0x1fffffu;
                        uint32_t lod = (dl >> 17) & 0xfu;
                        if (__builtin_expect(lod <= 8u && (!lodsplit || (((int)lod & 1) == lododd)), 1)) {
                            uint32_t t = (dl >> 9) & 0xffu;
                            if (__builtin_expect((int)t < L->lod_h[lod], 1)) {
                                uint32_t valid_row_bytes = (uint32_t)L->lod_w[lod] << bpp_shift;
                                uint32_t col_bytes;
                                if (bpp_shift == 1) col_bytes = dl & 0x1fcu;
                                else if (t8_linear) col_bytes = dl & 0xfcu;
                                else                col_bytes = (dl & 0x1f8u) >> 1;
                                if (__builtin_expect(col_bytes < valid_row_bytes, 1)) {
                                    uint32_t v2 = (uint32_t)(r2 >> 32);
                                    if (__builtin_expect(swap_bits != 0u, 0)) {
                                        if (swap_bits & 1u) v2 = __builtin_bswap32(v2);
                                        if (swap_bits & 2u) v2 = (v2 >> 16) | (v2 << 16);
                                    }
                                    uint32_t row_stride = (uint32_t)L->lod_mem_w[lod] << bpp_shift;
                                    uint32_t nbytes = valid_row_bytes - col_bytes;
                                    if (nbytes > 4u) nbytes = 4u;
                                    uint32_t dst = (L->lod_off[lod] + t * row_stride + col_bytes) & (VSHM_TMU0_SIZE - 1);
                                    if (__builtin_expect(nbytes == 4u && (dst & 3u) == 0u, 1)) {
                                        uint32_t prev;
                                        memcpy(&prev, tp + dst, 4);
                                        if (prev != v2) {
                                            memcpy(tp + dst, &v2, 4);
                                            pe[dst >> TMU_PAGE_SHIFT] = new_epoch;
                                            any_changed = 1;
                                        }
                                    } else {
                                        uint8_t bytes[4] = { (uint8_t)v2, (uint8_t)(v2 >> 8), (uint8_t)(v2 >> 16), (uint8_t)(v2 >> 24) };
                                        int c = 0;
                                        for (uint32_t i = 0; i < nbytes; i++) {
                                            uint32_t idx2 = (dst + i) & (VSHM_TMU0_SIZE - 1);
                                            if (tp[idx2] != bytes[i]) { tp[idx2] = bytes[i]; c = 1; }
                                        }
                                        if (c) {
                                            pe[dst >> TMU_PAGE_SHIFT] = new_epoch;
                                            pe[((dst + nbytes - 1u) & (VSHM_TMU0_SIZE - 1)) >> TMU_PAGE_SHIFT] = new_epoch;
                                            any_changed = 1;
                                        }
                                    }
                                }
                            }
                        }
                    }
                    k++;
                }
                if (any_changed) {
                    tmu_epoch = new_epoch;
                    tex_dirty = 1;
                }
                uint32_t run = k - k0;
                n_texw += run;
                tail += run;
                consumed_live += run;
                b += run;
                if (b >= next_tail_b) {
                    publish_tail(tail);
                    next_tail_b = b + 2048u;
                }
                continue;
            }
        }
        vshm_entry_t ev = { (uint32_t)raw, (uint32_t)(raw >> 32) };
        need_tail_sync = 0;
        if (!even_only || (tail & 1u) == 0) process_entry(&ev);
        tail++;
        consumed_live++;
        k++;
        b++;
        if (need_tail_sync || b >= next_tail_b) {
            if (need_tail_sync && ((int32_t)(hdr->head - tail) > 0))
                prof_swaps_with_lag++;
            publish_tail(tail);
            if (b >= next_tail_b) next_tail_b = b + 2048u;
        }
    }
    *tail_p = tail; *consumed_p = consumed_live; *b_p = b; *next_tail_b_p = next_tail_b;
}

int main(int argc, char **argv) {
    const char *shm = NULL; long long phys = -1; int bench = 0, follow = 0, even_only = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--shm") && i + 1 < argc) shm = argv[++i];
        else if (!strcmp(argv[i], "--phys") && i + 1 < argc) phys = strtoll(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--dump-png") && i + 1 < argc) png_path = argv[++i];
        else if (!strcmp(argv[i], "--bench-frames") && i + 1 < argc) bench = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--follow")) follow = 1;
        else if (!strcmp(argv[i], "--even-only")) even_only = 1;
        else if (!strcmp(argv[i], "-v")) verbose++;
        else if (!strcmp(argv[i], "--no-opt")) { opt_batch = opt_cache = opt_spec = 0; opt_finish = 1; }
        else if (!strcmp(argv[i], "--no-batch")) opt_batch = 0;
        else if (!strcmp(argv[i], "--no-cache")) opt_cache = 0;
        else if (!strcmp(argv[i], "--no-spec")) opt_spec = 0;
        else if (!strcmp(argv[i], "--finish-each-swap")) opt_finish = 1;
        else if (!strcmp(argv[i], "--drm")) use_drm = 1;
        else if (!strcmp(argv[i], "--vsync")) drm_vsync = 1;
        else if (!strcmp(argv[i], "--no-vsync")) no_vsync = 1;
        else if (!strcmp(argv[i], "--log-cmds") && i + 1 < argc) live_log = fopen(argv[++i], "w");
        else if (!strcmp(argv[i], "--force-show")) live_force = 1;
        else if (!strcmp(argv[i], "--force-hide")) live_force = 0;
        else { fprintf(stderr, "usage: %s (--shm FILE | --phys ADDR) [--dump-png OUT.png] [--bench-frames N] [--follow] [-v]\n", argv[0]); return 1; }
    }
    uint8_t *base = NULL;
    if (shm) {
        int fd = open(shm, O_RDWR); if (fd < 0) { perror(shm); return 1; }
        struct stat st; fstat(fd, &st);
        if ((size_t)st.st_size < VSHM_SIZE) { fprintf(stderr, "%s: too small (%lld < %u)\n", shm, (long long)st.st_size, VSHM_SIZE); return 1; }
        base = mmap(NULL, VSHM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (base == MAP_FAILED) { perror("mmap"); return 1; }
        printf("backend=shm file=%s size=%u\n", shm, VSHM_SIZE);
    } else if (phys >= 0) {
        if (!iomem_reserved_ok()) { fprintf(stderr, "refusing /dev/mem: /proc/iomem lacks '40000000-5fffffff : reserved'\n"); return 1; }
        if ((uint64_t)phys < VSHM_PL_WINDOW_BASE || (uint64_t)phys + VSHM_SIZE - 1 > VSHM_PL_WINDOW_END) { fprintf(stderr, "phys slice outside reserved window\n"); return 1; }
        char uio_desc[384] = "";
        base = try_map_uio_wc((uint64_t)phys, uio_desc, sizeof uio_desc);
        if (base) {
            ring_is_wc = 1;
            printf("shm: %s phys=0x%llx\n", uio_desc, (unsigned long long)phys);
            fflush(stdout);
        } else {
            const char *ms = getenv("VOODOO_MEM_SYNC");
            int mem_flags = (ms && ms[0] == '1') ? (O_RDWR | O_SYNC) : O_RDWR;
            int fd = open("/dev/mem", mem_flags); if (fd < 0) { perror("/dev/mem"); return 1; }
            ring_is_wc = 0;
            printf("shm: /dev/mem phys=0x%llx mode=%s\n", (unsigned long long)phys,
                   (mem_flags & O_SYNC) ? "O_SYNC(Device-nGnRE)" : "no-map(Device-nGnRE)");
            fflush(stdout);
            base = mmap(NULL, VSHM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)phys);
            if (base == MAP_FAILED) { perror("mmap /dev/mem"); return 1; }
        }
        printf("backend=phys addr=0x%llx iomem=reserved-ok wc=%d\n", phys, ring_is_wc);
    } else { fprintf(stderr, "need --shm or --phys\n"); return 1; }
    hdr = (vshm_hdr_t *)(base + VSHM_HDR_OFF);
    if (hdr->magic != VSHM_MAGIC) {
        if (phys >= 0) { dev_zero32(base, VSHM_HDR_SIZE); vshm_init_header(hdr); }
        else { fprintf(stderr, "bad magic 0x%08x\n", hdr->magic); return 1; }
    }
    tmu_direct = (hdr->flags & 2) ? 1 : 0;
    lfb_direct = (hdr->flags & 1) ? 1 : 0;
    vshm_entry_t *ring = (vshm_entry_t *)(base + VSHM_RING_OFF);
    tmu_mem = base + VSHM_TMU0_OFF; lfb_mem = base + VSHM_LFB_OFF;
    tmu_phys = calloc(1, VSHM_TMU0_SIZE);
    if (!tmu_phys) { fprintf(stderr, "calloc tmu_phys failed\n"); return 1; }
    lfb_phys = calloc(1, VSHM_LFB_SIZE);
    if (!lfb_phys) { fprintf(stderr, "calloc lfb_phys failed\n"); return 1; }
    /* Phase 5N: delay DAEMON_ALIVE_FLAG until after GL init & shader pre-warm */
    if (hdr->fb_width) W = hdr->fb_width;
    if (hdr->fb_height) H = hdr->fb_height;
    lfb_x0 = W; lfb_y0 = H; lfb_x1 = 0; lfb_y1 = 0;
    uint32_t n = hdr->ring_entries ? hdr->ring_entries : VSHM_RING_ENTRIES;
    printf("slice: ring_off=0x%x entries=%u tmu0_off=0x%x lfb_off=0x%x head=%u tail=%u fb=%dx%d\n", hdr->ring_off, n, hdr->tmu0_off, hdr->lfb_off, hdr->head, hdr->tail, W, H);

    gl_init();
    if (use_drm) {
        if (drm_scanout_init(W, H) != 0) { fprintf(stderr, "drm scanout init failed\n"); return 1; }
        glGenTextures(1, &scan_tex);
        glBindTexture(GL_TEXTURE_2D, scan_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, scan_tex, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { fprintf(stderr, "scan texture fbo incomplete\n"); return 1; }
        drm_scanout_set_alpha(follow ? 0 : 65535);
        cur_tex_slot = -1;
    }
    memset(fbi, 0, sizeof fbi); memset(tmu, 0, sizeof tmu);
    for (int i = 0; i < 256; i++) pal[i][0] = pal[i][1] = pal[i][2] = (uint8_t)i, pal[i][3] = 255;

    /* Phase 5N: pre-warm default Mali-400 shaders before asserting DAEMON_ALIVE_FLAG so
     * Glide initSumTables() never races cold shader compilation on the first launch. */
    {
        double pw0 = now_ms();
        fbi[SST_fbzColorPath >> 2] = 0; /* untextured flat/iterated (initSumTables) */
        prog_info *p0 = get_program();
        fbi[SST_fbzColorPath >> 2] = (1u << 27); /* textured */
        (void)get_program();
        tmu[SST_textureMode >> 2] = 1u; /* perspective */
        fbi[SST_fbzColorPath >> 2] = (1u << 27); /* textured + persp */
        (void)get_program();
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glUseProgram(p0->prog);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glFinish();
        memset(fbi, 0, sizeof fbi);
        memset(tmu, 0, sizeof tmu);
        cur_pi = NULL;
        printf("prewarm: compiled %d Mali-400 shaders in %.1f ms\n", prog_compiles, now_ms() - pw0);
        fflush(stdout);
    }
    hdr->flags |= DAEMON_ALIVE_FLAG;
    dma_wmb_flush();

    /* replay: consume [tail, head). Remember the span so bench can replay it. */
    uint32_t start_tail = hdr->tail, end_head = hdr->head;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    uint32_t consumed = 0;
    for (uint32_t i = start_tail; (int32_t)(end_head - i) > 0; i++) {
        __sync_synchronize();
        if (!even_only || (i % 2u) == 0) process_entry(&ring[i % n]);
        consumed++;
        hdr->tail = i + 1;
    }
    flush_pending();
    lfb_composite();
    mgl_flush_batch();
    glFinish();
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double first_ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
    check_gl("replay");
    printf("replay: entries=%u triangles=%u fastfills=%u swaps=%u texwrites=%u lfbwrites=%u texuploads=%u time=%.3f ms\n",
           consumed, n_tri, n_fill, n_swap, n_texw, n_lfbw, tex_uploads, first_ms);
    if (png_path) { double rb = readback_png(png_path); printf("png: %s readback+encode=%.3f ms\n", png_path, rb); }

    if (bench > 0) {
        /* Each bench frame replays the whole recorded span (which ends in swapbufferCMD). */
        double total = 0, worst = 0, best = 1e9;
        uint32_t tri0 = n_tri;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        for (int f = 0; f < bench; f++) {
            for (uint32_t i = start_tail; i != end_head; i++) if (!even_only || (i % 2u) == 0) process_entry(&ring[i % n]);
            flush_pending();
            if (opt_finish) glFinish();
        }
        glFinish();
        {
            clock_gettime(CLOCK_MONOTONIC, &t1);
            double ms = ((t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6) / bench;
            total += ms; worst = best = ms;
        }
        check_gl("bench");
        double avg = total;
        printf("bench: frames=%d render-only avg=%.3f ms/frame (%.1f FPS) best=%.3f worst=%.3f triangles/frame=%u\n",
               bench, avg, 1000.0 / avg, best, worst, (n_tri - tri0) / (uint32_t)bench);
        if (use_drm) drm_scanout_dump("/tmp/voodoo-phase4/scanout-preread.ppm");
        double rb = readback_png(NULL);
        printf("bench: readback-only (glFinish+glReadPixels, no encode) = %.3f ms; render+readback = %.3f ms (%.1f FPS)\n", rb, avg + rb, 1000.0 / (avg + rb));
        if (png_path) { char p2[512]; snprintf(p2, sizeof p2, "%s", png_path); readback_png(p2); }
        printf("opt: batch=%d cache=%d spec=%d finish_each_swap=%d batches=%u draws=%u texuploads=%u cache_hits=%u misses=%u revalidations=%u shader_compiles=%d\n", opt_batch, opt_cache, opt_spec, opt_finish, n_batches, n_draws, tex_uploads, tex_cache_hits, tex_cache_misses, tex_revalidations, prog_compiles);
    }
    if (follow) {
        live_mode = 1;
        signal(SIGINT, live_sig); signal(SIGTERM, live_sig);
        if (hdr->head == hdr->tail) {
            /* Blocker 3 fix: clear stale voodoo_active/fbiInit0 left in DDR4
             * from previous runs so plane 37 does not lock onto saved_fb (MiSTer menu). */
            hdr->voodoo_active = 0;
            hdr->fbiInit[0] = 0;
            dma_wmb_flush();
        }
        uint32_t tail = hdr->tail;
        uint32_t idx = tail % n;
        uint32_t swaps_at_report = n_swap, consumed_live = consumed;
        double lfb_front_idle_since = 0.0;
        struct timespec last, now;
        clock_gettime(CLOCK_MONOTONIC, &last);
        printf("live: following ring head=%u tail=%u voodoo_active=%u\n", hdr->head, tail, hdr->voodoo_active); fflush(stdout);
        live_visibility();
        while (!live_stop) {
            volatile uint32_t *flags_p = (volatile uint32_t *)&hdr->flags;
            uint32_t fl = *flags_p;
            if (!(fl & DAEMON_ALIVE_FLAG)) {
                tail = hdr->tail;
                idx = tail % n;
                tmu_direct = (fl & 2u) ? 1 : 0;
                lfb_direct = (fl & 1u) ? 1 : 0;
                *flags_p = fl | DAEMON_ALIVE_FLAG;
                dma_wmb_flush();
                printf("live: re-asserted DAEMON_ALIVE_FLAG (PL reset? head=%u tail=%u)\n", hdr->head, tail);
                fflush(stdout);
            }
            uint32_t head = __atomic_load_n(&hdr->head, __ATOMIC_ACQUIRE);
            int32_t avail = (int32_t)(head - tail);
            if (avail <= 0) {
                /* Direct front-buffer LFB writes (writeBufSelect == 0) without a swapbufferCMD:
                 * once the ring has been idle for >= 16 ms after at least one swap, present them. */
                if (lfb_dirty && n_swap > 0 && use_drm && hdr->voodoo_active &&
                    (((fbi[SST_lfbMode >> 2] >> 4) & 3u) == 0u)) {
                    double tnow = now_ms();
                    if (lfb_front_idle_since == 0.0) {
                        lfb_front_idle_since = tnow;
                    } else if (tnow - lfb_front_idle_since >= 16.0) {
                        flush_pending();
                        lfb_composite();
                        drm_scanout_blit(scan_tex, W, H);
                        drm_scanout_present(0);
                        drm_presented = 1;
                        if (live_mode) live_visibility();
                        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
                        glViewport(0, 0, W, H);
    cached_inv_w2 = 2.0f / (float)W;
    cached_inv_h2 = 2.0f / (float)H;
                        cur_pi = NULL;
                        cur_tex_slot = -1;
                        gl_state_valid = 0;
                        vbo_attribs_bound = 0;
                        glEnableVertexAttribArray(1);
                        glEnableVertexAttribArray(2);
                        glEnableVertexAttribArray(3);
                        glEnableVertexAttribArray(4);
                        lfb_front_idle_since = 0.0;
                    }
                } else {
                    lfb_front_idle_since = 0.0;
                }
                if (live_mode) live_visibility();
                hdr->cons_heartbeat++;
                double ti0 = now_ms();
                if (hdr->voodoo_active) {
                    /* Brief spin-poll (~200 us) before sleeping to eliminate usleep(15) wake latency
                     * when guest polls sync_req or streams FIFO bursts. */
                    int woke = 0;
                    for (int spin = 0; spin < 4096; spin++) {
                        if (__atomic_load_n(&hdr->head, __ATOMIC_ACQUIRE) != tail) { woke = 1; break; }
#if defined(__aarch64__)
                        __asm__ volatile("yield" ::: "memory");
#elif defined(__x86_64__)
                        __asm__ volatile("pause" ::: "memory");
#endif
                        if ((spin & 63) == 63 && (now_ms() - ti0) >= 0.20) break;
                    }
                    if (!woke) usleep(15);
                } else {
                    usleep(200);
                }
                prof_idle_ms += (now_ms() - ti0);
            } else {
                dma_rmb();
                lfb_front_idle_since = 0.0;
                if ((uint32_t)avail > prof_max_lag) prof_max_lag = (uint32_t)avail;
                uint32_t lim = (uint32_t)avail > 65536u ? 65536u : (uint32_t)avail;
                uint64_t chunk[2048];
                uint32_t b = 0;
                uint32_t next_tail_b = 2048u;
                while (b < lim) {
                    uint32_t cnt = lim - b;
                    if (cnt > 2048u) cnt = 2048u;
                    double tr0 = now_ms();
                    uint32_t first = n - idx;
                    uint32_t c1 = (first >= cnt) ? cnt : first;
                    ring_copy_u64(chunk, (const volatile uint64_t *)&ring[idx], c1);
                    idx += c1;
                    if (idx == n) idx = 0;
                    if (c1 < cnt) {
                        uint32_t rem = cnt - c1;
                        ring_copy_u64(chunk + c1, (const volatile uint64_t *)&ring[0], rem);
                        idx = rem;
                    }
                    double tr1 = now_ms();
                    prof_ring_rd_ms += (tr1 - tr0);
                    double fl_before = prof_flush_ms, bl_before = prof_blit_ms, pr_before = prof_present_ms, lf_before = prof_lfb_ms;
                    int log_active = (verbose || live_log != NULL);
                    consume_ring_chunk(chunk, cnt, even_only, log_active, &tail, &consumed_live, &b, &next_tail_b);
                    double tr2 = now_ms();
                    double sub_ms = (prof_flush_ms - fl_before) + (prof_blit_ms - bl_before) + (prof_present_ms - pr_before) + (prof_lfb_ms - lf_before);
                    double parse_dt = (tr2 - tr1) - sub_ms;
                    if (parse_dt > 0.0) prof_parse_ms += parse_dt;
                }
                publish_tail(tail);
            }
            clock_gettime(CLOCK_MONOTONIC, &now);
            double dt = (now.tv_sec - last.tv_sec) + (now.tv_nsec - last.tv_nsec) / 1e9;
            if (dt >= 5.0) {
                printf("live: t+%.0fs head=%u tail=%u consumed=%u swaps=%u (+%u) tris=%u mgl_draws=%u mgl_verts=%u mgl_swaps=%u mgl_bad=%u active=%u fbiInit0=0x%08x dropped=%u gl_errors=%u shown=%d\n",
                       dt, hdr->head, hdr->tail, consumed_live, n_swap, n_swap - swaps_at_report, n_tri, mgl_draws, mgl_verts, mgl_swaps, mgl_bad, hdr->voodoo_active, hdr->fbiInit[0], hdr->prod_dropped, gl_err_count, live_shown);
                fflush(stdout);
                swaps_at_report = n_swap;
                last = now;
            }
        }
        flush_pending();
        lfb_composite();
        glFinish();
        *(volatile uint32_t *)&hdr->flags &= ~DAEMON_ALIVE_FLAG;
        dma_wmb_flush();
        pace_print();
        printf("prof: swaps=%u n_lfb_sync=%u n_nop=%u blit_ms=%.1f (%.2f/f) present_ms=%.1f (%.2f/f) batches=%u draws=%u texuploads=%u hits=%u misses=%u shaders=%d rekey=%u fdirty=%u subimg=%u\n",
               n_swap, n_lfb_sync, n_nop_cmds, prof_blit_ms, n_swap ? prof_blit_ms / n_swap : 0.0, prof_present_ms, n_swap ? prof_present_ms / n_swap : 0.0, n_batches, n_draws, tex_uploads, tex_cache_hits, tex_cache_misses, prog_compiles, tex_content_rekeys, tex_false_dirty_skips, tex_subimage_reuses);
        printf("prof_detail: ring_rd=%.1fms (%.2f/f) parse=%.1fms (%.2f/f) gl_flush=%.1fms (%.2f/f) lfb_comp=%.1fms (%.2f/f) idle=%.1fms (%.2f/f) max_lag=%u swaps_with_lag=%u vbo_ring=%d wc=%d\n",
               prof_ring_rd_ms, n_swap ? prof_ring_rd_ms / n_swap : 0.0,
               prof_parse_ms, n_swap ? prof_parse_ms / n_swap : 0.0,
               prof_flush_ms, n_swap ? prof_flush_ms / n_swap : 0.0,
               prof_lfb_ms, n_swap ? prof_lfb_ms / n_swap : 0.0,
               prof_idle_ms, n_swap ? prof_idle_ms / n_swap : 0.0,
               prof_max_lag, prof_swaps_with_lag, use_vbo_ring, ring_is_wc);
        printf("live: stopped head=%u tail=%u consumed=%u swaps=%u tris=%u fastfills=%u lfbwrites=%u texwrites=%u alt_remap=%u gl_errors=%u active=%u\n",
               hdr->head, hdr->tail, consumed_live, n_swap, n_tri, n_fill, n_lfbw, n_texw, n_alt_remap, gl_err_count, hdr->voodoo_active);
        printf("hist: lfb=%u tex=%u other=%u\n", hist_lfb, hist_tex, hist_other);
        for (int i = 0; i < 1024; i++) if (hist_reg[i]) printf("hist: reg off=0x%03x chip=%u count=%u\n", (i & 0xff) << 2, (i >> 8) & 3, hist_reg[i]);
        if (live_log) fclose(live_log);
        if (png_path) readback_png(png_path);
        consumed = consumed_live;
    }
    hdr->triangles = n_tri; hdr->gl_errors = gl_err_count; hdr->cons_cmds = consumed;
    if (use_drm) { if (!follow) drm_scanout_dump("/tmp/voodoo-phase4/scanout.ppm"); drm_scanout_shutdown(); }
    printf("passthrough_tris=%u vp_bad=%u mgl_draws=%u mgl_verts=%u mgl_swaps=%u mgl_bad=%u mgl_flushes=%u\n",
           n_vp_tris, n_vp_bad, mgl_draws, mgl_verts, mgl_swaps, mgl_bad, mgl_flushes);
    printf("summary: gl_errors=%u frames=%u mgl_draws=%u mgl_verts=%u mgl_swaps=%u mgl_bad=%u\n",
           gl_err_count, n_swap, mgl_draws, mgl_verts, mgl_swaps, mgl_bad);
    (void)follow;
    return gl_err_count ? 3 : 0;
}

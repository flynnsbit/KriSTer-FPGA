/* test_mgl_offline.c - End-to-end offline verification of mgl_sage.c -> mgl_proto.h -> mgl_backend.inc
 *
 * Compiles the real guest packet emitter (mgl_sage.c with -DMGL_HOST_TEST) and pipes every
 * emitted u32 register write directly into the real Mali-400 backend parser (daemon/mgl_backend.inc
 * with -DMGL_OFFLINE_TEST) backed by a strict verifying mock GLES2 layer.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <math.h>
#include <assert.h>

/* Minimal GLES2 types/enums for mock GLES2 */
typedef unsigned int   GLenum;
typedef unsigned char  GLboolean;
typedef unsigned int   GLbitfield;
typedef int            GLint;
typedef int            GLsizei;
typedef unsigned int   GLuint;
typedef float          GLfloat;
typedef ptrdiff_t      GLsizeiptr;
typedef char           GLchar;

#define GL_VERTEX_SHADER   0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_LINK_STATUS     0x8B82
#define GL_ARRAY_BUFFER    0x8892
#define GL_STREAM_DRAW     0x88E0
#define GL_FLOAT           0x1406
#define GL_TEXTURE0        0x84C0
#define GL_TEXTURE1        0x84C1

#include "mgl_proto.h"

/* ---------------- Strict Verifying Mock GLES2 ---------------- */
static int W = 640, H = 480;

typedef struct {
    GLenum mode;
    int    count;
    float  mvp[16];
    float  alpha_ref;
    char   fs_src[2048];
    struct { float x, y, z, u0, v0, u1, v1; uint32_t rgba; } *verts;
} MockDrawRec;

static MockDrawRec mock_draws[64];
static int         mock_draw_n = 0;

static char        mock_last_vs[1024];
static char        mock_last_fs[2048];
static char        mock_prog_fs[64][2048];
static GLuint      mock_next_prog = 1;
static GLuint      mock_cur_prog = 0;
static GLuint      mock_next_tex = 100;
static GLuint      mock_next_buf = 1;

static float       mock_mvp[16];
static float       mock_texmat[16];
static float       mock_alpha_ref = 0.0f;

static uint8_t    *mock_vbo_data = NULL;
static size_t      mock_vbo_size = 0;

/* Track last glTexImage2D / glTexSubImage2D / glTexParameteri */
typedef struct {
    int      level, w, h, xoff, yoff;
    GLenum   ifmt, fmt, type;
    uint8_t *rgba;
    size_t   rgba_len;
    GLenum   min_filter, mag_filter, wrap_s, wrap_t;
} MockTexState;

static MockTexState mock_tex_state[512];
static GLuint       mock_bound_tex[2] = { 0, 0 };
static int          mock_active_unit = 0;

static int    mock_vp[4];
static int    mock_scissor[4];
static int    mock_en_depth, mock_en_blend, mock_en_cull, mock_en_scissor;
static GLenum mock_depth_func, mock_blend_src, mock_blend_dst, mock_cull_face, mock_front_face;
static int    mock_depth_mask;
static float  mock_depth_near, mock_depth_far;
static int    mock_col_mask[4];
static float  mock_clear_col[4], mock_clear_depth;
static GLbitfield mock_last_clear_mask;
static int    mock_swaps = 0;
static uint32_t mock_last_swap_interval = 999;

static GLuint compile(GLenum type, const char *src) {
    if (type == GL_VERTEX_SHADER) {
        snprintf(mock_last_vs, sizeof(mock_last_vs), "%s", src);
        return 1;
    } else {
        snprintf(mock_last_fs, sizeof(mock_last_fs), "%s", src);
        return 2;
    }
}
static GLuint glCreateProgram(void) { return mock_next_prog++; }
static void glAttachShader(GLuint p, GLuint s) { (void)p; (void)s; }
static void glBindAttribLocation(GLuint p, GLuint idx, const char *n) { (void)p; (void)idx; (void)n; }
static void glLinkProgram(GLuint p) {
    assert(p < 64);
    snprintf(mock_prog_fs[p], sizeof(mock_prog_fs[p]), "%s", mock_last_fs);
}
static void glGetProgramiv(GLuint p, GLenum pname, GLint *params) { (void)p; (void)pname; *params = 1; }
static void glGetProgramInfoLog(GLuint p, GLsizei m, GLsizei *l, GLchar *b) { (void)p;(void)m;(void)l;b[0]=0; }
static void glDeleteShader(GLuint s) { (void)s; }
static GLint glGetUniformLocation(GLuint p, const char *n) {
    (void)p;
    if (!strcmp(n, "u_mvp")) return 1;
    if (!strcmp(n, "u_texmat")) return 2;
    if (!strcmp(n, "u_tex0")) return 3;
    if (!strcmp(n, "u_tex1")) return 4;
    if (!strcmp(n, "u_alpha_ref")) return 5;
    return -1;
}
static void glUseProgram(GLuint p) { mock_cur_prog = p; }
static void glUniformMatrix4fv(GLint loc, GLsizei cnt, GLboolean tr, const GLfloat *v) {
    assert(cnt == 1 && tr == GL_FALSE);
    if (loc == 1) memcpy(mock_mvp, v, sizeof(mock_mvp));
    if (loc == 2) memcpy(mock_texmat, v, sizeof(mock_texmat));
}
static void glUniform1f(GLint loc, GLfloat v) { if (loc == 5) mock_alpha_ref = v; }
static void glUniform1i(GLint loc, GLint v) { (void)loc; (void)v; }
static void glGenBuffers(GLsizei n, GLuint *b) { for (int i = 0; i < n; i++) b[i] = mock_next_buf++; }
static void glBindBuffer(GLenum t, GLuint b) { assert(t == GL_ARRAY_BUFFER); (void)b; }
static void glBufferData(GLenum t, GLsizeiptr sz, const void *d, GLenum u) {
    assert(t == GL_ARRAY_BUFFER && u == GL_STREAM_DRAW);
    free(mock_vbo_data);
    mock_vbo_data = (uint8_t *)malloc((size_t)sz);
    memcpy(mock_vbo_data, d, (size_t)sz);
    mock_vbo_size = (size_t)sz;
}
static void glEnableVertexAttribArray(GLuint i) { (void)i; }
static void glDisableVertexAttribArray(GLuint i) { (void)i; }
static void glVertexAttribPointer(GLuint i, GLint s, GLenum t, GLboolean n, GLsizei st, const void *p) {
    (void)i;(void)s;(void)t;(void)n;(void)st;(void)p;
}
static void glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    assert(first == 0 && count > 0);
    assert(mock_draw_n < 64);
    MockDrawRec *r = &mock_draws[mock_draw_n++];
    r->mode = mode;
    r->count = count;
    memcpy(r->mvp, mock_mvp, sizeof(mock_mvp));
    r->alpha_ref = mock_alpha_ref;
    snprintf(r->fs_src, sizeof(r->fs_src), "%s", mock_prog_fs[mock_cur_prog]);
    assert((size_t)count * 32u <= mock_vbo_size);
    r->verts = malloc((size_t)count * 32u);
    memcpy(r->verts, mock_vbo_data, (size_t)count * 32u);
}
static void glViewport(GLint x, GLint y, GLsizei w, GLsizei h) { mock_vp[0]=x; mock_vp[1]=y; mock_vp[2]=w; mock_vp[3]=h; }
static void glScissor(GLint x, GLint y, GLsizei w, GLsizei h) { mock_scissor[0]=x; mock_scissor[1]=y; mock_scissor[2]=w; mock_scissor[3]=h; }
static void glEnable(GLenum c) {
    if (c == GL_DEPTH_TEST) mock_en_depth = 1;
    else if (c == GL_BLEND) mock_en_blend = 1;
    else if (c == GL_CULL_FACE) mock_en_cull = 1;
    else if (c == GL_SCISSOR_TEST) mock_en_scissor = 1;
    else assert(0 && "Invalid GLES2 glEnable cap!");
}
static void glDisable(GLenum c) {
    if (c == GL_DEPTH_TEST) mock_en_depth = 0;
    else if (c == GL_BLEND) mock_en_blend = 0;
    else if (c == GL_CULL_FACE) mock_en_cull = 0;
    else if (c == GL_SCISSOR_TEST) mock_en_scissor = 0;
    else assert(0 && "Invalid GLES2 glDisable cap!");
}
static void glDepthFunc(GLenum f) { mock_depth_func = f; }
static void glDepthMask(GLboolean f) { mock_depth_mask = f ? 1 : 0; }
static void glDepthRangef(GLfloat n, GLfloat f) { mock_depth_near = n; mock_depth_far = f; }
static void glBlendFunc(GLenum s, GLenum d) { mock_blend_src = s; mock_blend_dst = d; }
static void glCullFace(GLenum m) { mock_cull_face = m; }
static void glFrontFace(GLenum m) { mock_front_face = m; }
static void glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) {
    mock_col_mask[0]=r; mock_col_mask[1]=g; mock_col_mask[2]=b; mock_col_mask[3]=a;
}
static void glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) {
    mock_clear_col[0]=r; mock_clear_col[1]=g; mock_clear_col[2]=b; mock_clear_col[3]=a;
}
static void glClearDepthf(GLfloat d) { mock_clear_depth = d; }
static void glClear(GLbitfield m) { mock_last_clear_mask = m; }
static void glActiveTexture(GLenum t) {
    assert(t == GL_TEXTURE0 || t == GL_TEXTURE1);
    mock_active_unit = (int)(t - GL_TEXTURE0);
}
static void glGenTextures(GLsizei n, GLuint *t) { for (int i = 0; i < n; i++) t[i] = mock_next_tex++; }
static void glDeleteTextures(GLsizei n, const GLuint *t) { (void)n; (void)t; }
static void glBindTexture(GLenum tgt, GLuint id) {
    assert(tgt == GL_TEXTURE_2D);
    mock_bound_tex[mock_active_unit] = id;
}
static void glPixelStorei(GLenum p, GLint v) { assert(p == GL_UNPACK_ALIGNMENT && (v == 1 || v == 4)); }
static void glTexParameteri(GLenum tgt, GLenum p, GLint v) {
    assert(tgt == GL_TEXTURE_2D);
    /* Strictly verify GLES2 validity: GL_CLAMP (0x2900) is ILLEGAL in GLES2! */
    assert((GLenum)v != GL_CLAMP && "GL_CLAMP is illegal in GLES2!");
    GLuint id = mock_bound_tex[mock_active_unit];
    assert(id < 512);
    if (p == GL_TEXTURE_MIN_FILTER) mock_tex_state[id].min_filter = (GLenum)v;
    else if (p == GL_TEXTURE_MAG_FILTER) mock_tex_state[id].mag_filter = (GLenum)v;
    else if (p == GL_TEXTURE_WRAP_S) mock_tex_state[id].wrap_s = (GLenum)v;
    else if (p == GL_TEXTURE_WRAP_T) mock_tex_state[id].wrap_t = (GLenum)v;
    else assert(0 && "Unknown GLES2 glTexParameteri pname");
}
static void glTexImage2D(GLenum tgt, GLint level, GLint ifmt, GLsizei w, GLsizei h,
                         GLint border, GLenum fmt, GLenum type, const void *px) {
    assert(tgt == GL_TEXTURE_2D && border == 0);
    assert(ifmt == GL_RGBA && fmt == GL_RGBA && type == GL_UNSIGNED_BYTE);
    GLuint id = mock_bound_tex[mock_active_unit];
    assert(id < 512);
    MockTexState *ts = &mock_tex_state[id];
    ts->level = level; ts->w = w; ts->h = h; ts->ifmt = (GLenum)ifmt; ts->fmt = fmt; ts->type = type;
    free(ts->rgba);
    ts->rgba = NULL; ts->rgba_len = 0;
    if (px && w > 0 && h > 0) {
        ts->rgba_len = (size_t)w * (size_t)h * 4u;
        ts->rgba = (uint8_t *)malloc(ts->rgba_len);
        memcpy(ts->rgba, px, ts->rgba_len);
    }
}
static void glTexSubImage2D(GLenum tgt, GLint level, GLint xo, GLint yo, GLsizei w, GLsizei h,
                            GLenum fmt, GLenum type, const void *px) {
    assert(tgt == GL_TEXTURE_2D && fmt == GL_RGBA && type == GL_UNSIGNED_BYTE && px != NULL);
    GLuint id = mock_bound_tex[mock_active_unit];
    assert(id < 512);
    MockTexState *ts = &mock_tex_state[id];
    ts->level = level; ts->xoff = xo; ts->yoff = yo; ts->w = w; ts->h = h;
    free(ts->rgba);
    ts->rgba_len = (size_t)w * (size_t)h * 4u;
    ts->rgba = (uint8_t *)malloc(ts->rgba_len);
    memcpy(ts->rgba, px, ts->rgba_len);
}

static void mgl_test_on_swap(uint32_t interval) {
    mock_swaps++;
    mock_last_swap_interval = interval;
}

/* Include the REAL Mali-400 backend parser directly! */
#define MGL_OFFLINE_TEST 1
#include "daemon/mgl_backend.inc"

/* Include the REAL guest MiniGL packet emitter directly (prefixed with guest_*)! */
static uint64_t total_dwords_sent = 0;
void mgl_host_emit_u32(uint32_t val) {
    total_dwords_sent++;
    int handled = mgl_reg(MGL_REG_PORT, val);
    assert(handled == 1);
}
#define MGL_HOST_TEST 1
#include "mgl_sage.c"

/* ---------------- Test Helpers ---------------- */
static int feq(float a, float b, float eps) { return fabsf(a - b) <= eps; }

static void ref_mat_mul(float out[16], const float a[16], const float b[16]) {
    float r[16];
    for (int c = 0; c < 4; c++)
        for (int row = 0; row < 4; row++)
            r[c*4+row] = a[0+row]*b[c*4+0] + a[4+row]*b[c*4+1] + a[8+row]*b[c*4+2] + a[12+row]*b[c*4+3];
    memcpy(out, r, sizeof(r));
}

static void ref_rotate(float m[16], float deg, float x, float y, float z) {
    float len = sqrtf(x*x + y*y + z*z);
    x /= len; y /= len; z /= len;
    float rad = deg * (float)(M_PI / 180.0);
    float s = sinf(rad), c = cosf(rad), t = 1.0f - c;
    float r[16] = {
        x*x*t + c,   y*x*t + z*s, x*z*t - y*s, 0,
        x*y*t - z*s, y*y*t + c,   y*z*t + x*s, 0,
        x*z*t + y*s, y*z*t - x*s, z*z*t + c,   0,
        0,           0,           0,           1
    };
    ref_mat_mul(m, m, r);
}

static float tri_area2d(float ax, float ay, float bx, float by, float cx, float cy) {
    return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
}

int main(void) {
    printf("=== MiniGL Offline End-to-End Verification ===\n");

    /* 1. Trig & sqrt precision sweep vs libm */
    for (int deg = -720; deg <= 720; deg += 7) {
        float s, c;
        mgl_sincos_deg((float)deg, &s, &c);
        float rs = sinf((float)deg * (float)(M_PI / 180.0));
        float rc = cosf((float)deg * (float)(M_PI / 180.0));
        assert(feq(s, rs, 1e-6f) && feq(c, rc, 1e-6f));
    }
    for (float v = 0.01f; v < 1000.0f; v *= 1.73f) {
        assert(feq(mgl_sqrtf(v), sqrtf(v), 1e-5f * sqrtf(v)));
    }
    printf("[PASS] Freestanding trig & sqrt match libm within 1e-6\n");

    /* 2. Lifecycle, strings, GetProcAddress, GetIntegerv */
    int bpp = guest_sage_init();
    assert(bpp == 16);
    void *ctx = guest_sage_open(1, 5, 6, 5, 0, 16, 0, 0);
    assert(ctx != NULL);
    assert(guest_sage_bind(ctx, (void *)0xb16b00b5u, 640, 480) == 0);
    assert(mgl_active == 1 && mgl_bad == 0);
    assert(mock_vp[0] == 0 && mock_vp[1] == 0 && mock_vp[2] == 640 && mock_vp[3] == 480);

    assert(guest_sage_GetProcAddress("glActiveTextureARB") == (void *)&guest_glActiveTextureARB);
    assert(guest_sage_GetProcAddress("glMultiTexCoord2fARB") == (void *)&guest_glMultiTexCoord2fARB);
    assert(guest_sage_GetProcAddress("_glBegin") == (void *)&guest_glBegin);
    assert(guest_sage_GetProcAddress("glNonExistent") == NULL);
    assert(strstr((const char *)guest_glGetString(GL_RENDERER), "SAGE Glide") != NULL);
    assert(strcmp((const char *)guest_glGetString(GL_EXTENSIONS), "") == 0);
    GLint max_tex = 0;
    guest_glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_tex);
    assert(max_tex == 256);
    printf("[PASS] SAGE lifecycle, GetProcAddress, GL strings & queries\n");

    /* 3. Matrix math: Ortho + Frustum + Quake R_SetupGL Modelview chain + Push/Pop */
    guest_glViewport(0, 0, 640, 480);
    guest_glMatrixMode(GL_PROJECTION);
    guest_glLoadIdentity();
    guest_glOrtho(0.0, 640.0, 480.0, 0.0, -99999.0, 99999.0);
    float ortho_got[16];
    guest_glGetFloatv(GL_PROJECTION_MATRIX, ortho_got);
    assert(feq(ortho_got[0], 2.0f / 640.0f, 1e-6f));
    assert(feq(ortho_got[5], -2.0f / 480.0f, 1e-6f));
    assert(feq(ortho_got[12], -1.0f, 1e-6f));
    assert(feq(ortho_got[13],  1.0f, 1e-6f));
    assert(feq(ortho_got[15],  1.0f, 1e-6f));

    guest_glLoadIdentity();
    guest_glFrustum(-4.0, 4.0, -3.0, 3.0, 4.0, 4096.0);
    float frust_got[16];
    guest_glGetFloatv(GL_PROJECTION_MATRIX, frust_got);
    float ref_proj[16] = {
        1.0f, 0, 0, 0,
        0, 4.0f/3.0f, 0, 0,
        0, 0, -(4096.0f+4.0f)/(4096.0f-4.0f), -1.0f,
        0, 0, (-2.0f*4096.0f*4.0f)/(4096.0f-4.0f), 0
    };
    for (int i = 0; i < 16; i++) assert(feq(frust_got[i], ref_proj[i], 1e-5f));

    guest_glMatrixMode(GL_MODELVIEW);
    guest_glLoadIdentity();
    guest_glPushMatrix();
    guest_glRotatef(-90.0f, 1.0f, 0.0f, 0.0f);
    guest_glRotatef(90.0f, 0.0f, 0.0f, 1.0f);
    guest_glRotatef(-15.0f, 0.0f, 1.0f, 0.0f);
    guest_glRotatef(-135.0f, 0.0f, 0.0f, 1.0f);
    guest_glTranslatef(-100.0f, -200.0f, -50.0f);
    guest_glScalef(2.0f, 3.0f, 4.0f);

    float ref_mv[16] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };
    ref_rotate(ref_mv, -90.0f, 1, 0, 0);
    ref_rotate(ref_mv,  90.0f, 0, 0, 1);
    ref_rotate(ref_mv, -15.0f, 0, 1, 0);
    ref_rotate(ref_mv, -135.0f, 0, 0, 1);
    float tr[16] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, -100,-200,-50,1 };
    ref_mat_mul(ref_mv, ref_mv, tr);
    float sc[16] = { 2,0,0,0, 0,3,0,0, 0,0,4,0, 0,0,0,1 };
    ref_mat_mul(ref_mv, ref_mv, sc);

    float mv_got[16];
    guest_glGetFloatv(GL_MODELVIEW_MATRIX, mv_got);
    for (int i = 0; i < 16; i++) assert(feq(mv_got[i], ref_mv[i], 1e-4f));

    float ref_mvp[16];
    ref_mat_mul(ref_mvp, ref_proj, ref_mv);
    /* Trigger a draw + flush to verify daemon's u_mvp uniform! */
    guest_glBegin(GL_TRIANGLES);
    guest_glColor3f(1.0f, 0.5f, 0.25f);
    guest_glVertex3f(1, 2, 3);
    guest_glVertex3f(4, 5, 6);
    guest_glVertex3f(7, 8, 9);
    guest_glEnd();
    guest_glPopMatrix(); /* lazy on guest: does NOT emit MGL_OP_MATRIX until next draw! */
    assert(mock_draw_n == 0);
    guest_glBegin(GL_TRIANGLES); /* emits popped identity MV -> flushes draw 0 with ref_mvp! */
    guest_glVertex3f(0, 0, -10);
    guest_glVertex3f(1, 0, -10);
    guest_glVertex3f(0, 1, -10);
    guest_glEnd();
    assert(mock_draw_n == 1);
    for (int i = 0; i < 16; i++) assert(feq(mock_draws[0].mvp[i], ref_mvp[i], 1e-4f));
    guest_glGetFloatv(GL_MODELVIEW_MATRIX, mv_got);
    assert(feq(mv_got[0], 1.0f, 1e-6f) && feq(mv_got[12], 0.0f, 1e-6f));
    /* Flush draw 1 via glClear and verify its MVP == ref_proj * I == ref_proj */
    guest_glClear(GL_DEPTH_BUFFER_BIT);
    assert(mock_draw_n == 2);
    for (int i = 0; i < 16; i++) assert(feq(mock_draws[1].mvp[i], ref_proj[i], 1e-5f));
    printf("[PASS] Matrix math (Ortho, Frustum, Quake R_SetupGL MV, Push/Pop, daemon MVP)\n");

    /* 4. Textures: internalfmt=1 (LUMINANCE NPOT align=1), internalfmt=3 (RGB5), internalfmt=4 (RGBA mipmapped), SubImage2D */
    /* 4a: internalfmt=1, GL_LUMINANCE, align=1, 5x3 NPOT + GL_CLAMP wrap */
    guest_glBindTexture(GL_TEXTURE_2D, 10);
    guest_glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    uint8_t lum5x3[15];
    for (int i = 0; i < 15; i++) lum5x3[i] = (uint8_t)(10 + i * 15);
    guest_glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (float)GL_CLAMP);
    guest_glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, (float)GL_LINEAR_MIPMAP_LINEAR);
    guest_glTexImage2D(GL_TEXTURE_2D, 0, 1, 5, 3, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, lum5x3);
    GLuint g10 = mgl_tex[10].gl_id;
    assert(g10 >= 100 && mgl_tex[10].base_fmt == MGL_BASE_RGB);
    assert(mock_tex_state[g10].w == 5 && mock_tex_state[g10].h == 3);
    assert(mock_tex_state[g10].wrap_s == GL_CLAMP_TO_EDGE); /* NPOT + GL_CLAMP -> CLAMP_TO_EDGE */
    assert(mock_tex_state[g10].min_filter == GL_LINEAR);    /* NPOT/no-mips downgraded to GL_LINEAR */
    for (int i = 0; i < 15; i++) {
        uint8_t *px = &mock_tex_state[g10].rgba[i * 4];
        assert(px[0] == lum5x3[i] && px[1] == lum5x3[i] && px[2] == lum5x3[i] && px[3] == 255);
    }

    /* 4b: glTexSubImage2D on tex 10 (GL_LUMINANCE, align=1, 3x2 at (1,1)) */
    uint8_t sub3x2[6] = { 11, 22, 33, 44, 55, 66 };
    guest_glTexSubImage2D(GL_TEXTURE_2D, 0, 1, 1, 3, 2, GL_LUMINANCE, GL_UNSIGNED_BYTE, sub3x2);
    assert(mock_tex_state[g10].xoff == 1 && mock_tex_state[g10].yoff == 1);
    assert(mock_tex_state[g10].w == 3 && mock_tex_state[g10].h == 2);
    for (int i = 0; i < 6; i++) {
        uint8_t *px = &mock_tex_state[g10].rgba[i * 4];
        assert(px[0] == sub3x2[i] && px[1] == sub3x2[i] && px[2] == sub3x2[i] && px[3] == 255);
    }

    /* 4c: internalfmt=3 (RGB), format=GL_RGBA, 4x4: verify alpha forced to 255 & GL_REPLACE preserves v_col.a */
    guest_glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    guest_glBindTexture(GL_TEXTURE_2D, 11);
    uint8_t rgba4x4[4 * 4 * 4];
    for (int i = 0; i < 16; i++) {
        rgba4x4[i*4+0] = (uint8_t)(i * 10);
        rgba4x4[i*4+1] = (uint8_t)(i * 11);
        rgba4x4[i*4+2] = (uint8_t)(i * 12);
        rgba4x4[i*4+3] = 42; /* should be stripped to 255 for internalfmt=3 */
    }
    guest_glTexImage2D(GL_TEXTURE_2D, 0, 3, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba4x4);
    GLuint g11 = mgl_tex[11].gl_id;
    assert(mgl_tex[11].base_fmt == MGL_BASE_RGB);
    assert(mock_tex_state[g11].rgba[3] == 255 && mock_tex_state[g11].rgba[0] == 0 && mock_tex_state[g11].rgba[4] == 10);

    /* 4d: internalfmt=4 (RGBA), mipmap completeness transition (level 0 -> downgraded, levels 0+1+2 -> mipmapped!) */
    guest_glBindTexture(GL_TEXTURE_2D, 12);
    guest_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
    guest_glTexImage2D(GL_TEXTURE_2D, 0, 4, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba4x4);
    GLuint g12 = mgl_tex[12].gl_id;
    assert(mgl_tex[12].base_fmt == MGL_BASE_RGBA);
    assert(mock_tex_state[g12].rgba[3] == 42);
    assert(mock_tex_state[g12].min_filter == GL_LINEAR); /* incomplete mips -> safe GL_LINEAR */
    guest_glTexImage2D(GL_TEXTURE_2D, 1, 4, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba4x4);
    assert(mock_tex_state[g12].min_filter == GL_LINEAR); /* still missing 1x1 */
    guest_glTexImage2D(GL_TEXTURE_2D, 2, 4, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba4x4);
    assert(mock_tex_state[g12].min_filter == GL_LINEAR_MIPMAP_NEAREST); /* NOW complete! */

    /* 4e: GL_INTENSITY (align=1) & 1x1 GL_LUMINANCE (align=4, exact 1-byte buffer -> ASan verified!) */
    guest_glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    guest_glBindTexture(GL_TEXTURE_2D, 13);
    uint8_t intens[4] = { 77, 88, 99, 111 };
    guest_glTexImage2D(GL_TEXTURE_2D, 0, GL_INTENSITY, 2, 2, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, intens);
    GLuint g13 = mgl_tex[13].gl_id;
    assert(mgl_tex[13].base_fmt == MGL_BASE_RGBA);
    assert(mock_tex_state[g13].rgba[0] == 77 && mock_tex_state[g13].rgba[3] == 77);
    assert(mock_tex_state[g13].rgba[12] == 111 && mock_tex_state[g13].rgba[15] == 111);

    guest_glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    guest_glBindTexture(GL_TEXTURE_2D, 14);
    uint8_t one_byte[1] = { 123 };
    guest_glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, 1, 1, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, one_byte);
    GLuint g14 = mgl_tex[14].gl_id;
    assert(mock_tex_state[g14].rgba[0] == 123 && mock_tex_state[g14].rgba[3] == 255);
    printf("[PASS] Textures: internalfmt 1/3/4/INTENSITY, SubImage2D, align=1/4, NPOT/mipmap safety\n");

    /* 5. Batching + all Quake primitives + exact winding + TexEnv & AlphaFunc shaders */
    guest_glEnable(GL_TEXTURE_2D);
    guest_glBindTexture(GL_TEXTURE_2D, 11); /* RGB no-alpha */
    guest_glTexEnvf(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, (float)GL_REPLACE);
    guest_glEnable(GL_ALPHA_TEST);
    guest_glAlphaFunc(GL_GREATER, 0.666f);
    guest_glEnable(GL_BLEND);
    guest_glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    guest_glEnable(GL_DEPTH_TEST);
    guest_glDepthFunc(GL_LEQUAL);
    guest_glDepthMask(GL_TRUE);
    guest_glDepthRange(0.0, 0.5);
    guest_glEnable(GL_CULL_FACE);
    guest_glCullFace(GL_FRONT);
    guest_glEnable(GL_SCISSOR_TEST);
    guest_glScissor(10, 20, 300, 200);
    guest_glColorMask(1, 1, 1, 0);
    guest_glClearColor(0.1f, 0.2f, 0.3f, 1.0f);
    guest_glClearDepth(1.0);
    guest_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    assert(mock_last_clear_mask == (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT));

    int d_before = mock_draw_n;
    /* 5-vert GL_POLYGON -> 3 tris = 9 verts */
    guest_glBegin(GL_POLYGON);
    guest_glColor4ub(255, 128, 64, 200);
    for (int i = 0; i < 5; i++) {
        guest_glTexCoord2f((float)i * 0.2f, 0.5f);
        guest_glVertex2f((float)i, (float)(i * i));
    }
    guest_glEnd();
    /* 2 GL_QUADS (8 verts) -> 4 tris = 12 verts */
    guest_glBegin(GL_QUADS);
    for (int q = 0; q < 2; q++) {
        guest_glVertex2f(0, 0); guest_glVertex2f(10, 0);
        guest_glVertex2f(10, 10); guest_glVertex2f(0, 10);
    }
    guest_glEnd();
    /* 6-vert GL_TRIANGLE_FAN -> 4 tris = 12 verts */
    guest_glBegin(GL_TRIANGLE_FAN);
    for (int i = 0; i < 6; i++) guest_glVertex3f((float)i, (float)(i & 1), -5.0f);
    guest_glEnd();
    /* 6-vert GL_TRIANGLE_STRIP -> 4 tris = 12 verts (all CCW!) */
    guest_glBegin(GL_TRIANGLE_STRIP);
    guest_glVertex2f(0, 0); guest_glVertex2f(1, 0);
    guest_glVertex2f(0, 1); guest_glVertex2f(1, 1);
    guest_glVertex2f(0, 2); guest_glVertex2f(1, 2);
    guest_glEnd();
    /* 4-vert GL_QUAD_STRIP -> 2 tris = 6 verts (all CCW!) */
    guest_glBegin(GL_QUAD_STRIP);
    guest_glVertex2f(0, 0); guest_glVertex2f(1, 0);
    guest_glVertex2f(0, 1); guest_glVertex2f(1, 1);
    guest_glEnd();

    /* All 5 draw calls MUST still be in the batch until state change or swap! */
    assert(mock_draw_n == d_before);
    guest_sage_swap(0);
    assert(mock_draw_n == d_before + 1);
    assert(mock_swaps == 1 && mock_last_swap_interval == 0);

    MockDrawRec *dr = &mock_draws[d_before];
    assert(dr->mode == GL_TRIANGLES);
    assert(dr->count == 9 + 12 + 12 + 12 + 6); /* 51 verts merged into ONE draw call! */
    assert(feq(dr->alpha_ref, 0.666f, 1e-5f));
    /* RGB tex with GL_REPLACE must preserve v_col.a ("c.rgb = t.rgb;") and have alpha test ">" */
    assert(strstr(dr->fs_src, "c.rgb = t.rgb;") != NULL);
    assert(strstr(dr->fs_src, "if (!(c.a > u_alpha_ref)) discard;") != NULL);
    /* Verify TRIANGLE_STRIP (starts at vert 9+12+12=33) all 4 tris have positive CCW area! */
    for (int t = 0; t < 4; t++) {
        int b = 33 + t * 3;
        float area = tri_area2d(dr->verts[b].x, dr->verts[b].y,
                                dr->verts[b+1].x, dr->verts[b+1].y,
                                dr->verts[b+2].x, dr->verts[b+2].y);
        assert(area > 0.5f);
    }
    /* Verify QUAD_STRIP (starts at vert 45) both tris have positive CCW area! */
    for (int t = 0; t < 2; t++) {
        int b = 45 + t * 3;
        float area = tri_area2d(dr->verts[b].x, dr->verts[b].y,
                                dr->verts[b+1].x, dr->verts[b+1].y,
                                dr->verts[b+2].x, dr->verts[b+2].y);
        assert(area > 0.5f);
    }
    assert(mock_en_depth == 1 && mock_depth_func == GL_LEQUAL && mock_depth_mask == 1);
    assert(feq(mock_depth_near, 0.0f, 1e-6f) && feq(mock_depth_far, 0.5f, 1e-6f));
    assert(mock_en_blend == 1 && mock_blend_src == GL_SRC_ALPHA && mock_blend_dst == GL_ONE_MINUS_SRC_ALPHA);
    assert(mock_en_cull == 1 && mock_cull_face == GL_FRONT);
    assert(mock_en_scissor == 1 && mock_scissor[0] == 10 && mock_scissor[2] == 300);
    assert(mock_col_mask[0] == 1 && mock_col_mask[3] == 0);
    printf("[PASS] Batching (5 draws -> 1 glDrawArrays of 51 verts), winding, shaders, GL state & swap\n");

    /* 6. Mid-batch overflow (>256 verts) for GL_TRIANGLE_STRIP (300 verts) and GL_POLYGON (270 verts) */
    d_before = mock_draw_n;
    guest_glBegin(GL_TRIANGLE_STRIP);
    for (int i = 0; i < 300; i++) {
        guest_glVertex2f((float)(i & 1), (float)(i >> 1));
    }
    guest_glEnd();
    guest_sage_swap(1);
    assert(mock_draw_n == d_before + 1);
    assert(mock_draws[d_before].count == (300 - 2) * 3);
    /* Verify ALL 298 triangles across the 256-vert split maintain identical CCW winding! */
    for (int t = 0; t < 298; t++) {
        int b = t * 3;
        float area = tri_area2d(mock_draws[d_before].verts[b].x, mock_draws[d_before].verts[b].y,
                                mock_draws[d_before].verts[b+1].x, mock_draws[d_before].verts[b+1].y,
                                mock_draws[d_before].verts[b+2].x, mock_draws[d_before].verts[b+2].y);
        assert(area > 0.5f);
    }

    d_before = mock_draw_n;
    guest_glBegin(GL_POLYGON);
    for (int i = 0; i < 270; i++) guest_glVertex2f((float)i, (float)(i + 1));
    guest_glEnd();
    guest_sage_swap(0);
    assert(mock_draw_n == d_before + 1);
    assert(mock_draws[d_before].count == (270 - 2) * 3);
    printf("[PASS] >256-vert mid-batch flush preserves exact counts & winding parity\n");

    /* 7. Multitexture path (MGL_OP_DRAW_MT) & DeleteTextures */
    d_before = mock_draw_n;
    guest_glActiveTextureARB(GL_TEXTURE1_ARB);
    guest_glEnable(GL_TEXTURE_2D);
    guest_glBindTexture(GL_TEXTURE_2D, 12);
    guest_glTexEnvf(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, (float)GL_MODULATE);
    guest_glActiveTextureARB(GL_TEXTURE0_ARB);
    guest_glBegin(GL_TRIANGLES);
    guest_glMultiTexCoord2fARB(GL_TEXTURE0_ARB, 0.1f, 0.2f);
    guest_glMultiTexCoord2fARB(GL_TEXTURE1_ARB, 0.8f, 0.9f);
    guest_glVertex3f(1, 2, 3);
    guest_glVertex3f(4, 5, 6);
    guest_glVertex3f(7, 8, 9);
    guest_glEnd();
    guest_sage_swap(0);
    assert(mock_draw_n == d_before + 1);
    assert(feq(mock_draws[d_before].verts[0].u0, 0.1f, 1e-6f));
    assert(feq(mock_draws[d_before].verts[0].u1, 0.8f, 1e-6f));
    assert(strstr(mock_draws[d_before].fs_src, "u_tex1") != NULL);
    GLuint del_ids[2] = { 10, 12 };
    guest_glDeleteTextures(2, del_ids);
    assert(mgl_tex[10].gl_id == 0 && mgl_tex[12].gl_id == 0);
    printf("[PASS] Multitexture MGL_OP_DRAW_MT & glDeleteTextures\n");

    /* 8. Verify 0 protocol errors across entire real sequence, then verify resync after garbage */
    assert(mgl_bad == 0);
    assert(mgl_swaps == 4);
    mgl_reg(MGL_REG_PORT, 0xDEADBEEFu);
    assert(mgl_bad == 1);
    guest_glViewport(0, 0, 320, 240);
    assert(mgl_bad == 1 && mgl_vp[2] == 320 && mgl_vp[3] == 240);
    guest_sage_shut(ctx);
    guest_sage_fini();
    printf("[PASS] Protocol integrity (0 errors during valid stream; clean resync after stray word)\n");

    printf("ALL OFFLINE TESTS PASSED! dwords=%llu draws=%u verts=%u flushes=%u swaps=%u bad_after_inject=%u\n",
           (unsigned long long)total_dwords_sent, mgl_draws, mgl_verts, mgl_flushes, mgl_swaps, mgl_bad);
    return 0;
}

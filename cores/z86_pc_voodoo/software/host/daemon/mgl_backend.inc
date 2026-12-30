/* mgl_backend.inc - Mali-400 MP2 OpenGL ES 2.0 MiniGL backend for voodoo_daemon_live
 *
 * Included into voodoo_daemon_live.c (next to vp_decoder) and also directly testable
 * on host via -DMGL_OFFLINE_TEST with mock GLES2.
 *
 * Wire protocol: mgl_proto.h (BAR0 + 0x1f0, self-framing "MG"|op, payload_dwords, payload...)
 */
#include "mgl_proto.h"

/* ---------------- Counters & protocol state ---------------- */
static uint32_t mgl_draws   = 0;
static uint32_t mgl_verts   = 0;
static uint32_t mgl_swaps   = 0;
static uint32_t mgl_bad     = 0;
static uint32_t mgl_flushes = 0;
static int      mgl_active  = 0;

enum { MGL_RX_HDR = 0, MGL_RX_LEN = 1, MGL_RX_DATA = 2 };
static int       mgl_rx_state = MGL_RX_HDR;
static uint32_t  mgl_rx_op    = 0;
static uint32_t  mgl_rx_need  = 0;
static uint32_t  mgl_rx_got   = 0;
static uint32_t *mgl_pkt_buf  = NULL;
static uint32_t  mgl_pkt_cap  = 0;

static inline float mgl_u2f(uint32_t u) {
    float f;
    memcpy(&f, &u, 4);
    return f;
}

/* ---------------- Batch vertex buffer ---------------- */
#define MGL_VBATCH_CAP 65536u
typedef struct {
    float    x, y, z;   /* offset 0  */
    float    u0, v0;    /* offset 12 */
    float    u1, v1;    /* offset 20 */
    uint32_t rgba;      /* offset 28 */
} MglBatchVert;         /* 32 bytes  */

static MglBatchVert *mgl_vbatch   = NULL;
static uint32_t      mgl_vb_cnt   = 0;
static GLenum        mgl_vb_prim  = GL_TRIANGLES;
static GLuint        mgl_vbo      = 0;

/* ---------------- MiniGL logical state ---------------- */
static float    mgl_mat_mv[16];
static float    mgl_mat_proj[16];
static float    mgl_mat_tex[16];
static float    mgl_mvp[16];
static int      mgl_mvp_dirty     = 1;
static int      mgl_texmat_ident  = 1;

static int      mgl_vp[4]         = { 0, 0, 640, 480 };
static int      mgl_scissor[4]    = { 0, 0, 640, 480 };
static float    mgl_clear_col[4]  = { 0.0f, 0.0f, 0.0f, 1.0f };
static float    mgl_clear_depth   = 1.0f;
static float    mgl_depth_near    = 0.0f;
static float    mgl_depth_far     = 1.0f;
static GLenum   mgl_depth_func    = GL_LESS;
static uint8_t  mgl_depth_mask    = 1;
static uint8_t  mgl_col_mask[4]   = { 1, 1, 1, 1 };
static GLenum   mgl_blend_src     = GL_ONE;
static GLenum   mgl_blend_dst     = GL_ZERO;
static GLenum   mgl_alpha_func    = GL_ALWAYS;
static float    mgl_alpha_ref     = 0.0f;
static GLenum   mgl_cull_mode     = GL_BACK;
static GLenum   mgl_front_face    = GL_CCW;
static GLenum   mgl_poly_mode     = GL_FILL;
static GLenum   mgl_shade_model   = GL_SMOOTH;

static uint8_t  mgl_en_depth      = 0;
static uint8_t  mgl_en_blend      = 0;
static uint8_t  mgl_en_cull       = 0;
static uint8_t  mgl_en_alpha      = 0;
static uint8_t  mgl_en_scissor    = 0;
static uint8_t  mgl_en_tex2d[2]   = { 0, 0 };
static uint32_t mgl_active_unit   = 0;
static uint32_t mgl_bound_tex[2]  = { 0, 0 };
static GLenum   mgl_tex_env[2]    = { GL_MODULATE, GL_MODULATE };
static int      mgl_hw_dirty      = 1;

/* ---------------- Texture manager ---------------- */
#define MGL_MAX_TEX 4096u
enum {
    MGL_BASE_RGB   = 0, /* RGB / LUMINANCE (no alpha channel) */
    MGL_BASE_RGBA  = 1, /* RGBA / LUMINANCE_ALPHA / INTENSITY (has alpha) */
    MGL_BASE_ALPHA = 2  /* ALPHA only (preserves fragment RGB!) */
};

typedef struct {
    GLuint   gl_id;
    int      w, h;
    int      max_level;
    uint16_t level_mask;
    uint8_t  base_fmt;
    uint32_t orig_ifmt;
    GLenum   min_filter;
    GLenum   mag_filter;
    GLenum   wrap_s;
    GLenum   wrap_t;
    uint8_t  params_dirty;
} MglTex;

static MglTex  mgl_tex[MGL_MAX_TEX];
static uint8_t *mgl_rgba_scratch = NULL;
static size_t   mgl_rgba_cap     = 0;

static inline int mgl_is_pot(int v) {
    return v > 0 && (v & (v - 1)) == 0;
}

static int mgl_mip_complete(const MglTex *t) {
    if (t->w <= 0 || t->h <= 0) return 0;
    if (!mgl_is_pot(t->w) || !mgl_is_pot(t->h)) return 0;
    int m = (t->w > t->h) ? t->w : t->h;
    int levels = 0;
    while ((1 << levels) < m) levels++;
    if (levels > 12) return 0;
    uint16_t need = (uint16_t)((1u << (levels + 1)) - 1u);
    return (t->level_mask & need) == need;
}

static GLenum mgl_map_wrap(GLenum wrap, int npot) {
    if (npot) return GL_CLAMP_TO_EDGE;
    if (wrap == GL_CLAMP || wrap == GL_CLAMP_TO_EDGE) return GL_CLAMP_TO_EDGE;
    if (wrap == GL_REPEAT) return GL_REPEAT;
    return GL_REPEAT;
}

static GLenum mgl_map_min_filter(GLenum f, int allow_mip) {
    switch (f) {
    case GL_NEAREST: return GL_NEAREST;
    case GL_LINEAR:  return GL_LINEAR;
    case GL_NEAREST_MIPMAP_NEAREST:
    case GL_NEAREST_MIPMAP_LINEAR:
        return allow_mip ? f : GL_NEAREST;
    case GL_LINEAR_MIPMAP_NEAREST:
    case GL_LINEAR_MIPMAP_LINEAR:
        return allow_mip ? f : GL_LINEAR;
    default:
        return GL_LINEAR;
    }
}

static GLenum mgl_map_mag_filter(GLenum f) {
    return (f == GL_NEAREST) ? GL_NEAREST : GL_LINEAR;
}

static MglTex *mgl_get_tex(uint32_t id, int create) {
    if (id >= MGL_MAX_TEX) id = id % MGL_MAX_TEX;
    MglTex *t = &mgl_tex[id];
    if (create && t->gl_id == 0) {
        glGenTextures(1, &t->gl_id);
        t->w = 0; t->h = 0;
        t->max_level = -1;
        t->level_mask = 0;
        t->base_fmt = MGL_BASE_RGBA;
        t->orig_ifmt = GL_RGBA;
        t->min_filter = GL_NEAREST_MIPMAP_LINEAR;
        t->mag_filter = GL_LINEAR;
        t->wrap_s = GL_REPEAT;
        t->wrap_t = GL_REPEAT;
        t->params_dirty = 1;
    }
    return t;
}

static void mgl_apply_tex_params(MglTex *t) {
    if (!t || !t->gl_id) return;
    int npot = (t->w > 0 && t->h > 0) ? (!mgl_is_pot(t->w) || !mgl_is_pot(t->h)) : 0;
    int allow_mip = (!npot) && mgl_mip_complete(t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, (GLint)mgl_map_min_filter(t->min_filter, allow_mip));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, (GLint)mgl_map_mag_filter(t->mag_filter));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (GLint)mgl_map_wrap(t->wrap_s, npot));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (GLint)mgl_map_wrap(t->wrap_t, npot));
    t->params_dirty = 0;
}

/* ---------------- Specialized GLES2 Shader Cache ---------------- */
typedef struct {
    uint32_t key;
    GLuint   prog;
    GLint    u_mvp;
    GLint    u_texmat;
    GLint    u_tex0;
    GLint    u_tex1;
    GLint    u_alpha_ref;
} MglProg;

#define MGL_MAX_PROGS 64
static MglProg  mgl_progs[MGL_MAX_PROGS];
static int      mgl_n_progs = 0;
static MglProg *mgl_cur_prog = NULL;

static uint32_t mgl_env_code(GLenum env) {
    switch (env) {
    case GL_MODULATE: return 0u;
    case GL_REPLACE:  return 1u;
    case GL_DECAL:    return 2u;
    case GL_BLEND:    return 3u;
    case GL_ADD:      return 4u;
    default:          return 0u;
    }
}

static uint32_t mgl_alpha_code(void) {
    if (!mgl_en_alpha) return 0u;
    if (mgl_alpha_func >= GL_NEVER && mgl_alpha_func <= GL_ALWAYS)
        return 1u + (mgl_alpha_func - GL_NEVER);
    return 0u;
}

static uint32_t mgl_make_shader_key(void) {
    uint32_t t0_en = mgl_en_tex2d[0] ? 1u : 0u;
    uint32_t t1_en = mgl_en_tex2d[1] ? 1u : 0u;
    uint32_t t0_env = t0_en ? mgl_env_code(mgl_tex_env[0]) : 0u;
    uint32_t t1_env = t1_en ? mgl_env_code(mgl_tex_env[1]) : 0u;
    uint32_t t0_bf = 0u, t1_bf = 0u;
    if (t0_en) {
        MglTex *t = mgl_get_tex(mgl_bound_tex[0], 0);
        t0_bf = t->gl_id ? (uint32_t)t->base_fmt : (uint32_t)MGL_BASE_RGBA;
    }
    if (t1_en) {
        MglTex *t = mgl_get_tex(mgl_bound_tex[1], 0);
        t1_bf = t->gl_id ? (uint32_t)t->base_fmt : (uint32_t)MGL_BASE_RGBA;
    }
    uint32_t ac = mgl_alpha_code();
    uint32_t tm = mgl_texmat_ident ? 0u : 1u;
    return (t0_en) | (t0_env << 1) | (t0_bf << 4)
         | (t1_en << 6) | (t1_env << 7) | (t1_bf << 10)
         | (ac << 12) | (tm << 16);
}

static void mgl_emit_texenv_glsl(char *b, size_t cap, const char *samp, const char *uv,
                                 uint32_t env, uint32_t bf) {
    size_t l = strlen(b);
    l += (size_t)snprintf(b + l, cap - l, "  { vec4 t = texture2D(%s, %s);\n", samp, uv);
    if (bf == MGL_BASE_ALPHA) {
        /* OpenGL 1.1 GL_ALPHA base format: RGB unchanged, alpha from t.a */
        if (env == 1u)      snprintf(b + l, cap - l, "    c.a = t.a; }\n");
        else if (env == 2u) snprintf(b + l, cap - l, "    c = c; }\n");
        else                snprintf(b + l, cap - l, "    c.a = c.a * t.a; }\n");
    } else if (bf == MGL_BASE_RGB) {
        /* RGB / LUMINANCE (no alpha channel): preserve c.a! */
        switch (env) {
        case 1u: /* GL_REPLACE */
            snprintf(b + l, cap - l, "    c.rgb = t.rgb; }\n"); break;
        case 2u: /* GL_DECAL */
            snprintf(b + l, cap - l, "    c.rgb = t.rgb; }\n"); break;
        case 3u: /* GL_BLEND (default env color = 0) */
            snprintf(b + l, cap - l, "    c.rgb = c.rgb * (vec3(1.0) - t.rgb); }\n"); break;
        case 4u: /* GL_ADD */
            snprintf(b + l, cap - l, "    c.rgb = min(c.rgb + t.rgb, vec3(1.0)); }\n"); break;
        default: /* GL_MODULATE */
            snprintf(b + l, cap - l, "    c.rgb = c.rgb * t.rgb; }\n"); break;
        }
    } else {
        /* RGBA / LUMINANCE_ALPHA / INTENSITY (has alpha channel) */
        switch (env) {
        case 1u: /* GL_REPLACE */
            snprintf(b + l, cap - l, "    c = t; }\n"); break;
        case 2u: /* GL_DECAL */
            snprintf(b + l, cap - l, "    c.rgb = mix(c.rgb, t.rgb, t.a); }\n"); break;
        case 3u: /* GL_BLEND (default env color = 0) */
            snprintf(b + l, cap - l, "    c = vec4(c.rgb * (vec3(1.0) - t.rgb), c.a * t.a); }\n"); break;
        case 4u: /* GL_ADD */
            snprintf(b + l, cap - l, "    c = vec4(min(c.rgb + t.rgb, vec3(1.0)), c.a * t.a); }\n"); break;
        default: /* GL_MODULATE */
            snprintf(b + l, cap - l, "    c = c * t; }\n"); break;
        }
    }
}

static MglProg *mgl_get_program(uint32_t key) {
    for (int i = 0; i < mgl_n_progs; i++) {
        if (mgl_progs[i].key == key) return &mgl_progs[i];
    }
    uint32_t t0_en  = key & 1u;
    uint32_t t0_env = (key >> 1) & 7u;
    uint32_t t0_bf  = (key >> 4) & 3u;
    uint32_t t1_en  = (key >> 6) & 1u;
    uint32_t t1_env = (key >> 7) & 7u;
    uint32_t t1_bf  = (key >> 10) & 3u;
    uint32_t ac     = (key >> 12) & 15u;
    uint32_t use_tm = (key >> 16) & 1u;

    char vs[1024], fs[2048];
    snprintf(vs, sizeof(vs),
        "attribute vec3 a_pos;\n"
        "attribute vec2 a_uv0;\n"
        "%s"
        "attribute vec4 a_col;\n"
        "uniform mat4 u_mvp;\n"
        "%s"
        "varying vec4 v_col;\n"
        "%s"
        "%s"
        "void main() {\n"
        "  gl_Position = u_mvp * vec4(a_pos, 1.0);\n"
        "  v_col = a_col;\n"
        "%s"
        "%s"
        "}\n",
        t1_en ? "attribute vec2 a_uv1;\n" : "",
        (t0_en && use_tm) ? "uniform mat4 u_texmat;\n" : "",
        t0_en ? "varying vec2 v_uv0;\n" : "",
        t1_en ? "varying vec2 v_uv1;\n" : "",
        t0_en ? (use_tm ? "  v_uv0 = (u_texmat * vec4(a_uv0, 0.0, 1.0)).xy;\n"
                        : "  v_uv0 = a_uv0;\n") : "",
        t1_en ? "  v_uv1 = a_uv1;\n" : "");

    size_t l = 0;
    l += (size_t)snprintf(fs + l, sizeof(fs) - l,
        "precision mediump float;\n"
        "varying vec4 v_col;\n");
    if (t0_en) l += (size_t)snprintf(fs + l, sizeof(fs) - l, "varying vec2 v_uv0;\nuniform sampler2D u_tex0;\n");
    if (t1_en) l += (size_t)snprintf(fs + l, sizeof(fs) - l, "varying vec2 v_uv1;\nuniform sampler2D u_tex1;\n");
    if (ac >= 2u && ac <= 7u) l += (size_t)snprintf(fs + l, sizeof(fs) - l, "uniform float u_alpha_ref;\n");
    l += (size_t)snprintf(fs + l, sizeof(fs) - l, "void main() {\n  vec4 c = v_col;\n");
    if (t0_en) mgl_emit_texenv_glsl(fs, sizeof(fs), "u_tex0", "v_uv0", t0_env, t0_bf);
    if (t1_en) mgl_emit_texenv_glsl(fs, sizeof(fs), "u_tex1", "v_uv1", t1_env, t1_bf);
    l = strlen(fs);
    if (ac > 0u) {
        switch (ac - 1u) {
        case 0u: l += (size_t)snprintf(fs + l, sizeof(fs) - l, "  discard;\n"); break; /* GL_NEVER */
        case 1u: l += (size_t)snprintf(fs + l, sizeof(fs) - l, "  if (!(c.a < u_alpha_ref)) discard;\n"); break;
        case 2u: l += (size_t)snprintf(fs + l, sizeof(fs) - l, "  if (!(abs(c.a - u_alpha_ref) < 0.002)) discard;\n"); break;
        case 3u: l += (size_t)snprintf(fs + l, sizeof(fs) - l, "  if (!(c.a <= u_alpha_ref)) discard;\n"); break;
        case 4u: l += (size_t)snprintf(fs + l, sizeof(fs) - l, "  if (!(c.a > u_alpha_ref)) discard;\n"); break;
        case 5u: l += (size_t)snprintf(fs + l, sizeof(fs) - l, "  if (!(abs(c.a - u_alpha_ref) >= 0.002)) discard;\n"); break;
        case 6u: l += (size_t)snprintf(fs + l, sizeof(fs) - l, "  if (!(c.a >= u_alpha_ref)) discard;\n"); break;
        default: break; /* GL_ALWAYS */
        }
    }
    snprintf(fs + l, sizeof(fs) - l, "  gl_FragColor = c;\n}\n");

    GLuint p = glCreateProgram();
    GLuint sv = compile(GL_VERTEX_SHADER, vs);
    GLuint sf = compile(GL_FRAGMENT_SHADER, fs);
    glAttachShader(p, sv);
    glAttachShader(p, sf);
    glBindAttribLocation(p, 0, "a_pos");
    glBindAttribLocation(p, 1, "a_uv0");
    glBindAttribLocation(p, 2, "a_uv1");
    glBindAttribLocation(p, 3, "a_col");
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetProgramInfoLog(p, sizeof(log), NULL, log);
        fprintf(stderr, "mgl shader link failed (key=0x%x): %s\n", key, log);
        exit(2);
    }
    glDeleteShader(sv);
    glDeleteShader(sf);

    int slot = (mgl_n_progs < MGL_MAX_PROGS) ? mgl_n_progs++ : (MGL_MAX_PROGS - 1);
    MglProg *mp = &mgl_progs[slot];
    mp->key = key;
    mp->prog = p;
    mp->u_mvp = glGetUniformLocation(p, "u_mvp");
    mp->u_texmat = glGetUniformLocation(p, "u_texmat");
    mp->u_tex0 = glGetUniformLocation(p, "u_tex0");
    mp->u_tex1 = glGetUniformLocation(p, "u_tex1");
    mp->u_alpha_ref = glGetUniformLocation(p, "u_alpha_ref");
    return mp;
}

/* ---------------- Matrix helpers ---------------- */
static void mgl_mat_identity(float m[16]) {
    memset(m, 0, 16 * sizeof(float));
    m[0] = 1.0f; m[5] = 1.0f; m[10] = 1.0f; m[15] = 1.0f;
}

static void mgl_mat_mul4(float out[16], const float a[16], const float b[16]) {
    float r[16];
    for (int col = 0; col < 4; col++) {
        float b0 = b[col * 4 + 0], b1 = b[col * 4 + 1], b2 = b[col * 4 + 2], b3 = b[col * 4 + 3];
        for (int row = 0; row < 4; row++) {
            r[col * 4 + row] = a[0 + row] * b0 + a[4 + row] * b1 + a[8 + row] * b2 + a[12 + row] * b3;
        }
    }
    memcpy(out, r, sizeof(r));
}

static int mgl_is_identity(const float m[16]) {
    static const float id[16] = {
        1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1
    };
    return memcmp(m, id, sizeof(id)) == 0;
}

/* ---------------- Apply full GLES2 pipeline state ---------------- */
static void mgl_apply_hw_state(void) {
#ifndef MGL_OFFLINE_TEST
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    cur_pi = NULL;
    cur_tex_slot = -1;
    gl_state_valid = 0;
#endif
    glViewport(mgl_vp[0], mgl_vp[1], mgl_vp[2], mgl_vp[3]);
    glScissor(mgl_scissor[0], mgl_scissor[1], mgl_scissor[2], mgl_scissor[3]);
    if (mgl_en_scissor) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
    if (mgl_en_depth)   glEnable(GL_DEPTH_TEST);   else glDisable(GL_DEPTH_TEST);
    glDepthFunc(mgl_depth_func);
    glDepthMask(mgl_depth_mask ? GL_TRUE : GL_FALSE);
    glDepthRangef(mgl_depth_near, mgl_depth_far);
    if (mgl_en_blend)   glEnable(GL_BLEND);        else glDisable(GL_BLEND);
    glBlendFunc(mgl_blend_src, mgl_blend_dst);
    if (mgl_en_cull)    glEnable(GL_CULL_FACE);    else glDisable(GL_CULL_FACE);
    glCullFace(mgl_cull_mode);
    glFrontFace(mgl_front_face);
    glColorMask(mgl_col_mask[0] ? GL_TRUE : GL_FALSE,
                mgl_col_mask[1] ? GL_TRUE : GL_FALSE,
                mgl_col_mask[2] ? GL_TRUE : GL_FALSE,
                mgl_col_mask[3] ? GL_TRUE : GL_FALSE);
    mgl_cur_prog = NULL;
    mgl_hw_dirty = 0;
}

static void mgl_flush_batch(void) {
    if (mgl_vb_cnt == 0u) return;
    if (!mgl_vbo) glGenBuffers(1, &mgl_vbo);
    if (mgl_hw_dirty) mgl_apply_hw_state();

    if (mgl_mvp_dirty) {
        mgl_mat_mul4(mgl_mvp, mgl_mat_proj, mgl_mat_mv);
        mgl_mvp_dirty = 0;
    }

    uint32_t key = mgl_make_shader_key();
    MglProg *mp = mgl_get_program(key);
    if (mgl_cur_prog != mp) {
        glUseProgram(mp->prog);
        mgl_cur_prog = mp;
    }
    if (mp->u_mvp >= 0) glUniformMatrix4fv(mp->u_mvp, 1, GL_FALSE, mgl_mvp);
    if (mp->u_texmat >= 0) glUniformMatrix4fv(mp->u_texmat, 1, GL_FALSE, mgl_mat_tex);
    if (mp->u_alpha_ref >= 0) glUniform1f(mp->u_alpha_ref, mgl_alpha_ref);

    if (mgl_en_tex2d[0]) {
        MglTex *t0 = mgl_get_tex(mgl_bound_tex[0], 1);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, t0->gl_id);
        if (t0->params_dirty) mgl_apply_tex_params(t0);
        if (mp->u_tex0 >= 0) glUniform1i(mp->u_tex0, 0);
    }
    if (mgl_en_tex2d[1]) {
        MglTex *t1 = mgl_get_tex(mgl_bound_tex[1], 1);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, t1->gl_id);
        if (t1->params_dirty) mgl_apply_tex_params(t1);
        if (mp->u_tex1 >= 0) glUniform1i(mp->u_tex1, 1);
        glActiveTexture(GL_TEXTURE0);
    }

    glBindBuffer(GL_ARRAY_BUFFER, mgl_vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(mgl_vb_cnt * sizeof(MglBatchVert)),
                 mgl_vbatch, GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    glEnableVertexAttribArray(3);
    glDisableVertexAttribArray(4);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, (GLsizei)sizeof(MglBatchVert), (const void *)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, (GLsizei)sizeof(MglBatchVert), (const void *)12);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, (GLsizei)sizeof(MglBatchVert), (const void *)20);
    glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, (GLsizei)sizeof(MglBatchVert), (const void *)28);

    glDrawArrays(mgl_vb_prim, 0, (GLsizei)mgl_vb_cnt);
    mgl_vb_cnt = 0u;
    mgl_flushes++;
}

/* ---------------- Texture format unpacking -> RGBA8 ---------------- */
static uint8_t mgl_classify_internalfmt(uint32_t ifmt) {
    switch (ifmt) {
    case 1u:
    case 3u:
    case GL_RGB:
    case GL_RGB4:
    case GL_RGB5:
    case GL_RGB8:
    case GL_LUMINANCE:
    case GL_LUMINANCE4:
    case GL_LUMINANCE8:
        return MGL_BASE_RGB;
    case GL_ALPHA:
    case GL_ALPHA4:
    case GL_ALPHA8:
        return MGL_BASE_ALPHA;
    case 2u:
    case 4u:
    case GL_RGBA:
    case GL_RGBA2:
    case GL_RGBA4:
    case GL_RGB5_A1:
    case GL_RGBA8:
    case GL_LUMINANCE_ALPHA:
    case GL_LUMINANCE4_ALPHA4:
    case GL_LUMINANCE8_ALPHA8:
    case GL_INTENSITY:
    case GL_INTENSITY4:
    case GL_INTENSITY8:
    default:
        return MGL_BASE_RGBA;
    }
}

static int mgl_unpack_to_rgba(const uint8_t *src, uint32_t nbytes,
                              int w, int h, uint32_t format, uint32_t type,
                              uint32_t align, uint32_t ifmt_or_zero, uint8_t base_fmt) {
    if (w <= 0 || h <= 0) return 0;
    size_t need_out = (size_t)w * (size_t)h * 4u;
    if (need_out > mgl_rgba_cap) {
        uint8_t *nb = (uint8_t *)realloc(mgl_rgba_scratch, need_out);
        if (!nb) return -1;
        mgl_rgba_scratch = nb;
        mgl_rgba_cap = need_out;
    }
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
    if (align != 1u && align != 2u && align != 4u && align != 8u) align = 4u;
    uint32_t row_raw = (uint32_t)w * bpp;
    uint32_t row_stride = (row_raw + align - 1u) & ~(align - 1u);
    uint64_t need_in = (uint64_t)(h - 1) * (uint64_t)row_stride + (uint64_t)row_raw;
    if (need_in > (uint64_t)nbytes) return -1;

    int is_lum = (ifmt_or_zero == 1u || ifmt_or_zero == GL_LUMINANCE ||
                  ifmt_or_zero == GL_LUMINANCE4 || ifmt_or_zero == GL_LUMINANCE8);
    int is_la  = (ifmt_or_zero == 2u || ifmt_or_zero == GL_LUMINANCE_ALPHA ||
                  ifmt_or_zero == GL_LUMINANCE4_ALPHA4 || ifmt_or_zero == GL_LUMINANCE8_ALPHA8);
    int is_int = (ifmt_or_zero == GL_INTENSITY || ifmt_or_zero == GL_INTENSITY4 ||
                  ifmt_or_zero == GL_INTENSITY8);

    for (int y = 0; y < h; y++) {
        const uint8_t *row = src + (size_t)y * row_stride;
        uint8_t *dst = mgl_rgba_scratch + (size_t)y * (size_t)w * 4u;
        for (int x = 0; x < w; x++) {
            uint8_t r = 255, g = 255, b = 255, a = 255;
            const uint8_t *p = row + (size_t)x * bpp;
            if (type == GL_UNSIGNED_SHORT_5_6_5) {
                uint16_t v = (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
                r = (uint8_t)(((v >> 11) & 31) * 255 / 31);
                g = (uint8_t)(((v >> 5) & 63) * 255 / 63);
                b = (uint8_t)((v & 31) * 255 / 31);
                a = 255;
            } else if (type == GL_UNSIGNED_SHORT_4_4_4_4) {
                uint16_t v = (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
                r = (uint8_t)(((v >> 12) & 15) * 17);
                g = (uint8_t)(((v >> 8) & 15) * 17);
                b = (uint8_t)(((v >> 4) & 15) * 17);
                a = (uint8_t)((v & 15) * 17);
            } else if (type == GL_UNSIGNED_SHORT_5_5_5_1) {
                uint16_t v = (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
                r = (uint8_t)(((v >> 11) & 31) * 255 / 31);
                g = (uint8_t)(((v >> 6) & 31) * 255 / 31);
                b = (uint8_t)(((v >> 1) & 31) * 255 / 31);
                a = (v & 1) ? 255 : 0;
            } else {
                switch (format) {
                case GL_RGBA:            r = p[0]; g = p[1]; b = p[2]; a = p[3]; break;
                case GL_RGB:             r = p[0]; g = p[1]; b = p[2]; a = 255;  break;
                case GL_BGRA:            r = p[2]; g = p[1]; b = p[0]; a = p[3]; break;
                case GL_BGR:             r = p[2]; g = p[1]; b = p[0]; a = 255;  break;
                case GL_LUMINANCE_ALPHA: r = p[0]; g = p[0]; b = p[0]; a = p[1]; break;
                case GL_LUMINANCE:       r = p[0]; g = p[0]; b = p[0]; a = 255;  break;
                case GL_ALPHA:           r = 255;  g = 255;  b = 255;  a = p[0]; break;
                case GL_INTENSITY:       r = p[0]; g = p[0]; b = p[0]; a = p[0]; break;
                default:                 r = p[0]; g = p[1]; b = p[2]; a = p[3]; break;
                }
            }
            /* Enforce base internal format semantics */
            if (is_lum) { g = r; b = r; a = 255; }
            else if (is_la) { g = r; b = r; }
            else if (is_int) { g = r; b = r; a = r; }
            else if (base_fmt == MGL_BASE_RGB) { a = 255; }
            else if (base_fmt == MGL_BASE_ALPHA) { r = 255; g = 255; b = 255; }

            dst[0] = r; dst[1] = g; dst[2] = b; dst[3] = a;
            dst += 4;
        }
    }
    return 0;
}

/* ---------------- Primitive triangulation & batch append ---------------- */
static inline void mgl_push_v(const MglBatchVert *v) {
    if (mgl_vb_cnt >= MGL_VBATCH_CAP) mgl_flush_batch();
    mgl_vbatch[mgl_vb_cnt++] = *v;
}

static inline void mgl_push_tri(const MglBatchVert *a, const MglBatchVert *b, const MglBatchVert *c) {
    if (mgl_poly_mode == GL_LINE) {
        if (mgl_vb_cnt > 0u && mgl_vb_prim != GL_LINES) mgl_flush_batch();
        mgl_vb_prim = GL_LINES;
        if (mgl_vb_cnt + 6u > MGL_VBATCH_CAP) mgl_flush_batch();
        mgl_vbatch[mgl_vb_cnt++] = *a; mgl_vbatch[mgl_vb_cnt++] = *b;
        mgl_vbatch[mgl_vb_cnt++] = *b; mgl_vbatch[mgl_vb_cnt++] = *c;
        mgl_vbatch[mgl_vb_cnt++] = *c; mgl_vbatch[mgl_vb_cnt++] = *a;
        return;
    }
    if (mgl_vb_cnt > 0u && mgl_vb_prim != GL_TRIANGLES) mgl_flush_batch();
    mgl_vb_prim = GL_TRIANGLES;
    if (mgl_vb_cnt + 3u > MGL_VBATCH_CAP) mgl_flush_batch();
    mgl_vbatch[mgl_vb_cnt++] = *a;
    mgl_vbatch[mgl_vb_cnt++] = *b;
    mgl_vbatch[mgl_vb_cnt++] = *c;
}

static inline void mgl_push_line(const MglBatchVert *a, const MglBatchVert *b) {
    if (mgl_vb_cnt > 0u && mgl_vb_prim != GL_LINES) mgl_flush_batch();
    mgl_vb_prim = GL_LINES;
    if (mgl_vb_cnt + 2u > MGL_VBATCH_CAP) mgl_flush_batch();
    mgl_vbatch[mgl_vb_cnt++] = *a;
    mgl_vbatch[mgl_vb_cnt++] = *b;
}

static void mgl_handle_draw(const uint32_t *p, uint32_t len, int is_mt) {
    if (len < 2u) { mgl_bad++; return; }
    uint32_t mode   = p[0];
    uint32_t nverts = p[1];
    uint32_t stride = is_mt ? 8u : 6u;
    if (nverts == 0u || len != 2u + nverts * stride) { mgl_bad++; return; }

    if (!mgl_vbatch) {
        mgl_vbatch = (MglBatchVert *)malloc(MGL_VBATCH_CAP * sizeof(MglBatchVert));
        if (!mgl_vbatch) return;
    }

    mgl_active = 1;
    mgl_draws++;
    mgl_verts += nverts;

    /* Decode incoming vertices onto stack (fast) or heap if > 512 */
    MglBatchVert stack_v[512];
    MglBatchVert *vs = stack_v;
    if (nverts > 512u) {
        vs = (MglBatchVert *)malloc(nverts * sizeof(MglBatchVert));
        if (!vs) return;
    }
    const uint32_t *q = p + 2;
    if (!is_mt) {
        for (uint32_t i = 0; i < nverts; i++, q += 6) {
            vs[i].x    = mgl_u2f(q[0]);
            vs[i].y    = mgl_u2f(q[1]);
            vs[i].z    = mgl_u2f(q[2]);
            vs[i].u0   = mgl_u2f(q[3]);
            vs[i].v0   = mgl_u2f(q[4]);
            vs[i].u1   = 0.0f;
            vs[i].v1   = 0.0f;
            vs[i].rgba = q[5];
        }
    } else {
        for (uint32_t i = 0; i < nverts; i++, q += 8) {
            vs[i].x    = mgl_u2f(q[0]);
            vs[i].y    = mgl_u2f(q[1]);
            vs[i].z    = mgl_u2f(q[2]);
            vs[i].u0   = mgl_u2f(q[3]);
            vs[i].v0   = mgl_u2f(q[4]);
            vs[i].u1   = mgl_u2f(q[5]);
            vs[i].v1   = mgl_u2f(q[6]);
            vs[i].rgba = q[7];
        }
    }

    switch (mode) {
    case GL_TRIANGLES:
        for (uint32_t i = 0; i + 2u < nverts; i += 3u)
            mgl_push_tri(&vs[i], &vs[i + 1u], &vs[i + 2u]);
        break;
    case GL_TRIANGLE_STRIP:
        for (uint32_t i = 0; i + 2u < nverts; i++) {
            if ((i & 1u) == 0u) mgl_push_tri(&vs[i], &vs[i + 1u], &vs[i + 2u]);
            else                mgl_push_tri(&vs[i + 1u], &vs[i], &vs[i + 2u]);
        }
        break;
    case GL_TRIANGLE_FAN:
    case GL_POLYGON:
        for (uint32_t i = 1u; i + 1u < nverts; i++)
            mgl_push_tri(&vs[0], &vs[i], &vs[i + 1u]);
        break;
    case GL_QUADS:
        for (uint32_t i = 0; i + 3u < nverts; i += 4u) {
            mgl_push_tri(&vs[i], &vs[i + 1u], &vs[i + 2u]);
            mgl_push_tri(&vs[i], &vs[i + 2u], &vs[i + 3u]);
        }
        break;
    case GL_QUAD_STRIP:
        for (uint32_t i = 0; i + 3u < nverts; i += 2u) {
            mgl_push_tri(&vs[i], &vs[i + 1u], &vs[i + 3u]);
            mgl_push_tri(&vs[i], &vs[i + 3u], &vs[i + 2u]);
        }
        break;
    case GL_LINES:
        for (uint32_t i = 0; i + 1u < nverts; i += 2u)
            mgl_push_line(&vs[i], &vs[i + 1u]);
        break;
    case GL_LINE_STRIP:
        for (uint32_t i = 0; i + 1u < nverts; i++)
            mgl_push_line(&vs[i], &vs[i + 1u]);
        break;
    case GL_LINE_LOOP:
        for (uint32_t i = 0; i + 1u < nverts; i++)
            mgl_push_line(&vs[i], &vs[i + 1u]);
        if (nverts >= 2u) mgl_push_line(&vs[nverts - 1u], &vs[0]);
        break;
    case GL_POINTS:
        if (mgl_vb_cnt > 0u && mgl_vb_prim != GL_POINTS) mgl_flush_batch();
        mgl_vb_prim = GL_POINTS;
        for (uint32_t i = 0; i < nverts; i++) mgl_push_v(&vs[i]);
        break;
    default:
        mgl_bad++;
        break;
    }

    if (vs != stack_v) free(vs);
}

/* ---------------- Reset & Swap ---------------- */
static void mgl_reset_state(int w, int h) {
    mgl_flush_batch();
#ifndef MGL_OFFLINE_TEST
    if (batch_tris) flush_pending();
#endif
    if (w <= 0) w = W;
    if (h <= 0) h = H;

    mgl_mat_identity(mgl_mat_mv);
    mgl_mat_identity(mgl_mat_proj);
    mgl_mat_identity(mgl_mat_tex);
    mgl_mat_identity(mgl_mvp);
    mgl_mvp_dirty = 0;
    mgl_texmat_ident = 1;

    mgl_vp[0] = 0; mgl_vp[1] = 0; mgl_vp[2] = w; mgl_vp[3] = h;
    mgl_scissor[0] = 0; mgl_scissor[1] = 0; mgl_scissor[2] = w; mgl_scissor[3] = h;
    mgl_clear_col[0] = 0.0f; mgl_clear_col[1] = 0.0f;
    mgl_clear_col[2] = 0.0f; mgl_clear_col[3] = 1.0f;
    mgl_clear_depth = 1.0f;
    mgl_depth_near = 0.0f; mgl_depth_far = 1.0f;
    mgl_depth_func = GL_LESS;
    mgl_depth_mask = 1;
    mgl_col_mask[0] = mgl_col_mask[1] = mgl_col_mask[2] = mgl_col_mask[3] = 1;
    mgl_blend_src = GL_ONE; mgl_blend_dst = GL_ZERO;
    mgl_alpha_func = GL_ALWAYS; mgl_alpha_ref = 0.0f;
    mgl_cull_mode = GL_BACK; mgl_front_face = GL_CCW;
    mgl_poly_mode = GL_FILL; mgl_shade_model = GL_SMOOTH;

    mgl_en_depth = 0; mgl_en_blend = 0; mgl_en_cull = 0;
    mgl_en_alpha = 0; mgl_en_scissor = 0;
    mgl_en_tex2d[0] = 0; mgl_en_tex2d[1] = 0;
    mgl_active_unit = 0;
    mgl_bound_tex[0] = 0; mgl_bound_tex[1] = 0;
    mgl_tex_env[0] = GL_MODULATE; mgl_tex_env[1] = GL_MODULATE;

    mgl_active = 1;
    mgl_hw_dirty = 1;
#ifndef MGL_OFFLINE_TEST
    if (hdr) hdr->voodoo_active = 1;
#endif
    mgl_apply_hw_state();
}

static void mgl_do_swap(uint32_t interval) {
    mgl_flush_batch();
    mgl_active = 1;
    mgl_swaps++;
#ifdef MGL_OFFLINE_TEST
    mgl_test_on_swap(interval);
#else
    swap_wait_vsync = (interval & 1u) ? 1 : 0;
    if (use_drm) {
        /* Ensure drm_scanout_blit quad is never culled/scissored/masked by MiniGL state */
        glDisable(GL_CULL_FACE);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glActiveTexture(GL_TEXTURE0);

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
            printf("mgl_swap %u draws=%u verts=%u flushes=%u vsync=%d\n",
                   n_swap + 1, mgl_draws, mgl_verts, mgl_flushes,
                   no_vsync ? 0 : (drm_vsync || swap_wait_vsync));
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glViewport(0, 0, W, H);
        cur_pi = NULL;
        cur_tex_slot = -1;
        gl_state_valid = 0;
        mgl_hw_dirty = 1;
        glEnableVertexAttribArray(1);
        glEnableVertexAttribArray(2);
        glEnableVertexAttribArray(3);
        glEnableVertexAttribArray(4);
    } else if (opt_finish) {
        glFinish();
    } else {
        glFlush();
    }
    pace_record(now_ms());
    n_swap++;
    swap_seen_in_pass = 1;
    hdr->frame_count = n_swap;
    hdr->swap_pending = 0;
    need_tail_sync = 1;
#endif
}

/* ---------------- Opcode dispatcher ---------------- */
static void mgl_dispatch(uint32_t op, const uint32_t *p, uint32_t len) {
    switch (op) {
    case MGL_OP_INIT:
        if (len != 2u) { mgl_bad++; return; }
        mgl_reset_state((int)p[0], (int)p[1]);
        return;

    case MGL_OP_SWAP:
        if (len != 1u) { mgl_bad++; return; }
        mgl_do_swap(p[0]);
        return;

    case MGL_OP_VIEWPORT:
        if (len != 4u) { mgl_bad++; return; }
        if (mgl_vp[0] != (int)p[0] || mgl_vp[1] != (int)p[1] ||
            mgl_vp[2] != (int)p[2] || mgl_vp[3] != (int)p[3]) {
            mgl_flush_batch();
            mgl_vp[0] = (int)p[0]; mgl_vp[1] = (int)p[1];
            mgl_vp[2] = (int)p[2]; mgl_vp[3] = (int)p[3];
            if (!mgl_hw_dirty) glViewport(mgl_vp[0], mgl_vp[1], mgl_vp[2], mgl_vp[3]);
        }
        return;

    case MGL_OP_CLEAR_COLOR:
        if (len != 4u) { mgl_bad++; return; }
        mgl_clear_col[0] = mgl_u2f(p[0]);
        mgl_clear_col[1] = mgl_u2f(p[1]);
        mgl_clear_col[2] = mgl_u2f(p[2]);
        mgl_clear_col[3] = mgl_u2f(p[3]);
        return;

    case MGL_OP_CLEAR_DEPTH:
        if (len != 1u) { mgl_bad++; return; }
        mgl_clear_depth = mgl_u2f(p[0]);
        return;

    case MGL_OP_CLEAR: {
        if (len != 1u) { mgl_bad++; return; }
        mgl_flush_batch();
        if (mgl_hw_dirty) mgl_apply_hw_state();
        GLbitfield mask = (GLbitfield)(p[0] & (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT));
        if (mask) {
            glClearColor(mgl_clear_col[0], mgl_clear_col[1], mgl_clear_col[2], mgl_clear_col[3]);
            glClearDepthf(mgl_clear_depth);
            glClear(mask);
        }
        return;
    }

    case MGL_OP_MATRIX: {
        if (len != 17u || p[0] > 2u) { mgl_bad++; return; }
        float tmp[16];
        for (int i = 0; i < 16; i++) tmp[i] = mgl_u2f(p[1 + i]);
        float *dst = (p[0] == MGL_MAT_MODELVIEW) ? mgl_mat_mv
                   : (p[0] == MGL_MAT_PROJECTION) ? mgl_mat_proj
                   : mgl_mat_tex;
        if (memcmp(dst, tmp, sizeof(tmp)) != 0) {
            mgl_flush_batch();
            memcpy(dst, tmp, sizeof(tmp));
            if (p[0] == MGL_MAT_TEXTURE) mgl_texmat_ident = mgl_is_identity(mgl_mat_tex);
            else mgl_mvp_dirty = 1;
        }
        return;
    }

    case MGL_OP_ENABLE: {
        if (len != 2u) { mgl_bad++; return; }
        uint32_t cap = p[0];
        uint8_t  en  = p[1] ? 1u : 0u;
        switch (cap) {
        case GL_DEPTH_TEST:
            if (mgl_en_depth != en) {
                mgl_flush_batch(); mgl_en_depth = en;
                if (!mgl_hw_dirty) { if (en) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST); }
            }
            break;
        case GL_BLEND:
            if (mgl_en_blend != en) {
                mgl_flush_batch(); mgl_en_blend = en;
                if (!mgl_hw_dirty) { if (en) glEnable(GL_BLEND); else glDisable(GL_BLEND); }
            }
            break;
        case GL_CULL_FACE:
            if (mgl_en_cull != en) {
                mgl_flush_batch(); mgl_en_cull = en;
                if (!mgl_hw_dirty) { if (en) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE); }
            }
            break;
        case GL_SCISSOR_TEST:
            if (mgl_en_scissor != en) {
                mgl_flush_batch(); mgl_en_scissor = en;
                if (!mgl_hw_dirty) { if (en) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST); }
            }
            break;
        case GL_ALPHA_TEST:
            if (mgl_en_alpha != en) { mgl_flush_batch(); mgl_en_alpha = en; }
            break;
        case GL_TEXTURE_2D: {
            uint32_t u = mgl_active_unit & 1u;
            if (mgl_en_tex2d[u] != en) { mgl_flush_batch(); mgl_en_tex2d[u] = en; }
            break;
        }
        default: break;
        }
        return;
    }

    case MGL_OP_BLEND_FUNC:
        if (len != 2u) { mgl_bad++; return; }
        if (mgl_blend_src != (GLenum)p[0] || mgl_blend_dst != (GLenum)p[1]) {
            mgl_flush_batch();
            mgl_blend_src = (GLenum)p[0];
            mgl_blend_dst = (GLenum)p[1];
            if (!mgl_hw_dirty) glBlendFunc(mgl_blend_src, mgl_blend_dst);
        }
        return;

    case MGL_OP_ALPHA_FUNC: {
        if (len != 2u) { mgl_bad++; return; }
        float ref = mgl_u2f(p[1]);
        if (mgl_alpha_func != (GLenum)p[0] || mgl_alpha_ref != ref) {
            mgl_flush_batch();
            mgl_alpha_func = (GLenum)p[0];
            mgl_alpha_ref  = ref;
        }
        return;
    }

    case MGL_OP_DEPTH_FUNC:
        if (len != 1u) { mgl_bad++; return; }
        if (mgl_depth_func != (GLenum)p[0]) {
            mgl_flush_batch();
            mgl_depth_func = (GLenum)p[0];
            if (!mgl_hw_dirty) glDepthFunc(mgl_depth_func);
        }
        return;

    case MGL_OP_DEPTH_MASK: {
        if (len != 1u) { mgl_bad++; return; }
        uint8_t dm = p[0] ? 1u : 0u;
        if (mgl_depth_mask != dm) {
            mgl_flush_batch();
            mgl_depth_mask = dm;
            if (!mgl_hw_dirty) glDepthMask(dm ? GL_TRUE : GL_FALSE);
        }
        return;
    }

    case MGL_OP_DEPTH_RANGE: {
        if (len != 2u) { mgl_bad++; return; }
        float zn = mgl_u2f(p[0]), zf = mgl_u2f(p[1]);
        if (mgl_depth_near != zn || mgl_depth_far != zf) {
            mgl_flush_batch();
            mgl_depth_near = zn; mgl_depth_far = zf;
            if (!mgl_hw_dirty) glDepthRangef(zn, zf);
        }
        return;
    }

    case MGL_OP_CULL_FACE:
        if (len != 1u) { mgl_bad++; return; }
        if (mgl_cull_mode != (GLenum)p[0]) {
            mgl_flush_batch();
            mgl_cull_mode = (GLenum)p[0];
            if (!mgl_hw_dirty) glCullFace(mgl_cull_mode);
        }
        return;

    case MGL_OP_FRONT_FACE:
        if (len != 1u) { mgl_bad++; return; }
        if (mgl_front_face != (GLenum)p[0]) {
            mgl_flush_batch();
            mgl_front_face = (GLenum)p[0];
            if (!mgl_hw_dirty) glFrontFace(mgl_front_face);
        }
        return;

    case MGL_OP_BIND_TEX: {
        if (len != 2u) { mgl_bad++; return; }
        uint32_t u = p[0] & 1u;
        uint32_t id = p[1];
        if (mgl_bound_tex[u] != id) {
            mgl_flush_batch();
            mgl_bound_tex[u] = id;
        }
        (void)mgl_get_tex(id, 1);
        return;
    }

    case MGL_OP_DEL_TEX: {
        if (len < 1u || len != 1u + p[0]) { mgl_bad++; return; }
        mgl_flush_batch();
        for (uint32_t i = 0; i < p[0]; i++) {
            uint32_t id = p[1u + i];
            if (id < MGL_MAX_TEX && mgl_tex[id].gl_id) {
                glDeleteTextures(1, &mgl_tex[id].gl_id);
                memset(&mgl_tex[id], 0, sizeof(MglTex));
                if (mgl_bound_tex[0] == id) mgl_bound_tex[0] = 0;
                if (mgl_bound_tex[1] == id) mgl_bound_tex[1] = 0;
            }
        }
        return;
    }

    case MGL_OP_TEX_PARAM: {
        if (len != 3u) { mgl_bad++; return; }
        uint32_t u = p[0] & 1u;
        GLenum pname = (GLenum)p[1];
        GLenum pval  = (GLenum)p[2];
        MglTex *t = mgl_get_tex(mgl_bound_tex[u], 1);
        int chg = 0;
        switch (pname) {
        case GL_TEXTURE_MIN_FILTER: if (t->min_filter != pval) { t->min_filter = pval; chg = 1; } break;
        case GL_TEXTURE_MAG_FILTER: if (t->mag_filter != pval) { t->mag_filter = pval; chg = 1; } break;
        case GL_TEXTURE_WRAP_S:     if (t->wrap_s != pval)     { t->wrap_s = pval; chg = 1; } break;
        case GL_TEXTURE_WRAP_T:     if (t->wrap_t != pval)     { t->wrap_t = pval; chg = 1; } break;
        default: break;
        }
        if (chg) {
            mgl_flush_batch();
            t->params_dirty = 1;
        }
        return;
    }

    case MGL_OP_TEX_ENV: {
        if (len != 3u) { mgl_bad++; return; }
        uint32_t u = p[0] & 1u;
        if (p[1] == GL_TEXTURE_ENV_MODE && mgl_tex_env[u] != (GLenum)p[2]) {
            mgl_flush_batch();
            mgl_tex_env[u] = (GLenum)p[2];
        }
        return;
    }

    case MGL_OP_TEX_IMAGE2D: {
        if (len < 9u) { mgl_bad++; return; }
        uint32_t unit   = p[0] & 1u;
        int      level  = (int)p[1];
        uint32_t ifmt   = p[2];
        int      w      = (int)p[3];
        int      h      = (int)p[4];
        uint32_t fmt    = p[5];
        uint32_t type   = p[6];
        uint32_t align  = p[7];
        uint32_t nbytes = p[8];
        uint32_t ndw    = (nbytes + 3u) >> 2;
        if (len != 9u + ndw || level < 0 || level > 12 || w < 0 || h < 0) { mgl_bad++; return; }

        mgl_flush_batch();
        MglTex *t = mgl_get_tex(mgl_bound_tex[unit], 1);
        uint8_t bf = mgl_classify_internalfmt(ifmt);
        if (level == 0) {
            t->w = w; t->h = h;
            t->base_fmt = bf;
            t->orig_ifmt = ifmt;
            t->level_mask = 1u;
            t->max_level = 0;
        } else {
            if (level < 16) t->level_mask |= (uint16_t)(1u << level);
            if (level > t->max_level) t->max_level = level;
        }
        t->params_dirty = 1;

        const void *upload_ptr = NULL;
        if (nbytes > 0u && w > 0 && h > 0) {
            if (mgl_unpack_to_rgba((const uint8_t *)&p[9], nbytes, w, h, fmt, type, align, ifmt, bf) != 0) {
                mgl_bad++;
                return;
            }
            upload_ptr = mgl_rgba_scratch;
        }
        glActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(GL_TEXTURE_2D, t->gl_id);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, upload_ptr);
        mgl_apply_tex_params(t);
        if (unit != 0u) glActiveTexture(GL_TEXTURE0);
#ifndef MGL_OFFLINE_TEST
        cur_tex_slot = -1;
#endif
        return;
    }

    case MGL_OP_TEX_SUBIMAGE2D: {
        if (len < 10u) { mgl_bad++; return; }
        uint32_t unit   = p[0] & 1u;
        int      level  = (int)p[1];
        int      xoff   = (int)p[2];
        int      yoff   = (int)p[3];
        int      w      = (int)p[4];
        int      h      = (int)p[5];
        uint32_t fmt    = p[6];
        uint32_t type   = p[7];
        uint32_t align  = p[8];
        uint32_t nbytes = p[9];
        uint32_t ndw    = (nbytes + 3u) >> 2;
        if (len != 10u + ndw || level < 0 || level > 12 || w <= 0 || h <= 0) { mgl_bad++; return; }

        mgl_flush_batch();
        MglTex *t = mgl_get_tex(mgl_bound_tex[unit], 1);
        if (mgl_unpack_to_rgba((const uint8_t *)&p[10], nbytes, w, h, fmt, type, align, t->orig_ifmt, t->base_fmt) != 0) {
            mgl_bad++;
            return;
        }
        glActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(GL_TEXTURE_2D, t->gl_id);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexSubImage2D(GL_TEXTURE_2D, level, xoff, yoff, w, h, GL_RGBA, GL_UNSIGNED_BYTE, mgl_rgba_scratch);
        if (unit != 0u) glActiveTexture(GL_TEXTURE0);
#ifndef MGL_OFFLINE_TEST
        cur_tex_slot = -1;
#endif
        return;
    }

    case MGL_OP_DRAW:
        mgl_handle_draw(p, len, 0);
        return;

    case MGL_OP_DRAW_MT:
        mgl_handle_draw(p, len, 1);
        return;

    case MGL_OP_COLOR_MASK: {
        if (len != 4u) { mgl_bad++; return; }
        uint8_t r = p[0] ? 1u : 0u, g = p[1] ? 1u : 0u, b = p[2] ? 1u : 0u, a = p[3] ? 1u : 0u;
        if (mgl_col_mask[0] != r || mgl_col_mask[1] != g || mgl_col_mask[2] != b || mgl_col_mask[3] != a) {
            mgl_flush_batch();
            mgl_col_mask[0] = r; mgl_col_mask[1] = g; mgl_col_mask[2] = b; mgl_col_mask[3] = a;
            if (!mgl_hw_dirty) glColorMask(r ? GL_TRUE : GL_FALSE, g ? GL_TRUE : GL_FALSE,
                                           b ? GL_TRUE : GL_FALSE, a ? GL_TRUE : GL_FALSE);
        }
        return;
    }

    case MGL_OP_SCISSOR:
        if (len != 4u) { mgl_bad++; return; }
        if (mgl_scissor[0] != (int)p[0] || mgl_scissor[1] != (int)p[1] ||
            mgl_scissor[2] != (int)p[2] || mgl_scissor[3] != (int)p[3]) {
            mgl_flush_batch();
            mgl_scissor[0] = (int)p[0]; mgl_scissor[1] = (int)p[1];
            mgl_scissor[2] = (int)p[2]; mgl_scissor[3] = (int)p[3];
            if (!mgl_hw_dirty) glScissor(mgl_scissor[0], mgl_scissor[1], mgl_scissor[2], mgl_scissor[3]);
        }
        return;

    case MGL_OP_POLYGON_MODE:
        if (len != 2u) { mgl_bad++; return; }
        if (mgl_poly_mode != (GLenum)p[1]) {
            mgl_flush_batch();
            mgl_poly_mode = (GLenum)p[1];
        }
        return;

    case MGL_OP_SHADE_MODEL:
        if (len != 1u) { mgl_bad++; return; }
        mgl_shade_model = (GLenum)p[0];
        return;

    case MGL_OP_ACTIVE_TEX:
        if (len != 1u) { mgl_bad++; return; }
        mgl_active_unit = p[0] & 1u;
        return;

    default:
        mgl_bad++;
        return;
    }
}

/* ---------------- Register write hook ---------------- */
static int mgl_reg(uint32_t byteoff, uint32_t val) {
    if (byteoff != MGL_REG_PORT) return 0;

    if (mgl_rx_state == MGL_RX_HDR) {
        if (!MGL_IS_HDR(val)) { mgl_bad++; return 1; }
        uint32_t op = MGL_HDR_OP(val);
        if (op < MGL_OP_INIT || op > MGL_OP_FRONT_FACE) { mgl_bad++; return 1; }
        mgl_rx_op = op;
        mgl_rx_state = MGL_RX_LEN;
        return 1;
    }

    if (mgl_rx_state == MGL_RX_LEN) {
        if (val > MGL_MAX_PAYLOAD_DWORDS) {
            mgl_bad++;
            mgl_rx_state = MGL_RX_HDR;
            return 1;
        }
        mgl_rx_need = val;
        mgl_rx_got = 0;
        if (mgl_rx_need == 0u) {
            mgl_rx_state = MGL_RX_HDR;
            mgl_dispatch(mgl_rx_op, NULL, 0u);
            return 1;
        }
        if (mgl_rx_need > mgl_pkt_cap) {
            uint32_t new_cap = mgl_rx_need < 4096u ? 4096u : mgl_rx_need;
            uint32_t *nb = (uint32_t *)realloc(mgl_pkt_buf, (size_t)new_cap * sizeof(uint32_t));
            if (!nb) {
                mgl_bad++;
                mgl_rx_state = MGL_RX_HDR;
                return 1;
            }
            mgl_pkt_buf = nb;
            mgl_pkt_cap = new_cap;
        }
        mgl_rx_state = MGL_RX_DATA;
        return 1;
    }

    /* MGL_RX_DATA */
    mgl_pkt_buf[mgl_rx_got++] = val;
    if (mgl_rx_got == mgl_rx_need) {
        mgl_rx_state = MGL_RX_HDR;
        mgl_dispatch(mgl_rx_op, mgl_pkt_buf, mgl_rx_need);
    }
    return 1;
}

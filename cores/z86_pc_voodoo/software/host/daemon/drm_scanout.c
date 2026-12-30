#define _GNU_SOURCE
#include "drm_scanout.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <errno.h>
#include <pthread.h>
#include <time.h>
static double drm_now_ms(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec*1e3 + t.tv_nsec*1e-6; }
static double prof_glf_ms = 0.0, prof_wait_ms = 0.0, prof_glf_max = 0.0;
static double prof_glf_first1k = 0.0, prof_glf_post1k = 0.0;
static unsigned prof_pres_n = 0, prof_n_first1k = 0, prof_n_post1k = 0;
#include <sys/ioctl.h>
#include <linux/dma-buf.h>
#include <sys/mman.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#define NBUF 3
static int card = -1;
static int W, H;
static uint32_t crtc_id = 0, plane_id = 37;
static uint32_t saved_fb = 0, saved_crtc = 0;
static int saved_x, saved_y;
static uint32_t saved_w, saved_h;
static int have_saved = 0;
static uint32_t alpha_prop = 0;

typedef struct {
    uint32_t handle, fb, pitch;
    uint64_t size;
    int prime;
    EGLImageKHR img;
    GLuint rb, fbo, depth;
} scan_buf;
static scan_buf bufs[NBUF];

static int draw_idx = 1;
static int front_idx = 0;
static int pending_idx = -1;
static int inflight_idx = -1;
static int last_submitted_idx = 0;
static int plane_format_switched = 0;
static int presenter_stop = 0;
static int presenter_started = 0;
static pthread_t presenter_tid;
static pthread_mutex_t pres_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t pres_cv = PTHREAD_COND_INITIALIZER;
static pthread_cond_t pres_done_cv = PTHREAD_COND_INITIALIZER;

static void wait_one_vblank(void) {
    drmVBlank vbl;
    memset(&vbl, 0, sizeof vbl);
    vbl.request.type = DRM_VBLANK_RELATIVE;
    vbl.request.sequence = 1;
    if (drmWaitVBlank(card, &vbl) < 0) {
        usleep(17000);
    }
}

static void *presenter_thread(void *arg) {
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&pres_mtx);
        while (pending_idx < 0 && !presenter_stop)
            pthread_cond_wait(&pres_cv, &pres_mtx);
        if (presenter_stop && pending_idx < 0) {
            pthread_mutex_unlock(&pres_mtx);
            break;
        }
        int idx = pending_idx;
        pending_idx = -1;
        inflight_idx = idx;
        pthread_mutex_unlock(&pres_mtx);

        { struct pollfd pfd = { .fd = bufs[idx].prime, .events = POLLOUT }; poll(&pfd, 1, 200); }
        if (!plane_format_switched) {
            drmModeSetPlane(card, plane_id, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
            usleep(50000);
            plane_format_switched = 1;
            printf("drm: plane %u format-reset for AR24 (vsync triple-buffer NBUF=%d, 1088-aligned)\n", plane_id, NBUF);
            fflush(stdout);
        }
        if (drmModeSetPlane(card, plane_id, crtc_id, bufs[idx].fb, 0,
                            0, 0, 1920, 1080,
                            0, 0, 1920u << 16, 1080u << 16) < 0) {
            perror("drmModeSetPlane");
        }
        wait_one_vblank();

        pthread_mutex_lock(&pres_mtx);
        front_idx = idx;
        inflight_idx = -1;
        pthread_cond_broadcast(&pres_done_cv);
        pthread_mutex_unlock(&pres_mtx);
    }
    return NULL;
}

static uint32_t find_prop(int fd, uint32_t obj, uint32_t type, const char *name) {
    drmModeObjectProperties *props = drmModeObjectGetProperties(fd, obj, type);
    if (!props) return 0;
    uint32_t id = 0;
    for (uint32_t i = 0; i < props->count_props; i++) {
        drmModePropertyRes *p = drmModeGetProperty(fd, props->props[i]);
        if (p) {
            if (!strcmp(p->name, name)) id = p->prop_id;
            drmModeFreeProperty(p);
        }
    }
    drmModeFreeObjectProperties(props);
    return id;
}

int drm_scanout_init(int width, int height) {
    W = width; H = height;
    card = -1;
    for (int ci = 0; ci < 8; ci++) {
        char devp[32];
        snprintf(devp, sizeof devp, "/dev/dri/card%d", ci);
        int fd = open(devp, O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        drmModeRes *tr = drmModeGetResources(fd);
        if (tr && tr->count_crtcs > 0 && tr->count_connectors > 0) {
            drmModeFreeResources(tr);
            card = fd;
            printf("drm: opened %s\n", devp);
            break;
        }
        if (tr) drmModeFreeResources(tr);
        close(fd);
    }
    if (card < 0) { fprintf(stderr, "no KMS /dev/dri/cardX with CRTC found\n"); return -1; }
    drmSetClientCap(card, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);

    drmModePlane *pl = NULL;
    {
        drmModePlaneRes *pr = drmModeGetPlaneResources(card);
        uint32_t best_alpha = 0, best_ar24 = 0, best_any = 0;
        if (pr) {
            for (uint32_t pi = 0; pi < pr->count_planes; pi++) {
                uint32_t pid = pr->planes[pi];
                drmModePlane *tp = drmModeGetPlane(card, pid);
                if (!tp) continue;
                int has_ar24 = 0;
                for (uint32_t fi = 0; fi < tp->count_formats; fi++) {
                    if (tp->formats[fi] == DRM_FORMAT_ARGB8888) has_ar24 = 1;
                }
                uint32_t ap = find_prop(card, pid, DRM_MODE_OBJECT_PLANE, "alpha");
                uint32_t pp = find_prop(card, pid, DRM_MODE_OBJECT_PLANE, "pattern");
                printf("drm: plane %u formats=%u ar24=%d alpha_prop=%u pattern_prop=%u fb=%u crtc=%u\n",
                       pid, tp->count_formats, has_ar24, ap, pp, tp->fb_id, tp->crtc_id);
                if (ap && has_ar24 && !best_alpha) best_alpha = pid;
                if (has_ar24 && !pp && !best_ar24) best_ar24 = pid;
                if (has_ar24 && !best_any) best_any = pid;
                drmModeFreePlane(tp);
            }
            drmModeFreePlaneResources(pr);
        }
        uint32_t chosen_pid = best_alpha ? best_alpha : (best_ar24 ? best_ar24 : best_any);
        if (chosen_pid) {
            plane_id = chosen_pid;
            pl = drmModeGetPlane(card, plane_id);
        }
    }
    if (!pl) { fprintf(stderr, "graphics plane unavailable\n"); return -1; }
    saved_fb = pl->fb_id;
    saved_crtc = pl->crtc_id;
    saved_x = pl->crtc_x;
    saved_y = pl->crtc_y;
    have_saved = 1;
    drmModeFreePlane(pl);

    drmModeRes *res = drmModeGetResources(card);
    if (!res || res->count_crtcs < 1) { fprintf(stderr, "no crtc\n"); return -1; }
    crtc_id = saved_crtc ? saved_crtc : res->crtcs[0];
    drmModeCrtc *crtc = drmModeGetCrtc(card, crtc_id);
    if (crtc) {
        saved_w = crtc->width;
        saved_h = crtc->height;
        printf("drm: crtc %u mode %ux%u saved plane fb=%u crtc=%u\n", crtc_id, crtc->width, crtc->height, saved_fb, saved_crtc);
        drmModeFreeCrtc(crtc);
    }
    drmModeFreeResources(res);
    alpha_prop = find_prop(card, plane_id, DRM_MODE_OBJECT_PLANE, "alpha");
    printf("drm: plane 37 alpha prop=%u\n", alpha_prop);

    EGLDisplay dpy = eglGetCurrentDisplay();
    PFNEGLCREATEIMAGEKHRPROC create_image = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
    PFNGLEGLIMAGETARGETRENDERBUFFERSTORAGEOESPROC image_rb = (PFNGLEGLIMAGETARGETRENDERBUFFERSTORAGEOESPROC)eglGetProcAddress("glEGLImageTargetRenderbufferStorageOES");
    if (!create_image || !image_rb) { fprintf(stderr, "dmabuf import entry points missing\n"); return -1; }

    for (int i = 0; i < NBUF; i++) {
        struct drm_mode_create_dumb creq;
        memset(&creq, 0, sizeof creq);
        /* Mali-400 MP2 writes 16x16 tiles; 1080 = 67.5*16 leaves 8 rows (15 pages)
         * unmapped in the GPU MMU unless backing BO height is aligned to 1088! */
        creq.width = 1920; creq.height = (1080 + 15) & ~15; creq.bpp = 32;
        if (ioctl(card, DRM_IOCTL_MODE_CREATE_DUMB, &creq) < 0) { perror("create dumb"); return -1; }
        bufs[i].handle = creq.handle;
        bufs[i].pitch = creq.pitch;
        bufs[i].size = creq.size;
        if (drmPrimeHandleToFD(card, creq.handle, DRM_CLOEXEC | DRM_RDWR, &bufs[i].prime) < 0) { perror("prime"); return -1; }
        uint32_t handles[4] = {creq.handle, 0, 0, 0};
        uint32_t pitches[4] = {creq.pitch, 0, 0, 0};
        uint32_t offsets[4] = {0, 0, 0, 0};
        if (drmModeAddFB2(card, 1920, 1080, DRM_FORMAT_ARGB8888, handles, pitches, offsets, &bufs[i].fb, 0) < 0) {
            perror("AddFB2"); return -1;
        }
        EGLint attr[] = {
            EGL_WIDTH, 1920, EGL_HEIGHT, 1080,
            EGL_LINUX_DRM_FOURCC_EXT, DRM_FORMAT_ARGB8888,
            EGL_DMA_BUF_PLANE0_FD_EXT, bufs[i].prime,
            EGL_DMA_BUF_PLANE0_OFFSET_EXT, 0,
            EGL_DMA_BUF_PLANE0_PITCH_EXT, (EGLint)creq.pitch,
            EGL_NONE
        };
        bufs[i].img = create_image(dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, attr);
        if (!bufs[i].img) { fprintf(stderr, "eglCreateImageKHR failed 0x%x\n", eglGetError()); return -1; }
        glGenRenderbuffers(1, &bufs[i].rb);
        glBindRenderbuffer(GL_RENDERBUFFER, bufs[i].rb);
        image_rb(GL_RENDERBUFFER, bufs[i].img);
        bufs[i].depth = 0; /* Phase 5P: no unused 1080p depth RB on scanout FBO */
        glGenFramebuffers(1, &bufs[i].fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, bufs[i].fbo);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, bufs[i].rb);
        GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        printf("drm: buf%d fb=%u pitch=%u fbo=0x%x\n", i, bufs[i].fb, bufs[i].pitch, st);
        if (st != GL_FRAMEBUFFER_COMPLETE) return -1;
    }
    /* Phase 5Q: If CRTC was off (e.g., after zynqmp-dpsub rebind for live_audio),
     * enable CRTC at 1920x1080@60 so zynqmp_disp_enable() starts DP live video + live audio! */
    if (saved_w == 0 || saved_h == 0) {
        drmModeRes *r2 = drmModeGetResources(card);
        uint32_t conn_id = 0;
        drmModeModeInfo chosen;
        int have_mode = 0;
        if (r2) {
            for (int ci = 0; ci < r2->count_connectors && !conn_id; ci++) {
                drmModeConnector *cn = drmModeGetConnector(card, r2->connectors[ci]);
                if (!cn) continue;
                if (cn->connection == DRM_MODE_CONNECTED && cn->count_modes > 0) {
                    conn_id = cn->connector_id;
                    chosen = cn->modes[0];
                    for (int mi = 0; mi < cn->count_modes; mi++) {
                        if (cn->modes[mi].hdisplay == 1920 && cn->modes[mi].vdisplay == 1080) {
                            chosen = cn->modes[mi];
                            break;
                        }
                    }
                    have_mode = 1;
                }
                drmModeFreeConnector(cn);
            }
            drmModeFreeResources(r2);
        }
        if (!have_mode) {
            memset(&chosen, 0, sizeof chosen);
            chosen.clock = 148500;
            chosen.hdisplay = 1920; chosen.hsync_start = 2008; chosen.hsync_end = 2052; chosen.htotal = 2200;
            chosen.vdisplay = 1080; chosen.vsync_start = 1084; chosen.vsync_end = 1089; chosen.vtotal = 1125;
            chosen.vrefresh = 60;
            chosen.flags = DRM_MODE_FLAG_PHSYNC | DRM_MODE_FLAG_PVSYNC;
            chosen.type = DRM_MODE_TYPE_USERDEF;
            strncpy(chosen.name, "1920x1080", sizeof(chosen.name) - 1);
            drmModeRes *r3 = drmModeGetResources(card);
            if (r3 && r3->count_connectors > 0) conn_id = r3->connectors[0];
            if (r3) drmModeFreeResources(r3);
        }
        if (conn_id) {
            /* Clear buf0 to transparent black first */
            glBindFramebuffer(GL_FRAMEBUFFER, bufs[0].fbo);
            glClearColor(0, 0, 0, 0);
            glClear(GL_COLOR_BUFFER_BIT);
            glFinish();
            if (drmModeSetCrtc(card, crtc_id, bufs[0].fb, 0, 0, &conn_id, 1, &chosen) == 0) {
                printf("drm: enabled crtc %u on conn %u mode %ux%u@%u (live_audio active)\n",
                       crtc_id, conn_id, chosen.hdisplay, chosen.vdisplay, chosen.vrefresh);
                plane_format_switched = 1;
            } else {
                perror("drmModeSetCrtc");
            }
        }
    }
    front_idx = 0; draw_idx = 1; pending_idx = -1; inflight_idx = -1; presenter_stop = 0; presenter_started = 0;
    glBindFramebuffer(GL_FRAMEBUFFER, bufs[draw_idx].fbo);
    return 0;
}

unsigned drm_scanout_fbo(void) { return bufs[draw_idx].fbo; }

void drm_scanout_set_alpha(uint32_t alpha) {
    if (card < 0 || !alpha_prop) return;
    if (drmModeObjectSetProperty(card, plane_id, DRM_MODE_OBJECT_PLANE, alpha_prop, alpha) < 0)
        perror("set alpha");
}

static GLuint blit_prog;
static GLuint blit_vbo = 0;
static GLint blit_tex_loc = -1;

void drm_scanout_blit(unsigned src_tex, int src_w, int src_h) {
    (void)src_w; (void)src_h;
    if (!blit_prog) {
        const char *vs = "attribute vec2 a_pos; attribute vec2 a_uv; varying vec2 v_uv; void main(){ gl_Position=vec4(a_pos,0.0,1.0); v_uv=a_uv; }\n";
        const char *fs = "precision mediump float; varying vec2 v_uv; uniform sampler2D u_tex; void main(){ gl_FragColor = vec4(texture2D(u_tex, v_uv).rgb, 1.0); }\n";
        GLuint v = glCreateShader(GL_VERTEX_SHADER); glShaderSource(v, 1, &vs, NULL); glCompileShader(v);
        GLuint f = glCreateShader(GL_FRAGMENT_SHADER); glShaderSource(f, 1, &fs, NULL); glCompileShader(f);
        blit_prog = glCreateProgram();
        glAttachShader(blit_prog, v); glAttachShader(blit_prog, f);
        glBindAttribLocation(blit_prog, 0, "a_pos");
        glBindAttribLocation(blit_prog, 1, "a_uv");
        glLinkProgram(blit_prog);
        blit_tex_loc = glGetUniformLocation(blit_prog, "u_tex");
        float q[] = { -1,-1,0,1, 1,-1,1,1, -1,1,0,0, 1,-1,1,1, 1,1,1,0, -1,1,0,0 };
        glGenBuffers(1, &blit_vbo);
        glBindBuffer(GL_ARRAY_BUFFER, blit_vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof q, q, GL_STATIC_DRAW);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, bufs[draw_idx].fbo);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    /* Phase 5P: glClear eliminates 8.3 MB DDR4 tile-reload readback on Mali-400 (Lima)
     * and fills 4:3 side pillars with opaque black (alpha=1.0). */
    glViewport(0, 0, 1920, 1080);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    /* Pixel-accurate 4:3 (1440x1080 centered in 1920x1080): -25% fragment shader work */
    glViewport(240, 0, 1440, 1080);
    glUseProgram(blit_prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, src_tex);
    glUniform1i(blit_tex_loc, 0);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBindBuffer(GL_ARRAY_BUFFER, blit_vbo);
    glEnableVertexAttribArray(0); glEnableVertexAttribArray(1);
    glDisableVertexAttribArray(2); glDisableVertexAttribArray(3); glDisableVertexAttribArray(4);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, (void *)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, (void *)8);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisableVertexAttribArray(1);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void drm_scanout_probe(unsigned swap_no) {
    if (card < 0) return;
    int idx = last_submitted_idx;
    struct drm_mode_map_dumb mreq;
    memset(&mreq, 0, sizeof mreq);
    mreq.handle = bufs[idx].handle;
    if (ioctl(card, DRM_IOCTL_MODE_MAP_DUMB, &mreq) < 0) return;
    struct dma_buf_sync sync_start = { .flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
    ioctl(bufs[idx].prime, DMA_BUF_IOCTL_SYNC, &sync_start);
    uint8_t *map = mmap(NULL, bufs[idx].size, PROT_READ, MAP_SHARED, card, mreq.offset);
    if (map == MAP_FAILED) return;
    unsigned nonblack = 0, a0 = 0, aff = 0, n = 0, asum = 0;
    for (int y = 0; y < 1080; y += 6) {
        const uint8_t *row = map + (size_t)y * bufs[idx].pitch;
        for (int x = 0; x < 1920; x += 6) {
            const uint8_t *p = row + x * 4;
            n++;
            if (p[0] | p[1] | p[2]) nonblack++;
            if (p[3] == 0) a0++;
            if (p[3] == 255) aff++;
            asum += p[3];
        }
    }
    const uint8_t *c = map + (size_t)540 * bufs[idx].pitch + 960 * 4;
    printf("scanout probe swap=%u buf=%d samples=%u nonblack=%u alpha0=%u alpha255=%u alpha_avg=%u center=%02x%02x%02x%02x\n",
           swap_no, idx, n, nonblack, a0, aff, n ? asum / n : 0, c[3], c[2], c[1], c[0]);
    fflush(stdout);
    munmap(map, bufs[idx].size);
    struct dma_buf_sync sync_end = { .flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ };
    ioctl(bufs[idx].prime, DMA_BUF_IOCTL_SYNC, &sync_end);
}

static int sync_finish_mode = -1;
void drm_scanout_present(int vsync) {
    if (sync_finish_mode < 0) {
        const char *e = getenv("VOODOO_SYNC_FINISH");
        sync_finish_mode = (e && e[0] == '1') ? 1 : 0;
        printf("drm: present sync_finish=%d (async glFlush+dmabuf-poll=%d)\n", sync_finish_mode, !sync_finish_mode);
        fflush(stdout);
    }
    double t0 = drm_now_ms();
    if (sync_finish_mode || prof_pres_n == 0u) glFinish(); else glFlush();
    double t1 = drm_now_ms();
    double glf_dt = t1 - t0;
    prof_glf_ms += glf_dt;
    if (glf_dt > prof_glf_max) prof_glf_max = glf_dt;
    if (prof_pres_n < 1000u) { prof_glf_first1k += glf_dt; prof_n_first1k++; }
    else { prof_glf_post1k += glf_dt; prof_n_post1k++; }
    prof_pres_n++;
    (void)vsync;
    if (!presenter_started) {
        if (pthread_create(&presenter_tid, NULL, presenter_thread, NULL) == 0)
            presenter_started = 1;
    }
    if (presenter_started) {
        pthread_mutex_lock(&pres_mtx);
        int submitted = draw_idx;
        last_submitted_idx = submitted;
        pending_idx = submitted;
        pthread_cond_signal(&pres_cv);

        double tw0 = drm_now_ms();
        int next = -1;
        for (;;) {
            for (int b = 0; b < NBUF; b++) {
                if (b != front_idx && b != inflight_idx && b != pending_idx) {
                    next = b;
                    break;
                }
            }
            if (next >= 0) break;
            pthread_cond_wait(&pres_done_cv, &pres_mtx);
        }
        prof_wait_ms += (drm_now_ms() - tw0);
        draw_idx = next;
        pthread_mutex_unlock(&pres_mtx);
    } else {
        int idx = draw_idx;
        last_submitted_idx = idx;
        if (!plane_format_switched) {
            drmModeSetPlane(card, plane_id, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
            usleep(50000);
            plane_format_switched = 1;
        }
        drmModeSetPlane(card, plane_id, crtc_id, bufs[idx].fb, 0,
                        0, 0, 1920, 1080, 0, 0, 1920u << 16, 1080u << 16);
        if (vsync) {
            drmVBlank vbl;
            memset(&vbl, 0, sizeof vbl);
            vbl.request.type = DRM_VBLANK_RELATIVE;
            vbl.request.sequence = 1;
            drmWaitVBlank(card, &vbl);
        }
        draw_idx = 1 - idx;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, bufs[draw_idx].fbo);
}

void drm_scanout_shutdown(void) {
    if (prof_pres_n) printf("drm_prof: n=%u glFinish=%.1fms (%.2f/f max=%.2f first1k=%.2f/f post1k=%.2f/f) wait=%.1fms (%.2f/f)\n",
                            prof_pres_n, prof_glf_ms, prof_glf_ms/prof_pres_n, prof_glf_max,
                            prof_n_first1k ? prof_glf_first1k/prof_n_first1k : 0.0,
                            prof_n_post1k ? prof_glf_post1k/prof_n_post1k : 0.0,
                            prof_wait_ms, prof_wait_ms/prof_pres_n);
    if (card < 0) return;
    if (presenter_started) {
        pthread_mutex_lock(&pres_mtx);
        presenter_stop = 1;
        pthread_cond_signal(&pres_cv);
        pthread_mutex_unlock(&pres_mtx);
        pthread_join(presenter_tid, NULL);
        presenter_started = 0;
    }
    if (have_saved && saved_crtc) {
        uint32_t dw = saved_w ? saved_w : 1920, dh = saved_h ? saved_h : 1080;
        if (plane_format_switched) {
            drmModeSetPlane(card, plane_id, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
            usleep(50000);
            plane_format_switched = 0;
        }
        if (drmModeSetPlane(card, plane_id, saved_crtc, saved_fb, 0,
                            saved_x, saved_y, dw, dh,
                            0, 0, dw << 16, dh << 16) < 0)
            perror("restore plane");
        else printf("drm: restored plane 37 fb=%u\n", saved_fb);
    }
    for (int i = 0; i < NBUF; i++) {
        if (bufs[i].fb) drmModeRmFB(card, bufs[i].fb);
        if (bufs[i].handle) {
            struct drm_mode_destroy_dumb dreq;
            memset(&dreq, 0, sizeof dreq);
            dreq.handle = bufs[i].handle;
            ioctl(card, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
        }
        if (bufs[i].prime >= 0) close(bufs[i].prime);
    }
    close(card);
    card = -1;
}

void drm_scanout_dump(const char *path) { (void)path; }

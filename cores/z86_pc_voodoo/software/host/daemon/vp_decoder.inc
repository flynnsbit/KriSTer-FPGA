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
    if (n_swap == 0) lfb_sync_mark_triangle(1);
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


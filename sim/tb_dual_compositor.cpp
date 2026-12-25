#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cassert>
#include "Vtb_dual_compositor.h"
#include "verilated.h"

static void tick(Vtb_dual_compositor *d) {
    d->clk_aud = 1; d->clk_dp = 1; d->eval();
    d->clk_aud = 0; d->clk_dp = 0; d->eval();
}

static void sync_ctrl(Vtb_dual_compositor *d, uint8_t mode, uint8_t corner, uint8_t amode) {
    d->comp_mode  = mode;
    d->pip_corner = corner;
    d->audio_mode = amode;
    for (int i = 0; i < 4; i++) tick(d);
}

static void sample_px(Vtb_dual_compositor *d, uint16_t x, uint16_t y, uint8_t de,
                      uint8_t &r, uint8_t &g, uint8_t &b) {
    d->hcnt = x;
    d->vcnt = y;
    d->de   = de;
    tick(d);
    r = d->out_r; g = d->out_g; b = d->out_b;
}

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    auto *d = new Vtb_dual_compositor;

    d->rst_aud = 1; d->rst_dp = 1;
    d->comp_mode = 0; d->pip_corner = 0; d->audio_mode = 0;
    d->aud_valid = 0;
    d->a_aud_l = 0; d->a_aud_r = 0; d->b_aud_l = 0; d->b_aud_r = 0;
    d->hcnt = 0; d->vcnt = 0; d->de = 0;
    d->a_r = 0xAA; d->a_g = 0x11; d->a_b = 0x22;
    d->b_r = 0x33; d->b_g = 0xBB; d->b_b = 0x44;
    for (int i = 0; i < 4; i++) tick(d);
    d->rst_aud = 0; d->rst_dp = 0;
    tick(d);

    uint8_t r, g, b;

    // 1. Mode 0: Full-screen Core A bypass + blanking check
    sync_ctrl(d, 0, 0, 0);
    sample_px(d, 100, 100, 0, r, g, b);
    assert(d->out_de == 0 && r == 0 && g == 0 && b == 0);
    sample_px(d, 100, 100, 1, r, g, b);
    assert(d->out_de == 1 && r == 0xAA && g == 0x11 && b == 0x22);
    sample_px(d, 1500, 500, 1, r, g, b);
    assert(r == 0xAA && g == 0x11 && b == 0x22);

    // 2. Mode 1: Full-screen Core B
    sync_ctrl(d, 1, 0, 0);
    sample_px(d, 100, 100, 1, r, g, b);
    assert(r == 0x33 && g == 0xBB && b == 0x44);
    sample_px(d, 1800, 900, 1, r, g, b);
    assert(r == 0x33 && g == 0xBB && b == 0x44);

    // 3. Mode 2: Side-by-Side Split-Screen (Left Core A, Divider x=959..960, Right Core B)
    sync_ctrl(d, 2, 0, 0);
    sample_px(d, 958, 540, 1, r, g, b);
    assert(r == 0xAA && g == 0x11 && b == 0x22);
    sample_px(d, 959, 540, 1, r, g, b);
    assert(r == 0x38 && g == 0x40 && b == 0x48);
    sample_px(d, 960, 540, 1, r, g, b);
    assert(r == 0x38 && g == 0x40 && b == 0x48);
    sample_px(d, 961, 540, 1, r, g, b);
    assert(r == 0x33 && g == 0xBB && b == 0x44);

    // 4. Mode 3: Picture-in-Picture across all 4 corners (TR, BR, TL, BL)
    const uint16_t exp_x0[4] = {1408, 1408, 32, 32};
    const uint16_t exp_y0[4] = {32,   778,  32, 778};
    for (int c = 0; c < 4; c++) {
        sync_ctrl(d, 3, (uint8_t)c, 0);
        uint16_t x0 = exp_x0[c], y0 = exp_y0[c];
        // Outside border -> Core A
        sample_px(d, x0 - 3, y0, 1, r, g, b);
        assert(r == 0xAA && g == 0x11 && b == 0x22);
        // On 2 px border -> border color
        sample_px(d, x0 - 1, y0, 1, r, g, b);
        assert(r == 0xD0 && g == 0xF0 && b == 0xFF);
        sample_px(d, x0 + 480, y0 + 100, 1, r, g, b);
        assert(r == 0xD0 && g == 0xF0 && b == 0xFF);
        // Inside PiP -> Core B
        sample_px(d, x0, y0, 1, r, g, b);
        assert(r == 0x33 && g == 0xBB && b == 0x44);
        sample_px(d, x0 + 479, y0 + 269, 1, r, g, b);
        assert(r == 0x33 && g == 0xBB && b == 0x44);
    }

    // 5. Audio routing & saturation clamping
    // Mode 0 (Auto -> Core A stereo)
    sync_ctrl(d, 0, 0, 0);
    d->aud_valid = 1;
    d->a_aud_l = 10000; d->a_aud_r = -4000;
    d->b_aud_l = 2000;  d->b_aud_r = 6000;
    tick(d);
    assert(d->out_aud_valid == 1 && (int16_t)d->out_aud_l == 10000 && (int16_t)d->out_aud_r == -4000);

    // Mode 1 (Auto -> Core B stereo)
    sync_ctrl(d, 1, 0, 0);
    tick(d);
    assert((int16_t)d->out_aud_l == 2000 && (int16_t)d->out_aud_r == 6000);

    // Mode 2 (Auto -> Split L=A_mono=(10000-4000)/2=3000, R=B_mono=(2000+6000)/2=4000)
    sync_ctrl(d, 2, 0, 0);
    tick(d);
    assert((int16_t)d->out_aud_l == 3000 && (int16_t)d->out_aud_r == 4000);

    // Mode 3 (Auto -> Saturated Mix)
    sync_ctrl(d, 3, 0, 0);
    d->a_aud_l = 25000;  d->b_aud_l = 20000;   // +45000 -> clamp +32767
    d->a_aud_r = -25000; d->b_aud_r = -20000;  // -45000 -> clamp -32768
    tick(d);
    assert((int16_t)d->out_aud_l == 32767 && (int16_t)d->out_aud_r == -32768);

    // Explicit audio_mode override: Force Split while in PiP mode
    sync_ctrl(d, 3, 0, 3);
    d->a_aud_l = 4000; d->a_aud_r = 8000;
    d->b_aud_l = -2000; d->b_aud_r = -6000;
    tick(d);
    assert((int16_t)d->out_aud_l == 6000 && (int16_t)d->out_aud_r == -4000);

    printf("PASS: tb_dual_compositor (4 video modes, 4 PiP corners, divider/border, audio L/R split & saturation)\n");
    delete d;
    return 0;
}

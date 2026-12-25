#include <vector>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cassert>
#include "Vtb_ascal.h"
#include "verilated.h"

static void tick_out(Vtb_ascal *dut);

static void tick_vid(Vtb_ascal *dut) {
    dut->clk_video = 0; dut->eval();
    dut->clk_video = 1; dut->eval();
    dut->clk_video = 0; dut->eval();
    // On live silicon clk_out (148.5 MHz) runs continuously to drain the async pixel FIFO
    tick_out(dut);
}

static void tick_out(Vtb_ascal *dut) {
    dut->clk_out = 0; dut->eval();
    dut->clk_out = 1; dut->eval();
    dut->clk_out = 0; dut->eval();
}

// Feed a complete video frame of (w x h) with quadrant-coded colors:
//   Top-Left     (x < w/2, y < h/2): Red    (0xE0, x_tag, y_tag)
//   Top-Right    (x >=w/2, y < h/2): Green  (0x00, 0xE0,  0x20)
//   Bottom-Left  (x < w/2, y >=h/2): Blue   (0x10, 0x20,  0xE0)
//   Bottom-Right (x >=w/2, y >=h/2): Yellow (0xF0, 0xF0,  0x10)
static void feed_quadrant_frame(Vtb_ascal *dut, int w, int h, int arx, int ary, int rot) {
    dut->video_arx = arx;
    dut->video_ary = ary;
    dut->rotate    = rot;
    dut->ce_pixel  = 1;
    dut->vga_vs    = 0;
    dut->vga_hs    = 0;
    dut->vga_de    = 0;

    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            dut->vga_de = 1;
            dut->vga_hs = 0;
            bool right = (x >= w / 2);
            bool bot   = (y >= h / 2);
            if (!right && !bot) {
                dut->vga_r = 0xE0; dut->vga_g = (uint8_t)(x & 0x7F); dut->vga_b = (uint8_t)(y & 0x7F);
            } else if (right && !bot) {
                dut->vga_r = 0x00; dut->vga_g = 0xE0; dut->vga_b = 0x20;
            } else if (!right && bot) {
                dut->vga_r = 0x10; dut->vga_g = 0x20; dut->vga_b = 0xE0;
            } else {
                dut->vga_r = 0xF0; dut->vga_g = 0xF0; dut->vga_b = 0x10;
            }
            tick_vid(dut);
        }
        // Horizontal blanking + HSync pulse
        dut->vga_de = 0;
        dut->vga_r = dut->vga_g = dut->vga_b = 0;
        dut->vga_hs = 1; tick_vid(dut);
        dut->vga_hs = 0; tick_vid(dut);
    }

    // VSync pulse -> commits frame & toggles CDC
    dut->vga_de = 0;
    dut->vga_vs = 1; tick_vid(dut);
    dut->vga_vs = 0; tick_vid(dut);
}

static void wait_cfg_ready(Vtb_ascal *dut) {
    // Allow CDC 3-FF sync + up to 2 back-to-back 96-cycle divider passes
    for (int i = 0; i < 240; i++) {
        dut->out_de = 0;
        tick_out(dut);
    }
    assert(dut->cfg_ready == 1);
}

struct RGB { uint8_t r, g, b; bool in_vp; };

static RGB sample_out(Vtb_ascal *dut, int x, int y) {
    dut->out_x  = x;
    dut->out_y  = y;
    dut->out_de = 1;
    for (int p = 0; p < 8; p++) tick_out(dut);
    RGB c { (uint8_t)dut->out_r, (uint8_t)dut->out_g, (uint8_t)dut->out_b, dut->out_in_vp != 0 };
    return c;
}

static int classify_quad(const RGB &c) {
    if (c.r == 0xE0) return 0; // TL Red
    if (c.r == 0x00 && c.g == 0xE0 && c.b == 0x20) return 1; // TR Green
    if (c.r == 0x10 && c.g == 0x20 && c.b == 0xE0) return 2; // BL Blue
    if (c.r == 0xF0 && c.g == 0xF0 && c.b == 0x10) return 3; // BR Yellow
    return -1;
}

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    Vtb_ascal *dut = new Vtb_ascal;

    // Reset both clock domains
    dut->rst_video = 1;
    dut->rst_out   = 1;
    dut->out_w     = 1920;
    dut->out_h     = 1080;
    dut->filter_mode = 0;
    for (int i = 0; i < 5; i++) { tick_vid(dut); tick_out(dut); }
    dut->rst_video = 0;
    dut->rst_out   = 0;

    // =========================================================================
    // TEST 1: 256x224 (4:3) scaled into 1920x1080 (exact 1440x1080 pillarbox)
    // =========================================================================
    feed_quadrant_frame(dut, 256, 224, 4, 3, 0);
    wait_cfg_ready(dut);

    assert(dut->meas_src_w == 256 && dut->meas_src_h == 224);
    assert(dut->vp_w == 1440 && dut->vp_h == 1080);
    assert(dut->vp_x0 == 240 && dut->vp_y0 == 0);

    // Check left/right pillarbox black bars
    RGB p_left = sample_out(dut, 100, 540);
    assert(!p_left.in_vp && p_left.r == 0 && p_left.g == 0 && p_left.b == 0);
    RGB p_right = sample_out(dut, 1800, 540);
    assert(!p_right.in_vp && p_right.r == 0 && p_right.g == 0 && p_right.b == 0);

    // Check 4 quadrants inside viewport [240..1679, 0..1079]
    assert(classify_quad(sample_out(dut, 240 + 100, 100)) == 0); // TL Red
    assert(classify_quad(sample_out(dut, 240 + 1300, 100)) == 1); // TR Green
    assert(classify_quad(sample_out(dut, 240 + 100, 900)) == 2); // BL Blue
    assert(classify_quad(sample_out(dut, 240 + 1300, 900)) == 3); // BR Yellow

    // Also verify 640x480 output raster (exact 640x480 full fit for 4:3)
    dut->out_w = 640; dut->out_h = 480;
    wait_cfg_ready(dut);
    assert(dut->vp_w == 640 && dut->vp_h == 480 && dut->vp_x0 == 0 && dut->vp_y0 == 0);
    assert(classify_quad(sample_out(dut, 10, 10)) == 0);
    assert(classify_quad(sample_out(dut, 620, 470)) == 3);
    printf("[PASS] Test 1: 256x224 (4:3) -> 1920x1080 pillarbox (vp=%ux%u @ %u,%u) & 640x480 exact\n",
           1440, 1080, 240, 0);

    // =========================================================================
    // TEST 2: TATE 90 deg CW & 270 deg CCW rotation of 288x224 vertical arcade
    // =========================================================================
    dut->out_w = 1920; dut->out_h = 1080;
    // 90 deg CW: 4:3 source becomes 3:4 -> vp_h=1080, vp_w=(1080*3)/4=810, x0=(1920-810)/2=555
    feed_quadrant_frame(dut, 288, 224, 4, 3, 1);
    wait_cfg_ready(dut);
    assert(dut->meas_src_w == 288 && dut->meas_src_h == 224);
    assert(dut->vp_w == 810 && dut->vp_h == 1080 && dut->vp_x0 == 555 && dut->vp_y0 == 0);
    // Under 90 deg CW:
    //   new TL <- old BL (Blue=2)
    //   new TR <- old TL (Red=0)
    //   new BR <- old TR (Green=1)
    //   new BL <- old BR (Yellow=3)
    assert(classify_quad(sample_out(dut, 555 + 50,  50))   == 2);
    assert(classify_quad(sample_out(dut, 555 + 750, 50))   == 0);
    assert(classify_quad(sample_out(dut, 555 + 750, 1000)) == 1);
    assert(classify_quad(sample_out(dut, 555 + 50,  1000)) == 3);

    // 270 deg CCW:
    //   new TL <- old TR (Green=1)
    //   new BL <- old TL (Red=0)
    //   new BR <- old BL (Blue=2)
    //   new TR <- old BR (Yellow=3)
    feed_quadrant_frame(dut, 288, 224, 4, 3, 3);
    wait_cfg_ready(dut);
    assert(dut->vp_w == 810 && dut->vp_h == 1080 && dut->vp_x0 == 555 && dut->vp_y0 == 0);
    assert(classify_quad(sample_out(dut, 555 + 50,  50))   == 1);
    assert(classify_quad(sample_out(dut, 555 + 50,  1000)) == 0);
    assert(classify_quad(sample_out(dut, 555 + 750, 1000)) == 2);
    assert(classify_quad(sample_out(dut, 555 + 750, 50))   == 3);
    printf("[PASS] Test 2: TATE 90 CW & 270 CCW (288x224 -> vp=810x1080 @ 555,0) all 4 quadrants verified\n");

    // =========================================================================
    // TEST 3: Dynamic resolution switch (256x224 -> 320x240) + triple-buffer idx
    // =========================================================================
    uint8_t idx_before = dut->fb_rd_idx;
    feed_quadrant_frame(dut, 256, 224, 16, 9, 0);
    wait_cfg_ready(dut);
    assert(dut->meas_src_w == 256 && dut->meas_src_h == 224);
    assert(dut->vp_w == 1920 && dut->vp_h == 1080 && dut->vp_x0 == 0 && dut->vp_y0 == 0);
    assert(dut->fb_rd_idx != idx_before);

    // Mid-stream switch to 320x240 (4:3)
    feed_quadrant_frame(dut, 320, 240, 4, 3, 0);
    wait_cfg_ready(dut);
    assert(dut->meas_src_w == 320 && dut->meas_src_h == 240);
    assert(dut->vp_w == 1440 && dut->vp_h == 1080 && dut->vp_x0 == 240 && dut->vp_y0 == 0);
    assert(classify_quad(sample_out(dut, 240 + 100, 100)) == 0);
    assert(classify_quad(sample_out(dut, 240 + 1300, 900)) == 3);
    // Verify exact pixel coordinate tag inside TL quadrant (x=0, y=0 -> g=0, b=0)
    RGB corner0 = sample_out(dut, 240, 0);
    assert(corner0.in_vp && corner0.r == 0xE0 && corner0.g == 0 && corner0.b == 0);
    printf("[PASS] Test 3: Dynamic resolution switch 256x224 (16:9) -> 320x240 (4:3) auto-relocked cleanly\n");

    // =========================================================================
    // TEST 4: Sharp-Bilinear (filter_mode=1) & Smooth Bilinear (filter_mode=2)
    //   Scan across the TL(Red 0xE0) -> TR(Green 0x00) horizontal boundary at
    //   src_x=160 (out_x = 240 + 720 = 960) on row y=54 (src_y=12)
    // =========================================================================
    // Helper to scan a horizontal line segment [x0..x1] with 8-cycle pipeline flush
    auto scan_line = [&](int mode, int y, int x0, int x1, std::vector<RGB> &out) {
        dut->filter_mode = mode;
        out.clear();
        int len = x1 - x0 + 1;
        for (int i = 0; i < len + 8; i++) {
            int cx = (i < len) ? (x0 + i) : x1;
            dut->out_x  = cx;
            dut->out_y  = y;
            dut->out_de = (i < len) ? 1 : 0;
            tick_out(dut);
            if (i >= 7 && (i - 7) < len) {
                out.push_back({(uint8_t)dut->out_r, (uint8_t)dut->out_g, (uint8_t)dut->out_b, dut->out_in_vp != 0});
            }
        }
    };

    // Prime previous source row (src_y=10 at y=46) into ping-pong row buffer, then scan src_y=11 interior (y=51, fy~85>=64)
    std::vector<RGB> dummy, line_nn, line_sb, line_bl;
    scan_line(0, 46, 945, 975, dummy);
    scan_line(0, 51, 945, 975, line_nn);
    scan_line(1, 51, 945, 975, line_sb);
    scan_line(2, 51, 945, 975, line_bl);

    // 1) Nearest-neighbor: abrupt jump 0xE0 -> 0x00 with NO intermediate values
    int nn_mid = 0;
    for (auto &c : line_nn) if (c.r > 0 && c.r < 0xE0) nn_mid++;
    assert(nn_mid == 0);

    // 2) Sharp-Bilinear: crisp interiors (exact 0xE0 on left, exact 0x00 on right)
    //    AND smooth intermediate blend right on the edge!
    //    With 320->1440 (4.5x upscale), pixel 160 starts at vx=720 (out_x=960, fx=0).
    //    At x=960 (idx 15): fx=0 -> blend starts at 0xE0; x=961 (idx 16): fx~57 -> blended!
    //    At x=962..964 (idx 17..19): fx>=64 -> crisp 0x00 interior!
    int sb_blended = 0, sb_crisp_l = 0, sb_crisp_r = 0;
    for (size_t i = 0; i < line_sb.size(); i++) {
        if (line_sb[i].r == 0xE0) sb_crisp_l++;
        else if (line_sb[i].r == 0x00) sb_crisp_r++;
        else sb_blended++;
    }
    assert(sb_crisp_l >= 8 && sb_crisp_r >= 8 && sb_blended >= 1 && sb_blended <= 3);

    // 3) Smooth Bilinear: wider gradual ramp across the full 4.5-pixel source width
    int bl_blended = 0;
    for (auto &c : line_bl) if (c.r > 0 && c.r < 0xE0) bl_blended++;
    assert(bl_blended >= sb_blended && bl_blended >= 3);

    printf("[PASS] Test 4: Filter modes verified (NN mid=%d, Sharp-Bilinear crispL=%d/mid=%d/crispR=%d, Bilinear mid=%d)\n",
           nn_mid, sb_crisp_l, sb_blended, sb_crisp_r, bl_blended);
    printf("ALL tb_ascal TESTS PASSED (4/4)\n");
    delete dut;
    return 0;
}

#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include "Vkv260_ascal.h"
#include "verilated.h"

struct AscalSim {
    Vkv260_ascal *dut;

    void tick_both() {
        dut->clk_video = 1; dut->clk_out = 1; dut->eval();
        dut->clk_video = 0; dut->clk_out = 0; dut->eval();
    }

    void tick_out(int n = 1) {
        for (int i = 0; i < n; i++) {
            dut->clk_out = 1; dut->eval();
            dut->clk_out = 0; dut->eval();
        }
    }

    void push_frame(int w, int h, int arx, int ary, int rot) {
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
                // Distinct color tags at the 4 corners, neutral grey elsewhere
                uint8_t r = 0x20, g = 0x20, b = 0x20;
                if (x < 4 && y < 4)            { r = 0xFF; g = 0x00; b = 0x00; } // TL = RED
                else if (x >= w - 4 && y < 4)  { r = 0x00; g = 0xFF; b = 0x00; } // TR = GREEN
                else if (x < 4 && y >= h - 4)  { r = 0x00; g = 0x00; b = 0xFF; } // BL = BLUE
                else if (x >= w - 4 && y >= h - 4) { r = 0xFF; g = 0xFF; b = 0x00; } // BR = YELLOW
                dut->vga_r = r; dut->vga_g = g; dut->vga_b = b;
                // Step 2 clk_out per clk_video so async FIFO never overflows
                dut->clk_video = 1; dut->clk_out = 1; dut->eval();
                dut->clk_video = 0; dut->clk_out = 0; dut->eval();
                dut->clk_out = 1; dut->eval();
                dut->clk_out = 0; dut->eval();
            }
            dut->vga_de = 0;
            dut->vga_hs = 1;
            tick_both();
            dut->vga_hs = 0;
            tick_both();
        }
        // VSync rising edge commits frame metadata
        dut->vga_vs = 1;
        tick_both();
        dut->vga_vs = 0;
        tick_both();
        // Drain FIFO + iterative divider (~150 clk_out cycles) with parked raster for vblank_commit
        dut->out_de = 0; dut->out_x = 0; dut->out_y = 0;
        tick_out(220);
    }

    uint32_t sample_pixel(int ox, int oy) {
        // Drive (ox, oy) and flush 8-cycle pipeline
        dut->out_de = 1;
        dut->out_x  = ox;
        dut->out_y  = oy;
        tick_out(1);
        dut->out_de = 0;
        for (int i = 0; i < 9; i++) {
            tick_out(1);
            if (dut->out_valid) {
                return ((uint32_t)dut->out_r << 16) | ((uint32_t)dut->out_g << 8) | dut->out_b;
            }
        }
        return 0xDEAD0000u;
    }

    bool verify_case(const char *name, int w, int h, int arx, int ary, int rot,
                     int exp_x0, int exp_w, int exp_h, int n_frames) {
        dut->rst_video = 1; dut->rst_out = 1;
        dut->out_w = 1920; dut->out_h = 1080; dut->filter_mode = 0;
        for (int i = 0; i < 6; i++) tick_both();
        dut->rst_video = 0; dut->rst_out = 0;
        for (int i = 0; i < 4; i++) tick_both();

        for (int f = 0; f < n_frames; f++) push_frame(w, h, arx, ary, rot);

        int vx0 = dut->vp_x0, vy0 = dut->vp_y0, vw = dut->vp_w, vh = dut->vp_h;
        // Sample the 4 corners of the output viewport
        uint32_t c_tl = sample_pixel(vx0 + 1,      vy0 + 1);
        uint32_t c_tr = sample_pixel(vx0 + vw - 2, vy0 + 1);
        uint32_t c_bl = sample_pixel(vx0 + 1,      vy0 + vh - 2);
        uint32_t c_br = sample_pixel(vx0 + vw - 2, vy0 + vh - 2);
        uint32_t c_pl = sample_pixel(vx0 > 5 ? 2 : 0, 500); // pillarbox black

        // For rot=0: TL=RED, TR=GREEN, BL=BLUE, BR=YELLOW
        // For rot=1 (90 CW): sx=v, sy=(h-1)-u ->
        //   output TL (u=0,v=0) -> src (0, h-1) = BLUE
        //   output TR (u=h-1,v=0) -> src (0, 0) = RED
        //   output BL (u=0,v=w-1) -> src (w-1, h-1) = YELLOW
        //   output BR (u=h-1,v=w-1) -> src (w-1, 0) = GREEN
        uint32_t e_tl = (rot == 1) ? 0x0000FFu : 0xFF0000u;
        uint32_t e_tr = (rot == 1) ? 0xFF0000u : 0x00FF00u;
        uint32_t e_bl = (rot == 1) ? 0xFFFF00u : 0x0000FFu;
        uint32_t e_br = (rot == 1) ? 0x00FF00u : 0xFFFF00u;

        bool ok = (vx0 == exp_x0 && vy0 == 0 && vw == exp_w && vh == exp_h &&
                   c_tl == e_tl && c_tr == e_tr && c_bl == e_bl && c_br == e_br && c_pl == 0x000000u);

        std::printf("%s %-16s src=%4dx%3d meas=%3dx%3d rot=%d vp=(%3d,%d %4dx%4d) corners=[%06x %06x %06x %06x] pillar=%06x\n",
                    ok ? "PASS" : "FAIL", name, w, h, dut->meas_src_w, dut->meas_src_h, rot,
                    vx0, vy0, vw, vh, c_tl, c_tr, c_bl, c_br, c_pl);
        return ok;
    }
};

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    auto *dut = new Vkv260_ascal;
    AscalSim sim{dut};

    bool ok = true;
    ok &= sim.verify_case("digdug_288x224",  288,  224, 3,    4,    1, 555,  810, 1080, 1);
    ok &= sim.verify_case("pacman_576x224",  576,  224, 2219, 2880, 1, 544,  832, 1080, 1);
    ok &= sim.verify_case("invad_1040x224",  1040, 224, 3,    4,    1, 555,  810, 1080, 2);
    ok &= sim.verify_case("land_256x240",    256,  240, 4,    3,    0, 240, 1440, 1080, 1);
    delete dut;
    return ok ? 0 : 1;
}

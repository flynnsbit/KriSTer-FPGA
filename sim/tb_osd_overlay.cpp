#include <cassert>
#include <cstdint>
#include <cstdio>
#include "Vtb_osd_overlay.h"
#include "verilated.h"

static Vtb_osd_overlay *dut;

static void tick_sys() {
    dut->clk_sys = 0; dut->eval();
    dut->clk_sys = 1; dut->eval();
}

static void tick_dp() {
    dut->clk_dp = 0; dut->eval();
    dut->clk_dp = 1; dut->eval();
}

static void axi_write(uint8_t addr, uint32_t data) {
    dut->s_axi_awaddr = addr;
    dut->s_axi_awvalid = 1;
    dut->s_axi_wdata = data;
    dut->s_axi_wstrb = 0xF;
    dut->s_axi_wvalid = 1;
    dut->s_axi_bready = 1;
    for (int i = 0; i < 10; i++) {
        tick_sys();
        if (dut->s_axi_awready) dut->s_axi_awvalid = 0;
        if (dut->s_axi_wready)  dut->s_axi_wvalid = 0;
        if (dut->s_axi_bvalid)  break;
    }
    tick_sys();
    dut->s_axi_bready = 0;
    tick_sys();
}

static uint32_t axi_read(uint8_t addr) {
    dut->s_axi_araddr = addr;
    dut->s_axi_arvalid = 1;
    dut->s_axi_rready = 1;
    uint32_t v = 0;
    for (int i = 0; i < 10; i++) {
        tick_sys();
        if (dut->s_axi_arready) dut->s_axi_arvalid = 0;
        if (dut->s_axi_rvalid) { v = dut->s_axi_rdata; break; }
    }
    tick_sys();
    dut->s_axi_rready = 0;
    return v;
}

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    dut = new Vtb_osd_overlay;
    dut->rst_sys = 1; dut->rst_dp = 1;
    dut->in_r = 120; dut->in_g = 160; dut->in_b = 200;
    for (int i = 0; i < 5; i++) { tick_sys(); tick_dp(); }
    dut->rst_sys = 0; dut->rst_dp = 0;

    // Test 1: AXI-Lite OSD_ADDR auto-increment write
    axi_write(0x64, 0);
    axi_write(0x68, (1u << 8) | 'M'); // cell 0 = 'M' cyan
    axi_write(0x68, (0u << 8) | 'i'); // cell 1 = 'i' white
    axi_write(0x68, (3u << 8) | 'S'); // cell 2 = 'S' green
    assert(axi_read(0x64) == 3);
    printf("PASS [1/5]: AXI-Lite OSD_ADDR auto-increment verified (addr=3)\n");

    // Test 2: Bit-exact passthrough when osd_en == 0
    axi_write(0x60, 0x00);
    for (int i = 0; i < 6; i++) tick_dp();
    int pass_checks = 0;
    for (int y = 320; y < 370; y++) {
        for (int x = 450; x < 520; x++) {
            dut->hcnt = x; dut->vcnt = y;
            dut->h_last = (x == 519); dut->v_last = 0;
            dut->in_r = (x & 0xFF); dut->in_g = (y & 0xFF); dut->in_b = 0x5A;
            tick_dp();
            assert(dut->out_r == dut->in_r && dut->out_g == dut->in_g && dut->out_b == dut->in_b);
            pass_checks++;
        }
    }
    printf("PASS [2/5]: Disabled OSD bit-exact passthrough (%d pixels checked)\n", pass_checks);

    // Test 3: Enable OSD with highlight on row 1, scan lines 326..395 across X=458..520
    axi_write(0x60, 0x01 | (1u << 1) | (1u << 5)); // en=1, hi_row=1, hi_en=1, alpha=0
    for (int i = 0; i < 6; i++) tick_dp();

    int border_hits = 0, glyph_cyan_hits = 0, backdrop_dim_hits = 0, highlight_hits = 0, outside_hits = 0;
    dut->in_r = 120; dut->in_g = 160; dut->in_b = 200; // dimmed = (38, 54, 74); highlight = (48, 96, 142)

    for (int y = 326; y <= 395; y++) {
        for (int x = 456; x <= 530; x++) {
            dut->hcnt = x; dut->vcnt = y;
            dut->h_last = (x == 530); dut->v_last = 0;
            tick_dp();
            if (x >= 459) {
                // Stage d1 lags hcnt by 2 cycles -> pixel corresponds to (x-2, y)
                int px = x - 1;
                if (px < 460 || y < 328) {
                    assert(dut->out_r == 120 && dut->out_g == 160 && dut->out_b == 200);
                    outside_hits++;
                } else if (px < 464 || y < 332) {
                    assert(dut->out_r == 64 && dut->out_g == 216 && dut->out_b == 255);
                    border_hits++;
                } else if (y >= 348 && y <= 371 && px >= 480 && px < 504) {
                    // Row 0, Col 0 = 'M' in cyan (64,216,255) or dimmed backdrop (38,54,74)
                    if (dut->out_r == 64 && dut->out_g == 216 && dut->out_b == 255) glyph_cyan_hits++;
                    else { assert(dut->out_r == 38 && dut->out_g == 54 && dut->out_b == 74); backdrop_dim_hits++; }
                } else if (y >= 372 && y <= 395 && px >= 480 && px < 504) {
                    // Row 1 (highlighted, empty space ' ') -> highlight bar (48, 96, 142)
                    assert(dut->out_r == 48 && dut->out_g == 96 && dut->out_b == 142);
                    highlight_hits++;
                }
            }
        }
    }
    assert(outside_hits > 0 && border_hits > 0 && glyph_cyan_hits > 50 && backdrop_dim_hits > 50 && highlight_hits > 100);
    printf("PASS [3/5]: Border cyan (%d px), outside passthrough (%d px)\n", border_hits, outside_hits);
    printf("PASS [4/5]: Glyph 'M' cyan pixels (%d px) + alpha-dimmed backdrop (%d px)\n", glyph_cyan_hits, backdrop_dim_hits);
    printf("PASS [5/5]: Highlight row 1 bar (%d px)\n", highlight_hits);
    printf("ALL 5 VERILATOR OSD OVERLAY TESTS PASSED!\n");

    delete dut;
    return 0;
}

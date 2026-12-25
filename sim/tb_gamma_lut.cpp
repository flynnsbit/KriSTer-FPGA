#include "Vtb_gamma_lut.h"
#include "verilated.h"
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>

static void tick(Vtb_gamma_lut *d) {
    d->clk = 0; d->eval();
    d->clk = 1; d->eval();
}

static void axi_write(Vtb_gamma_lut *d, uint8_t addr, uint32_t data) {
    d->s_axi_awaddr  = addr;
    d->s_axi_awvalid = 1;
    d->s_axi_wdata   = data;
    d->s_axi_wstrb   = 0xF;
    d->s_axi_wvalid  = 1;
    d->s_axi_bready  = 1;
    int guard = 0;
    bool aw_done = false, w_done = false;
    while ((!aw_done || !w_done) && guard++ < 20) {
        tick(d);
        if (d->s_axi_awready) { aw_done = true; d->s_axi_awvalid = 0; }
        if (d->s_axi_wready)  { w_done  = true; d->s_axi_wvalid  = 0; }
    }
    assert(aw_done && w_done);
    guard = 0;
    while (!d->s_axi_bvalid && guard++ < 20) tick(d);
    assert(d->s_axi_bvalid && d->s_axi_bresp == 0);
    tick(d);
    d->s_axi_bready = 0;
}

static uint32_t axi_read(Vtb_gamma_lut *d, uint8_t addr) {
    d->s_axi_araddr  = addr;
    d->s_axi_arvalid = 1;
    d->s_axi_rready  = 1;
    bool ar_hs = false;
    int guard = 0;
    while (!d->s_axi_rvalid && guard++ < 20) {
        d->clk = 0; d->eval();
        bool ar_now = d->s_axi_arvalid && d->s_axi_arready;
        if (!ar_hs) assert(!d->s_axi_rvalid);
        d->clk = 1; d->eval();
        if (ar_now) { ar_hs = true; d->s_axi_arvalid = 0; }
    }
    assert(ar_hs && d->s_axi_rvalid && d->s_axi_rresp == 0);
    uint32_t v = d->s_axi_rdata;
    tick(d);
    d->s_axi_rready = 0;
    return v;
}

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    auto *d = new Vtb_gamma_lut;

    d->rst = 1; d->in_valid = 0; d->in_r = 0; d->in_g = 0; d->in_b = 0;
    d->s_axi_awvalid = 0; d->s_axi_wvalid = 0; d->s_axi_bready = 0;
    d->s_axi_arvalid = 0; d->s_axi_rready = 0;
    tick(d); tick(d);
    d->rst = 0; tick(d);

    // 1. STATUS signature & identity bypass (gamma_en = 0)
    uint32_t st = axi_read(d, 0x0C);
    assert((st & 0xFFFFFF00u) == 0x47414D00u && (st & 1u) == 0);
    d->in_valid = 1; d->in_r = 123; d->in_g = 45; d->in_b = 210;
    tick(d);
    assert(d->out_valid == 1 && d->out_r == 123 && d->out_g == 45 && d->out_b == 210);
    printf("PASS 1: STATUS magic + 1-cycle identity bypass\n");

    // 2. Inverted curve across ALL channels with auto-increment
    axi_write(d, 0x04, (1u << 10) | (3u << 8) | 0u); // auto_inc=1, ch=ALL, idx=0
    for (int i = 0; i < 256; i++) axi_write(d, 0x08, (uint32_t)(255 - i));
    axi_write(d, 0x00, 1u); // gamma_en = 1
    tick(d); tick(d); // 2-FF CDC sync into pixel domain
    d->in_valid = 1; d->in_r = 10; d->in_g = 128; d->in_b = 250;
    tick(d);
    assert(d->out_valid == 1 && d->out_r == 245 && d->out_g == 127 && d->out_b == 5);
    // Disable bypass restores original
    axi_write(d, 0x00, 0u);
    tick(d); tick(d); // 2-FF CDC sync
    tick(d);
    assert(d->out_r == 10 && d->out_g == 128 && d->out_b == 250);
    printf("PASS 2: inverted LUT + live enable/bypass toggle\n");

    // 3. Per-channel curves: R = CRT 2.2, G = sRGB-like (1/2.2), B = linear half
    uint8_t r_exp[256], g_exp[256], b_exp[256];
    for (int i = 0; i < 256; i++) {
        double x = i / 255.0;
        r_exp[i] = (uint8_t)std::lround(255.0 * std::pow(x, 2.2));
        g_exp[i] = (uint8_t)std::lround(255.0 * std::pow(x, 1.0 / 2.2));
        b_exp[i] = (uint8_t)(i >> 1);
    }
    axi_write(d, 0x04, (1u << 10) | (0u << 8) | 0u);
    for (int i = 0; i < 256; i++) axi_write(d, 0x08, r_exp[i]);
    axi_write(d, 0x04, (1u << 10) | (1u << 8) | 0u);
    for (int i = 0; i < 256; i++) axi_write(d, 0x08, g_exp[i]);
    axi_write(d, 0x04, (1u << 10) | (2u << 8) | 0u);
    for (int i = 0; i < 256; i++) axi_write(d, 0x08, b_exp[i]);

    // Verify AXI readback at index 128
    axi_write(d, 0x04, 128u);
    uint32_t rb = axi_read(d, 0x08);
    assert((rb & 0xFFu) == r_exp[128]);
    assert(((rb >> 8) & 0xFFu) == g_exp[128]);
    assert(((rb >> 16) & 0xFFu) == b_exp[128]);

    // Sweep all 256 values through video pipeline
    axi_write(d, 0x00, 1u);
    tick(d); tick(d); // 2-FF CDC sync
    for (int i = 0; i < 256; i++) {
        d->in_valid = 1; d->in_r = i; d->in_g = i; d->in_b = i;
        tick(d);
        assert(d->out_valid == 1);
        assert(d->out_r == r_exp[i] && d->out_g == g_exp[i] && d->out_b == b_exp[i]);
    }
    d->in_valid = 0; tick(d);
    assert(d->out_valid == 0);
    printf("PASS 3: per-channel CRT-2.2/sRGB/half curves + AXI readback (256/256 exact)\n");
    printf("ALL 3/3 tb_gamma_lut TESTS PASSED!\n");
    delete d;
    return 0;
}

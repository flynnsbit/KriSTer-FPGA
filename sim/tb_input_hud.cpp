#include <cassert>
#include <cstdint>
#include <cstdio>
#include "Vtb_input_hud.h"
#include "verilated.h"

static void step(Vtb_input_hud *dut, int n = 1) {
    for (int i = 0; i < n; i++) {
        dut->clk_sys = 0; dut->clk_dp = 0; dut->eval();
        dut->clk_sys = 1; dut->clk_dp = 1; dut->eval();
    }
}

static void probe(Vtb_input_hud *dut, uint16_t x, uint16_t y,
                  uint8_t bg_r, uint8_t bg_g, uint8_t bg_b,
                  uint8_t &r, uint8_t &g, uint8_t &b) {
    dut->hcnt = x;
    dut->vcnt = y;
    dut->in_r = bg_r;
    dut->in_g = bg_g;
    dut->in_b = bg_b;
    step(dut, 1);
    r = dut->out_r;
    g = dut->out_g;
    b = dut->out_b;
}

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    auto *dut = new Vtb_input_hud;

    dut->rst_sys = 1; dut->rst_dp = 1;
    dut->hud_enable = 0; dut->joystick_0 = 0; dut->core_fps_bcd = 0x60;
    dut->hcnt = 0; dut->vcnt = 0; dut->in_r = 0; dut->in_g = 0; dut->in_b = 0;
    step(dut, 4);
    dut->rst_sys = 0; dut->rst_dp = 0;
    step(dut, 4);

    uint8_t r, g, b;

    // Test 1: Disabled bypass inside HUD box must pass background bit-exact
    probe(dut, 32 + 40, 960 + 20, 0xAA, 0x55, 0xCC, r, g, b);
    assert(r == 0xAA && g == 0x55 && b == 0xCC);
    printf("  [PASS] Bypass when hud_enable=0 (exact background pass-through)\n");

    // Test 2: Enable HUD, sync across 2-FF CDC
    dut->hud_enable = 1;
    dut->joystick_0 = 0x0000;
    dut->core_fps_bcd = 0x60;
    step(dut, 5);

    // Outside box -> exact pass-through
    probe(dut, 10, 10, 0x42, 0x84, 0xC6, r, g, b);
    assert(r == 0x42 && g == 0x84 && b == 0xC6);

    // Border pixel (lx=0, ly=0)
    probe(dut, 32, 960, 0x80, 0x80, 0x80, r, g, b);
    assert(r == 0x38 && g == 0xBD && b == 0xF8);

    // Semi-transparent backdrop (lx=5, ly=5): 50% of 0x80 (0x40) + navy tint (0x08, 0x0E, 0x18)
    probe(dut, 32 + 5, 960 + 5, 0x80, 0x80, 0x80, r, g, b);
    assert(r == 0x48 && g == 0x4E && b == 0x58);
    printf("  [PASS] Border + 50%% alpha-blend backdrop over background video\n");

    // Test 3: Inactive vs Active D-Pad Up (bit 3) at lx=40, ly=20
    probe(dut, 32 + 40, 960 + 20, 0x40, 0x40, 0x40, r, g, b);
    assert(r == 0x40 && g == 0x48 && b == 0x54); // inactive slate
    dut->joystick_0 = (1u << 3) | (1u << 4) | (1u << 11); // Up + A + Start
    step(dut, 5);
    probe(dut, 32 + 40, 960 + 20, 0x40, 0x40, 0x40, r, g, b);
    assert(r == 0x38 && g == 0xE8 && b == 0xFF); // active D-pad cyan

    // Active Action button A (bit 4) at lx=145, ly=55
    probe(dut, 32 + 145, 960 + 55, 0x40, 0x40, 0x40, r, g, b);
    assert(r == 0x34 && g == 0xD3 && b == 0x99); // active emerald

    // Active Start button (bit 11) at lx=100, ly=52
    probe(dut, 32 + 100, 960 + 52, 0x40, 0x40, 0x40, r, g, b);
    assert(r == 0xFB && g == 0xBF && b == 0x24); // active amber gold
    printf("  [PASS] D-Pad Up, Action A, Start highlight pixels verified\n");

    // Test 4: Live FPS readout ("60") + green health dot
    // Tens digit '6' top-left pixel (lx=228, ly=24) -> white
    probe(dut, 32 + 228, 960 + 24, 0x00, 0x00, 0x00, r, g, b);
    assert(r == 0xF8 && g == 0xFA && b == 0xFC);
    // Health dot (lx=268, ly=32) at 60 fps -> green
    probe(dut, 32 + 268, 960 + 32, 0x00, 0x00, 0x00, r, g, b);
    assert(r == 0x22 && g == 0xC5 && b == 0x5E);
    // Drop FPS to 30 -> red health dot
    dut->core_fps_bcd = 0x30;
    step(dut, 5);
    probe(dut, 32 + 268, 960 + 32, 0x00, 0x00, 0x00, r, g, b);
    assert(r == 0xEF && g == 0x44 && b == 0x44);
    printf("  [PASS] Live 2-digit BCD FPS glyph & green/red health dot verified\n");

    delete dut;
    printf("ALL tb_input_hud tests PASSED!\n");
    return 0;
}

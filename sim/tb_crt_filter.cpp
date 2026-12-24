#include "Vtb_crt_filter.h"
#include "verilated.h"
#include <cassert>
#include <cstdio>

static void tick(Vtb_crt_filter *d) {
    d->clk_dp = 0; d->eval();
    d->clk_dp = 1; d->eval();
}

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    auto *d = new Vtb_crt_filter();
    d->rst_dp = 1; d->crt_ctrl = 0; d->active = 1;
    d->x_mod3 = 0; d->y_sub = 0; d->vcnt_low = 0;
    d->in_r = 200; d->in_g = 160; d->in_b = 120;
    tick(d); tick(d);
    d->rst_dp = 0;

    // 1. Bypass when crt_ctrl == 0 (bit-exact passthrough)
    d->crt_ctrl = 0x00; d->y_sub = 2; d->x_mod3 = 1;
    tick(d); tick(d); tick(d);
    assert(d->out_r == 200 && d->out_g == 160 && d->out_b == 120);
    printf("PASS 1: bit-exact passthrough when disabled\n");

    // 2. Scanlines 50% (mode 2) on y_sub==2, untouched on y_sub==0,1
    d->crt_ctrl = 0x02;
    tick(d); tick(d); tick(d);
    d->y_sub = 0; d->eval();
    assert(d->out_r == 200 && d->out_g == 160 && d->out_b == 120);
    d->y_sub = 2; d->eval();
    assert(d->out_r == 100 && d->out_g == 80 && d->out_b == 60);
    printf("PASS 2: scanlines 50%% on y_sub==2 only\n");

    // 3. Scanlines 75% dim (mode 3) -> 25% brightness
    d->crt_ctrl = 0x03;
    tick(d); tick(d); tick(d);
    d->y_sub = 2; d->eval();
    assert(d->out_r == 50 && d->out_g == 40 && d->out_b == 30);
    printf("PASS 3: scanlines 75%% dim exact\n");

    // 4. Aperture Grille shadow mask (mask_mode=1 -> crt_ctrl=0x04)
    d->crt_ctrl = 0x04; d->y_sub = 0;
    tick(d); tick(d); tick(d);
    d->x_mod3 = 0; d->eval(); // R dominant, G/B at 75%
    assert(d->out_r == 200 && d->out_g == 120 && d->out_b == 90);
    d->x_mod3 = 1; d->eval(); // G dominant, R/B at 75%
    assert(d->out_r == 150 && d->out_g == 160 && d->out_b == 90);
    d->x_mod3 = 2; d->eval(); // B dominant, R/G at 75%
    assert(d->out_r == 150 && d->out_g == 120 && d->out_b == 120);
    printf("PASS 4: Aperture Grille RGB stripe mask exact\n");

    // 5. Brightness boost +25% (boost_mode=2 -> 0x20) with saturation
    d->crt_ctrl = 0x20; d->in_r = 240; d->in_g = 160; d->in_b = 100;
    tick(d); tick(d); tick(d);
    d->eval();
    assert(d->out_r == 255 && d->out_g == 200 && d->out_b == 125);
    printf("PASS 5: brightness boost +25%% + saturation exact\n");

    // 6. Inactive viewport bypasses filter
    d->active = 0; d->eval();
    assert(d->out_r == 240 && d->out_g == 160 && d->out_b == 100);
    printf("PASS 6: inactive viewport bypass exact\n");

    printf("ALL 6/6 tb_crt_filter TESTS PASSED!\n");
    delete d;
    return 0;
}

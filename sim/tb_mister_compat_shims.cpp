#include <cstdio>
#include <cstdlib>
#include "Vtb_mister_compat_shims.h"
#include "verilated.h"

static void tick(Vtb_mister_compat_shims *tb) {
    tb->clk = 0; tb->clk2 = 0; tb->eval();
    tb->clk = 1; tb->clk2 = 1; tb->eval();
}

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    auto *tb = new Vtb_mister_compat_shims();
    tb->rst = 1; tb->we = 0; tb->fifo_rd = 0; tb->be = 3;
    for (int i = 0; i < 4; i++) tick(tb);
    tb->rst = 0;

    // 1. Write 0xABCD to addr 0x10
    tb->we = 1; tb->addr = 0x10; tb->din = 0xABCD; tb->be = 3;
    tick(tb);
    // 2. Partial byte write: low byte -> 0x55
    tb->we = 1; tb->addr = 0x10; tb->din = 0x0055; tb->be = 1;
    tick(tb);
    tb->we = 0;
    tick(tb);
    if (tb->sp_q != 0xAB55 || tb->dp_q != 0xAB55) {
        fprintf(stderr, "FAIL altsyncram: sp=%04x dp=%04x\n", tb->sp_q, tb->dp_q);
        return 1;
    }
    if (tb->dpram_q != 0x0055) {
        fprintf(stderr, "FAIL altdpram: %04x\n", tb->dpram_q);
        return 1;
    }
    // 3. Check mult (0x0055 * 7 = 85 * 7 = 595) and div (85 / 5 = 17 r 0)
    tb->din = 85;
    tick(tb);
    if (tb->mult_res != 595 || tb->div_q != 17 || tb->div_r != 0) {
        fprintf(stderr, "FAIL lpm_mult/divide: mul=%u div=%u rem=%u\n", tb->mult_res, tb->div_q, tb->div_r);
        return 1;
    }
    // 4. Read scfifo & dcfifo (first pushed word was 0xABCD)
    for (int i = 0; i < 4; i++) tick(tb);
    tb->fifo_rd = 1;
    tick(tb);
    tb->fifo_rd = 0;
    if (tb->scfifo_q != 0xABCD || tb->dcfifo_q != 0xABCD) {
        fprintf(stderr, "FAIL fifo: sc=%04x dc=%04x\n", tb->scfifo_q, tb->dcfifo_q);
        return 1;
    }
    printf("PASS tb_mister_compat_shims: altsyncram(BWE)+altdpram+scfifo+dcfifo+lpm_mult+lpm_divide all bit-exact!\n");
    delete tb;
    return 0;
}

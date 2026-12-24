#include "Vtb_hps_io.h"
#include "verilated.h"
#include <cassert>
#include <cstdio>

static void tick(Vtb_hps_io *d) { d->clk = 0; d->eval(); d->clk = 1; d->eval(); }

static void axi_wr(Vtb_hps_io *d, uint8_t addr, uint32_t data) {
    d->s_axi_awaddr = addr; d->s_axi_awvalid = 1;
    d->s_axi_wdata = data;  d->s_axi_wstrb = 0xF; d->s_axi_wvalid = 1;
    d->s_axi_bready = 1;
    for (int i = 0; i < 8; i++) {
        tick(d);
        if (d->s_axi_awready) d->s_axi_awvalid = 0;
        if (d->s_axi_wready)  d->s_axi_wvalid = 0;
        if (d->s_axi_bvalid)  break;
    }
    assert(d->s_axi_bvalid);
    tick(d);
    d->s_axi_bready = 0;
}

static uint32_t axi_rd(Vtb_hps_io *d, uint8_t addr) {
    d->s_axi_araddr = addr; d->s_axi_arvalid = 1; d->s_axi_rready = 1;
    for (int i = 0; i < 8; i++) {
        tick(d);
        if (d->s_axi_arready) d->s_axi_arvalid = 0;
        if (d->s_axi_rvalid)  break;
    }
    assert(d->s_axi_rvalid);
    uint32_t v = d->s_axi_rdata;
    tick(d);
    d->s_axi_rready = 0;
    return v;
}

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    auto *d = new Vtb_hps_io();
    d->rst = 1; d->sd_lba = 0x12345678u; d->sd_rd = 1; d->sd_wr = 0;
    tick(d); tick(d);
    d->rst = 0; tick(d);

    axi_wr(d, 0x00, 0xDEADBEEFu);
    axi_wr(d, 0x04, 0xCAFEBABEu);
    assert(d->status == 0xCAFEBABEDEADBEEFULL);
    assert(axi_rd(d, 0x00) == 0xDEADBEEFu && axi_rd(d, 0x04) == 0xCAFEBABEu);
    printf("PASS 1: 64-bit status R/W exact\n");

    axi_wr(d, 0x08, 0x105u); axi_wr(d, 0x0C, 0x20Au);
    axi_wr(d, 0x10, 0x30Fu); axi_wr(d, 0x14, 0x4FFu);
    assert(d->joystick_0 == 0x105u && d->joystick_1 == 0x20Au && d->joystick_2 == 0x30Fu && d->joystick_3 == 0x4FFu);
    printf("PASS 2: 4-player joystick injection exact\n");

    uint32_t prev_t = (d->ps2_key >> 10) & 1u;
    axi_wr(d, 0x18, 0x11Cu);
    assert(((d->ps2_key >> 10) & 1u) != prev_t && (d->ps2_key & 0x3FFu) == 0x11Cu);
    printf("PASS 3: PS2 key strobe toggle exact\n");

    axi_wr(d, 0x20, 0x0301u);
    axi_wr(d, 0x24, 0x1000u);
    axi_wr(d, 0x28, 0x1234u);
    assert(d->ioctl_download == 1 && d->ioctl_index == 3 && d->ioctl_dout == 0x1234u);
    assert(axi_rd(d, 0x24) == 0x1002u);
    axi_wr(d, 0x28, 0x5678u);
    assert(d->ioctl_dout == 0x5678u && axi_rd(d, 0x24) == 0x1004u);
    printf("PASS 4: ioctl ROM streaming + auto-increment exact\n");

    assert(axi_rd(d, 0x30) == 0x12345678u && (axi_rd(d, 0x34) & 3u) == 1u);
    axi_wr(d, 0x38, 1u);
    assert(d->sd_ack == 1 && (axi_rd(d, 0x34) & 4u) == 4u);
    axi_wr(d, 0x38, 0u);
    assert(d->sd_ack == 0);
    printf("PASS 5: SD block storage handshake exact\n");

    printf("ALL 5/5 tb_hps_io TESTS PASSED!\n");
    delete d;
    return 0;
}

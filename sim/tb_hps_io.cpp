#include "Vtb_hps_io.h"
#include "verilated.h"
#include <cassert>
#include <cstdint>
#include <cstdio>

static void tick(Vtb_hps_io *d) { d->clk = 0; d->eval(); d->clk = 1; d->eval(); }

static void axi_wr(Vtb_hps_io *d, uint16_t addr, uint32_t data, uint8_t strb = 0xF) {
    d->s_axi_awaddr = addr; d->s_axi_awvalid = 1;
    d->s_axi_wdata = data;  d->s_axi_wstrb = strb; d->s_axi_wvalid = 1;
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

static uint32_t axi_rd(Vtb_hps_io *d, uint16_t addr) {
    d->s_axi_araddr = addr; d->s_axi_arvalid = 1; d->s_axi_rready = 1;
    bool ar_hs = false;
    for (int i = 0; i < 8; i++) {
        d->clk = 0; d->eval();
        bool ar_now = d->s_axi_arvalid && d->s_axi_arready;
        // Strict AXI4-Lite A3.3.1: rvalid must never assert before AR handshake
        if (!ar_hs) assert(!d->s_axi_rvalid);
        d->clk = 1; d->eval();
        if (ar_now) { ar_hs = true; d->s_axi_arvalid = 0; }
        if (d->s_axi_rvalid) break;
    }
    assert(ar_hs && d->s_axi_rvalid);
    uint32_t v = d->s_axi_rdata;
    tick(d);
    d->s_axi_rready = 0;
    return v;
}

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    auto *d = new Vtb_hps_io();
    d->rst = 1;
    d->ioctl_wait = 0;
    d->sd_lba_0 = 0x12345678u; d->sd_lba_1 = 0x11112222u;
    d->sd_lba_2 = 0x33334444u; d->sd_lba_3 = 0x55556666u;
    d->sd_rd = 0x1u; d->sd_wr = 0x0u;
    d->sd_buff_addr = 0; d->sd_buff_din = 0; d->sd_buff_wr = 0;
    d->rumble = 0; d->uart_tx_data = 0; d->uart_tx_valid = 0; d->uart_rx_ready = 0;
    d->info_req = 0; d->info_code = 0; d->bk_dirty = 0;
    tick(d); tick(d);
    d->rst = 0; tick(d);

    // 1. 64-bit status R/W (v1 backward compatibility)
    axi_wr(d, 0x000, 0xDEADBEEFu);
    axi_wr(d, 0x004, 0xCAFEBABEu);
    assert(d->status == 0xCAFEBABEDEADBEEFULL);
    assert(axi_rd(d, 0x000) == 0xDEADBEEFu && axi_rd(d, 0x004) == 0xCAFEBABEu);
    printf("PASS 1: 64-bit status R/W exact\n");

    // 2. 4-player joystick injection (v1)
    axi_wr(d, 0x008, 0x105u); axi_wr(d, 0x00C, 0x20Au);
    axi_wr(d, 0x010, 0x30Fu); axi_wr(d, 0x014, 0x4FFu);
    assert(d->joystick_0 == 0x105u && d->joystick_1 == 0x20Au &&
           d->joystick_2 == 0x30Fu && d->joystick_3 == 0x4FFu);
    printf("PASS 2: 4-player joystick injection exact\n");

    // 3. PS2 key toggle strobe (v1)
    uint32_t prev_t = (d->ps2_key >> 10) & 1u;
    axi_wr(d, 0x018, 0x11Cu);
    assert(((d->ps2_key >> 10) & 1u) != prev_t && (d->ps2_key & 0x3FFu) == 0x11Cu);
    printf("PASS 3: PS2 key strobe toggle exact\n");

    // 4. ioctl ROM streaming + auto-increment + ioctl_wait readback (v1+v2)
    d->ioctl_wait = 1;
    assert(axi_rd(d, 0x02C) == 1u);
    d->ioctl_wait = 0;
    axi_wr(d, 0x020, 0x0301u);
    axi_wr(d, 0x024, 0x1000u);
    axi_wr(d, 0x028, 0x1234u);
    assert(d->ioctl_download == 1 && d->ioctl_index == 3 && d->ioctl_dout == 0x1234u);
    assert(axi_rd(d, 0x024) == 0x1002u);
    axi_wr(d, 0x028, 0x5678u);
    assert(d->ioctl_dout == 0x5678u && axi_rd(d, 0x024) == 0x1004u);
    printf("PASS 4: ioctl ROM streaming + auto-increment + wait exact\n");

    // 5. SD block storage handshake (v1 compat + 4-slot LBAs & mount)
    assert(axi_rd(d, 0x030) == 0x12345678u && (axi_rd(d, 0x034) & 3u) == 1u);
    assert(axi_rd(d, 0x03C) == 0x11112222u && axi_rd(d, 0x040) == 0x33334444u &&
           axi_rd(d, 0x044) == 0x55556666u);
    axi_wr(d, 0x038, 0x5u);
    assert(d->sd_ack == 0x5u && (axi_rd(d, 0x034) & 4u) == 4u &&
           ((axi_rd(d, 0x034) >> 12) & 0xFu) == 0x5u);
    axi_wr(d, 0x038, 0u);
    assert(d->sd_ack == 0u);

    // Mount slot 2 readonly with 64-bit size
    axi_wr(d, 0x048, 0x80000000u);
    axi_wr(d, 0x04C, 0x00000001u);
    assert(d->img_size == 0x0000000180000000ULL);
    // Capture 1-cycle img_mounted pulse on write to 0x050
    d->s_axi_awaddr = 0x050; d->s_axi_awvalid = 1;
    d->s_axi_wdata = 0x44u; d->s_axi_wstrb = 0xF; d->s_axi_wvalid = 1; d->s_axi_bready = 1;
    int saw_mount = 0;
    for (int i = 0; i < 8; i++) {
        tick(d);
        if (d->img_mounted == 0x4u) saw_mount++;
        if (d->s_axi_awready) d->s_axi_awvalid = 0;
        if (d->s_axi_wready)  d->s_axi_wvalid = 0;
        if (d->s_axi_bvalid)  break;
    }
    tick(d);
    d->s_axi_bready = 0;
    assert(saw_mount == 1 && d->img_mounted == 0 && d->img_readonly == 0x4u);
    printf("PASS 5: 4-slot SD mount + LBAs + 64-bit img_size exact\n");

    // 6. 512-byte dual-port sector buffer round-trip (PS -> Core and Core -> PS)
    for (int w = 0; w < 128; w++) {
        uint32_t v = ((uint32_t)((w*4+3)&0xFF) << 24) | ((uint32_t)((w*4+2)&0xFF) << 16) |
                     ((uint32_t)((w*4+1)&0xFF) << 8)  |  (uint32_t)((w*4+0)&0xFF);
        axi_wr(d, (uint16_t)(0x200 + w * 4), v);
    }
    for (int b = 0; b < 512; b++) {
        d->sd_buff_addr = (uint16_t)b;
        d->eval();
        assert(d->sd_buff_dout == (uint8_t)(b & 0xFF));
    }
    // Core writes inverted pattern back
    for (int b = 0; b < 512; b++) {
        d->sd_buff_addr = (uint16_t)b;
        d->sd_buff_din  = (uint8_t)((~b) & 0xFF);
        d->sd_buff_wr   = 1;
        tick(d);
    }
    d->sd_buff_wr = 0;
    for (int w = 0; w < 128; w++) {
        uint32_t got = axi_rd(d, (uint16_t)(0x200 + w * 4));
        uint32_t exp = ((uint32_t)((~(w*4+3))&0xFF) << 24) | ((uint32_t)((~(w*4+2))&0xFF) << 16) |
                       ((uint32_t)((~(w*4+1))&0xFF) << 8)  |  (uint32_t)((~(w*4+0))&0xFF);
        assert(got == exp);
    }
    printf("PASS 6: 512-byte dual-port SD sector buffer PS<->Core exact\n");

    // 7. RTC (65-bit BCD + toggle) & Timestamp (33-bit + toggle)
    uint32_t rtc_t0 = d->rtc[2] & 1u;
    axi_wr(d, 0x054, 0x25123045u); // day=25, hr=12, min=30, sec=45 (BCD)
    axi_wr(d, 0x058, 0x00052612u); // dow=5, yr=26, mon=12 (BCD)
    assert(d->rtc[0] == 0x25123045u && d->rtc[1] == 0x00052612u && (d->rtc[2] & 1u) != rtc_t0);
    uint32_t ts_t0 = (uint32_t)((d->timestamp >> 32) & 1ULL);
    axi_wr(d, 0x05C, 0x694D0000u);
    assert((uint32_t)(d->timestamp & 0xFFFFFFFFULL) == 0x694D0000u &&
           (uint32_t)((d->timestamp >> 32) & 1ULL) != ts_t0);
    printf("PASS 7: BCD RTC[64:0] & Timestamp[32:0] toggle exact\n");

    // 8. Rich peripherals: dual analog, spinners, paddles, lightgun, rumble
    axi_wr(d, 0x060, 0x807F1234u);
    axi_wr(d, 0x064, 0xAABBCCDDu);
    axi_wr(d, 0x068, 0x11223344u);
    axi_wr(d, 0x06C, 0x55667788u);
    assert(d->joystick_l_analog_0 == 0x1234u && d->joystick_l_analog_1 == 0x807Fu);
    assert(d->joystick_l_analog_2 == 0xCCDDu && d->joystick_l_analog_3 == 0xAABBu);
    assert(d->joystick_r_analog_0 == 0x3344u && d->joystick_r_analog_1 == 0x1122u);
    assert(d->joystick_r_analog_2 == 0x7788u && d->joystick_r_analog_3 == 0x5566u);

    uint32_t sp0_t = (d->spinner_0 >> 8) & 1u;
    uint32_t sp1_t = (d->spinner_1 >> 8) & 1u;
    axi_wr(d, 0x070, 0x000080F5u); // update spinner_0 only (bit15=1, bit31=0)
    assert(((d->spinner_0 >> 8) & 1u) != sp0_t && (d->spinner_0 & 0xFFu) == 0xF5u);
    assert(((d->spinner_1 >> 8) & 1u) == sp1_t); // unchanged!
    axi_wr(d, 0x070, 0x802A0000u); // update spinner_1 only
    assert(((d->spinner_1 >> 8) & 1u) != sp1_t && (d->spinner_1 & 0xFFu) == 0x2Au);

    axi_wr(d, 0x078, 0x11223344u);
    assert(d->paddle_0 == 0x44u && d->paddle_1 == 0x33u &&
           d->paddle_2 == 0x22u && d->paddle_3 == 0x11u);
    axi_wr(d, 0x07C, 0x00F00140u);
    axi_wr(d, 0x080, 0x9u);
    assert(d->lightgun_x == 0x0140u && d->lightgun_y == 0x00F0u && d->lightgun_trig == 0x9u);
    d->rumble = 0xAu; tick(d);
    assert(axi_rd(d, 0x084) == 0xAu);
    printf("PASS 8: Dual-analog, spinner, paddle, lightgun & rumble exact\n");

    // 9. UART 64-byte TX & RX FIFO loopback
    const char *msg = "MIDI-KV260!";
    for (int i = 0; msg[i]; i++) {
        axi_wr(d, 0x088, (uint8_t)msg[i]); // PS -> Core RX FIFO
    }
    assert(((axi_rd(d, 0x08C) >> 8) & 0x7Fu) == 11u);
    for (int i = 0; msg[i]; i++) {
        assert(d->uart_rx_valid == 1 && d->uart_rx_data == (uint8_t)msg[i]);
        d->uart_rx_ready = 1;
        tick(d);
    }
    d->uart_rx_ready = 0; tick(d);
    assert(d->uart_rx_valid == 0);

    // Core -> PS TX FIFO
    for (int i = 0; msg[i]; i++) {
        assert(d->uart_tx_ready == 1);
        d->uart_tx_data = (uint8_t)msg[i];
        d->uart_tx_valid = 1;
        tick(d);
    }
    d->uart_tx_valid = 0; tick(d);
    assert((axi_rd(d, 0x08C) & 0x7Fu) == 11u);
    for (int i = 0; msg[i]; i++) {
        uint32_t v = axi_rd(d, 0x088);
        assert((v & 0x100u) == 0x100u && (v & 0xFFu) == (uint8_t)msg[i]);
    }
    assert((axi_rd(d, 0x088) & 0x100u) == 0u); // empty
    printf("PASS 9: UART 64-byte TX/RX FIFO loopback exact\n");

    // 10. info_req/info_code toast + bk_dirty/bk_save_ack handshake
    d->info_req = 1; d->info_code = 0x42u; d->bk_dirty = 1;
    tick(d);
    d->info_req = 0; d->bk_dirty = 0;
    tick(d);
    uint32_t ib = axi_rd(d, 0x090);
    assert((ib & 1u) == 1u && ((ib >> 8) & 0xFFu) == 0x42u && ((ib >> 16) & 1u) == 1u);
    axi_wr(d, 0x090, 0x3u); // clear info_req & ack bk_dirty
    ib = axi_rd(d, 0x090);
    assert((ib & 1u) == 0u && ((ib >> 16) & 1u) == 0u);
    printf("PASS 10: info_req toast & bk_dirty/bk_save_ack exact\n");

    // 11. wstrb byte-enable on status reg + sticky bk_save_ack_lat
    axi_wr(d, 0x000, 0x11223344u, 0xF);
    axi_wr(d, 0x000, 0xAABBCCDDu, 0x5); // bytes 0 & 2 only -> 0x11BB33DD
    assert((d->status & 0xFFFFFFFFULL) == 0x11BB33DDULL);
    assert((axi_rd(d, 0x090) & (1u << 17)) != 0u); // sticky bk_save_ack_lat visible to PS!
    axi_wr(d, 0x090, 0x8u); // clear bk_save_ack_lat
    assert((axi_rd(d, 0x090) & (1u << 17)) == 0u);
    printf("PASS 11: A3.3.1 read handshake, wstrb partial writes & sticky bk_save_ack_lat exact\n");

    // 12. ioctl_wait stalls AXI write & suppresses ioctl_wr until core is ready
    axi_wr(d, 0x024, 0x100u);
    d->ioctl_wait = 1;
    d->s_axi_awaddr = 0x028; d->s_axi_awvalid = 1;
    d->s_axi_wdata  = 0xBEEFu; d->s_axi_wstrb = 0xF; d->s_axi_wvalid = 1;
    d->s_axi_bready = 1;
    for (int k = 0; k < 5; k++) {
        tick(d);
        if (d->s_axi_awready) d->s_axi_awvalid = 0;
        if (d->s_axi_wready)  d->s_axi_wvalid = 0;
        assert(d->ioctl_wr == 0 && d->s_axi_bvalid == 0);
    }
    d->ioctl_wait = 0;
    tick(d);
    assert(d->ioctl_wr == 1 && d->ioctl_dout == 0xBEEFu && d->s_axi_bvalid == 1);
    tick(d);
    d->s_axi_bready = 0;
    assert(d->ioctl_addr == 0x102u);
    printf("PASS 12: ioctl_wait backpressure stalls AXI write cleanly (zero dropped ROM words)\n");

    // 13. Simultaneous info_req/bk_dirty core pulse wins over AXI clear of 0x090
    d->info_req = 1; d->info_code = 0x77u; d->bk_dirty = 1;
    tick(d);
    // Now simultaneously clear via AXI while pulsing info_req & bk_dirty again!
    d->s_axi_awaddr = 0x090; d->s_axi_awvalid = 1;
    d->s_axi_wdata = 0x3u; d->s_axi_wstrb = 0xF; d->s_axi_wvalid = 1; d->s_axi_bready = 1;
    for (int k = 0; k < 4; k++) {
        tick(d);
        if (d->s_axi_awready) d->s_axi_awvalid = 0;
        if (d->s_axi_wready)  d->s_axi_wvalid = 0;
        if (d->s_axi_bvalid)  break;
    }
    d->info_req = 0; d->bk_dirty = 0;
    tick(d);
    d->s_axi_bready = 0;
    uint32_t ib2 = axi_rd(d, 0x090);
    assert((ib2 & 1u) == 1u && ((ib2 >> 16) & 1u) == 1u);
    printf("PASS 13: info_req & bk_dirty set-wins-over-AXI-clear verified\n");

    printf("ALL 13/13 tb_hps_io v2 TESTS PASSED!\n");
    delete d;
    return 0;
}

#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cassert>
#include <unordered_map>
#include "Vtb_sys_top.h"
#include "verilated.h"

struct AxiRamSlave {
    std::unordered_map<uint32_t, uint64_t> mem;
    bool     wr_active = false;
    uint32_t wr_addr   = 0;
    uint8_t  wr_id     = 0;
    bool     b_pend    = false;

    bool     rd_active = false;
    uint32_t rd_addr   = 0;
    uint8_t  rd_rem    = 0;
    uint8_t  rd_id     = 0;

    template <typename T>
    void pre_edge(
        uint8_t awid, uint32_t awaddr, uint8_t awvalid, uint8_t &awready,
        uint64_t wdata, uint8_t wstrb, uint8_t wlast, uint8_t wvalid, uint8_t &wready,
        uint8_t &bid, uint8_t &bresp, uint8_t &bvalid, uint8_t bready,
        uint8_t arid, uint32_t araddr, uint8_t arlen, uint8_t arvalid, uint8_t &arready,
        uint8_t &rid, uint8_t &rresp, uint64_t &rdata, uint8_t &rlast, uint8_t &rvalid, uint8_t rready,
        T *) {
        awready = (!wr_active && !b_pend) ? 1 : 0;
        wready  = wr_active ? 1 : 0;
        bvalid  = b_pend ? 1 : 0;
        bid     = wr_id;
        bresp   = 0;

        arready = (!rd_active) ? 1 : 0;
        rvalid  = rd_active ? 1 : 0;
        rid     = rd_id;
        rresp   = 0;
        rdata   = rd_active ? mem[rd_addr & ~7u] : 0ULL;
        rlast   = (rd_active && rd_rem == 0) ? 1 : 0;
        (void)awid; (void)awaddr; (void)awvalid; (void)wdata; (void)wstrb; (void)wlast; (void)wvalid;
        (void)bready; (void)arid; (void)araddr; (void)arlen; (void)arvalid; (void)rready;
    }

    void post_edge(
        uint8_t awid, uint32_t awaddr, uint8_t awvalid, uint8_t awready,
        uint64_t wdata, uint8_t wstrb, uint8_t wlast, uint8_t wvalid, uint8_t wready,
        uint8_t bvalid, uint8_t bready,
        uint8_t arid, uint32_t araddr, uint8_t arlen, uint8_t arvalid, uint8_t arready,
        uint8_t rvalid, uint8_t rready) {
        if (bvalid && bready) b_pend = false;
        if (awvalid && awready) {
            wr_active = true;
            wr_addr   = awaddr & ~7u;
            wr_id     = awid;
        }
        if (wvalid && wready) {
            uint64_t cur = mem[wr_addr];
            for (int b = 0; b < 8; b++) {
                if (wstrb & (1u << b)) {
                    cur &= ~(0xFFULL << (b * 8));
                    cur |= ((wdata >> (b * 8)) & 0xFFULL) << (b * 8);
                }
            }
            mem[wr_addr] = cur;
            wr_addr += 8;
            if (wlast) {
                wr_active = false;
                b_pend    = true;
            }
        }
        if (rvalid && rready) {
            if (rd_rem == 0) {
                rd_active = false;
            } else {
                rd_rem--;
                rd_addr += 8;
            }
        }
        if (arvalid && arready) {
            rd_active = true;
            rd_addr   = araddr & ~7u;
            rd_rem    = arlen;
            rd_id     = arid;
        }
    }
};

static AxiRamSlave g_ddram;
static AxiRamSlave g_sdram;

static void tick_both(Vtb_sys_top *dut) {
    // Update AXI4 slave combinational outputs before rising edge
    g_ddram.pre_edge(
        dut->m_axi_ddram_awid, dut->m_axi_ddram_awaddr, dut->m_axi_ddram_awvalid, dut->m_axi_ddram_awready,
        dut->m_axi_ddram_wdata, dut->m_axi_ddram_wstrb, dut->m_axi_ddram_wlast, dut->m_axi_ddram_wvalid, dut->m_axi_ddram_wready,
        dut->m_axi_ddram_bid, dut->m_axi_ddram_bresp, dut->m_axi_ddram_bvalid, dut->m_axi_ddram_bready,
        dut->m_axi_ddram_arid, dut->m_axi_ddram_araddr, dut->m_axi_ddram_arlen, dut->m_axi_ddram_arvalid, dut->m_axi_ddram_arready,
        dut->m_axi_ddram_rid, dut->m_axi_ddram_rresp, dut->m_axi_ddram_rdata, dut->m_axi_ddram_rlast, dut->m_axi_ddram_rvalid, dut->m_axi_ddram_rready,
        (int*)nullptr);
    g_sdram.pre_edge(
        dut->m_axi_sdram_awid, dut->m_axi_sdram_awaddr, dut->m_axi_sdram_awvalid, dut->m_axi_sdram_awready,
        dut->m_axi_sdram_wdata, dut->m_axi_sdram_wstrb, dut->m_axi_sdram_wlast, dut->m_axi_sdram_wvalid, dut->m_axi_sdram_wready,
        dut->m_axi_sdram_bid, dut->m_axi_sdram_bresp, dut->m_axi_sdram_bvalid, dut->m_axi_sdram_bready,
        dut->m_axi_sdram_arid, dut->m_axi_sdram_araddr, dut->m_axi_sdram_arlen, dut->m_axi_sdram_arvalid, dut->m_axi_sdram_arready,
        dut->m_axi_sdram_rid, dut->m_axi_sdram_rresp, dut->m_axi_sdram_rdata, dut->m_axi_sdram_rlast, dut->m_axi_sdram_rvalid, dut->m_axi_sdram_rready,
        (int*)nullptr);

    dut->clk_sys = 0; dut->clk_dp = 0; dut->eval();
    // Capture handshakes at rising edge
    uint8_t d_awv = dut->m_axi_ddram_awvalid, d_awr = dut->m_axi_ddram_awready, d_awid = dut->m_axi_ddram_awid;
    uint32_t d_awa = dut->m_axi_ddram_awaddr;
    uint8_t d_wv = dut->m_axi_ddram_wvalid, d_wr = dut->m_axi_ddram_wready, d_ws = dut->m_axi_ddram_wstrb, d_wl = dut->m_axi_ddram_wlast;
    uint64_t d_wd = dut->m_axi_ddram_wdata;
    uint8_t d_bv = dut->m_axi_ddram_bvalid, d_br = dut->m_axi_ddram_bready;
    uint8_t d_arv = dut->m_axi_ddram_arvalid, d_arr = dut->m_axi_ddram_arready, d_arid = dut->m_axi_ddram_arid, d_arl = dut->m_axi_ddram_arlen;
    uint32_t d_ara = dut->m_axi_ddram_araddr;
    uint8_t d_rv = dut->m_axi_ddram_rvalid, d_rr = dut->m_axi_ddram_rready;

    uint8_t s_awv = dut->m_axi_sdram_awvalid, s_awr = dut->m_axi_sdram_awready, s_awid = dut->m_axi_sdram_awid;
    uint32_t s_awa = dut->m_axi_sdram_awaddr;
    uint8_t s_wv = dut->m_axi_sdram_wvalid, s_wr = dut->m_axi_sdram_wready, s_ws = dut->m_axi_sdram_wstrb, s_wl = dut->m_axi_sdram_wlast;
    uint64_t s_wd = dut->m_axi_sdram_wdata;
    uint8_t s_bv = dut->m_axi_sdram_bvalid, s_br = dut->m_axi_sdram_bready;
    uint8_t s_arv = dut->m_axi_sdram_arvalid, s_arr = dut->m_axi_sdram_arready, s_arid = dut->m_axi_sdram_arid, s_arl = dut->m_axi_sdram_arlen;
    uint32_t s_ara = dut->m_axi_sdram_araddr;
    uint8_t s_rv = dut->m_axi_sdram_rvalid, s_rr = dut->m_axi_sdram_rready;

    dut->clk_sys = 1; dut->clk_dp = 1; dut->eval();

    g_ddram.post_edge(d_awid, d_awa, d_awv, d_awr, d_wd, d_ws, d_wl, d_wv, d_wr, d_bv, d_br,
                      d_arid, d_ara, d_arl, d_arv, d_arr, d_rv, d_rr);
    g_sdram.post_edge(s_awid, s_awa, s_awv, s_awr, s_wd, s_ws, s_wl, s_wv, s_wr, s_bv, s_br,
                      s_arid, s_ara, s_arl, s_arv, s_arr, s_rv, s_rr);

    dut->clk_sys = 0; dut->clk_dp = 0; dut->eval();
}

static void axi_write(Vtb_sys_top *dut, uint16_t addr, uint32_t val) {
    dut->s_axi_awaddr  = addr;
    dut->s_axi_awvalid = 1;
    dut->s_axi_wdata   = val;
    dut->s_axi_wstrb   = 0xF;
    dut->s_axi_wvalid  = 1;
    dut->s_axi_bready  = 1;
    bool aw_done = false, w_done = false;
    for (int i = 0; i < 20; i++) {
        tick_both(dut);
        if (dut->s_axi_awready) { aw_done = true; dut->s_axi_awvalid = 0; }
        if (dut->s_axi_wready)  { w_done  = true; dut->s_axi_wvalid  = 0; }
        if (aw_done && w_done && dut->s_axi_bvalid) break;
    }
    assert(aw_done && w_done);
    dut->s_axi_awvalid = 0;
    dut->s_axi_wvalid  = 0;
    tick_both(dut);
    dut->s_axi_bready = 0;
}

static uint32_t axi_read(Vtb_sys_top *dut, uint16_t addr) {
    dut->s_axi_araddr  = addr;
    dut->s_axi_arvalid = 1;
    dut->s_axi_rready  = 1;
    uint32_t val = 0;
    bool ok = false;
    for (int i = 0; i < 20; i++) {
        tick_both(dut);
        if (dut->s_axi_arready) dut->s_axi_arvalid = 0;
        if (dut->s_axi_rvalid) { val = dut->s_axi_rdata; ok = true; break; }
    }
    assert(ok);
    dut->s_axi_arvalid = 0;
    tick_both(dut);
    dut->s_axi_rready = 0;
    return val;
}

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    Vtb_sys_top *dut = new Vtb_sys_top;

    dut->rst_sys  = 1;
    dut->rst_dp   = 1;
    dut->dp_out_w = 1920;
    dut->dp_out_h = 1080;
    dut->dp_de    = 0;
    for (int i = 0; i < 8; i++) tick_both(dut);
    dut->rst_sys  = 0;
    dut->rst_dp   = 0;

    // 1. Configure HPS_IO v2 over AXI4-Lite: status[0]=1, joy0=0x5A, RTC BCD
    axi_write(dut, 0x0000, 0x00000001u); // STATUS_LO (bit0=1)
    axi_write(dut, 0x0008, 0x0000005Au); // JOY0
    axi_write(dut, 0x0054, 0x25123045u); // RTC_LO (25th 12:30:45)
    axi_write(dut, 0x0058, 0x00052612u); // RTC_HI (Fri 2026-12)

    // Configure audio LPF (mode 1 = 6 kHz, unity gain)
    axi_write(dut, 0x200C, 0x00808001u);

    // 2. Run enough cycles for:
    //    - emu SDRAM write/readback via kv260_sdram_bridge
    //    - emu DDRAM write/readback via kv260_ddram_axi
    //    - >1 full 256x224 video frame (~127k clk_sys cycles) into kv260_ascal
    int aud_nonzero = 0;
    for (int i = 0; i < 270000; i++) {
        dut->aud_sample_en = ((i & 0x3FF) == 0) ? 1 : 0;
        tick_both(dut);
        if (dut->aud_out_valid && (dut->aud_out_l != 0 || dut->aud_out_r != 0))
            aud_nonzero++;
    }
    dut->aud_sample_en = 0;

    uint32_t diag = axi_read(dut, 0x2018);
    uint32_t meas = axi_read(dut, 0x2014);
    uint16_t mw   = meas & 0xFFFu;
    uint16_t mh   = (meas >> 12) & 0xFFFu;

    printf("diag=0x%08x meas=%ux%u cfg_ready=%u aud_nonzero=%d\n",
           diag, mw, mh, dut->ascal_cfg_ready, aud_nonzero);

    assert((diag & 0x1u) == 1u);               // SDRAM bridge write+readback PASS
    assert(((diag >> 1) & 0x1u) == 1u);        // DDRAM AXI4 write+readback PASS
    assert(((diag >> 2) & 0x1u) == 1u);        // HPS status seen
    assert(((diag >> 3) & 0x1u) == 1u);        // HPS RTC seen
    assert(((diag >> 8) & 0xFFu) == 0x5Au);    // HPS JOY0 seen
    assert(((diag >> 16) & 0xFFFFu) == 0xA55Au);
    assert(mw == 256 && mh == 224);
    assert(dut->ascal_cfg_ready == 1);
    assert(aud_nonzero > 10);
    printf("[PASS] Test 1: Full kv260_sys_top + emu (HPS_IO v2 + SDRAM + DDRAM + Audio LPF + 256x224 capture)\n");

    // 3. Verify live video pipeline readout (ascal -> gamma -> crt -> osd -> dp_r/g/b)
    //    4:3 256x224 in 1920x1080 => pillarbox viewport [240..1679, 0..1079]
    //    Pipeline latency: ascal (1) + gamma (1) = 2 cycles
    auto sample_dp = [&](int x, int y) {
        dut->dp_hcnt = x;
        dut->dp_vcnt = y;
        dut->dp_de   = 1;
        for (int p = 0; p < 10; p++) tick_both(dut);
        return std::tuple<uint8_t, uint8_t, uint8_t>(dut->dp_r, dut->dp_g, dut->dp_b);
    };

    auto [lr, lg, lb] = sample_dp(50, 500); // Left pillarbox bar -> black
    assert(lr == 0 && lg == 0 && lb == 0);
    auto [tlr, tlg, tlb] = sample_dp(240 + 100, 100); // Top-Left quadrant -> Red (0xE0, 0x20, 0x10)
    assert(tlr == 0xE0 && tlg == 0x20);
    auto [trr, trg, trb] = sample_dp(240 + 1300, 100); // Top-Right quadrant -> Green (0x10, 0xE0, 0x10)
    assert(trr == 0x10 && trg == 0xE0);
    auto [brr, brg, brb] = sample_dp(240 + 1300, 900); // Bottom-Right -> Yellow (0xF0, 0xF0, 0x10)
    assert(brr == 0xF0 && brg == 0xF0);
    // Verify ASCAL_CTRL filter_mode[5:4] write/readback & hardware Core-FPS / Frame-Time telemetry
    axi_write(dut, 0x2010, 0x10u); // Sharp-Bilinear
    assert(axi_read(dut, 0x2010) == 0x10u);
    axi_write(dut, 0x2010, 0x00u); // Restore Nearest

    uint32_t ftime  = axi_read(dut, 0x2020);
    uint32_t frames = axi_read(dut, 0x2024);
    printf("SYS_CORE_FTIME=%u cycles, SYS_CORE_FRAMES=%u (%.2f Hz @ 50 MHz)\n",
           ftime, frames, ftime > 0 ? (50000000.0 / (double)ftime) : 0.0);
    assert(frames >= 2);
    assert(ftime > 50000 && ftime < 200000);
    printf("[PASS] Test 2b: Hardware Core-FPS / Frame-Time telemetry (0x2020/0x2024) & filter_mode verified\n");
    printf("[PASS] Test 2: Live video chain (emu -> video_mixer -> ascal -> gamma -> crt -> osd -> DP) verified\n");

    // 4. Verify registered AXI4-Lite router (W-before-AW, AW-before-W, gamma 0x1000, DECERR 0x3000) & sticky flush_done
    auto axi_wr_ordered = [&](uint16_t addr, uint32_t data, bool w_first, uint8_t exp_bresp) {
        dut->s_axi_bready = 1;
        if (w_first) {
            dut->s_axi_wdata = data; dut->s_axi_wstrb = 0xF; dut->s_axi_wvalid = 1; dut->eval();
            while (!dut->s_axi_wready) tick_both(dut);
            tick_both(dut); dut->s_axi_wvalid = 0;
            tick_both(dut); // 1-cycle gap between W and AW
            dut->s_axi_awaddr = addr; dut->s_axi_awvalid = 1; dut->eval();
            while (!dut->s_axi_awready) tick_both(dut);
            tick_both(dut); dut->s_axi_awvalid = 0;
        } else {
            dut->s_axi_awaddr = addr; dut->s_axi_awvalid = 1; dut->eval();
            while (!dut->s_axi_awready) tick_both(dut);
            tick_both(dut); dut->s_axi_awvalid = 0;
            tick_both(dut); // 1-cycle gap between AW and W
            dut->s_axi_wdata = data; dut->s_axi_wstrb = 0xF; dut->s_axi_wvalid = 1; dut->eval();
            while (!dut->s_axi_wready) tick_both(dut);
            tick_both(dut); dut->s_axi_wvalid = 0;
        }
        int guard = 0;
        while (!dut->s_axi_bvalid && guard++ < 50) tick_both(dut);
        assert(dut->s_axi_bvalid && dut->s_axi_bresp == exp_bresp);
        tick_both(dut);
        dut->s_axi_bready = 0;
    };
    auto axi_rd_resp = [&](uint16_t addr, uint8_t &resp) -> uint32_t {
        dut->s_axi_araddr = addr; dut->s_axi_arvalid = 1; dut->s_axi_rready = 1;
        int guard = 0;
        while (!dut->s_axi_arready && guard++ < 50) tick_both(dut);
        tick_both(dut);
        dut->s_axi_arvalid = 0;
        guard = 0;
        while (!dut->s_axi_rvalid && guard++ < 50) tick_both(dut);
        assert(dut->s_axi_rvalid);
        resp = dut->s_axi_rresp;
        uint32_t v = dut->s_axi_rdata;
        tick_both(dut);
        dut->s_axi_rready = 0;
        return v;
    };

    // W-before-AW write to gamma 0x1000 + readback 0x100C ("GAM" + en=1)
    axi_wr_ordered(0x1000, 1u, true, 0);
    uint8_t rresp = 0;
    uint32_t gam_st = axi_rd_resp(0x100C, rresp);
    assert(rresp == 0 && gam_st == 0x47414D01u);
    axi_wr_ordered(0x1000, 0u, false, 0);

    // AW-before-W write to CRT 0x2000 + readback
    axi_wr_ordered(0x2000, 0x02u, false, 0);
    assert(axi_rd_resp(0x2000, rresp) == 0x02u && rresp == 0);

    // Unmapped 0x3000 returns clean DECERR (2'b11) on both write & read
    axi_wr_ordered(0x3000, 0x12345678u, true, 3);
    (void)axi_rd_resp(0x3000, rresp);
    assert(rresp == 3);

    // SDRAM flush via 0x201C sets sticky sdram_flush_done bit 0
    axi_wr_ordered(0x201C, 1u, false, 0);
    uint32_t fl = 0;
    for (int i = 0; i < 4000; i++) {
        tick_both(dut);
        if ((i & 63) == 63) {
            fl = axi_rd_resp(0x201C, rresp);
            if (fl & 1u) break;
        }
    }
    assert((fl & 1u) == 1u);
    printf("[PASS] Test 3: Registered AXI4-Lite router (W-before-AW, AW-before-W, dual-clk gamma, 0x3000 DECERR) + sticky flush_done verified\n");

    // 4. Verify 2048-frame 48 kHz PCM FIFO (0x2028/0x202C), Peak Meter (0x2030), and PL Test Tone (0x200C[4])
    uint32_t fstat0 = axi_read(dut, 0x202C);
    uint32_t fcnt0  = fstat0 & 0xFFFu;
    uint32_t peak0  = axi_read(dut, 0x2030);
    printf("AUD_FIFO_STAT=0x%08x (cnt=%u) AUD_PEAK=0x%08x\n", fstat0, fcnt0, peak0);
    assert(fcnt0 > 10);
    assert(peak0 != 0);

    axi_write(dut, 0x202C, 1u); // clear FIFO
    axi_write(dut, 0x2030, 1u); // clear peak
    assert((axi_read(dut, 0x202C) & 0xFFFu) == 0u);
    assert(axi_read(dut, 0x2030) == 0u);

    axi_write(dut, 0x200C, 0x00808010u); // test_tone=1, LPF bypass, unity L/R
    for (int s = 0; s < 100; s++) {
        dut->aud_sample_en = 1;
        tick_both(dut);
        dut->aud_sample_en = 0;
        for (int k = 0; k < 4; k++) tick_both(dut);
    }
    uint32_t fstat1 = axi_read(dut, 0x202C);
    uint32_t fcnt1  = fstat1 & 0xFFFu;
    assert(fcnt1 == 100u);
    int16_t min_l = 32767, max_l = -32768, min_r = 32767, max_r = -32768;
    for (int s = 0; s < 100; s++) {
        uint32_t w = axi_read(dut, 0x2028);
        int16_t l = (int16_t)(w & 0xFFFFu);
        int16_t r = (int16_t)((w >> 16) & 0xFFFFu);
        if (l < min_l) min_l = l;
        if (l > max_l) max_l = l;
        if (r < min_r) min_r = r;
        if (r > max_r) max_r = r;
    }
    assert((axi_read(dut, 0x202C) & 0xFFFu) == 0u);
    uint32_t peak1 = axi_read(dut, 0x2030);
    printf("Test tone popped 100 frames: L=[%d..%d] R=[%d..%d] peak=0x%08x\n", min_l, max_l, min_r, max_r, peak1);
    assert(max_l >= 8000 && min_l <= -8000);
    assert(max_r >= 8000 && min_r <= -8000);
    axi_write(dut, 0x200C, 0x00808001u); // restore normal audio
    printf("[PASS] Test 4: 2048-frame PCM FIFO (0x2028/0x202C), Peak Meter (0x2030) & PL Test Tone verified\n");

    // 5. Verify Hardware Input HUD (0x2034) & Input-to-Display Latency Meter (0x2038/0x203C/0x2040)
    axi_write(dut, 0x2034, 0x00005903u); // hud_enable=1, lat_clear=1, fps_bcd=0x59
    uint32_t hud_rb = axi_read(dut, 0x2034);
    assert((hud_rb & 0xFFFFu) == 0x5901u);
    assert((axi_read(dut, 0x203C) >> 16) == 0u);

    // Trigger joystick_0 rising edge via hps_io (offset 0x0008 = JOY0) then wait ~100 cycles (2 us @ 50 MHz) & pulse dp_v_last
    axi_write(dut, 0x0008, 0x00000000u);
    for (int i = 0; i < 4; i++) tick_both(dut);
    axi_write(dut, 0x0008, 0x00000010u);
    for (int i = 0; i < 150; i++) tick_both(dut);
    dut->dp_v_last = 1; tick_both(dut);
    dut->dp_v_last = 0;
    for (int i = 0; i < 45; i++) tick_both(dut);
    uint32_t lat38 = axi_read(dut, 0x2038);
    uint32_t lat3c = axi_read(dut, 0x203C);
    uint32_t lat40 = axi_read(dut, 0x2040);
    uint16_t lat_last = (uint16_t)(lat38 & 0xFFFFu);
    uint16_t lat_max  = (uint16_t)(lat38 >> 16);
    uint16_t lat_avg  = (uint16_t)(lat3c & 0xFFFFu);
    uint16_t lat_cnt  = (uint16_t)(lat3c >> 16);
    uint16_t lat_min  = (uint16_t)(lat40 & 0xFFFFu);
    printf("LATENCY_METER: last=%uus min=%uus max=%uus avg=%uus samples=%u\n",
           lat_last, lat_min, lat_max, lat_avg, lat_cnt);
    assert(lat_cnt == 1u && lat_last >= 2u && lat_last <= 6u);
    assert(lat_min == lat_last && lat_max == lat_last && lat_avg == lat_last);
    axi_write(dut, 0x2034, 0x00006002u); // hud_enable=0, clear_stats=1
    assert((axi_read(dut, 0x203C) >> 16) == 0u);
    printf("[PASS] Test 5: Hardware Input HUD (0x2034) & Latency Meter (0x2038/0x203C/0x2040) verified\n");

    printf("ALL tb_sys_top TESTS PASSED (5/5)\n");
    delete dut;
    return 0;
}

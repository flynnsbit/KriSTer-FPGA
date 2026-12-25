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
    for (int i = 0; i < 140000; i++) {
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
        for (int p = 0; p < 7; p++) tick_both(dut);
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
    printf("[PASS] Test 2: Live video chain (emu -> video_mixer -> ascal -> gamma -> crt -> osd -> DP) verified\n");

    printf("ALL tb_sys_top TESTS PASSED (2/2)\n");
    delete dut;
    return 0;
}

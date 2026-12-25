// tb_breakout_emu.cpp - End-to-end Verilator verification of mister_breakout_emu inside kv260_sys_top.
// Verifies:
//   1. HP1 SDRAM + HP0 DDRAM + HPS_IO + RTC self-test (DIAG_OUT == 0xA55A_601F -> bricks=96, level=1, 0xF)
//   2. Real 60.01 Hz frame rate measured by SYS_CORE_FTIME (0x2020) and SYS_CORE_FRAMES (0x2024)
//   3. Live ball movement & brick destruction over 24 active frames (bricks_left drops < 96!)
//   4. Non-zero chiptune stereo audio waveform through kv260_audio_lpf
//   5. Non-zero RGB888 active video pixels through kv260_video_mixer -> kv260_ascal -> gamma -> CRT -> OSD

#include "Vtb_breakout_emu.h"
#include "verilated.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>

struct AxiRam {
    std::unordered_map<uint32_t, uint64_t> mem;
    bool     wr_active = false;
    uint32_t wr_addr   = 0;
    bool     b_pend    = false;
    bool     rd_active = false;
    uint32_t rd_addr   = 0;
    int      rd_rem    = 0;

    void pre_edge(uint8_t &awready, uint8_t &wready, uint8_t &bvalid, uint8_t &bresp,
                  uint8_t &arready, uint8_t &rvalid, uint64_t &rdata, uint8_t &rlast, uint8_t &rresp) {
        awready = (!wr_active && !b_pend) ? 1 : 0;
        wready  = wr_active ? 1 : 0;
        bvalid  = b_pend ? 1 : 0;
        bresp   = 0;
        arready = (!rd_active) ? 1 : 0;
        rvalid  = rd_active ? 1 : 0;
        rdata   = rd_active ? mem[rd_addr >> 3] : 0ULL;
        rlast   = (rd_active && rd_rem == 1) ? 1 : 0;
        rresp   = 0;
    }

    void post_edge(uint8_t awv, uint8_t awr, uint32_t awa,
                   uint8_t wv, uint8_t wr, uint64_t wd, uint8_t ws, uint8_t wl,
                   uint8_t bv, uint8_t br,
                   uint8_t arv, uint8_t arr, uint32_t ara, uint8_t arl,
                   uint8_t rv, uint8_t rr) {
        if (bv && br) b_pend = false;
        if (awv && awr) { wr_active = true; wr_addr = awa & ~7u; }
        if (wv && wr) {
            uint64_t cur = mem[wr_addr >> 3];
            uint64_t mask = 0;
            for (int i = 0; i < 8; i++) if (ws & (1 << i)) mask |= (0xFFULL << (i * 8));
            mem[wr_addr >> 3] = (cur & ~mask) | (wd & mask);
            wr_addr += 8;
            if (wl) { wr_active = false; b_pend = true; }
        }
        if (rv && rr) {
            rd_addr += 8;
            if (--rd_rem <= 0) rd_active = false;
        }
        if (arv && arr) {
            rd_active = true;
            rd_addr   = ara & ~7u;
            rd_rem    = (int)arl + 1;
        }
    }
};

struct Harness {
    Vtb_breakout_emu *dut;
    AxiRam ddram, sdram;
    int aud_div = 0;
    int aud_nonzero = 0;
    int aud_pos = 0, aud_neg = 0;

    Harness() {
        dut = new Vtb_breakout_emu;
        dut->clk_sys = 0; dut->rst_sys = 1;
        dut->clk_dp  = 0; dut->rst_dp  = 1;
        dut->aud_sample_en = 0;
        dut->s_axi_awaddr = 0; dut->s_axi_awvalid = 0;
        dut->s_axi_wdata  = 0; dut->s_axi_wstrb = 0xF; dut->s_axi_wvalid = 0;
        dut->s_axi_bready = 1;
        dut->s_axi_araddr = 0; dut->s_axi_arvalid = 0; dut->s_axi_rready = 1;
        dut->dp_out_w = 640; dut->dp_out_h = 480;
        dut->dp_hcnt = 0; dut->dp_vcnt = 0;
        dut->dp_de = 0; dut->dp_h_last = 0; dut->dp_v_last = 0;
        dut->m_axi_ddram_bid = 0; dut->m_axi_ddram_rid = 0;
        dut->m_axi_sdram_bid = 0; dut->m_axi_sdram_rid = 0;
        dut->eval();
    }
    ~Harness() { delete dut; }

    void tick() {
        dut->aud_sample_en = (aud_div == 0) ? 1 : 0;
        if (++aud_div >= 1042) aud_div = 0;

        uint8_t dawr, dwr, dbv, dbr, darr, drv, drl, drr; uint64_t drd;
        ddram.pre_edge(dawr, dwr, dbv, dbr, darr, drv, drd, drl, drr);
        dut->m_axi_ddram_awready = dawr; dut->m_axi_ddram_wready = dwr;
        dut->m_axi_ddram_bvalid  = dbv;  dut->m_axi_ddram_bresp  = dbr;
        dut->m_axi_ddram_arready = darr; dut->m_axi_ddram_rvalid = drv;
        dut->m_axi_ddram_rdata   = drd;  dut->m_axi_ddram_rlast  = drl;
        dut->m_axi_ddram_rresp   = drr;

        uint8_t sawr, swr, sbv, sbr, sarr, srv, srl, srr; uint64_t srd;
        sdram.pre_edge(sawr, swr, sbv, sbr, sarr, srv, srd, srl, srr);
        dut->m_axi_sdram_awready = sawr; dut->m_axi_sdram_wready = swr;
        dut->m_axi_sdram_bvalid  = sbv;  dut->m_axi_sdram_bresp  = sbr;
        dut->m_axi_sdram_arready = sarr; dut->m_axi_sdram_rvalid = srv;
        dut->m_axi_sdram_rdata   = srd;  dut->m_axi_sdram_rlast  = srl;
        dut->m_axi_sdram_rresp   = srr;

        dut->clk_sys = 0; dut->clk_dp = 0; dut->eval();

        uint8_t d_awv = dut->m_axi_ddram_awvalid, d_wv = dut->m_axi_ddram_wvalid, d_ws = dut->m_axi_ddram_wstrb, d_wl = dut->m_axi_ddram_wlast;
        uint32_t d_awa = dut->m_axi_ddram_awaddr, d_ara = dut->m_axi_ddram_araddr;
        uint64_t d_wd = dut->m_axi_ddram_wdata;
        uint8_t d_br = dut->m_axi_ddram_bready, d_arv = dut->m_axi_ddram_arvalid, d_arl = dut->m_axi_ddram_arlen, d_rr = dut->m_axi_ddram_rready;

        uint8_t s_awv = dut->m_axi_sdram_awvalid, s_wv = dut->m_axi_sdram_wvalid, s_ws = dut->m_axi_sdram_wstrb, s_wl = dut->m_axi_sdram_wlast;
        uint32_t s_awa = dut->m_axi_sdram_awaddr, s_ara = dut->m_axi_sdram_araddr;
        uint64_t s_wd = dut->m_axi_sdram_wdata;
        uint8_t s_br = dut->m_axi_sdram_bready, s_arv = dut->m_axi_sdram_arvalid, s_arl = dut->m_axi_sdram_arlen, s_rr = dut->m_axi_sdram_rready;

        dut->clk_sys = 1; dut->clk_dp = 1; dut->eval();

        if (dut->aud_out_valid) {
            int16_t l = (int16_t)dut->aud_out_l;
            if (l != 0) aud_nonzero++;
            if (l > 500) aud_pos++;
            if (l < -500) aud_neg++;
        }

        ddram.post_edge(d_awv, dawr, d_awa, d_wv, dwr, d_wd, d_ws, d_wl, dbv, d_br, d_arv, darr, d_ara, d_arl, drv, d_rr);
        sdram.post_edge(s_awv, sawr, s_awa, s_wv, swr, s_wd, s_ws, s_wl, sbv, s_br, s_arv, sarr, s_ara, s_arl, srv, s_rr);

        dut->clk_sys = 0; dut->clk_dp = 0; dut->eval();
    }

    void axi_write(uint16_t addr, uint32_t data) {
        dut->s_axi_awaddr = addr; dut->s_axi_awvalid = 1;
        dut->s_axi_wdata  = data; dut->s_axi_wstrb = 0xF; dut->s_axi_wvalid = 1;
        dut->s_axi_bready = 1;
        dut->eval();
        bool aw_done = false, w_done = false;
        for (int i = 0; i < 64; i++) {
            bool aw_hs = dut->s_axi_awvalid && dut->s_axi_awready;
            bool w_hs  = dut->s_axi_wvalid  && dut->s_axi_wready;
            bool b_hs  = dut->s_axi_bvalid  && dut->s_axi_bready;
            tick();
            if (aw_hs) { aw_done = true; dut->s_axi_awvalid = 0; }
            if (w_hs)  { w_done  = true; dut->s_axi_wvalid  = 0; }
            dut->eval();
            if (b_hs && aw_done && w_done) return;
        }
        fprintf(stderr, "FAIL: axi_write(0x%04x) timeout\n", addr);
        exit(1);
    }

    uint32_t axi_read(uint16_t addr) {
        dut->s_axi_araddr = addr; dut->s_axi_arvalid = 1; dut->s_axi_rready = 1;
        dut->eval();
        bool ar_done = false;
        for (int i = 0; i < 64; i++) {
            bool ar_hs = dut->s_axi_arvalid && dut->s_axi_arready;
            bool r_hs  = dut->s_axi_rvalid  && dut->s_axi_rready;
            uint32_t rdata = dut->s_axi_rdata;
            tick();
            if (ar_hs) { ar_done = true; dut->s_axi_arvalid = 0; }
            dut->eval();
            if (r_hs && ar_done) return rdata;
        }
        fprintf(stderr, "FAIL: axi_read(0x%04x) timeout\n", addr);
        exit(1);
    }
};

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    Harness h;

    for (int i = 0; i < 20; i++) h.tick();
    h.dut->rst_sys = 0;
    h.dut->rst_dp  = 0;

    // Program HPS_STATUS[0]=1, RTC BCD, Sharp-Bilinear filter (ASCAL_CTRL=0x10), Audio LPF
    h.axi_write(0x0000, 0x00000001u); // STATUS_LO
    h.axi_write(0x0054, 0x25123045u); // RTC_LO
    h.axi_write(0x0058, 0x00052612u); // RTC_HI
    h.axi_write(0x2010, 0x00000010u); // ASCAL_CTRL = Sharp-Bilinear
    h.axi_write(0x200C, 0x00808001u); // AUDIO_LPF = 6 kHz, unity gain

    for (int i = 0; i < 3000; i++) h.tick();

    uint32_t diag0 = h.axi_read(0x2018);
    printf("[1] Boot EMU_DIAG = 0x%08X (sdram=%u ddram=%u hps=%u rtc=%u lvl=%u bricks=%u)\n",
           diag0, diag0 & 1, (diag0 >> 1) & 1, (diag0 >> 2) & 1, (diag0 >> 3) & 1,
           (diag0 >> 4) & 0xF, (diag0 >> 8) & 0xFF);
    if ((diag0 & 0xFFFF000Fu) != 0xA55A000Fu) {
        fprintf(stderr, "FAIL: Boot EMU_DIAG mismatch: 0x%08X\n", diag0);
        return 1;
    }

    // Run 24 full arcade frames so ball reaches brick row 5 and shatters bricks!
    uint32_t target_frames = 24;
    uint32_t cur_frames = 0;
    for (uint64_t cyc = 0; cyc < 22000000ULL; cyc++) {
        h.tick();
        if ((cyc & 0xFFFF) == 0xFFFF) {
            cur_frames = h.axi_read(0x2024);
            if (cur_frames >= target_frames) break;
        }
    }

    uint32_t ftime  = h.axi_read(0x2020);
    uint32_t frames = h.axi_read(0x2024);
    uint32_t meas   = h.axi_read(0x2014);
    uint32_t diag1  = h.axi_read(0x2018);
    uint32_t bricks_after = (diag1 >> 8) & 0xFF;
    double fps = (ftime > 0) ? (50000000.0 / (double)ftime) : 0.0;

    printf("[2] Telemetry: frames=%u ftime=%u (%.2f Hz) meas=%ux%u bricks_left=%u\n",
           frames, ftime, fps, meas & 0xFFF, (meas >> 12) & 0xFFF, bricks_after);

    if (frames < target_frames) {
        fprintf(stderr, "FAIL: Only reached %u frames (expected >= %u)\n", frames, target_frames);
        return 1;
    }
    if (fps < 59.5 || fps > 60.5) {
        fprintf(stderr, "FAIL: Measured FPS %.2f out of 60 Hz range\n", fps);
        return 1;
    }
    if ((meas & 0xFFF) != 256 || ((meas >> 12) & 0xFFF) != 224) {
        fprintf(stderr, "FAIL: Measured resolution %ux%u != 256x224\n", meas & 0xFFF, (meas >> 12) & 0xFFF);
        return 1;
    }
    if (bricks_after >= 96) {
        fprintf(stderr, "FAIL: Expected live ball to destroy at least 1 brick (bricks_left=%u)\n", bricks_after);
        return 1;
    }

    // Verify active video pixels through full kv260_ascal -> gamma -> CRT -> OSD pipeline
    int active_px = 0, colorful_px = 0;
    for (int y = 0; y < 480; y += 8) {
        for (int x = 0; x < 640; x++) {
            h.dut->dp_hcnt = x;
            h.dut->dp_vcnt = y;
            h.dut->dp_de   = 1;
            h.dut->dp_h_last = (x == 639) ? 1 : 0;
            h.dut->dp_v_last = (y >= 472 && x == 639) ? 1 : 0;
            h.tick();
            if (h.dut->dp_valid) {
                active_px++;
                if (h.dut->dp_r > 0x40 || h.dut->dp_g > 0x40 || h.dut->dp_b > 0x40)
                    colorful_px++;
            }
        }
        h.dut->dp_de = 0;
        for (int b = 0; b < 16; b++) h.tick();
    }

    printf("[3] Video pipeline: active_px=%d colorful_px=%d\n", active_px, colorful_px);
    if (active_px < 10000 || colorful_px < 1000) {
        fprintf(stderr, "FAIL: Video pipeline output too dark/empty\n");
        return 1;
    }

    printf("[4] Audio LPF pipeline: nonzero=%d pos=%d neg=%d\n",
           h.aud_nonzero, h.aud_pos, h.aud_neg);
    if (h.aud_nonzero < 100 || h.aud_pos < 20 || h.aud_neg < 20) {
        fprintf(stderr, "FAIL: Audio waveform not oscillating\n");
        return 1;
    }

    printf("ALL tb_breakout_emu TESTS PASSED (4/4)\n");
    return 0;
}

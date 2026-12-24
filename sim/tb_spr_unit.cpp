#include "Vkv260_dirtfox_top.h"
#include "Vkv260_dirtfox_top___024root.h"
#include "verilated.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static constexpr uint32_t DDR_BASE = 0x40000000u;
static constexpr uint32_t DDR_SIZE = 32u * 1024u * 1024u;
static uint8_t ddr[DDR_SIZE];
static Vkv260_dirtfox_top *dut;

struct PipelinedAxi {
    int rd_lat = 10;
    struct Req { uint32_t addr; int cnt; };
    std::vector<Req> q;
    int rvalid = 0; uint64_t rdata = 0;
    uint64_t rd_cnt = 0;
    void drive(uint8_t &arready, uint8_t &awready, uint8_t &wready,
               uint8_t &rv, uint8_t &bv, uint8_t &rl, uint64_t &rd,
               uint8_t &rr, uint8_t &br, uint8_t &rid, uint8_t &bid) {
        arready = 1; awready = 1; wready = 1;
        rv = rvalid; rl = rvalid; rd = rdata; rr = 0; rid = 0;
        bv = 0; br = 0; bid = 0;
    }
    void step(int arvalid, uint32_t araddr) {
        if (arvalid) {
            q.push_back({araddr, rd_lat});
            rd_cnt++;
        }
        rvalid = 0;
        for (auto &r : q) r.cnt--;
        if (!q.empty() && q.front().cnt <= 0) {
            uint32_t off = (q.front().addr - DDR_BASE) & ~7u;
            uint64_t v = 0;
            if (off + 8 <= DDR_SIZE) std::memcpy(&v, &ddr[off], 8);
            rdata = v;
            rvalid = 1;
            q.erase(q.begin());
        }
    }
};

static PipelinedAxi p[4];

static void tick() {
    dut->pl_clk0 = 0;
    p[0].drive(dut->m0_axi_arready, dut->m0_axi_awready, dut->m0_axi_wready, dut->m0_axi_rvalid, dut->m0_axi_bvalid, dut->m0_axi_rlast, dut->m0_axi_rdata, dut->m0_axi_rresp, dut->m0_axi_bresp, dut->m0_axi_rid, dut->m0_axi_bid);
    p[1].drive(dut->m1_axi_arready, dut->m1_axi_awready, dut->m1_axi_wready, dut->m1_axi_rvalid, dut->m1_axi_bvalid, dut->m1_axi_rlast, dut->m1_axi_rdata, dut->m1_axi_rresp, dut->m1_axi_bresp, dut->m1_axi_rid, dut->m1_axi_bid);
    p[2].drive(dut->m2_axi_arready, dut->m2_axi_awready, dut->m2_axi_wready, dut->m2_axi_rvalid, dut->m2_axi_bvalid, dut->m2_axi_rlast, dut->m2_axi_rdata, dut->m2_axi_rresp, dut->m2_axi_bresp, dut->m2_axi_rid, dut->m2_axi_bid);
    p[3].drive(dut->m3_axi_arready, dut->m3_axi_awready, dut->m3_axi_wready, dut->m3_axi_rvalid, dut->m3_axi_bvalid, dut->m3_axi_rlast, dut->m3_axi_rdata, dut->m3_axi_rresp, dut->m3_axi_bresp, dut->m3_axi_rid, dut->m3_axi_bid);
    dut->eval();
    int av[4] = {dut->m0_axi_arvalid, dut->m1_axi_arvalid, dut->m2_axi_arvalid, dut->m3_axi_arvalid};
    uint32_t aa[4] = {dut->m0_axi_araddr, dut->m1_axi_araddr, dut->m2_axi_araddr, dut->m3_axi_araddr};
    dut->pl_clk0 = 1;
    dut->eval();
    for (int i = 0; i < 4; i++) p[i].step(av[i], aa[i]);
    p[0].drive(dut->m0_axi_arready, dut->m0_axi_awready, dut->m0_axi_wready, dut->m0_axi_rvalid, dut->m0_axi_bvalid, dut->m0_axi_rlast, dut->m0_axi_rdata, dut->m0_axi_rresp, dut->m0_axi_bresp, dut->m0_axi_rid, dut->m0_axi_bid);
    p[1].drive(dut->m1_axi_arready, dut->m1_axi_awready, dut->m1_axi_wready, dut->m1_axi_rvalid, dut->m1_axi_bvalid, dut->m1_axi_rlast, dut->m1_axi_rdata, dut->m1_axi_rresp, dut->m1_axi_bresp, dut->m1_axi_rid, dut->m1_axi_bid);
    p[2].drive(dut->m2_axi_arready, dut->m2_axi_awready, dut->m2_axi_wready, dut->m2_axi_rvalid, dut->m2_axi_bvalid, dut->m2_axi_rlast, dut->m2_axi_rdata, dut->m2_axi_rresp, dut->m2_axi_bresp, dut->m2_axi_rid, dut->m2_axi_bid);
    p[3].drive(dut->m3_axi_arready, dut->m3_axi_awready, dut->m3_axi_wready, dut->m3_axi_rvalid, dut->m3_axi_bvalid, dut->m3_axi_rlast, dut->m3_axi_rdata, dut->m3_axi_rresp, dut->m3_axi_bresp, dut->m3_axi_rid, dut->m3_axi_bid);
    dut->eval();
}

int main() {
    dut = new Vkv260_dirtfox_top;
    // Fill Bank 3 (0x01800000) with 0x55 (non-transparent sprite pixels!)
    std::memset(ddr, 0, sizeof(ddr));
    std::memset(ddr + 0x01800000, 0x55, 0x400000);

    dut->pl_clk0 = 0; dut->pl_clk1 = 0; dut->pl_resetn = 0;
    dut->dl_en = 0; dut->dl_wr = 0;
    for (int i = 0; i < 10; i++) tick();
    dut->pl_resetn = 1;
    for (int i = 0; i < 20; i++) tick();

    // Release board reset & pause CPUs so we test u_video + u_spr + u_b3 + ddr directly
    auto *r = dut->rootp;
    r->kv260_dirtfox_top__DOT__cfg[0] = 'N';
    r->kv260_dirtfox_top__DOT__cfg[1] = '2';
    r->kv260_dirtfox_top__DOT__cfg[2] = 0; // board=0
    r->kv260_dirtfox_top__DOT__cfg_ok_r = 1;
    r->kv260_dirtfox_top__DOT__dl_tail = 0xFFFF;
    r->kv260_dirtfox_top__DOT__u_regs__DOT__pause = 1;

    // Set C116 clip window to full 288x224
    r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_video__DOT__c116[0] = 74;
    r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_video__DOT__c116[1] = 75 + 287;
    r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_video__DOT__c116[2] = 33;
    r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_video__DOT__c116[3] = 34 + 223;
    r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_video__DOT__gfx_ctrl = 0;

    // Palette: bright magenta for all entries
    for (int i = 0; i < 8192; i++) {
        r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_video__DOT__pal_r[i] = 255;
        r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_video__DOT__pal_g[i] = 0;
        r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_video__DOT__pal_b[i] = 255;
    }

    // Write 1 sprite (index 0, bank 0): 32x32 at x=100, y=100, sprn=1, pri=7, col=0
    // w0: sizey-1=31 (bits 15:10 = 31), is32=1 (bit 9), y_raw = 433 - 100 = 333 (0x14d)
    uint16_t w0 = (31u << 10) | (1u << 9) | 333u;
    // w1: sprn=1 (bits 13:2)
    uint16_t w1 = (1u << 2);
    // w2: xpos+73 = 173
    uint16_t w2 = 173u;
    // w3: sx0=32 (bits 15:10), scol=0 (bits 7:4), pri=7 (bits 2:0)
    uint16_t w3 = (32u << 10) | 7u;
    auto set_spr = [&](int idx, uint16_t val) {
        r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_video__DOT__spr_h[idx] = val >> 8;
        r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_video__DOT__spr_l[idx] = val & 0xff;
    };
    set_spr(0, w0); set_spr(1, w1); set_spr(2, w2); set_spr(3, w3);

    uint64_t lb_we = 0, s_req = 0;
    for (uint64_t i = 0; i < 811008ull * 2; i++) {
        tick();
        if (r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_video__DOT__u_spr__DOT__lb_we) lb_we++;
        if (r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_video__DOT__u_spr__DOT__s_req) s_req++;
    }
    std::printf("UNIT TEST: m3_rd=%llu s_req=%llu lb_we=%llu dxs=%u dys=%u (expect dxs=65536 dys=65536)\n", (unsigned long long)p[3].rd_cnt, (unsigned long long)s_req, (unsigned long long)lb_we, (unsigned)r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_video__DOT__u_spr__DOT__dxs, (unsigned)r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_video__DOT__u_spr__DOT__dys);
    return 0;
}

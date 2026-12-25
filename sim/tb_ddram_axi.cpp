#include "Vtb_ddram_axi.h"
#include "verilated.h"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>

static constexpr uint32_t BASE_ADDR = 0x40000000u;
static constexpr size_t   MEM_WORDS = 65536; // 512 KB backing store

struct AxiSlaveModel {
    std::vector<uint64_t> mem;
    uint32_t rng = 0x13579BDFu;

    bool     aw_active = false;
    uint32_t aw_word = 0;
    uint8_t  aw_len = 0;
    bool     w_done = false;
    bool     b_pending = false;

    bool     ar_active = false;
    uint32_t ar_word = 0;
    uint8_t  ar_rem = 0;

    AxiSlaveModel() : mem(MEM_WORDS, 0ULL) {}

    uint32_t next_rng() {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        return rng;
    }

    void pre_edge(Vtb_ddram_axi *d) {
        // Inject pseudo-random ready/valid backpressure
        bool allow_aw = ((next_rng() % 3) != 0);
        bool allow_w  = ((next_rng() % 3) != 0);
        bool allow_ar = ((next_rng() % 3) != 0);
        bool allow_r  = ((next_rng() % 3) != 0);

        d->m_axi_awready = (!aw_active && !b_pending && allow_aw) ? 1 : 0;
        d->m_axi_wready  = (aw_active && !w_done && allow_w) ? 1 : 0;
        d->m_axi_bvalid  = b_pending ? 1 : 0;
        d->m_axi_bid     = 2;
        d->m_axi_bresp   = 0;

        d->m_axi_arready = (!ar_active && allow_ar) ? 1 : 0;
        if (ar_active && allow_r) {
            d->m_axi_rvalid = 1;
            d->m_axi_rdata  = mem[ar_word % MEM_WORDS];
            d->m_axi_rlast  = (ar_rem == 0) ? 1 : 0;
            d->m_axi_rid    = 2;
            d->m_axi_rresp  = 0;
        } else {
            d->m_axi_rvalid = 0;
            d->m_axi_rlast  = 0;
        }
    }

    void post_edge(Vtb_ddram_axi *d) {
        if (d->m_axi_awvalid && d->m_axi_awready) {
            assert(d->m_axi_awaddr >= BASE_ADDR);
            aw_active = true;
            w_done    = false;
            aw_word   = (d->m_axi_awaddr - BASE_ADDR) >> 3;
            aw_len    = d->m_axi_awlen;
        }
        if (d->m_axi_wvalid && d->m_axi_wready) {
            uint64_t &slot = mem[aw_word % MEM_WORDS];
            uint64_t mask = 0;
            for (int b = 0; b < 8; b++) {
                if ((d->m_axi_wstrb >> b) & 1u) mask |= (0xFFULL << (b * 8));
            }
            slot = (slot & ~mask) | (d->m_axi_wdata & mask);
            aw_word++;
            if (d->m_axi_wlast) {
                w_done    = true;
                aw_active = false;
                b_pending = true;
            }
        }
        if (d->m_axi_bvalid && d->m_axi_bready) {
            b_pending = false;
        }

        if (d->m_axi_arvalid && d->m_axi_arready) {
            assert(d->m_axi_araddr >= BASE_ADDR);
            ar_active = true;
            ar_word   = (d->m_axi_araddr - BASE_ADDR) >> 3;
            ar_rem    = d->m_axi_arlen;
        }
        if (d->m_axi_rvalid && d->m_axi_rready) {
            ar_word++;
            if (ar_rem == 0) {
                ar_active = false;
            } else {
                ar_rem--;
            }
        }
    }
};

static void step(Vtb_ddram_axi *d, AxiSlaveModel &s) {
    d->DDRAM_CLK = 0;
    s.pre_edge(d);
    d->eval();
    // Sample handshakes just before posedge
    bool aw_hs = d->m_axi_awvalid && d->m_axi_awready;
    bool w_hs  = d->m_axi_wvalid  && d->m_axi_wready;
    bool b_hs  = d->m_axi_bvalid  && d->m_axi_bready;
    bool ar_hs = d->m_axi_arvalid && d->m_axi_arready;
    bool r_hs  = d->m_axi_rvalid  && d->m_axi_rready;
    uint32_t awaddr = d->m_axi_awaddr, araddr = d->m_axi_araddr;
    uint8_t  awlen = d->m_axi_awlen, arlen = d->m_axi_arlen, wstrb = d->m_axi_wstrb;
    uint64_t wdata = d->m_axi_wdata;
    bool     wlast = d->m_axi_wlast;

    d->DDRAM_CLK = 1;
    d->eval();

    // Update slave state using pre-edge sampled handshakes
    if (aw_hs) {
        assert(awaddr >= BASE_ADDR && awaddr < BASE_ADDR + 0x01000000u);
        assert(((awaddr & 0xFFFu) + ((uint32_t)(d->m_axi_awlen + 1u) * 8u)) <= 4096u);
        assert(d->m_axi_awcache == 0x3 && d->m_axi_awprot == 0);
        s.aw_active = true; s.w_done = false;
        s.aw_word = (awaddr - BASE_ADDR) >> 3; s.aw_len = awlen;
    }
    if (w_hs) {
        uint64_t &slot = s.mem[s.aw_word % MEM_WORDS];
        uint64_t mask = 0;
        for (int b = 0; b < 8; b++) if ((wstrb >> b) & 1u) mask |= (0xFFULL << (b * 8));
        slot = (slot & ~mask) | (wdata & mask);
        s.aw_word++;
        if (wlast) { s.w_done = true; s.aw_active = false; s.b_pending = true; }
    }
    if (b_hs) s.b_pending = false;
    if (ar_hs) {
        assert(araddr >= BASE_ADDR && araddr < BASE_ADDR + 0x01000000u);
        assert(((araddr & 0xFFFu) + ((uint32_t)(d->m_axi_arlen + 1u) * 8u)) <= 4096u);
        assert(d->m_axi_arcache == 0x3 && d->m_axi_arprot == 0);
        s.ar_active = true; s.ar_word = (araddr - BASE_ADDR) >> 3; s.ar_rem = arlen;
    }
    if (r_hs) {
        s.ar_word++;
        if (s.ar_rem == 0) s.ar_active = false; else s.ar_rem--;
    }
}

static void ddram_write_burst(Vtb_ddram_axi *d, AxiSlaveModel &s,
                              uint32_t word_addr, const std::vector<uint64_t> &vals,
                              const std::vector<uint8_t> &bes) {
    assert(vals.size() == bes.size() && !vals.empty() && vals.size() <= 255);
    while (d->DDRAM_BUSY) step(d, s);
    for (size_t i = 0; i < vals.size(); i++) {
        while (d->DDRAM_BUSY) { d->DDRAM_WE = 0; step(d, s); }
        d->DDRAM_ADDR     = word_addr;
        d->DDRAM_BURSTCNT = (uint8_t)vals.size();
        d->DDRAM_DIN      = vals[i];
        d->DDRAM_BE       = bes[i];
        d->DDRAM_WE       = 1;
        d->DDRAM_RD       = 0;
        step(d, s);
    }
    d->DDRAM_WE = 0;
    while (d->DDRAM_BUSY) step(d, s);
}

static std::vector<uint64_t> ddram_read_burst(Vtb_ddram_axi *d, AxiSlaveModel &s,
                                              uint32_t word_addr, uint8_t count) {
    while (d->DDRAM_BUSY) step(d, s);
    d->DDRAM_ADDR     = word_addr;
    d->DDRAM_BURSTCNT = count;
    d->DDRAM_RD       = 1;
    d->DDRAM_WE       = 0;
    step(d, s);
    d->DDRAM_RD       = 0;

    std::vector<uint64_t> out;
    int guard = 0;
    while (out.size() < count) {
        if (d->DDRAM_DOUT_READY) out.push_back(d->DDRAM_DOUT);
        if (out.size() == count) break;
        step(d, s);
        assert(++guard < 10000);
    }
    while (d->DDRAM_BUSY) step(d, s);
    return out;
}

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    auto *d = new Vtb_ddram_axi();
    AxiSlaveModel slave;

    d->rst = 1; d->DDRAM_RD = 0; d->DDRAM_WE = 0;
    step(d, slave); step(d, slave);
    d->rst = 0; step(d, slave);

    // 1. Single-beat write & read
    ddram_write_burst(d, slave, 0x10u, {0x0123456789ABCDEFULL}, {0xFFu});
    auto r1 = ddram_read_burst(d, slave, 0x10u, 1);
    assert(r1.size() == 1 && r1[0] == 0x0123456789ABCDEFULL);
    printf("PASS 1: Single-beat 64-bit R/W exact\n");

    // 2. Partial byte-enables (BE)
    ddram_write_burst(d, slave, 0x10u, {0xAA00BB00CC00DD00ULL}, {0xA5u});
    auto r2 = ddram_read_burst(d, slave, 0x10u, 1);
    // BE = 1010_0101 -> bytes 7,5,2,0 updated
    assert(r2[0] == 0xAA23BB678900CD00ULL);
    printf("PASS 2: Partial byte-enable (DDRAM_BE -> WSTRB) exact\n");

    // 3. Multi-beat bursts (4, 16, 64 beats) under random AXI backpressure
    const uint8_t lens[3] = {4, 16, 64};
    for (int t = 0; t < 3; t++) {
        uint8_t n = lens[t];
        uint32_t base = 0x100u + (uint32_t)t * 0x100u;
        std::vector<uint64_t> wr(n);
        std::vector<uint8_t>  be(n, 0xFFu);
        for (int i = 0; i < n; i++) wr[i] = (0xF000000000000000ULL | ((uint64_t)t << 32) | (uint64_t)(i * 0x1111 + 7));
        ddram_write_burst(d, slave, base, wr, be);
        auto rd = ddram_read_burst(d, slave, base, n);
        assert(rd.size() == n);
        for (int i = 0; i < n; i++) assert(rd[i] == wr[i]);
    }
    printf("PASS 3: Multi-beat bursts (4, 16, 64 beats) under random AXI stalls exact\n");

    // 4. Back-to-back write/read turnaround stress (32 iterations)
    for (uint32_t k = 0; k < 32; k++) {
        uint64_t pat = 0xCAFE000000000000ULL ^ (k * 0x0101010101010101ULL);
        ddram_write_burst(d, slave, 0x800u + k, {pat}, {0xFFu});
        auto rb = ddram_read_burst(d, slave, 0x800u + k, 1);
        assert(rb[0] == pat);
    }
    printf("PASS 4: Back-to-back R/W turnaround (32x) exact\n");

    // 5. AXI4 4 KB boundary-crossing write & read bursts (start at byte 0xFF0 = word 0x1FE, 8 beats)
    {
        std::vector<uint64_t> wr8(8);
        std::vector<uint8_t>  be8(8, 0xFFu);
        for (int i = 0; i < 8; i++) wr8[i] = 0x4B00000000000000ULL | (uint64_t)(0x100 + i);
        ddram_write_burst(d, slave, 0x1FEu, wr8, be8); // crosses 0x1000 after 2 beats!
        auto rd8 = ddram_read_burst(d, slave, 0x1FEu, 8);
        assert(rd8.size() == 8);
        for (int i = 0; i < 8; i++) assert(rd8[i] == wr8[i]);
        // Also test 16-beat crossing at 0xFF8 (1 beat + 15 beats)
        std::vector<uint64_t> wr16(16);
        std::vector<uint8_t>  be16(16, 0xFFu);
        for (int i = 0; i < 16; i++) wr16[i] = 0xA341000000000000ULL | (uint64_t)(0x200 + i);
        ddram_write_burst(d, slave, 0x1FFu, wr16, be16);
        auto rd16 = ddram_read_burst(d, slave, 0x1FFu, 16);
        assert(rd16.size() == 16);
        for (int i = 0; i < 16; i++) assert(rd16[i] == wr16[i]);
        printf("PASS 5: AXI4 4 KB boundary-crossing R/W bursts split cleanly (A3.4.1 verified)\n");
    }

    // 6. APERTURE_MASK wrap protection (word_addr >= 16MB/8 wraps inside aperture)
    {
        uint32_t hi_word = (1u << 21) + 0x42u; // 16 MB + 0x210 bytes -> wraps to word 0x42
        ddram_write_burst(d, slave, hi_word, {0x5AFEC0DE12345678ULL}, {0xFFu});
        auto rb = ddram_read_burst(d, slave, 0x42u, 1);
        assert(rb[0] == 0x5AFEC0DE12345678ULL);
        assert(d->axi_err == 0);
        printf("PASS 6: APERTURE_MASK protects Linux DDR4 & prevents 32-bit wrap\n");
    }

    printf("ALL 6/6 tb_ddram_axi TESTS PASSED!\n");
    delete d;
    return 0;
}

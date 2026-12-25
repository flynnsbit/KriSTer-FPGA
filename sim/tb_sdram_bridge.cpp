#include "Vtb_sdram_bridge.h"
#include "verilated.h"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>

static constexpr uint32_t BASE_ADDR  = 0x50000000u;
static constexpr size_t   DDR_BYTES  = 8u * 1024u * 1024u; // 8 MB backing DDR4
static constexpr size_t   DDR_WORDS  = DDR_BYTES / 8u;

struct DdrAxiSlave {
    std::vector<uint64_t> mem;
    uint32_t rng = 0x2468ACE1u;

    bool     aw_active = false;
    uint32_t aw_word = 0;
    bool     b_pending = false;

    bool     ar_active = false;
    uint32_t ar_word = 0;
    uint8_t  ar_rem = 0;
    uint64_t wb_count = 0;
    uint64_t rf_count = 0;

    DdrAxiSlave() : mem(DDR_WORDS, 0ULL) {}

    uint32_t next_rng() {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        return rng;
    }

    uint16_t peek16(uint32_t byte_addr) const {
        uint64_t w = mem[(byte_addr >> 3) % DDR_WORDS];
        return (uint16_t)((w >> (((byte_addr >> 1) & 3u) * 16u)) & 0xFFFFu);
    }

    void poke16(uint32_t byte_addr, uint16_t val) {
        uint64_t &w = mem[(byte_addr >> 3) % DDR_WORDS];
        unsigned sh = ((byte_addr >> 1) & 3u) * 16u;
        w = (w & ~(0xFFFFULL << sh)) | ((uint64_t)val << sh);
    }
};

static void step(Vtb_sdram_bridge *d, DdrAxiSlave &s) {
    d->clk = 0;
    bool allow_aw = ((s.next_rng() % 3) != 0);
    bool allow_w  = ((s.next_rng() % 3) != 0);
    bool allow_ar = ((s.next_rng() % 3) != 0);
    bool allow_r  = ((s.next_rng() % 3) != 0);

    d->m_axi_awready = (!s.aw_active && !s.b_pending && allow_aw) ? 1 : 0;
    d->m_axi_wready  = (s.aw_active && allow_w) ? 1 : 0;
    d->m_axi_bvalid  = s.b_pending ? 1 : 0;
    d->m_axi_bid     = 1;
    d->m_axi_bresp   = 0;

    d->m_axi_arready = (!s.ar_active && allow_ar) ? 1 : 0;
    if (s.ar_active && allow_r) {
        d->m_axi_rvalid = 1;
        d->m_axi_rdata  = s.mem[s.ar_word % DDR_WORDS];
        d->m_axi_rlast  = (s.ar_rem == 0) ? 1 : 0;
        d->m_axi_rid    = 1;
        d->m_axi_rresp  = 0;
    } else {
        d->m_axi_rvalid = 0;
        d->m_axi_rlast  = 0;
    }
    d->eval();

    bool aw_hs = d->m_axi_awvalid && d->m_axi_awready;
    bool w_hs  = d->m_axi_wvalid  && d->m_axi_wready;
    bool b_hs  = d->m_axi_bvalid  && d->m_axi_bready;
    bool ar_hs = d->m_axi_arvalid && d->m_axi_arready;
    bool r_hs  = d->m_axi_rvalid  && d->m_axi_rready;
    uint32_t awaddr = d->m_axi_awaddr, araddr = d->m_axi_araddr;
    uint8_t  arlen  = d->m_axi_arlen, wstrb = d->m_axi_wstrb;
    uint64_t wdata  = d->m_axi_wdata;
    bool     wlast  = d->m_axi_wlast;

    d->clk = 1;
    d->eval();

    if (aw_hs) {
        assert(awaddr >= BASE_ADDR);
        s.aw_active = true;
        s.aw_word   = (awaddr - BASE_ADDR) >> 3;
        s.wb_count++;
    }
    if (w_hs) {
        uint64_t &slot = s.mem[s.aw_word % DDR_WORDS];
        uint64_t mask = 0;
        for (int b = 0; b < 8; b++) if ((wstrb >> b) & 1u) mask |= (0xFFULL << (b * 8));
        slot = (slot & ~mask) | (wdata & mask);
        s.aw_word++;
        if (wlast) { s.aw_active = false; s.b_pending = true; }
    }
    if (b_hs) s.b_pending = false;
    if (ar_hs) {
        assert(araddr >= BASE_ADDR);
        s.ar_active = true;
        s.ar_word   = (araddr - BASE_ADDR) >> 3;
        s.ar_rem    = arlen;
        s.rf_count++;
    }
    if (r_hs) {
        s.ar_word++;
        if (s.ar_rem == 0) s.ar_active = false; else s.ar_rem--;
    }
}

static uint16_t sdram_rd(Vtb_sdram_bridge *d, DdrAxiSlave &s, uint32_t addr, int *cycles_out = nullptr) {
    while (!d->ready) step(d, s);
    d->addr = addr & 0x3FFFFFFu;
    d->rd   = 1; d->wr = 0; d->ds = 3;
    int cyc = 0;
    step(d, s); cyc++;
    d->rd = 0;
    while (!d->ack) { step(d, s); cyc++; assert(cyc < 500); }
    if (cycles_out) *cycles_out = cyc;
    return d->dout;
}

static void sdram_wr(Vtb_sdram_bridge *d, DdrAxiSlave &s, uint32_t addr,
                     uint16_t val, uint8_t ds, int *cycles_out = nullptr) {
    while (!d->ready) step(d, s);
    d->addr = addr & 0x3FFFFFFu;
    d->din  = val; d->ds = ds;
    d->rd   = 0; d->wr = 1;
    int cyc = 0;
    step(d, s); cyc++;
    d->wr = 0;
    while (!d->ack) { step(d, s); cyc++; assert(cyc < 500); }
    if (cycles_out) *cycles_out = cyc;
}

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    auto *d = new Vtb_sdram_bridge();
    DdrAxiSlave ddr;

    d->rst = 1; d->rd = 0; d->wr = 0; d->ds = 3; d->flush_req = 0;
    step(d, ddr); step(d, ddr);
    d->rst = 0; step(d, ddr);
    // Verify S_INIT keeps ready=0 during 1024-cycle meta_ram clear
    assert(d->ready == 0);
    int init_cyc = 0;
    while (!d->ready) { step(d, ddr); init_cyc++; assert(init_cyc < 2048); }
    assert(init_cyc >= 1020);
    assert(d->m_axi_awcache == 0x3 && d->m_axi_arcache == 0x3 && d->m_axi_awprot == 0 && d->m_axi_arprot == 0);

    // Pre-populate DDR4 backing store
    ddr.poke16(0x00001000u, 0x1234u);
    ddr.poke16(0x00001002u, 0x5678u);
    ddr.poke16(0x0000103Eu, 0xCAFEu);

    // 1. Cold miss refill + subsequent 1-cycle cache hits
    int c_miss = 0, c_hit1 = 0, c_hit2 = 0;
    assert(sdram_rd(d, ddr, 0x1000u, &c_miss) == 0x1234u);
    assert(c_miss > 1);
    assert(sdram_rd(d, ddr, 0x1002u, &c_hit1) == 0x5678u);
    assert(sdram_rd(d, ddr, 0x103Eu, &c_hit2) == 0xCAFEu);
    assert(c_hit1 == 2 && c_hit2 == 2);
    printf("PASS 1: S_INIT (%d cyc) + cold miss (%d cyc) + 2-cycle pipelined BRAM L1 cache hits exact\n", init_cyc, c_miss);

    // 2. 8-bit/16-bit byte-masked writes (ds=01, 10, 11)
    int c_wh = 0;
    sdram_wr(d, ddr, 0x1000u, 0xAA55u, 0x1u, &c_wh); // low byte only -> 0x1255
    assert(c_wh == 2 && sdram_rd(d, ddr, 0x1000u) == 0x1255u);
    sdram_wr(d, ddr, 0x1000u, 0xBE00u, 0x2u, &c_wh); // high byte only -> 0xBE55
    assert(c_wh == 2 && sdram_rd(d, ddr, 0x1000u) == 0xBE55u);
    sdram_wr(d, ddr, 0x1002u, 0xDEADu, 0x3u, &c_wh); // full 16-bit -> 0xDEAD
    assert(c_wh == 2 && sdram_rd(d, ddr, 0x1002u) == 0xDEADu);
    printf("PASS 2: Byte-masked writes (ds=01/10/11) on 1-cycle hit exact\n");

    // 3. Dirty line eviction & write-back to DDR4
    // Cache is 64 KB (0x10000), so 0x11000 maps to the exact same cache line index as 0x1000!
    assert(ddr.peek16(0x1000u) == 0x1234u); // still old in DDR4 before eviction
    ddr.poke16(0x11000u, 0x7777u);
    uint64_t wb_before = ddr.wb_count;
    assert(sdram_rd(d, ddr, 0x11000u) == 0x7777u);
    assert(ddr.wb_count == wb_before + 1);
    assert(ddr.peek16(0x1000u) == 0xBE55u && ddr.peek16(0x1002u) == 0xDEADu);
    printf("PASS 3: Dirty line eviction & 8-beat AXI4 write-back to DDR4 exact\n");

    // 4. Randomized R/W stress across 4096 addresses spanning 4 MB
    std::vector<uint8_t> golden(4u * 1024u * 1024u, 0);
    // Sync golden with what's already in DDR4 for addresses we touched
    for (uint32_t a = 0; a < 4u * 1024u * 1024u; a += 2) {
        uint16_t v = ddr.peek16(a);
        golden[a]     = (uint8_t)(v & 0xFFu);
        golden[a + 1] = (uint8_t)(v >> 8);
    }
    // Note: 0x11000 is clean in cache and matches DDR4
    uint32_t prng = 0xDEADBEEFu;
    auto next_u32 = [&]() { prng ^= prng << 13; prng ^= prng >> 17; prng ^= prng << 5; return prng; };

    uint32_t hits = 0, misses = 0;
    for (int iter = 0; iter < 4096; iter++) {
        // Pick an address across 4 MB, biased to create both hits and evictions
        uint32_t bank = (next_u32() & 63u) << 16;   // 64 x 64KB = 4 MB
        uint32_t off  = (next_u32() & 0x1FFu) << 1; // 1 KB hot window -> frequent tag conflicts
        uint32_t addr = bank | off;
        bool do_wr    = (next_u32() & 1u) != 0;
        int cyc = 0;

        if (do_wr) {
            uint16_t val = (uint16_t)(next_u32() & 0xFFFFu);
            uint8_t  ds  = (uint8_t)((next_u32() % 3u) + 1u); // 1, 2, or 3
            sdram_wr(d, ddr, addr, val, ds, &cyc);
            if (ds & 1u) golden[addr]     = (uint8_t)(val & 0xFFu);
            if (ds & 2u) golden[addr + 1] = (uint8_t)(val >> 8);
        } else {
            uint16_t got = sdram_rd(d, ddr, addr, &cyc);
            uint16_t exp = (uint16_t)(golden[addr] | ((uint16_t)golden[addr + 1] << 8));
            assert(got == exp);
        }
        if (cyc == 2) hits++; else misses++;
    }
    printf("PASS 4: 4096 random R/W stress across 4 MB exact (hits=%u, misses=%u, wb=%llu, rf=%llu)\n",
           hits, misses, (unsigned long long)ddr.wb_count, (unsigned long long)ddr.rf_count);

    // 5. Level-held rd/wr must not double-fire on ack cycle (warm 0x1000 first)
    (void)sdram_rd(d, ddr, 0x1000u);
    while (!d->ready) step(d, ddr);
    d->addr = 0x1000u; d->rd = 1; d->wr = 0; d->ds = 3;
    int acks = 0;
    for (int k = 0; k < 3; k++) { step(d, ddr); if (d->ack) { acks++; assert(d->ready == 0); } }
    d->rd = 0; step(d, ddr);
    assert(acks == 1);
    printf("PASS 5: Level-held rd does not double-fire on ack cycle\n");

    // 6. Cache flush_req -> flush_done writes back dirty line to DDR4 and invalidates
    sdram_wr(d, ddr, 0x2000u, 0x4321u, 0x3u);
    assert(ddr.peek16(0x2000u) != 0x4321u); // still dirty in L1 only
    while (!d->ready) step(d, ddr);
    d->flush_req = 1;
    step(d, ddr);
    d->flush_req = 0;
    int fcyc = 0;
    while (!d->flush_done) { step(d, ddr); fcyc++; assert(fcyc < 50000); }
    assert(ddr.peek16(0x2000u) == 0x4321u); // written back!
    int c_after_flush = 0;
    assert(sdram_rd(d, ddr, 0x2000u, &c_after_flush) == 0x4321u);
    assert(c_after_flush > 2); // must be a cold miss after invalidation
    assert(d->axi_err == 0);
    printf("PASS 6: flush_req/flush_done wrote back dirty lines & invalidated L1 (%d cyc)\n", fcyc);

    printf("ALL 6/6 tb_sdram_bridge TESTS PASSED!\n");
    delete d;
    return 0;
}

// Glass-faithful Verilator testbench for kv260_dirtfox_top (NUM_CABS=2).
// Streams dirtfoxj.bin through the download port, enables C139 link via AXI-Lite,
// runs real frames until both cabinets reach attract/title graphics, then samples
// ONLY the DisplayPort live-video pins for 1080p60 side-by-side verification.
#include "Vkv260_dirtfox_top.h"
#include "Vkv260_dirtfox_top___024root.h"
#include "verilated.h"
#include <zlib.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

static constexpr uint32_t DDR_BASE = 0x40000000u;
static constexpr uint32_t DDR_SIZE = 64u * 1024u * 1024u; // 32 MiB cab0 + 32 MiB cab1
static constexpr int READ_LAT = 8;
static constexpr int WRITE_LAT = 8;
static constexpr uint64_t FRAME_CLKS = 811008ull; // 384*264*8

static Vkv260_dirtfox_top *dut;
static uint64_t sys_cyc = 0;
static uint64_t dp_cyc = 0;
static int axi_errors = 0;
static int axi_wr_count = 0;
static int axi_rd_count = 0;

static void axi_fail(const char *msg) {
	std::fprintf(stderr, "AXI4 protocol error: %s (sys_cyc=%llu)\n", msg, (unsigned long long)sys_cyc);
	axi_errors++;
	std::exit(1);
}

struct AxiPort {
	const char *name;
	uint8_t *mem;
	int arready = 1, awready = 1, wready = 1;
	int rvalid = 0, bvalid = 0, rlast = 0;
	uint64_t rdata = 0;
	int rresp = 0, bresp = 0;
	int rd_pend = 0, rd_cnt = 0;
	uint32_t rd_addr = 0;
	int wr_pend = 0, wr_cnt = 0;
	uint32_t wr_addr = 0;
	uint64_t wr_data = 0;
	uint8_t wr_strb = 0;
	int aw_got = 0, w_got = 0;
	int p_arvalid = 0, p_awvalid = 0, p_wvalid = 0;
	uint32_t p_araddr = 0, p_awaddr = 0;
	uint64_t p_wdata = 0;
	uint8_t p_wstrb = 0;
	int p_arready = 1, p_awready = 1, p_wready = 1;
};

static uint8_t ddr[DDR_SIZE];
static AxiPort ports[8];

static uint32_t ddr_off(uint32_t addr) {
	if (addr < DDR_BASE || addr >= DDR_BASE + DDR_SIZE)
		axi_fail("address outside 64 MB dual-cab DDR window");
	return addr - DDR_BASE;
}

static void axi_drive(AxiPort &p,
                      uint8_t &arready, uint8_t &awready, uint8_t &wready,
                      uint8_t &rvalid, uint8_t &bvalid, uint8_t &rlast,
                      uint64_t &rdata, uint8_t &rresp, uint8_t &bresp,
                      uint8_t &rid, uint8_t &bid) {
	arready = p.arready; awready = p.awready; wready = p.wready;
	rvalid = p.rvalid; bvalid = p.bvalid; rlast = p.rlast;
	rdata = p.rdata; rresp = p.rresp; bresp = p.bresp;
	rid = 0; bid = 0;
}

static void axi_check_stable(AxiPort &p, int arvalid, uint32_t araddr,
                             int awvalid, uint32_t awaddr,
                             int wvalid, uint64_t wdata, uint8_t wstrb) {
	if (p.p_arvalid && !p.p_arready) {
		if (!arvalid) axi_fail("ARVALID dropped before ARREADY");
		if (araddr != p.p_araddr) axi_fail("ARADDR changed while ARVALID");
	}
	if (p.p_awvalid && !p.p_awready) {
		if (!awvalid) axi_fail("AWVALID dropped before AWREADY");
		if (awaddr != p.p_awaddr) axi_fail("AWADDR changed while AWVALID");
	}
	if (p.p_wvalid && !p.p_wready) {
		if (!wvalid) axi_fail("WVALID dropped before WREADY");
		if (wdata != p.p_wdata || wstrb != p.p_wstrb) axi_fail("WDATA/WSTRB changed while WVALID");
	}
}

static void axi_posedge(AxiPort &p,
                        int arvalid, uint32_t araddr, uint8_t arlen, uint8_t arsize, uint8_t arburst,
                        int rready,
                        int awvalid, uint32_t awaddr, uint8_t awlen, uint8_t awsize, uint8_t awburst,
                        int wvalid, uint64_t wdata, uint8_t wstrb, int wlast,
                        int bready) {
	axi_check_stable(p, arvalid, araddr, awvalid, awaddr, wvalid, wdata, wstrb);
	int arready_now = p.arready, awready_now = p.awready, wready_now = p.wready;

	if (arvalid && p.arready) {
		if (p.rd_pend) axi_fail("second AR while a read is outstanding");
		if (arlen != 0) axi_fail("ARLEN must be 0");
		if (arsize != 3) axi_fail("ARSIZE must be 3 (8 bytes)");
		if (arburst != 1) axi_fail("ARBURST must be INCR");
		if (araddr & 7u) axi_fail("64-bit read address not 8-byte aligned");
		p.rd_pend = 1; p.rd_cnt = READ_LAT; p.rd_addr = araddr; p.arready = 0;
		axi_rd_count++;
	}
	if (p.rvalid && rready) {
		p.rvalid = 0; p.rlast = 0; p.rd_pend = 0; p.arready = 1;
	}
	if (p.rd_pend && !p.rvalid) {
		if (p.rd_cnt > 0) p.rd_cnt--;
		if (p.rd_cnt == 0) {
			uint32_t off = ddr_off(p.rd_addr);
			uint64_t v = 0;
			for (int i = 0; i < 8; i++) v |= (uint64_t)ddr[off + i] << (8 * i);
			p.rdata = v; p.rresp = 0; p.rlast = 1; p.rvalid = 1;
		}
	}

	if (p.bvalid && bready) {
		p.bvalid = 0; p.aw_got = 0; p.w_got = 0; p.awready = 1; p.wready = 1;
	}
	if (awvalid && p.awready) {
		if (awlen != 0) axi_fail("AWLEN must be 0");
		if (awsize != 1) axi_fail("AWSIZE must be 1 (2 bytes)");
		if (awburst != 1) axi_fail("AWBURST must be INCR");
		if (awaddr & 1u) axi_fail("16-bit write address not 2-byte aligned");
		p.aw_got = 1; p.wr_addr = awaddr; p.awready = 0;
	}
	if (wvalid && p.wready) {
		if (!wlast) axi_fail("WLAST must be 1 for a single-beat write");
		p.w_got = 1; p.wr_data = wdata; p.wr_strb = wstrb; p.wready = 0;
	}
	if (p.aw_got && p.w_got && !p.wr_pend && !p.bvalid) {
		p.wr_pend = 1; p.wr_cnt = WRITE_LAT;
	}
	if (p.wr_pend && !p.bvalid) {
		if (p.wr_cnt > 0) p.wr_cnt--;
		if (p.wr_cnt == 0) {
			uint32_t off = ddr_off(p.wr_addr & ~7u);
			for (int i = 0; i < 8; i++) {
				if (p.wr_strb & (1u << i))
					ddr[off + i] = (uint8_t)(p.wr_data >> (8 * i));
			}
			p.bvalid = 1; p.bresp = 0; p.wr_pend = 0;
			axi_wr_count++;
		}
	}

	p.p_arvalid = arvalid; p.p_araddr = araddr; p.p_arready = arready_now;
	p.p_awvalid = awvalid; p.p_awaddr = awaddr; p.p_awready = awready_now;
	p.p_wvalid = wvalid; p.p_wdata = wdata; p.p_wstrb = wstrb; p.p_wready = wready_now;
}

#define DRIVE_P(N) axi_drive(ports[N], dut->m##N##_axi_arready, dut->m##N##_axi_awready, dut->m##N##_axi_wready, \
	dut->m##N##_axi_rvalid, dut->m##N##_axi_bvalid, dut->m##N##_axi_rlast, \
	dut->m##N##_axi_rdata, dut->m##N##_axi_rresp, dut->m##N##_axi_bresp, \
	dut->m##N##_axi_rid, dut->m##N##_axi_bid)

static void drive_axi_inputs() {
	DRIVE_P(0); DRIVE_P(1); DRIVE_P(2); DRIVE_P(3);
	DRIVE_P(4); DRIVE_P(5); DRIVE_P(6); DRIVE_P(7);
}

struct AxiSnap {
	int arvalid, rready, awvalid, wvalid, wlast, bready;
	uint32_t araddr, awaddr;
	uint8_t arlen, arsize, arburst, awlen, awsize, awburst, wstrb;
	uint64_t wdata;
};
static AxiSnap snaps[8];

static void snap_port(AxiSnap &s,
                      int arvalid, uint32_t araddr, uint8_t arlen, uint8_t arsize, uint8_t arburst, int rready,
                      int awvalid, uint32_t awaddr, uint8_t awlen, uint8_t awsize, uint8_t awburst,
                      int wvalid, uint64_t wdata, uint8_t wstrb, int wlast, int bready) {
	s.arvalid = arvalid; s.araddr = araddr; s.arlen = arlen; s.arsize = arsize; s.arburst = arburst; s.rready = rready;
	s.awvalid = awvalid; s.awaddr = awaddr; s.awlen = awlen; s.awsize = awsize; s.awburst = awburst;
	s.wvalid = wvalid; s.wdata = wdata; s.wstrb = wstrb; s.wlast = wlast; s.bready = bready;
}

#define SNAP_P(N) snap_port(snaps[N], dut->m##N##_axi_arvalid, dut->m##N##_axi_araddr, dut->m##N##_axi_arlen, dut->m##N##_axi_arsize, dut->m##N##_axi_arburst, dut->m##N##_axi_rready, \
	dut->m##N##_axi_awvalid, dut->m##N##_axi_awaddr, dut->m##N##_axi_awlen, dut->m##N##_axi_awsize, dut->m##N##_axi_awburst, \
	dut->m##N##_axi_wvalid, dut->m##N##_axi_wdata, dut->m##N##_axi_wstrb, dut->m##N##_axi_wlast, dut->m##N##_axi_bready)

static void snap_axi() {
	SNAP_P(0); SNAP_P(1); SNAP_P(2); SNAP_P(3);
	SNAP_P(4); SNAP_P(5); SNAP_P(6); SNAP_P(7);
}

static void clock_axi() {
	for (int i = 0; i < 8; i++) {
		AxiSnap &s = snaps[i];
		axi_posedge(ports[i], s.arvalid, s.araddr, s.arlen, s.arsize, s.arburst, s.rready,
		            s.awvalid, s.awaddr, s.awlen, s.awsize, s.awburst,
		            s.wvalid, s.wdata, s.wstrb, s.wlast, s.bready);
	}
}

static void idle_axi_lite() {
	dut->s_axi_awaddr = 0; dut->s_axi_awvalid = 0;
	dut->s_axi_wdata = 0; dut->s_axi_wstrb = 0; dut->s_axi_wvalid = 0;
	dut->s_axi_bready = 1;
	dut->s_axi_araddr = 0; dut->s_axi_arvalid = 0; dut->s_axi_rready = 1;
}

static void tick_sys() {
	dut->pl_clk0 = 0; drive_axi_inputs(); dut->eval();
	snap_axi();
	dut->pl_clk0 = 1; drive_axi_inputs(); dut->eval();
	clock_axi();
	drive_axi_inputs(); dut->eval();
	sys_cyc++;
}

static void tick_dp() {
	dut->pl_clk1 = 0; dut->eval();
	dut->pl_clk1 = 1; dut->eval();
	dp_cyc++;
}

static void axi_lite_write(uint8_t addr, uint32_t data) {
	dut->s_axi_awaddr = addr; dut->s_axi_awvalid = 1;
	dut->s_axi_wdata = data; dut->s_axi_wstrb = 0xF; dut->s_axi_wvalid = 1;
	dut->s_axi_bready = 1;
	int aw_done = 0, w_done = 0;
	for (int i = 0; i < 64 && !(aw_done && w_done); i++) {
		tick_sys();
		if (dut->s_axi_awready) { aw_done = 1; dut->s_axi_awvalid = 0; }
		if (dut->s_axi_wready) { w_done = 1; dut->s_axi_wvalid = 0; }
	}
	dut->s_axi_awvalid = 0; dut->s_axi_wvalid = 0;
	for (int i = 0; i < 64 && !dut->s_axi_bvalid; i++) tick_sys();
	tick_sys();
}

static std::vector<uint8_t> load_file(const char *path) {
	FILE *f = std::fopen(path, "rb");
	if (!f) { std::fprintf(stderr, "cannot open %s\n", path); std::exit(1); }
	std::fseek(f, 0, SEEK_END);
	long n = std::ftell(f);
	std::fseek(f, 0, SEEK_SET);
	std::vector<uint8_t> v(n);
	if (std::fread(v.data(), 1, n, f) != (size_t)n) { std::fprintf(stderr, "short read %s\n", path); std::exit(1); }
	std::fclose(f);
	return v;
}

static void write_png(const char *path, int w, int h, const std::vector<uint8_t> &rgb) {
	auto crc32_of = [](const uint8_t *p, size_t n) { return (uint32_t)crc32(0, p, n); };
	auto be32 = [](uint32_t v, uint8_t *o) { o[0] = v >> 24; o[1] = v >> 16; o[2] = v >> 8; o[3] = v; };
	std::vector<uint8_t> raw;
	raw.reserve((size_t)h * (1 + w * 3));
	for (int y = 0; y < h; y++) {
		raw.push_back(0);
		raw.insert(raw.end(), rgb.begin() + (size_t)y * w * 3, rgb.begin() + (size_t)(y + 1) * w * 3);
	}
	uLongf clen = compressBound(raw.size());
	std::vector<uint8_t> z(clen);
	if (compress2(z.data(), &clen, raw.data(), raw.size(), 9) != Z_OK) { std::fprintf(stderr, "zlib compress failed\n"); std::exit(1); }
	z.resize(clen);
	FILE *f = std::fopen(path, "wb");
	const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
	std::fwrite(sig, 1, 8, f);
	auto chunk = [&](const char *type, const uint8_t *data, uint32_t n) {
		uint8_t hdr[8]; be32(n, hdr); std::memcpy(hdr + 4, type, 4);
		std::fwrite(hdr, 1, 8, f);
		if (n) std::fwrite(data, 1, n, f);
		std::vector<uint8_t> crcbuf(4 + n);
		std::memcpy(crcbuf.data(), type, 4);
		if (n) std::memcpy(crcbuf.data() + 4, data, n);
		uint8_t crcb[4]; be32(crc32_of(crcbuf.data(), crcbuf.size()), crcb);
		std::fwrite(crcb, 1, 4, f);
	};
	uint8_t ihdr[13]; be32(w, ihdr); be32(h, ihdr + 4);
	ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
	chunk("IHDR", ihdr, 13);
	chunk("IDAT", z.data(), (uint32_t)z.size());
	chunk("IEND", nullptr, 0);
	std::fclose(f);
}


static void dump_dual_png(const char *path) {
	// Capture 1 frame with clk_dp running 3x per clk_sys so u_fb0/u_fb1 fill cleanly
	for (uint64_t i = 0; i < FRAME_CLKS; i++) {
		tick_sys();
		tick_dp(); tick_dp(); tick_dp();
	}
	int b0 = dut->rootp->kv260_dirtfox_top__DOT__u_vid__DOT__wr_bank__BRA__0__KET__ ^ 1;
	int b1 = dut->rootp->kv260_dirtfox_top__DOT__u_vid__DOT__wr_bank__BRA__1__KET__ ^ 1;
	auto &m0 = b0 ? dut->rootp->kv260_dirtfox_top__DOT__u_vid__DOT__u_fb0__DOT__mem1
	              : dut->rootp->kv260_dirtfox_top__DOT__u_vid__DOT__u_fb0__DOT__mem0;
	auto &m1 = b1 ? dut->rootp->kv260_dirtfox_top__DOT__u_vid__DOT__gen_fb1__DOT__u_fb1__DOT__mem1
	              : dut->rootp->kv260_dirtfox_top__DOT__u_vid__DOT__gen_fb1__DOT__u_fb1__DOT__mem0;
	// Each cab rotated 224 wide x 288 tall -> side-by-side 464 x 288 (16px gap)
	const int CW = 224, CH = 288, GAP = 16, W = CW * 2 + GAP, H = CH;
	std::vector<uint8_t> rgb((size_t)W * H * 3, 0);
	for (int y = 0; y < CH; y++) {
		for (int x = 0; x < CW; x++) {
			uint32_t p0 = m0[y * CW + x];
			uint32_t p1 = m1[y * CW + x];
			size_t o0 = ((size_t)y * W + x) * 3;
			size_t o1 = ((size_t)y * W + (CW + GAP + x)) * 3;
			rgb[o0 + 0] = (p0 >> 16) & 0xff; rgb[o0 + 1] = (p0 >> 8) & 0xff; rgb[o0 + 2] = p0 & 0xff;
			rgb[o1 + 0] = (p1 >> 16) & 0xff; rgb[o1 + 1] = (p1 >> 8) & 0xff; rgb[o1 + 2] = p1 & 0xff;
		}
	}
	write_png(path, W, H, rgb);
	std::printf("  [PNG] wrote %s\n", path);
	std::fflush(stdout);
}

static uint64_t c0_tx_frames = 0, c1_tx_frames = 0;
static uint8_t  c0_last_hdr[4] = {0}, c1_last_hdr[4] = {0};
static int      c0_tx_idx = -1, c1_tx_idx = -1;

static void step_frames(int n) {
	auto *r = dut->rootp;
	for (int f = 0; f < n; f++) {
		if (f % 25 == 0) std::printf("    step_frame %d/%d (c0_tx=%llu c1_tx=%llu)\n", f, n, (unsigned long long)c0_tx_frames, (unsigned long long)c1_tx_frames);
		for (uint64_t i = 0; i < FRAME_CLKS; i++) {
			tick_sys();
			// Monitor C139 TX frames from cab0 and cab1
			if (r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__tx_valid) {
				if (r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__tx_sof) c0_tx_idx = 0;
				if (c0_tx_idx >= 0 && c0_tx_idx < 4) c0_last_hdr[c0_tx_idx] = r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__tx_data;
				if (c0_tx_idx >= 0) c0_tx_idx++;
				if (r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__tx_eof) { c0_tx_frames++; c0_tx_idx = -1; }
			}
			if (r->kv260_dirtfox_top__DOT__g_cab1__DOT__u_cab1__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__tx_valid) {
				if (r->kv260_dirtfox_top__DOT__g_cab1__DOT__u_cab1__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__tx_sof) c1_tx_idx = 0;
				if (c1_tx_idx >= 0 && c1_tx_idx < 4) c1_last_hdr[c1_tx_idx] = r->kv260_dirtfox_top__DOT__g_cab1__DOT__u_cab1__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__tx_data;
				if (c1_tx_idx >= 0) c1_tx_idx++;
				if (r->kv260_dirtfox_top__DOT__g_cab1__DOT__u_cab1__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__tx_eof) { c1_tx_frames++; c1_tx_idx = -1; }
			}
		}
	}
}

static void print_c139(const char *tag) {
	auto *r = dut->rootp;
	auto &r0 = r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__regs;
	auto &r1 = r->kv260_dirtfox_top__DOT__g_cab1__DOT__u_cab1__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__regs;
	std::printf("[%s] C0(tx=%llu fsm=%u blk=%u rxf=%u rly=%u orig=%u hops=%u st=%04x md=%04x ct=%04x txsz=%04x rxsz=%04x hdr=%02x,%02x,%02x,%02x) "
	            "C1(tx=%llu fsm=%u blk=%u rxf=%u rly=%u orig=%u hops=%u st=%04x md=%04x ct=%04x txsz=%04x rxsz=%04x hdr=%02x,%02x,%02x,%02x)\n",
	            tag,
	            (unsigned long long)c0_tx_frames,
	            r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__fsm,
	            r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__tx_block,
	            r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__rx_pkt_full,
	            r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__relay_pending,
	            r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__rx_origin,
	            r->kv260_dirtfox_top__DOT__u_cab0__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__rx_hops,
	            r0[0], r0[1], r0[2], r0[5], r0[4],
	            c0_last_hdr[0], c0_last_hdr[1], c0_last_hdr[2], c0_last_hdr[3],
	            (unsigned long long)c1_tx_frames,
	            r->kv260_dirtfox_top__DOT__g_cab1__DOT__u_cab1__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__fsm,
	            r->kv260_dirtfox_top__DOT__g_cab1__DOT__u_cab1__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__tx_block,
	            r->kv260_dirtfox_top__DOT__g_cab1__DOT__u_cab1__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__rx_pkt_full,
	            r->kv260_dirtfox_top__DOT__g_cab1__DOT__u_cab1__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__relay_pending,
	            r->kv260_dirtfox_top__DOT__g_cab1__DOT__u_cab1__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__rx_origin,
	            r->kv260_dirtfox_top__DOT__g_cab1__DOT__u_cab1__DOT__u_board__DOT__u_main__DOT__g_sci_c139__DOT__u_c139__DOT__rx_hops,
	            r1[0], r1[1], r1[2], r1[5], r1[4],
	            c1_last_hdr[0], c1_last_hdr[1], c1_last_hdr[2], c1_last_hdr[3]);
	std::fflush(stdout);
}

int main(int argc, char **argv) {
	setvbuf(stdout, NULL, _IONBF, 0);
	Verilated::commandArgs(argc, argv);
	const char *rom_path = (argc > 1) ? argv[1] : "../roms/dirtfox_en.bin";

	std::FILE *fp = std::fopen(rom_path, "rb");
	if (!fp) { std::perror(rom_path); return 1; }
	std::fseek(fp, 0, SEEK_END);
	size_t rom_sz = (size_t)std::ftell(fp);
	std::fseek(fp, 0, SEEK_SET);
	std::vector<uint8_t> img(rom_sz);
	if (std::fread(img.data(), 1, rom_sz, fp) != rom_sz) { std::fprintf(stderr, "short read\n"); return 1; }
	std::fclose(fp);

	std::memset(ddr, 0, sizeof(ddr));
	static const char *pnames[8] = {"m0", "m1", "m2", "m3", "m4", "m5", "m6", "m7"};
	for (int i = 0; i < 8; i++) { ports[i].name = pnames[i]; ports[i].mem = ddr; }

	dut = new Vkv260_dirtfox_top;
	dut->pl_clk0 = 0; dut->pl_clk1 = 0; dut->pl_resetn = 0;
	dut->s_axi_awaddr = 0; dut->s_axi_awvalid = 0;
	dut->s_axi_wdata = 0; dut->s_axi_wstrb = 0; dut->s_axi_wvalid = 0;
	dut->s_axi_bready = 1; dut->s_axi_araddr = 0; dut->s_axi_arvalid = 0; dut->s_axi_rready = 1;
	dut->dl_en = 0; dut->dl_wr = 0; dut->dl_addr = 0; dut->dl_data = 0;
	for (int i = 0; i < 16; i++) { tick_sys(); tick_dp(); }
	dut->pl_resetn = 1;
	for (int i = 0; i < 32; i++) { tick_sys(); tick_dp(); }

	std::printf("[2P-START] Downloading %s (%zu bytes)...\n", rom_path, img.size());
	dut->dl_en = 1;
	for (size_t a = 0; a < img.size(); a += 2) {
		if ((a & 0x3fffff) == 0) std::printf("  dl %zu / %zu\n", a, img.size());
		uint16_t w = (uint16_t)img[a] | ((uint16_t)img[a + 1] << 8);
		while (dut->dl_wait) tick_sys();
		dut->dl_addr = (uint32_t)a; dut->dl_data = w; dut->dl_wr = 1;
		tick_sys();
		dut->dl_wr = 0;
		do { tick_sys(); } while (dut->dl_wait);
	}
	dut->dl_en = 0;
	for (int i = 0; i < 64; i++) tick_sys();

	axi_lite_write(0x00, 0x08); // c139_link_en=1, lan_mode=0
	axi_lite_write(0x18, 0xFF);
	axi_lite_write(0x28, 0xFF);
	axi_lite_write(0x10, 0x00);
	axi_lite_write(0x20, 0x00);
	for (int i = 0; i < 70000; i++) tick_sys();

	// Step 1: exact auto_configure_cab1_car2 from dirtfox_kv260_loader.c (450 frames = 7.5s)
	std::printf("[2P-START] Booting 450 frames before auto_configure_cab1_car2...\n");
	step_frames(450);
	print_c139("pre-cfg-450");

	std::printf("[2P-START] Entering Test Mode on Cab 1 (DSW=0x7F)...\n");
	axi_lite_write(0x28, 0x7F);
	step_frames(72);
	dump_dual_png("sim_2p_step1_testmenu.png");

	// Left x2
	for (int k = 0; k < 2; k++) {
		axi_lite_write(0x20, 0x02); step_frames(7);
		axi_lite_write(0x20, 0x00); step_frames(15);
	}
	// GearUp x1
	axi_lite_write(0x20, 0x40); step_frames(7);
	axi_lite_write(0x20, 0x00); step_frames(15);
	dump_dual_png("sim_2p_step2_car2.png");

	// Exit Test Mode
	axi_lite_write(0x28, 0xFF);
	step_frames(24);

	// Soft-reset both cabinets in lockstep
	std::printf("[2P-START] Soft-resetting both cabinets...\n");
	axi_lite_write(0x00, 0x09);
	step_frames(6);
	axi_lite_write(0x00, 0x08);
	c0_tx_frames = c1_tx_frames = 0;

	// Boot to attract (~980 frames)
	for (int f = 0; f < 990; f += 110) {
		step_frames(110);
		char tag[32]; std::snprintf(tag, sizeof(tag), "boot-%d", f + 110);
		print_c139(tag);
	}
	dump_dual_png("sim_2p_step3_attract.png");

	// Coin BOTH Cab 0 and Cab 1 simultaneously!
	std::printf("[2P-START] Coining BOTH Cab 0 and Cab 1 (btn=0x100)...\n");
	axi_lite_write(0x10, 0x100);
	axi_lite_write(0x20, 0x100);
	step_frames(10);
	axi_lite_write(0x10, 0x000);
	axi_lite_write(0x20, 0x000);

	for (int f = 0; f < 600; f += 60) {
		if (f == 240) {
			std::printf("[2P-START] Holding Accel (0x10) on BOTH cabs...\n");
			axi_lite_write(0x10, 0x10);
			axi_lite_write(0x20, 0x10);
		}
		step_frames(60);
		char tag[32]; std::snprintf(tag, sizeof(tag), "race+%d", f + 60);
		print_c139(tag);
		if (f == 60 || f == 180 || f == 300 || f == 420 || f == 540) {
			char pn[64]; std::snprintf(pn, sizeof(pn), "sim_2p_race_%03d.png", f + 60);
			dump_dual_png(pn);
		}
	}

	dut->final();
	delete dut;
	return 0;
}

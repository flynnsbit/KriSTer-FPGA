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

int main(int argc, char **argv) {
	Verilated::commandArgs(argc, argv);
	dut = new Vkv260_dirtfox_top;
	std::memset(ddr, 0, sizeof(ddr));
	static const char *pnames[8] = {"m0", "m1", "m2", "m3", "m4", "m5", "m6", "m7"};
	for (int i = 0; i < 8; i++) { ports[i].name = pnames[i]; ports[i].mem = ddr; }

	const char *rom_path = "../roms/dirtfoxj.bin";
	for (int i = 1; i < argc; i++) {
		if (argv[i][0] != '+') { rom_path = argv[i]; break; }
	}
	auto img = load_file(rom_path);
	if (img.size() != 18874368) { std::fprintf(stderr, "unexpected ROM size %zu\n", img.size()); return 1; }

	dut->pl_clk0 = 0; dut->pl_clk1 = 0; dut->pl_resetn = 0;
	dut->dl_en = 0; dut->dl_wr = 0; dut->dl_addr = 0; dut->dl_data = 0;
	idle_axi_lite(); drive_axi_inputs(); dut->eval();

	for (int i = 0; i < 8; i++) { tick_sys(); tick_dp(); }
	dut->pl_resetn = 1;
	for (int i = 0; i < 32; i++) { tick_sys(); tick_dp(); }

	std::printf("[Stage2 DUAL] Downloading %s (%zu bytes) to both cabinets...\n", rom_path, img.size());
	std::fflush(stdout);
	dut->dl_en = 1;
	uint64_t dl_words = 0;
	for (size_t a = 0; a < img.size(); a += 2) {
		uint16_t w = (uint16_t)img[a] | ((uint16_t)img[a + 1] << 8);
		int waited = 0;
		while (dut->dl_wait) {
			tick_sys();
			if (++waited > 100000) { std::fprintf(stderr, "dl_wait stuck before word at %zu\n", a); return 1; }
		}
		dut->dl_addr = (uint32_t)a; dut->dl_data = w; dut->dl_wr = 1;
		tick_sys();
		dut->dl_wr = 0;
		waited = 0;
		do {
			tick_sys();
			if (++waited > 100000) { std::fprintf(stderr, "dl_wait stuck after word at %zu\n", a); return 1; }
		} while (dut->dl_wait);
		dl_words++;
		if ((dl_words & 0xfffff) == 0) {
			std::printf("  download word %llu / %zu\n", (unsigned long long)dl_words, img.size() / 2);
			std::fflush(stdout);
		}
	}
	dut->dl_en = 0;
	for (int i = 0; i < 64; i++) tick_sys();

	axi_lite_write(0x00, 0x08);

	uint32_t bad0 = 0, bad1 = 0;
	for (uint32_t o = 0; o < 0x40000; o++) {
		if (ddr[0x00600000 + o] != img[o]) bad0++;
		if (ddr[0x02600000 + o] != img[o]) bad1++;
	}
	std::printf("  verify master ROM: cab0_bad=%u cab1_bad=%u\n", bad0, bad1);
	std::fflush(stdout);

	for (int i = 0; i < 70000; i++) tick_sys();

	int min_frames = 960;
	int max_frames = 1400;
	if (const char *fs = std::getenv("STAGE2_FRAMES")) {
		min_frames = std::atoi(fs);
		max_frames = min_frames;
	}
	int frames = 0;
	std::printf("[Stage2 DUAL] Running dual Dirt Fox frames (min=%d, max=%d)...\n", min_frames, max_frames);
	std::fflush(stdout);
	while (frames < max_frames) {
		for (uint64_t i = 0; i < FRAME_CLKS; i++) tick_sys();
		frames++;
		int c0 = 0, nz0 = 0, c1 = 0, nz1 = 0;
		if (frames % 50 == 0 || frames == max_frames || frames >= min_frames) {
			auto &fb0 = dut->rootp->kv260_dirtfox_top__DOT__u_vid__DOT__fb0;
			auto &fb1 = dut->rootp->kv260_dirtfox_top__DOT__u_vid__DOT__fb1;
			int b0 = dut->rootp->kv260_dirtfox_top__DOT__u_vid__DOT__wr_bank__BRA__0__KET__ ^ 1;
			int b1 = dut->rootp->kv260_dirtfox_top__DOT__u_vid__DOT__wr_bank__BRA__1__KET__ ^ 1;
			std::map<uint32_t, int> s0, s1;
			for (int i = 0; i < 64512; i++) {
				uint32_t p0 = fb0[b0][i], p1 = fb1[b1][i];
				if (p0) { nz0++; s0[p0]++; }
				if (p1) { nz1++; s1[p1]++; }
			}
			c0 = (int)s0.size(); c1 = (int)s1.size();
		}
		if (frames % 50 == 0 || frames == max_frames) {
			std::printf("  frame %d  sys_cyc=%llu  axi_err=%d  cab0(nz=%d col=%d)  cab1(nz=%d col=%d)\n",
			            frames, (unsigned long long)sys_cyc, axi_errors, nz0, c0, nz1, c1);
			std::fflush(stdout);
		}
		if (frames >= min_frames && c0 > 20 && nz0 > 6451 && c1 > 20 && nz1 > 6451) {
			std::printf("  both cabinets attract-ready at frame %d: cab0(nz=%d col=%d) cab1(nz=%d col=%d)\n",
			            frames, nz0, c0, nz1, c1);
			std::fflush(stdout);
			break;
		}
	}

	std::printf("[Stage2 DUAL] Scanning 1080p DisplayPort frames...\n");
	std::fflush(stdout);
	for (int i = 0; i < 32; i++) tick_dp();

	const int W = 1920, H = 1080;
	std::vector<uint8_t> fb((size_t)W * H * 3, 0);
	int h_active = 0, v_active = 0, h_total = 0, v_total = 0, hs_width = 0, vs_width = 0;
	int prev_hs = 0, prev_vs = 0, prev_de = 0;
	int hclk = 0, hde = 0, hs_run = 0, vlines = 0, vde_lines = 0, vs_lines = 0;
	int locked = 0, vs_edges = 0, capturing = 0, x = 0, y = -1;
	uint64_t dp_limit = 2200ull * 1125ull * 4ull + 10000;

	for (uint64_t i = 0; i < dp_limit && vs_edges < 3; i++) {
		tick_dp();
		if ((dp_cyc % 3ull) == 0) tick_sys();
		int hs = dut->dp_live_video_in_hsync;
		int vs = dut->dp_live_video_in_vsync;
		int de = dut->dp_live_video_in_de;
		uint64_t pix = dut->dp_live_video_in_pixel1;
		uint8_t r = (pix >> 4) & 0xff;
		uint8_t b = (pix >> 16) & 0xff;
		uint8_t g = (pix >> 28) & 0xff;

		if (hs) hs_run++;
		hclk++;
		if (de) hde++;
		if (hs && !prev_hs) {
			if (locked) {
				h_total = hclk - 1;
				int line_active = hde - (de ? 1 : 0);
				if (line_active) h_active = line_active;
			}
			hclk = 1; hde = de ? 1 : 0; hs_run = 1;
			if (locked) vlines++;
		}
		if (!hs && prev_hs && locked) hs_width = hs_run;
		if (de && !prev_de) { x = 0; y++; }
		if (capturing && de && x >= 0 && x < W && y >= 0 && y < H) {
			size_t o = ((size_t)y * W + x) * 3;
			fb[o] = r; fb[o + 1] = g; fb[o + 2] = b;
		}
		if (de) x++;
		if (!de && prev_de && locked) vde_lines++;
		if (vs && !prev_vs) {
			if (locked) { v_total = vlines; v_active = vde_lines; }
			vlines = 0; vde_lines = 0; vs_lines = 0;
			locked = 1; vs_edges++; y = -1;
			if (vs_edges == 2) capturing = 1;
			if (vs_edges == 3) capturing = 0;
		}
		if (vs && hs && !prev_hs) vs_lines++;
		if (!vs && prev_vs && locked) vs_width = vs_lines;
		prev_hs = hs; prev_vs = vs; prev_de = de;
	}

	int vp0_nz = 0, vp0_tot = 0, vp1_nz = 0, vp1_tot = 0, out_nz = 0;
	std::map<uint32_t, int> col0, col1;
	for (int yy = 0; yy < H; yy++) {
		for (int xx = 0; xx < W; xx++) {
			size_t o = ((size_t)yy * W + xx) * 3;
			uint32_t rgb = (fb[o] << 16) | (fb[o + 1] << 8) | fb[o + 2];
			int in0 = (xx >= 272 && xx <= 943 && yy >= 108 && yy <= 971);
			int in1 = (xx >= 976 && xx <= 1647 && yy >= 108 && yy <= 971);
			if (in0) { vp0_tot++; if (rgb) { vp0_nz++; col0[rgb]++; } }
			else if (in1) { vp1_tot++; if (rgb) { vp1_nz++; col1[rgb]++; } }
			else if (rgb) { out_nz++; }
		}
	}
	double pct0 = vp0_tot ? (100.0 * vp0_nz / vp0_tot) : 0.0;
	double pct1 = vp1_tot ? (100.0 * vp1_nz / vp1_tot) : 0.0;
	int nc0 = (int)col0.size(), nc1 = (int)col1.size();

	int pass_timing = (h_total == 2200) && (v_total == 1125) && (h_active == 1920) &&
	                  (v_active == 1080) && (hs_width == 44) && (vs_width == 5);
	int pass_axi = (axi_errors == 0);
	int pass_gfx = (nc0 > 20) && (pct0 > 10.0) && (nc1 > 20) && (pct1 > 10.0) && (out_nz == 0);
	int pass_all = pass_timing && pass_axi && pass_gfx;

	write_png("frame_dual_1080p.png", W, H, fb);

	FILE *rp = std::fopen("STAGE2_REPORT.md", "w");
	std::fprintf(rp, "# Stage 2 Report: Dirt Fox KV260 dual cabinets (side-by-side 1080p)\n\n");
	std::fprintf(rp, "ROM: `%s`  \n", rom_path);
	std::fprintf(rp, "Frames run: %d  \n", frames);
	std::fprintf(rp, "clk_sys cycles: %llu  \n", (unsigned long long)sys_cyc);
	std::fprintf(rp, "clk_dp cycles: %llu  \n", (unsigned long long)dp_cyc);
	std::fprintf(rp, "C139 PL ring enabled: yes (CTRL=0x08)  \n\n");
	std::fprintf(rp, "## CEA-861 1080p60 timing\n\n");
	std::fprintf(rp, "| Metric | Measured | Expected | Result |\n|---|---:|---:|---|\n");
	std::fprintf(rp, "| H_TOTAL | %d | 2200 | %s |\n", h_total, h_total == 2200 ? "PASS" : "FAIL");
	std::fprintf(rp, "| V_TOTAL | %d | 1125 | %s |\n", v_total, v_total == 1125 ? "PASS" : "FAIL");
	std::fprintf(rp, "| H_ACTIVE | %d | 1920 | %s |\n", h_active, h_active == 1920 ? "PASS" : "FAIL");
	std::fprintf(rp, "| V_ACTIVE | %d | 1080 | %s |\n", v_active, v_active == 1080 ? "PASS" : "FAIL");
	std::fprintf(rp, "| HSYNC width | %d | 44 | %s |\n", hs_width, hs_width == 44 ? "PASS" : "FAIL");
	std::fprintf(rp, "| VSYNC width | %d | 5 | %s |\n", vs_width, vs_width == 5 ? "PASS" : "FAIL");
	std::fprintf(rp, "\n## AXI4 (8 ports: m0..m3 cab0, m4..m7 cab1)\n\nProtocol errors: %d (%s)\n\n", axi_errors, pass_axi ? "PASS" : "FAIL");
	std::fprintf(rp, "## Graphics (DisplayPort pins only)\n\n");
	std::fprintf(rp, "- Cab 0 viewport [272..943, 108..971] non-black: %d / %d (%.2f%%), colors: %d — %s\n",
	             vp0_nz, vp0_tot, pct0, nc0, (nc0 > 20 && pct0 > 10.0) ? "PASS" : "FAIL");
	std::fprintf(rp, "- Cab 1 viewport [976..1647, 108..971] non-black: %d / %d (%.2f%%), colors: %d — %s\n",
	             vp1_nz, vp1_tot, pct1, nc1, (nc1 > 20 && pct1 > 10.0) ? "PASS" : "FAIL");
	std::fprintf(rp, "- Non-black pixels outside both viewports (incl. 32px gap): %d — %s\n",
	             out_nz, out_nz == 0 ? "PASS" : "FAIL");
	std::fprintf(rp, "\n## Overall: %s\n", pass_all ? "PASS" : "FAIL");
	std::fclose(rp);

	std::printf("\n=== Stage 2 DUAL results ===\n");
	std::printf("H_TOTAL=%d V_TOTAL=%d H_ACTIVE=%d V_ACTIVE=%d HSYNC=%d VSYNC=%d\n",
	            h_total, v_total, h_active, v_active, hs_width, vs_width);
	std::printf("AXI errors=%d\n", axi_errors);
	std::printf("cab0: nonblack=%.2f%% colors=%d | cab1: nonblack=%.2f%% colors=%d | outside=%d\n",
	            pct0, nc0, pct1, nc1, out_nz);
	std::printf("OVERALL %s\n", pass_all ? "PASS" : "FAIL");

	dut->final();
	delete dut;
	return pass_all ? 0 : 2;
}

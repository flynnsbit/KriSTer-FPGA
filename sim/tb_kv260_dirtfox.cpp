// Glass-faithful Verilator testbench for kv260_dirtfox_top (NUM_CABS=1).
// Streams dirtfoxj.bin through the download port, runs real frames, then
// samples only the DisplayPort live-video pins for 1080p60 checks.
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
static constexpr uint32_t DDR_SIZE = 32u * 1024u * 1024u;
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
	std::fprintf(stderr, "AXI4 protocol error: %s (sys_cyc=%llu)\n", msg,
	             (unsigned long long)sys_cyc);
	axi_errors++;
	std::exit(1);
}

struct AxiPort {
	const char *name;
	uint8_t *mem;
	// slave-side registered outputs
	int arready = 1, awready = 1, wready = 1;
	int rvalid = 0, bvalid = 0, rlast = 0;
	uint64_t rdata = 0;
	int rresp = 0, bresp = 0;
	// outstanding
	int rd_pend = 0, rd_cnt = 0;
	uint32_t rd_addr = 0;
	int wr_pend = 0, wr_cnt = 0;
	uint32_t wr_addr = 0;
	uint64_t wr_data = 0;
	uint8_t wr_strb = 0;
	int aw_got = 0, w_got = 0;
	// previous VALID/payload for stability checks
	int p_arvalid = 0, p_awvalid = 0, p_wvalid = 0;
	uint32_t p_araddr = 0, p_awaddr = 0;
	uint64_t p_wdata = 0;
	uint8_t p_wstrb = 0;
	int p_arready = 1, p_awready = 1, p_wready = 1;
};

static uint8_t ddr[DDR_SIZE];
static AxiPort ports[4];

static uint32_t ddr_off(uint32_t addr) {
	if (addr < DDR_BASE || addr >= DDR_BASE + DDR_SIZE)
		axi_fail("address outside 32 MB DDR window");
	return addr - DDR_BASE;
}

static void axi_drive(AxiPort &p,
                      uint8_t &arready, uint8_t &awready, uint8_t &wready,
                      uint8_t &rvalid, uint8_t &bvalid, uint8_t &rlast,
                      uint64_t &rdata, uint8_t &rresp, uint8_t &bresp,
                      uint8_t &rid, uint8_t &bid) {
	arready = p.arready;
	awready = p.awready;
	wready = p.wready;
	rvalid = p.rvalid;
	bvalid = p.bvalid;
	rlast = p.rlast;
	rdata = p.rdata;
	rresp = p.rresp;
	bresp = p.bresp;
	rid = 0;
	bid = 0;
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
		p.rd_pend = 1;
		p.rd_cnt = READ_LAT;
		p.rd_addr = araddr;
		p.arready = 0;
		axi_rd_count++;
	}
	if (p.rvalid && rready) {
		p.rvalid = 0;
		p.rlast = 0;
		p.rd_pend = 0;
		p.arready = 1;
	}
	if (p.rd_pend && !p.rvalid) {
		if (p.rd_cnt > 0) p.rd_cnt--;
		if (p.rd_cnt == 0) {
			uint32_t off = ddr_off(p.rd_addr);
			uint64_t v = 0;
			for (int i = 0; i < 8; i++) v |= (uint64_t)ddr[off + i] << (8 * i);
			p.rdata = v;
			p.rresp = 0;
			p.rlast = 1;
			p.rvalid = 1;
		}
	}

	// Complete a BVALID that was presented on the previous cycle. Raising
	// BVALID and clearing it in the same call would hide it from the DUT.
	if (p.bvalid && bready) {
		p.bvalid = 0;
		p.aw_got = 0;
		p.w_got = 0;
		p.awready = 1;
		p.wready = 1;
	}
	if (awvalid && p.awready) {
		if (awlen != 0) axi_fail("AWLEN must be 0");
		if (awsize != 1) axi_fail("AWSIZE must be 1 (2 bytes)");
		if (awburst != 1) axi_fail("AWBURST must be INCR");
		if (awaddr & 1u) axi_fail("16-bit write address not 2-byte aligned");
		p.aw_got = 1;
		p.wr_addr = awaddr;
		p.awready = 0;
	}
	if (wvalid && p.wready) {
		if (!wlast) axi_fail("WLAST must be 1 for a single-beat write");
		p.w_got = 1;
		p.wr_data = wdata;
		p.wr_strb = wstrb;
		p.wready = 0;
	}
	if (p.aw_got && p.w_got && !p.wr_pend && !p.bvalid) {
		p.wr_pend = 1;
		p.wr_cnt = WRITE_LAT;
	}
	if (p.wr_pend && !p.bvalid) {
		if (p.wr_cnt > 0) p.wr_cnt--;
		if (p.wr_cnt == 0) {
			uint32_t off = ddr_off(p.wr_addr & ~7u);
			uint32_t lane = p.wr_addr & 7u;
			// Apply strobes relative to the 8-byte beat that contains the address
			uint32_t beat = p.wr_addr & ~7u;
			off = ddr_off(beat);
			for (int i = 0; i < 8; i++) {
				if (p.wr_strb & (1u << i))
					ddr[off + i] = (uint8_t)(p.wr_data >> (8 * i));
			}
			(void)lane;
			p.bvalid = 1;
			p.bresp = 0;
			p.wr_pend = 0;
			axi_wr_count++;
		}
	}

	p.p_arvalid = arvalid; p.p_araddr = araddr; p.p_arready = arready_now;
	p.p_awvalid = awvalid; p.p_awaddr = awaddr; p.p_awready = awready_now;
	p.p_wvalid = wvalid; p.p_wdata = wdata; p.p_wstrb = wstrb; p.p_wready = wready_now;
}

static void drive_axi_inputs() {
	axi_drive(ports[0], dut->m0_axi_arready, dut->m0_axi_awready, dut->m0_axi_wready,
	          dut->m0_axi_rvalid, dut->m0_axi_bvalid, dut->m0_axi_rlast,
	          dut->m0_axi_rdata, dut->m0_axi_rresp, dut->m0_axi_bresp,
	          dut->m0_axi_rid, dut->m0_axi_bid);
	axi_drive(ports[1], dut->m1_axi_arready, dut->m1_axi_awready, dut->m1_axi_wready,
	          dut->m1_axi_rvalid, dut->m1_axi_bvalid, dut->m1_axi_rlast,
	          dut->m1_axi_rdata, dut->m1_axi_rresp, dut->m1_axi_bresp,
	          dut->m1_axi_rid, dut->m1_axi_bid);
	axi_drive(ports[2], dut->m2_axi_arready, dut->m2_axi_awready, dut->m2_axi_wready,
	          dut->m2_axi_rvalid, dut->m2_axi_bvalid, dut->m2_axi_rlast,
	          dut->m2_axi_rdata, dut->m2_axi_rresp, dut->m2_axi_bresp,
	          dut->m2_axi_rid, dut->m2_axi_bid);
	axi_drive(ports[3], dut->m3_axi_arready, dut->m3_axi_awready, dut->m3_axi_wready,
	          dut->m3_axi_rvalid, dut->m3_axi_bvalid, dut->m3_axi_rlast,
	          dut->m3_axi_rdata, dut->m3_axi_rresp, dut->m3_axi_bresp,
	          dut->m3_axi_rid, dut->m3_axi_bid);
}

// Snapshot master VALIDs/payloads as they stand at the rising edge. Sampling
// after posedge misses a handshake when the DUT drops VALID combinationally.
struct AxiSnap {
	int arvalid, rready, awvalid, wvalid, wlast, bready;
	uint32_t araddr, awaddr;
	uint8_t arlen, arsize, arburst, awlen, awsize, awburst, wstrb;
	uint64_t wdata;
};
static AxiSnap snaps[4];

static void snap_port(AxiSnap &s,
                      int arvalid, uint32_t araddr, uint8_t arlen, uint8_t arsize, uint8_t arburst, int rready,
                      int awvalid, uint32_t awaddr, uint8_t awlen, uint8_t awsize, uint8_t awburst,
                      int wvalid, uint64_t wdata, uint8_t wstrb, int wlast, int bready) {
	s.arvalid = arvalid; s.araddr = araddr; s.arlen = arlen; s.arsize = arsize; s.arburst = arburst; s.rready = rready;
	s.awvalid = awvalid; s.awaddr = awaddr; s.awlen = awlen; s.awsize = awsize; s.awburst = awburst;
	s.wvalid = wvalid; s.wdata = wdata; s.wstrb = wstrb; s.wlast = wlast; s.bready = bready;
}

static void snap_axi() {
	snap_port(snaps[0], dut->m0_axi_arvalid, dut->m0_axi_araddr, dut->m0_axi_arlen, dut->m0_axi_arsize, dut->m0_axi_arburst, dut->m0_axi_rready,
	          dut->m0_axi_awvalid, dut->m0_axi_awaddr, dut->m0_axi_awlen, dut->m0_axi_awsize, dut->m0_axi_awburst,
	          dut->m0_axi_wvalid, dut->m0_axi_wdata, dut->m0_axi_wstrb, dut->m0_axi_wlast, dut->m0_axi_bready);
	snap_port(snaps[1], dut->m1_axi_arvalid, dut->m1_axi_araddr, dut->m1_axi_arlen, dut->m1_axi_arsize, dut->m1_axi_arburst, dut->m1_axi_rready,
	          dut->m1_axi_awvalid, dut->m1_axi_awaddr, dut->m1_axi_awlen, dut->m1_axi_awsize, dut->m1_axi_awburst,
	          dut->m1_axi_wvalid, dut->m1_axi_wdata, dut->m1_axi_wstrb, dut->m1_axi_wlast, dut->m1_axi_bready);
	snap_port(snaps[2], dut->m2_axi_arvalid, dut->m2_axi_araddr, dut->m2_axi_arlen, dut->m2_axi_arsize, dut->m2_axi_arburst, dut->m2_axi_rready,
	          dut->m2_axi_awvalid, dut->m2_axi_awaddr, dut->m2_axi_awlen, dut->m2_axi_awsize, dut->m2_axi_awburst,
	          dut->m2_axi_wvalid, dut->m2_axi_wdata, dut->m2_axi_wstrb, dut->m2_axi_wlast, dut->m2_axi_bready);
	snap_port(snaps[3], dut->m3_axi_arvalid, dut->m3_axi_araddr, dut->m3_axi_arlen, dut->m3_axi_arsize, dut->m3_axi_arburst, dut->m3_axi_rready,
	          dut->m3_axi_awvalid, dut->m3_axi_awaddr, dut->m3_axi_awlen, dut->m3_axi_awsize, dut->m3_axi_awburst,
	          dut->m3_axi_wvalid, dut->m3_axi_wdata, dut->m3_axi_wstrb, dut->m3_axi_wlast, dut->m3_axi_bready);
}

static void clock_axi() {
	for (int i = 0; i < 4; i++) {
		AxiSnap &s = snaps[i];
		axi_posedge(ports[i], s.arvalid, s.araddr, s.arlen, s.arsize, s.arburst, s.rready,
		            s.awvalid, s.awaddr, s.awlen, s.awsize, s.awburst,
		            s.wvalid, s.wdata, s.wstrb, s.wlast, s.bready);
	}
}

static void idle_axi_lite() {
	dut->s_axi_awaddr = 0;
	dut->s_axi_awvalid = 0;
	dut->s_axi_wdata = 0;
	dut->s_axi_wstrb = 0;
	dut->s_axi_wvalid = 0;
	dut->s_axi_bready = 1;
	dut->s_axi_araddr = 0;
	dut->s_axi_arvalid = 0;
	dut->s_axi_rready = 1;
}

static void tick_sys() {
	dut->pl_clk0 = 0;
	drive_axi_inputs();
	dut->eval();
	snap_axi();
	dut->pl_clk0 = 1;
	drive_axi_inputs();
	dut->eval();
	clock_axi();
	drive_axi_inputs();
	dut->eval();
	sys_cyc++;
}

static void tick_dp() {
	dut->pl_clk1 = 0;
	dut->eval();
	dut->pl_clk1 = 1;
	dut->eval();
	dp_cyc++;
}

static void tick_both() {
	// ~3 clk_dp per clk_sys (148.5 / 49.152)
	tick_dp();
	tick_sys();
	tick_dp();
	tick_dp();
}

static std::vector<uint8_t> load_file(const char *path) {
	FILE *f = std::fopen(path, "rb");
	if (!f) {
		std::fprintf(stderr, "cannot open %s\n", path);
		std::exit(1);
	}
	std::fseek(f, 0, SEEK_END);
	long n = std::ftell(f);
	std::fseek(f, 0, SEEK_SET);
	std::vector<uint8_t> v(n);
	if (std::fread(v.data(), 1, n, f) != (size_t)n) {
		std::fprintf(stderr, "short read %s\n", path);
		std::exit(1);
	}
	std::fclose(f);
	return v;
}

static void write_png(const char *path, int w, int h, const std::vector<uint8_t> &rgb) {
	auto crc32_of = [](const uint8_t *p, size_t n) {
		return (uint32_t)crc32(0, p, n);
	};
	auto be32 = [](uint32_t v, uint8_t *o) {
		o[0] = v >> 24; o[1] = v >> 16; o[2] = v >> 8; o[3] = v;
	};
	std::vector<uint8_t> raw;
	raw.reserve((size_t)h * (1 + w * 3));
	for (int y = 0; y < h; y++) {
		raw.push_back(0);
		raw.insert(raw.end(), rgb.begin() + (size_t)y * w * 3, rgb.begin() + (size_t)(y + 1) * w * 3);
	}
	uLongf clen = compressBound(raw.size());
	std::vector<uint8_t> z(clen);
	if (compress2(z.data(), &clen, raw.data(), raw.size(), 9) != Z_OK) {
		std::fprintf(stderr, "zlib compress failed\n");
		std::exit(1);
	}
	z.resize(clen);

	FILE *f = std::fopen(path, "wb");
	const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
	std::fwrite(sig, 1, 8, f);
	auto chunk = [&](const char *type, const uint8_t *data, uint32_t n) {
		uint8_t hdr[8];
		be32(n, hdr);
		std::memcpy(hdr + 4, type, 4);
		std::fwrite(hdr, 1, 8, f);
		if (n) std::fwrite(data, 1, n, f);
		std::vector<uint8_t> crcbuf(4 + n);
		std::memcpy(crcbuf.data(), type, 4);
		if (n) std::memcpy(crcbuf.data() + 4, data, n);
		uint8_t crcb[4];
		be32(crc32_of(crcbuf.data(), crcbuf.size()), crcb);
		std::fwrite(crcb, 1, 4, f);
	};
	uint8_t ihdr[13];
	be32(w, ihdr); be32(h, ihdr + 4);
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
	static const char *pnames[4] = {"m0", "m1", "m2", "m3"};
	for (int i = 0; i < 4; i++) {
		ports[i].name = pnames[i];
		ports[i].mem = ddr;
	}

	const char *rom_path = "../roms/dirtfoxj.bin";
	for (int i = 1; i < argc; i++) {
		if (argv[i][0] != '+') { rom_path = argv[i]; break; }
	}
	auto img = load_file(rom_path);
	if (img.size() != 18874368) {
		std::fprintf(stderr, "unexpected ROM size %zu\n", img.size());
		return 1;
	}

	dut->pl_clk0 = 0;
	dut->pl_clk1 = 0;
	dut->pl_resetn = 0;
	dut->dl_en = 0;
	dut->dl_wr = 0;
	dut->dl_addr = 0;
	dut->dl_data = 0;
	idle_axi_lite();
	drive_axi_inputs();
	dut->eval();

	for (int i = 0; i < 8; i++) { tick_sys(); tick_dp(); }
	dut->pl_resetn = 1;
	for (int i = 0; i < 32; i++) { tick_sys(); tick_dp(); }

	// Stream the real MRA image. ns2_mem writes DDR, NVRAM, CLUT, class table.
	std::printf("Downloading %s (%zu bytes)...\n", rom_path, img.size());
	std::fflush(stdout);
	dut->dl_en = 1;
	uint64_t dl_words = 0;
	size_t dl_limit = img.size();
	if (const char *lim = std::getenv("STAGE1_DL_BYTES"))
		dl_limit = (size_t)std::strtoull(lim, nullptr, 0);
	if (dl_limit > img.size()) dl_limit = img.size();
	for (size_t a = 0; a < dl_limit; a += 2) {
		uint16_t w = (uint16_t)img[a] | ((uint16_t)img[a + 1] << 8);
		int waited = 0;
		while (dut->dl_wait) {
			tick_sys();
			if (++waited > 100000) {
				std::fprintf(stderr, "dl_wait stuck before word at %zu\n", a);
				return 1;
			}
		}
		dut->dl_addr = (uint32_t)a;
		dut->dl_data = w;
		dut->dl_wr = 1;
		tick_sys();
		dut->dl_wr = 0;
		waited = 0;
		do {
			tick_sys();
			if (++waited > 100000) {
				std::fprintf(stderr, "dl_wait stuck after word at %zu (sys_cyc=%llu) axi_wr=%d axi_rd=%d\n",
				             a, (unsigned long long)sys_cyc, axi_wr_count, axi_rd_count);
				for (int p = 0; p < 4; p++) {
					std::fprintf(stderr, "  port%d awready=%d wready=%d bvalid=%d aw_got=%d w_got=%d wr_pend=%d arready=%d rvalid=%d\n",
					             p, ports[p].awready, ports[p].wready, ports[p].bvalid,
					             ports[p].aw_got, ports[p].w_got, ports[p].wr_pend,
					             ports[p].arready, ports[p].rvalid);
				}
				return 1;
			}
		} while (dut->dl_wait);
		dl_words++;
		if ((dl_words & 0x7ffff) == 0) {
			std::printf("  download word %llu / %zu\n", (unsigned long long)dl_words, dl_limit / 2);
			std::fflush(stdout);
		}
	}
	if (dl_limit < img.size()) {
		std::printf("Partial download (%zu bytes) requested; stopping.\n", dl_limit);
		return 0;
	}
	dut->dl_en = 0;
	for (int i = 0; i < 64; i++) tick_sys();
	{
		struct { const char *n; uint32_t img, len, ddr; } regs[] = {
			{"master", 0x0000000, 0x040000, 0x00600000},
			{"slave",  0x0040000, 0x040000, 0x00640000},
			{"tiles",  0x0600000, 0x400000, 0x01000000},
			{"sprites",0x0A00000, 0x400000, 0x01800000},
			{"roz",    0x0E00000, 0x400000, 0x00000000},
		};
		for (auto &g : regs) {
			uint32_t bad = 0, first = 0;
			for (uint32_t o = 0; o < g.len; o++) {
				if (ddr[g.ddr + o] != img[g.img + o]) {
					if (!bad) first = o;
					bad++;
				}
			}
			std::printf("  verify %-7s %u / %u bytes differ", g.n, bad, g.len);
			if (bad) std::printf(" (first +%06x ddr %02x img %02x)", first, ddr[g.ddr + first], img[g.img + first]);
			std::printf("\n");
		}
		std::fflush(stdout);
	}
	std::printf("Download done (%llu words). Waiting for reset tail...\n",
	            (unsigned long long)dl_words);
	std::fflush(stdout);
	for (int i = 0; i < 70000; i++) tick_sys();

	int min_frames = 300;
	int max_frames = 1800;
	if (const char *fs = std::getenv("STAGE1_FRAMES")) {
		min_frames = std::atoi(fs);
		max_frames = min_frames;
	}
	if (min_frames < 1) min_frames = 1;
	int frames = 0;
	std::printf("Running Dirt Fox frames...\n");
	std::fflush(stdout);
	while (frames < max_frames) {
		for (uint64_t i = 0; i < FRAME_CLKS; i++) tick_sys();
		frames++;
		int fb_colors = 0, fb_nz = 0;
		if (frames % 30 == 0 || frames == max_frames || frames >= min_frames) {
			auto &fb = dut->rootp->kv260_dirtfox_top__DOT__u_vid__DOT__fb0;
			int bank = dut->rootp->kv260_dirtfox_top__DOT__u_vid__DOT__wr_bank__BRA__0__KET__ ^ 1;
			std::map<uint32_t, int> seen;
			for (int i = 0; i < 64512; i++) {
				uint32_t p = fb[bank][i];
				if (p) { fb_nz++; seen[p]++; }
			}
			fb_colors = (int)seen.size();
		}
		if (frames % 30 == 0 || frames == max_frames) {
			std::printf("  frame %d  sys_cyc=%llu  axi_errors=%d  fb_nz=%d colors=%d axi_rd=%d\n",
			            frames, (unsigned long long)sys_cyc, axi_errors, fb_nz, fb_colors, axi_rd_count);
			std::fflush(stdout);
		}
		if (frames >= min_frames && fb_colors > 20 && fb_nz > 6451) {
			std::printf("  attract-like frame %d: fb_nz=%d colors=%d\n", frames, fb_nz, fb_colors);
			std::fflush(stdout);
			break;
		}
	}

	// Bring clk_dp out of reset and capture 2 full 1080p frames from DP pins.
	std::printf("Scanning 1080p DisplayPort frames...\n");
	std::fflush(stdout);
	for (int i = 0; i < 32; i++) tick_dp();

	const int W = 1920, H = 1080;
	std::vector<uint8_t> fb((size_t)W * H * 3, 0);
	int h_active = 0, v_active = 0;
	int h_total = 0, v_total = 0;
	int hs_width = 0, vs_width = 0;
	int prev_hs = 0, prev_vs = 0, prev_de = 0;
	int hclk = 0, hde = 0, hs_run = 0;
	int vlines = 0, vde_lines = 0, vs_lines = 0;
	int locked = 0;
	int vs_edges = 0;
	int capturing = 0;
	int x = 0, y = -1;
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
			hclk = 1;
			hde = de ? 1 : 0;
			hs_run = 1;
			if (locked) vlines++;
		}
		if (!hs && prev_hs && locked) hs_width = hs_run;

		if (de && !prev_de) {
			x = 0;
			y++;
		}
		if (capturing && de && x >= 0 && x < W && y >= 0 && y < H) {
			size_t o = ((size_t)y * W + x) * 3;
			fb[o] = r; fb[o + 1] = g; fb[o + 2] = b;
		}
		if (de) x++;
		if (!de && prev_de && locked) vde_lines++;

		if (vs && !prev_vs) {
			if (locked) {
				v_total = vlines;
				v_active = vde_lines;
			}
			vlines = 0;
			vde_lines = 0;
			vs_lines = 0;
			locked = 1;
			vs_edges++;
			y = -1;
			if (vs_edges == 2) capturing = 1;
			if (vs_edges == 3) capturing = 0;
		}
		if (vs && hs && !prev_hs) vs_lines++;
		if (!vs && prev_vs && locked) vs_width = vs_lines;

		prev_hs = hs; prev_vs = vs; prev_de = de;
	}

	// Analyse captured frame
	int viewport_nonblack = 0, viewport_pixels = 0;
	int outside_nonblack = 0;
	std::map<uint32_t, int> colors;
	for (int y = 0; y < H; y++) {
		for (int x = 0; x < W; x++) {
			size_t o = ((size_t)y * W + x) * 3;
			uint32_t rgb = (fb[o] << 16) | (fb[o + 1] << 8) | fb[o + 2];
			int inside = (x >= 624 && x <= 1295 && y >= 108 && y <= 971);
			if (inside) {
				viewport_pixels++;
				if (rgb) {
					viewport_nonblack++;
					colors[rgb]++;
				}
			} else if (rgb) {
				outside_nonblack++;
			}
		}
	}
	double nonblack_pct = viewport_pixels ? (100.0 * viewport_nonblack / viewport_pixels) : 0.0;
	int ncolors = (int)colors.size();

	int pass_timing = (h_total == 2200) && (v_total == 1125) && (h_active == 1920) &&
	                  (v_active == 1080) && (hs_width == 44) && (vs_width == 5);
	int pass_axi = (axi_errors == 0);
	int pass_gfx = (ncolors > 20) && (nonblack_pct > 10.0) && (outside_nonblack == 0);
	int pass_all = pass_timing && pass_axi && pass_gfx;

	write_png("frame_single_1080p.png", W, H, fb);

	FILE *rp = std::fopen("STAGE1_REPORT.md", "w");
	std::fprintf(rp, "# Stage 1 Report: Dirt Fox KV260 single cabinet\n\n");
	std::fprintf(rp, "ROM: `%s`  \n", rom_path);
	std::fprintf(rp, "Frames run: %d  \n", frames);
	std::fprintf(rp, "clk_sys cycles: %llu  \n", (unsigned long long)sys_cyc);
	std::fprintf(rp, "clk_dp cycles: %llu  \n\n", (unsigned long long)dp_cyc);
	std::fprintf(rp, "## CEA-861 1080p60 timing\n\n");
	std::fprintf(rp, "| Metric | Measured | Expected | Result |\n|---|---:|---:|---|\n");
	std::fprintf(rp, "| H_TOTAL | %d | 2200 | %s |\n", h_total, h_total == 2200 ? "PASS" : "FAIL");
	std::fprintf(rp, "| V_TOTAL | %d | 1125 | %s |\n", v_total, v_total == 1125 ? "PASS" : "FAIL");
	std::fprintf(rp, "| H_ACTIVE | %d | 1920 | %s |\n", h_active, h_active == 1920 ? "PASS" : "FAIL");
	std::fprintf(rp, "| V_ACTIVE | %d | 1080 | %s |\n", v_active, v_active == 1080 ? "PASS" : "FAIL");
	std::fprintf(rp, "| HSYNC width | %d | 44 | %s |\n", hs_width, hs_width == 44 ? "PASS" : "FAIL");
	std::fprintf(rp, "| VSYNC width | %d | 5 | %s |\n", vs_width, vs_width == 5 ? "PASS" : "FAIL");
	std::fprintf(rp, "\n## AXI4\n\nProtocol errors: %d (%s)\n\n", axi_errors, pass_axi ? "PASS" : "FAIL");
	std::fprintf(rp, "## Graphics (DisplayPort pins only)\n\n");
	std::fprintf(rp, "- Viewport [624..1295, 108..971] non-black pixels: %d / %d (%.2f%%) — %s\n",
	             viewport_nonblack, viewport_pixels, nonblack_pct, nonblack_pct > 10.0 ? "PASS" : "FAIL");
	std::fprintf(rp, "- Distinct RGB colours in viewport: %d — %s\n", ncolors, ncolors > 20 ? "PASS" : "FAIL");
	std::fprintf(rp, "- Non-black pixels outside viewport: %d — %s\n", outside_nonblack, outside_nonblack == 0 ? "PASS" : "FAIL");
	std::fprintf(rp, "\n## Overall: %s\n", pass_all ? "PASS" : "FAIL");
	std::fclose(rp);

	std::printf("\n=== Stage 1 results ===\n");
	std::printf("H_TOTAL=%d V_TOTAL=%d H_ACTIVE=%d V_ACTIVE=%d HSYNC=%d VSYNC=%d\n",
	            h_total, v_total, h_active, v_active, hs_width, vs_width);
	std::printf("AXI errors=%d\n", axi_errors);
	std::printf("viewport nonblack=%.2f%% colors=%d outside_nonblack=%d\n",
	            nonblack_pct, ncolors, outside_nonblack);
	std::printf("OVERALL %s\n", pass_all ? "PASS" : "FAIL");

	dut->final();
	delete dut;
	return pass_all ? 0 : 2;
}

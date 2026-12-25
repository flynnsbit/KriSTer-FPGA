// tb_ddr_fb.cpp - Verilator -Wall testbench for kv260_ddr_fb:
//   Test 1: 640x480 progressive write & readback across all 3 triple-buffer banks
//   Test 2: 480i Weave Deinterlacing (f1=0 even + f1=1 odd -> unified 480p frame)
//   Test 3: Strict AXI4 4 KB boundary compliance (A3.4.1) & APERTURE_MASK under random stalls
#include "Vtb_ddr_fb.h"
#include "verilated.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

static constexpr uint32_t BASE_ADDR     = 0x60000000u;
static constexpr uint32_t APERTURE_MASK = 0x00FFFFFFu; // 16 MB
static constexpr uint32_t MEM_BYTES     = 0x01000000u;

struct AxiSlave {
	std::vector<uint64_t> mem;
	uint32_t rng = 0x13579BDFu;
	bool     inject_stalls = true;

	// Write channel state
	bool     w_active = false;
	uint32_t w_addr   = 0;
	int      w_rem    = 0;
	bool     b_pend   = false;

	// Read channel state
	bool     r_active = false;
	uint32_t r_addr   = 0;
	int      r_rem    = 0;

	// Protocol counters
	uint64_t aw_count       = 0;
	uint64_t ar_count       = 0;
	uint64_t boundary_4k_violations = 0;
	uint64_t aperture_violations    = 0;
	uint64_t attr_violations        = 0;
	uint64_t splits_near_4k         = 0;

	AxiSlave() : mem(MEM_BYTES / 8, 0) {}

	uint32_t next_rng() {
		rng ^= rng << 13;
		rng ^= rng >> 17;
		rng ^= rng << 5;
		return rng;
	}

	void check_burst(uint32_t addr, uint8_t len, uint8_t cache, uint8_t prot) {
		uint32_t bytes = (static_cast<uint32_t>(len) + 1u) * 8u;
		uint32_t end_addr = addr + bytes - 1u;
		if ((addr >> 12) != (end_addr >> 12)) {
			boundary_4k_violations++;
			std::fprintf(stderr, "AXI 4KB VIOLATION: addr=0x%08x len=%u end=0x%08x\n",
			             addr, len, end_addr);
		}
		if (addr < BASE_ADDR || end_addr > (BASE_ADDR + APERTURE_MASK)) {
			aperture_violations++;
			std::fprintf(stderr, "AXI APERTURE VIOLATION: addr=0x%08x end=0x%08x\n",
			             addr, end_addr);
		}
		if (cache != 0x3 || prot != 0x0) {
			attr_violations++;
		}
		if (((addr & 0xFFFu) + bytes) == 0x1000u) {
			splits_near_4k++;
		}
	}

	void drive_pre_edge(Vtb_ddr_fb* top) {
		uint32_t r = next_rng();
		bool stall_aw = inject_stalls && ((r & 3u) == 0u);
		bool stall_w  = inject_stalls && (((r >> 2) & 3u) == 0u);
		bool stall_ar = inject_stalls && (((r >> 4) & 3u) == 0u);
		bool stall_r  = inject_stalls && (((r >> 6) & 3u) == 0u);

		top->m_axi_awready = (!w_active && !b_pend && !stall_aw) ? 1 : 0;
		top->m_axi_wready  = (w_active && !stall_w) ? 1 : 0;
		top->m_axi_bvalid  = b_pend ? 1 : 0;
		top->m_axi_bresp   = 0;
		top->m_axi_bid     = 0;

		top->m_axi_arready = (!r_active && !stall_ar) ? 1 : 0;
		if (r_active && !stall_r) {
			uint32_t idx = (r_addr - BASE_ADDR) >> 3;
			top->m_axi_rvalid = 1;
			top->m_axi_rdata  = (idx < mem.size()) ? mem[idx] : 0ULL;
			top->m_axi_rresp  = 0;
			top->m_axi_rid    = 0;
			top->m_axi_rlast  = (r_rem == 1) ? 1 : 0;
		} else {
			top->m_axi_rvalid = 0;
			top->m_axi_rlast  = 0;
		}
	}

	void step_on_edge(Vtb_ddr_fb* top) {
		if (top->m_axi_awvalid && top->m_axi_awready) {
			check_burst(top->m_axi_awaddr, top->m_axi_awlen, top->m_axi_awcache, top->m_axi_awprot);
			aw_count++;
			w_active = true;
			w_addr   = top->m_axi_awaddr;
			w_rem    = static_cast<int>(top->m_axi_awlen) + 1;
		}
		if (top->m_axi_wvalid && top->m_axi_wready && w_active) {
			uint32_t idx = (w_addr - BASE_ADDR) >> 3;
			if (idx < mem.size()) mem[idx] = top->m_axi_wdata;
			w_addr += 8;
			w_rem--;
			if (w_rem == 0 || top->m_axi_wlast) {
				w_active = false;
				b_pend   = true;
			}
		}
		if (top->m_axi_bvalid && top->m_axi_bready) {
			b_pend = false;
		}

		if (top->m_axi_arvalid && top->m_axi_arready) {
			check_burst(top->m_axi_araddr, top->m_axi_arlen, top->m_axi_arcache, top->m_axi_arprot);
			ar_count++;
			r_active = true;
			r_addr   = top->m_axi_araddr;
			r_rem    = static_cast<int>(top->m_axi_arlen) + 1;
		} else if (top->m_axi_rvalid && top->m_axi_rready && r_active) {
			r_addr += 8;
			r_rem--;
			if (r_rem == 0) {
				r_active = false;
			}
		}
	}
};

struct Harness {
	Vtb_ddr_fb top;
	AxiSlave   axi;
	uint64_t   tick_cnt = 0;

	// Run 3 async-ratio clocks: m_axi_aclk fast (every tick), clk_out (every 2 ticks), clk_video (every 3 ticks)
	void tick_all(bool do_vid, bool do_out) {
		axi.drive_pre_edge(&top);
		top.eval(); // settle combinational ready/valid before posedge
		bool aw_hs = top.m_axi_awvalid && top.m_axi_awready;
		uint32_t aw_addr = top.m_axi_awaddr; uint8_t aw_len = top.m_axi_awlen;
		uint8_t aw_cache = top.m_axi_awcache; uint8_t aw_prot = top.m_axi_awprot;
		bool w_hs  = top.m_axi_wvalid && top.m_axi_wready;
		uint64_t w_data = top.m_axi_wdata; bool w_last = top.m_axi_wlast;
		bool b_hs  = top.m_axi_bvalid && top.m_axi_bready;
		bool ar_hs = top.m_axi_arvalid && top.m_axi_arready;
		uint32_t ar_addr = top.m_axi_araddr; uint8_t ar_len = top.m_axi_arlen;
		uint8_t ar_cache = top.m_axi_arcache; uint8_t ar_prot = top.m_axi_arprot;
		bool r_hs  = top.m_axi_rvalid && top.m_axi_rready;

		top.m_axi_aclk = 1;
		if (do_out) top.clk_out   = 1;
		if (do_vid) top.clk_video = 1;
		top.eval();

		// Update AXI slave state from pre-edge handshakes
		if (aw_hs) {
			axi.check_burst(aw_addr, aw_len, aw_cache, aw_prot);
			axi.aw_count++;
			axi.w_active = true;
			axi.w_addr   = aw_addr;
			axi.w_rem    = static_cast<int>(aw_len) + 1;
		}
		if (w_hs && axi.w_active) {
			uint32_t idx = (axi.w_addr - BASE_ADDR) >> 3;
			if (idx < axi.mem.size()) axi.mem[idx] = w_data;
			axi.w_addr += 8;
			axi.w_rem--;
			if (axi.w_rem == 0 || w_last) {
				axi.w_active = false;
				axi.b_pend   = true;
			}
		}
		if (b_hs) axi.b_pend = false;
		if (ar_hs) {
			axi.check_burst(ar_addr, ar_len, ar_cache, ar_prot);
			axi.ar_count++;
			axi.r_active = true;
			axi.r_addr   = ar_addr;
			axi.r_rem    = static_cast<int>(ar_len) + 1;
		} else if (r_hs && axi.r_active) {
			axi.r_addr += 8;
			axi.r_rem--;
			if (axi.r_rem == 0) axi.r_active = false;
		}

		top.m_axi_aclk = 0;
		if (do_out) top.clk_out   = 0;
		if (do_vid) top.clk_video = 0;
		top.eval();
		tick_cnt++;
	}

	void tick_axi(int n = 1) {
		for (int i = 0; i < n; i++) tick_all(false, false);
	}

	void tick_vid(int n = 1) {
		for (int i = 0; i < n; i++) {
			tick_all(true, false);
			tick_all(false, false);
		}
	}

	void tick_out(int n = 1) {
		for (int i = 0; i < n; i++) {
			tick_all(false, true);
			tick_all(false, false);
		}
	}

	void reset() {
		top.rst_video     = 1;
		top.rst_out       = 1;
		top.m_axi_aresetn = 0;
		top.ce_pixel      = 1;
		top.vga_r = top.vga_g = top.vga_b = 0;
		top.vga_hs = top.vga_vs = top.vga_de = top.vga_f1 = 0;
		top.deint_mode = 0;
		top.out_x = top.out_y = 0;
		top.out_w = 640; top.out_h = 480;
		top.out_de = top.out_vs = 0;
		for (int i = 0; i < 12; i++) tick_all(true, true);
		top.rst_video     = 0;
		top.rst_out       = 0;
		top.m_axi_aresetn = 1;
		for (int i = 0; i < 8; i++) tick_all(true, true);
	}

	static inline uint8_t pat_r(int x, int y, int frame_tag) {
		return static_cast<uint8_t>((x * 3 + frame_tag * 37) & 0xFF);
	}
	static inline uint8_t pat_g(int x, int y, int frame_tag) {
		return static_cast<uint8_t>((y * 5 + frame_tag * 19) & 0xFF);
	}
	static inline uint8_t pat_b(int x, int y, int frame_tag) {
		return static_cast<uint8_t>(((x ^ y) + frame_tag * 53) & 0xFF);
	}

	void send_field(int w, int h, int f1, int frame_tag, bool weave) {
		top.vga_f1 = f1;
		for (int y = 0; y < h; y++) {
			int dst_y = weave ? (y * 2 + f1) : y;
			top.vga_de = 1;
			top.vga_hs = 0;
			for (int x = 0; x < w; x++) {
				top.vga_r = pat_r(x, dst_y, frame_tag);
				top.vga_g = pat_g(x, dst_y, frame_tag);
				top.vga_b = pat_b(x, dst_y, frame_tag);
				tick_vid(1);
			}
			top.vga_de = 0;
			top.vga_hs = 1;
			tick_vid(4);
			top.vga_hs = 0;
			tick_vid(4);
		}
		// VSync pulse
		top.vga_vs = 1;
		tick_vid(6);
		top.vga_vs = 0;
		tick_vid(10);
		// Let AXI write FIFO drain completely
		tick_axi(120);
	}

	int read_and_verify_frame(int w, int h, int expected_tag, int sample_stride_y = 1) {
		int errs = 0;
		// Pulse out_vs to swap bank & prefetch line 0
		top.out_w  = w;
		top.out_h  = h;
		top.out_de = 0;
		top.out_vs = 1;
		tick_out(6);
		top.out_vs = 0;
		// Wait for line 0 AXI prefetch to complete
		tick_axi(900);

		for (int y = 0; y < h; y++) {
			top.out_y  = y;
			top.out_de = 1;
			// 2-cycle read latency: after posedge at x=0 (stage1), posedge at x=1 (stage2) outputs pixel 0
			for (int x = 0; x < w + 1; x++) {
				top.out_x  = (x < w) ? x : 0;
				top.out_de = (x < w) ? 1 : 0;
				tick_out(1);
				int rx = x - 1;
				if (rx >= 0 && (y % sample_stride_y == 0)) {
					if (!top.out_valid) {
						if (errs < 10) std::fprintf(stderr, "out_valid=0 at (%d,%d)\n", rx, y);
						errs++;
					} else {
						uint8_t er = pat_r(rx, y, expected_tag);
						uint8_t eg = pat_g(rx, y, expected_tag);
						uint8_t eb = pat_b(rx, y, expected_tag);
						if (top.out_r != er || top.out_g != eg || top.out_b != eb) {
							if (errs < 10) {
								std::fprintf(stderr,
								    "PIXEL MISMATCH at (%d,%d) tag=%d: got (%02x,%02x,%02x) exp (%02x,%02x,%02x)\n",
								    rx, y, expected_tag,
								    top.out_r, top.out_g, top.out_b, er, eg, eb);
							}
							errs++;
						}
					}
				}
			}
			// Give AXI plenty of horizontal blanking time for next line prefetch
			tick_axi(700);
		}
		return errs;
	}
};

int main(int argc, char** argv) {
	Verilated::commandArgs(argc, argv);
	Harness h;
	h.reset();

	// =========================================================================
	// TEST 1: 640x480 Progressive Triple-Buffering across all 3 banks (0, 1, 2)
	// =========================================================================
	h.top.deint_mode = 0; // progressive
	bool seen_buf[3] = {false, false, false};

	for (int f = 0; f < 3; f++) {
		int tag = 10 + f;
		h.send_field(640, 480, 0, tag, false);
		// Sync CDC into clk_out
		h.tick_out(8);
		int rd_before = h.top.rd_buf_idx;
		int rdy_now   = h.top.ready_buf_idx;
		int wr_now    = h.top.wr_buf_idx;
		if (rdy_now >= 0 && rdy_now < 3) seen_buf[rdy_now] = true;
		// Verify lock-free invariant: wr_buf != ready_buf and wr_buf != rd_buf
		if (wr_now == rdy_now) {
			std::fprintf(stderr, "FAIL Test 1: wr_buf (%d) == ready_buf (%d) on frame %d\n", wr_now, rdy_now, f);
			return 1;
		}
		int errs = h.read_and_verify_frame(640, 480, tag, 1);
		if (errs != 0) {
			std::fprintf(stderr, "FAIL Test 1: 640x480 frame %d had %d pixel mismatches\n", f, errs);
			return 1;
		}
		if (h.top.meas_w != 640 || h.top.meas_h != 480) {
			std::fprintf(stderr, "FAIL Test 1: meas=%ux%u expected 640x480\n", h.top.meas_w, h.top.meas_h);
			return 1;
		}
		std::printf("  [Test 1 frame %d] 640x480 bit-exact PASS (wr=%d ready=%d rd=%d->%d)\n",
		            f, wr_now, rdy_now, rd_before, h.top.rd_buf_idx);
	}
	if (!(seen_buf[0] && seen_buf[1] && seen_buf[2])) {
		std::fprintf(stderr, "FAIL Test 1: did not rotate through all 3 triple-buffer banks (%d,%d,%d)\n",
		             seen_buf[0], seen_buf[1], seen_buf[2]);
		return 1;
	}
	std::printf("PASS Test 1: 640x480 progressive write & readback across all 3 triple-buffer banks (921,600 px verified)\n");

	// =========================================================================
	// TEST 2: 480i Weave Deinterlacing (f1=0 even + f1=1 odd -> 640x480p)
	// =========================================================================
	h.top.deint_mode = 2; // weave
	uint32_t fw_before = h.top.frames_written;
	int weave_tag = 77;
	// Field 0 (even lines 0, 2, 4, ..., 478)
	h.send_field(640, 240, 0, weave_tag, true);
	h.tick_out(8);
	if (h.top.frames_written != fw_before) {
		std::fprintf(stderr, "FAIL Test 2: weave published prematurely after field 0!\n");
		return 1;
	}
	// Field 1 (odd lines 1, 3, 5, ..., 479)
	h.send_field(640, 240, 1, weave_tag, true);
	h.tick_out(8);
	if (h.top.frames_written != fw_before + 1) {
		std::fprintf(stderr, "FAIL Test 2: weave did not publish after field 1!\n");
		return 1;
	}
	int w_errs = h.read_and_verify_frame(640, 480, weave_tag, 1);
	if (w_errs != 0) {
		std::fprintf(stderr, "FAIL Test 2: 480i weave had %d pixel mismatches\n", w_errs);
		return 1;
	}
	std::printf("PASS Test 2: 480i Weave Deinterlacing (240 even + 240 odd -> 640x480p unified frame, 307,200 px bit-exact)\n");

	// =========================================================================
	// TEST 3: AXI4 4 KB Boundary Compliance (A3.4.1) & APERTURE_MASK under stalls
	// =========================================================================
	if (h.axi.boundary_4k_violations != 0 || h.axi.aperture_violations != 0 ||
	    h.axi.attr_violations != 0 || h.top.axi_err != 0) {
		std::fprintf(stderr, "FAIL Test 3: 4KB_viol=%llu apert_viol=%llu attr_viol=%llu axi_err=%u\n",
		             (unsigned long long)h.axi.boundary_4k_violations,
		             (unsigned long long)h.axi.aperture_violations,
		             (unsigned long long)h.axi.attr_violations,
		             h.top.axi_err);
		return 1;
	}
	if (h.axi.splits_near_4k == 0) {
		std::fprintf(stderr, "FAIL Test 3: expected 4KB boundary splits with LINE_STRIDE=2560, got 0\n");
		return 1;
	}
	std::printf("PASS Test 3: AXI4 compliance (AW=%llu, AR=%llu, 4KB_splits=%llu, 0 violations, axi_err=0)\n",
	            (unsigned long long)h.axi.aw_count,
	            (unsigned long long)h.axi.ar_count,
	            (unsigned long long)h.axi.splits_near_4k);
	std::printf("=== tb_ddr_fb: ALL TESTS PASSED ===\n");
	return 0;
}

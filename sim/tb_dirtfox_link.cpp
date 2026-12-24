// Dirt Fox 2-cabinet Mode 0x09 link model: two ns2_c139 instances + dirtfox-netd virtual-ring
// behaviour (peer frames forwarded unchanged, own frame echoed back with hops = 1 + peers).
// The "slave CPU" model replays the RX/TX handling of df1_spr0/1 at 0x1B28..0x1D6A and the
// periodic slot builder at 0x1A50, and the "master CPU" model reads 0x480020/0x480022/24 (0x8996).
#include <cstdio>
#include <map>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <deque>
#include <vector>
#include <memory>
#include <verilated.h>
#include "Vtb_c139_top.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg, ...) do { if (cond) { g_pass++; } else { g_fail++; std::fprintf(stderr, "FAIL: " msg "\n", ##__VA_ARGS__); } } while (0)

struct Frame { std::vector<uint8_t> b; };

struct Cab {
	std::unique_ptr<Vtb_c139_top> dut;
	int cab;            // OSD cabinet id 1..4 -> link_id
	int node;           // Dirt Fox node index (DIP) = cab-1
	// slave firmware state (RAM 0x105F8E..)
	uint16_t pending = 0, seen = 0, rr = 0, mask = 0;
	uint16_t ptr[16];
	int rx_irqs = 0, tx_irqs = 0, own_returns = 0, peer_ok = 0, rejected = 0;
	uint16_t last_hop_after_inc = 0;
	std::vector<uint8_t> cur;
	std::map<int,int> lens;
	std::deque<Frame> tx_out;     // frames emitted by FPGA toward netd
	std::deque<Frame> rx_in;      // frames queued by netd toward FPGA
	Frame rx_cur; bool rx_busy = false;
	uint64_t tx_frames = 0;

	Cab(int c, int node_) : dut(std::make_unique<Vtb_c139_top>()), cab(c), node(node_) {
		auto d = dut.get();
		d->clk = 0; d->reset = 1;
		d->ram_cs = 0; d->ram_we = 0; d->ram_uds = 0; d->ram_lds = 0; d->ram_addr = 0; d->ram_din = 0;
		d->reg_cs = 0; d->reg_we = 0; d->reg_addr = 0; d->reg_din = 0;
		d->link_up = 1; d->virtual_ring = 1; d->link_id = c;
		d->use_uart_bridge = 0; d->tx_ready = 1;
		d->rx_valid = 0; d->rx_data = 0; d->rx_sof = 0; d->rx_eof = 0; d->uart_rxd = 1;
		mask = 1u << node;
		for (int i = 0; i < 16; i++) ptr[i] = 0xffff;
	}
	void tick() {
		auto d = dut.get();
		// RX injection: one byte per cycle while rx_ready
		d->rx_valid = 0;
		if (!rx_busy && !rx_in.empty()) { rx_cur = rx_in.front(); rx_in.pop_front(); rx_busy = true; rx_pos = 0; }
		if (rx_busy) {
			d->rx_valid = 1;
			d->rx_data = rx_cur.b[rx_pos];
			d->rx_sof = rx_pos == 0;
			d->rx_eof = rx_pos + 1 == rx_cur.b.size();
		}
		d->eval();
		bool rx_acc = rx_busy && d->rx_ready;
		if (d->tx_valid && d->tx_ready) {
			if (d->tx_sof) cur.clear();
			cur.push_back(d->tx_data);
			if (d->tx_eof) { tx_out.push_back(Frame{cur}); tx_frames++; lens[((int)cur.size()-4)/2]++; }
		}
		d->clk = 1; d->eval();
		d->clk = 0; d->eval();
		if (rx_acc) { rx_pos++; if (rx_pos >= rx_cur.b.size()) rx_busy = false; }
	}
	size_t rx_pos = 0;
	void reset_seq() { dut->reset = 1; for (int i = 0; i < 6; i++) tick(); dut->reset = 0; tick(); }
	void wr_ram(uint16_t a, uint16_t v) { dut->ram_cs = 1; dut->ram_we = 1; dut->ram_uds = 1; dut->ram_lds = 1; dut->ram_addr = a & 0x1fff; dut->ram_din = v; tick(); dut->ram_cs = 0; dut->ram_we = 0; }
	uint16_t rd_ram(uint16_t a) { dut->ram_cs = 1; dut->ram_we = 0; dut->ram_addr = a & 0x1fff; tick(); uint16_t v = dut->ram_dout; dut->ram_cs = 0; tick(); return v; }
	void wr_reg(uint8_t r, uint16_t v) { dut->reg_cs = 1; dut->reg_we = 1; dut->reg_addr = r & 7; dut->reg_din = v; tick(); dut->reg_cs = 0; dut->reg_we = 0; }
	uint16_t rd_reg(uint8_t r) { dut->reg_cs = 1; dut->reg_we = 0; dut->reg_addr = r & 7; dut->eval(); uint16_t v = dut->reg_dout; dut->reg_cs = 0; return v; }

	void init() {
		reset_seq();
		const uint16_t t1[8] = {0x0000,0x000f,0x0003,0x0000,0x1000,0x1000,0x0000,0x0000};
		const uint16_t t2[8] = {0x0000,0x0009,0x0000,0x0000,0x0000,0x0000,0x1000,0x1000};
		for (int i = 0; i < 8; i++) wr_reg(i, t1[i]);
		for (int i = 0; i < 0x2000; i++) wr_ram(i, 0);
		for (int i = 0; i < 8; i++) wr_reg(i, t2[i]);
		if (getenv("F3")) { wr_reg(1, 0x000f); wr_reg(3, 0x0002); wr_reg(1, 0x0009); }
		if (getenv("KICK")) wr_reg(7, (0x1000 + node * 0x100) >> 1);
		// master 0x8996: writes own node mask to 0x480040/0x480042
		wr_ram(0x21, mask & 0xff);
		wr_ram(0x20, mask >> 8);
	}

	// slave 0x1A50 slot builder (one slot per node)
	void build_slot(int slot) {
		uint16_t base = 0x800 + slot * 0x80;          // byte 0x481000 + slot*0x100
		wr_ram(base + 0, slot);
		wr_ram(base + 1, 0x42);
		wr_ram(base + 2, 0x0001);
		// payload words 3..30: put node id marker + a counter so peers can be recognised
		for (int i = 3; i < 31; i++) wr_ram(base + i, (uint16_t)(((slot + 1) << 4) | (i & 0xf)));
		int sum = 0;
		for (int i = 0; i < 31; i++) { uint16_t v = rd_ram(base + i) & 0xff; wr_ram(base + i, v); sum = (sum + v) & 0xff; }
		wr_ram(base + 31, 0x100 | sum);
		ptr[slot] = 0x1000 + slot * 0x100;
		pending |= 1u << slot;
	}

	static uint16_t wrap_rx(uint16_t byte_off) { return (byte_off & 0x1fff) | 0x2000; }

	// slave SCIRQ handler 0x1B28
	void irq_handler() {
		uint16_t st = rd_reg(0);
		if (st & 2) { rx_irqs++; rx_packet(); return; }
		if (!(st & 4)) return;
		tx_irqs++;
		// TX-ready: pick next pending slot round robin
		for (int k = 0; k < 16; k++) {
			int s = (rr + k) & 15;
			if (pending & (1u << s)) {
				pending &= ~(1u << s);
				wr_reg(7, ptr[s] >> 1);
				wr_reg(3, 1);
				wr_reg(5, 0x3f);
				if (pending) { rr = (s + 1) & 15; wr_reg(3, 0); wr_reg(1, rd_reg(1) & 9); }
				else wr_reg(3, 0);
				return;
			}
		}
		wr_reg(1, rd_reg(1) & 0xd);
	}

	void rx_packet() {
		uint16_t rxoff = rd_reg(6);
		uint16_t d1 = wrap_rx(rxoff * 2);
		bool found = false;
		for (int i = 0; i <= 0x20; i++) {
			if (rd_ram(d1 >> 1) & 0x100) { found = true; break; }
			d1 = wrap_rx(d1 - 2);
		}
		if (!found) { ack(); return; }
		d1 = wrap_rx(d1 - 0x40 + 2);
		uint16_t pstart = d1;
		int sum = 0;
		uint16_t w0 = rd_ram(d1 >> 1) & 0xff;
		uint16_t src = w0; sum += w0;
		d1 = wrap_rx(d1 + 2);
		uint16_t w1 = rd_ram(d1 >> 1);
		sum = (sum + w1) & 0xff;
		if ((w1 & 0xff) != 0x42) { reject(src); return; }
		d1 = wrap_rx(d1 + 2);
		uint16_t w2 = rd_ram(d1 >> 1);
		uint16_t hop = ((w2 & 0xff) + 1) & 0xff;
		sum = (sum + hop) & 0xff;
		wr_ram(d1 >> 1, (w2 & 0xff00) | hop);
		last_hop_after_inc = hop;
		if (hop >= 0x10) { reject(src); return; }
		if (mask & (1u << (src & 15)) && src < 16) {
			// own packet returned: 0x1C82
			own_returns++;
			uint16_t v = hop;
			v = (hop >= 2) ? ((v & 0xff00) | ((hop - 2) & 0xff)) : (v & 0xff00);
			wr_ram(0x10, v);
			reject_no_count(src);
			return;
		}
		std::vector<uint16_t> pay;
		for (int i = 0; i < 28; i++) {
			d1 = wrap_rx(d1 + 2);
			uint16_t w = rd_ram(d1 >> 1);
			pay.push_back(w);
			sum = (sum + w) & 0xff;
		}
		d1 = wrap_rx(d1 + 2);
		uint16_t ck = rd_ram(d1 >> 1);
		uint16_t ck2 = (((ck & 0xff) + 1) & 0xff) | 0x100;
		wr_ram(d1 >> 1, ck2);
		if ((ck2 & 0xff) != sum) { reject(src); return; }
		peer_ok++;
		uint16_t slot_byte = 0x1000 + ((src & 15) << 8);
		for (int i = 0; i < 28; i++) wr_ram((slot_byte + 6) / 2 + i, pay[i]);
		wr_ram(slot_byte / 2, rd_ram(slot_byte / 2) + 1);
		ptr[src & 15] = pstart;
		pending |= 1u << (src & 15);
		seen |= 1u << (src & 15);
		ack();
	}
	void reject(uint16_t src) { rejected++; reject_no_count(src); }
	void reject_no_count(uint16_t src) {
		seen &= ~(1u << (src & 15));
		pending &= ~(1u << (src & 15));
		ack();
	}
	void ack() { wr_reg(0, 0); wr_reg(1, rd_reg(1) & 9); }

	// master 0x8996 view
	uint16_t master_seen_bitmap() {
		uint16_t hi = rd_ram(0x11) & 0xff, lo = rd_ram(0x12) & 0xff;
		return (hi << 8) | lo;
	}
	int master_num_nodes() { uint16_t b = master_seen_bitmap(); int n = 0; for (int i = 0; i < 16; i++) if (b & (1 << i)) n++; return n; }
	uint16_t master_480020() { return rd_ram(0x10) & 0xff; }
	void periodic() {
		// slave 0x1A6A every 16 calls: publish seen bitmap to 0x480022/24 and clear
		uint16_t s = seen; seen = 0;
		wr_ram(0x12, s & 0xff);
		wr_ram(0x11, s >> 8);
		for (int slot = 0; slot < 16; slot++) if (mask & (1u << slot)) build_slot(slot);
		if (pending) wr_reg(1, rd_reg(1) & 0xb);
	}
};

// dirtfox-netd virtual ring model for N cabinets
struct Net {
	std::vector<Cab*> c;
	void step_net() {
		for (size_t i = 0; i < c.size(); i++) {
			while (!c[i]->tx_out.empty()) {
				Frame f = c[i]->tx_out.front(); c[i]->tx_out.pop_front();
				for (size_t j = 0; j < c.size(); j++) if (j != i) c[j]->rx_in.push_back(f);
				Frame e = f; e.b[3] = (uint8_t)c.size();   // self-echo, hops = 1 + peers
				c[i]->rx_in.push_back(e);
			}
		}
	}
};

int main(int argc, char** argv) {
	Verilated::commandArgs(argc, argv);
	Cab c1(1, 0), c2(2, 1);
	c1.init(); c2.init();
	Net net; net.c = {&c1, &c2};
	Cab* cs[2] = {&c1, &c2};
	// run ~ many ticks; periodic builder every 4000 ticks; irq polling
	for (int t = 0; t < 400000; t++) {
		for (auto c : cs) c->tick();
		net.step_net();
		if (t % 3000 == 2999) for (auto c : cs) c->periodic();
		if (t % 50 == 0) for (auto c : cs) {
			uint16_t st = c->rd_reg(0);
			if (st == 6) c->irq_handler();
		}
		if (t % 3000 == 1500) for (auto c : cs) {
			// master samples the published bitmap
		}
	}
	for (auto c : cs) {
		std::printf("  regs:"); for (int q=0;q<8;q++) std::printf(" %04x", c->rd_reg(q)); std::printf(" w31=%04x\n", c->rd_ram(0x81f));
		std::printf("cab%d: tx_frames=%llu rx_irqs=%d tx_irqs=%d own_returns=%d peer_ok=%d rejected=%d last_hop_inc=%u 0x480020=%u seen_bitmap=%04x num_nodes=%d\n",
			c->cab, (unsigned long long)c->tx_frames, c->rx_irqs, c->tx_irqs, c->own_returns, c->peer_ok, c->rejected,
			c->last_hop_after_inc, c->master_480020(), c->master_seen_bitmap(), c->master_num_nodes());
		std::printf("   tx word lengths:"); for (auto& kv : c->lens) std::printf(" %dw:%d", kv.first, kv.second); std::printf("\n");
		std::printf("   RX words 0..3:"); for (int i=0;i<4;i++) std::printf(" %04x", c->rd_ram(0x1000+i)); std::printf("  | RX words 128..131:"); for (int i=128;i<132;i++) std::printf(" %04x", c->rd_ram(0x1000+i)); std::printf("  | RX words 192..195:"); for (int i=192;i<196;i++) std::printf(" %04x", c->rd_ram(0x1000+i)); std::printf("\n");
		std::printf("   RX RAM 0x1000..:");
		for (int i = 0; i < 8; i++) std::printf(" %04x", c->rd_ram(0x1000 + i));
		std::printf("\n   slot1 @0x880..:");
		for (int i = 0; i < 8; i++) std::printf(" %04x", c->rd_ram(0x880 + i));
		std::printf("\n   slot0 @0x800..:");
		for (int i = 0; i < 8; i++) std::printf(" %04x", c->rd_ram(0x800 + i));
		std::printf("\n");
	}
	if (getenv("EXPECT2")) {
		CHECK(c1.master_480020() == 1, "cab1 0x480020 expected 1 (2 cabinets), got %u", c1.master_480020());
		CHECK(c2.master_480020() == 1, "cab2 0x480020 expected 1 (2 cabinets), got %u", c2.master_480020());
	}
	CHECK(c1.peer_ok > 0, "cab1 accepted no peer packets");
	CHECK(c2.peer_ok > 0, "cab2 accepted no peer packets");
	std::printf("TB_DIRTFOX SUMMARY: PASS=%d FAIL=%d\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}

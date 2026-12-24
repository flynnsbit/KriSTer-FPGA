#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <vector>
#include <deque>
#include <functional>
#include <cassert>
#include "Vtb_c139_3cab_lan.h"
#include "verilated.h"

static Vtb_c139_3cab_lan *dut;
static std::function<void()> g_on_tick;

static void tick() {
	if (g_on_tick) g_on_tick();
	dut->clk = 0; dut->eval();
	dut->clk = 1; dut->eval();
}

static void axi_write(uint8_t addr, uint32_t data) {
	dut->s_axi_awaddr  = addr;
	dut->s_axi_awvalid = 1;
	dut->s_axi_wdata   = data;
	dut->s_axi_wstrb   = 0xF;
	dut->s_axi_wvalid  = 1;
	dut->s_axi_bready  = 1;
	bool aw_done = false, w_done = false;
	for (int i = 0; i < 20; i++) {
		tick();
		if (dut->s_axi_awready) { dut->s_axi_awvalid = 0; aw_done = true; }
		if (dut->s_axi_wready)  { dut->s_axi_wvalid  = 0; w_done  = true; }
		if (aw_done && w_done && dut->s_axi_bvalid) {
			tick();
			dut->s_axi_bready = 0;
			return;
		}
	}
	fprintf(stderr, "AXI write timeout addr=0x%02x\n", addr);
	exit(1);
}

static uint32_t axi_read(uint8_t addr) {
	dut->s_axi_araddr  = addr;
	dut->s_axi_arvalid = 1;
	dut->s_axi_rready  = 1;
	for (int i = 0; i < 20; i++) {
		tick();
		if (dut->s_axi_arready) dut->s_axi_arvalid = 0;
		if (dut->s_axi_rvalid) {
			uint32_t v = dut->s_axi_rdata;
			tick();
			dut->s_axi_rready = 0;
			return v;
		}
	}
	fprintf(stderr, "AXI read timeout addr=0x%02x\n", addr);
	exit(1);
}

static void cab_ram_wr(int cab, uint16_t addr, uint16_t val) {
	if (cab == 0) { dut->c0_ram_cs = 1; dut->c0_ram_we = 1; dut->c0_ram_addr = addr; dut->c0_ram_din = val; }
	if (cab == 1) { dut->c1_ram_cs = 1; dut->c1_ram_we = 1; dut->c1_ram_addr = addr; dut->c1_ram_din = val; }
	if (cab == 2) { dut->c2_ram_cs = 1; dut->c2_ram_we = 1; dut->c2_ram_addr = addr; dut->c2_ram_din = val; }
	tick();
	dut->c0_ram_cs = dut->c0_ram_we = 0;
	dut->c1_ram_cs = dut->c1_ram_we = 0;
	dut->c2_ram_cs = dut->c2_ram_we = 0;
}

static uint16_t cab_ram_rd(int cab, uint16_t addr) {
	if (cab == 0) { dut->c0_ram_cs = 1; dut->c0_ram_we = 0; dut->c0_ram_addr = addr; }
	if (cab == 1) { dut->c1_ram_cs = 1; dut->c1_ram_we = 0; dut->c1_ram_addr = addr; }
	if (cab == 2) { dut->c2_ram_cs = 1; dut->c2_ram_we = 0; dut->c2_ram_addr = addr; }
	tick();
	uint16_t v = (cab == 0) ? dut->c0_ram_dout : (cab == 1 ? dut->c1_ram_dout : dut->c2_ram_dout);
	dut->c0_ram_cs = dut->c1_ram_cs = dut->c2_ram_cs = 0;
	return v;
}

static void cab_reg_wr(int cab, uint8_t addr, uint16_t val) {
	if (cab == 0) { dut->c0_reg_cs = 1; dut->c0_reg_we = 1; dut->c0_reg_addr = addr; dut->c0_reg_din = val; }
	if (cab == 1) { dut->c1_reg_cs = 1; dut->c1_reg_we = 1; dut->c1_reg_addr = addr; dut->c1_reg_din = val; }
	if (cab == 2) { dut->c2_reg_cs = 1; dut->c2_reg_we = 1; dut->c2_reg_addr = addr; dut->c2_reg_din = val; }
	tick();
	dut->c0_reg_cs = dut->c0_reg_we = 0;
	dut->c1_reg_cs = dut->c1_reg_we = 0;
	dut->c2_reg_cs = dut->c2_reg_we = 0;
}

static uint16_t cab_reg_rd(int cab, uint8_t addr) {
	if (cab == 0) { dut->c0_reg_cs = 1; dut->c0_reg_we = 0; dut->c0_reg_addr = addr; }
	if (cab == 1) { dut->c1_reg_cs = 1; dut->c1_reg_we = 0; dut->c1_reg_addr = addr; }
	if (cab == 2) { dut->c2_reg_cs = 1; dut->c2_reg_we = 0; dut->c2_reg_addr = addr; }
	tick();
	uint16_t v = (cab == 0) ? dut->c0_reg_dout : (cab == 1 ? dut->c1_reg_dout : dut->c2_reg_dout);
	dut->c0_reg_cs = dut->c1_reg_cs = dut->c2_reg_cs = 0;
	return v;
}

static void cab_setup_tx(int cab, uint8_t sig) {
	cab_reg_wr(cab, 0, 0x0000);
	cab_reg_wr(cab, 6, 0x0000);
	cab_reg_wr(cab, 4, 0x0000);
	cab_reg_wr(cab, 7, 0x0000);
	for (int w = 0; w < 32; w++) {
		uint16_t val = (uint16_t)(sig & 0xFF);
		if (w == 2) val = 0x0000;
		if (w == 31) val |= 0x0100;
		cab_ram_wr(cab, (uint16_t)w, val);
	}
	cab_reg_wr(cab, 1, 0x0009);
}

struct RxReport {
	int count = 0;
	bool saw_sig[3] = {false, false, false};
	int self_hops = -1;
};

static void check_cab_rx(int cab, uint8_t my_sig, RxReport &rep) {
	uint16_t st = cab_reg_rd(cab, 0);
	if (st == 0x0006) {
		uint16_t rxoff = cab_reg_rd(cab, 6) & 0x0FFF;
		uint16_t base = (uint16_t)((rxoff - 32) & 0x0FFF);
		uint16_t w0 = cab_ram_rd(cab, 0x1000 | base);
		uint16_t w2 = cab_ram_rd(cab, 0x1000 | ((base + 2) & 0x0FFF));
		uint8_t s = (uint8_t)(w0 & 0xFF);
		if (s == 0xA1) rep.saw_sig[0] = true;
		if (s == 0xA2) rep.saw_sig[1] = true;
		if (s == 0xA3) rep.saw_sig[2] = true;
		if (s == my_sig) rep.self_hops = (int)(w2 & 0xFF);
		rep.count++;
		cab_reg_wr(cab, 0, 0x0000);
	}
}

static void reset_dut() {
	g_on_tick = nullptr;
	dut->rst = 1;
	dut->s_axi_awvalid = dut->s_axi_wvalid = dut->s_axi_bready = 0;
	dut->s_axi_arvalid = dut->s_axi_rready = 0;
	dut->c0_ram_cs = dut->c0_reg_cs = dut->c1_ram_cs = dut->c1_reg_cs = 0;
	dut->c2_ram_cs = dut->c2_reg_cs = 0;
	dut->c2_link_up = 0; dut->c2_vring = 0;
	dut->c2_tx_ready = 1; dut->c2_rx_valid = 0;
	for (int i = 0; i < 10; i++) tick();
	dut->rst = 0;
	for (int i = 0; i < 5; i++) tick();
}

int main(int argc, char **argv) {
	setvbuf(stdout, NULL, _IONBF, 0);
	Verilated::commandArgs(argc, argv);
	dut = new Vtb_c139_3cab_lan;

	// =========================================================================
	// TEST A: lan_mode = 0 (closed 2-cab internal ring)
	// =========================================================================
	reset_dut();
	axi_write(0x30, 0x00);
	axi_write(0x00, 0x08);
	cab_setup_tx(0, 0xA1);
	cab_setup_tx(1, 0xA2);

	RxReport r0a, r1a;
	for (int cyc = 0; cyc < 30000; cyc++) {
		tick();
		if ((cyc & 31) == 0) {
			check_cab_rx(0, 0xA1, r0a);
			check_cab_rx(1, 0xA2, r1a);
		}
		if (r0a.saw_sig[0] && r0a.saw_sig[1] && r1a.saw_sig[0] && r1a.saw_sig[1]) break;
	}
	uint32_t st_a = axi_read(0x34);
	printf("[TEST A lan_mode=0] cab0(s0=%d,s1=%d,hops=%d) cab1(s0=%d,s1=%d,hops=%d) tx_cnt=%u\n",
	       r0a.saw_sig[0], r0a.saw_sig[1], r0a.self_hops,
	       r1a.saw_sig[0], r1a.saw_sig[1], r1a.self_hops, st_a & 0x3FF);
	assert(r0a.saw_sig[0] && r0a.saw_sig[1] && r0a.self_hops == 2);
	assert(r1a.saw_sig[0] && r1a.saw_sig[1] && r1a.self_hops == 2);
	assert((st_a & 0x3FF) == 0);

	// =========================================================================
	// TEST B: lan_mode = 1, HW Ring (Cab 0 -> Cab 1 -> TX FIFO -> Cab 2 -> RX FIFO -> Cab 0)
	// =========================================================================
	reset_dut();
	axi_write(0x30, 0x07);
	axi_write(0x00, 0x08);
	dut->c2_link_up = 1;
	dut->c2_vring   = 0;

	cab_setup_tx(0, 0xA1);
	cab_setup_tx(1, 0xA2);
	cab_setup_tx(2, 0xA3);

	struct Beat { uint8_t data; bool sof; bool eof; };
	std::deque<Beat> kv_to_mister;
	std::deque<Beat> mister_to_kv;
	bool verified_non_destructive_peek = false;
	RxReport r0b, r1b, r2b;

	g_on_tick = [&]() {
		dut->c2_tx_ready = 1;
		if (dut->c2_tx_valid) {
			mister_to_kv.push_back({dut->c2_tx_data, (bool)dut->c2_tx_sof, (bool)dut->c2_tx_eof});
		}
		if (!kv_to_mister.empty()) {
			auto b = kv_to_mister.front();
			dut->c2_rx_valid = 1;
			dut->c2_rx_data  = b.data;
			dut->c2_rx_sof   = b.sof;
			dut->c2_rx_eof   = b.eof;
			if (dut->c2_rx_ready) kv_to_mister.pop_front();
		} else {
			dut->c2_rx_valid = 0;
		}
	};

	for (int cyc = 0; cyc < 50000; cyc++) {
		tick();
		if ((cyc & 15) == 0) {
			for (int k = 0; k < 8; k++) {
				uint32_t pk = axi_read(0x38);
				if (!(pk & 0x8000u)) break;
				if (!verified_non_destructive_peek) {
					uint32_t pk2 = axi_read(0x38);
					assert(pk == pk2);
					verified_non_destructive_peek = true;
				}
				kv_to_mister.push_back({(uint8_t)(pk & 0xFF), (bool)((pk >> 8) & 1), (bool)((pk >> 9) & 1)});
				axi_write(0x3C, 1);
			}
			while (!mister_to_kv.empty()) {
				uint32_t st = axi_read(0x34);
				if (st & (1u << 27)) break;
				auto b = mister_to_kv.front();
				mister_to_kv.pop_front();
				axi_write(0x40, (uint32_t)b.data | ((uint32_t)b.sof << 8) | ((uint32_t)b.eof << 9));
			}
			check_cab_rx(0, 0xA1, r0b);
			check_cab_rx(1, 0xA2, r1b);
			check_cab_rx(2, 0xA3, r2b);
		}
		if (r0b.saw_sig[0] && r0b.saw_sig[1] && r0b.saw_sig[2] &&
		    r1b.saw_sig[0] && r1b.saw_sig[1] && r1b.saw_sig[2] &&
		    r2b.saw_sig[0] && r2b.saw_sig[1] && r2b.saw_sig[2]) break;
	}
	uint32_t cnt_b = axi_read(0x44);
	printf("[TEST B lan_mode=1 HW Ring] cab0(s=%d%d%d,hops=%d) cab1(s=%d%d%d,hops=%d) cab2(s=%d%d%d,hops=%d) ovf/udf=(%u,%u,%u) tx_fr=%u peek_nd=%d\n",
	       r0b.saw_sig[0], r0b.saw_sig[1], r0b.saw_sig[2], r0b.self_hops,
	       r1b.saw_sig[0], r1b.saw_sig[1], r1b.saw_sig[2], r1b.self_hops,
	       r2b.saw_sig[0], r2b.saw_sig[1], r2b.saw_sig[2], r2b.self_hops,
	       cnt_b & 0xFF, (cnt_b >> 8) & 0xFF, (cnt_b >> 16) & 0xFF, (cnt_b >> 24) & 0xFF,
	       verified_non_destructive_peek);
	assert(verified_non_destructive_peek);
	assert(r0b.saw_sig[0] && r0b.saw_sig[1] && r0b.saw_sig[2] && r0b.self_hops == 3);
	assert(r1b.saw_sig[0] && r1b.saw_sig[1] && r1b.saw_sig[2] && r1b.self_hops == 3);
	assert(r2b.saw_sig[0] && r2b.saw_sig[1] && r2b.saw_sig[2] && r2b.self_hops == 3);
	assert((cnt_b & 0x00FFFFFFu) == 0);
	assert(((cnt_b >> 24) & 0xFF) >= 3);

	// =========================================================================
	// TEST C: lan_mode = 1, Virtual Ring / Internet Mesh (MiSTer c139_vring=1 + dirtfox-netd)
	// =========================================================================
	reset_dut();
	axi_write(0x30, 0x07);
	axi_write(0x00, 0x08);
	dut->c2_link_up = 1;
	dut->c2_vring   = 1;

	cab_setup_tx(0, 0xA1);
	cab_setup_tx(1, 0xA2);
	cab_setup_tx(2, 0xA3);

	kv_to_mister.clear();
	std::vector<uint8_t> kv_tx_frame, m_tx_frame;
	std::deque<Beat> kv_rx_q;
	RxReport r0c, r1c, r2c;

	g_on_tick = [&]() {
		dut->c2_tx_ready = 1;
		if (dut->c2_tx_valid) {
			if (dut->c2_tx_sof) m_tx_frame.clear();
			m_tx_frame.push_back(dut->c2_tx_data);
			if (dut->c2_tx_eof && m_tx_frame.size() >= 4) {
				for (size_t i = 0; i < m_tx_frame.size(); i++)
					kv_rx_q.push_back({m_tx_frame[i], i == 0, i + 1 == m_tx_frame.size()});
				std::vector<uint8_t> echo = m_tx_frame;
				echo[3] = 3; // 1 + 2 active KV260 peers (cab_id=1, cab_id=2)
				for (size_t i = 0; i < echo.size(); i++)
					kv_to_mister.push_back({echo[i], i == 0, i + 1 == echo.size()});
				m_tx_frame.clear();
			}
		}
		if (!kv_to_mister.empty()) {
			auto b = kv_to_mister.front();
			dut->c2_rx_valid = 1;
			dut->c2_rx_data  = b.data;
			dut->c2_rx_sof   = b.sof;
			dut->c2_rx_eof   = b.eof;
			if (dut->c2_rx_ready) kv_to_mister.pop_front();
		} else {
			dut->c2_rx_valid = 0;
		}
	};

	for (int cyc = 0; cyc < 50000; cyc++) {
		tick();
		if ((cyc & 15) == 0) {
			for (int k = 0; k < 8; k++) {
				uint32_t pk = axi_read(0x38);
				if (!(pk & 0x8000u)) break;
				uint8_t d = (uint8_t)(pk & 0xFF);
				bool sof = (pk >> 8) & 1;
				bool eof = (pk >> 9) & 1;
				axi_write(0x3C, 1);
				if (sof) kv_tx_frame.clear();
				kv_tx_frame.push_back(d);
				if (eof && kv_tx_frame.size() >= 4) {
					uint8_t origin = kv_tx_frame[0];
					if (origin == 1 || origin == 2) {
						for (size_t i = 0; i < kv_tx_frame.size(); i++)
							kv_to_mister.push_back({kv_tx_frame[i], i == 0, i + 1 == kv_tx_frame.size()});
						std::vector<uint8_t> echo = kv_tx_frame;
						echo[3] = (uint8_t)(kv_tx_frame[3] + 1); // frame[3] + active_peers (1)
						for (size_t i = 0; i < echo.size(); i++)
							kv_rx_q.push_back({echo[i], i == 0, i + 1 == echo.size()});
					}
					kv_tx_frame.clear();
				}
			}
			while (!kv_rx_q.empty()) {
				uint32_t st = axi_read(0x34);
				if (st & (1u << 27)) break;
				auto b = kv_rx_q.front();
				kv_rx_q.pop_front();
				axi_write(0x40, (uint32_t)b.data | ((uint32_t)b.sof << 8) | ((uint32_t)b.eof << 9));
			}
			check_cab_rx(0, 0xA1, r0c);
			check_cab_rx(1, 0xA2, r1c);
			check_cab_rx(2, 0xA3, r2c);
		}
		if (r0c.saw_sig[0] && r0c.saw_sig[1] && r0c.saw_sig[2] &&
		    r1c.saw_sig[0] && r1c.saw_sig[1] && r1c.saw_sig[2] &&
		    r2c.saw_sig[0] && r2c.saw_sig[1] && r2c.saw_sig[2]) break;
	}
	uint32_t cnt_c = axi_read(0x44);
	printf("[TEST C lan_mode=1 V-Ring]  cab0(s=%d%d%d,hops=%d) cab1(s=%d%d%d,hops=%d) cab2(s=%d%d%d,hops=%d) ovf/udf=(%u,%u,%u) tx_fr=%u\n",
	       r0c.saw_sig[0], r0c.saw_sig[1], r0c.saw_sig[2], r0c.self_hops,
	       r1c.saw_sig[0], r1c.saw_sig[1], r1c.saw_sig[2], r1c.self_hops,
	       r2c.saw_sig[0], r2c.saw_sig[1], r2c.saw_sig[2], r2c.self_hops,
	       cnt_c & 0xFF, (cnt_c >> 8) & 0xFF, (cnt_c >> 16) & 0xFF, (cnt_c >> 24) & 0xFF);
	assert(r0c.saw_sig[0] && r0c.saw_sig[1] && r0c.saw_sig[2] && r0c.self_hops == 3);
	assert(r1c.saw_sig[0] && r1c.saw_sig[1] && r1c.saw_sig[2] && r1c.self_hops == 3);
	assert(r2c.saw_sig[0] && r2c.saw_sig[1] && r2c.saw_sig[2] && r2c.self_hops == 3);
	assert((cnt_c & 0x00FFFFFFu) == 0);

	printf("ALL 3 TESTS PASSED!\n");
	delete dut;
	return 0;
}

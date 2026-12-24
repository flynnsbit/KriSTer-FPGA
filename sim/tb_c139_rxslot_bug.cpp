#include <cstdio>
#include <cstdint>
#include <vector>
#include "Vtb_c139_top.h"
#include "verilated.h"

struct Node {
    Vtb_c139_top dut;
    uint8_t id;
    std::vector<uint8_t> cur;
    std::vector<std::vector<uint8_t>> frames;
    void tick() {
        dut.clk = 0; dut.eval();
        dut.clk = 1; dut.eval();
        if (dut.tx_valid && dut.tx_ready) {
            if (dut.tx_sof) cur.clear();
            cur.push_back(dut.tx_data);
            if (dut.tx_eof) { frames.push_back(cur); cur.clear(); }
        }
    }
    void wr_reg(uint8_t a, uint16_t v) {
        dut.reg_cs = 1; dut.reg_we = 1; dut.reg_addr = a; dut.reg_din = v;
        tick(); dut.reg_cs = 0; dut.reg_we = 0;
    }
    void wr_ram(uint16_t a, uint16_t v) {
        dut.ram_cs = 1; dut.ram_we = 1; dut.ram_uds = 1; dut.ram_lds = 1;
        dut.ram_addr = a & 0x1fff; dut.ram_din = v;
        tick(); dut.ram_cs = 0; dut.ram_we = 0;
    }
    void init(uint8_t link_id) {
        id = link_id;
        dut.reset = 1; dut.link_up = 1; dut.virtual_ring = 0; dut.link_id = link_id;
        dut.tx_ready = 1; dut.rx_valid = 0; dut.ss_on = 0;
        for (int i = 0; i < 4; i++) tick();
        dut.reset = 0;
        // Exact Dirt Fox init table from slave_1980.txt (0019ce..0019ec):
        // Table 1: REG_1=0x000F, REG_3=0x0003 (sets reg_f3_byte=1!)
        wr_reg(1, 0x000f); wr_reg(3, 0x0003);
        // Table 2: REG_1=0x0009, REG_6=0x1000, REG_7=0x1000
        wr_reg(1, 0x0009); wr_reg(6, 0x1000); wr_reg(7, 0x1000);
    }
    void write_pkt(int car_id) {
        uint16_t base = 0x800 + car_id * 0x80; // 0x880 for Car 1, 0x900 for Car 2, 0x980 for Car 3
        uint8_t sum = 0;
        wr_ram(base + 0, car_id); sum += car_id;
        wr_ram(base + 1, 0x42);   sum += 0x42;
        wr_ram(base + 2, 0x01);   sum += 0x01;
        for (int i = 3; i < 31; i++) { wr_ram(base + i, i); sum += i; }
        wr_ram(base + 31, 0x0100 | sum);
    }
};

int main() {
    int fails = 0;
    for (int car = 1; car <= 3; car++) {
        Node n;
        n.init(car);
        // Simulate peer RX freshness counters (0x0100..0x01FF) in all earlier slots!
        for (int p = 1; p < car; p++) {
            uint16_t pbase = 0x800 + p * 0x80;
            n.wr_ram(pbase + 0, 0x0100 + p * 0x37); // bit 8 = 1!
            for (int i = 3; i < 31; i++) n.wr_ram(pbase + i, 0x00aa);
        }
        n.write_pkt(car);
        for (int t = 0; t < 200000; t++) n.tick();
        if (n.frames.empty()) {
            std::printf("FAIL car=%d: 0 frames sent!\n", car);
            fails++;
            continue;
        }
        auto &f = n.frames[0];
        int words = f[1] | ((f[2] & 0x0f) << 8);
        uint8_t w0 = f.size() >= 6 ? f[4] : 0xff;
        uint8_t w1 = f.size() >= 8 ? f[6] : 0xff;
        std::printf("car=%d: frames=%zu len=%zu words=%d w0=%02x w1=%02x\n",
                    car, n.frames.size(), f.size(), words, w0, w1);
        if (words != 32 || f.size() != 68 || w0 != car || w1 != 0x42) {
            std::printf("FAIL car=%d: expected 32 words (68B) starting %02x 42!\n", car, car);
            fails++;
        }
    }
    std::printf(fails == 0 ? "ALL RX-SLOT REGRESSION TESTS PASSED!\n" : "FAILED (%d)\n", fails);
    return fails ? 1 : 0;
}


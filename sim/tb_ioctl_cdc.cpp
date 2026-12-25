#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>
#include "Vtb_ioctl_cdc_top.h"
#include "verilated.h"

struct Sim {
    Vtb_ioctl_cdc_top *dut;
    double t_ns = 0.0;
    double next_axi = 10.0;
    double half_core = 20.345;
    double next_core = 13.7;
    std::vector<uint8_t> rx_mem;
    std::vector<int> rx_hits;
    int rx_writes = 0;
    int wide_mode = 0;
    uint32_t core_cyc = 0;

    // Step one full clk_axi cycle (posedge + negedge), advancing clk_core asynchronously
    void step_axi_cycle() {
        int pos_seen = 0;
        while (true) {
            if (next_core < next_axi) {
                t_ns = next_core;
                next_core += half_core;
                dut->clk_core ^= 1;
                if (dut->clk_core) {
                    core_cyc++;
                    dut->core_wait = ((core_cyc % 11) == 0 || (core_cyc % 11) == 1) ? 1 : 0;
                }
                dut->eval();
                if (dut->clk_core && dut->core_wr && dut->core_dl) {
                    rx_writes++;
                    uint32_t a = dut->core_addr;
                    if (!wide_mode) {
                        if (a < rx_mem.size()) {
                            rx_mem[a] = (uint8_t)(dut->core_dout & 0xFF);
                            rx_hits[a]++;
                        }
                    } else {
                        if (a + 1 < rx_mem.size()) {
                            rx_mem[a]     = (uint8_t)(dut->core_dout & 0xFF);
                            rx_mem[a + 1] = (uint8_t)((dut->core_dout >> 8) & 0xFF);
                            rx_hits[a]++;
                            rx_hits[a + 1]++;
                        }
                    }
                }
            } else {
                t_ns = next_axi;
                next_axi += 10.0;
                dut->clk_axi ^= 1;
                dut->eval();
                if (dut->clk_axi) pos_seen = 1;
                else if (pos_seen) return; // stopped cleanly at negedge clk_axi
            }
        }
    }

    void axi_write(uint16_t addr, uint32_t data) {
        dut->s_axi_awaddr  = addr;
        dut->s_axi_awvalid = 1;
        dut->s_axi_wdata   = data;
        dut->s_axi_wstrb   = 0xF;
        dut->s_axi_wvalid  = 1;
        dut->s_axi_bready  = 1;
        dut->eval();
        for (int i = 0; i < 1000; i++) {
            step_axi_cycle();
            if (dut->s_axi_awready) dut->s_axi_awvalid = 0;
            if (dut->s_axi_wready)  dut->s_axi_wvalid  = 0;
            if (dut->s_axi_bvalid) {
                step_axi_cycle();
                dut->s_axi_awvalid = 0;
                dut->s_axi_wvalid  = 0;
                dut->s_axi_bready  = 0;
                dut->eval();
                return;
            }
        }
        std::fprintf(stderr, "AXI write timeout @ 0x%x\n", addr);
        std::exit(2);
    }

    uint32_t axi_read(uint16_t addr) {
        dut->s_axi_araddr  = addr;
        dut->s_axi_arvalid = 1;
        dut->s_axi_rready  = 1;
        dut->eval();
        for (int i = 0; i < 1000; i++) {
            step_axi_cycle();
            dut->s_axi_arvalid = 0;
            if (dut->s_axi_rvalid) {
                uint32_t v = dut->s_axi_rdata;
                step_axi_cycle();
                dut->s_axi_rready = 0;
                dut->eval();
                return v;
            }
        }
        std::fprintf(stderr, "AXI read timeout @ 0x%x\n", addr);
        std::exit(2);
    }

    void wait_ioctl_ready() {
        for (int i = 0; i < 2000; i++) {
            if ((axi_read(0x02C) & 3u) == 0u) return;
        }
        std::fprintf(stderr, "IOCTL_WAIT/busy timeout!\n");
        std::exit(3);
    }

    bool run_case(double freq_mhz, int wide) {
        const size_t N = 4096;
        wide_mode = wide;
        half_core = 500.0 / freq_mhz;
        next_core = t_ns + half_core * 0.73;
        rx_mem.assign(N, 0xEE);
        rx_hits.assign(N, 0);
        rx_writes = 0;

        dut->s_axi_awvalid = 0; dut->s_axi_wvalid = 0; dut->s_axi_bready = 0;
        dut->s_axi_arvalid = 0; dut->s_axi_rready = 0;
        dut->wide_sel = wide;
        dut->core_wait = 0;
        dut->rst_axi = 1;
        for (int i = 0; i < 10; i++) step_axi_cycle();
        dut->rst_axi = 0;
        for (int i = 0; i < 10; i++) step_axi_cycle();

        if (dut->core_sdram_sz != 0x8002) {
            std::fprintf(stderr, "FAIL: sdram_sz=0x%04x expected 0x8002\n", dut->core_sdram_sz);
            return false;
        }

        std::vector<uint8_t> tx(N);
        for (size_t i = 0; i < N; i++) tx[i] = (uint8_t)((i * 37u + 13u + wide * 91u) & 0xFFu);

        axi_write(0x024, 0u);
        axi_write(0x020, (0u << 8) | (wide ? 2u : 0u) | 1u);
        for (int i = 0; i < 6; i++) step_axi_cycle();

        if (!wide) {
            for (size_t i = 0; i < N; i++) {
                wait_ioctl_ready();
                axi_write(0x028, tx[i]);
            }
        } else {
            for (size_t i = 0; i < N; i += 2) {
                wait_ioctl_ready();
                uint16_t w = (uint16_t)tx[i] | ((uint16_t)tx[i + 1] << 8);
                axi_write(0x028, w);
            }
        }
        wait_ioctl_ready();
        axi_write(0x020, (0u << 8) | (wide ? 2u : 0u) | 0u);
        for (int i = 0; i < 6; i++) step_axi_cycle();

        int errs = 0;
        for (size_t i = 0; i < N; i++) {
            if (rx_mem[i] != tx[i] || rx_hits[i] != 1) {
                if (errs < 5)
                    std::fprintf(stderr, "MISMATCH @ %.3f MHz wide=%d byte[%zu]: got=0x%02x exp=0x%02x hits=%d\n",
                                 freq_mhz, wide, i, rx_mem[i], tx[i], rx_hits[i]);
                errs++;
            }
        }
        std::printf("PASS=%d  freq=%7.3f MHz  wide=%d  writes=%4d  errs=%d  sdram_sz=0x%04x\n",
                    errs == 0 ? 1 : 0, freq_mhz, wide, rx_writes, errs, dut->core_sdram_sz);
        return errs == 0;
    }
};

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    auto *dut = new Vtb_ioctl_cdc_top;
    dut->clk_axi = 0;
    dut->clk_core = 0;
    Sim sim;
    sim.dut = dut;

    const double freqs[4] = {24.576, 48.65, 49.152, 85.9};
    bool all_ok = true;
    for (int f = 0; f < 4; f++) {
        all_ok &= sim.run_case(freqs[f], 0);
        all_ok &= sim.run_case(freqs[f], 1);
    }
    delete dut;
    return all_ok ? 0 : 1;
}

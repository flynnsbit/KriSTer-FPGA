#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cassert>
#include "Vtb_latency_meter.h"
#include "verilated.h"

static void tick(Vtb_latency_meter *d) {
    d->clk_sys = 1; d->clk_dp = 1; d->eval();
    d->clk_sys = 0; d->clk_dp = 0; d->eval();
}

static void pulse_vsync(Vtb_latency_meter *d) {
    d->dp_vsync = 1; tick(d);
    d->dp_vsync = 0;
    for (int i = 0; i < 40; i++) tick(d); // let 3-FF CDC + 32-cycle serial divider finish
}

static void run_sample(Vtb_latency_meter *d, uint16_t btn_mask, int target_us) {
    d->input_bits = btn_mask;
    tick(d);
    assert(d->armed == 1);
    // Account for 3-cycle CDC delay from dp_vsync to vsync_pulse
    int wait_cycles = target_us * 10 - 3;
    if (wait_cycles < 0) wait_cycles = 0;
    for (int i = 0; i < wait_cycles; i++) tick(d);
    d->input_bits = 0;
    pulse_vsync(d);
    assert(d->armed == 0);
}

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    auto *d = new Vtb_latency_meter;

    d->rst_sys = 1; d->rst_dp = 1;
    d->input_bits = 0; d->clear_stats = 0; d->dp_vsync = 0;
    for (int i = 0; i < 4; i++) tick(d);
    d->rst_sys = 0; d->rst_dp = 0;
    for (int i = 0; i < 4; i++) tick(d);

    assert(d->sample_count == 0 && d->last_latency_us == 0 && d->armed == 0);

    // Sample 1: 100 us
    run_sample(d, 0x0010, 100);
    assert(d->sample_count == 1);
    assert(d->last_latency_us == 100);
    assert(d->min_latency_us  == 100);
    assert(d->max_latency_us  == 100);
    assert(d->avg_latency_us  == 100);

    // Sample 2: 300 us -> min=100, max=300, avg=200
    run_sample(d, 0x0020, 300);
    assert(d->sample_count == 2);
    assert(d->last_latency_us == 300);
    assert(d->min_latency_us  == 100);
    assert(d->max_latency_us  == 300);
    assert(d->avg_latency_us  == 200);

    // Sample 3: 50 us -> min=50, max=300, avg=(100+300+50)/3 = 150
    run_sample(d, 0x0001, 50);
    assert(d->sample_count == 3);
    assert(d->last_latency_us == 50);
    assert(d->min_latency_us  == 50);
    assert(d->max_latency_us  == 300);
    assert(d->avg_latency_us  == 150);

    // Rollover safety: arm and run >66000 us without VSync -> must clamp at 65535
    d->input_bits = 0x0004;
    tick(d);
    d->input_bits = 0;
    for (int i = 0; i < 66000 * 10; i++) tick(d);
    pulse_vsync(d);
    assert(d->sample_count == 4);
    assert(d->last_latency_us == 65535);
    assert(d->max_latency_us  == 65535);

    // Clear strobe resets all stats cleanly
    d->clear_stats = 1; tick(d);
    d->clear_stats = 0; tick(d);
    assert(d->sample_count == 0);
    assert(d->last_latency_us == 0);
    assert(d->min_latency_us  == 0);
    assert(d->max_latency_us  == 0);
    assert(d->avg_latency_us  == 0);
    assert(d->armed == 0);

    printf("PASS: tb_latency_meter (exact us measurement, min/max/avg, 65535us rollover clamp, clear_stats)\n");
    delete d;
    return 0;
}

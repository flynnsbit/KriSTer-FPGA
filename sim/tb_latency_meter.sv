`timescale 1ns/1ps
module tb_latency_meter (
    input  wire        clk_sys,
    input  wire        rst_sys,
    input  wire [15:0] input_bits,
    input  wire        clear_stats,
    input  wire        clk_dp,
    input  wire        rst_dp,
    input  wire        dp_vsync,
    output wire [15:0] last_latency_us,
    output wire [15:0] min_latency_us,
    output wire [15:0] max_latency_us,
    output wire [15:0] avg_latency_us,
    output wire [15:0] sample_count,
    output wire        armed
);
    // Use CYCLES_PER_US=10 in sim so rollover test (65535 us) runs in <1M cycles
    kv260_latency_meter #(.CYCLES_PER_US(10)) dut (
        .clk_sys        (clk_sys),
        .rst_sys        (rst_sys),
        .input_bits     (input_bits),
        .clear_stats    (clear_stats),
        .clk_dp         (clk_dp),
        .rst_dp         (rst_dp),
        .dp_vsync       (dp_vsync),
        .last_latency_us(last_latency_us),
        .min_latency_us (min_latency_us),
        .max_latency_us (max_latency_us),
        .avg_latency_us (avg_latency_us),
        .sample_count   (sample_count),
        .armed          (armed)
    );
endmodule

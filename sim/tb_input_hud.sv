`timescale 1ns/1ps

module tb_input_hud (
    input  wire        clk_sys,
    input  wire        rst_sys,
    input  wire        hud_enable,
    input  wire [15:0] joystick_0,
    input  wire [7:0]  core_fps_bcd,
    input  wire        clk_dp,
    input  wire        rst_dp,
    input  wire [11:0] hcnt,
    input  wire [10:0] vcnt,
    input  wire [7:0]  in_r,
    input  wire [7:0]  in_g,
    input  wire [7:0]  in_b,
    output wire [7:0]  out_r,
    output wire [7:0]  out_g,
    output wire [7:0]  out_b
);
    kv260_input_hud #(
        .HUD_X0(12'd32),
        .HUD_Y0(11'd960)
    ) dut (
        .clk_sys      (clk_sys),
        .rst_sys      (rst_sys),
        .hud_enable   (hud_enable),
        .joystick_0   (joystick_0),
        .core_fps_bcd (core_fps_bcd),
        .clk_dp       (clk_dp),
        .rst_dp       (rst_dp),
        .hcnt         (hcnt),
        .vcnt         (vcnt),
        .in_r         (in_r),
        .in_g         (in_g),
        .in_b         (in_b),
        .out_r        (out_r),
        .out_g        (out_g),
        .out_b        (out_b)
    );
endmodule

module tb_audio_lpf (
    input  wire               clk,
    input  wire               rst,
    input  wire               sample_en,
    input  wire signed [15:0] in_l,
    input  wire signed [15:0] in_r,
    input  wire [1:0]         lpf_mode,
    input  wire [15:0]        vol_l,
    input  wire [15:0]        vol_r,
    input  wire               mono_mix,
    input  wire               mute,
    output wire               out_valid,
    output wire signed [15:0] out_l,
    output wire signed [15:0] out_r
);
    kv260_audio_lpf dut (.*);
endmodule

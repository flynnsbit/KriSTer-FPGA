module tb_crt_filter (
	input  wire       clk_dp,
	input  wire       rst_dp,
	input  wire [7:0] crt_ctrl,
	input  wire       active,
	input  wire [1:0] x_mod3,
	input  wire [1:0] y_sub,
	input  wire [1:0] vcnt_low,
	input  wire [7:0] in_r,
	input  wire [7:0] in_g,
	input  wire [7:0] in_b,
	output wire [7:0] out_r,
	output wire [7:0] out_g,
	output wire [7:0] out_b
);
	kv260_crt_filter dut (
		.clk_dp(clk_dp), .rst_dp(rst_dp), .crt_ctrl(crt_ctrl), .active(active),
		.x_mod3(x_mod3), .y_sub(y_sub), .vcnt_low(vcnt_low),
		.in_r(in_r), .in_g(in_g), .in_b(in_b),
		.out_r(out_r), .out_g(out_g), .out_b(out_b)
	);
endmodule

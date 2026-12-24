// Shift-left testbench wrapper for kv260_ctrl_regs + kv260_osd_overlay
module tb_osd_overlay (
	input         clk_sys,
	input         rst_sys,
	input  [7:0]  s_axi_awaddr,
	input         s_axi_awvalid,
	output        s_axi_awready,
	input  [31:0] s_axi_wdata,
	input  [3:0]  s_axi_wstrb,
	input         s_axi_wvalid,
	output        s_axi_wready,
	output [1:0]  s_axi_bresp,
	output        s_axi_bvalid,
	input         s_axi_bready,
	input  [7:0]  s_axi_araddr,
	input         s_axi_arvalid,
	output        s_axi_arready,
	output [31:0] s_axi_rdata,
	output [1:0]  s_axi_rresp,
	output        s_axi_rvalid,
	input         s_axi_rready,

	input         clk_dp,
	input         rst_dp,
	input  [11:0] hcnt,
	input  [10:0] vcnt,
	input         h_last,
	input         v_last,
	input  [7:0]  in_r,
	input  [7:0]  in_g,
	input  [7:0]  in_b,
	output [7:0]  out_r,
	output [7:0]  out_g,
	output [7:0]  out_b
);
	wire [7:0]  osd_ctrl;
	wire        osd_wr_en;
	wire [9:0]  osd_wr_addr;
	wire [15:0] osd_wr_data;

	kv260_ctrl_regs u_regs (
		.clk(clk_sys), .rst(rst_sys),
		.s_axi_awaddr(s_axi_awaddr), .s_axi_awvalid(s_axi_awvalid), .s_axi_awready(s_axi_awready),
		.s_axi_wdata(s_axi_wdata), .s_axi_wstrb(s_axi_wstrb), .s_axi_wvalid(s_axi_wvalid), .s_axi_wready(s_axi_wready),
		.s_axi_bresp(s_axi_bresp), .s_axi_bvalid(s_axi_bvalid), .s_axi_bready(s_axi_bready),
		.s_axi_araddr(s_axi_araddr), .s_axi_arvalid(s_axi_arvalid), .s_axi_arready(s_axi_arready),
		.s_axi_rdata(s_axi_rdata), .s_axi_rresp(s_axi_rresp), .s_axi_rvalid(s_axi_rvalid), .s_axi_rready(s_axi_rready),
		.pll_locked(1'b1), .cfg_ok(1'b1), .dl_wait(1'b0),
		.cab0_frame_cnt(8'd0), .cab1_frame_cnt(8'd0),
		.c139_tx_dout(10'd0), .c139_tx_count(10'd0), .c139_tx_empty(1'b1), .c139_tx_full(1'b0),
		.c139_rx_count(10'd0), .c139_rx_empty(1'b1), .c139_rx_full(1'b0),
		.c139_tx_ovf(1'b0), .c139_tx_udf(1'b0), .c139_rx_ovf(1'b0), .c139_tx_eof_pulse(1'b0),
		.audio_peak_cab0(16'd0), .audio_peak_cab1(16'd0),
		.audio_frames(16'd0), .audio_drops(8'd0), .audio_stalls(8'd0),
		.audio_fifo_dout(32'd0), .audio_fifo_count(12'd0),
		.audio_fifo_empty(1'b1), .audio_fifo_full(1'b0), .audio_fifo_ovf(8'd0),
		.osd_ctrl(osd_ctrl), .osd_wr_en(osd_wr_en),
		.osd_wr_addr(osd_wr_addr), .osd_wr_data(osd_wr_data)
	);

	kv260_osd_overlay u_osd (
		.clk_sys(clk_sys), .rst_sys(rst_sys),
		.osd_wr_en(osd_wr_en), .osd_wr_addr(osd_wr_addr), .osd_wr_data(osd_wr_data), .osd_ctrl(osd_ctrl),
		.clk_dp(clk_dp), .rst_dp(rst_dp),
		.hcnt(hcnt), .vcnt(vcnt), .h_last(h_last), .v_last(v_last),
		.in_r(in_r), .in_g(in_g), .in_b(in_b),
		.out_r(out_r), .out_g(out_g), .out_b(out_b)
	);
endmodule

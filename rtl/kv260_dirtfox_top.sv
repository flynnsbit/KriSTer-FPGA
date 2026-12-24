// Dirt Fox (Namco System 2) on AMD Kria KV260.
// NUM_CABS = 1 (Stage 1) or 2 (Stage 2). Each cabinet is a full ns2_board
// with ROMs in DDR4 behind ns2_axi_ddr4_mem.
module kv260_dirtfox_top #(
	parameter NUM_CABS = 1
) (
	input             pl_clk0,
	input             pl_clk1,
	input             pl_resetn,

	// AXI4-Lite control slave
	input      [7:0]  s_axi_awaddr,
	input             s_axi_awvalid,
	output            s_axi_awready,
	input      [31:0] s_axi_wdata,
	input      [3:0]  s_axi_wstrb,
	input             s_axi_wvalid,
	output            s_axi_wready,
	output     [1:0]  s_axi_bresp,
	output            s_axi_bvalid,
	input             s_axi_bready,
	input      [7:0]  s_axi_araddr,
	input             s_axi_arvalid,
	output            s_axi_arready,
	output     [31:0] s_axi_rdata,
	output     [1:0]  s_axi_rresp,
	output            s_axi_rvalid,
	input             s_axi_rready,

	// Streaming ROM download (PS DMA or testbench), muxed with AXI-Lite
	input             dl_en,
	input             dl_wr,
	input      [24:0] dl_addr,
	input      [15:0] dl_data,
	output            dl_wait,

	// Cabinet 0 DDR4 (banks 0-3)
	output     [3:0]  m0_axi_awid,    output [31:0] m0_axi_awaddr, output [7:0] m0_axi_awlen,
	output     [2:0]  m0_axi_awsize,  output [1:0]  m0_axi_awburst, output m0_axi_awvalid, input m0_axi_awready,
	output     [63:0] m0_axi_wdata,   output [7:0]  m0_axi_wstrb,   output m0_axi_wlast, output m0_axi_wvalid, input m0_axi_wready,
	input      [3:0]  m0_axi_bid,     input  [1:0]  m0_axi_bresp,   input  m0_axi_bvalid, output m0_axi_bready,
	output     [3:0]  m0_axi_arid,    output [31:0] m0_axi_araddr,  output [7:0] m0_axi_arlen,
	output     [2:0]  m0_axi_arsize,  output [1:0]  m0_axi_arburst, output m0_axi_arvalid, input m0_axi_arready,
	input      [3:0]  m0_axi_rid,     input  [63:0] m0_axi_rdata,   input  [1:0] m0_axi_rresp, input m0_axi_rlast, input m0_axi_rvalid, output m0_axi_rready,

	output     [3:0]  m1_axi_awid,    output [31:0] m1_axi_awaddr, output [7:0] m1_axi_awlen,
	output     [2:0]  m1_axi_awsize,  output [1:0]  m1_axi_awburst, output m1_axi_awvalid, input m1_axi_awready,
	output     [63:0] m1_axi_wdata,   output [7:0]  m1_axi_wstrb,   output m1_axi_wlast, output m1_axi_wvalid, input m1_axi_wready,
	input      [3:0]  m1_axi_bid,     input  [1:0]  m1_axi_bresp,   input  m1_axi_bvalid, output m1_axi_bready,
	output     [3:0]  m1_axi_arid,    output [31:0] m1_axi_araddr,  output [7:0] m1_axi_arlen,
	output     [2:0]  m1_axi_arsize,  output [1:0]  m1_axi_arburst, output m1_axi_arvalid, input m1_axi_arready,
	input      [3:0]  m1_axi_rid,     input  [63:0] m1_axi_rdata,   input  [1:0] m1_axi_rresp, input m1_axi_rlast, input m1_axi_rvalid, output m1_axi_rready,

	output     [3:0]  m2_axi_awid,    output [31:0] m2_axi_awaddr, output [7:0] m2_axi_awlen,
	output     [2:0]  m2_axi_awsize,  output [1:0]  m2_axi_awburst, output m2_axi_awvalid, input m2_axi_awready,
	output     [63:0] m2_axi_wdata,   output [7:0]  m2_axi_wstrb,   output m2_axi_wlast, output m2_axi_wvalid, input m2_axi_wready,
	input      [3:0]  m2_axi_bid,     input  [1:0]  m2_axi_bresp,   input  m2_axi_bvalid, output m2_axi_bready,
	output     [3:0]  m2_axi_arid,    output [31:0] m2_axi_araddr,  output [7:0] m2_axi_arlen,
	output     [2:0]  m2_axi_arsize,  output [1:0]  m2_axi_arburst, output m2_axi_arvalid, input m2_axi_arready,
	input      [3:0]  m2_axi_rid,     input  [63:0] m2_axi_rdata,   input  [1:0] m2_axi_rresp, input m2_axi_rlast, input m2_axi_rvalid, output m2_axi_rready,

	output     [3:0]  m3_axi_awid,    output [31:0] m3_axi_awaddr, output [7:0] m3_axi_awlen,
	output     [2:0]  m3_axi_awsize,  output [1:0]  m3_axi_awburst, output m3_axi_awvalid, input m3_axi_awready,
	output     [63:0] m3_axi_wdata,   output [7:0]  m3_axi_wstrb,   output m3_axi_wlast, output m3_axi_wvalid, input m3_axi_wready,
	input      [3:0]  m3_axi_bid,     input  [1:0]  m3_axi_bresp,   input  m3_axi_bvalid, output m3_axi_bready,
	output     [3:0]  m3_axi_arid,    output [31:0] m3_axi_araddr,  output [7:0] m3_axi_arlen,
	output     [2:0]  m3_axi_arsize,  output [1:0]  m3_axi_arburst, output m3_axi_arvalid, input m3_axi_arready,
	input      [3:0]  m3_axi_rid,     input  [63:0] m3_axi_rdata,   input  [1:0] m3_axi_rresp, input m3_axi_rlast, input m3_axi_rvalid, output m3_axi_rready,

	// Cabinet 1 DDR4 (NUM_CABS == 2)
	output     [3:0]  m4_axi_awid,    output [31:0] m4_axi_awaddr, output [7:0] m4_axi_awlen,
	output     [2:0]  m4_axi_awsize,  output [1:0]  m4_axi_awburst, output m4_axi_awvalid, input m4_axi_awready,
	output     [63:0] m4_axi_wdata,   output [7:0]  m4_axi_wstrb,   output m4_axi_wlast, output m4_axi_wvalid, input m4_axi_wready,
	input      [3:0]  m4_axi_bid,     input  [1:0]  m4_axi_bresp,   input  m4_axi_bvalid, output m4_axi_bready,
	output     [3:0]  m4_axi_arid,    output [31:0] m4_axi_araddr,  output [7:0] m4_axi_arlen,
	output     [2:0]  m4_axi_arsize,  output [1:0]  m4_axi_arburst, output m4_axi_arvalid, input m4_axi_arready,
	input      [3:0]  m4_axi_rid,     input  [63:0] m4_axi_rdata,   input  [1:0] m4_axi_rresp, input m4_axi_rlast, input m4_axi_rvalid, output m4_axi_rready,

	output     [3:0]  m5_axi_awid,    output [31:0] m5_axi_awaddr, output [7:0] m5_axi_awlen,
	output     [2:0]  m5_axi_awsize,  output [1:0]  m5_axi_awburst, output m5_axi_awvalid, input m5_axi_awready,
	output     [63:0] m5_axi_wdata,   output [7:0]  m5_axi_wstrb,   output m5_axi_wlast, output m5_axi_wvalid, input m5_axi_wready,
	input      [3:0]  m5_axi_bid,     input  [1:0]  m5_axi_bresp,   input  m5_axi_bvalid, output m5_axi_bready,
	output     [3:0]  m5_axi_arid,    output [31:0] m5_axi_araddr,  output [7:0] m5_axi_arlen,
	output     [2:0]  m5_axi_arsize,  output [1:0]  m5_axi_arburst, output m5_axi_arvalid, input m5_axi_arready,
	input      [3:0]  m5_axi_rid,     input  [63:0] m5_axi_rdata,   input  [1:0] m5_axi_rresp, input m5_axi_rlast, input m5_axi_rvalid, output m5_axi_rready,

	output     [3:0]  m6_axi_awid,    output [31:0] m6_axi_awaddr, output [7:0] m6_axi_awlen,
	output     [2:0]  m6_axi_awsize,  output [1:0]  m6_axi_awburst, output m6_axi_awvalid, input m6_axi_awready,
	output     [63:0] m6_axi_wdata,   output [7:0]  m6_axi_wstrb,   output m6_axi_wlast, output m6_axi_wvalid, input m6_axi_wready,
	input      [3:0]  m6_axi_bid,     input  [1:0]  m6_axi_bresp,   input  m6_axi_bvalid, output m6_axi_bready,
	output     [3:0]  m6_axi_arid,    output [31:0] m6_axi_araddr,  output [7:0] m6_axi_arlen,
	output     [2:0]  m6_axi_arsize,  output [1:0]  m6_axi_arburst, output m6_axi_arvalid, input m6_axi_arready,
	input      [3:0]  m6_axi_rid,     input  [63:0] m6_axi_rdata,   input  [1:0] m6_axi_rresp, input m6_axi_rlast, input m6_axi_rvalid, output m6_axi_rready,

	output     [3:0]  m7_axi_awid,    output [31:0] m7_axi_awaddr, output [7:0] m7_axi_awlen,
	output     [2:0]  m7_axi_awsize,  output [1:0]  m7_axi_awburst, output m7_axi_awvalid, input m7_axi_awready,
	output     [63:0] m7_axi_wdata,   output [7:0]  m7_axi_wstrb,   output m7_axi_wlast, output m7_axi_wvalid, input m7_axi_wready,
	input      [3:0]  m7_axi_bid,     input  [1:0]  m7_axi_bresp,   input  m7_axi_bvalid, output m7_axi_bready,
	output     [3:0]  m7_axi_arid,    output [31:0] m7_axi_araddr,  output [7:0] m7_axi_arlen,
	output     [2:0]  m7_axi_arsize,  output [1:0]  m7_axi_arburst, output m7_axi_arvalid, input m7_axi_arready,
	input      [3:0]  m7_axi_rid,     input  [63:0] m7_axi_rdata,   input  [1:0] m7_axi_rresp, input m7_axi_rlast, input m7_axi_rvalid, output m7_axi_rready,

	output     [7:0]  vid_r, vid_g, vid_b,
	output            vid_hsync, vid_vsync, vid_de,
	output     [35:0] dp_live_video_in_pixel1,
	output            dp_live_video_in_hsync,
	output            dp_live_video_in_vsync,
	output            dp_live_video_in_de,
	output            clk_sys_out,
	output            rst_sys_n_out,
	output            clk_dp_out,
	output            clk_aud_out,
	output     [31:0] dp_s_axis_audio_tdata,
	output     [7:0]  dp_s_axis_audio_tid,
	output            dp_s_axis_audio_tvalid,
	input             dp_s_axis_audio_tready
);
	wire clk_sys, clk_dp, rst_sys, rst_dp, pll_locked;
	kv260_clk_rst u_clk (
		.pl_clk0(pl_clk0), .pl_clk1(pl_clk1), .pl_resetn(pl_resetn),
		.clk_sys(clk_sys), .clk_dp(clk_dp),
		.rst_sys(rst_sys), .rst_dp(rst_dp), .pll_locked(pll_locked)
	);
	assign clk_sys_out   = clk_sys;
	assign rst_sys_n_out = ~rst_sys;
	assign clk_dp_out    = clk_dp;

	wire clk_aud;
`ifdef VERILATOR
	reg clk_aud_r = 1'b0;
	always @(posedge clk_sys) clk_aud_r <= ~clk_aud_r;
	assign clk_aud = clk_aud_r;
`else
	BUFGCE_DIV #(.BUFGCE_DIVIDE(2)) u_bufg_aud (
		.I(clk_sys), .CE(1'b1), .CLR(1'b0), .O(clk_aud)
	);
`endif
	assign clk_aud_out   = clk_aud;

	wire        soft_reset, pause, dl_mode, c139_link_en;
	wire [24:0] lite_dl_addr;
	wire [15:0] lite_dl_data;
	wire        lite_dl_wr;
	wire [31:0] cab0_btn, cab0_analog, cab1_btn, cab1_analog;
	wire [7:0]  cab0_dsw, cab1_dsw;
	wire        cfg_ok;
	wire [7:0]  cab0_frame_cnt, cab1_frame_cnt;
	wire        mem_dl_wait;

	wire        c139_lan_mode, c139_tx_fifo_clr, c139_rx_fifo_clr;
	wire        c139_tx_pop, c139_rx_push;
	wire [9:0]  c139_rx_din, c139_tx_dout, c139_rx_dout;
	wire [9:0]  c139_tx_count, c139_rx_count;
	wire        c139_tx_empty, c139_tx_full, c139_rx_empty, c139_rx_full;
	wire        c139_tx_ovf, c139_tx_udf, c139_rx_ovf;
	wire        c139_tx_push, c139_rx_pop;
	wire [9:0]  c139_tx_din;
	wire        c139_tx_eof_pulse = c139_tx_push && c139_tx_din[9];

	kv260_c139_fifo #(.WIDTH(10), .DEPTH(512), .AW(9)) u_c139_tx_fifo (
		.clk(clk_sys), .rst(rst_sys), .clr(c139_tx_fifo_clr),
		.push(c139_tx_push), .din(c139_tx_din),
		.pop(c139_tx_pop), .dout(c139_tx_dout),
		.count(c139_tx_count), .empty(c139_tx_empty), .full(c139_tx_full),
		.ovf(c139_tx_ovf), .udf(c139_tx_udf)
	);

	kv260_c139_fifo #(.WIDTH(10), .DEPTH(512), .AW(9)) u_c139_rx_fifo (
		.clk(clk_sys), .rst(rst_sys), .clr(c139_rx_fifo_clr),
		.push(c139_rx_push), .din(c139_rx_din),
		.pop(c139_rx_pop), .dout(c139_rx_dout),
		.count(c139_rx_count), .empty(c139_rx_empty), .full(c139_rx_full),
		.ovf(c139_rx_ovf), .udf()
	);

	wire        audio_mode, audio_mute, audio_test, audio_mute_cab0, audio_mute_cab1, audio_peak_clr;
	wire [15:0] audio_peak_cab0, audio_peak_cab1, audio_frames;
	wire [7:0]  audio_drops, audio_stalls;
	wire        audio_fifo_clr, audio_fifo_pop, audio_fifo_empty, audio_fifo_full;
	wire [31:0] audio_fifo_dout;
	wire [11:0] audio_fifo_count;
	wire [7:0]  audio_fifo_ovf;
	wire signed [15:0] cab0_ym_l, cab0_ym_r, cab0_c140_l, cab0_c140_r;
	wire               cab0_ym_sample, cab0_c140_sample;
	wire signed [15:0] cab1_ym_l, cab1_ym_r, cab1_c140_l, cab1_c140_r;
	wire               cab1_ym_sample, cab1_c140_sample;

	wire [31:0] osd_ctrl;
	wire [9:0]  osd_wr_addr;
	wire [15:0] osd_wr_data;
	wire        osd_wr_en;
	wire [7:0]  crt_ctrl;

	kv260_ctrl_regs u_regs (
		.clk(clk_sys), .rst(rst_sys),
		.s_axi_awaddr(s_axi_awaddr), .s_axi_awvalid(s_axi_awvalid), .s_axi_awready(s_axi_awready),
		.s_axi_wdata(s_axi_wdata), .s_axi_wstrb(s_axi_wstrb), .s_axi_wvalid(s_axi_wvalid), .s_axi_wready(s_axi_wready),
		.s_axi_bresp(s_axi_bresp), .s_axi_bvalid(s_axi_bvalid), .s_axi_bready(s_axi_bready),
		.s_axi_araddr(s_axi_araddr), .s_axi_arvalid(s_axi_arvalid), .s_axi_arready(s_axi_arready),
		.s_axi_rdata(s_axi_rdata), .s_axi_rresp(s_axi_rresp), .s_axi_rvalid(s_axi_rvalid), .s_axi_rready(s_axi_rready),
		.pll_locked(pll_locked), .cfg_ok(cfg_ok), .dl_wait(mem_dl_wait),
		.cab0_frame_cnt(cab0_frame_cnt), .cab1_frame_cnt(cab1_frame_cnt),
		.soft_reset(soft_reset), .pause(pause), .dl_mode(dl_mode), .c139_link_en(c139_link_en),
		.dl_addr(lite_dl_addr), .dl_data(lite_dl_data), .dl_wr(lite_dl_wr),
		.cab0_btn(cab0_btn), .cab0_analog(cab0_analog), .cab0_dsw(cab0_dsw),
		.cab1_btn(cab1_btn), .cab1_analog(cab1_analog), .cab1_dsw(cab1_dsw),
		.c139_lan_mode(c139_lan_mode), .c139_tx_fifo_clr(c139_tx_fifo_clr), .c139_rx_fifo_clr(c139_rx_fifo_clr),
		.c139_tx_pop(c139_tx_pop), .c139_rx_push(c139_rx_push), .c139_rx_din(c139_rx_din),
		.c139_tx_dout(c139_tx_dout), .c139_tx_count(c139_tx_count), .c139_tx_empty(c139_tx_empty), .c139_tx_full(c139_tx_full),
		.c139_rx_count(c139_rx_count), .c139_rx_empty(c139_rx_empty), .c139_rx_full(c139_rx_full),
		.c139_tx_ovf(c139_tx_ovf), .c139_tx_udf(c139_tx_udf), .c139_rx_ovf(c139_rx_ovf),
		.c139_tx_eof_pulse(c139_tx_eof_pulse),
		.audio_mode(audio_mode), .audio_mute(audio_mute), .audio_test(audio_test),
		.audio_mute_cab0(audio_mute_cab0), .audio_mute_cab1(audio_mute_cab1),
		.audio_peak_clr(audio_peak_clr),
		.audio_peak_cab0(audio_peak_cab0), .audio_peak_cab1(audio_peak_cab1),
		.audio_frames(audio_frames), .audio_drops(audio_drops), .audio_stalls(audio_stalls),
		.audio_fifo_clr(audio_fifo_clr), .audio_fifo_pop(audio_fifo_pop),
		.audio_fifo_dout(audio_fifo_dout), .audio_fifo_count(audio_fifo_count),
		.audio_fifo_empty(audio_fifo_empty), .audio_fifo_full(audio_fifo_full),
		.audio_fifo_ovf(audio_fifo_ovf),
		.osd_ctrl(osd_ctrl), .osd_wr_addr(osd_wr_addr), .osd_wr_data(osd_wr_data), .osd_wr_en(osd_wr_en), .crt_ctrl(crt_ctrl)
	);

	kv260_dp_audio u_dp_audio (
		.clk_sys(clk_sys), .rst_sys(rst_sys), .clk_aud(clk_aud),
		.cab0_ym_l(cab0_ym_l), .cab0_ym_r(cab0_ym_r), .cab0_ym_sample(cab0_ym_sample),
		.cab0_c140_l(cab0_c140_l), .cab0_c140_r(cab0_c140_r), .cab0_c140_sample(cab0_c140_sample),
		.cab1_ym_l(cab1_ym_l), .cab1_ym_r(cab1_ym_r), .cab1_ym_sample(cab1_ym_sample),
		.cab1_c140_l(cab1_c140_l), .cab1_c140_r(cab1_c140_r), .cab1_c140_sample(cab1_c140_sample),
		.cfg_g_c140(cfg[36]), .cfg_g_ym(cfg[37]),
		.audio_mode(audio_mode), .audio_mute(audio_mute), .audio_test(audio_test),
		.audio_mute_cab0(audio_mute_cab0), .audio_mute_cab1(audio_mute_cab1),
		.dp_s_axis_audio_tdata(dp_s_axis_audio_tdata), .dp_s_axis_audio_tid(dp_s_axis_audio_tid),
		.dp_s_axis_audio_tvalid(dp_s_axis_audio_tvalid), .dp_s_axis_audio_tready(dp_s_axis_audio_tready),
		.peak_cab0(audio_peak_cab0), .peak_cab1(audio_peak_cab1), .peak_clr(audio_peak_clr),
		.frames_cnt(audio_frames), .drop_cnt(audio_drops), .stall_cnt(audio_stalls),
		.pcm_fifo_clr(audio_fifo_clr), .pcm_fifo_pop(audio_fifo_pop),
		.pcm_fifo_dout(audio_fifo_dout), .pcm_fifo_count(audio_fifo_count),
		.pcm_fifo_empty(audio_fifo_empty), .pcm_fifo_full(audio_fifo_full),
		.pcm_fifo_ovf(audio_fifo_ovf)
	);

	// Streaming port wins while dl_en is high; otherwise AXI-Lite download.
	wire        dl_rom  = dl_en | dl_mode;
	wire        dl_wr_i = dl_en ? dl_wr : lite_dl_wr;
	wire [24:0] dl_addr_i = dl_en ? dl_addr : lite_dl_addr;
	wire [15:0] dl_data_i = dl_en ? dl_data : lite_dl_data;
	assign dl_wait = mem_dl_wait;

	// 48-byte config block at image 0x00D6000, as NamcoS2.sv
	reg [7:0] cfg [0:63];
	reg       cfg_ok_r = 1'b0;
	integer   ci;
	initial for (ci = 0; ci < 64; ci = ci + 1) cfg[ci] = 8'h00;
	always @(posedge clk_sys) begin
		if (rst_sys) begin
			cfg_ok_r <= 1'b0;
		end else begin
			if (dl_rom && dl_wr_i && dl_addr_i[24:6] == 19'h03580) begin
				cfg[{dl_addr_i[5:1], 1'b0}] <= dl_data_i[7:0];
				cfg[{dl_addr_i[5:1], 1'b1}] <= dl_data_i[15:8];
			end
			if (!dl_rom) cfg_ok_r <= (cfg[0] == "N") && (cfg[1] == "2");
		end
	end
	assign cfg_ok = cfg_ok_r;

	wire [2:0]   cfg_board  = cfg[2][2:0];
	wire         cfg_c68    = cfg[2][3];
	wire         cfg_fl2    = cfg[2][4];
	wire         cfg_sprfl  = cfg[2][5];
	wire         cfg_mh     = cfg[2][6];
	wire         cfg_lw     = cfg[2][7];
	wire [1:0]   cfg_kmode  = cfg[3][1:0];
	wire [63:0]  cfg_analog = {cfg[28], cfg[27], cfg[26], cfg[25], cfg[24], cfg[23], cfg[22], cfg[21]};
	wire [31:0]  cfg_dials  = {cfg[32], cfg[31], cfg[30], cfg[29]};
	wire [135:0] cfg_ktable = {cfg[20], cfg[19], cfg[18], cfg[17], cfg[16], cfg[15], cfg[14], cfg[13], cfg[12],
	                           cfg[11], cfg[10], cfg[9], cfg[8], cfg[7], cfg[6], cfg[5], cfg[4]};

	reg [15:0] dl_tail = 16'hFFFF;
	always @(posedge clk_sys) begin
		if (rst_sys || dl_rom) dl_tail <= 16'd0;
		else if (dl_tail != 16'hFFFF) dl_tail <= dl_tail + 16'd1;
	end
	wire dl_settling = (dl_tail != 16'hFFFF);
	wire board_reset = rst_sys | soft_reset | dl_rom | dl_settling | ~cfg_ok;

	// Cabinet 0 always present
	wire [7:0] cab0_r, cab0_g, cab0_b;
	wire [8:0] cab0_x;
	wire [7:0] cab0_y;
	wire       cab0_valid;
	wire [8:0] cab0_vcnt;
	wire       cab0_wait;
	wire       cab0_tx_valid, cab0_tx_ready, cab0_tx_sof, cab0_tx_eof;
	wire [7:0] cab0_tx_data;
	wire       cab0_rx_valid, cab0_rx_ready, cab0_rx_sof, cab0_rx_eof;
	wire [7:0] cab0_rx_data;

	wire [7:0] cab1_r, cab1_g, cab1_b;
	wire [8:0] cab1_x;
	wire [7:0] cab1_y;
	wire       cab1_valid;
	wire [8:0] cab1_vcnt;
	wire       cab1_wait;
	wire       cab1_tx_valid, cab1_tx_ready, cab1_tx_sof, cab1_tx_eof;
	wire [7:0] cab1_tx_data;
	wire       cab1_rx_valid, cab1_rx_ready, cab1_rx_sof, cab1_rx_eof;
	wire [7:0] cab1_rx_data;

	generate if (NUM_CABS == 2) begin : g_ring
		// PL hardware ring:
		//   lan_mode=0: closed 2P ring  (cab0 TX -> cab1 RX, cab1 TX -> cab0 RX)
		//   lan_mode=1: 3P+ LAN bridge  (cab0 TX -> cab1 RX, cab1 TX -> TX FIFO, RX FIFO -> cab0 RX)
		assign cab1_rx_valid = cab0_tx_valid;
		assign cab1_rx_data  = cab0_tx_data;
		assign cab1_rx_sof   = cab0_tx_sof;
		assign cab1_rx_eof   = cab0_tx_eof;
		assign cab0_tx_ready = cab1_rx_ready;

		assign cab0_rx_valid = c139_lan_mode ? ~c139_rx_empty     : cab1_tx_valid;
		assign cab0_rx_data  = c139_lan_mode ? c139_rx_dout[7:0]  : cab1_tx_data;
		assign cab0_rx_sof   = c139_lan_mode ? c139_rx_dout[8]    : cab1_tx_sof;
		assign cab0_rx_eof   = c139_lan_mode ? c139_rx_dout[9]    : cab1_tx_eof;
		assign cab1_tx_ready = c139_lan_mode ? ~c139_tx_full      : cab0_rx_ready;

		assign c139_tx_push  = c139_lan_mode && cab1_tx_valid && ~c139_tx_full;
		assign c139_tx_din   = {cab1_tx_eof, cab1_tx_sof, cab1_tx_data};
		assign c139_rx_pop   = c139_lan_mode && ~c139_rx_empty && cab0_rx_ready;
	end else begin : g_noring
		assign cab0_tx_ready = c139_lan_mode ? ~c139_tx_full     : 1'b1;
		assign cab0_rx_valid = c139_lan_mode ? ~c139_rx_empty    : 1'b0;
		assign cab0_rx_data  = c139_lan_mode ? c139_rx_dout[7:0] : 8'd0;
		assign cab0_rx_sof   = c139_lan_mode ? c139_rx_dout[8]   : 1'b0;
		assign cab0_rx_eof   = c139_lan_mode ? c139_rx_dout[9]   : 1'b0;
		assign c139_tx_push  = c139_lan_mode && cab0_tx_valid && ~c139_tx_full;
		assign c139_tx_din   = {cab0_tx_eof, cab0_tx_sof, cab0_tx_data};
		assign c139_rx_pop   = c139_lan_mode && ~c139_rx_empty && cab0_rx_ready;
		assign cab1_tx_ready = 1'b1;
		assign cab1_rx_valid = 1'b0;
		assign cab1_rx_data  = 8'd0;
		assign cab1_rx_sof   = 1'b0;
		assign cab1_rx_eof   = 1'b0;
		assign cab1_r = 8'd0; assign cab1_g = 8'd0; assign cab1_b = 8'd0;
		assign cab1_x = 9'd0; assign cab1_y = 8'd0; assign cab1_valid = 1'b0;
		assign cab1_vcnt = 9'd0; assign cab1_wait = 1'b0;
		assign cab1_tx_valid = 1'b0; assign cab1_tx_data = 8'd0;
		assign cab1_tx_sof = 1'b0; assign cab1_tx_eof = 1'b0;
		assign cab1_rx_ready = 1'b1;
	end endgenerate

	assign mem_dl_wait = cab0_wait | cab1_wait;

	// ---- cabinet 0 ----
	kv260_dirtfox_cab #(
		.DDR_BASE_ADDR(32'h4000_0000),
		.CAB_ID(8'd1)
	) u_cab0 (
		.clk(clk_sys), .rst_por(rst_sys), .reset(board_reset), .pause(pause),
		.board(cfg_board), .mcu_c68(cfg_c68), .tile_fl2(cfg_fl2), .spr_fl(cfg_sprfl),
		.mh_wiring(cfg_mh), .lw_wiring(cfg_lw), .drom_empty(cfg[3][5:4]),
		.key_table(cfg_ktable), .key_mode(cfg_kmode),
		.cfg_analog(cfg_analog), .cfg_dials(cfg_dials), .cfg_mode(cfg[33]),
		.idle_b(cfg[34]), .idle_h(cfg[35]),
		.btn(cab0_btn), .analog_in(cab0_analog), .dsw(cab0_dsw),
		.dl(dl_rom), .dl_wr(dl_wr_i), .dl_addr(dl_addr_i), .dl_data(dl_data_i), .dl_wait(cab0_wait),
		.c139_link_up(((NUM_CABS == 2) || c139_lan_mode) && c139_link_en),
		.c139_tx_valid(cab0_tx_valid), .c139_tx_ready(cab0_tx_ready),
		.c139_tx_data(cab0_tx_data), .c139_tx_sof(cab0_tx_sof), .c139_tx_eof(cab0_tx_eof),
		.c139_rx_valid(cab0_rx_valid), .c139_rx_ready(cab0_rx_ready),
		.c139_rx_data(cab0_rx_data), .c139_rx_sof(cab0_rx_sof), .c139_rx_eof(cab0_rx_eof),
		.red(cab0_r), .green(cab0_g), .blue(cab0_b),
		.out_x(cab0_x), .out_y(cab0_y), .out_valid(cab0_valid), .vcnt(cab0_vcnt),
		.frame_cnt(cab0_frame_cnt),
		.ym_l(cab0_ym_l), .ym_r(cab0_ym_r), .ym_sample(cab0_ym_sample),
		.c140_l(cab0_c140_l), .c140_r(cab0_c140_r), .c140_sample(cab0_c140_sample),
		.m0_axi_awid(m0_axi_awid), .m0_axi_awaddr(m0_axi_awaddr), .m0_axi_awlen(m0_axi_awlen),
		.m0_axi_awsize(m0_axi_awsize), .m0_axi_awburst(m0_axi_awburst), .m0_axi_awvalid(m0_axi_awvalid), .m0_axi_awready(m0_axi_awready),
		.m0_axi_wdata(m0_axi_wdata), .m0_axi_wstrb(m0_axi_wstrb), .m0_axi_wlast(m0_axi_wlast), .m0_axi_wvalid(m0_axi_wvalid), .m0_axi_wready(m0_axi_wready),
		.m0_axi_bid(m0_axi_bid), .m0_axi_bresp(m0_axi_bresp), .m0_axi_bvalid(m0_axi_bvalid), .m0_axi_bready(m0_axi_bready),
		.m0_axi_arid(m0_axi_arid), .m0_axi_araddr(m0_axi_araddr), .m0_axi_arlen(m0_axi_arlen),
		.m0_axi_arsize(m0_axi_arsize), .m0_axi_arburst(m0_axi_arburst), .m0_axi_arvalid(m0_axi_arvalid), .m0_axi_arready(m0_axi_arready),
		.m0_axi_rid(m0_axi_rid), .m0_axi_rdata(m0_axi_rdata), .m0_axi_rresp(m0_axi_rresp), .m0_axi_rlast(m0_axi_rlast), .m0_axi_rvalid(m0_axi_rvalid), .m0_axi_rready(m0_axi_rready),
		.m1_axi_awid(m1_axi_awid), .m1_axi_awaddr(m1_axi_awaddr), .m1_axi_awlen(m1_axi_awlen),
		.m1_axi_awsize(m1_axi_awsize), .m1_axi_awburst(m1_axi_awburst), .m1_axi_awvalid(m1_axi_awvalid), .m1_axi_awready(m1_axi_awready),
		.m1_axi_wdata(m1_axi_wdata), .m1_axi_wstrb(m1_axi_wstrb), .m1_axi_wlast(m1_axi_wlast), .m1_axi_wvalid(m1_axi_wvalid), .m1_axi_wready(m1_axi_wready),
		.m1_axi_bid(m1_axi_bid), .m1_axi_bresp(m1_axi_bresp), .m1_axi_bvalid(m1_axi_bvalid), .m1_axi_bready(m1_axi_bready),
		.m1_axi_arid(m1_axi_arid), .m1_axi_araddr(m1_axi_araddr), .m1_axi_arlen(m1_axi_arlen),
		.m1_axi_arsize(m1_axi_arsize), .m1_axi_arburst(m1_axi_arburst), .m1_axi_arvalid(m1_axi_arvalid), .m1_axi_arready(m1_axi_arready),
		.m1_axi_rid(m1_axi_rid), .m1_axi_rdata(m1_axi_rdata), .m1_axi_rresp(m1_axi_rresp), .m1_axi_rlast(m1_axi_rlast), .m1_axi_rvalid(m1_axi_rvalid), .m1_axi_rready(m1_axi_rready),
		.m2_axi_awid(m2_axi_awid), .m2_axi_awaddr(m2_axi_awaddr), .m2_axi_awlen(m2_axi_awlen),
		.m2_axi_awsize(m2_axi_awsize), .m2_axi_awburst(m2_axi_awburst), .m2_axi_awvalid(m2_axi_awvalid), .m2_axi_awready(m2_axi_awready),
		.m2_axi_wdata(m2_axi_wdata), .m2_axi_wstrb(m2_axi_wstrb), .m2_axi_wlast(m2_axi_wlast), .m2_axi_wvalid(m2_axi_wvalid), .m2_axi_wready(m2_axi_wready),
		.m2_axi_bid(m2_axi_bid), .m2_axi_bresp(m2_axi_bresp), .m2_axi_bvalid(m2_axi_bvalid), .m2_axi_bready(m2_axi_bready),
		.m2_axi_arid(m2_axi_arid), .m2_axi_araddr(m2_axi_araddr), .m2_axi_arlen(m2_axi_arlen),
		.m2_axi_arsize(m2_axi_arsize), .m2_axi_arburst(m2_axi_arburst), .m2_axi_arvalid(m2_axi_arvalid), .m2_axi_arready(m2_axi_arready),
		.m2_axi_rid(m2_axi_rid), .m2_axi_rdata(m2_axi_rdata), .m2_axi_rresp(m2_axi_rresp), .m2_axi_rlast(m2_axi_rlast), .m2_axi_rvalid(m2_axi_rvalid), .m2_axi_rready(m2_axi_rready),
		.m3_axi_awid(m3_axi_awid), .m3_axi_awaddr(m3_axi_awaddr), .m3_axi_awlen(m3_axi_awlen),
		.m3_axi_awsize(m3_axi_awsize), .m3_axi_awburst(m3_axi_awburst), .m3_axi_awvalid(m3_axi_awvalid), .m3_axi_awready(m3_axi_awready),
		.m3_axi_wdata(m3_axi_wdata), .m3_axi_wstrb(m3_axi_wstrb), .m3_axi_wlast(m3_axi_wlast), .m3_axi_wvalid(m3_axi_wvalid), .m3_axi_wready(m3_axi_wready),
		.m3_axi_bid(m3_axi_bid), .m3_axi_bresp(m3_axi_bresp), .m3_axi_bvalid(m3_axi_bvalid), .m3_axi_bready(m3_axi_bready),
		.m3_axi_arid(m3_axi_arid), .m3_axi_araddr(m3_axi_araddr), .m3_axi_arlen(m3_axi_arlen),
		.m3_axi_arsize(m3_axi_arsize), .m3_axi_arburst(m3_axi_arburst), .m3_axi_arvalid(m3_axi_arvalid), .m3_axi_arready(m3_axi_arready),
		.m3_axi_rid(m3_axi_rid), .m3_axi_rdata(m3_axi_rdata), .m3_axi_rresp(m3_axi_rresp), .m3_axi_rlast(m3_axi_rlast), .m3_axi_rvalid(m3_axi_rvalid), .m3_axi_rready(m3_axi_rready)
	);

	generate if (NUM_CABS == 2) begin : g_cab1
		kv260_dirtfox_cab #(
			.DDR_BASE_ADDR(32'h4200_0000),
			.CAB_ID(8'd2)
		) u_cab1 (
			.clk(clk_sys), .rst_por(rst_sys), .reset(board_reset), .pause(pause),
			.board(cfg_board), .mcu_c68(cfg_c68), .tile_fl2(cfg_fl2), .spr_fl(cfg_sprfl),
			.mh_wiring(cfg_mh), .lw_wiring(cfg_lw), .drom_empty(cfg[3][5:4]),
			.key_table(cfg_ktable), .key_mode(cfg_kmode),
			.cfg_analog(cfg_analog), .cfg_dials(cfg_dials), .cfg_mode(cfg[33]),
			.idle_b(cfg[34]), .idle_h(cfg[35]),
			.btn(cab1_btn), .analog_in(cab1_analog), .dsw(cab1_dsw),
			.dl(dl_rom), .dl_wr(dl_wr_i), .dl_addr(dl_addr_i), .dl_data(dl_data_i), .dl_wait(cab1_wait),
			.c139_link_up(c139_link_en),
			.c139_tx_valid(cab1_tx_valid), .c139_tx_ready(cab1_tx_ready),
			.c139_tx_data(cab1_tx_data), .c139_tx_sof(cab1_tx_sof), .c139_tx_eof(cab1_tx_eof),
			.c139_rx_valid(cab1_rx_valid), .c139_rx_ready(cab1_rx_ready),
			.c139_rx_data(cab1_rx_data), .c139_rx_sof(cab1_rx_sof), .c139_rx_eof(cab1_rx_eof),
			.red(cab1_r), .green(cab1_g), .blue(cab1_b),
			.out_x(cab1_x), .out_y(cab1_y), .out_valid(cab1_valid), .vcnt(cab1_vcnt),
			.frame_cnt(cab1_frame_cnt),
			.ym_l(cab1_ym_l), .ym_r(cab1_ym_r), .ym_sample(cab1_ym_sample),
			.c140_l(cab1_c140_l), .c140_r(cab1_c140_r), .c140_sample(cab1_c140_sample),
			.m0_axi_awid(m4_axi_awid), .m0_axi_awaddr(m4_axi_awaddr), .m0_axi_awlen(m4_axi_awlen),
			.m0_axi_awsize(m4_axi_awsize), .m0_axi_awburst(m4_axi_awburst), .m0_axi_awvalid(m4_axi_awvalid), .m0_axi_awready(m4_axi_awready),
			.m0_axi_wdata(m4_axi_wdata), .m0_axi_wstrb(m4_axi_wstrb), .m0_axi_wlast(m4_axi_wlast), .m0_axi_wvalid(m4_axi_wvalid), .m0_axi_wready(m4_axi_wready),
			.m0_axi_bid(m4_axi_bid), .m0_axi_bresp(m4_axi_bresp), .m0_axi_bvalid(m4_axi_bvalid), .m0_axi_bready(m4_axi_bready),
			.m0_axi_arid(m4_axi_arid), .m0_axi_araddr(m4_axi_araddr), .m0_axi_arlen(m4_axi_arlen),
			.m0_axi_arsize(m4_axi_arsize), .m0_axi_arburst(m4_axi_arburst), .m0_axi_arvalid(m4_axi_arvalid), .m0_axi_arready(m4_axi_arready),
			.m0_axi_rid(m4_axi_rid), .m0_axi_rdata(m4_axi_rdata), .m0_axi_rresp(m4_axi_rresp), .m0_axi_rlast(m4_axi_rlast), .m0_axi_rvalid(m4_axi_rvalid), .m0_axi_rready(m4_axi_rready),
			.m1_axi_awid(m5_axi_awid), .m1_axi_awaddr(m5_axi_awaddr), .m1_axi_awlen(m5_axi_awlen),
			.m1_axi_awsize(m5_axi_awsize), .m1_axi_awburst(m5_axi_awburst), .m1_axi_awvalid(m5_axi_awvalid), .m1_axi_awready(m5_axi_awready),
			.m1_axi_wdata(m5_axi_wdata), .m1_axi_wstrb(m5_axi_wstrb), .m1_axi_wlast(m5_axi_wlast), .m1_axi_wvalid(m5_axi_wvalid), .m1_axi_wready(m5_axi_wready),
			.m1_axi_bid(m5_axi_bid), .m1_axi_bresp(m5_axi_bresp), .m1_axi_bvalid(m5_axi_bvalid), .m1_axi_bready(m5_axi_bready),
			.m1_axi_arid(m5_axi_arid), .m1_axi_araddr(m5_axi_araddr), .m1_axi_arlen(m5_axi_arlen),
			.m1_axi_arsize(m5_axi_arsize), .m1_axi_arburst(m5_axi_arburst), .m1_axi_arvalid(m5_axi_arvalid), .m1_axi_arready(m5_axi_arready),
			.m1_axi_rid(m5_axi_rid), .m1_axi_rdata(m5_axi_rdata), .m1_axi_rresp(m5_axi_rresp), .m1_axi_rlast(m5_axi_rlast), .m1_axi_rvalid(m5_axi_rvalid), .m1_axi_rready(m5_axi_rready),
			.m2_axi_awid(m6_axi_awid), .m2_axi_awaddr(m6_axi_awaddr), .m2_axi_awlen(m6_axi_awlen),
			.m2_axi_awsize(m6_axi_awsize), .m2_axi_awburst(m6_axi_awburst), .m2_axi_awvalid(m6_axi_awvalid), .m2_axi_awready(m6_axi_awready),
			.m2_axi_wdata(m6_axi_wdata), .m2_axi_wstrb(m6_axi_wstrb), .m2_axi_wlast(m6_axi_wlast), .m2_axi_wvalid(m6_axi_wvalid), .m2_axi_wready(m6_axi_wready),
			.m2_axi_bid(m6_axi_bid), .m2_axi_bresp(m6_axi_bresp), .m2_axi_bvalid(m6_axi_bvalid), .m2_axi_bready(m6_axi_bready),
			.m2_axi_arid(m6_axi_arid), .m2_axi_araddr(m6_axi_araddr), .m2_axi_arlen(m6_axi_arlen),
			.m2_axi_arsize(m6_axi_arsize), .m2_axi_arburst(m6_axi_arburst), .m2_axi_arvalid(m6_axi_arvalid), .m2_axi_arready(m6_axi_arready),
			.m2_axi_rid(m6_axi_rid), .m2_axi_rdata(m6_axi_rdata), .m2_axi_rresp(m6_axi_rresp), .m2_axi_rlast(m6_axi_rlast), .m2_axi_rvalid(m6_axi_rvalid), .m2_axi_rready(m6_axi_rready),
			.m3_axi_awid(m7_axi_awid), .m3_axi_awaddr(m7_axi_awaddr), .m3_axi_awlen(m7_axi_awlen),
			.m3_axi_awsize(m7_axi_awsize), .m3_axi_awburst(m7_axi_awburst), .m3_axi_awvalid(m7_axi_awvalid), .m3_axi_awready(m7_axi_awready),
			.m3_axi_wdata(m7_axi_wdata), .m3_axi_wstrb(m7_axi_wstrb), .m3_axi_wlast(m7_axi_wlast), .m3_axi_wvalid(m7_axi_wvalid), .m3_axi_wready(m7_axi_wready),
			.m3_axi_bid(m7_axi_bid), .m3_axi_bresp(m7_axi_bresp), .m3_axi_bvalid(m7_axi_bvalid), .m3_axi_bready(m7_axi_bready),
			.m3_axi_arid(m7_axi_arid), .m3_axi_araddr(m7_axi_araddr), .m3_axi_arlen(m7_axi_arlen),
			.m3_axi_arsize(m7_axi_arsize), .m3_axi_arburst(m7_axi_arburst), .m3_axi_arvalid(m7_axi_arvalid), .m3_axi_arready(m7_axi_arready),
			.m3_axi_rid(m7_axi_rid), .m3_axi_rdata(m7_axi_rdata), .m3_axi_rresp(m7_axi_rresp), .m3_axi_rlast(m7_axi_rlast), .m3_axi_rvalid(m7_axi_rvalid), .m3_axi_rready(m7_axi_rready)
		);
	end else begin : g_cab1_tie
		assign cab1_frame_cnt = 8'd0;
		assign cab1_ym_l = 16'sd0; assign cab1_ym_r = 16'sd0; assign cab1_ym_sample = 1'b0;
		assign cab1_c140_l = 16'sd0; assign cab1_c140_r = 16'sd0; assign cab1_c140_sample = 1'b0;
		assign m4_axi_awid = 4'd0; assign m4_axi_awaddr = 32'd0; assign m4_axi_awlen = 8'd0;
		assign m4_axi_awsize = 3'd0; assign m4_axi_awburst = 2'd0; assign m4_axi_awvalid = 1'b0;
		assign m4_axi_wdata = 64'd0; assign m4_axi_wstrb = 8'd0; assign m4_axi_wlast = 1'b0; assign m4_axi_wvalid = 1'b0;
		assign m4_axi_bready = 1'b1;
		assign m4_axi_arid = 4'd0; assign m4_axi_araddr = 32'd0; assign m4_axi_arlen = 8'd0;
		assign m4_axi_arsize = 3'd0; assign m4_axi_arburst = 2'd0; assign m4_axi_arvalid = 1'b0; assign m4_axi_rready = 1'b1;
		assign m5_axi_awid = 4'd0; assign m5_axi_awaddr = 32'd0; assign m5_axi_awlen = 8'd0;
		assign m5_axi_awsize = 3'd0; assign m5_axi_awburst = 2'd0; assign m5_axi_awvalid = 1'b0;
		assign m5_axi_wdata = 64'd0; assign m5_axi_wstrb = 8'd0; assign m5_axi_wlast = 1'b0; assign m5_axi_wvalid = 1'b0;
		assign m5_axi_bready = 1'b1;
		assign m5_axi_arid = 4'd0; assign m5_axi_araddr = 32'd0; assign m5_axi_arlen = 8'd0;
		assign m5_axi_arsize = 3'd0; assign m5_axi_arburst = 2'd0; assign m5_axi_arvalid = 1'b0; assign m5_axi_rready = 1'b1;
		assign m6_axi_awid = 4'd0; assign m6_axi_awaddr = 32'd0; assign m6_axi_awlen = 8'd0;
		assign m6_axi_awsize = 3'd0; assign m6_axi_awburst = 2'd0; assign m6_axi_awvalid = 1'b0;
		assign m6_axi_wdata = 64'd0; assign m6_axi_wstrb = 8'd0; assign m6_axi_wlast = 1'b0; assign m6_axi_wvalid = 1'b0;
		assign m6_axi_bready = 1'b1;
		assign m6_axi_arid = 4'd0; assign m6_axi_araddr = 32'd0; assign m6_axi_arlen = 8'd0;
		assign m6_axi_arsize = 3'd0; assign m6_axi_arburst = 2'd0; assign m6_axi_arvalid = 1'b0; assign m6_axi_rready = 1'b1;
		assign m7_axi_awid = 4'd0; assign m7_axi_awaddr = 32'd0; assign m7_axi_awlen = 8'd0;
		assign m7_axi_awsize = 3'd0; assign m7_axi_awburst = 2'd0; assign m7_axi_awvalid = 1'b0;
		assign m7_axi_wdata = 64'd0; assign m7_axi_wstrb = 8'd0; assign m7_axi_wlast = 1'b0; assign m7_axi_wvalid = 1'b0;
		assign m7_axi_bready = 1'b1;
		assign m7_axi_arid = 4'd0; assign m7_axi_araddr = 32'd0; assign m7_axi_arlen = 8'd0;
		assign m7_axi_arsize = 3'd0; assign m7_axi_arburst = 2'd0; assign m7_axi_arvalid = 1'b0; assign m7_axi_rready = 1'b1;
	end endgenerate

	kv260_video_out #(.NUM_CABS(NUM_CABS)) u_vid (
		.clk_sys(clk_sys), .rst_sys(rst_sys), .clk_dp(clk_dp), .rst_dp(rst_dp),
		.cab0_out_x(cab0_x), .cab0_out_y(cab0_y), .cab0_out_valid(cab0_valid),
		.cab0_red(cab0_r), .cab0_green(cab0_g), .cab0_blue(cab0_b), .cab0_vcnt(cab0_vcnt),
		.cab1_out_x(cab1_x), .cab1_out_y(cab1_y), .cab1_out_valid(cab1_valid),
		.cab1_red(cab1_r), .cab1_green(cab1_g), .cab1_blue(cab1_b), .cab1_vcnt(cab1_vcnt),
		.vid_r(vid_r), .vid_g(vid_g), .vid_b(vid_b),
		.vid_hsync(vid_hsync), .vid_vsync(vid_vsync), .vid_de(vid_de),
		.dp_live_video_in_pixel1(dp_live_video_in_pixel1),
		.dp_live_video_in_hsync(dp_live_video_in_hsync),
		.dp_live_video_in_vsync(dp_live_video_in_vsync),
		.dp_live_video_in_de(dp_live_video_in_de),
		.osd_ctrl(osd_ctrl), .osd_wr_addr(osd_wr_addr), .osd_wr_data(osd_wr_data), .osd_wr_en(osd_wr_en), .crt_ctrl(crt_ctrl)
	);
endmodule

// One Dirt Fox cabinet: board, tile filter, mem, controls, AXI DDR, NVRAM path.
module kv260_dirtfox_cab #(
	parameter [31:0] DDR_BASE_ADDR = 32'h4000_0000,
	parameter [7:0]  CAB_ID = 8'd1
) (
	input             clk,
	input             rst_por,
	input             reset,
	input             pause,
	input      [2:0]  board,
	input             mcu_c68,
	input             tile_fl2,
	input             spr_fl,
	input             mh_wiring,
	input             lw_wiring,
	input      [1:0]  drom_empty,
	input      [135:0] key_table,
	input      [1:0]  key_mode,
	input      [63:0] cfg_analog,
	input      [31:0] cfg_dials,
	input      [7:0]  cfg_mode,
	input      [7:0]  idle_b, idle_h,
	input      [31:0] btn,
	input      [31:0] analog_in,
	input      [7:0]  dsw,
	input             dl, dl_wr,
	input      [24:0] dl_addr,
	input      [15:0] dl_data,
	output            dl_wait,
	input             c139_link_up,
	output            c139_tx_valid,
	input             c139_tx_ready,
	output     [7:0]  c139_tx_data,
	output            c139_tx_sof, c139_tx_eof,
	input             c139_rx_valid,
	output            c139_rx_ready,
	input      [7:0]  c139_rx_data,
	input             c139_rx_sof, c139_rx_eof,
	output     [7:0]  red, green, blue,
	output     [8:0]  out_x,
	output     [7:0]  out_y,
	output            out_valid,
	output     [8:0]  vcnt,
	output reg [7:0]  frame_cnt,
	output signed [15:0] ym_l, ym_r,
	output               ym_sample,
	output signed [15:0] c140_l, c140_r,
	output               c140_sample,

	output     [3:0]  m0_axi_awid,    output [31:0] m0_axi_awaddr, output [7:0] m0_axi_awlen,
	output     [2:0]  m0_axi_awsize,  output [1:0]  m0_axi_awburst, output m0_axi_awvalid, input m0_axi_awready,
	output     [63:0] m0_axi_wdata,   output [7:0]  m0_axi_wstrb,   output m0_axi_wlast, output m0_axi_wvalid, input m0_axi_wready,
	input      [3:0]  m0_axi_bid,     input  [1:0]  m0_axi_bresp,   input  m0_axi_bvalid, output m0_axi_bready,
	output     [3:0]  m0_axi_arid,    output [31:0] m0_axi_araddr,  output [7:0] m0_axi_arlen,
	output     [2:0]  m0_axi_arsize,  output [1:0]  m0_axi_arburst, output m0_axi_arvalid, input m0_axi_arready,
	input      [3:0]  m0_axi_rid,     input  [63:0] m0_axi_rdata,   input  [1:0] m0_axi_rresp, input m0_axi_rlast, input m0_axi_rvalid, output m0_axi_rready,

	output     [3:0]  m1_axi_awid,    output [31:0] m1_axi_awaddr, output [7:0] m1_axi_awlen,
	output     [2:0]  m1_axi_awsize,  output [1:0]  m1_axi_awburst, output m1_axi_awvalid, input m1_axi_awready,
	output     [63:0] m1_axi_wdata,   output [7:0]  m1_axi_wstrb,   output m1_axi_wlast, output m1_axi_wvalid, input m1_axi_wready,
	input      [3:0]  m1_axi_bid,     input  [1:0]  m1_axi_bresp,   input  m1_axi_bvalid, output m1_axi_bready,
	output     [3:0]  m1_axi_arid,    output [31:0] m1_axi_araddr,  output [7:0] m1_axi_arlen,
	output     [2:0]  m1_axi_arsize,  output [1:0]  m1_axi_arburst, output m1_axi_arvalid, input m1_axi_arready,
	input      [3:0]  m1_axi_rid,     input  [63:0] m1_axi_rdata,   input  [1:0] m1_axi_rresp, input m1_axi_rlast, input m1_axi_rvalid, output m1_axi_rready,

	output     [3:0]  m2_axi_awid,    output [31:0] m2_axi_awaddr, output [7:0] m2_axi_awlen,
	output     [2:0]  m2_axi_awsize,  output [1:0]  m2_axi_awburst, output m2_axi_awvalid, input m2_axi_awready,
	output     [63:0] m2_axi_wdata,   output [7:0]  m2_axi_wstrb,   output m2_axi_wlast, output m2_axi_wvalid, input m2_axi_wready,
	input      [3:0]  m2_axi_bid,     input  [1:0]  m2_axi_bresp,   input  m2_axi_bvalid, output m2_axi_bready,
	output     [3:0]  m2_axi_arid,    output [31:0] m2_axi_araddr,  output [7:0] m2_axi_arlen,
	output     [2:0]  m2_axi_arsize,  output [1:0]  m2_axi_arburst, output m2_axi_arvalid, input m2_axi_arready,
	input      [3:0]  m2_axi_rid,     input  [63:0] m2_axi_rdata,   input  [1:0] m2_axi_rresp, input m2_axi_rlast, input m2_axi_rvalid, output m2_axi_rready,

	output     [3:0]  m3_axi_awid,    output [31:0] m3_axi_awaddr, output [7:0] m3_axi_awlen,
	output     [2:0]  m3_axi_awsize,  output [1:0]  m3_axi_awburst, output m3_axi_awvalid, input m3_axi_awready,
	output     [63:0] m3_axi_wdata,   output [7:0]  m3_axi_wstrb,   output m3_axi_wlast, output m3_axi_wvalid, input m3_axi_wready,
	input      [3:0]  m3_axi_bid,     input  [1:0]  m3_axi_bresp,   input  m3_axi_bvalid, output m3_axi_bready,
	output     [3:0]  m3_axi_arid,    output [31:0] m3_axi_araddr,  output [7:0] m3_axi_arlen,
	output     [2:0]  m3_axi_arsize,  output [1:0]  m3_axi_arburst, output m3_axi_arvalid, input m3_axi_arready,
	input      [3:0]  m3_axi_rid,     input  [63:0] m3_axi_rdata,   input  [1:0] m3_axi_rresp, input m3_axi_rlast, input m3_axi_rvalid, output m3_axi_rready
);
	// 8 KB NVRAM (EEPROM) lives in ns2_cpu; the download fills it through nv_*.
	// The extra BRAM below is the save/restore port image of that EEPROM.
	(* ram_style = "block" *) reg [7:0] nvram [0:8191];
	wire        mem_nv_we;
	wire [12:0] mem_nv_addr;
	wire [7:0]  mem_nv_data;
	wire [7:0]  nv_q;
	always @(posedge clk) begin
		if (mem_nv_we) nvram[mem_nv_addr] <= mem_nv_data;
	end

	wire [8:0] hcnt;
	wire       ce_pix;
	reg  [8:0] vcnt_d;
	always @(posedge clk) begin
		if (reset) begin
			frame_cnt <= 8'd0;
			vcnt_d    <= 9'd0;
		end else begin
			vcnt_d <= vcnt;
			if (vcnt == 9'd0 && vcnt_d != 9'd0) frame_cnt <= frame_cnt + 8'd1;
		end
	end

	// MiSTer pad bits in btn: [0]R [1]L [2]D [3]U [4]B1 [5]B2 [6]B3 [7]Start [8]Coin [9]Service
	wire [8:0] p1 = {btn[11:10], btn[6:0]};
	wire [8:0] p2 = 9'd0;
	wire [7:0] in_mcub, in_mcuc, in_mcuh;
	wire [63:0] in_analog;
	wire [31:0] in_dials;
	wire [15:0] stick1 = analog_in[15:0];
	wire [15:0] stick2 = analog_in[31:16];

	ns2_controls controls (
		.clk(clk), .reset(reset), .vblank(vcnt >= 9'd224), .mode(cfg_mode), .flip(1'b0),
		.an_default(cfg_analog), .idle_b(idle_b), .idle_h(idle_h),
		.p1(p1), .p2(p2), .rp1(4'd0), .rp2(4'd0),
		.start1(btn[7]), .start2(1'b0), .coin1(btn[8]), .coin2(1'b0), .svc1(btn[9]), .svc2(1'b0),
		.stick1(stick1), .stick2(stick2), .rstick1(16'd0), .rstick2(16'd0), .aim_r(1'b0),
		.dial_default(cfg_dials), .dials(in_dials), .mouse(25'd0),
		.mcub(in_mcub), .mcuc(in_mcuc), .mcuh(in_mcuh), .analog(in_analog),
		.guns(), .g2_on(), .g1_x(), .g2_x(), .g1_y(), .g2_y()
	);

	wire        tile_req, tmask_req, roz_req, c169_req, c169m_req, spr_req;
	wire [18:0] tile_addr, tmask_addr, roz_addr, c169m_addr;
	wire [20:0] c169_addr;
	wire [19:0] spr_addr;
	wire        tile_ack, tmask_ack, roz_ack, c169_ack, c169m_ack, spr_ack;
	wire        tile_valid, tmask_valid, roz_valid, c169_valid, c169m_valid, spr_valid;
	wire [63:0] tile_data, roz_data, c169_data, spr_data, c169m_data;
	wire [7:0]  tmask_data;
	wire        mprog_req, sprog_req, drom_req, aud_req, mcu_req, c140_req;
	wire [14:0] mprog_addr, sprog_addr, aud_addr;
	wire [17:0] drom_addr, c140_addr;
	wire [12:0] mcu_addr_m;
	wire        mprog_ack, sprog_ack, drom_ack, aud_ack, mcu_ack, c140_ack;
	wire        mprog_valid, sprog_valid, drom_valid, aud_valid, mcu_valid, c140_valid;
	wire [63:0] bank0_data, bank1_data;
	wire        clut_we, class_we;
	wire [7:0]  clut_addr, clut_data;
	wire [15:0] class_addr;
	wire [1:0]  class_data;
	wire        ft_req, ft_ack, ft_valid, fm_req, fm_ack, fm_valid;
	wire [18:0] ft_addr;
	wire [15:0] fm_addr;
	wire [63:0] ft_data, fm_data;
	wire [2:0]  wram_req, wram_we, wram_ack, wram_valid;
	wire [44:0] wram_addr;
	wire [47:0] wram_din;
	wire [5:0]  wram_dsn;

	ns2_board #(
		.ROMS(1), .HAS_SPRA(1), .HAS_ROZ(1), .HAS_C45(0), .HAS_C169(0), .HAS_C355(0),
		.WRAM_SD(0), .HAS_C65(1), .HAS_C68(0), .HAS_C139(1)
	) u_board (
		.clk(clk), .reset(reset), .pause(pause),
		.board(board), .mcu_c68(mcu_c68), .tile_fl2(tile_fl2), .spr_fl(spr_fl),
		.key_table(key_table), .key_mode(key_mode),
		.mcub(in_mcub), .mcuc(in_mcuc), .mcuh(in_mcuh), .dsw(dsw),
		.dials(in_dials), .analog(in_analog), .dbg_stall(1'b0), .dbg_holds(),
		.hb_req(1'b0), .hb_ok(), .hb_addr(24'd0), .hb_we(1'b0), .hb_din(8'd0), .hb_q(), .hb_stall(),
		.ss_freeze(1'b0), .ss_resume(1'b0), .ss_active(1'b0), .ss_load(1'b0),
		.ss_addr(20'd0), .ss_wr(1'b0), .ss_wdata(16'd0), .ss_rdata(),
		.ss_frozen(), .ss_parked(), .ss_replay(1'b0), .ss_replay_done(), .ss_rd(1'b0), .ss_ack(),
		.c139_link_up(c139_link_up), .c139_vring(1'b0), .c139_link_id(CAB_ID),
		.c139_tx_valid(c139_tx_valid), .c139_tx_ready(c139_tx_ready),
		.c139_tx_data(c139_tx_data), .c139_tx_sof(c139_tx_sof), .c139_tx_eof(c139_tx_eof),
		.c139_rx_valid(c139_rx_valid), .c139_rx_ready(c139_rx_ready),
		.c139_rx_data(c139_rx_data), .c139_rx_sof(c139_rx_sof), .c139_rx_eof(c139_rx_eof),
		.red(red), .green(green), .blue(blue), .ce_pix(ce_pix),
		.out_x(out_x), .out_y(out_y), .out_valid(out_valid), .hcnt(hcnt), .vcnt(vcnt),
		.tile_req(tile_req), .tile_addr(tile_addr), .tile_ack(tile_ack), .tile_valid(tile_valid), .tile_data(tile_data),
		.tmask_req(tmask_req), .tmask_addr(tmask_addr), .tmask_ack(tmask_ack), .tmask_valid(tmask_valid), .tmask_data(tmask_data),
		.roz_req(roz_req), .roz_addr(roz_addr), .roz_ack(roz_ack), .roz_valid(roz_valid), .roz_data(roz_data),
		.spr_req(spr_req), .spr_addr(spr_addr), .spr_ack(spr_ack), .spr_valid(spr_valid), .spr_data(spr_data),
		.c169_req(c169_req), .c169_addr(c169_addr), .c169_ack(c169_ack), .c169_valid(c169_valid), .c169_data(c169_data),
		.c169m_req(c169m_req), .c169m_addr(c169m_addr), .c169m_ack(c169m_ack), .c169m_valid(c169m_valid), .c169m_data(c169m_data),
		.ym_left(ym_l), .ym_right(ym_r), .ym_sample(ym_sample), .c140_left(c140_l), .c140_right(c140_r), .c140_raw_l(), .c140_raw_r(), .c140_sample(c140_sample),
		.m_as(), .s_as(), .m_addr(), .s_addr(), .m_rnw(), .s_rnw(), .m_wdata(), .s_wdata(), .m_ds(), .s_ds(),
		.m_rdata(), .s_rdata(), .m_dtack(), .s_dtack(),
		.mcu_addr(), .snd_addr(), .mcu_wr(), .snd_wr(), .mcu_dout(), .snd_dout(), .sound_run(), .sub_run(),
		.mprog_req(mprog_req), .mprog_addr(mprog_addr), .mprog_ack(mprog_ack), .mprog_valid(mprog_valid),
		.sprog_req(sprog_req), .sprog_addr(sprog_addr), .sprog_ack(sprog_ack), .sprog_valid(sprog_valid),
		.drom_req(drom_req), .drom_addr(drom_addr), .drom_ack(drom_ack), .drom_valid(drom_valid),
		.aud_req(aud_req), .aud_addr(aud_addr), .aud_ack(aud_ack), .aud_valid(aud_valid),
		.mcu_req(mcu_req), .mcu_addr_m(mcu_addr_m), .mcu_ack(mcu_ack), .mcu_valid(mcu_valid),
		.c140_req(c140_req), .c140_addr(c140_addr), .c140_ack(c140_ack), .c140_valid(c140_valid),
		.bank0_data(bank0_data), .bank1_data(bank1_data),
		.wram_req(wram_req), .wram_we(wram_we), .wram_addr(wram_addr), .wram_din(wram_din), .wram_dsn(wram_dsn),
		.wram_ack(wram_ack), .wram_valid(wram_valid),
		.clut_we(clut_we), .clut_addr(clut_addr), .clut_data(clut_data),
		.nv_we(mem_nv_we), .nv_addr(mem_nv_addr), .nv_data(mem_nv_data), .nv_q(nv_q), .nv_cpu_we(),
		.overrun(), .overrun_src(), .line_busy_max(),
		.mcu_tap(), .mcu_sync(), .mcu_cen(), .mcu_din()
	);

	ns2_tile_filter tile_filter (
		.clk(clk), .rst(rst_por), .tile_fl2(tile_fl2),
		.class_we(class_we), .class_addr(class_addr), .class_data(class_data),
		.t_req(tile_req), .t_addr(tile_addr), .t_ack(tile_ack), .t_valid(tile_valid), .t_data(tile_data),
		.m_req(tmask_req), .m_addr(tmask_addr), .m_ack(tmask_ack), .m_valid(tmask_valid), .m_data(tmask_data),
		.dt_req(ft_req), .dt_addr(ft_addr), .dt_ack(ft_ack), .dt_valid(ft_valid), .dt_data(ft_data),
		.dm_req(fm_req), .dm_addr(fm_addr), .dm_ack(fm_ack), .dm_valid(fm_valid), .dm_data(fm_data),
		.n_t(), .n_t_miss(), .n_m(), .n_m_miss()
	);

	wire [21:0] sd_addr0, sd_addr1, sd_addr2, sd_addr3, prog_addr;
	wire [3:0]  sd_push, sd_full, sd_valid_t, sd_push_we;
	wire [63:0] sd_push_din;
	wire [7:0]  sd_push_dsn;
	wire [63:0] sd_data0, sd_data1, sd_data2, sd_data3;
	wire [1:0]  prog_ba, prog_dsn;
	wire [15:0] prog_din;
	wire        prog_req_t, prog_ack_t;

	ns2_mem #(.WRAM_SD(0)) mem (
		.clk(clk), .rst(rst_por), .board(board), .mh_wiring(mh_wiring), .lw_wiring(lw_wiring), .drom_empty(drom_empty),
		.dl(dl), .dl_wr(dl & dl_wr), .dl_addr(dl_addr), .dl_data(dl_data), .dl_wait(dl_wait),
		.clut_we(clut_we), .clut_addr(clut_addr), .clut_data(clut_data),
		.nv_we(mem_nv_we), .nv_addr(mem_nv_addr), .nv_data(mem_nv_data),
		.class_we(class_we), .class_addr(class_addr), .class_data(class_data),
		.tile_req(ft_req), .tile_addr(ft_addr), .tile_ack(ft_ack), .tile_valid(ft_valid), .tile_data(ft_data),
		.tmask_req(fm_req), .tmask_addr(fm_addr), .tmask_ack(fm_ack), .tmask_valid(fm_valid), .tmask_data(fm_data),
		.roz_req(roz_req), .roz_addr(roz_addr), .roz_ack(roz_ack), .roz_valid(roz_valid), .roz_data(roz_data),
		.c169_req(c169_req), .c169_addr(c169_addr), .c169_ack(c169_ack), .c169_valid(c169_valid), .c169_data(c169_data),
		.c169m_req(c169m_req), .c169m_addr(c169m_addr), .c169m_ack(c169m_ack), .c169m_valid(c169m_valid), .c169m_data(c169m_data),
		.spr_req(spr_req), .spr_addr(spr_addr), .spr_ack(spr_ack), .spr_valid(spr_valid), .spr_data(spr_data),
		.mprog_req(mprog_req), .mprog_addr({2'b00, mprog_addr}), .mprog_ack(mprog_ack), .mprog_valid(mprog_valid),
		.sprog_req(sprog_req), .sprog_addr({2'b00, sprog_addr}), .sprog_ack(sprog_ack), .sprog_valid(sprog_valid),
		.drom_req(drom_req), .drom_addr({2'b00, drom_addr}), .drom_ack(drom_ack), .drom_valid(drom_valid),
		.aud_req(aud_req), .aud_addr({2'b00, aud_addr}), .aud_ack(aud_ack), .aud_valid(aud_valid),
		.mcu_req(mcu_req), .mcu_addr({2'b00, mcu_addr_m}), .mcu_ack(mcu_ack), .mcu_valid(mcu_valid),
		.c140_req(c140_req), .c140_addr({2'b00, c140_addr}), .c140_ack(c140_ack), .c140_valid(c140_valid),
		.wram_req(wram_req), .wram_we(wram_we), .wram_addr(wram_addr), .wram_din(wram_din), .wram_dsn(wram_dsn),
		.wram_ack(wram_ack), .wram_valid(wram_valid),
		.bank0_data(bank0_data), .bank1_data(bank1_data),
		.sd_push_we(sd_push_we), .sd_push_din(sd_push_din), .sd_push_dsn(sd_push_dsn),
		.sd_addr0(sd_addr0), .sd_addr1(sd_addr1), .sd_addr2(sd_addr2), .sd_addr3(sd_addr3),
		.sd_push(sd_push), .sd_full(sd_full), .sd_valid_t(sd_valid_t),
		.sd_data0(sd_data0), .sd_data1(sd_data1), .sd_data2(sd_data2), .sd_data3(sd_data3),
		.prog_addr(prog_addr), .prog_ba(prog_ba), .prog_din(prog_din), .prog_dsn(prog_dsn),
		.prog_req_t(prog_req_t), .prog_ack_t(prog_ack_t)
	);

	ns2_axi_ddr4_mem #(.DDR_BASE_ADDR(DDR_BASE_ADDR)) ddr (
		.clk(clk), .rst(rst_por),
		.addr0(sd_addr0), .addr1(sd_addr1), .addr2(sd_addr2), .addr3(sd_addr3),
		.push(sd_push), .push_we(sd_push_we), .push_din(sd_push_din), .push_dsn(sd_push_dsn),
		.req_full(sd_full), .valid_t(sd_valid_t),
		.data0(sd_data0), .data1(sd_data1), .data2(sd_data2), .data3(sd_data3),
		.prog_addr(prog_addr), .prog_ba(prog_ba), .prog_din(prog_din), .prog_dsn(prog_dsn),
		.prog_en(dl), .prog_req_t(prog_req_t), .prog_ack_t(prog_ack_t),
		.m0_axi_awid(m0_axi_awid), .m0_axi_awaddr(m0_axi_awaddr), .m0_axi_awlen(m0_axi_awlen),
		.m0_axi_awsize(m0_axi_awsize), .m0_axi_awburst(m0_axi_awburst), .m0_axi_awvalid(m0_axi_awvalid), .m0_axi_awready(m0_axi_awready),
		.m0_axi_wdata(m0_axi_wdata), .m0_axi_wstrb(m0_axi_wstrb), .m0_axi_wlast(m0_axi_wlast), .m0_axi_wvalid(m0_axi_wvalid), .m0_axi_wready(m0_axi_wready),
		.m0_axi_bid(m0_axi_bid), .m0_axi_bresp(m0_axi_bresp), .m0_axi_bvalid(m0_axi_bvalid), .m0_axi_bready(m0_axi_bready),
		.m0_axi_arid(m0_axi_arid), .m0_axi_araddr(m0_axi_araddr), .m0_axi_arlen(m0_axi_arlen),
		.m0_axi_arsize(m0_axi_arsize), .m0_axi_arburst(m0_axi_arburst), .m0_axi_arvalid(m0_axi_arvalid), .m0_axi_arready(m0_axi_arready),
		.m0_axi_rid(m0_axi_rid), .m0_axi_rdata(m0_axi_rdata), .m0_axi_rresp(m0_axi_rresp), .m0_axi_rlast(m0_axi_rlast), .m0_axi_rvalid(m0_axi_rvalid), .m0_axi_rready(m0_axi_rready),
		.m1_axi_awid(m1_axi_awid), .m1_axi_awaddr(m1_axi_awaddr), .m1_axi_awlen(m1_axi_awlen),
		.m1_axi_awsize(m1_axi_awsize), .m1_axi_awburst(m1_axi_awburst), .m1_axi_awvalid(m1_axi_awvalid), .m1_axi_awready(m1_axi_awready),
		.m1_axi_wdata(m1_axi_wdata), .m1_axi_wstrb(m1_axi_wstrb), .m1_axi_wlast(m1_axi_wlast), .m1_axi_wvalid(m1_axi_wvalid), .m1_axi_wready(m1_axi_wready),
		.m1_axi_bid(m1_axi_bid), .m1_axi_bresp(m1_axi_bresp), .m1_axi_bvalid(m1_axi_bvalid), .m1_axi_bready(m1_axi_bready),
		.m1_axi_arid(m1_axi_arid), .m1_axi_araddr(m1_axi_araddr), .m1_axi_arlen(m1_axi_arlen),
		.m1_axi_arsize(m1_axi_arsize), .m1_axi_arburst(m1_axi_arburst), .m1_axi_arvalid(m1_axi_arvalid), .m1_axi_arready(m1_axi_arready),
		.m1_axi_rid(m1_axi_rid), .m1_axi_rdata(m1_axi_rdata), .m1_axi_rresp(m1_axi_rresp), .m1_axi_rlast(m1_axi_rlast), .m1_axi_rvalid(m1_axi_rvalid), .m1_axi_rready(m1_axi_rready),
		.m2_axi_awid(m2_axi_awid), .m2_axi_awaddr(m2_axi_awaddr), .m2_axi_awlen(m2_axi_awlen),
		.m2_axi_awsize(m2_axi_awsize), .m2_axi_awburst(m2_axi_awburst), .m2_axi_awvalid(m2_axi_awvalid), .m2_axi_awready(m2_axi_awready),
		.m2_axi_wdata(m2_axi_wdata), .m2_axi_wstrb(m2_axi_wstrb), .m2_axi_wlast(m2_axi_wlast), .m2_axi_wvalid(m2_axi_wvalid), .m2_axi_wready(m2_axi_wready),
		.m2_axi_bid(m2_axi_bid), .m2_axi_bresp(m2_axi_bresp), .m2_axi_bvalid(m2_axi_bvalid), .m2_axi_bready(m2_axi_bready),
		.m2_axi_arid(m2_axi_arid), .m2_axi_araddr(m2_axi_araddr), .m2_axi_arlen(m2_axi_arlen),
		.m2_axi_arsize(m2_axi_arsize), .m2_axi_arburst(m2_axi_arburst), .m2_axi_arvalid(m2_axi_arvalid), .m2_axi_arready(m2_axi_arready),
		.m2_axi_rid(m2_axi_rid), .m2_axi_rdata(m2_axi_rdata), .m2_axi_rresp(m2_axi_rresp), .m2_axi_rlast(m2_axi_rlast), .m2_axi_rvalid(m2_axi_rvalid), .m2_axi_rready(m2_axi_rready),
		.m3_axi_awid(m3_axi_awid), .m3_axi_awaddr(m3_axi_awaddr), .m3_axi_awlen(m3_axi_awlen),
		.m3_axi_awsize(m3_axi_awsize), .m3_axi_awburst(m3_axi_awburst), .m3_axi_awvalid(m3_axi_awvalid), .m3_axi_awready(m3_axi_awready),
		.m3_axi_wdata(m3_axi_wdata), .m3_axi_wstrb(m3_axi_wstrb), .m3_axi_wlast(m3_axi_wlast), .m3_axi_wvalid(m3_axi_wvalid), .m3_axi_wready(m3_axi_wready),
		.m3_axi_bid(m3_axi_bid), .m3_axi_bresp(m3_axi_bresp), .m3_axi_bvalid(m3_axi_bvalid), .m3_axi_bready(m3_axi_bready),
		.m3_axi_arid(m3_axi_arid), .m3_axi_araddr(m3_axi_araddr), .m3_axi_arlen(m3_axi_arlen),
		.m3_axi_arsize(m3_axi_arsize), .m3_axi_arburst(m3_axi_arburst), .m3_axi_arvalid(m3_axi_arvalid), .m3_axi_arready(m3_axi_arready),
		.m3_axi_rid(m3_axi_rid), .m3_axi_rdata(m3_axi_rdata), .m3_axi_rresp(m3_axi_rresp), .m3_axi_rlast(m3_axi_rlast), .m3_axi_rvalid(m3_axi_rvalid), .m3_axi_rready(m3_axi_rready)
	);
endmodule

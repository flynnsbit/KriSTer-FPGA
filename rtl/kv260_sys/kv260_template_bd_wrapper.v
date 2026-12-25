// Verilog-2001 wrapper for Vivado IP Integrator module reference around kv260_template_bd_top.sv
module kv260_template_bd_wrapper #(
	parameter FB_W = 640,
	parameter FB_H = 256
) (
	(* X_INTERFACE_INFO = "xilinx.com:signal:clock:1.0 pl_clk0 CLK" *)
	input  wire        pl_clk0,
	(* X_INTERFACE_INFO = "xilinx.com:signal:clock:1.0 pl_clk1 CLK" *)
	input  wire        pl_clk1,
	(* X_INTERFACE_INFO = "xilinx.com:signal:reset:1.0 pl_resetn RST" *)
	(* X_INTERFACE_PARAMETER = "POLARITY ACTIVE_LOW" *)
	input  wire        pl_resetn,

	(* X_INTERFACE_INFO = "xilinx.com:signal:clock:1.0 clk_sys_out CLK" *)
	(* X_INTERFACE_PARAMETER = "ASSOCIATED_BUSIF s_axi:m_axi_sdram, ASSOCIATED_RESET rst_sys_n_out, FREQ_HZ 49152542" *)
	output wire        clk_sys_out,
	(* X_INTERFACE_INFO = "xilinx.com:signal:reset:1.0 rst_sys_n_out RST" *)
	(* X_INTERFACE_PARAMETER = "POLARITY ACTIVE_LOW" *)
	output wire        rst_sys_n_out,
	(* X_INTERFACE_INFO = "xilinx.com:signal:clock:1.0 clk_dp_out CLK" *)
	(* X_INTERFACE_PARAMETER = "FREQ_HZ 148500000" *)
	output wire        clk_dp_out,
	(* X_INTERFACE_INFO = "xilinx.com:signal:clock:1.0 clk_ddram_out CLK" *)
	(* X_INTERFACE_PARAMETER = "ASSOCIATED_BUSIF m_axi_ddram, FREQ_HZ 100000000" *)
	output wire        clk_ddram_out,

	// AXI4-Lite Slave (16 KB window @ 0x8000_0000)
	input  wire [13:0] s_axi_awaddr,
	input  wire        s_axi_awvalid,
	output wire        s_axi_awready,
	input  wire [31:0] s_axi_wdata,
	input  wire [3:0]  s_axi_wstrb,
	input  wire        s_axi_wvalid,
	output wire        s_axi_wready,
	output wire [1:0]  s_axi_bresp,
	output wire        s_axi_bvalid,
	input  wire        s_axi_bready,
	input  wire [13:0] s_axi_araddr,
	input  wire        s_axi_arvalid,
	output wire        s_axi_arready,
	output wire [31:0] s_axi_rdata,
	output wire [1:0]  s_axi_rresp,
	output wire        s_axi_rvalid,
	input  wire        s_axi_rready,

	// HP0 64-bit AXI4 Master (DDRAM)
	output wire [3:0]  m_axi_ddram_awid,
	output wire [31:0] m_axi_ddram_awaddr,
	output wire [7:0]  m_axi_ddram_awlen,
	output wire [2:0]  m_axi_ddram_awsize,
	output wire [1:0]  m_axi_ddram_awburst,
	output wire [3:0]  m_axi_ddram_awcache,
	output wire [2:0]  m_axi_ddram_awprot,
	output wire        m_axi_ddram_awvalid,
	input  wire        m_axi_ddram_awready,
	output wire [63:0] m_axi_ddram_wdata,
	output wire [7:0]  m_axi_ddram_wstrb,
	output wire        m_axi_ddram_wlast,
	output wire        m_axi_ddram_wvalid,
	input  wire        m_axi_ddram_wready,
	input  wire [3:0]  m_axi_ddram_bid,
	input  wire [1:0]  m_axi_ddram_bresp,
	input  wire        m_axi_ddram_bvalid,
	output wire        m_axi_ddram_bready,
	output wire [3:0]  m_axi_ddram_arid,
	output wire [31:0] m_axi_ddram_araddr,
	output wire [7:0]  m_axi_ddram_arlen,
	output wire [2:0]  m_axi_ddram_arsize,
	output wire [1:0]  m_axi_ddram_arburst,
	output wire [3:0]  m_axi_ddram_arcache,
	output wire [2:0]  m_axi_ddram_arprot,
	output wire        m_axi_ddram_arvalid,
	input  wire        m_axi_ddram_arready,
	input  wire [3:0]  m_axi_ddram_rid,
	input  wire [1:0]  m_axi_ddram_rresp,
	input  wire [63:0] m_axi_ddram_rdata,
	input  wire        m_axi_ddram_rlast,
	input  wire        m_axi_ddram_rvalid,
	output wire        m_axi_ddram_rready,

	// HP1 64-bit AXI4 Master (SDRAM L1 cache)
	output wire [3:0]  m_axi_sdram_awid,
	output wire [31:0] m_axi_sdram_awaddr,
	output wire [7:0]  m_axi_sdram_awlen,
	output wire [2:0]  m_axi_sdram_awsize,
	output wire [1:0]  m_axi_sdram_awburst,
	output wire [3:0]  m_axi_sdram_awcache,
	output wire [2:0]  m_axi_sdram_awprot,
	output wire        m_axi_sdram_awvalid,
	input  wire        m_axi_sdram_awready,
	output wire [63:0] m_axi_sdram_wdata,
	output wire [7:0]  m_axi_sdram_wstrb,
	output wire        m_axi_sdram_wlast,
	output wire        m_axi_sdram_wvalid,
	input  wire        m_axi_sdram_wready,
	input  wire [3:0]  m_axi_sdram_bid,
	input  wire [1:0]  m_axi_sdram_bresp,
	input  wire        m_axi_sdram_bvalid,
	output wire        m_axi_sdram_bready,
	output wire [3:0]  m_axi_sdram_arid,
	output wire [31:0] m_axi_sdram_araddr,
	output wire [7:0]  m_axi_sdram_arlen,
	output wire [2:0]  m_axi_sdram_arsize,
	output wire [1:0]  m_axi_sdram_arburst,
	output wire [3:0]  m_axi_sdram_arcache,
	output wire [2:0]  m_axi_sdram_arprot,
	output wire        m_axi_sdram_arvalid,
	input  wire        m_axi_sdram_arready,
	input  wire [3:0]  m_axi_sdram_rid,
	input  wire [1:0]  m_axi_sdram_rresp,
	input  wire [63:0] m_axi_sdram_rdata,
	input  wire        m_axi_sdram_rlast,
	input  wire        m_axi_sdram_rvalid,
	output wire        m_axi_sdram_rready,

	// DisplayPort Live Video
	output wire [35:0] dp_live_video_in_pixel1,
	output wire        dp_live_video_in_hsync,
	output wire        dp_live_video_in_vsync,
	output wire        dp_live_video_in_de,

	// DisplayPort Live Audio
	(* X_INTERFACE_INFO = "xilinx.com:signal:clock:1.0 clk_aud_out CLK" *)
	(* X_INTERFACE_PARAMETER = "FREQ_HZ 24576271, ASSOCIATED_BUSIF dp_audio" *)
	output wire        clk_aud_out,
	(* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 dp_audio TDATA" *)
	output wire [31:0] dp_s_axis_audio_tdata,
	(* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 dp_audio TID" *)
	output wire        dp_s_axis_audio_tid,
	(* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 dp_audio TVALID" *)
	output wire        dp_s_axis_audio_tvalid,
	(* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 dp_audio TREADY" *)
	(* X_INTERFACE_PARAMETER = "TDATA_NUM_BYTES 4, TID_WIDTH 1, FREQ_HZ 24576271" *)
	input  wire        dp_s_axis_audio_tready
);

	kv260_template_bd_top #(
		.FB_W (FB_W),
		.FB_H (FB_H)
	) u_top (
		.pl_clk0                (pl_clk0),
		.pl_clk1                (pl_clk1),
		.pl_resetn              (pl_resetn),
		.clk_sys_out            (clk_sys_out),
		.rst_sys_n_out          (rst_sys_n_out),
		.clk_dp_out             (clk_dp_out),
		.clk_aud_out            (clk_aud_out),
		.clk_ddram_out          (clk_ddram_out),

		.s_axi_awaddr           (s_axi_awaddr),
		.s_axi_awvalid          (s_axi_awvalid),
		.s_axi_awready          (s_axi_awready),
		.s_axi_wdata            (s_axi_wdata),
		.s_axi_wstrb            (s_axi_wstrb),
		.s_axi_wvalid           (s_axi_wvalid),
		.s_axi_wready           (s_axi_wready),
		.s_axi_bresp            (s_axi_bresp),
		.s_axi_bvalid           (s_axi_bvalid),
		.s_axi_bready           (s_axi_bready),
		.s_axi_araddr           (s_axi_araddr),
		.s_axi_arvalid          (s_axi_arvalid),
		.s_axi_arready          (s_axi_arready),
		.s_axi_rdata            (s_axi_rdata),
		.s_axi_rresp            (s_axi_rresp),
		.s_axi_rvalid           (s_axi_rvalid),
		.s_axi_rready           (s_axi_rready),

		.m_axi_ddram_awid       (m_axi_ddram_awid),
		.m_axi_ddram_awaddr     (m_axi_ddram_awaddr),
		.m_axi_ddram_awlen      (m_axi_ddram_awlen),
		.m_axi_ddram_awsize     (m_axi_ddram_awsize),
		.m_axi_ddram_awburst    (m_axi_ddram_awburst),
		.m_axi_ddram_awcache    (m_axi_ddram_awcache),
		.m_axi_ddram_awprot     (m_axi_ddram_awprot),
		.m_axi_ddram_awvalid    (m_axi_ddram_awvalid),
		.m_axi_ddram_awready    (m_axi_ddram_awready),
		.m_axi_ddram_wdata      (m_axi_ddram_wdata),
		.m_axi_ddram_wstrb      (m_axi_ddram_wstrb),
		.m_axi_ddram_wlast      (m_axi_ddram_wlast),
		.m_axi_ddram_wvalid     (m_axi_ddram_wvalid),
		.m_axi_ddram_wready     (m_axi_ddram_wready),
		.m_axi_ddram_bid        (m_axi_ddram_bid),
		.m_axi_ddram_bresp      (m_axi_ddram_bresp),
		.m_axi_ddram_bvalid     (m_axi_ddram_bvalid),
		.m_axi_ddram_bready     (m_axi_ddram_bready),
		.m_axi_ddram_arid       (m_axi_ddram_arid),
		.m_axi_ddram_araddr     (m_axi_ddram_araddr),
		.m_axi_ddram_arlen      (m_axi_ddram_arlen),
		.m_axi_ddram_arsize     (m_axi_ddram_arsize),
		.m_axi_ddram_arburst    (m_axi_ddram_arburst),
		.m_axi_ddram_arcache    (m_axi_ddram_arcache),
		.m_axi_ddram_arprot     (m_axi_ddram_arprot),
		.m_axi_ddram_arvalid    (m_axi_ddram_arvalid),
		.m_axi_ddram_arready    (m_axi_ddram_arready),
		.m_axi_ddram_rid        (m_axi_ddram_rid),
		.m_axi_ddram_rresp      (m_axi_ddram_rresp),
		.m_axi_ddram_rdata      (m_axi_ddram_rdata),
		.m_axi_ddram_rlast      (m_axi_ddram_rlast),
		.m_axi_ddram_rvalid     (m_axi_ddram_rvalid),
		.m_axi_ddram_rready     (m_axi_ddram_rready),

		.m_axi_sdram_awid       (m_axi_sdram_awid),
		.m_axi_sdram_awaddr     (m_axi_sdram_awaddr),
		.m_axi_sdram_awlen      (m_axi_sdram_awlen),
		.m_axi_sdram_awsize     (m_axi_sdram_awsize),
		.m_axi_sdram_awburst    (m_axi_sdram_awburst),
		.m_axi_sdram_awcache    (m_axi_sdram_awcache),
		.m_axi_sdram_awprot     (m_axi_sdram_awprot),
		.m_axi_sdram_awvalid    (m_axi_sdram_awvalid),
		.m_axi_sdram_awready    (m_axi_sdram_awready),
		.m_axi_sdram_wdata      (m_axi_sdram_wdata),
		.m_axi_sdram_wstrb      (m_axi_sdram_wstrb),
		.m_axi_sdram_wlast      (m_axi_sdram_wlast),
		.m_axi_sdram_wvalid     (m_axi_sdram_wvalid),
		.m_axi_sdram_wready     (m_axi_sdram_wready),
		.m_axi_sdram_bid        (m_axi_sdram_bid),
		.m_axi_sdram_bresp      (m_axi_sdram_bresp),
		.m_axi_sdram_bvalid     (m_axi_sdram_bvalid),
		.m_axi_sdram_bready     (m_axi_sdram_bready),
		.m_axi_sdram_arid       (m_axi_sdram_arid),
		.m_axi_sdram_araddr     (m_axi_sdram_araddr),
		.m_axi_sdram_arlen      (m_axi_sdram_arlen),
		.m_axi_sdram_arsize     (m_axi_sdram_arsize),
		.m_axi_sdram_arburst    (m_axi_sdram_arburst),
		.m_axi_sdram_arcache    (m_axi_sdram_arcache),
		.m_axi_sdram_arprot     (m_axi_sdram_arprot),
		.m_axi_sdram_arvalid    (m_axi_sdram_arvalid),
		.m_axi_sdram_arready    (m_axi_sdram_arready),
		.m_axi_sdram_rid        (m_axi_sdram_rid),
		.m_axi_sdram_rresp      (m_axi_sdram_rresp),
		.m_axi_sdram_rdata      (m_axi_sdram_rdata),
		.m_axi_sdram_rlast      (m_axi_sdram_rlast),
		.m_axi_sdram_rvalid     (m_axi_sdram_rvalid),
		.m_axi_sdram_rready     (m_axi_sdram_rready),

		.dp_live_video_in_pixel1(dp_live_video_in_pixel1),
		.dp_live_video_in_hsync (dp_live_video_in_hsync),
		.dp_live_video_in_vsync (dp_live_video_in_vsync),
		.dp_live_video_in_de    (dp_live_video_in_de),

		.dp_s_axis_audio_tdata  (dp_s_axis_audio_tdata),
		.dp_s_axis_audio_tid    (dp_s_axis_audio_tid),
		.dp_s_axis_audio_tvalid (dp_s_axis_audio_tvalid),
		.dp_s_axis_audio_tready (dp_s_axis_audio_tready)
	);

endmodule

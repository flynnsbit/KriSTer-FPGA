`timescale 1ns / 1ps
module tb_ioctl_cdc_top (
	input  wire        clk_axi,
	input  wire        rst_axi,
	input  wire        clk_core,

	input  wire [11:0] s_axi_awaddr,
	input  wire        s_axi_awvalid,
	output wire        s_axi_awready,
	input  wire [31:0] s_axi_wdata,
	input  wire [3:0]  s_axi_wstrb,
	input  wire        s_axi_wvalid,
	output wire        s_axi_wready,
	output wire [1:0]  s_axi_bresp,
	output wire        s_axi_bvalid,
	input  wire        s_axi_bready,
	input  wire [11:0] s_axi_araddr,
	input  wire        s_axi_arvalid,
	output wire        s_axi_arready,
	output wire [31:0] s_axi_rdata,
	output wire [1:0]  s_axi_rresp,
	output wire        s_axi_rvalid,
	input  wire        s_axi_rready,

	input  wire        wide_sel,
	input  wire        core_wait,

	output wire        core_dl,
	output wire [15:0] core_idx,
	output wire [26:0] core_addr,
	output wire [15:0] core_dout,
	output wire        core_wr,
	output wire [15:0] core_sdram_sz
);
	wire        hps_dl, hps_wr, hps_wr_tog;
	wire [7:0]  hps_idx;
	wire [26:0] hps_addr;
	wire [15:0] hps_dout;
	wire [48:0] hps_bus = 49'd0;

	kv260_hps_pkg::kv260_hps_to_core_t hps_to_core;
	/* verilator lint_off UNUSEDSIGNAL */
	kv260_hps_pkg::kv260_core_to_hps_t core_to_hps_8, core_to_hps_16;
	/* verilator lint_on UNUSEDSIGNAL */
	wire core_wr_ack = wide_sel ? core_to_hps_16.ioctl_wr_ack : core_to_hps_8.ioctl_wr_ack;
	wire core_wait_o = wide_sel ? core_to_hps_16.ioctl_wait   : core_to_hps_8.ioctl_wait;

	/* verilator lint_off PINCONNECTEMPTY */
	/* verilator lint_off PINMISSING */
	kv260_hps_io u_hps_io (
		.clk            (clk_axi),
		.rst            (rst_axi),
		.s_axi_awaddr   (s_axi_awaddr),
		.s_axi_awvalid  (s_axi_awvalid),
		.s_axi_awready  (s_axi_awready),
		.s_axi_wdata    (s_axi_wdata),
		.s_axi_wstrb    (s_axi_wstrb),
		.s_axi_wvalid   (s_axi_wvalid),
		.s_axi_wready   (s_axi_wready),
		.s_axi_bresp    (s_axi_bresp),
		.s_axi_bvalid   (s_axi_bvalid),
		.s_axi_bready   (s_axi_bready),
		.s_axi_araddr   (s_axi_araddr),
		.s_axi_arvalid  (s_axi_arvalid),
		.s_axi_arready  (s_axi_arready),
		.s_axi_rdata    (s_axi_rdata),
		.s_axi_rresp    (s_axi_rresp),
		.s_axi_rvalid   (s_axi_rvalid),
		.s_axi_rready   (s_axi_rready),
		.ioctl_download (hps_dl),
		.ioctl_index    (hps_idx),
		.ioctl_addr     (hps_addr),
		.ioctl_dout     (hps_dout),
		.ioctl_wr       (hps_wr),
		.ioctl_wr_tog   (hps_wr_tog),
		.ioctl_wr_ack   (core_wr_ack),
		.ioctl_wait     (core_wait_o),
		.sd_lba_0       (32'd0),
		.sd_lba_1       (32'd0),
		.sd_lba_2       (32'd0),
		.sd_lba_3       (32'd0),
		.sd_rd          (4'd0),
		.sd_wr          (4'd0),
		.sd_buff_addr   (9'd0),
		.sd_buff_din    (8'd0),
		.sd_buff_wr     (1'b0),
		.rumble         (4'd0),
		.uart_tx_data   (8'd0),
		.uart_tx_valid  (1'b0),
		.uart_rx_ready  (1'b0),
		.info_req       (1'b0),
		.info_code      (8'd0),
		.bk_dirty       (1'b0)
	);
	/* verilator lint_on PINMISSING */
	/* verilator lint_on PINCONNECTEMPTY */

	always_comb begin
		hps_to_core                = '0;
		hps_to_core.ioctl_download = hps_dl;
		hps_to_core.ioctl_index    = hps_idx;
		hps_to_core.ioctl_addr     = hps_addr;
		hps_to_core.ioctl_dout     = hps_dout;
		hps_to_core.ioctl_wr       = hps_wr;
		hps_to_core.ioctl_wr_tog   = hps_wr_tog;
	end

	wire        dl8, wr8, dl16, wr16;
	wire [15:0] idx8, idx16, sd8, sd16;
	wire [26:0] addr8, addr16;
	wire [7:0]  dout8;
	wire [15:0] dout16;
	wire [31:0] dummy_lba [0:0];
	wire [5:0]  dummy_blk [0:0];
	wire [7:0]  dummy_din8 [0:0];
	wire [15:0] dummy_din16 [0:0];
	assign dummy_lba[0]   = 32'd0;
	assign dummy_blk[0]   = 6'd0;
	assign dummy_din8[0]  = 8'd0;
	assign dummy_din16[0] = 16'd0;

	/* verilator lint_off PINCONNECTEMPTY */
	/* verilator lint_off PINMISSING */
	hps_io #(.WIDE(0)) u_hps8 (
		.clk_sys        (clk_core),
		.HPS_BUS        (hps_bus),
		.kv260_hps_in   (hps_to_core),
		.kv260_hps_out  (core_to_hps_8),
		.sdram_sz       (sd8),
		.ioctl_download (dl8),
		.ioctl_index    (idx8),
		.ioctl_wr       (wr8),
		.ioctl_addr     (addr8),
		.ioctl_dout     (dout8),
		.ioctl_wait     (core_wait),
		.sd_lba         (dummy_lba),
		.sd_blk_cnt     (dummy_blk),
		.sd_rd          (1'b0),
		.sd_wr          (1'b0),
		.sd_buff_din    (dummy_din8),
		.info_req       (1'b0),
		.info           (8'd0)
	);

	hps_io #(.WIDE(1)) u_hps16 (
		.clk_sys        (clk_core),
		.HPS_BUS        (hps_bus),
		.kv260_hps_in   (hps_to_core),
		.kv260_hps_out  (core_to_hps_16),
		.sdram_sz       (sd16),
		.ioctl_download (dl16),
		.ioctl_index    (idx16),
		.ioctl_wr       (wr16),
		.ioctl_addr     (addr16),
		.ioctl_dout     (dout16),
		.ioctl_wait     (core_wait),
		.sd_lba         (dummy_lba),
		.sd_blk_cnt     (dummy_blk),
		.sd_rd          (1'b0),
		.sd_wr          (1'b0),
		.sd_buff_din    (dummy_din16),
		.info_req       (1'b0),
		.info           (8'd0)
	);
	/* verilator lint_on PINMISSING */
	/* verilator lint_on PINCONNECTEMPTY */

	assign core_dl       = wide_sel ? dl16 : dl8;
	assign core_idx      = wide_sel ? idx16 : idx8;
	assign core_addr     = wide_sel ? addr16 : addr8;
	assign core_dout     = wide_sel ? dout16 : {8'd0, dout8};
	assign core_wr       = wide_sel ? wr16 : wr8;
	assign core_sdram_sz = wide_sel ? sd16 : sd8;
endmodule

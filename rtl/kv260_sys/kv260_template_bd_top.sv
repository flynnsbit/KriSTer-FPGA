`timescale 1ns / 1ps
// kv260_template_bd_top.sv - Full ZynqMP KV260 top-level integrating:
//   - kv260_clk_rst (49.1525 MHz clk_sys, 148.5 MHz clk_dp, 24.576 MHz clk_aud)
//   - CEA-861 1920x1080@60 DisplayPort live video timing generator
//   - IEC 60958 / AES3 48 kHz DisplayPort live audio packetizer (TREADY-paced)
//   - kv260_sys_top (mister_template_emu + hps_io v2 + ddram_axi + sdram_bridge + ascal + gamma + crt + osd + audio_lpf)
//
// DDR4 Safety: DDRAM (0x4000_0000..0x41FF_FFFF) & SDRAM (0x4200_0000..0x43FF_FFFF)
// are strictly hardware-masked inside KV260's 64 MB reserved-memory region dirtfox_rom@40000000.

module kv260_template_bd_top #(
	parameter int FB_W = 640,
	parameter int FB_H = 256
) (
	input  wire        pl_clk0,
	input  wire        pl_clk1,
	input  wire        pl_resetn,

	output wire        clk_sys_out,
	output wire        rst_sys_n_out,
	output wire        clk_dp_out,
	output wire        clk_aud_out,
	output wire        clk_ddram_out,

	// ZynqMP PS AXI4-Lite Slave (14-bit byte address = 16 KB window @ 0x8000_0000)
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

	// HP0 64-bit AXI4 Master (DDRAM: 0x4000_0000..0x41FF_FFFF)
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

	// HP1 64-bit AXI4 Master (SDRAM L1 cache: 0x4200_0000..0x43FF_FFFF)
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

	// DisplayPort Live Video (1080p60 @ 148.5 MHz)
	output wire [35:0] dp_live_video_in_pixel1,
	output reg         dp_live_video_in_hsync,
	output reg         dp_live_video_in_vsync,
	output reg         dp_live_video_in_de,

	// DisplayPort Live Audio (48 kHz IEC 60958 @ 24.576 MHz)
	output reg  [31:0] dp_s_axis_audio_tdata,
	output reg         dp_s_axis_audio_tid,
	output reg         dp_s_axis_audio_tvalid,
	input  wire        dp_s_axis_audio_tready
);

	// =========================================================================
	// 1. Clocks & Resets (49.1525 MHz clk_sys, 148.5 MHz clk_dp, 24.576 MHz clk_aud)
	// =========================================================================
	wire clk_sys, clk_dp, rst_sys, rst_dp;
	/* verilator lint_off UNUSEDSIGNAL */
	wire pll_locked;
	/* verilator lint_on UNUSEDSIGNAL */

	kv260_clk_rst u_clk (
		.pl_clk0    (pl_clk0),
		.pl_clk1    (pl_clk1),
		.pl_resetn  (pl_resetn),
		.clk_sys    (clk_sys),
		.clk_dp     (clk_dp),
		.rst_sys    (rst_sys),
		.rst_dp     (rst_dp),
		.pll_locked (pll_locked)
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
		.I   (clk_sys),
		.CE  (1'b1),
		.CLR (1'b0),
		.O   (clk_aud)
	);
`endif
	assign clk_aud_out = clk_aud;

	// =========================================================================
	// 2. CEA-861 1920x1080@60 Timing Generator (clk_dp = 148.5 MHz)
	// =========================================================================
	localparam [11:0] H_ACTIVE = 12'd1920;
	localparam [11:0] H_FP     = 12'd88;
	localparam [11:0] H_SYNC   = 12'd44;
	localparam [11:0] H_TOTAL  = 12'd2200;

	localparam [10:0] V_ACTIVE = 11'd1080;
	localparam [10:0] V_FP     = 11'd4;
	localparam [10:0] V_SYNC   = 11'd5;
	localparam [10:0] V_TOTAL  = 11'd1125;

	reg [11:0] hcnt;
	reg [10:0] vcnt;
	wire h_last  = (hcnt == H_TOTAL - 12'd1);
	wire v_last  = (vcnt == V_TOTAL - 11'd1);
	wire hsync_w = (hcnt >= H_ACTIVE + H_FP) && (hcnt < H_ACTIVE + H_FP + H_SYNC);
	wire vsync_w = (vcnt >= V_ACTIVE + V_FP) && (vcnt < V_ACTIVE + V_FP + V_SYNC);
	wire de_w    = (hcnt < H_ACTIVE) && (vcnt < V_ACTIVE);

	always @(posedge clk_dp) begin
		if (rst_dp) begin
			hcnt <= 12'd0;
			vcnt <= 11'd0;
		end else if (h_last) begin
			hcnt <= 12'd0;
			vcnt <= v_last ? 11'd0 : (vcnt + 11'd1);
		end else begin
			hcnt <= hcnt + 12'd1;
		end
	end

	// 9-cycle sync delay matching kv260_sys_top video latency (ascal 8 cyc + gamma 1 cyc)
	reg [8:0] hs_d, vs_d, de_d;
	always @(posedge clk_dp) begin
		if (rst_dp) begin
			hs_d <= 9'd0;
			vs_d <= 9'd0;
			de_d <= 9'd0;
		end else begin
			hs_d <= {hs_d[7:0], hsync_w};
			vs_d <= {vs_d[7:0], vsync_w};
			de_d <= {de_d[7:0], de_w};
		end
	end

	// =========================================================================
	// 3. 48 kHz Audio Tick (clk_sys / 1024 = 48.0005 kHz)
	// =========================================================================
	reg [9:0] aud_div;
	wire aud_sample_en = (aud_div == 10'd0);
	always @(posedge clk_sys) begin
		if (rst_sys) aud_div <= 10'd0;
		else         aud_div <= aud_div + 10'd1;
	end

	// =========================================================================
	// 4. kv260_sys_top (Template_MiSTer/sys + mister_template_emu)
	// =========================================================================
	wire [7:0] dp_r, dp_g, dp_b;
	/* verilator lint_off UNUSEDSIGNAL */
	wire        dp_valid, ascal_cfg_ready, aud_out_valid;
	wire [31:0] emu_diag;
	/* verilator lint_on UNUSEDSIGNAL */
	wire signed [15:0] aud_out_l, aud_out_r;

	kv260_sys_top #(
		.FB_W                (FB_W),
		.FB_H                (FB_H),
		.DDRAM_BASE_ADDR     (32'h4000_0000),
		.DDRAM_APERTURE_MASK (32'h01FF_FFFF),
		.SDRAM_BASE_ADDR     (32'h4200_0000),
		.SDRAM_APERTURE_MASK (32'h01FF_FFFF)
	) u_sys_top (
		.clk_sys             (clk_sys),
		.rst_sys             (rst_sys),
		.clk_dp              (clk_dp),
		.rst_dp              (rst_dp),
		.aud_sample_en       (aud_sample_en),

		.s_axi_awaddr        (s_axi_awaddr),
		.s_axi_awvalid       (s_axi_awvalid),
		.s_axi_awready       (s_axi_awready),
		.s_axi_wdata         (s_axi_wdata),
		.s_axi_wstrb         (s_axi_wstrb),
		.s_axi_wvalid        (s_axi_wvalid),
		.s_axi_wready        (s_axi_wready),
		.s_axi_bresp         (s_axi_bresp),
		.s_axi_bvalid        (s_axi_bvalid),
		.s_axi_bready        (s_axi_bready),
		.s_axi_araddr        (s_axi_araddr),
		.s_axi_arvalid       (s_axi_arvalid),
		.s_axi_arready       (s_axi_arready),
		.s_axi_rdata         (s_axi_rdata),
		.s_axi_rresp         (s_axi_rresp),
		.s_axi_rvalid        (s_axi_rvalid),
		.s_axi_rready        (s_axi_rready),

		.m_axi_ddram_awid    (m_axi_ddram_awid),
		.m_axi_ddram_awaddr  (m_axi_ddram_awaddr),
		.m_axi_ddram_awlen   (m_axi_ddram_awlen),
		.m_axi_ddram_awsize  (m_axi_ddram_awsize),
		.m_axi_ddram_awburst (m_axi_ddram_awburst),
		.m_axi_ddram_awcache (m_axi_ddram_awcache),
		.m_axi_ddram_awprot  (m_axi_ddram_awprot),
		.m_axi_ddram_awvalid (m_axi_ddram_awvalid),
		.m_axi_ddram_awready (m_axi_ddram_awready),
		.m_axi_ddram_wdata   (m_axi_ddram_wdata),
		.m_axi_ddram_wstrb   (m_axi_ddram_wstrb),
		.m_axi_ddram_wlast   (m_axi_ddram_wlast),
		.m_axi_ddram_wvalid  (m_axi_ddram_wvalid),
		.m_axi_ddram_wready  (m_axi_ddram_wready),
		.m_axi_ddram_bid     (m_axi_ddram_bid),
		.m_axi_ddram_bresp   (m_axi_ddram_bresp),
		.m_axi_ddram_bvalid  (m_axi_ddram_bvalid),
		.m_axi_ddram_bready  (m_axi_ddram_bready),
		.m_axi_ddram_arid    (m_axi_ddram_arid),
		.m_axi_ddram_araddr  (m_axi_ddram_araddr),
		.m_axi_ddram_arlen   (m_axi_ddram_arlen),
		.m_axi_ddram_arsize  (m_axi_ddram_arsize),
		.m_axi_ddram_arburst (m_axi_ddram_arburst),
		.m_axi_ddram_arcache (m_axi_ddram_arcache),
		.m_axi_ddram_arprot  (m_axi_ddram_arprot),
		.m_axi_ddram_arvalid (m_axi_ddram_arvalid),
		.m_axi_ddram_arready (m_axi_ddram_arready),
		.m_axi_ddram_rid     (m_axi_ddram_rid),
		.m_axi_ddram_rresp   (m_axi_ddram_rresp),
		.m_axi_ddram_rdata   (m_axi_ddram_rdata),
		.m_axi_ddram_rlast   (m_axi_ddram_rlast),
		.m_axi_ddram_rvalid  (m_axi_ddram_rvalid),
		.m_axi_ddram_rready  (m_axi_ddram_rready),

		.m_axi_sdram_awid    (m_axi_sdram_awid),
		.m_axi_sdram_awaddr  (m_axi_sdram_awaddr),
		.m_axi_sdram_awlen   (m_axi_sdram_awlen),
		.m_axi_sdram_awsize  (m_axi_sdram_awsize),
		.m_axi_sdram_awburst (m_axi_sdram_awburst),
		.m_axi_sdram_awcache (m_axi_sdram_awcache),
		.m_axi_sdram_awprot  (m_axi_sdram_awprot),
		.m_axi_sdram_awvalid (m_axi_sdram_awvalid),
		.m_axi_sdram_awready (m_axi_sdram_awready),
		.m_axi_sdram_wdata   (m_axi_sdram_wdata),
		.m_axi_sdram_wstrb   (m_axi_sdram_wstrb),
		.m_axi_sdram_wlast   (m_axi_sdram_wlast),
		.m_axi_sdram_wvalid  (m_axi_sdram_wvalid),
		.m_axi_sdram_wready  (m_axi_sdram_wready),
		.m_axi_sdram_bid     (m_axi_sdram_bid),
		.m_axi_sdram_bresp   (m_axi_sdram_bresp),
		.m_axi_sdram_bvalid  (m_axi_sdram_bvalid),
		.m_axi_sdram_bready  (m_axi_sdram_bready),
		.m_axi_sdram_arid    (m_axi_sdram_arid),
		.m_axi_sdram_araddr  (m_axi_sdram_araddr),
		.m_axi_sdram_arlen   (m_axi_sdram_arlen),
		.m_axi_sdram_arsize  (m_axi_sdram_arsize),
		.m_axi_sdram_arburst (m_axi_sdram_arburst),
		.m_axi_sdram_arcache (m_axi_sdram_arcache),
		.m_axi_sdram_arprot  (m_axi_sdram_arprot),
		.m_axi_sdram_arvalid (m_axi_sdram_arvalid),
		.m_axi_sdram_arready (m_axi_sdram_arready),
		.m_axi_sdram_rid     (m_axi_sdram_rid),
		.m_axi_sdram_rresp   (m_axi_sdram_rresp),
		.m_axi_sdram_rdata   (m_axi_sdram_rdata),
		.m_axi_sdram_rlast   (m_axi_sdram_rlast),
		.m_axi_sdram_rvalid  (m_axi_sdram_rvalid),
		.m_axi_sdram_rready  (m_axi_sdram_rready),

		.dp_hcnt             (hcnt),
		.dp_vcnt             (vcnt),
		.dp_h_last           (h_last),
		.dp_v_last           (v_last),
		.dp_de               (de_w),
		.dp_out_w            (H_ACTIVE),
		.dp_out_h            ({1'b0, V_ACTIVE}),

		.dp_r                (dp_r),
		.dp_g                (dp_g),
		.dp_b                (dp_b),
		.dp_valid            (dp_valid),
		.ascal_cfg_ready     (ascal_cfg_ready),

		.aud_out_valid       (aud_out_valid),
		.aud_out_l           (aud_out_l),
		.aud_out_r           (aud_out_r),
		.emu_diag            (emu_diag),
		.clk_ddram_out       (clk_ddram_out)
	);

	// Output register stage for DP Live Video (ZynqMP DPSUB 36-bit RGB packing)
	reg [7:0] vid_r, vid_g, vid_b;
	always @(posedge clk_dp) begin
		if (rst_dp) begin
			vid_r                  <= 8'd0;
			vid_g                  <= 8'd0;
			vid_b                  <= 8'd0;
			dp_live_video_in_hsync <= 1'b0;
			dp_live_video_in_vsync <= 1'b0;
			dp_live_video_in_de    <= 1'b0;
		end else begin
			vid_r                  <= de_d[8] ? dp_r : 8'd0;
			vid_g                  <= de_d[8] ? dp_g : 8'd0;
			vid_b                  <= de_d[8] ? dp_b : 8'd0;
			dp_live_video_in_hsync <= hs_d[8];
			dp_live_video_in_vsync <= vs_d[8];
			dp_live_video_in_de    <= de_d[8];
		end
	end
	assign dp_live_video_in_pixel1 = {vid_r, 4'b0, vid_g, 4'b0, vid_b, 4'b0};

	// =========================================================================
	// 5. IEC 60958 / AES3 DisplayPort Live Audio Packetizer (TREADY-paced)
	//    Uses proven 3-FF toggle CDC + mid-period sample latch (kv260_dp_audio)
	// =========================================================================
	reg signed [15:0] hold_l, hold_r;
	reg               aud_tgl;
	always @(posedge clk_sys) begin
		if (rst_sys) begin
			hold_l  <= 16'sd0;
			hold_r  <= 16'sd0;
			aud_tgl <= 1'b0;
		end else if (aud_out_valid) begin
			hold_l  <= aud_out_l;
			hold_r  <= aud_out_r;
			aud_tgl <= ~aud_tgl;
		end
	end

	(* ASYNC_REG = "TRUE" *) reg [2:0] tgl_a;
	reg [8:0] aud_dly;
	reg       aud_dly_run;
	always @(posedge clk_aud) begin
		if (rst_sys) begin
			tgl_a       <= 3'd0;
			aud_dly     <= 9'd0;
			aud_dly_run <= 1'b0;
		end else begin
			tgl_a <= {tgl_a[1:0], aud_tgl};
			if (tgl_a[2] ^ tgl_a[1]) begin
				aud_dly     <= 9'd0;
				aud_dly_run <= 1'b1;
			end else if (aud_dly_run) begin
				aud_dly <= aud_dly + 9'd1;
			end
		end
	end
	wire aud_sample_stb = aud_dly_run && (aud_dly == 9'd250);

	reg signed [15:0] a_l, a_r;
	reg               a_new;
	always @(posedge clk_aud) begin
		if (rst_sys) begin
			a_l   <= 16'sd0;
			a_r   <= 16'sd0;
			a_new <= 1'b0;
		end else begin
			a_new <= aud_sample_stb;
			if (aud_sample_stb) begin
				a_l <= hold_l;
				a_r <= hold_r;
			end
		end
	end

	localparam [3:0] PRE_B = 4'b0001, PRE_M = 4'b0010, PRE_W = 4'b0011;
	function automatic [31:0] iec_subframe(input [3:0] pre, input signed [15:0] s, input c);
		reg [31:0] w;
		begin
			w = {1'b0, c, 1'b0, 1'b0, s, 8'd0, pre};
			w[31] = ^w[30:4];
			iec_subframe = w;
		end
	endfunction

	reg [7:0] aud_frm;
	reg       aud_chan;
	reg       aud_started;
	wire      cs_bit = (aud_frm == 8'd25);
	wire [7:0] next_frm = (aud_frm == 8'd191) ? 8'd0 : (aud_frm + 8'd1);

	always @(posedge clk_aud) begin
		if (rst_sys) begin
			aud_frm                <= 8'd0;
			aud_chan               <= 1'b0;
			aud_started            <= 1'b0;
			dp_s_axis_audio_tvalid <= 1'b0;
			dp_s_axis_audio_tid    <= 1'b0;
			dp_s_axis_audio_tdata  <= 32'd0;
		end else begin
			if (!aud_started && a_new) begin
				aud_started            <= 1'b1;
				dp_s_axis_audio_tvalid <= 1'b1;
				dp_s_axis_audio_tid    <= 1'b0;
				dp_s_axis_audio_tdata  <= iec_subframe(PRE_B, a_l, 1'b0);
				aud_chan               <= 1'b0;
			end else if (aud_started && dp_s_axis_audio_tready) begin
				if (!aud_chan) begin
					aud_chan              <= 1'b1;
					dp_s_axis_audio_tid   <= 1'b1;
					dp_s_axis_audio_tdata <= iec_subframe(PRE_W, a_r, cs_bit);
				end else begin
					aud_chan              <= 1'b0;
					aud_frm               <= next_frm;
					dp_s_axis_audio_tid   <= 1'b0;
					dp_s_axis_audio_tdata <= iec_subframe((next_frm == 8'd0) ? PRE_B : PRE_M, a_l, (next_frm == 8'd25));
				end
			end
		end
	end

endmodule

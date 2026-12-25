`timescale 1ns / 1ps
// kv260_mister_sys_top.sv - Upstream MiSTer-devel drop-in top-level (same port list as kv260_sys_top).
// Bridges full kv260_hps_io v2 signals (ioctl, joysticks, PS/2, SD, RTC) via kv260_hps_pkg.
//
// Connects ZynqMP PS AXI4-Lite (16 KB) & HP AXI4 DDR4 masters to:
//   - kv260_hps_io v2       (AXI-Lite 0x0000..0x0FFF)
//   - kv260_gamma_lut       (AXI-Lite 0x1000..0x10FF)
//   - Platform video/audio  (AXI-Lite 0x2000..0x20FF: CRT, OSD, Audio LPF, ascal rotate)
//   - kv260_ddram_axi       (HP0 64-bit AXI4 Master -> MiSTer DDRAM_*)
//   - kv260_sdram_bridge    (HP1 64-bit AXI4 Master -> MiSTer SDRAM_* 1-cycle L1 cache)
//   - kv260_ascal           (CLK_VIDEO/CE_PIXEL CDC + TATE 90/270 + AR pillarbox/letterbox)
//   - kv260_crt_filter      (scanline / aperture grille / slot mask)
//   - kv260_osd_overlay     (40x16 hardware OSD overlay)
//   - kv260_audio_lpf       (48 kHz 2-pole IIR LPF + gain/mono/mute)
//   - Standard MiSTer 'emu' module instantiated directly!

module kv260_sys_top #(
	parameter int        FB_W                = 640,
	parameter int        FB_H                = 256,
	parameter [31:0]     DDRAM_BASE_ADDR     = 32'h4000_0000,
	parameter [31:0]     DDRAM_APERTURE_MASK = 32'h01FF_FFFF,
	parameter [31:0]     SDRAM_BASE_ADDR     = 32'h4200_0000,
	parameter [31:0]     SDRAM_APERTURE_MASK = 32'h01FF_FFFF
) (
	// Clocks & Resets
	input  wire        clk_sys,         // 50 MHz system/AXI-Lite clock (drives emu CLK_50M)
	input  wire        rst_sys,
	input  wire        clk_dp,          // DisplayPort / HDMI pixel clock
	input  wire        rst_dp,
	input  wire        aud_sample_en,   // 48 kHz audio sample strobe in clk_sys domain

	// ZynqMP PS AXI4-Lite Slave (14-bit byte address = 16 KB window)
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

	// HP1 64-bit AXI4 Master (SDRAM L1 cache bridge)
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

	// DisplayPort / HDMI live raster timing in (clk_dp domain)
	input  wire [11:0] dp_out_w,
	input  wire [11:0] dp_out_h,
	input  wire [11:0] dp_hcnt,
	input  wire [10:0] dp_vcnt,
	input  wire        dp_de,
	input  wire        dp_h_last,
	input  wire        dp_v_last,

	// DisplayPort / HDMI live RGB888 video out (clk_dp domain)
	output wire [7:0]  dp_r,
	output wire [7:0]  dp_g,
	output wire [7:0]  dp_b,
	output wire        dp_valid,
	output wire        ascal_cfg_ready,

	// DisplayPort / HDMI 48 kHz filtered stereo audio out (clk_sys domain)
	output wire        aud_out_valid,
	output wire signed [15:0] aud_out_l,
	output wire signed [15:0] aud_out_r,

	// Core self-test / diagnostic visibility & DDRAM clock export for AXI SmartConnect CDC
	output wire [31:0] emu_diag,
	output wire        clk_ddram_out
);

	// =========================================================================
	// 1. Registered AXI4-Lite 3-way router (0x0000 hps_io, 0x1000 gamma, 0x2000 sys, 0x3000 DECERR)
	//    Deadlock-free for AW-before-W, W-before-AW, and simultaneous AW+W; all 3 slaves in clk_sys.
	// =========================================================================
	wire        hps_awready, hps_wready, hps_bvalid, hps_arready, hps_rvalid;
	wire [1:0]  hps_bresp, hps_rresp;
	wire [31:0] hps_rdata;

	wire        gam_awready, gam_wready, gam_bvalid, gam_arready, gam_rvalid;
	wire [1:0]  gam_bresp, gam_rresp;
	wire [31:0] gam_rdata;

	reg         sys_awready, sys_wready, sys_bvalid, sys_rvalid;
	wire        sys_arready = !sys_rvalid;
	reg  [31:0] sys_rdata;

	// Registered write channel router
	reg        wr_aw_lat, wr_w_lat;
	reg [13:0] wr_aw_addr_r;
	reg [31:0] wr_w_data_r;
	reg [3:0]  wr_w_strb_r;
	reg        wr_in_flight;
	reg [1:0]  wr_sel;
	reg        wr_sub_aw_done, wr_sub_w_done;
	reg        wr_decerr_bvalid;

	assign s_axi_awready = !wr_aw_lat && !wr_in_flight;
	assign s_axi_wready  = !wr_w_lat  && !wr_in_flight;

	wire sub_wr_hps_awvalid   = wr_in_flight && (wr_sel == 2'b00) && !wr_sub_aw_done;
	wire sub_wr_hps_wvalid    = wr_in_flight && (wr_sel == 2'b00) && !wr_sub_w_done;
	wire sub_wr_gam_awvalid   = wr_in_flight && (wr_sel == 2'b01) && !wr_sub_aw_done;
	wire sub_wr_gam_wvalid    = wr_in_flight && (wr_sel == 2'b01) && !wr_sub_w_done;
	wire sub_wr_sys_awvalid   = wr_in_flight && (wr_sel == 2'b10) && !wr_sub_aw_done;
	wire sub_wr_sys_wvalid    = wr_in_flight && (wr_sel == 2'b10) && !wr_sub_w_done;

	wire cur_wr_awready = (wr_sel == 2'b00) ? hps_awready :
	                      (wr_sel == 2'b01) ? gam_awready :
	                      (wr_sel == 2'b10) ? sys_awready : 1'b1;
	wire cur_wr_wready  = (wr_sel == 2'b00) ? hps_wready  :
	                      (wr_sel == 2'b01) ? gam_wready  :
	                      (wr_sel == 2'b10) ? sys_wready  : 1'b1;

	assign s_axi_bvalid = wr_in_flight ? (
	                      (wr_sel == 2'b00) ? hps_bvalid :
	                      (wr_sel == 2'b01) ? gam_bvalid :
	                      (wr_sel == 2'b10) ? sys_bvalid : wr_decerr_bvalid) : 1'b0;
	assign s_axi_bresp  = (wr_sel == 2'b00) ? hps_bresp  :
	                      (wr_sel == 2'b01) ? gam_bresp  :
	                      (wr_sel == 2'b10) ? 2'b00      : 2'b11; // DECERR on 0x3000..0x3FFF

	// Registered read channel router
	reg        rd_in_flight;
	reg [1:0]  rd_sel;
	reg [11:0] rd_ar_addr_r;
	reg        rd_sub_ar_done;
	reg        rd_decerr_rvalid;

	assign s_axi_arready = !rd_in_flight;

	wire sub_rd_hps_arvalid = rd_in_flight && (rd_sel == 2'b00) && !rd_sub_ar_done;
	wire sub_rd_gam_arvalid = rd_in_flight && (rd_sel == 2'b01) && !rd_sub_ar_done;
	wire sub_rd_sys_arvalid = rd_in_flight && (rd_sel == 2'b10) && !rd_sub_ar_done;

	wire cur_rd_arready = (rd_sel == 2'b00) ? hps_arready :
	                      (rd_sel == 2'b01) ? gam_arready :
	                      (rd_sel == 2'b10) ? sys_arready : 1'b1;

	assign s_axi_rvalid = rd_in_flight ? (
	                      (rd_sel == 2'b00) ? hps_rvalid :
	                      (rd_sel == 2'b01) ? gam_rvalid :
	                      (rd_sel == 2'b10) ? sys_rvalid : rd_decerr_rvalid) : 1'b0;
	assign s_axi_rdata  = (rd_sel == 2'b00) ? hps_rdata  :
	                      (rd_sel == 2'b01) ? gam_rdata  :
	                      (rd_sel == 2'b10) ? sys_rdata  : 32'h0000_0000;
	assign s_axi_rresp  = (rd_sel == 2'b00) ? hps_rresp  :
	                      (rd_sel == 2'b01) ? gam_rresp  :
	                      (rd_sel == 2'b10) ? 2'b00      : 2'b11; // DECERR on 0x3000..0x3FFF

	always @(posedge clk_sys) begin
		if (rst_sys) begin
			wr_aw_lat        <= 1'b0;
			wr_w_lat         <= 1'b0;
			wr_aw_addr_r     <= 14'd0;
			wr_w_data_r      <= 32'd0;
			wr_w_strb_r      <= 4'd0;
			wr_in_flight     <= 1'b0;
			wr_sel           <= 2'b00;
			wr_sub_aw_done   <= 1'b0;
			wr_sub_w_done    <= 1'b0;
			wr_decerr_bvalid <= 1'b0;

			rd_in_flight     <= 1'b0;
			rd_sel           <= 2'b00;
			rd_ar_addr_r     <= 12'd0;
			rd_sub_ar_done   <= 1'b0;
			rd_decerr_rvalid <= 1'b0;
		end else begin
			// Write router FSM
			if (!wr_in_flight) begin
				if (s_axi_awvalid && s_axi_awready) begin
					wr_aw_lat    <= 1'b1;
					wr_aw_addr_r <= s_axi_awaddr;
				end
				if (s_axi_wvalid && s_axi_wready) begin
					wr_w_lat    <= 1'b1;
					wr_w_data_r <= s_axi_wdata;
					wr_w_strb_r <= s_axi_wstrb;
				end
				if ((wr_aw_lat || (s_axi_awvalid && s_axi_awready)) &&
				    (wr_w_lat  || (s_axi_wvalid  && s_axi_wready))) begin
					wr_aw_lat      <= 1'b0;
					wr_w_lat       <= 1'b0;
					wr_in_flight   <= 1'b1;
					wr_sel         <= wr_aw_lat ? wr_aw_addr_r[13:12] : s_axi_awaddr[13:12];
					wr_sub_aw_done <= 1'b0;
					wr_sub_w_done  <= 1'b0;
					if ((wr_aw_lat ? wr_aw_addr_r[13:12] : s_axi_awaddr[13:12]) == 2'b11) begin
						wr_sub_aw_done   <= 1'b1;
						wr_sub_w_done    <= 1'b1;
						wr_decerr_bvalid <= 1'b1;
					end
				end
			end else begin
				if (!wr_sub_aw_done && cur_wr_awready)
					wr_sub_aw_done <= 1'b1;
				if (!wr_sub_w_done && cur_wr_wready)
					wr_sub_w_done <= 1'b1;
				if (s_axi_bvalid && s_axi_bready) begin
					wr_in_flight     <= 1'b0;
					wr_decerr_bvalid <= 1'b0;
				end
			end

			// Read router FSM
			if (!rd_in_flight) begin
				if (s_axi_arvalid && s_axi_arready) begin
					rd_in_flight   <= 1'b1;
					rd_sel         <= s_axi_araddr[13:12];
					rd_ar_addr_r   <= s_axi_araddr[11:0];
					rd_sub_ar_done <= 1'b0;
					if (s_axi_araddr[13:12] == 2'b11) begin
						rd_sub_ar_done   <= 1'b1;
						rd_decerr_rvalid <= 1'b1;
					end
				end
			end else begin
				if (!rd_sub_ar_done && cur_rd_arready)
					rd_sub_ar_done <= 1'b1;
				if (s_axi_rvalid && s_axi_rready) begin
					rd_in_flight     <= 1'b0;
					rd_decerr_rvalid <= 1'b0;
				end
			end
		end
	end

	// =========================================================================
	// 2. Platform Control Registers (0x2000..0x20FF)
	// =========================================================================
	reg [7:0]  crt_ctrl_reg;
	reg [7:0]  osd_ctrl_reg;
	reg        osd_wr_en_reg;
	reg [9:0]  osd_wr_addr_reg;
	reg [15:0] osd_wr_data_reg;
	reg [1:0]  aud_lpf_mode_reg;
	reg        aud_mono_reg;
	reg        aud_mute_reg;
	reg        aud_test_tone_reg;
	reg [15:0] aud_vol_l_reg;
	reg [15:0] aud_vol_r_reg;
	reg        pcm_fifo_clr_reg;
	reg        aud_peak_clr_reg;
	wire       pcm_fifo_pop;
	reg [31:0] pcm_fifo_dout;
	reg [11:0] pcm_fifo_cnt;
	wire       pcm_fifo_empty = (pcm_fifo_cnt == 12'd0);
	wire       pcm_fifo_full  = (pcm_fifo_cnt == 12'd2048);
	reg [7:0]  pcm_fifo_ovf;
	reg [15:0] aud_peak_l, aud_peak_r;
	reg [5:0]  ascal_ctrl_reg; // [1:0]=rot, [2]=rot_ovr, [5:4]=filter_mode (00=NN,01=SharpBL,10=BL)
	reg        sdram_flush_req_reg;
	reg        sdram_flush_done_lat;
	wire       sdram_flush_done;
	wire       ddram_axi_err;
	wire       sdram_axi_err;

	wire [11:0] ascal_meas_w, ascal_meas_h;
	// 2-FF CDC for ascal_meas_w / ascal_meas_h (clk_dp -> clk_sys)
	(* ASYNC_REG = "TRUE" *) reg [11:0] ascal_meas_w_s0, ascal_meas_w_s1;
	(* ASYNC_REG = "TRUE" *) reg [11:0] ascal_meas_h_s0, ascal_meas_h_s1;
	always @(posedge clk_sys) begin
		if (rst_sys) begin
			ascal_meas_w_s0 <= 12'd0; ascal_meas_w_s1 <= 12'd0;
			ascal_meas_h_s0 <= 12'd0; ascal_meas_h_s1 <= 12'd0;
		end else begin
			ascal_meas_w_s0 <= ascal_meas_w;
			ascal_meas_w_s1 <= ascal_meas_w_s0;
			ascal_meas_h_s0 <= ascal_meas_h;
			ascal_meas_h_s1 <= ascal_meas_h_s0;
		end
	end

	// Hardware Core-FPS & Frame-Time Telemetry Counter (clk_sys cycles between core_vga_vs rising edges)
	(* ASYNC_REG = "TRUE" *) reg core_vs_s0, core_vs_s1, core_vs_s2;
	reg [31:0] core_ftime_cnt, core_ftime_lat, core_frame_cnt;
	always @(posedge clk_sys) begin
		if (rst_sys) begin
			core_vs_s0     <= 1'b0;
			core_vs_s1     <= 1'b0;
			core_vs_s2     <= 1'b0;
			core_ftime_cnt <= 32'd0;
			core_ftime_lat <= 32'd0;
			core_frame_cnt <= 32'd0;
		end else begin
			core_vs_s0 <= core_vga_vs;
			core_vs_s1 <= core_vs_s0;
			core_vs_s2 <= core_vs_s1;
			if (core_vs_s1 && !core_vs_s2) begin
				if (core_frame_cnt != 32'd0)
					core_ftime_lat <= core_ftime_cnt;
				core_ftime_cnt <= 32'd1;
				core_frame_cnt <= core_frame_cnt + 32'd1;
			end else if (core_ftime_cnt != 32'hFFFF_FFFF) begin
				core_ftime_cnt <= core_ftime_cnt + 32'd1;
			end
		end
	end

	reg        sys_aw_seen, sys_w_seen;
	reg [7:0]  sys_aw_addr_lat;
	/* verilator lint_off UNUSEDSIGNAL */
	reg [31:0] sys_w_data_lat;
	/* verilator lint_on UNUSEDSIGNAL */

	always @(posedge clk_sys) begin
		if (rst_sys) begin
			sys_awready          <= 1'b0;
			sys_wready           <= 1'b0;
			sys_bvalid           <= 1'b0;
			sys_rvalid           <= 1'b0;
			sys_rdata            <= 32'd0;
			sys_aw_seen          <= 1'b0;
			sys_w_seen           <= 1'b0;
			sys_aw_addr_lat      <= 8'd0;
			sys_w_data_lat       <= 32'd0;
			crt_ctrl_reg         <= 8'd0;
			osd_ctrl_reg         <= 8'd0;
			osd_wr_en_reg        <= 1'b0;
			osd_wr_addr_reg      <= 10'd0;
			osd_wr_data_reg      <= 16'd0;
			aud_lpf_mode_reg     <= 2'd0;
			aud_mono_reg         <= 1'b0;
			aud_mute_reg         <= 1'b0;
			aud_test_tone_reg    <= 1'b0;
			aud_vol_l_reg        <= 16'h8000; // Unity Q1.15
			aud_vol_r_reg        <= 16'h8000;
			pcm_fifo_clr_reg     <= 1'b0;
			aud_peak_clr_reg     <= 1'b0;
			ascal_ctrl_reg       <= 6'd0;
			sdram_flush_req_reg  <= 1'b0;
			sdram_flush_done_lat <= 1'b0;
		end else begin
			osd_wr_en_reg       <= 1'b0;
			sdram_flush_req_reg <= 1'b0;
			pcm_fifo_clr_reg    <= 1'b0;
			aud_peak_clr_reg    <= 1'b0;
			sys_awready         <= 1'b0;
			sys_wready          <= 1'b0;

			if (sdram_flush_done)
				sdram_flush_done_lat <= 1'b1;

			if (sub_wr_sys_awvalid && !sys_aw_seen && !sys_bvalid) begin
				sys_awready     <= 1'b1;
				sys_aw_seen     <= 1'b1;
				sys_aw_addr_lat <= wr_aw_addr_r[7:0];
			end
			if (sub_wr_sys_wvalid && !sys_w_seen && !sys_bvalid) begin
				sys_wready     <= 1'b1;
				sys_w_seen     <= 1'b1;
				sys_w_data_lat <= wr_w_data_r;
			end
			if (sys_aw_seen && sys_w_seen) begin
				sys_aw_seen <= 1'b0;
				sys_w_seen  <= 1'b0;
				sys_bvalid  <= 1'b1;
				case (sys_aw_addr_lat)
					8'h00: crt_ctrl_reg <= sys_w_data_lat[7:0];
					8'h04: osd_ctrl_reg <= sys_w_data_lat[7:0];
					8'h08: begin
						osd_wr_en_reg   <= 1'b1;
						osd_wr_addr_reg <= sys_w_data_lat[9:0];
						osd_wr_data_reg <= sys_w_data_lat[25:10];
					end
					8'h0C: begin
						aud_lpf_mode_reg  <= sys_w_data_lat[1:0];
						aud_mono_reg      <= sys_w_data_lat[2];
						aud_mute_reg      <= sys_w_data_lat[3];
						aud_test_tone_reg <= sys_w_data_lat[4];
						if (sys_w_data_lat[15:8] != 8'd0)
							aud_vol_l_reg <= {sys_w_data_lat[15:8], 8'h00};
						if (sys_w_data_lat[23:16] != 8'd0)
							aud_vol_r_reg <= {sys_w_data_lat[23:16], 8'h00};
					end
					8'h10: ascal_ctrl_reg <= sys_w_data_lat[5:0];
					8'h1C: begin
						sdram_flush_req_reg <= sys_w_data_lat[0];
						if (sys_w_data_lat[0])
							sdram_flush_done_lat <= 1'b0;
					end
					8'h2C: pcm_fifo_clr_reg <= sys_w_data_lat[0];
					8'h30: aud_peak_clr_reg <= 1'b1;
					default: ;
				endcase
			end
			if (sys_bvalid && (wr_sel == 2'b10) && s_axi_bready)
				sys_bvalid <= 1'b0;

			if (sub_rd_sys_arvalid && sys_arready) begin
				sys_rvalid  <= 1'b1;
				case (rd_ar_addr_r[7:0])
					8'h00: sys_rdata <= {24'd0, crt_ctrl_reg};
					8'h04: sys_rdata <= {24'd0, osd_ctrl_reg};
					8'h0C: sys_rdata <= {8'd0, aud_vol_r_reg[15:8], aud_vol_l_reg[15:8], 3'd0, aud_test_tone_reg, aud_mute_reg, aud_mono_reg, aud_lpf_mode_reg};
					8'h10: sys_rdata <= {26'd0, ascal_ctrl_reg};
					8'h14: sys_rdata <= {8'd0, ascal_meas_h_s1, ascal_meas_w_s1};
					8'h18: sys_rdata <= emu_diag;
					8'h1C: sys_rdata <= {29'd0, sdram_axi_err, ddram_axi_err, sdram_flush_done_lat};
					8'h20: sys_rdata <= core_ftime_lat;
					8'h24: sys_rdata <= core_frame_cnt;
					8'h28: sys_rdata <= pcm_fifo_dout;
					8'h2C: sys_rdata <= {pcm_fifo_ovf, 10'd0, pcm_fifo_full, pcm_fifo_empty, pcm_fifo_cnt};
					8'h30: sys_rdata <= {aud_peak_r, aud_peak_l};
					default: sys_rdata <= 32'h0;
				endcase
			end
			if (sys_rvalid && (rd_sel == 2'b10) && s_axi_rready)
				sys_rvalid <= 1'b0;
		end
	end

	// =========================================================================
	// 3. kv260_hps_io v2
	// =========================================================================
	/* verilator lint_off UNUSEDSIGNAL */
	wire [63:0] hps_status;
	wire [31:0] hps_joy0, hps_joy1, hps_joy2, hps_joy3;
	wire [10:0] hps_ps2_key;
	wire [24:0] hps_ps2_mouse;
	wire        hps_ps2_mouse_strobe;
	wire        hps_ioctl_download, hps_ioctl_wr, hps_ioctl_wr_tog;
	wire [7:0]  hps_ioctl_index;
	wire [26:0] hps_ioctl_addr;
	wire [15:0] hps_ioctl_dout;
	wire [3:0]  hps_img_mounted, hps_img_readonly, hps_sd_ack;
	wire [63:0] hps_img_size;
	wire [7:0]  hps_sd_buff_dout;
	wire [64:0] hps_rtc;
	wire [32:0] hps_timestamp;
	wire [15:0] hps_jl0, hps_jl1, hps_jl2, hps_jl3;
	wire [15:0] hps_jr0, hps_jr1, hps_jr2, hps_jr3;
	wire [8:0]  hps_sp0, hps_sp1, hps_sp2, hps_sp3;
	wire [7:0]  hps_pad0, hps_pad1, hps_pad2, hps_pad3;
	wire [15:0] hps_lg_x, hps_lg_y;
	wire [3:0]  hps_lg_trig;
	wire        hps_uart_tx_ready, hps_uart_rx_valid;
	wire [7:0]  hps_uart_rx_data;
	wire        hps_bk_save_ack;
	wire [8:0]  hps_sd_buff_addr_out;
	wire        hps_sd_buff_wr_out;
	wire        hps_ext_enable;
	wire        hps_ext_fpga;
	wire [15:0] hps_ext_din;
	wire        hps_ext_strobe_tog;
	/* verilator lint_on UNUSEDSIGNAL */

	kv260_hps_pkg::kv260_core_to_hps_t core_to_hps;
	kv260_hps_pkg::kv260_hps_to_core_t hps_to_core;

	kv260_hps_io u_hps_io (
		.clk               (clk_sys),
		.rst               (rst_sys),
		.s_axi_awaddr      (wr_aw_addr_r[11:0]),
		.s_axi_awvalid     (sub_wr_hps_awvalid),
		.s_axi_awready     (hps_awready),
		.s_axi_wdata       (wr_w_data_r),
		.s_axi_wstrb       (wr_w_strb_r),
		.s_axi_wvalid      (sub_wr_hps_wvalid),
		.s_axi_wready      (hps_wready),
		.s_axi_bresp       (hps_bresp),
		.s_axi_bvalid      (hps_bvalid),
		.s_axi_bready      (wr_in_flight && (wr_sel == 2'b00) && s_axi_bready),
		.s_axi_araddr      (rd_ar_addr_r[11:0]),
		.s_axi_arvalid     (sub_rd_hps_arvalid),
		.s_axi_arready     (hps_arready),
		.s_axi_rdata       (hps_rdata),
		.s_axi_rresp       (hps_rresp),
		.s_axi_rvalid      (hps_rvalid),
		.s_axi_rready      (rd_in_flight && (rd_sel == 2'b00) && s_axi_rready),
		.status            (hps_status),
		.joystick_0        (hps_joy0),
		.joystick_1        (hps_joy1),
		.joystick_2        (hps_joy2),
		.joystick_3        (hps_joy3),
		.ps2_key           (hps_ps2_key),
		.ps2_mouse         (hps_ps2_mouse),
		.ps2_mouse_strobe  (hps_ps2_mouse_strobe),
		.ioctl_download    (hps_ioctl_download),
		.ioctl_index       (hps_ioctl_index),
		.ioctl_addr        (hps_ioctl_addr),
		.ioctl_dout        (hps_ioctl_dout),
		.ioctl_wr          (hps_ioctl_wr),
		.ioctl_wr_tog      (hps_ioctl_wr_tog),
		.ioctl_wr_ack      (core_to_hps.ioctl_wr_ack),
		.ioctl_wait        (core_to_hps.ioctl_wait),
		.img_mounted       (hps_img_mounted),
		.img_readonly      (hps_img_readonly),
		.img_size          (hps_img_size),
		.sd_lba_0          (core_to_hps.sd_lba_0),
		.sd_lba_1          (core_to_hps.sd_lba_1),
		.sd_lba_2          (32'd0),
		.sd_lba_3          (32'd0),
		.sd_rd             (core_to_hps.sd_rd),
		.sd_wr             (core_to_hps.sd_wr),
		.sd_ack            (hps_sd_ack),
		.sd_buff_addr      (9'd0),
		.sd_buff_din       (core_to_hps.sd_buff_din),
		.sd_buff_wr        (1'b0),
		.sd_buff_dout      (hps_sd_buff_dout),
		.sd_buff_addr_out  (hps_sd_buff_addr_out),
		.sd_buff_wr_out    (hps_sd_buff_wr_out),
		.rtc               (hps_rtc),
		.timestamp         (hps_timestamp),
		.joystick_l_analog_0(hps_jl0),
		.joystick_l_analog_1(hps_jl1),
		.joystick_l_analog_2(hps_jl2),
		.joystick_l_analog_3(hps_jl3),
		.joystick_r_analog_0(hps_jr0),
		.joystick_r_analog_1(hps_jr1),
		.joystick_r_analog_2(hps_jr2),
		.joystick_r_analog_3(hps_jr3),
		.spinner_0         (hps_sp0),
		.spinner_1         (hps_sp1),
		.spinner_2         (hps_sp2),
		.spinner_3         (hps_sp3),
		.paddle_0          (hps_pad0),
		.paddle_1          (hps_pad1),
		.paddle_2          (hps_pad2),
		.paddle_3          (hps_pad3),
		.lightgun_x        (hps_lg_x),
		.lightgun_y        (hps_lg_y),
		.lightgun_trig     (hps_lg_trig),
		.rumble            (4'd0),
		.uart_tx_data      (8'd0),
		.uart_tx_valid     (1'b0),
		.uart_tx_ready     (hps_uart_tx_ready),
		.uart_rx_data      (hps_uart_rx_data),
		.uart_rx_valid     (hps_uart_rx_valid),
		.uart_rx_ready     (1'b0),
		.info_req          (core_to_hps.info_req),
		.info_code         (core_to_hps.info_code),
		.bk_dirty          (1'b0),
		.bk_save_ack       (hps_bk_save_ack),
		.ext_enable        (hps_ext_enable),
		.ext_fpga          (hps_ext_fpga),
		.ext_din           (hps_ext_din),
		.ext_strobe_tog    (hps_ext_strobe_tog),
		.ext_strobe_ack    (core_to_hps.ext_strobe_ack),
		.ext_dout          (core_to_hps.ext_dout),
		.ext_dout_en       (core_to_hps.ext_dout_en)
	);

	// =========================================================================
	// 4. MiSTer DDRAM & SDRAM AXI4 Bridges
	// =========================================================================
	wire        ddram_clk;
	assign clk_ddram_out = ddram_clk;
	wire        ddram_busy;
	wire [7:0]  ddram_burstcnt;
	wire [28:0] ddram_addr;
	wire [63:0] ddram_dout;
	wire        ddram_dout_ready;
	wire        ddram_rd;
	wire [63:0] ddram_din;
	wire [7:0]  ddram_be;
	wire        ddram_we;

	// 2-FF synchronous reset synchronizer for ddram_clk domain (Xilinx UltraScale+ recommended)
	(* ASYNC_REG = "TRUE" *) reg [1:0] rst_ddram_sync;
	always @(posedge ddram_clk) begin
		rst_ddram_sync <= {rst_ddram_sync[0], rst_sys};
	end

	kv260_ddram_axi #(
		.BASE_ADDR     (DDRAM_BASE_ADDR),
		.APERTURE_MASK (DDRAM_APERTURE_MASK)
	) u_ddram_axi (
		.DDRAM_CLK       (ddram_clk),
		.rst             (rst_ddram_sync[1]),
		.DDRAM_BUSY      (ddram_busy),
		.DDRAM_BURSTCNT  (ddram_burstcnt),
		.DDRAM_ADDR      (ddram_addr),
		.DDRAM_DOUT      (ddram_dout),
		.DDRAM_DOUT_READY(ddram_dout_ready),
		.DDRAM_RD        (ddram_rd),
		.DDRAM_DIN       (ddram_din),
		.DDRAM_BE        (ddram_be),
		.DDRAM_WE        (ddram_we),
		.axi_err         (ddram_axi_err),
		.m_axi_awid      (m_axi_ddram_awid),
		.m_axi_awaddr    (m_axi_ddram_awaddr),
		.m_axi_awlen     (m_axi_ddram_awlen),
		.m_axi_awsize    (m_axi_ddram_awsize),
		.m_axi_awburst   (m_axi_ddram_awburst),
		.m_axi_awcache   (m_axi_ddram_awcache),
		.m_axi_awprot    (m_axi_ddram_awprot),
		.m_axi_awvalid   (m_axi_ddram_awvalid),
		.m_axi_awready   (m_axi_ddram_awready),
		.m_axi_wdata     (m_axi_ddram_wdata),
		.m_axi_wstrb     (m_axi_ddram_wstrb),
		.m_axi_wlast     (m_axi_ddram_wlast),
		.m_axi_wvalid    (m_axi_ddram_wvalid),
		.m_axi_wready    (m_axi_ddram_wready),
		.m_axi_bid       (m_axi_ddram_bid),
		.m_axi_bresp     (m_axi_ddram_bresp),
		.m_axi_bvalid    (m_axi_ddram_bvalid),
		.m_axi_bready    (m_axi_ddram_bready),
		.m_axi_arid      (m_axi_ddram_arid),
		.m_axi_araddr    (m_axi_ddram_araddr),
		.m_axi_arlen     (m_axi_ddram_arlen),
		.m_axi_arsize    (m_axi_ddram_arsize),
		.m_axi_arburst   (m_axi_ddram_arburst),
		.m_axi_arcache   (m_axi_ddram_arcache),
		.m_axi_arprot    (m_axi_ddram_arprot),
		.m_axi_arvalid   (m_axi_ddram_arvalid),
		.m_axi_arready   (m_axi_ddram_arready),
		.m_axi_rid       (m_axi_ddram_rid),
		.m_axi_rresp     (m_axi_ddram_rresp),
		.m_axi_rdata     (m_axi_ddram_rdata),
		.m_axi_rlast     (m_axi_ddram_rlast),
		.m_axi_rvalid    (m_axi_ddram_rvalid),
		.m_axi_rready    (m_axi_ddram_rready)
	);

	wire [25:0] sdram_addr;
	wire [15:0] sdram_din;
	wire [15:0] sdram_dout;
	wire        sdram_rd;
	wire        sdram_wr;
	wire [1:0]  sdram_ds;
	wire        sdram_ready;
	wire        sdram_ack;

	kv260_sdram_bridge #(
		.BASE_ADDR     (SDRAM_BASE_ADDR),
		.APERTURE_MASK (SDRAM_APERTURE_MASK)
	) u_sdram_bridge (
		.clk          (clk_sys),
		.rst          (rst_sys),
		.addr         (sdram_addr),
		.din          (sdram_din),
		.dout         (sdram_dout),
		.rd           (sdram_rd),
		.wr           (sdram_wr),
		.ds           (sdram_ds),
		.ready        (sdram_ready),
		.ack          (sdram_ack),
		.flush_req    (sdram_flush_req_reg),
		.flush_done   (sdram_flush_done),
		.axi_err      (sdram_axi_err),
		.m_axi_awid   (m_axi_sdram_awid),
		.m_axi_awaddr (m_axi_sdram_awaddr),
		.m_axi_awlen  (m_axi_sdram_awlen),
		.m_axi_awsize (m_axi_sdram_awsize),
		.m_axi_awburst(m_axi_sdram_awburst),
		.m_axi_awcache(m_axi_sdram_awcache),
		.m_axi_awprot (m_axi_sdram_awprot),
		.m_axi_awvalid(m_axi_sdram_awvalid),
		.m_axi_awready(m_axi_sdram_awready),
		.m_axi_wdata  (m_axi_sdram_wdata),
		.m_axi_wstrb  (m_axi_sdram_wstrb),
		.m_axi_wlast  (m_axi_sdram_wlast),
		.m_axi_wvalid (m_axi_sdram_wvalid),
		.m_axi_wready (m_axi_sdram_wready),
		.m_axi_bid    (m_axi_sdram_bid),
		.m_axi_bresp  (m_axi_sdram_bresp),
		.m_axi_bvalid (m_axi_sdram_bvalid),
		.m_axi_bready (m_axi_sdram_bready),
		.m_axi_arid   (m_axi_sdram_arid),
		.m_axi_araddr (m_axi_sdram_araddr),
		.m_axi_arlen  (m_axi_sdram_arlen),
		.m_axi_arsize (m_axi_sdram_arsize),
		.m_axi_arburst(m_axi_sdram_arburst),
		.m_axi_arcache(m_axi_sdram_arcache),
		.m_axi_arprot (m_axi_sdram_arprot),
		.m_axi_arvalid(m_axi_sdram_arvalid),
		.m_axi_arready(m_axi_sdram_arready),
		.m_axi_rid    (m_axi_sdram_rid),
		.m_axi_rresp  (m_axi_sdram_rresp),
		.m_axi_rdata  (m_axi_sdram_rdata),
		.m_axi_rlast  (m_axi_sdram_rlast),
		.m_axi_rvalid (m_axi_sdram_rvalid),
		.m_axi_rready (m_axi_sdram_rready)
	);

	// =========================================================================
	// 5. Drop-In MiSTer 'emu' Core Instance
	// =========================================================================
	wire        core_clk_video;
	wire        core_ce_pixel;
	wire [12:0] core_arx, core_ary;
	wire [7:0]  core_vga_r, core_vga_g, core_vga_b;
	wire        core_vga_hs, core_vga_vs, core_vga_de;
	wire [1:0]  core_rotate;
	wire signed [15:0] core_audio_l, core_audio_r;

	// Standard 49-bit MiSTer HPS_BUS placeholder wired cleanly
	wire [48:0] hps_bus_wire = {1'b0, hps_status[47:0]};

	always_comb begin
		hps_to_core                     = '0;
		hps_to_core.status              = hps_status;
		hps_to_core.joystick_0          = hps_joy0;
		hps_to_core.joystick_1          = hps_joy1;
		hps_to_core.joystick_2          = hps_joy2;
		hps_to_core.joystick_3          = hps_joy3;
		hps_to_core.joystick_l_analog_0 = hps_jl0;
		hps_to_core.joystick_l_analog_1 = hps_jl1;
		hps_to_core.joystick_r_analog_0 = hps_jr0;
		hps_to_core.joystick_r_analog_1 = hps_jr1;
		hps_to_core.paddle_0            = hps_pad0;
		hps_to_core.paddle_1            = hps_pad1;
		hps_to_core.spinner_0           = hps_sp0;
		hps_to_core.spinner_1           = hps_sp1;
		hps_to_core.ps2_key             = hps_ps2_key;
		hps_to_core.ps2_mouse           = hps_ps2_mouse;
		hps_to_core.ps2_mouse_strobe    = hps_ps2_mouse_strobe;
		hps_to_core.ioctl_download      = hps_ioctl_download;
		hps_to_core.ioctl_index         = hps_ioctl_index;
		hps_to_core.ioctl_addr          = hps_ioctl_addr;
		hps_to_core.ioctl_dout          = hps_ioctl_dout;
		hps_to_core.ioctl_wr            = hps_ioctl_wr;
		hps_to_core.ioctl_wr_tog        = hps_ioctl_wr_tog;
		hps_to_core.img_mounted         = hps_img_mounted;
		hps_to_core.img_readonly        = hps_img_readonly;
		hps_to_core.img_size            = hps_img_size;
		hps_to_core.sd_ack              = hps_sd_ack;
		hps_to_core.sd_buff_addr        = hps_sd_buff_addr_out;
		hps_to_core.sd_buff_dout        = hps_sd_buff_dout;
		hps_to_core.sd_buff_wr          = hps_sd_buff_wr_out;
		hps_to_core.rtc                 = hps_rtc;
		hps_to_core.timestamp           = hps_timestamp;
		hps_to_core.ext_enable          = hps_ext_enable;
		hps_to_core.ext_fpga            = hps_ext_fpga;
		hps_to_core.ext_din             = hps_ext_din;
		hps_to_core.ext_strobe_tog      = hps_ext_strobe_tog;
	end

	kv260_core_emu_adapter u_emu (
		.CLK_50M         (clk_sys),
		.RESET           (rst_sys),
		.HPS_BUS         (hps_bus_wire),
		.kv260_hps_in    (hps_to_core),
		.kv260_hps_out   (core_to_hps),

		.CLK_VIDEO       (core_clk_video),
		.CE_PIXEL        (core_ce_pixel),
		.VIDEO_ARX       (core_arx),
		.VIDEO_ARY       (core_ary),
		.VGA_R           (core_vga_r),
		.VGA_G           (core_vga_g),
		.VGA_B           (core_vga_b),
		.VGA_HS          (core_vga_hs),
		.VGA_VS          (core_vga_vs),
		.VGA_DE          (core_vga_de),
		.VIDEO_ROTATE    (core_rotate),

		.AUDIO_L         (core_audio_l),
		.AUDIO_R         (core_audio_r),

		.DDRAM_CLK       (ddram_clk),
		.DDRAM_BUSY      (ddram_busy),
		.DDRAM_BURSTCNT  (ddram_burstcnt),
		.DDRAM_ADDR      (ddram_addr),
		.DDRAM_DOUT      (ddram_dout),
		.DDRAM_DOUT_READY(ddram_dout_ready),
		.DDRAM_RD        (ddram_rd),
		.DDRAM_DIN       (ddram_din),
		.DDRAM_BE        (ddram_be),
		.DDRAM_WE        (ddram_we),

		.SDRAM_ADDR      (sdram_addr),
		.SDRAM_DIN       (sdram_din),
		.SDRAM_DOUT      (sdram_dout),
		.SDRAM_RD        (sdram_rd),
		.SDRAM_WR        (sdram_wr),
		.SDRAM_DS        (sdram_ds),
		.SDRAM_READY     (sdram_ready),
		.SDRAM_ACK       (sdram_ack),

		.DIAG_OUT        (emu_diag)
	);

	// =========================================================================
	// 6. Video Pipeline: kv260_ascal -> kv260_gamma_lut -> kv260_crt_filter -> kv260_osd_overlay
	// =========================================================================
	// Reset synchronizer for core_clk_video domain + 2-FF CDC for ascal_ctrl_reg (clk_sys -> core_clk_video)
	(* ASYNC_REG = "TRUE" *) reg [1:0] rst_video_sync;
	always @(posedge core_clk_video) begin
		rst_video_sync <= {rst_video_sync[0], rst_sys};
	end
	wire rst_video = rst_video_sync[1];

	(* ASYNC_REG = "TRUE" *) reg [2:0] ascal_ctrl_vid_s0, ascal_ctrl_vid_s1;
	always @(posedge core_clk_video) begin
		if (rst_video) begin
			ascal_ctrl_vid_s0 <= 3'd0;
			ascal_ctrl_vid_s1 <= 3'd0;
		end else begin
			ascal_ctrl_vid_s0 <= ascal_ctrl_reg[2:0];
			ascal_ctrl_vid_s1 <= ascal_ctrl_vid_s0;
		end
	end
	wire [1:0] eff_rotate = ascal_ctrl_vid_s1[2] ? ascal_ctrl_vid_s1[1:0] : core_rotate;

	// 2-FF CDC for ascal filter_mode[1:0] (clk_sys -> clk_dp)
	(* ASYNC_REG = "TRUE" *) reg [1:0] ascal_filter_dp_s0, ascal_filter_dp_s1;
	always @(posedge clk_dp) begin
		if (rst_dp) begin
			ascal_filter_dp_s0 <= 2'd0;
			ascal_filter_dp_s1 <= 2'd0;
		end else begin
			ascal_filter_dp_s0 <= ascal_ctrl_reg[5:4];
			ascal_filter_dp_s1 <= ascal_filter_dp_s0;
		end
	end

	wire [7:0] ascal_r, ascal_g, ascal_b;
	wire       ascal_valid, ascal_in_vp;
	/* verilator lint_off UNUSEDSIGNAL */
	wire [11:0] ascal_vp_x0, ascal_vp_y0, ascal_vp_w, ascal_vp_h;
	wire [1:0]  ascal_fb_wr_idx, ascal_fb_rd_idx;
	wire        ascal_ddr_wr_valid;
	wire [19:0] ascal_ddr_wr_pix_idx;
	wire [23:0] ascal_ddr_wr_rgb;
	/* verilator lint_on UNUSEDSIGNAL */

	kv260_ascal #(
		.FB_W(FB_W),
		.FB_H(FB_H)
	) u_ascal (
		.clk_video     (core_clk_video),
		.rst_video     (rst_video),
		.ce_pixel      (core_ce_pixel),
		.vga_r         (core_vga_r),
		.vga_g         (core_vga_g),
		.vga_b         (core_vga_b),
		.vga_hs        (core_vga_hs),
		.vga_vs        (core_vga_vs),
		.vga_de        (core_vga_de),
		.vga_f1        (1'b0),
		.video_arx     (core_arx),
		.video_ary     (core_ary),
		.rotate        (eff_rotate),
		.clk_out       (clk_dp),
		.rst_out       (rst_dp),
		.out_w         (dp_out_w),
		.out_h         (dp_out_h),
		.out_x         (dp_hcnt),
		.out_y         ({1'b0, dp_vcnt}),
		.out_de        (dp_de),
		.filter_mode   (ascal_filter_dp_s1),
		.out_r         (ascal_r),
		.out_g         (ascal_g),
		.out_b         (ascal_b),
		.out_valid     (ascal_valid),
		.out_in_vp     (ascal_in_vp),
		.meas_src_w    (ascal_meas_w),
		.meas_src_h    (ascal_meas_h),
		.vp_x0         (ascal_vp_x0),
		.vp_y0         (ascal_vp_y0),
		.vp_w          (ascal_vp_w),
		.vp_h          (ascal_vp_h),
		.cfg_ready     (ascal_cfg_ready),
		.fb_wr_idx     (ascal_fb_wr_idx),
		.fb_rd_idx     (ascal_fb_rd_idx),
		.ddr_wr_valid  (ascal_ddr_wr_valid),
		.ddr_wr_pix_idx(ascal_ddr_wr_pix_idx),
		.ddr_wr_rgb    (ascal_ddr_wr_rgb)
	);

	// Dual-clock gamma LUT: AXI4-Lite strictly in clk_sys, video lookup in clk_dp
	wire [7:0] gam_r, gam_g, gam_b;
	kv260_gamma_lut u_gamma_lut (
		.s_axi_clk    (clk_sys),
		.s_axi_rst    (rst_sys),
		.clk          (clk_dp),
		.rst          (rst_dp),
		.s_axi_awaddr (wr_aw_addr_r[7:0]),
		.s_axi_awvalid(sub_wr_gam_awvalid),
		.s_axi_awready(gam_awready),
		.s_axi_wdata  (wr_w_data_r),
		.s_axi_wstrb  (wr_w_strb_r),
		.s_axi_wvalid (sub_wr_gam_wvalid),
		.s_axi_wready (gam_wready),
		.s_axi_bresp  (gam_bresp),
		.s_axi_bvalid (gam_bvalid),
		.s_axi_bready (wr_in_flight && (wr_sel == 2'b01) && s_axi_bready),
		.s_axi_araddr (rd_ar_addr_r[7:0]),
		.s_axi_arvalid(sub_rd_gam_arvalid),
		.s_axi_arready(gam_arready),
		.s_axi_rdata  (gam_rdata),
		.s_axi_rresp  (gam_rresp),
		.s_axi_rvalid (gam_rvalid),
		.s_axi_rready (rd_in_flight && (rd_sel == 2'b01) && s_axi_rready),
		.in_valid     (ascal_valid),
		.in_r         (ascal_r),
		.in_g         (ascal_g),
		.in_b         (ascal_b),
		.out_valid    (dp_valid),
		.out_r        (gam_r),
		.out_g        (gam_g),
		.out_b        (gam_b)
	);

	// Shift-register delay for dp_hcnt/dp_vcnt/dp_h_last/dp_v_last:
	//   ascal = 8 cycles, gamma = 1 cycle => total 9 cycles to gam_r/g/b (crt_r/g/b is 0-cycle comb)
	//   u_osd_overlay has a 2-cycle BRAM+font pipeline => feed stage 7 (idx 6) so 7+2 = 9 cycles exact!
	//   u_crt_filter & x_mod3/y_sub use stage 9 (idx 8) for exact 9-cycle alignment!
	reg [11:0] dp_hcnt_d   [0:8];
	reg [10:0] dp_vcnt_d   [0:8];
	reg        dp_h_last_d [0:8];
	reg        dp_v_last_d [0:8];
	integer di;
	always @(posedge clk_dp) begin
		if (rst_dp) begin
			for (di = 0; di < 9; di = di + 1) begin
				dp_hcnt_d[di]   <= 12'd0;
				dp_vcnt_d[di]   <= 11'd0;
				dp_h_last_d[di] <= 1'b0;
				dp_v_last_d[di] <= 1'b0;
			end
		end else begin
			dp_hcnt_d[0]   <= dp_hcnt;
			dp_vcnt_d[0]   <= dp_vcnt;
			dp_h_last_d[0] <= dp_h_last;
			dp_v_last_d[0] <= dp_v_last;
			for (di = 1; di < 9; di = di + 1) begin
				dp_hcnt_d[di]   <= dp_hcnt_d[di-1];
				dp_vcnt_d[di]   <= dp_vcnt_d[di-1];
				dp_h_last_d[di] <= dp_h_last_d[di-1];
				dp_v_last_d[di] <= dp_v_last_d[di-1];
			end
		end
	end

	// 2-FF CDC for crt_ctrl_reg (clk_sys -> clk_dp)
	(* ASYNC_REG = "TRUE" *) reg [7:0] crt_ctrl_dp_s0, crt_ctrl_dp_s1;
	always @(posedge clk_dp) begin
		if (rst_dp) begin
			crt_ctrl_dp_s0 <= 8'd0;
			crt_ctrl_dp_s1 <= 8'd0;
		end else begin
			crt_ctrl_dp_s0 <= crt_ctrl_reg;
			crt_ctrl_dp_s1 <= crt_ctrl_dp_s0;
		end
	end

	// 1-cycle delayed viewport flag aligned with gamma output (7 cycles total)
	reg gam_in_vp;
	reg [1:0] x_mod3_cnt;
	reg [1:0] y_sub_cnt;
	always @(posedge clk_dp) begin
		if (rst_dp) begin
			gam_in_vp  <= 1'b0;
			x_mod3_cnt <= 2'd0;
			y_sub_cnt  <= 2'd0;
		end else begin
			gam_in_vp <= ascal_in_vp;
			if (dp_h_last_d[7]) begin
				x_mod3_cnt <= 2'd0;
				y_sub_cnt  <= (y_sub_cnt == 2'd2) ? 2'd0 : (y_sub_cnt + 2'd1);
			end else begin
				x_mod3_cnt <= (x_mod3_cnt == 2'd2) ? 2'd0 : (x_mod3_cnt + 2'd1);
			end
			if (dp_v_last_d[7])
				y_sub_cnt <= 2'd0;
		end
	end

	wire [7:0] crt_r, crt_g, crt_b;
	kv260_crt_filter u_crt_filter (
		.clk_dp  (clk_dp),
		.rst_dp  (rst_dp),
		.crt_ctrl(crt_ctrl_dp_s1),
		.active  (gam_in_vp),
		.x_mod3  (x_mod3_cnt),
		.y_sub   (y_sub_cnt),
		.vcnt_low(dp_vcnt_d[8][1:0]),
		.in_r    (gam_r),
		.in_g    (gam_g),
		.in_b    (gam_b),
		.out_r   (crt_r),
		.out_g   (crt_g),
		.out_b   (crt_b)
	);

	kv260_osd_overlay u_osd_overlay (
		.clk_sys    (clk_sys),
		.rst_sys    (rst_sys),
		.osd_wr_en  (osd_wr_en_reg),
		.osd_wr_addr(osd_wr_addr_reg),
		.osd_wr_data(osd_wr_data_reg),
		.osd_ctrl   (osd_ctrl_reg),
		.clk_dp     (clk_dp),
		.rst_dp     (rst_dp),
		.hcnt       (dp_hcnt_d[6]),
		.vcnt       (dp_vcnt_d[6]),
		.h_last     (dp_h_last_d[6]),
		.v_last     (dp_v_last_d[6]),
		.in_r       (crt_r),
		.in_g       (crt_g),
		.in_b       (crt_b),
		.out_r      (dp_r),
		.out_g      (dp_g),
		.out_b      (dp_b)
	);

	// =========================================================================
	// 7. Audio Pipeline: core AUDIO_L/R -> kv260_audio_lpf -> 2048-frame PCM FIFO
	// =========================================================================
	assign pcm_fifo_pop = sub_rd_sys_arvalid && sys_arready && (rd_ar_addr_r[7:0] == 8'h28);

	// Built-in 48 kHz test tone generator (L = 1 kHz, R = 500 Hz, +/-8192)
	reg [6:0] aud_tone_cnt;
	always @(posedge clk_sys) begin
		if (rst_sys) aud_tone_cnt <= 7'd0;
		else if (aud_sample_en)
			aud_tone_cnt <= (aud_tone_cnt == 7'd95) ? 7'd0 : (aud_tone_cnt + 7'd1);
	end
	wire signed [15:0] tone_l = (aud_tone_cnt < 7'd24 || (aud_tone_cnt >= 7'd48 && aud_tone_cnt < 7'd72)) ? 16'sd8192 : -16'sd8192;
	wire signed [15:0] tone_r = (aud_tone_cnt < 7'd48) ? 16'sd8192 : -16'sd8192;
	wire signed [15:0] lpf_in_l = aud_test_tone_reg ? tone_l : core_audio_l;
	wire signed [15:0] lpf_in_r = aud_test_tone_reg ? tone_r : core_audio_r;

	kv260_audio_lpf u_audio_lpf (
		.clk      (clk_sys),
		.rst      (rst_sys),
		.sample_en(aud_sample_en),
		.in_l     (lpf_in_l),
		.in_r     (lpf_in_r),
		.lpf_mode (aud_lpf_mode_reg),
		.vol_l    (aud_vol_l_reg),
		.vol_r    (aud_vol_r_reg),
		.mono_mix (aud_mono_reg),
		.mute     (aud_mute_reg),
		.out_valid(aud_out_valid),
		.out_l    (aud_out_l),
		.out_r    (aud_out_r)
	);

	// 2048-frame 48 kHz stereo S16_LE PCM FIFO in UltraRAM (0 RAMB36E2)
	(* ram_style = "ultra" *) reg [31:0] pcm_mem [0:2047];
	reg [10:0] pcm_wr_ptr, pcm_rd_ptr;
	wire [10:0] pcm_rd_next = pcm_rd_ptr + 11'd1;
	wire        pcm_do_pop  = pcm_fifo_pop && !pcm_fifo_empty;
	wire        pcm_do_wr   = aud_out_valid && (!pcm_fifo_full || pcm_do_pop);
	wire [31:0] pcm_wr_word = {aud_out_r, aud_out_l};

	// Peak meter (clk_sys)
	wire [15:0] abs_l = aud_out_l[15] ? (~aud_out_l + 16'd1) : aud_out_l;
	wire [15:0] abs_r = aud_out_r[15] ? (~aud_out_r + 16'd1) : aud_out_r;

	always @(posedge clk_sys) begin
		if (rst_sys || pcm_fifo_clr_reg) begin
			pcm_wr_ptr    <= 11'd0;
			pcm_rd_ptr    <= 11'd0;
			pcm_fifo_cnt  <= 12'd0;
			pcm_fifo_ovf  <= 8'd0;
			pcm_fifo_dout <= 32'd0;
		end else begin
			if (aud_out_valid && pcm_fifo_full && !pcm_do_pop && pcm_fifo_ovf != 8'hFF)
				pcm_fifo_ovf <= pcm_fifo_ovf + 8'd1;
			if (pcm_do_wr) begin
				pcm_mem[pcm_wr_ptr] <= pcm_wr_word;
				pcm_wr_ptr <= pcm_wr_ptr + 11'd1;
			end
			if (pcm_do_pop)
				pcm_rd_ptr <= pcm_rd_next;
			case ({pcm_do_wr, pcm_do_pop})
				2'b10: pcm_fifo_cnt <= pcm_fifo_cnt + 12'd1;
				2'b01: pcm_fifo_cnt <= pcm_fifo_cnt - 12'd1;
				default: ;
			endcase
			if (pcm_fifo_empty && pcm_do_wr) begin
				pcm_fifo_dout <= pcm_wr_word;
			end else if (pcm_do_pop) begin
				if (pcm_fifo_cnt == 12'd1 && pcm_do_wr)
					pcm_fifo_dout <= pcm_wr_word;
				else if (pcm_fifo_cnt > 12'd1)
					pcm_fifo_dout <= pcm_mem[pcm_rd_next];
				else
					pcm_fifo_dout <= 32'd0;
			end
		end
	end

	always @(posedge clk_sys) begin
		if (rst_sys || aud_peak_clr_reg) begin
			aud_peak_l <= 16'd0;
			aud_peak_r <= 16'd0;
		end else if (aud_out_valid) begin
			if (abs_l > aud_peak_l) aud_peak_l <= abs_l;
			if (abs_r > aud_peak_r) aud_peak_r <= abs_r;
		end
	end

endmodule

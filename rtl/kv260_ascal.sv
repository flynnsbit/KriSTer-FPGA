`timescale 1ns / 1ps
// kv260_ascal.sv - Reusable MiSTer ascal-equivalent video scaler + TATE 90/270 rotator
//                  + dynamic VIDEO_ARX/VIDEO_ARY pillarbox/letterbox + CLK_VIDEO CDC.
//
// Features:
//   - Dual-clock CDC: core video domain (clk_video, ce_pixel) -> display domain (clk_out)
//   - Auto-measures active source resolution (src_w x src_h) every frame
//   - Supports arbitrary MiSTer resolutions (256x224, 320x240, 288x224, 384x224, 640x480, ...)
//   - Dynamic VIDEO_ARX / VIDEO_ARY aspect-ratio pillarbox & letterbox centering
//   - Hardware TATE rotation: rotate[1:0] = 00 normal, 01 90 deg CW, 10 180 deg, 11 270 deg CCW
//   - Internal double-buffered BRAM/URAM framebuffer + external DDR4 triple-buffer pointer hooks
//   - Synthesizable 32-cycle iterative divider for viewport & 16.16 scale factors (no slow combinational '/')

module kv260_ascal #(
	parameter int FB_W = 320,
	parameter int FB_H = 240
) (
	// Core video input domain
	input  wire        clk_video,
	input  wire        rst_video,
	input  wire        ce_pixel,
	input  wire [7:0]  vga_r,
	input  wire [7:0]  vga_g,
	input  wire [7:0]  vga_b,
	input  wire        vga_hs,
	input  wire        vga_vs,
	input  wire        vga_de,
	/* verilator lint_off UNUSEDSIGNAL */
	input  wire        vga_f1,
	/* verilator lint_on UNUSEDSIGNAL */
	input  wire [12:0] video_arx,
	input  wire [12:0] video_ary,
	input  wire [1:0]  rotate,      // 00=0, 01=90 CW, 10=180, 11=270 CCW

	// Display output domain
	input  wire        clk_out,
	input  wire        rst_out,
	input  wire [11:0] out_w,       // Active output raster width  (e.g. 640, 1920)
	input  wire [11:0] out_h,       // Active output raster height (e.g. 480, 1080)
	input  wire [11:0] out_x,       // Current output pixel X [0 .. out_w-1]
	input  wire [11:0] out_y,       // Current output pixel Y [0 .. out_h-1]
	input  wire        out_de,      // Output active display enable

	output reg  [7:0]  out_r,
	output reg  [7:0]  out_g,
	output reg  [7:0]  out_b,
	output reg         out_valid,   // 6-cycle delayed out_de
	output reg         out_in_vp,   // 1 when delayed pixel is inside scaled viewport

	// Measured source & computed viewport status (clk_out domain)
	output reg  [11:0] meas_src_w,
	output reg  [11:0] meas_src_h,
	output reg  [11:0] vp_x0,
	output reg  [11:0] vp_y0,
	output reg  [11:0] vp_w,
	output reg  [11:0] vp_h,
	output reg         cfg_ready,

	// External DDR4 triple-buffer hooks
	output reg  [1:0]  fb_wr_idx,      // 0, 1, 2 rotating write buffer index (clk_video)
	output reg  [1:0]  fb_rd_idx,      // 0, 1, 2 latest completed read buffer index (clk_out)
	output reg         ddr_wr_valid,
	output reg  [19:0] ddr_wr_pix_idx,
	output reg  [23:0] ddr_wr_rgb
);

	localparam int FB_DEPTH = FB_W * FB_H;
	localparam int FB_AW    = $clog2(FB_DEPTH);
	localparam [11:0] FB_W_U12 = FB_W[11:0];
	localparam [11:0] FB_H_U12 = FB_H[11:0];

	// Double-buffered internal framebuffer (Simple Dual-Port BRAM: clk_video W, clk_out R)
	(* ram_style = "block" *)
	reg [23:0] fb_bank0 [0:FB_DEPTH-1];
	(* ram_style = "block" *)
	reg [23:0] fb_bank1 [0:FB_DEPTH-1];

	// =========================================================================
	// 1. Core video capture & active-resolution auto-measurement (clk_video)
	// =========================================================================
	reg [11:0] cur_x;
	reg [11:0] cur_y;
	reg [11:0] frame_max_w;
	reg        prev_de;
	reg        prev_vs;
	reg        prev_hs;
	reg        wr_bank;         // 0 or 1 for internal double buffer

	// Latched per-frame metadata held stable across CDC toggle
	reg [11:0] cdc_src_w;
	reg [11:0] cdc_src_h;
	reg [12:0] cdc_arx;
	reg [12:0] cdc_ary;
	reg [1:0]  cdc_rotate;
	reg        cdc_rd_bank;
	reg [1:0]  cdc_rd_idx;
	reg        cdc_frame_toggle;

	/* verilator lint_off UNUSEDSIGNAL */
	wire [23:0] wr_addr_full = ({12'd0, cur_y} * {12'd0, FB_W_U12}) + {12'd0, cur_x};
	/* verilator lint_on UNUSEDSIGNAL */
	wire [FB_AW-1:0] wr_addr = wr_addr_full[FB_AW-1:0];

	always @(posedge clk_video) begin
		if (rst_video) begin
			cur_x            <= 12'd0;
			cur_y            <= 12'd0;
			frame_max_w      <= 12'd0;
			prev_de          <= 1'b0;
			prev_vs          <= 1'b0;
			prev_hs          <= 1'b0;
			wr_bank          <= 1'b0;
			fb_wr_idx        <= 2'd0;
			cdc_src_w        <= 12'd0;
			cdc_src_h        <= 12'd0;
			cdc_arx          <= 13'd4;
			cdc_ary          <= 13'd3;
			cdc_rotate       <= 2'd0;
			cdc_rd_bank      <= 1'b0;
			cdc_rd_idx       <= 2'd0;
			cdc_frame_toggle <= 1'b0;
			ddr_wr_valid     <= 1'b0;
			ddr_wr_pix_idx   <= 20'd0;
			ddr_wr_rgb       <= 24'd0;
		end else begin
			ddr_wr_valid <= 1'b0;

			if (ce_pixel) begin
				prev_de <= vga_de;
				prev_vs <= vga_vs;
				prev_hs <= vga_hs;

				// Active pixel write
				if (vga_de) begin
					if (cur_x < FB_W_U12 && cur_y < FB_H_U12) begin
						if (!wr_bank)
							fb_bank0[wr_addr] <= {vga_r, vga_g, vga_b};
						else
							fb_bank1[wr_addr] <= {vga_r, vga_g, vga_b};
					end
					ddr_wr_valid   <= 1'b1;
					ddr_wr_pix_idx <= wr_addr_full[19:0];
					ddr_wr_rgb     <= {vga_r, vga_g, vga_b};
					cur_x          <= cur_x + 12'd1;
				end else if (prev_de || (vga_hs && !prev_hs)) begin
					// End of active line
					if (cur_x > 12'd0) begin
						if (cur_x > frame_max_w)
							frame_max_w <= cur_x;
						cur_y <= cur_y + 12'd1;
						cur_x <= 12'd0;
					end
				end

				// End of frame on VSync rising edge (if at least 1 active line captured)
				if (vga_vs && !prev_vs) begin
					if (cur_y > 12'd0 || cur_x > 12'd0) begin
						cdc_src_w   <= (cur_x > frame_max_w) ? cur_x : frame_max_w;
						cdc_src_h   <= (cur_x > 12'd0) ? (cur_y + 12'd1) : cur_y;
						cdc_arx     <= (video_arx == 13'd0) ? 13'd4 : video_arx;
						cdc_ary     <= (video_ary == 13'd0) ? 13'd3 : video_ary;
						cdc_rotate  <= rotate;
						cdc_rd_bank <= wr_bank;
						cdc_rd_idx  <= fb_wr_idx;
						cdc_frame_toggle <= ~cdc_frame_toggle;

						wr_bank   <= ~wr_bank;
						fb_wr_idx <= (fb_wr_idx == 2'd2) ? 2'd0 : (fb_wr_idx + 2'd1);
					end
					cur_x       <= 12'd0;
					cur_y       <= 12'd0;
					frame_max_w <= 12'd0;
				end
			end
		end
	end

	// =========================================================================
	// 2. CDC to clk_out domain & viewport / scale-factor solver (tear-free VBlank commit)
	// =========================================================================
	(* ASYNC_REG = "TRUE" *) reg [1:0] toggle_sync;
	reg        toggle_prev;

	// Pending (shadow) solver registers updated on CDC / divider completion
	reg        pend_rd_bank;
	reg [1:0]  pend_fb_rd_idx;
	reg [11:0] pend_meas_w;
	reg [11:0] pend_meas_h;
	reg [12:0] lat_arx;
	reg [12:0] lat_ary;
	reg [1:0]  pend_rotate;
	reg [11:0] lat_out_w;
	reg [11:0] lat_out_h;
	reg [11:0] pend_vp_x0, pend_vp_y0, pend_vp_w, pend_vp_h;
	reg [27:0] pend_step_x, pend_step_y;
	reg        pend_cfg_ready;

	// Active (committed at VBlank / frame-start) readout registers
	reg        rd_bank;
	reg [1:0]  act_rotate;
	reg [27:0] step_x;
	reg [27:0] step_y;

	// Clamp CDC-measured source dims to framebuffer bounds
	wire [11:0] cdc_src_w_c = (cdc_src_w > FB_W_U12) ? FB_W_U12 : cdc_src_w;
	wire [11:0] cdc_src_h_c = (cdc_src_h > FB_H_U12) ? FB_H_U12 : cdc_src_h;

	// Pending rotated source dims/AR for iterative divider
	wire [11:0] div_eff_sw  = pend_rotate[0] ? pend_meas_h : pend_meas_w;
	wire [11:0] div_eff_sh  = pend_rotate[0] ? pend_meas_w : pend_meas_h;
	wire [12:0] div_eff_arx = pend_rotate[0] ? lat_ary     : lat_arx;
	wire [12:0] div_eff_ary = pend_rotate[0] ? lat_arx     : lat_ary;

	// Active rotated source dims for Stage 3 readout
	wire [11:0] eff_sw = act_rotate[0] ? meas_src_h : meas_src_w;
	wire [11:0] eff_sh = act_rotate[0] ? meas_src_w : meas_src_h;

	// Track parked raster (testbench idle) vs live raster for tear-free VBlank commit
	reg [11:0] out_x_d, out_y_d;
	wire vblank_commit = (!out_de && (out_y == 12'd0 || out_y >= lat_out_h || (out_x == out_x_d && out_y == out_y_d))) ||
	                     (out_x == 12'd0 && out_y == 12'd0);

	// Iterative 32-bit unsigned restoring divider (3 sequential divisions: vp_dim, step_x, step_y)
	localparam [2:0] DIV_IDLE   = 3'd0;
	localparam [2:0] DIV_VP     = 3'd1;
	localparam [2:0] DIV_STEP_X = 3'd2;
	localparam [2:0] DIV_STEP_Y = 3'd3;

	reg [2:0]  div_state;
	reg [5:0]  div_cnt;
	/* verilator lint_off UNUSEDSIGNAL */
	reg [31:0] div_rem;
	reg [31:0] div_quot;
	/* verilator lint_on UNUSEDSIGNAL */
	reg [31:0] div_num;
	reg [31:0] div_den;
	reg        div_pillar;
	reg        recalc_req;

	wire [31:0] div_rem_next  = {div_rem[30:0], div_num[31]};
	wire        div_ge        = (div_rem_next >= div_den);
	wire [31:0] div_rem_after = div_ge ? (div_rem_next - div_den) : div_rem_next;
	wire [31:0] div_quot_next = {div_quot[30:0], div_ge};

	wire [24:0] lhs_ar = {13'd0, lat_out_w} * {12'd0, div_eff_ary};
	wire [24:0] rhs_ar = {13'd0, lat_out_h} * {12'd0, div_eff_arx};

	always @(posedge clk_out) begin
		if (rst_out) begin
			toggle_sync    <= 2'd0;
			toggle_prev    <= 1'b0;
			out_x_d        <= 12'd0;
			out_y_d        <= 12'd0;
			pend_rd_bank   <= 1'b0;
			pend_fb_rd_idx <= 2'd0;
			pend_meas_w    <= 12'd0;
			pend_meas_h    <= 12'd0;
			lat_arx        <= 13'd4;
			lat_ary        <= 13'd3;
			pend_rotate    <= 2'd0;
			lat_out_w      <= 12'd640;
			lat_out_h      <= 12'd480;
			pend_vp_x0     <= 12'd0;
			pend_vp_y0     <= 12'd0;
			pend_vp_w      <= 12'd640;
			pend_vp_h      <= 12'd480;
			pend_step_x    <= 28'h001_0000;
			pend_step_y    <= 28'h001_0000;
			pend_cfg_ready <= 1'b0;
			rd_bank        <= 1'b0;
			fb_rd_idx      <= 2'd0;
			meas_src_w     <= 12'd0;
			meas_src_h     <= 12'd0;
			act_rotate     <= 2'd0;
			vp_x0          <= 12'd0;
			vp_y0          <= 12'd0;
			vp_w           <= 12'd640;
			vp_h           <= 12'd480;
			step_x         <= 28'h001_0000;
			step_y         <= 28'h001_0000;
			cfg_ready      <= 1'b0;
			div_state      <= DIV_IDLE;
			div_cnt        <= 6'd0;
			div_rem        <= 32'd0;
			div_quot       <= 32'd0;
			div_num        <= 32'd0;
			div_den        <= 32'd1;
			div_pillar     <= 1'b0;
			recalc_req     <= 1'b0;
		end else begin
			out_x_d     <= out_x;
			out_y_d     <= out_y;
			toggle_sync <= {toggle_sync[0], cdc_frame_toggle};
			toggle_prev <= toggle_sync[1];

			// Detect new completed frame from clk_video domain
			if (toggle_prev != toggle_sync[1]) begin
				pend_rd_bank   <= cdc_rd_bank;
				pend_fb_rd_idx <= cdc_rd_idx;

				if (cdc_src_w_c != pend_meas_w || cdc_src_h_c != pend_meas_h ||
				    cdc_arx != lat_arx || cdc_ary != lat_ary ||
				    cdc_rotate != pend_rotate || !pend_cfg_ready) begin
					pend_meas_w <= cdc_src_w_c;
					pend_meas_h <= cdc_src_h_c;
					lat_arx     <= cdc_arx;
					lat_ary     <= cdc_ary;
					pend_rotate <= cdc_rotate;
					recalc_req  <= 1'b1;
				end
			end

			// Also recalculate if output raster dimensions change
			if (out_w != lat_out_w || out_h != lat_out_h) begin
				lat_out_w <= out_w;
				lat_out_h <= out_h;
				if (pend_meas_w > 12'd0 && pend_meas_h > 12'd0)
					recalc_req <= 1'b1;
			end

			// Iterative divider FSM (runs in ~99 clk_out cycles on config change)
			case (div_state)
				DIV_IDLE: begin
					if (recalc_req && pend_meas_w > 12'd0 && pend_meas_h > 12'd0 && lat_out_w > 12'd0 && lat_out_h > 12'd0) begin
						recalc_req <= 1'b0;
						div_rem    <= 32'd0;
						div_quot   <= 32'd0;
						div_cnt    <= 6'd32;
						if (lhs_ar >= rhs_ar) begin
							// Pillarbox: vp_h = out_h, vp_w = (out_h * div_eff_arx) / div_eff_ary
							div_pillar <= 1'b1;
							div_num    <= {7'd0, rhs_ar};
							div_den    <= (div_eff_ary == 13'd0) ? 32'd1 : {19'd0, div_eff_ary};
							pend_vp_h  <= lat_out_h;
						end else begin
							// Letterbox: vp_w = out_w, vp_h = (out_w * div_eff_ary) / div_eff_arx
							div_pillar <= 1'b0;
							div_num    <= {7'd0, lhs_ar};
							div_den    <= (div_eff_arx == 13'd0) ? 32'd1 : {19'd0, div_eff_arx};
							pend_vp_w  <= lat_out_w;
						end
						div_state <= DIV_VP;
					end
				end

				DIV_VP: begin
					div_rem  <= div_rem_after;
					div_quot <= div_quot_next;
					div_num  <= {div_num[30:0], 1'b0};
					if (div_cnt == 6'd1) begin
						if (div_pillar) begin
							pend_vp_w  <= (div_quot_next[11:0] == 12'd0) ? 12'd1 :
							              (div_quot_next[11:0] > lat_out_w) ? lat_out_w : div_quot_next[11:0];
							pend_vp_y0 <= 12'd0;
							pend_vp_x0 <= (div_quot_next[11:0] >= lat_out_w) ? 12'd0 :
							              ((lat_out_w - div_quot_next[11:0]) >> 1);
							div_den <= {20'd0, (div_quot_next[11:0] == 12'd0) ? 12'd1 :
							                   (div_quot_next[11:0] > lat_out_w) ? lat_out_w : div_quot_next[11:0]};
						end else begin
							pend_vp_w  <= lat_out_w;
							pend_vp_h  <= (div_quot_next[11:0] == 12'd0) ? 12'd1 :
							              (div_quot_next[11:0] > lat_out_h) ? lat_out_h : div_quot_next[11:0];
							pend_vp_x0 <= 12'd0;
							pend_vp_y0 <= (div_quot_next[11:0] >= lat_out_h) ? 12'd0 :
							              ((lat_out_h - div_quot_next[11:0]) >> 1);
							div_den <= {20'd0, lat_out_w};
						end
						div_rem   <= 32'd0;
						div_quot  <= 32'd0;
						div_num   <= {4'd0, div_eff_sw, 16'd0};
						div_cnt   <= 6'd32;
						div_state <= DIV_STEP_X;
					end else begin
						div_cnt <= div_cnt - 6'd1;
					end
				end

				DIV_STEP_X: begin
					div_rem  <= div_rem_after;
					div_quot <= div_quot_next;
					div_num  <= {div_num[30:0], 1'b0};
					if (div_cnt == 6'd1) begin
						pend_step_x <= div_quot_next[27:0];
						div_rem     <= 32'd0;
						div_quot    <= 32'd0;
						div_num     <= {4'd0, div_eff_sh, 16'd0};
						div_den     <= {20'd0, (pend_vp_h == 12'd0) ? 12'd1 : pend_vp_h};
						div_cnt     <= 6'd32;
						div_state   <= DIV_STEP_Y;
					end else begin
						div_cnt <= div_cnt - 6'd1;
					end
				end

				DIV_STEP_Y: begin
					div_rem  <= div_rem_after;
					div_quot <= div_quot_next;
					div_num  <= {div_num[30:0], 1'b0};
					if (div_cnt == 6'd1) begin
						pend_step_y    <= div_quot_next[27:0];
						pend_cfg_ready <= 1'b1;
						div_state      <= DIV_IDLE;
					end else begin
						div_cnt <= div_cnt - 6'd1;
					end
				end

				default: div_state <= DIV_IDLE;
			endcase

			// Tear-free atomic commit of bank, viewport, steps, and rotation at VBlank / frame-start
			if (vblank_commit && div_state == DIV_IDLE && !recalc_req) begin
				rd_bank    <= pend_rd_bank;
				fb_rd_idx  <= pend_fb_rd_idx;
				if (pend_cfg_ready) begin
					meas_src_w <= pend_meas_w;
					meas_src_h <= pend_meas_h;
					act_rotate <= pend_rotate;
					vp_x0      <= pend_vp_x0;
					vp_y0      <= pend_vp_y0;
					vp_w       <= pend_vp_w;
					vp_h       <= pend_vp_h;
					step_x     <= pend_step_x;
					step_y     <= pend_step_y;
					cfg_ready  <= 1'b1;
				end
			end
		end
	end

	// =========================================================================
	// 3. 6-Stage Pipelined Coordinate Mapping, TATE Rotation & SDP BRAM Readout
	//    Closes 148.5 MHz clk_out timing cleanly on XCK26 (-2LV).
	// =========================================================================
	wire in_vp_x = (out_x >= vp_x0) && (out_x < (vp_x0 + vp_w));
	wire in_vp_y = (out_y >= vp_y0) && (out_y < (vp_y0 + vp_h));
	wire in_vp_0 = out_de && cfg_ready && in_vp_x && in_vp_y;

	// Stage 1: viewport offset
	reg [11:0] vx_s1, vy_s1;
	reg        de_s1, in_vp_s1, bank_s1;
	always @(posedge clk_out) begin
		if (rst_out) begin
			vx_s1 <= 12'd0; vy_s1 <= 12'd0;
			de_s1 <= 1'b0; in_vp_s1 <= 1'b0; bank_s1 <= 1'b0;
		end else begin
			vx_s1    <= in_vp_x ? (out_x - vp_x0) : 12'd0;
			vy_s1    <= in_vp_y ? (out_y - vp_y0) : 12'd0;
			de_s1    <= out_de;
			in_vp_s1 <= in_vp_0;
			bank_s1  <= rd_bank;
		end
	end

	// Stage 2: DSP48E2 scale multiply
	/* verilator lint_off UNUSEDSIGNAL */
	reg [39:0] u_prod_s2, v_prod_s2;
	/* verilator lint_on UNUSEDSIGNAL */
	reg        de_s2, in_vp_s2, bank_s2;
	always @(posedge clk_out) begin
		if (rst_out) begin
			u_prod_s2 <= 40'd0; v_prod_s2 <= 40'd0;
			de_s2 <= 1'b0; in_vp_s2 <= 1'b0; bank_s2 <= 1'b0;
		end else begin
			u_prod_s2 <= {28'd0, vx_s1} * {12'd0, step_x};
			v_prod_s2 <= {28'd0, vy_s1} * {12'd0, step_y};
			de_s2     <= de_s1;
			in_vp_s2  <= in_vp_s1;
			bank_s2   <= bank_s1;
		end
	end

	// Stage 3: clamp + TATE rotation + linear BRAM address
	wire [11:0] u_raw = u_prod_s2[27:16];
	wire [11:0] v_raw = v_prod_s2[27:16];
	wire [11:0] u_clamped = (u_raw >= eff_sw && eff_sw > 12'd0) ? (eff_sw - 12'd1) : u_raw;
	wire [11:0] v_clamped = (v_raw >= eff_sh && eff_sh > 12'd0) ? (eff_sh - 12'd1) : v_raw;

	reg [11:0] sx, sy;
	always @(*) begin
		case (act_rotate)
			2'b00: begin
				sx = u_clamped;
				sy = v_clamped;
			end
			2'b01: begin
				sx = v_clamped;
				sy = (meas_src_h > 12'd0) ? ((meas_src_h - 12'd1) - u_clamped) : 12'd0;
			end
			2'b10: begin
				sx = (meas_src_w > 12'd0) ? ((meas_src_w - 12'd1) - u_clamped) : 12'd0;
				sy = (meas_src_h > 12'd0) ? ((meas_src_h - 12'd1) - v_clamped) : 12'd0;
			end
			2'b11: begin
				sx = (meas_src_w > 12'd0) ? ((meas_src_w - 12'd1) - v_clamped) : 12'd0;
				sy = u_clamped;
			end
		endcase
	end

	// Stage 3a: register clamped + TATE-rotated (sx, sy) to break DSP->LUT->DSP path
	wire [11:0] sx_safe = (sx < FB_W_U12) ? sx : (FB_W_U12 - 12'd1);
	wire [11:0] sy_safe = (sy < FB_H_U12) ? sy : (FB_H_U12 - 12'd1);

	reg [11:0] sx_s3a, sy_s3a;
	reg        de_s3a, in_vp_s3a, bank_s3a;
	always @(posedge clk_out) begin
		if (rst_out) begin
			sx_s3a <= 12'd0; sy_s3a <= 12'd0;
			de_s3a <= 1'b0; in_vp_s3a <= 1'b0; bank_s3a <= 1'b0;
		end else begin
			sx_s3a    <= sx_safe;
			sy_s3a    <= sy_safe;
			de_s3a    <= de_s2;
			in_vp_s3a <= in_vp_s2;
			bank_s3a  <= bank_s2;
		end
	end

	// Stage 3b: DSP48E2 linear BRAM address (sy_s3a * FB_W + sx_s3a)
	/* verilator lint_off UNUSEDSIGNAL */
	wire [23:0] rd_addr_full = ({12'd0, sy_s3a} * {12'd0, FB_W_U12}) + {12'd0, sx_s3a};
	/* verilator lint_on UNUSEDSIGNAL */

	reg [FB_AW-1:0] rd_addr_s3;
	reg             de_s3, in_vp_s3, bank_s3;
	always @(posedge clk_out) begin
		if (rst_out) begin
			rd_addr_s3 <= {FB_AW{1'b0}};
			de_s3 <= 1'b0; in_vp_s3 <= 1'b0; bank_s3 <= 1'b0;
		end else begin
			rd_addr_s3 <= rd_addr_full[FB_AW-1:0];
			de_s3      <= de_s3a;
			in_vp_s3   <= in_vp_s3a;
			bank_s3    <= bank_s3a;
		end
	end

	// Stage 4: Reset-free Simple Dual-Port BRAM synchronous read (infers RAMB36E2)
	reg [23:0] fb0_q_s4, fb1_q_s4;
	always @(posedge clk_out) begin
		fb0_q_s4 <= fb_bank0[rd_addr_s3];
		fb1_q_s4 <= fb_bank1[rd_addr_s3];
	end

	reg de_s4, in_vp_s4, bank_s4;
	always @(posedge clk_out) begin
		if (rst_out) begin
			de_s4 <= 1'b0; in_vp_s4 <= 1'b0; bank_s4 <= 1'b0;
		end else begin
			de_s4    <= de_s3;
			in_vp_s4 <= in_vp_s3;
			bank_s4  <= bank_s3;
		end
	end

	// Stage 5: Bank mux & viewport blanking output register
	always @(posedge clk_out) begin
		if (rst_out) begin
			out_r     <= 8'd0;
			out_g     <= 8'd0;
			out_b     <= 8'd0;
			out_valid <= 1'b0;
			out_in_vp <= 1'b0;
		end else begin
			out_valid <= de_s4;
			out_in_vp <= in_vp_s4;
			if (in_vp_s4) begin
				if (!bank_s4) begin
					out_r <= fb0_q_s4[23:16];
					out_g <= fb0_q_s4[15:8];
					out_b <= fb0_q_s4[7:0];
				end else begin
					out_r <= fb1_q_s4[23:16];
					out_g <= fb1_q_s4[15:8];
					out_b <= fb1_q_s4[7:0];
				end
			end else begin
				out_r <= 8'd0;
				out_g <= 8'd0;
				out_b <= 8'd0;
			end
		end
	end

endmodule

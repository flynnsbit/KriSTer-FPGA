`timescale 1ns / 1ps
/* verilator lint_off DECLFILENAME */
// mister_breakout_emu.sv - Playable 60 FPS MiSTer Breakout / Arkanoid Arcade Core for KV260.
//
// 100% original clean GPL-3.0 SystemVerilog (zero copyrighted ROMs).
// Drop-in compatible with kv260_sys_top.sv (exact Template_MiSTer 'emu' port signature).
//
// Features:
//   - Native 256x224 @ 60.01 Hz RGB888 arcade video (352x263 @ 5.556 MHz = 833,184 clk_50m/frame)
//   - 6-row x 16-column (96) destructible rainbow bricks with 3D bevels & hit-flash particles
//   - Smooth paddle with HPS_JOY0 Left/Right control + built-in Attract-Mode Auto-Play AI
//   - Crisp ball physics with angle deflection off paddle, wall/brick collisions, & level respawn
//   - Top arcade HUD with crisp 3x5 bitmap SCORE (5-digit BCD), LEVEL, and LIVES icons
//   - 2-channel stereo Chiptune SFX synth (square + triangle, stereo-panned by ball X)
//   - Live HP1 SDRAM (kv260_sdram_bridge) + HP0 DDRAM (kv260_ddram_axi) self-test -> DIAG_OUT
//   - Routed through kv260_video_mixer (with optional scandoubler/hq2x via HPS_STATUS[5:4])

module emu (
	input  wire        CLK_50M,
	input  wire        RESET,
	/* verilator lint_off UNUSEDSIGNAL */
	input  wire [48:0] HPS_BUS,
	input  wire [63:0] HPS_STATUS,
	input  wire [31:0] HPS_JOY0,
	input  wire [64:0] HPS_RTC,
	/* verilator lint_on UNUSEDSIGNAL */

	output wire        CLK_VIDEO,
	output wire        CE_PIXEL,
	output wire [12:0] VIDEO_ARX,
	output wire [12:0] VIDEO_ARY,
	output wire [7:0]  VGA_R,
	output wire [7:0]  VGA_G,
	output wire [7:0]  VGA_B,
	output wire        VGA_HS,
	output wire        VGA_VS,
	output wire        VGA_DE,
	output wire [1:0]  VIDEO_ROTATE,

	output reg  signed [15:0] AUDIO_L,
	output reg  signed [15:0] AUDIO_R,

	// MiSTer DDRAM interface (HP0)
	output wire        DDRAM_CLK,
	input  wire        DDRAM_BUSY,
	output reg  [7:0]  DDRAM_BURSTCNT,
	output reg  [28:0] DDRAM_ADDR,
	input  wire [63:0] DDRAM_DOUT,
	input  wire        DDRAM_DOUT_READY,
	output reg         DDRAM_RD,
	output reg  [63:0] DDRAM_DIN,
	output reg  [7:0]  DDRAM_BE,
	output reg         DDRAM_WE,

	// MiSTer SDRAM interface (HP1)
	output reg  [25:0] SDRAM_ADDR,
	output reg  [15:0] SDRAM_DIN,
	input  wire [15:0] SDRAM_DOUT,
	output reg         SDRAM_RD,
	output reg         SDRAM_WR,
	output reg  [1:0]  SDRAM_DS,
	input  wire        SDRAM_READY,
	input  wire        SDRAM_ACK,

	// Diagnostic register:
	//   [0]=sdram_pass, [1]=ddram_pass, [2]=hps_seen, [3]=rtc_seen,
	//   [7:4]=level[3:0], [15:8]=bricks_left[7:0], [31:16]=sdram_rd_val (0xA55A)
	output wire [31:0] DIAG_OUT
);

	assign CLK_VIDEO    = CLK_50M;
	assign DDRAM_CLK    = CLK_50M;
	assign VIDEO_ARX    = 13'd4;
	assign VIDEO_ARY    = 13'd3;
	assign VIDEO_ROTATE = HPS_STATUS[3:2];

	// =========================================================================
	// 1. Live HP1 SDRAM + HP0 DDRAM Self-Test & High-Score Mirror FSM
	// =========================================================================
	localparam [3:0] ST_IDLE     = 4'd0;
	localparam [3:0] ST_SDR_WR   = 4'd1;
	localparam [3:0] ST_SDR_WRW  = 4'd2;
	localparam [3:0] ST_SDR_RD   = 4'd3;
	localparam [3:0] ST_SDR_RDW  = 4'd4;
	localparam [3:0] ST_DDR_WR   = 4'd5;
	localparam [3:0] ST_DDR_WRW  = 4'd6;
	localparam [3:0] ST_DDR_RD   = 4'd7;
	localparam [3:0] ST_DDR_RDW  = 4'd8;
	localparam [3:0] ST_DONE     = 4'd9;

	reg [3:0]  mem_state;
	reg        sdram_pass;
	reg        ddram_pass;
	reg [15:0] sdram_rd_val;

	localparam [15:0] SDRAM_PATTERN = 16'hA55A;
	localparam [63:0] DDRAM_PATTERN = 64'hB8EA_4007_CAFE_2026;

	always @(posedge CLK_50M) begin
		if (RESET) begin
			mem_state      <= ST_IDLE;
			sdram_pass     <= 1'b0;
			ddram_pass     <= 1'b0;
			sdram_rd_val   <= 16'd0;
			SDRAM_ADDR     <= 26'd0;
			SDRAM_DIN      <= 16'd0;
			SDRAM_RD       <= 1'b0;
			SDRAM_WR       <= 1'b0;
			SDRAM_DS       <= 2'b11;
			DDRAM_BURSTCNT <= 8'd1;
			DDRAM_ADDR     <= 29'd0;
			DDRAM_RD       <= 1'b0;
			DDRAM_DIN      <= 64'd0;
			DDRAM_BE       <= 8'hFF;
			DDRAM_WE       <= 1'b0;
		end else begin
			SDRAM_RD <= 1'b0;
			SDRAM_WR <= 1'b0;
			DDRAM_RD <= 1'b0;
			DDRAM_WE <= 1'b0;

			case (mem_state)
				ST_IDLE: begin
					if (SDRAM_READY)
						mem_state <= ST_SDR_WR;
				end
				ST_SDR_WR: begin
					if (SDRAM_READY) begin
						SDRAM_ADDR <= 26'h000_0080;
						SDRAM_DIN  <= SDRAM_PATTERN;
						SDRAM_DS   <= 2'b11;
						SDRAM_WR   <= 1'b1;
						mem_state  <= ST_SDR_WRW;
					end
				end
				ST_SDR_WRW: begin
					if (SDRAM_ACK)
						mem_state <= ST_SDR_RD;
				end
				ST_SDR_RD: begin
					if (SDRAM_READY) begin
						SDRAM_ADDR <= 26'h000_0080;
						SDRAM_RD   <= 1'b1;
						mem_state  <= ST_SDR_RDW;
					end
				end
				ST_SDR_RDW: begin
					if (SDRAM_ACK) begin
						sdram_rd_val <= SDRAM_DOUT;
						sdram_pass   <= (SDRAM_DOUT == SDRAM_PATTERN);
						mem_state    <= ST_DDR_WR;
					end
				end
				ST_DDR_WR: begin
					if (!DDRAM_BUSY) begin
						DDRAM_ADDR     <= 29'h000_0020;
						DDRAM_BURSTCNT <= 8'd1;
						DDRAM_DIN      <= DDRAM_PATTERN;
						DDRAM_BE       <= 8'hFF;
						DDRAM_WE       <= 1'b1;
						mem_state      <= ST_DDR_WRW;
					end
				end
				ST_DDR_WRW: begin
					mem_state <= ST_DDR_RD;
				end
				ST_DDR_RD: begin
					if (!DDRAM_BUSY) begin
						DDRAM_ADDR     <= 29'h000_0020;
						DDRAM_BURSTCNT <= 8'd1;
						DDRAM_RD       <= 1'b1;
						mem_state      <= ST_DDR_RDW;
					end
				end
				ST_DDR_RDW: begin
					if (DDRAM_DOUT_READY) begin
						ddram_pass <= (DDRAM_DOUT == DDRAM_PATTERN);
						mem_state  <= ST_DONE;
					end
				end
				ST_DONE: ;
				default: mem_state <= ST_IDLE;
			endcase
		end
	end

	// =========================================================================
	// 2. Native 256x224 @ 60.01 Hz Arcade Raster Timing Generator
	//    50,000,000 / (9 * 352 * 263) = 60.0107 Hz (833,184 clk_50m cycles/frame)
	// =========================================================================
	localparam [3:0] PIX_DIV_MAX = 4'd8; // divide by 9
	localparam [8:0] H_TOTAL     = 9'd351;
	localparam [8:0] V_TOTAL     = 9'd262;

	reg [3:0] pix_div;
	reg       ce_pix_gen;
	reg [8:0] vx; // 0..351 (256 active + 96 blank)
	reg [8:0] vy; // 0..262 (224 active + 39 blank)

	always @(posedge CLK_50M) begin
		if (RESET) begin
			pix_div    <= 4'd0;
			ce_pix_gen <= 1'b0;
			vx         <= 9'd0;
			vy         <= 9'd0;
		end else begin
			if (pix_div == PIX_DIV_MAX) begin
				pix_div    <= 4'd0;
				ce_pix_gen <= 1'b1;
			end else begin
				pix_div    <= pix_div + 4'd1;
				ce_pix_gen <= 1'b0;
			end

			if (ce_pix_gen) begin
				if (vx == H_TOTAL) begin
					vx <= 9'd0;
					if (vy == V_TOTAL)
						vy <= 9'd0;
					else
						vy <= vy + 9'd1;
				end else begin
					vx <= vx + 9'd1;
				end
			end
		end
	end

	wire raw_hb = (vx >= 9'd256);
	wire raw_vb = (vy >= 9'd224);
	wire raw_hs = (vx >= 9'd272 && vx < 9'd304);
	wire raw_vs = (vy >= 9'd236 && vy < 9'd240);

	// Single-cycle frame tick at start of VBlank (vy == 224, vx == 0)
	wire frame_tick = ce_pix_gen && (vx == 9'd0) && (vy == 9'd224);

	// =========================================================================
	// 3. Breakout / Arkanoid Game Physics, Bricks, AI & BCD Score (60 Hz)
	// =========================================================================
	// Playfield bounds: x in [4..251], y in [23..223]
	// Brick grid: 16 cols x 6 rows = 96 bricks
	//   x0 = 12, pitch = 14 (brick width = 12, gap = 2) -> x in [12..235]
	//   y0 = 32, pitch = 9  (brick height = 7, gap = 2) -> y in [32..85]
	localparam [8:0] PADDLE_W = 9'd36;
	localparam [8:0] PADDLE_Y = 9'd206;

	reg [95:0] bricks;
	reg [7:0]  bricks_left;
	reg [3:0]  level;
	reg [2:0]  lives;
	reg [15:0] frame_cnt;
	reg [8:0]  ai_idle_cnt; // >= 300 frames -> Attract-Mode Auto-Play active

	reg [8:0]  paddle_x;
	reg [8:0]  ball_x;
	reg [8:0]  ball_y;
	reg signed [3:0] ball_vx;
	reg signed [3:0] ball_vy;

	// Visual hit-flash & particle highlight
	reg [3:0]  flash_timer;
	reg [8:0]  flash_x;
	reg [8:0]  flash_y;
	reg        flash_alt;
	reg [3:0]  wall_flash;

	// 5-digit BCD score (00000..99990)
	reg [3:0]  sc_d0, sc_d1, sc_d2, sc_d3, sc_d4;

	// SFX trigger signals (pulsed for 1 cycle on frame_tick)
	reg        sfx_trig;
	reg [2:0]  sfx_kind;  // 0=wall, 1=paddle, 2=brick, 3=miss, 4=level_clear
	reg [2:0]  sfx_pitch; // brick row 0..5

	// Combinational brick index lookup for ball center (no hardware divider)
	wire [8:0] bcx = ball_x + 9'd2;
	wire [8:0] bcy = ball_y + 9'd2;

	reg        bc_in_x;
	reg [3:0]  bc_col;
	always @(*) begin
		bc_in_x = 1'b0;
		bc_col  = 4'd0;
		if      (bcx >= 9'd12  && bcx < 9'd26)  begin bc_in_x = 1'b1; bc_col = 4'd0;  end
		else if (bcx >= 9'd26  && bcx < 9'd40)  begin bc_in_x = 1'b1; bc_col = 4'd1;  end
		else if (bcx >= 9'd40  && bcx < 9'd54)  begin bc_in_x = 1'b1; bc_col = 4'd2;  end
		else if (bcx >= 9'd54  && bcx < 9'd68)  begin bc_in_x = 1'b1; bc_col = 4'd3;  end
		else if (bcx >= 9'd68  && bcx < 9'd82)  begin bc_in_x = 1'b1; bc_col = 4'd4;  end
		else if (bcx >= 9'd82  && bcx < 9'd96)  begin bc_in_x = 1'b1; bc_col = 4'd5;  end
		else if (bcx >= 9'd96  && bcx < 9'd110) begin bc_in_x = 1'b1; bc_col = 4'd6;  end
		else if (bcx >= 9'd110 && bcx < 9'd124) begin bc_in_x = 1'b1; bc_col = 4'd7;  end
		else if (bcx >= 9'd124 && bcx < 9'd138) begin bc_in_x = 1'b1; bc_col = 4'd8;  end
		else if (bcx >= 9'd138 && bcx < 9'd152) begin bc_in_x = 1'b1; bc_col = 4'd9;  end
		else if (bcx >= 9'd152 && bcx < 9'd166) begin bc_in_x = 1'b1; bc_col = 4'd10; end
		else if (bcx >= 9'd166 && bcx < 9'd180) begin bc_in_x = 1'b1; bc_col = 4'd11; end
		else if (bcx >= 9'd180 && bcx < 9'd194) begin bc_in_x = 1'b1; bc_col = 4'd12; end
		else if (bcx >= 9'd194 && bcx < 9'd208) begin bc_in_x = 1'b1; bc_col = 4'd13; end
		else if (bcx >= 9'd208 && bcx < 9'd222) begin bc_in_x = 1'b1; bc_col = 4'd14; end
		else if (bcx >= 9'd222 && bcx < 9'd236) begin bc_in_x = 1'b1; bc_col = 4'd15; end
	end

	reg        bc_in_y;
	reg [2:0]  bc_row;
	always @(*) begin
		bc_in_y = 1'b0;
		bc_row  = 3'd0;
		if      (bcy >= 9'd32 && bcy < 9'd41) begin bc_in_y = 1'b1; bc_row = 3'd0; end
		else if (bcy >= 9'd41 && bcy < 9'd50) begin bc_in_y = 1'b1; bc_row = 3'd1; end
		else if (bcy >= 9'd50 && bcy < 9'd59) begin bc_in_y = 1'b1; bc_row = 3'd2; end
		else if (bcy >= 9'd59 && bcy < 9'd68) begin bc_in_y = 1'b1; bc_row = 3'd3; end
		else if (bcy >= 9'd68 && bcy < 9'd77) begin bc_in_y = 1'b1; bc_row = 3'd4; end
		else if (bcy >= 9'd77 && bcy < 9'd86) begin bc_in_y = 1'b1; bc_row = 3'd5; end
	end

	wire [6:0] bc_idx = {bc_row, bc_col};
	wire       bc_hit = bc_in_x && bc_in_y && (bc_idx < 7'd96) && bricks[bc_idx];

	// Next ball position (signed arithmetic)
	wire signed [9:0] nx_s = $signed({1'b0, ball_x}) + {{6{ball_vx[3]}}, ball_vx};
	wire signed [9:0] ny_s = $signed({1'b0, ball_y}) + {{6{ball_vy[3]}}, ball_vy};

	// AI target paddle center with slight natural sweep so ball explores all angles
	wire [8:0] ai_offset = {6'd0, frame_cnt[6:4]};
	wire [8:0] ai_raw_x  = (ball_x + ai_offset > 9'd21) ? (ball_x + ai_offset - 9'd21) : 9'd6;
	wire [8:0] ai_tgt_x  = (ai_raw_x < 9'd6) ? 9'd6 : ((ai_raw_x > 9'd214) ? 9'd214 : ai_raw_x);
	wire       ai_active = (HPS_STATUS[1] == 1'b0) && (ai_idle_cnt >= 9'd300);

	// Points to add on brick hit (tens digit: 60..10 pts)
	wire [3:0] hit_pts_tens = 4'd6 - {1'b0, bc_row};

	// Paddle hit offset for deflection angle
	wire [8:0] pad_rel = (ball_x + 9'd2 >= paddle_x) ? (ball_x + 9'd2 - paddle_x) : 9'd0;

	always @(posedge CLK_50M) begin
		if (RESET) begin
			bricks      <= 96'hFFFF_FFFF_FFFF_FFFF_FFFF_FFFF;
			bricks_left <= 8'd96;
			level       <= 4'd1;
			lives       <= 3'd3;
			frame_cnt   <= 16'd0;
			ai_idle_cnt <= 9'd300; // Attract-Mode AI active immediately on boot
			paddle_x    <= 9'd110;
			ball_x      <= 9'd126;
			ball_y      <= 9'd124; // Starts heading up into bricks within ~20 frames!
			ball_vx     <= 4'sd2;
			ball_vy     <= -4'sd2;
			flash_timer <= 4'd0;
			flash_x     <= 9'd0;
			flash_y     <= 9'd0;
			flash_alt   <= 1'b0;
			wall_flash  <= 4'd0;
			sc_d0       <= 4'd0;
			sc_d1       <= 4'd0;
			sc_d2       <= 4'd0;
			sc_d3       <= 4'd0;
			sc_d4       <= 4'd0;
			sfx_trig    <= 1'b0;
			sfx_kind    <= 3'd0;
			sfx_pitch   <= 3'd0;
		end else begin
			sfx_trig <= 1'b0;

			if (frame_tick) begin
				frame_cnt <= frame_cnt + 16'd1;

				if (flash_timer != 4'd0)
					flash_timer <= flash_timer - 4'd1;
				if (wall_flash != 4'd0)
					wall_flash <= wall_flash - 4'd1;

				// Player input detection vs 5-second Attract-Mode AI timeout
				if (HPS_JOY0[7:0] != 8'd0) begin
					ai_idle_cnt <= 9'd0;
				end else if (ai_idle_cnt < 9'd300) begin
					ai_idle_cnt <= ai_idle_cnt + 9'd1;
				end

				// Paddle movement (HPS_JOY0[1]=Left, HPS_JOY0[0]=Right, or Attract AI)
				if (HPS_JOY0[1] && !HPS_JOY0[0]) begin
					paddle_x <= (paddle_x > 9'd9) ? (paddle_x - 9'd3) : 9'd6;
				end else if (HPS_JOY0[0] && !HPS_JOY0[1]) begin
					paddle_x <= (paddle_x < 9'd211) ? (paddle_x + 9'd3) : 9'd214;
				end else if (ai_active) begin
					if (paddle_x + 9'd3 < ai_tgt_x)
						paddle_x <= paddle_x + 9'd3;
					else if (paddle_x > ai_tgt_x + 9'd3)
						paddle_x <= paddle_x - 9'd3;
					else
						paddle_x <= ai_tgt_x;
				end

				// Ball movement & collisions
				if (nx_s <= 10'sd5) begin
					ball_x     <= 9'd5;
					ball_vx    <= (ball_vx < 0) ? -ball_vx : ball_vx;
					wall_flash <= 4'd5;
					sfx_trig   <= 1'b1;
					sfx_kind   <= 3'd0;
				end else if (nx_s >= 10'sd247) begin
					ball_x     <= 9'd247;
					ball_vx    <= (ball_vx > 0) ? -ball_vx : ball_vx;
					wall_flash <= 4'd5;
					sfx_trig   <= 1'b1;
					sfx_kind   <= 3'd0;
				end else begin
					ball_x <= nx_s[8:0];
				end

				if (ny_s <= 10'sd24) begin
					ball_y     <= 9'd24;
					ball_vy    <= (ball_vy < 0) ? -ball_vy : ball_vy;
					wall_flash <= 4'd5;
					sfx_trig   <= 1'b1;
					sfx_kind   <= 3'd0;
				end else if (ball_vy > 0 && ny_s >= 10'sd202 && ny_s <= 10'sd210 &&
				             (ball_x + 9'd4 >= paddle_x) && (ball_x <= paddle_x + PADDLE_W)) begin
					// Paddle bounce with 6-zone angle deflection
					ball_y   <= 9'd201;
					ball_vy  <= -4'sd2;
					if      (pad_rel < 9'd6)  ball_vx <= -4'sd3;
					else if (pad_rel < 9'd12) ball_vx <= -4'sd2;
					else if (pad_rel < 9'd18) ball_vx <= -4'sd1;
					else if (pad_rel < 9'd24) ball_vx <=  4'sd1;
					else if (pad_rel < 9'd30) ball_vx <=  4'sd2;
					else                      ball_vx <=  4'sd3;
					sfx_trig <= 1'b1;
					sfx_kind <= 3'd1;
				end else if (ny_s >= 10'sd219) begin
					// Missed bottom: lose life (or auto-refill in attract mode)
					ball_x   <= paddle_x + 9'd16;
					ball_y   <= 9'd180;
					ball_vx  <= frame_cnt[0] ? 4'sd2 : -4'sd2;
					ball_vy  <= -4'sd2;
					if (lives > 3'd1)
						lives <= lives - 3'd1;
					else
						lives <= 3'd3;
					sfx_trig <= 1'b1;
					sfx_kind <= 3'd3;
				end else if (bc_hit) begin
					// Brick collision!
					bricks[bc_idx] <= 1'b0;
					ball_vy        <= -ball_vy;
					ball_y         <= ny_s[8:0];
					flash_timer    <= 4'd8;
					flash_x        <= 9'd12 + ({5'd0, bc_col} * 9'd14);
					flash_y        <= 9'd32 + ({6'd0, bc_row} * 9'd9);
					flash_alt      <= bc_row[0];

					// BCD score increment (+10..+60)
					if ({1'b0, sc_d1} + {1'b0, hit_pts_tens} >= 5'd10) begin
						sc_d1 <= sc_d1 + hit_pts_tens - 4'd10;
						if (sc_d2 == 4'd9) begin
							sc_d2 <= 4'd0;
							if (sc_d3 == 4'd9) begin
								sc_d3 <= 4'd0;
								if (sc_d4 < 4'd9) sc_d4 <= sc_d4 + 4'd1;
							end else begin
								sc_d3 <= sc_d3 + 4'd1;
							end
						end else begin
							sc_d2 <= sc_d2 + 4'd1;
						end
					end else begin
						sc_d1 <= sc_d1 + hit_pts_tens;
					end

					if (bricks_left <= 8'd1) begin
						// Level cleared! Respawn all 96 bricks & play arpeggio
						bricks      <= 96'hFFFF_FFFF_FFFF_FFFF_FFFF_FFFF;
						bricks_left <= 8'd96;
						level       <= (level == 4'd9) ? 4'd1 : (level + 4'd1);
						sfx_trig    <= 1'b1;
						sfx_kind    <= 3'd4;
						sfx_pitch   <= 3'd0;
					end else begin
						bricks_left <= bricks_left - 8'd1;
						sfx_trig    <= 1'b1;
						sfx_kind    <= 3'd2;
						sfx_pitch   <= bc_row;
					end
				end else begin
					ball_y <= ny_s[8:0];
				end
			end
		end
	end

	wire hps_seen = (HPS_STATUS[0] == 1'b1);
	wire rtc_seen = (HPS_RTC[31:0] != 32'd0);
	assign DIAG_OUT = {sdram_rd_val, bricks_left, level, rtc_seen, hps_seen, ddram_pass, sdram_pass};

	// =========================================================================
	// 4. Arcade Video Renderer (HUD + Rainbow Beveled Bricks + Paddle + Ball)
	// =========================================================================
	// Compact 3x5 bitmap digit ROM (0..9)
	function automatic font_digit(input [3:0] d, input [1:0] fx, input [2:0] fy);
		reg [14:0] bm;
		begin
			case (d)
				4'd0: bm = 15'b111_101_101_101_111;
				4'd1: bm = 15'b010_110_010_010_111;
				4'd2: bm = 15'b111_001_111_100_111;
				4'd3: bm = 15'b111_001_111_001_111;
				4'd4: bm = 15'b101_101_111_001_001;
				4'd5: bm = 15'b111_100_111_001_111;
				4'd6: bm = 15'b111_100_111_101_111;
				4'd7: bm = 15'b111_001_001_010_010;
				4'd8: bm = 15'b111_101_111_101_111;
				4'd9: bm = 15'b111_101_111_001_111;
				default: bm = 15'd0;
			endcase
			if (fx < 2'd3 && fy < 3'd5)
				font_digit = bm[14 - (fy * 3 + {1'b0, fx})];
			else
				font_digit = 1'b0;
		end
	endfunction

	// Brick pixel lookup (no hardware divider)
	reg        px_in_bx;
	reg [3:0]  px_col;
	reg [8:0]  px_bx_base;
	always @(*) begin
		px_in_bx   = 1'b0;
		px_col     = 4'd0;
		px_bx_base = 9'd12;
		if      (vx >= 9'd12  && vx < 9'd24)  begin px_in_bx = 1'b1; px_col = 4'd0;  px_bx_base = 9'd12;  end
		else if (vx >= 9'd26  && vx < 9'd38)  begin px_in_bx = 1'b1; px_col = 4'd1;  px_bx_base = 9'd26;  end
		else if (vx >= 9'd40  && vx < 9'd52)  begin px_in_bx = 1'b1; px_col = 4'd2;  px_bx_base = 9'd40;  end
		else if (vx >= 9'd54  && vx < 9'd66)  begin px_in_bx = 1'b1; px_col = 4'd3;  px_bx_base = 9'd54;  end
		else if (vx >= 9'd68  && vx < 9'd80)  begin px_in_bx = 1'b1; px_col = 4'd4;  px_bx_base = 9'd68;  end
		else if (vx >= 9'd82  && vx < 9'd94)  begin px_in_bx = 1'b1; px_col = 4'd5;  px_bx_base = 9'd82;  end
		else if (vx >= 9'd96  && vx < 9'd108) begin px_in_bx = 1'b1; px_col = 4'd6;  px_bx_base = 9'd96;  end
		else if (vx >= 9'd110 && vx < 9'd122) begin px_in_bx = 1'b1; px_col = 4'd7;  px_bx_base = 9'd110; end
		else if (vx >= 9'd124 && vx < 9'd136) begin px_in_bx = 1'b1; px_col = 4'd8;  px_bx_base = 9'd124; end
		else if (vx >= 9'd138 && vx < 9'd150) begin px_in_bx = 1'b1; px_col = 4'd9;  px_bx_base = 9'd138; end
		else if (vx >= 9'd152 && vx < 9'd164) begin px_in_bx = 1'b1; px_col = 4'd10; px_bx_base = 9'd152; end
		else if (vx >= 9'd166 && vx < 9'd178) begin px_in_bx = 1'b1; px_col = 4'd11; px_bx_base = 9'd166; end
		else if (vx >= 9'd180 && vx < 9'd192) begin px_in_bx = 1'b1; px_col = 4'd12; px_bx_base = 9'd180; end
		else if (vx >= 9'd194 && vx < 9'd206) begin px_in_bx = 1'b1; px_col = 4'd13; px_bx_base = 9'd194; end
		else if (vx >= 9'd208 && vx < 9'd220) begin px_in_bx = 1'b1; px_col = 4'd14; px_bx_base = 9'd208; end
		else if (vx >= 9'd222 && vx < 9'd234) begin px_in_bx = 1'b1; px_col = 4'd15; px_bx_base = 9'd222; end
	end
	/* verilator lint_off UNUSEDSIGNAL */
	wire [8:0] px_bx_diff = vx - px_bx_base;
	/* verilator lint_on UNUSEDSIGNAL */
	wire [3:0] px_bx_off  = px_bx_diff[3:0];

	reg        px_in_by;
	reg [2:0]  px_row;
	reg [8:0]  px_by_base;
	always @(*) begin
		px_in_by   = 1'b0;
		px_row     = 3'd0;
		px_by_base = 9'd32;
		if      (vy >= 9'd32 && vy < 9'd39) begin px_in_by = 1'b1; px_row = 3'd0; px_by_base = 9'd32; end
		else if (vy >= 9'd41 && vy < 9'd48) begin px_in_by = 1'b1; px_row = 3'd1; px_by_base = 9'd41; end
		else if (vy >= 9'd50 && vy < 9'd57) begin px_in_by = 1'b1; px_row = 3'd2; px_by_base = 9'd50; end
		else if (vy >= 9'd59 && vy < 9'd66) begin px_in_by = 1'b1; px_row = 3'd3; px_by_base = 9'd59; end
		else if (vy >= 9'd68 && vy < 9'd75) begin px_in_by = 1'b1; px_row = 3'd4; px_by_base = 9'd68; end
		else if (vy >= 9'd77 && vy < 9'd84) begin px_in_by = 1'b1; px_row = 3'd5; px_by_base = 9'd77; end
	end
	/* verilator lint_off UNUSEDSIGNAL */
	wire [8:0] px_by_diff = vy - px_by_base;
	/* verilator lint_on UNUSEDSIGNAL */
	wire [2:0] px_by_off  = px_by_diff[2:0];

	wire [6:0] px_bidx  = {px_row, px_col};
	wire       on_brick = px_in_bx && px_in_by && (px_bidx < 7'd96) && bricks[px_bidx];
	wire       on_flash = (flash_timer != 4'd0) &&
	                      (vx >= flash_x) && (vx < flash_x + 9'd12) &&
	                      (vy >= flash_y) && (vy < flash_y + 9'd7);

	wire on_ball   = (vx >= ball_x) && (vx < ball_x + 9'd4) &&
	                 (vy >= ball_y) && (vy < ball_y + 9'd4);
	wire on_paddle = (vx >= paddle_x) && (vx < paddle_x + PADDLE_W) &&
	                 (vy >= PADDLE_Y) && (vy < PADDLE_Y + 9'd6);
	wire on_wall   = (vy >= 9'd20) && ((vx < 9'd4) || (vx >= 9'd252) || (vy < 9'd23));

	// HUD digits (2x scaled 3x5 font -> 6x10 px per digit at y=5..14)
	wire hud_y_ok = (vy >= 9'd5 && vy < 9'd15);
	/* verilator lint_off UNUSEDSIGNAL */
	wire [8:0] hud_y_diff = vy - 9'd5;
	/* verilator lint_on UNUSEDSIGNAL */
	wire [2:0] hud_fy     = hud_y_diff[3:1];

	reg       hud_dig_en;
	reg [3:0] hud_dig_val;
	reg [8:0] hud_x_base;
	always @(*) begin
		hud_dig_en  = 1'b0;
		hud_dig_val = 4'd0;
		hud_x_base  = 9'd10;
		if (hud_y_ok) begin
			if      (vx >= 9'd10  && vx < 9'd16)  begin hud_dig_en = 1'b1; hud_dig_val = sc_d4; hud_x_base = 9'd10;  end
			else if (vx >= 9'd18  && vx < 9'd24)  begin hud_dig_en = 1'b1; hud_dig_val = sc_d3; hud_x_base = 9'd18;  end
			else if (vx >= 9'd26  && vx < 9'd32)  begin hud_dig_en = 1'b1; hud_dig_val = sc_d2; hud_x_base = 9'd26;  end
			else if (vx >= 9'd34  && vx < 9'd40)  begin hud_dig_en = 1'b1; hud_dig_val = sc_d1; hud_x_base = 9'd34;  end
			else if (vx >= 9'd42  && vx < 9'd48)  begin hud_dig_en = 1'b1; hud_dig_val = sc_d0; hud_x_base = 9'd42;  end
			else if (vx >= 9'd124 && vx < 9'd130) begin hud_dig_en = 1'b1; hud_dig_val = level; hud_x_base = 9'd124; end
		end
	end
	/* verilator lint_off UNUSEDSIGNAL */
	wire [8:0] hud_x_diff = vx - hud_x_base;
	/* verilator lint_on UNUSEDSIGNAL */
	wire       hud_px     = hud_dig_en && font_digit(hud_dig_val, hud_x_diff[2:1], hud_fy);

	// Lives mini-paddle icons at top-right (y=8..11)
	wire on_life0 = (lives >= 3'd1) && (vy >= 9'd8 && vy < 9'd12) && (vx >= 9'd200 && vx < 9'd212);
	wire on_life1 = (lives >= 3'd2) && (vy >= 9'd8 && vy < 9'd12) && (vx >= 9'd216 && vx < 9'd228);
	wire on_life2 = (lives >= 3'd3) && (vy >= 9'd8 && vy < 9'd12) && (vx >= 9'd232 && vx < 9'd244);
	wire on_lives = on_life0 || on_life1 || on_life2;

	// Subtle starfield background
	wire star_hit = ((vx[4:0] ^ vy[4:0]) == 5'd13) && (vx[7:5] == vy[6:4]) && (vy >= 9'd26);

	reg [7:0] raw_r, raw_g, raw_b;
	reg [7:0] br_r, br_g, br_b;

	always @(*) begin
		// Rainbow brick base colors
		case (px_row)
			3'd0: begin br_r = 8'hF8; br_g = 8'h30; br_b = 8'h40; end // Crimson Red
			3'd1: begin br_r = 8'hFF; br_g = 8'h88; br_b = 8'h20; end // Arcade Orange
			3'd2: begin br_r = 8'hFF; br_g = 8'hE0; br_b = 8'h20; end // Golden Yellow
			3'd3: begin br_r = 8'h28; br_g = 8'hE0; br_b = 8'h50; end // Emerald Green
			3'd4: begin br_r = 8'h20; br_g = 8'hD0; br_b = 8'hFF; end // Electric Cyan
			default: begin br_r = 8'hD8; br_g = 8'h40; br_b = 8'hFF; end // Neon Magenta
		endcase

		if (vy < 9'd20) begin
			// Top HUD bar
			if (hud_px) begin
				raw_r = 8'hFF; raw_g = 8'hF0; raw_b = 8'h60;
			end else if (on_lives) begin
				raw_r = 8'h40; raw_g = 8'hE8; raw_b = 8'hFF;
			end else begin
				raw_r = 8'h0C; raw_g = 8'h12; raw_b = 8'h28;
			end
		end else if (on_wall) begin
			// Metallic arcade border (flashes bright cyan on wall bounce)
			if (wall_flash != 4'd0) begin
				raw_r = 8'hB0; raw_g = 8'hF0; raw_b = 8'hFF;
			end else begin
				raw_r = 8'h50; raw_g = 8'h70; raw_b = 8'hA8;
			end
		end else if (on_ball) begin
			// Glowing arcade ball
			raw_r = 8'hFF; raw_g = 8'hFF; raw_b = 8'hE8;
		end else if (on_paddle) begin
			// Beveled metallic paddle with red side bumpers
			if ((vx < paddle_x + 9'd5) || (vx >= paddle_x + PADDLE_W - 9'd5)) begin
				raw_r = 8'hFF; raw_g = 8'h38; raw_b = 8'h48;
			end else if (vy == PADDLE_Y) begin
				raw_r = 8'hE0; raw_g = 8'hFF; raw_b = 8'hFF;
			end else if (vy == PADDLE_Y + 9'd5) begin
				raw_r = 8'h20; raw_g = 8'h78; raw_b = 8'hA0;
			end else begin
				raw_r = 8'h48; raw_g = 8'hD8; raw_b = 8'hF8;
			end
		end else if (on_brick) begin
			// 3D beveled rainbow brick
			if (px_by_off == 3'd0 || px_bx_off == 4'd0) begin
				raw_r = br_r | 8'h40; raw_g = br_g | 8'h40; raw_b = br_b | 8'h40;
			end else if (px_by_off == 3'd6 || px_bx_off == 4'd11) begin
				raw_r = br_r >> 1; raw_g = br_g >> 1; raw_b = br_b >> 1;
			end else begin
				raw_r = br_r; raw_g = br_g; raw_b = br_b;
			end
		end else if (on_flash) begin
			// Brick shatter flash burst
			raw_r = 8'hFF; raw_g = 8'hFF; raw_b = (flash_alt ? 8'hB0 : 8'hFF);
		end else if (star_hit) begin
			raw_r = 8'h48; raw_g = 8'h58; raw_b = 8'h88;
		end else begin
			// Deep arcade space gradient
			raw_r = 8'h06;
			raw_g = 8'h0A;
			raw_b = 8'h18 + {4'd0, vy[7:4]};
		end
	end

	kv260_video_mixer #(
		.LINE_LENGTH(512),
		.HALF_DEPTH (0),
		.GAMMA      (1)
	) u_video_mixer (
		.CLK_VIDEO  (CLK_VIDEO),
		.CE_PIXEL   (CE_PIXEL),
		.ce_pix     (ce_pix_gen),
		.scandoubler(HPS_STATUS[4]),
		.hq2x       (HPS_STATUS[5]),
		.scanlines  (2'b00),
		.gamma_bus  (22'd0),
		.freeze_sync(1'b0),
		.R          (raw_r),
		.G          (raw_g),
		.B          (raw_b),
		.HSync      (raw_hs),
		.VSync      (raw_vs),
		.HBlank     (raw_hb),
		.VBlank     (raw_vb),
		.VGA_R      (VGA_R),
		.VGA_G      (VGA_G),
		.VGA_B      (VGA_B),
		.VGA_VS     (VGA_VS),
		.VGA_HS     (VGA_HS),
		.VGA_DE     (VGA_DE)
	);

	// =========================================================================
	// 5. 2-Channel Stereo Chiptune SFX Synth (Square Lead + Triangle Bass)
	// =========================================================================
	// Half-period counts @ 50 MHz:
	//   180 Hz -> 138889 | 330 Hz -> 75758 | 440 Hz -> 56818
	//   523 Hz -> 47801  | 587 Hz -> 42589 | 659 Hz -> 37936
	//   784 Hz -> 31888  | 880 Hz -> 28409 | 1046 Hz -> 23900
	reg [17:0] lead_period;
	reg [17:0] lead_cnt;
	reg        lead_sq;
	reg [19:0] bass_cnt;
	reg [4:0]  bass_phase; // 0..31 triangle wave
	reg [23:0] env_cnt;    // decaying envelope (counts down to 0)
	reg [1:0]  arp_step;
	reg        arp_active;
	reg [22:0] arp_timer;

	// Background gentle arcade bass pulse every ~0.5 s so audio is continuously alive
	reg [24:0] bg_beat_cnt;
	reg [21:0] bg_env;

	reg [17:0] brick_period;
	always @(*) begin
		case (sfx_pitch)
			3'd5: brick_period = 18'd47801; // C5 (523 Hz)
			3'd4: brick_period = 18'd42589; // D5 (587 Hz)
			3'd3: brick_period = 18'd37936; // E5 (659 Hz)
			3'd2: brick_period = 18'd31888; // G5 (784 Hz)
			3'd1: brick_period = 18'd28409; // A5 (880 Hz)
			default: brick_period = 18'd23900; // C6 (1046 Hz)
		endcase
	end

	wire signed [15:0] lead_amp = {3'b000, env_cnt[23:11]}; // 0..8191
	wire signed [15:0] lead_sig = (env_cnt != 24'd0) ? (lead_sq ? lead_amp : -lead_amp) : 16'sd0;

	// Triangle wave from bass_phase[4:0]: -15..+15 scaled by 256 -> -3840..+3840
	wire [3:0] tri_mag = bass_phase[4] ? (~bass_phase[3:0]) : bass_phase[3:0];
	wire signed [15:0] tri_raw = ($signed({12'd0, tri_mag}) - 16'sd8) <<< 8;
	wire signed [15:0] bass_sig = ((env_cnt != 24'd0) || (bg_env != 22'd0)) ? tri_raw : 16'sd0;

	wire signed [15:0] mix_mono = lead_sig + bass_sig;
	// Subtle stereo panning based on ball X (left half -> slightly louder L, right half -> R)
	wire signed [15:0] pan_l = mix_mono + (ball_x < 9'd128 ? (lead_sig >>> 2) : -(lead_sig >>> 3));
	wire signed [15:0] pan_r = mix_mono + (ball_x >= 9'd128 ? (lead_sig >>> 2) : -(lead_sig >>> 3));

	always @(posedge CLK_50M) begin
		if (RESET) begin
			lead_period <= 18'd56818;
			lead_cnt    <= 18'd0;
			lead_sq     <= 1'b0;
			bass_cnt    <= 20'd0;
			bass_phase  <= 5'd0;
			env_cnt     <= 24'h40_0000; // Boot chime!
			arp_step    <= 2'd0;
			arp_active  <= 1'b0;
			arp_timer   <= 23'd0;
			bg_beat_cnt <= 25'd0;
			bg_env      <= 22'h20_0000;
			AUDIO_L     <= 16'sd0;
			AUDIO_R     <= 16'sd0;
		end else begin
			// Lead SFX trigger
			if (sfx_trig) begin
				arp_active <= 1'b0;
				case (sfx_kind)
					3'd0: begin lead_period <= 18'd75758;  env_cnt <= 24'h28_0000; end // Wall 330 Hz
					3'd1: begin lead_period <= 18'd56818;  env_cnt <= 24'h38_0000; end // Paddle 440 Hz
					3'd2: begin lead_period <= brick_period; env_cnt <= 24'h48_0000; end // Brick 523..1046 Hz
					3'd3: begin lead_period <= 18'd138889; env_cnt <= 24'h60_0000; end // Miss 180 Hz
					3'd4: begin // Level clear arpeggio
						lead_period <= 18'd47801;
						env_cnt     <= 24'h50_0000;
						arp_active  <= 1'b1;
						arp_step    <= 2'd0;
						arp_timer   <= 23'd4_000_000; // 80 ms per note
					end
					default: ;
				endcase
			end else if (arp_active) begin
				if (arp_timer == 23'd0) begin
					if (arp_step == 2'd3) begin
						arp_active <= 1'b0;
					end else begin
						arp_step  <= arp_step + 2'd1;
						arp_timer <= 23'd4_000_000;
						env_cnt   <= 24'h50_0000;
						case (arp_step)
							2'd0: lead_period <= 18'd37936; // E5
							2'd1: lead_period <= 18'd31888; // G5
							default: lead_period <= 18'd23900; // C6
						endcase
					end
				end else begin
					arp_timer <= arp_timer - 23'd1;
				end
			end

			// Decay envelope
			if (env_cnt != 24'd0)
				env_cnt <= env_cnt - 24'd1;

			// Gentle rhythmic sub-bass pulse every ~0.5 s
			if (bg_beat_cnt >= 25'd25_000_000) begin
				bg_beat_cnt <= 25'd0;
				bg_env      <= 22'h28_0000;
			end else begin
				bg_beat_cnt <= bg_beat_cnt + 25'd1;
				if (bg_env != 22'd0)
					bg_env <= bg_env - 22'd1;
			end

			// Lead square oscillator
			if (lead_cnt >= lead_period) begin
				lead_cnt <= 18'd0;
				lead_sq  <= ~lead_sq;
			end else begin
				lead_cnt <= lead_cnt + 18'd1;
			end

			// Bass triangle oscillator (~110 Hz -> 50M / (110 * 32) = 14204 cycles/step)
			if (bass_cnt >= 20'd14204) begin
				bass_cnt   <= 20'd0;
				bass_phase <= bass_phase + 5'd1;
			end else begin
				bass_cnt <= bass_cnt + 20'd1;
			end

			AUDIO_L <= pan_l;
			AUDIO_R <= pan_r;
		end
	end

endmodule
/* verilator lint_on DECLFILENAME */

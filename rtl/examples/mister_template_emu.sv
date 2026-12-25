`timescale 1ns / 1ps
/* verilator lint_off DECLFILENAME */
// mister_template_emu.sv - Genuine drop-in MiSTer Template_MiSTer 'emu' proof core for KV260.
//
// Exercises:
//   - Standard Template_MiSTer emu port list (CLK_50M, RESET, HPS_BUS, CLK_VIDEO, CE_PIXEL,
//     VIDEO_ARX/ARY, VGA_*, AUDIO_L/R, DDRAM_*, SDRAM_*)
//   - Reads HPS status, joystick_0, and RTC
//   - Performs live SDRAM write + readback via kv260_sdram_bridge
//   - Performs live DDRAM 64-bit write + readback via kv260_ddram_axi
//   - Generates a live 256x224 RGB888 test pattern routed through kv260_video_mixer (with hq2x)
//   - Generates a live 16-bit signed stereo audio tone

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

	// MiSTer DDRAM interface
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

	// MiSTer SDRAM interface
	output reg  [25:0] SDRAM_ADDR,
	output reg  [15:0] SDRAM_DIN,
	input  wire [15:0] SDRAM_DOUT,
	output reg         SDRAM_RD,
	output reg         SDRAM_WR,
	output reg  [1:0]  SDRAM_DS,
	input  wire        SDRAM_READY,
	input  wire        SDRAM_ACK,

	// Diagnostic self-test register:
	//   [0]=sdram_pass, [1]=ddram_pass, [2]=hps_seen, [3]=rtc_seen, [15:8]=joy0[7:0], [31:16]=sdram_rd_val
	output wire [31:0] DIAG_OUT
);

	assign CLK_VIDEO    = CLK_50M;
	assign DDRAM_CLK    = CLK_50M;
	assign VIDEO_ARX    = 13'd4;
	assign VIDEO_ARY    = 13'd3;
	assign VIDEO_ROTATE = HPS_STATUS[3:2];

	// =========================================================================
	// 1. Live SDRAM + DDRAM self-test FSM (verifies both AXI4 bridges end-to-end)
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
	localparam [63:0] DDRAM_PATTERN = 64'hCAFE_BABE_1234_5678;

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
						SDRAM_ADDR <= 26'h000_0040;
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
						SDRAM_ADDR <= 26'h000_0040;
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
						DDRAM_ADDR     <= 29'h000_0010;
						DDRAM_BURSTCNT <= 8'd1;
						DDRAM_DIN      <= DDRAM_PATTERN;
						DDRAM_BE       <= 8'hFF;
						DDRAM_WE       <= 1'b1;
						mem_state      <= ST_DDR_WRW;
					end
				end
				ST_DDR_WRW: begin
					// Allow DDRAM_WE pulse to be latched by kv260_ddram_axi
					mem_state <= ST_DDR_RD;
				end
				ST_DDR_RD: begin
					if (!DDRAM_BUSY) begin
						DDRAM_ADDR     <= 29'h000_0010;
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

	wire hps_seen = (HPS_STATUS[0] == 1'b1);
	wire rtc_seen = (HPS_RTC[31:0] != 32'd0);
	assign DIAG_OUT = {sdram_rd_val, HPS_JOY0[7:0], 4'd0, rtc_seen, hps_seen, ddram_pass, sdram_pass};

	// =========================================================================
	// 2. Live 256x224 Video Pattern Generator + kv260_video_mixer (with hq2x)
	// =========================================================================
	reg [8:0] vx;  // 0..271 (256 active + 16 blank)
	reg [7:0] vy;  // 0..231 (224 active + 8 blank)
	reg       ce_pix_gen;

	always @(posedge CLK_50M) begin
		if (RESET) begin
			vx         <= 9'd0;
			vy         <= 8'd0;
			ce_pix_gen <= 1'b0;
		end else begin
			ce_pix_gen <= ~ce_pix_gen;
			if (ce_pix_gen) begin
				if (vx == 9'd271) begin
					vx <= 9'd0;
					if (vy == 8'd231)
						vy <= 8'd0;
					else
						vy <= vy + 8'd1;
				end else begin
					vx <= vx + 9'd1;
				end
			end
		end
	end

	wire raw_hb = (vx >= 9'd256);
	wire raw_vb = (vy >= 8'd224);
	wire raw_hs = (vx >= 9'd260 && vx < 9'd268);
	wire raw_vs = (vy >= 8'd226 && vy < 8'd229);

	// 4-quadrant test pattern modulated by joy0[0]
	wire q_right = (vx >= 9'd128);
	wire q_bot   = (vy >= 8'd112);
	wire [7:0] raw_r = (!q_right && !q_bot) ? 8'hE0 : (q_right && q_bot) ? 8'hF0 : 8'h10;
	wire [7:0] raw_g = (q_right && !q_bot)  ? 8'hE0 : (q_right && q_bot) ? 8'hF0 : 8'h20;
	wire [7:0] raw_b = (!q_right && q_bot)  ? 8'hE0 : (HPS_JOY0[0] ? 8'h80 : 8'h10);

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
	// 3. Live 16-bit Signed Stereo Audio Square-Wave Tone Generator
	// =========================================================================
	reg [7:0] tone_cnt;
	always @(posedge CLK_50M) begin
		if (RESET) begin
			tone_cnt <= 8'd0;
			AUDIO_L  <= 16'sd0;
			AUDIO_R  <= 16'sd0;
		end else begin
			tone_cnt <= tone_cnt + 8'd1;
			AUDIO_L  <= tone_cnt[7] ? 16'sd12000 : -16'sd12000;
			AUDIO_R  <= tone_cnt[6] ? 16'sd8000  : -16'sd8000;
		end
	end

endmodule
/* verilator lint_on DECLFILENAME */

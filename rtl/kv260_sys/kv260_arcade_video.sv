`timescale 1ns / 1ps
// kv260_arcade_video.sv - Drop-in MiSTer arcade_video wrapper for KV260.

module kv260_arcade_video #(
	parameter int WIDTH = 320,
	parameter int DW    = 24,
	parameter int GAMMA = 1
) (
	input  wire          clk_video,
	input  wire          ce_pix,

	input  wire [DW-1:0] RGB_in,
	input  wire          HBlank,
	input  wire          VBlank,
	input  wire          HSync,
	input  wire          VSync,

	output wire          CLK_VIDEO,
	output wire          CE_PIXEL,
	output wire [7:0]    VGA_R,
	output wire [7:0]    VGA_G,
	output wire [7:0]    VGA_B,
	output wire          VGA_HS,
	output wire          VGA_VS,
	output wire          VGA_DE,
	output wire [1:0]    VGA_SL,

	input  wire [2:0]    fx,                 // 0=none, 1=hq2x, 2=sl25, 3=sl50, 4=sl75
	input  wire          forced_scandoubler,
	input  wire          no_rotate,
	input  wire          rotate_ccw,
	input  wire [21:0]   gamma_bus,

	// KV260 ascal TATE rotation control derived from no_rotate / rotate_ccw
	output wire [1:0]    ascal_rotate
);

	assign CLK_VIDEO = clk_video;

	wire [7:0] r8;
	wire [7:0] g8;
	wire [7:0] b8;

	generate
		if (DW == 24) begin : g_rgb888
			assign r8 = RGB_in[23:16];
			assign g8 = RGB_in[15:8];
			assign b8 = RGB_in[7:0];
		end else if (DW == 12) begin : g_rgb444
			assign r8 = {RGB_in[11:8], RGB_in[11:8]};
			assign g8 = {RGB_in[7:4],  RGB_in[7:4]};
			assign b8 = {RGB_in[3:0],  RGB_in[3:0]};
		end else begin : g_rgb_generic
			localparam int CW = (DW >= 3) ? (DW / 3) : 1;
			assign r8 = {RGB_in[3*CW-1 : 2*CW], {(8-CW){1'b0}}};
			assign g8 = {RGB_in[2*CW-1 : 1*CW], {(8-CW){1'b0}}};
			assign b8 = {RGB_in[1*CW-1 : 0],    {(8-CW){1'b0}}};
		end
	endgenerate

	wire use_hq2x = (fx == 3'd1);
	wire [1:0] sl = (fx == 3'd2) ? 2'b01 :
	                (fx == 3'd3) ? 2'b10 :
	                (fx == 3'd4) ? 2'b11 : 2'b00;
	wire use_sd   = forced_scandoubler | (fx != 3'd0);

	assign VGA_SL       = sl;
	assign ascal_rotate = no_rotate ? 2'b00 : (rotate_ccw ? 2'b11 : 2'b01);

	kv260_video_mixer #(
		.LINE_LENGTH(WIDTH > 512 ? 1024 : 512),
		.HALF_DEPTH (0),
		.GAMMA      (GAMMA)
	) u_mixer (
		.CLK_VIDEO  (clk_video),
		.CE_PIXEL   (CE_PIXEL),
		.ce_pix     (ce_pix),
		.scandoubler(use_sd),
		.hq2x       (use_hq2x),
		.scanlines  (sl),
		.gamma_bus  (gamma_bus),
		.freeze_sync(1'b0),
		.R          (r8),
		.G          (g8),
		.B          (b8),
		.HSync      (HSync),
		.VSync      (VSync),
		.HBlank     (HBlank),
		.VBlank     (VBlank),
		.VGA_R      (VGA_R),
		.VGA_G      (VGA_G),
		.VGA_B      (VGA_B),
		.VGA_VS     (VGA_VS),
		.VGA_HS     (VGA_HS),
		.VGA_DE     (VGA_DE)
	);

endmodule

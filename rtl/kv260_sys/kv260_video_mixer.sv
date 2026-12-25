`timescale 1ns / 1ps
// kv260_video_mixer.sv - Drop-in MiSTer Template_MiSTer/sys/video_mixer.sv wrapper for KV260.

module kv260_video_mixer #(
	parameter int LINE_LENGTH = 512,
	/* verilator lint_off UNUSEDPARAM */
	parameter int HALF_DEPTH  = 0,
	parameter int GAMMA       = 1
	/* verilator lint_on UNUSEDPARAM */
) (
	input  wire        CLK_VIDEO,
	output wire        CE_PIXEL,
	input  wire        ce_pix,

	input  wire        scandoubler,
	input  wire        hq2x,
	input  wire [1:0]  scanlines,

	/* verilator lint_off UNUSEDSIGNAL */
	input  wire [21:0] gamma_bus,
	input  wire        freeze_sync,
	/* verilator lint_on UNUSEDSIGNAL */

	input  wire [7:0]  R,
	input  wire [7:0]  G,
	input  wire [7:0]  B,
	input  wire        HSync,
	input  wire        VSync,
	input  wire        HBlank,
	input  wire        VBlank,

	output wire [7:0]  VGA_R,
	output wire [7:0]  VGA_G,
	output wire [7:0]  VGA_B,
	output wire        VGA_VS,
	output wire        VGA_HS,
	output wire        VGA_DE
);


	wire       sd_ce_out;
	wire       sd_hs, sd_vs, sd_hb, sd_vb;
	wire [7:0] sd_r, sd_g, sd_b;

	kv260_scandoubler #(
		.LENGTH(LINE_LENGTH)
	) u_scandoubler (
		.clk_vid   (CLK_VIDEO),
		.ce_pix    (ce_pix),
		.ce_pix_out(sd_ce_out),
		.hq2x      (hq2x),
		.scanlines (hq2x ? 2'b00 : scanlines),
		.hs_in     (HSync),
		.vs_in     (VSync),
		.hb_in     (HBlank),
		.vb_in     (VBlank),
		.r_in      (R),
		.g_in      (G),
		.b_in      (B),
		.hs_out    (sd_hs),
		.vs_out    (sd_vs),
		.hb_out    (sd_hb),
		.vb_out    (sd_vb),
		.r_out     (sd_r),
		.g_out     (sd_g),
		.b_out     (sd_b)
	);

	reg sub_x_tog;
	reg sub_y_tog;
	reg prev_sd_hs;
	always @(posedge CLK_VIDEO) begin
		if (sd_ce_out) begin
			sub_x_tog  <= ~sub_x_tog;
			prev_sd_hs <= sd_hs;
			if (sd_hs && !prev_sd_hs) begin
				sub_x_tog <= 1'b0;
				sub_y_tog <= ~sub_y_tog;
			end
		end
	end

	wire [7:0] hq_r, hq_g, hq_b;
	kv260_hq2x #(
		.LINE_W(LINE_LENGTH)
	) u_hq2x (
		.clk   (CLK_VIDEO),
		.rst   (1'b0),
		.ce_pix(sd_ce_out),
		.enable(hq2x),
		.hs_in (sd_hs),
		.sub_x (sub_x_tog),
		.sub_y (sub_y_tog),
		.r_in  (sd_r),
		.g_in  (sd_g),
		.b_in  (sd_b),
		.r_out (hq_r),
		.g_out (hq_g),
		.b_out (hq_b)
	);

	assign CE_PIXEL = scandoubler ? sd_ce_out : ce_pix;
	assign VGA_HS   = scandoubler ? sd_hs : HSync;
	assign VGA_VS   = scandoubler ? sd_vs : VSync;
	assign VGA_DE   = scandoubler ? ~(sd_hb | sd_vb) : ~(HBlank | VBlank);
	assign VGA_R    = scandoubler ? (hq2x ? hq_r : sd_r) : R;
	assign VGA_G    = scandoubler ? (hq2x ? hq_g : sd_g) : G;
	assign VGA_B    = scandoubler ? (hq2x ? hq_b : sd_b) : B;

endmodule

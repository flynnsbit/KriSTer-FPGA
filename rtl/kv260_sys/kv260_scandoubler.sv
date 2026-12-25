`timescale 1ns / 1ps
// kv260_scandoubler.sv - Reusable 2x line-doubler (15 kHz -> 31 kHz) with scanlines
// Matches MiSTer Template_MiSTer/sys/scandoubler.v port contract.

module kv260_scandoubler #(
	parameter int LENGTH = 1024
) (
	input  wire       clk_vid,
	input  wire       ce_pix,
	output wire       ce_pix_out,

	/* verilator lint_off UNUSEDSIGNAL */
	input  wire       hq2x,
	/* verilator lint_on UNUSEDSIGNAL */
	input  wire [1:0] scanlines,  // 00=off, 01=25%, 10=50%, 11=75%

	input  wire       hs_in,
	input  wire       vs_in,
	input  wire       hb_in,
	input  wire       vb_in,
	input  wire [7:0] r_in,
	input  wire [7:0] g_in,
	input  wire [7:0] b_in,

	output reg        hs_out,
	output reg        vs_out,
	output reg        hb_out,
	output reg        vb_out,
	output reg  [7:0] r_out,
	output reg  [7:0] g_out,
	output reg  [7:0] b_out
);

	localparam int AW = $clog2(LENGTH);

	// Ping-pong 2-line buffer storing {hb, r, g, b}
	reg [24:0] line_buf0 [0:LENGTH-1];
	reg [24:0] line_buf1 [0:LENGTH-1];

	reg          wr_bank;
	reg [AW-1:0] wr_ptr;
	reg [AW-1:0] line_len;
	reg [AW-1:0] rd_ptr;
	reg          rd_pass;      // 0 = first scanline pass, 1 = second (darkened) pass
	reg          prev_hs_in;
	reg          ce_div;

	assign ce_pix_out = ce_pix | ce_div;

	function automatic [7:0] apply_scanline(input [7:0] c, input [1:0] sl);
		case (sl)
			2'b00: apply_scanline = c;
			2'b01: apply_scanline = c - (c >> 2); // 75% brightness (25% scanline)
			2'b10: apply_scanline = c >> 1;       // 50% brightness (50% scanline)
			2'b11: apply_scanline = c >> 2;       // 25% brightness (75% scanline)
		endcase
	endfunction

	wire [24:0] rd_word = wr_bank ? line_buf0[rd_ptr] : line_buf1[rd_ptr];

	always @(posedge clk_vid) begin
		ce_div <= ce_pix;

		if (ce_pix) begin
			prev_hs_in <= hs_in;

			// Capture incoming pixel into active write line buffer
			if (!wr_bank)
				line_buf0[wr_ptr] <= {hb_in, r_in, g_in, b_in};
			else
				line_buf1[wr_ptr] <= {hb_in, r_in, g_in, b_in};

			// Rising HSync swaps ping-pong banks and resets read pointer for 2x replay
			if (hs_in && !prev_hs_in) begin
				line_len <= (wr_ptr == {AW{1'b0}}) ? {{(AW-1){1'b0}}, 1'b1} : wr_ptr;
				wr_ptr   <= {AW{1'b0}};
				wr_bank  <= ~wr_bank;
				rd_ptr   <= {AW{1'b0}};
				rd_pass  <= 1'b0;
			end else if (wr_ptr < LENGTH[AW-1:0] - {{(AW-1){1'b0}}, 1'b1}) begin
				wr_ptr <= wr_ptr + {{(AW-1){1'b0}}, 1'b1};
			end
		end

		// 2x output readout on ce_pix_out
		if (ce_pix_out) begin

			vs_out <= vs_in;
			vb_out <= vb_in;
			hb_out <= rd_word[24];
			hs_out <= (rd_ptr < {{(AW-3){1'b0}}, 3'd4});

			if (rd_pass) begin
				r_out <= apply_scanline(rd_word[23:16], scanlines);
				g_out <= apply_scanline(rd_word[15:8],  scanlines);
				b_out <= apply_scanline(rd_word[7:0],   scanlines);
			end else begin
				r_out <= rd_word[23:16];
				g_out <= rd_word[15:8];
				b_out <= rd_word[7:0];
			end

			if (rd_ptr + {{(AW-1){1'b0}}, 1'b1} >= line_len) begin
				rd_ptr  <= {AW{1'b0}};
				rd_pass <= ~rd_pass;
			end else begin
				rd_ptr <= rd_ptr + {{(AW-1){1'b0}}, 1'b1};
			end
		end
	end

endmodule

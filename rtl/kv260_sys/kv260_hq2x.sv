`timescale 1ns / 1ps
// kv260_hq2x.sv - Edge-preserving 2x pixel scaler (3x3 neighborhood edge detector
//                 + smooth interpolation) matching MiSTer Template_MiSTer/sys/hq2x role.

module kv260_hq2x #(
	parameter int LINE_W = 1024,
	parameter [8:0] EDGE_THRESH = 9'd48
) (
	input  wire       clk,
	input  wire       rst,
	input  wire       ce_pix,
	input  wire       enable,
	input  wire       hs_in,
	input  wire       sub_x,      // 0=left subpixel, 1=right subpixel
	input  wire       sub_y,      // 0=top subpixel,  1=bottom subpixel
	input  wire [7:0] r_in,
	input  wire [7:0] g_in,
	input  wire [7:0] b_in,

	output reg  [7:0] r_out,
	output reg  [7:0] g_out,
	output reg  [7:0] b_out
);

	localparam int AW = $clog2(LINE_W);

	// 2 line buffers to form a 3x3 sliding window (top, mid, bot)
	reg [23:0] lb0 [0:LINE_W-1];
	reg [23:0] lb1 [0:LINE_W-1];

	reg [AW-1:0] x_ptr;
	reg          prev_hs;

	// 3x3 RGB888 neighborhood: {top, mid, bot} x {left, center, right}
	reg [23:0] w_tl, w_tc, w_tr;
	reg [23:0] w_ml, w_mc, w_mr;
	reg [23:0] w_bl, w_bc, w_br;

	function automatic [8:0] abs_diff8(input [7:0] a, input [7:0] b);
		abs_diff8 = (a >= b) ? {1'b0, a - b} : {1'b0, b - a};
	endfunction

	function automatic bit is_similar(input [23:0] p1, input [23:0] p2);
		reg [9:0] d;
		d = {1'b0, abs_diff8(p1[23:16], p2[23:16])}
		  + {1'b0, abs_diff8(p1[15:8],  p2[15:8])}
		  + {1'b0, abs_diff8(p1[7:0],   p2[7:0])};
		is_similar = (d < {1'b0, EDGE_THRESH});
	endfunction

	function automatic [7:0] blend3(input [7:0] c, input [7:0] n1, input [7:0] n2);
		// (2*c + n1 + n2) >> 2
		/* verilator lint_off UNUSEDSIGNAL */
		reg [9:0] sum;
		/* verilator lint_on UNUSEDSIGNAL */
		sum = {1'b0, c, 1'b0} + {2'b00, n1} + {2'b00, n2};
		blend3 = sum[9:2];
	endfunction

	function automatic [7:0] blend2(input [7:0] c, input [7:0] n);
		// (3*c + n) >> 2
		/* verilator lint_off UNUSEDSIGNAL */
		reg [9:0] sum;
		/* verilator lint_on UNUSEDSIGNAL */
		sum = {1'b0, c, 1'b0} + {2'b00, c} + {2'b00, n};
		blend2 = sum[9:2];
	endfunction

	// Select orthogonal neighbors for requested (sub_x, sub_y) quadrant
	wire [23:0] h_nbr = sub_x ? w_mr : w_ml;
	wire [23:0] v_nbr = sub_y ? w_bc : w_tc;
	wire [23:0] d_nbr = sub_y ? (sub_x ? w_br : w_bl) : (sub_x ? w_tr : w_tl);

	wire sim_h = is_similar(w_mc, h_nbr);
	wire sim_v = is_similar(w_mc, v_nbr);
	wire sim_hv = is_similar(h_nbr, v_nbr);
	wire sim_d = is_similar(w_mc, d_nbr);

	always @(posedge clk) begin
		if (rst) begin
			x_ptr   <= {AW{1'b0}};
			prev_hs <= 1'b0;
			w_tl <= 24'd0; w_tc <= 24'd0; w_tr <= 24'd0;
			w_ml <= 24'd0; w_mc <= 24'd0; w_mr <= 24'd0;
			w_bl <= 24'd0; w_bc <= 24'd0; w_br <= 24'd0;
			r_out <= 8'd0; g_out <= 8'd0; b_out <= 8'd0;
		end else if (ce_pix) begin
			prev_hs <= hs_in;

			// Shift 3x3 window horizontally
			w_tl <= w_tc; w_tc <= w_tr; w_tr <= lb1[x_ptr];
			w_ml <= w_mc; w_mc <= w_mr; w_mr <= lb0[x_ptr];
			w_bl <= w_bc; w_bc <= w_br; w_br <= {r_in, g_in, b_in};

			// Roll line buffers
			lb1[x_ptr] <= lb0[x_ptr];
			lb0[x_ptr] <= {r_in, g_in, b_in};

			if (hs_in && !prev_hs)
				x_ptr <= {AW{1'b0}};
			else if (x_ptr < LINE_W[AW-1:0] - {{(AW-1){1'b0}}, 1'b1})
				x_ptr <= x_ptr + {{(AW-1){1'b0}}, 1'b1};

			// Edge-preserving HQ2x output selection
			if (!enable) begin
				r_out <= w_mc[23:16];
				g_out <= w_mc[15:8];
				b_out <= w_mc[7:0];
			end else if (sim_hv && !sim_h && !sim_v) begin
				// Diagonal edge detected: interpolate toward h_nbr & v_nbr
				r_out <= blend3(w_mc[23:16], h_nbr[23:16], v_nbr[23:16]);
				g_out <= blend3(w_mc[15:8],  h_nbr[15:8],  v_nbr[15:8]);
				b_out <= blend3(w_mc[7:0],   h_nbr[7:0],   v_nbr[7:0]);
			end else if (sim_h && sim_v && sim_d) begin
				// Smooth region: gentle 3-tap blend
				r_out <= blend3(w_mc[23:16], h_nbr[23:16], v_nbr[23:16]);
				g_out <= blend3(w_mc[15:8],  h_nbr[15:8],  v_nbr[15:8]);
				b_out <= blend3(w_mc[7:0],   h_nbr[7:0],   v_nbr[7:0]);
			end else if (sim_h) begin
				r_out <= blend2(w_mc[23:16], h_nbr[23:16]);
				g_out <= blend2(w_mc[15:8],  h_nbr[15:8]);
				b_out <= blend2(w_mc[7:0],   h_nbr[7:0]);
			end else if (sim_v) begin
				r_out <= blend2(w_mc[23:16], v_nbr[23:16]);
				g_out <= blend2(w_mc[15:8],  v_nbr[15:8]);
				b_out <= blend2(w_mc[7:0],   v_nbr[7:0]);
			end else begin
				// Sharp edge: preserve center pixel crisply
				r_out <= w_mc[23:16];
				g_out <= w_mc[15:8];
				b_out <= w_mc[7:0];
			end
		end
	end

endmodule

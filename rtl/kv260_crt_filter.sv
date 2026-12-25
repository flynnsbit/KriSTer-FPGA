`timescale 1ns / 1ps
// kv260_crt_filter.sv - Reusable programmable CRT Scanlines + Shadow Mask + Brightness Boost
//
// Zero-latency combinational pixel filter (with 2-FF CDC for crt_ctrl) intended to sit
// right BEFORE kv260_osd_overlay so the OSD remains razor-sharp over CRT-filtered video.
//
// Register 0x6C CRT_CTRL:
//   [1:0] scanline_mode : 0=Off, 1=25% dim, 2=50% dim, 3=75% dim (on y_sub==2)
//   [3:2] mask_mode     : 0=Off, 1=Aperture Grille (RGB 3px), 2=Slot Mask, 3=Dot Triad
//   [5:4] boost_mode    : 0=1.0x, 1=+12.5%, 2=+25%, 3=+37.5% (saturating)

module kv260_crt_filter (
	input  wire        clk_dp,
	input  wire        rst_dp,
	input  wire [7:0]  crt_ctrl,      // from clk_sys domain
	input  wire        active,        // 1 inside game viewport
	input  wire [1:0]  x_mod3,        // 0,1,2 repeating horizontal sub-pixel phase
	input  wire [1:0]  y_sub,         // 0,1,2 within 3x integer-scaled scanline
	input  wire [1:0]  vcnt_low,      // vcnt[1:0] for slot/triad vertical stagger
	input  wire [7:0]  in_r,
	input  wire [7:0]  in_g,
	input  wire [7:0]  in_b,
	output wire [7:0]  out_r,
	output wire [7:0]  out_g,
	output wire [7:0]  out_b
);

	/* verilator lint_off UNUSEDSIGNAL */
	(* ASYNC_REG = "TRUE" *) reg [7:0] ctrl_s1, ctrl_s2;
	/* verilator lint_on UNUSEDSIGNAL */
	always @(posedge clk_dp) begin
		if (rst_dp) begin
			ctrl_s1 <= 8'd0;
			ctrl_s2 <= 8'd0;
		end else begin
			ctrl_s1 <= crt_ctrl;
			ctrl_s2 <= ctrl_s1;
		end
	end

	wire [1:0] scan_mode  = ctrl_s2[1:0];
	wire [1:0] mask_mode  = ctrl_s2[3:2];
	wire [1:0] boost_mode = ctrl_s2[5:4];
	wire       bypass     = !active || (ctrl_s2[5:0] == 6'd0);

	// 1. Optional brightness boost (saturating 9-bit sum)
	function automatic [7:0] apply_boost(input [7:0] c, input [1:0] b);
		reg [8:0] sum;
		begin
			case (b)
				2'd1: sum = {1'b0, c} + {4'd0, c[7:3]};                    // +12.5%
				2'd2: sum = {1'b0, c} + {3'd0, c[7:2]};                    // +25.0%
				2'd3: sum = {1'b0, c} + {3'd0, c[7:2]} + {4'd0, c[7:3]};   // +37.5%
				default: sum = {1'b0, c};
			endcase
			apply_boost = sum[8] ? 8'hFF : sum[7:0];
		end
	endfunction

	wire [7:0] br = apply_boost(in_r, boost_mode);
	wire [7:0] bg = apply_boost(in_g, boost_mode);
	wire [7:0] bb = apply_boost(in_b, boost_mode);

	// 2. Scanline darkening on y_sub == 2 (bottom line of each 3x arcade line)
	wire on_scanline = (y_sub == 2'd2) && (scan_mode != 2'd0);
	function automatic [7:0] apply_scan(input [7:0] c, input [1:0] sm, input en);
		begin
			if (!en) apply_scan = c;
			else case (sm)
				2'd1: apply_scan = c - {2'd0, c[7:2]};        // 75% (25% dim)
				2'd2: apply_scan = {1'b0, c[7:1]};            // 50% (50% dim)
				2'd3: apply_scan = {2'd0, c[7:2]};            // 25% (75% dim)
				default: apply_scan = c;
			endcase
		end
	endfunction

	wire [7:0] sr = apply_scan(br, scan_mode, on_scanline);
	wire [7:0] sg = apply_scan(bg, scan_mode, on_scanline);
	wire [7:0] sb = apply_scan(bb, scan_mode, on_scanline);

	// 3. Shadow Mask (subtle phosphor channel attenuation: non-primary channels at 75%)
	function automatic [7:0] dim75(input [7:0] c);
		dim75 = c - {2'd0, c[7:2]};
	endfunction

	reg [7:0] mr, mg, mb;
	always @(*) begin
		mr = sr; mg = sg; mb = sb;
		case (mask_mode)
			2'd1: begin
				// Aperture Grille: vertical RGB phosphor stripes (x_mod3 = 0:R, 1:G, 2:B)
				case (x_mod3)
					2'd0: begin mg = dim75(sg); mb = dim75(sb); end
					2'd1: begin mr = dim75(sr); mb = dim75(sb); end
					default: begin mr = dim75(sr); mg = dim75(sg); end
				endcase
			end
			2'd2: begin
				// Slot Mask: staggered RGB slots + horizontal slot dark bar on alternating rows
				if (vcnt_low == 2'd3 && x_mod3 == 2'd2) begin
					mr = {1'b0, sr[7:1]}; mg = {1'b0, sg[7:1]}; mb = {1'b0, sb[7:1]};
				end else begin
					case ((x_mod3 + {1'b0, vcnt_low[1]}) % 3)
						0: begin mg = dim75(sg); mb = dim75(sb); end
						1: begin mr = dim75(sr); mb = dim75(sb); end
						default: begin mr = dim75(sr); mg = dim75(sg); end
					endcase
				end
			end
			2'd3: begin
				// Dot Triad: delta-staggered RGB phosphor dots
				case ((x_mod3 + vcnt_low) % 3)
					0: begin mg = dim75(sg); mb = dim75(sb); end
					1: begin mr = dim75(sr); mb = dim75(sb); end
					default: begin mr = dim75(sr); mg = dim75(sg); end
				endcase
			end
			default: ;
		endcase
	end

	assign out_r = bypass ? in_r : mr;
	assign out_g = bypass ? in_g : mg;
	assign out_b = bypass ? in_b : mb;

endmodule

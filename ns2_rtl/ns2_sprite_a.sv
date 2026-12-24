// Sprites (A) (namcos2_sprite.cpp draw_sprites; tools/ns2_model.py
// sprites_a is the specification): renders one line of the 128 sprites of
// the bank gfx_ctrl & 0xf into the sprite line buffer, in list order, a
// later sprite overwriting an earlier one.
//
// A sprite is 32x32 (w0 bit 9) or a 16x16 quarter of one (w1 bits 0, 1),
// 8 bpp, pen 0xff transparent. MAME's zoom reduces to a screen size of
// sizex x sizey (sizex halved for 16x16), the source stepping by
// (gw << 16) / size per screen pixel, from the far edge when flipped:
//   row = ((flipy ? sh - 1 - i : i) * dy) >> 16, col likewise.
//   ypos = (0x1ff - (w0 & 0x1ff)) - 0x50 + 2, xpos = (w2 & 0x7ff) - 0x50 + 7
// The sprite ROM row is 32 bytes (obj_layout: four bytes carry four pixels,
// bit planes interleaved), fetched as four 64-bit bursts.
// Clipping is left to the mixer, which masks the whole picture with the
// C116 window: drawing outside it changes nothing that is shown.
module ns2_sprite_a (
	input             clk,
	input             reset,
	input             start,
	input      [7:0]  y,
	output reg        busy,
	input      [15:0] gfx_ctrl,
	input             pri4,          // the priority callback: 4 bits (finallap), else & 7
	input             spr_fl,        // Final Lap's older board: sprite w1[12:2], 32 wide = w1[13]
	input             mh,            // Metal Hawk: 8 words a sprite, raw 8 bpp rows, rot90
	// sprite RAM, video port: data one clock after the address
	output reg [12:0] sr_addr,
	input      [15:0] sr_data,
	// sprite ROM: 64-bit bursts, burst = sprite * 128 + row * 4 + group pair;
	// bit 19: Metal Hawk's xy-swapped decode (a transposed copy of the ROM)
	output reg        s_req,
	output reg [19:0] s_addr,
	input             s_ack,
	input             s_valid,
	input      [63:0] s_data,
	// sprite line buffer: {valid, pri[3:0], colour[11:0]}
	output reg        lb_we,
	output reg [8:0]  lb_x,
	output reg [16:0] lb_d
);
	// (gw << 16) / n for n = 1..64, gw = 16 or 32: MAME's zoom step, from a
	// table of (32 << 16) / n (a divider does not fit a clock); for gw 16 it
	// is halved, floor(floor(x / n) / 2) being floor(x / 2n)
	// Explicit combinational ROM (Vivado 2024.1 tied dual-read initial-array dxs to GND)
	function [21:0] ztab_rom(input [6:0] n);
		case (n)
			7'd0: ztab_rom = 22'd0;
			7'd1: ztab_rom = 22'd2097152;
			7'd2: ztab_rom = 22'd1048576;
			7'd3: ztab_rom = 22'd699050;
			7'd4: ztab_rom = 22'd524288;
			7'd5: ztab_rom = 22'd419430;
			7'd6: ztab_rom = 22'd349525;
			7'd7: ztab_rom = 22'd299593;
			7'd8: ztab_rom = 22'd262144;
			7'd9: ztab_rom = 22'd233016;
			7'd10: ztab_rom = 22'd209715;
			7'd11: ztab_rom = 22'd190650;
			7'd12: ztab_rom = 22'd174762;
			7'd13: ztab_rom = 22'd161319;
			7'd14: ztab_rom = 22'd149796;
			7'd15: ztab_rom = 22'd139810;
			7'd16: ztab_rom = 22'd131072;
			7'd17: ztab_rom = 22'd123361;
			7'd18: ztab_rom = 22'd116508;
			7'd19: ztab_rom = 22'd110376;
			7'd20: ztab_rom = 22'd104857;
			7'd21: ztab_rom = 22'd99864;
			7'd22: ztab_rom = 22'd95325;
			7'd23: ztab_rom = 22'd91180;
			7'd24: ztab_rom = 22'd87381;
			7'd25: ztab_rom = 22'd83886;
			7'd26: ztab_rom = 22'd80659;
			7'd27: ztab_rom = 22'd77672;
			7'd28: ztab_rom = 22'd74898;
			7'd29: ztab_rom = 22'd72315;
			7'd30: ztab_rom = 22'd69905;
			7'd31: ztab_rom = 22'd67650;
			7'd32: ztab_rom = 22'd65536;
			7'd33: ztab_rom = 22'd63550;
			7'd34: ztab_rom = 22'd61680;
			7'd35: ztab_rom = 22'd59918;
			7'd36: ztab_rom = 22'd58254;
			7'd37: ztab_rom = 22'd56679;
			7'd38: ztab_rom = 22'd55188;
			7'd39: ztab_rom = 22'd53773;
			7'd40: ztab_rom = 22'd52428;
			7'd41: ztab_rom = 22'd51150;
			7'd42: ztab_rom = 22'd49932;
			7'd43: ztab_rom = 22'd48770;
			7'd44: ztab_rom = 22'd47662;
			7'd45: ztab_rom = 22'd46603;
			7'd46: ztab_rom = 22'd45590;
			7'd47: ztab_rom = 22'd44620;
			7'd48: ztab_rom = 22'd43690;
			7'd49: ztab_rom = 22'd42799;
			7'd50: ztab_rom = 22'd41943;
			7'd51: ztab_rom = 22'd41120;
			7'd52: ztab_rom = 22'd40329;
			7'd53: ztab_rom = 22'd39568;
			7'd54: ztab_rom = 22'd38836;
			7'd55: ztab_rom = 22'd38130;
			7'd56: ztab_rom = 22'd37449;
			7'd57: ztab_rom = 22'd36792;
			7'd58: ztab_rom = 22'd36157;
			7'd59: ztab_rom = 22'd35544;
			7'd60: ztab_rom = 22'd34952;
			7'd61: ztab_rom = 22'd34379;
			7'd62: ztab_rom = 22'd33825;
			7'd63: ztab_rom = 22'd33288;
			7'd64: ztab_rom = 22'd32768;
			7'd65: ztab_rom = 22'd32263;
			7'd66: ztab_rom = 22'd31775;
			7'd67: ztab_rom = 22'd31300;
			7'd68: ztab_rom = 22'd30840;
			7'd69: ztab_rom = 22'd30393;
			7'd70: ztab_rom = 22'd29959;
			7'd71: ztab_rom = 22'd29537;
			7'd72: ztab_rom = 22'd29127;
			7'd73: ztab_rom = 22'd28728;
			7'd74: ztab_rom = 22'd28339;
			7'd75: ztab_rom = 22'd27962;
			7'd76: ztab_rom = 22'd27594;
			7'd77: ztab_rom = 22'd27235;
			7'd78: ztab_rom = 22'd26886;
			7'd79: ztab_rom = 22'd26546;
			7'd80: ztab_rom = 22'd26214;
			7'd81: ztab_rom = 22'd25890;
			7'd82: ztab_rom = 22'd25575;
			7'd83: ztab_rom = 22'd25266;
			7'd84: ztab_rom = 22'd24966;
			7'd85: ztab_rom = 22'd24672;
			7'd86: ztab_rom = 22'd24385;
			7'd87: ztab_rom = 22'd24105;
			7'd88: ztab_rom = 22'd23831;
			7'd89: ztab_rom = 22'd23563;
			7'd90: ztab_rom = 22'd23301;
			7'd91: ztab_rom = 22'd23045;
			7'd92: ztab_rom = 22'd22795;
			7'd93: ztab_rom = 22'd22550;
			7'd94: ztab_rom = 22'd22310;
			7'd95: ztab_rom = 22'd22075;
			7'd96: ztab_rom = 22'd21845;
			7'd97: ztab_rom = 22'd21620;
			7'd98: ztab_rom = 22'd21399;
			7'd99: ztab_rom = 22'd21183;
			7'd100: ztab_rom = 22'd20971;
			7'd101: ztab_rom = 22'd20763;
			7'd102: ztab_rom = 22'd20560;
			7'd103: ztab_rom = 22'd20360;
			7'd104: ztab_rom = 22'd20164;
			7'd105: ztab_rom = 22'd19972;
			7'd106: ztab_rom = 22'd19784;
			7'd107: ztab_rom = 22'd19599;
			7'd108: ztab_rom = 22'd19418;
			7'd109: ztab_rom = 22'd19239;
			7'd110: ztab_rom = 22'd19065;
			7'd111: ztab_rom = 22'd18893;
			7'd112: ztab_rom = 22'd18724;
			7'd113: ztab_rom = 22'd18558;
			7'd114: ztab_rom = 22'd18396;
			7'd115: ztab_rom = 22'd18236;
			7'd116: ztab_rom = 22'd18078;
			7'd117: ztab_rom = 22'd17924;
			7'd118: ztab_rom = 22'd17772;
			7'd119: ztab_rom = 22'd17623;
			7'd120: ztab_rom = 22'd17476;
			7'd121: ztab_rom = 22'd17331;
			7'd122: ztab_rom = 22'd17189;
			7'd123: ztab_rom = 22'd17050;
			7'd124: ztab_rom = 22'd16912;
			7'd125: ztab_rom = 22'd16777;
			7'd126: ztab_rom = 22'd16644;
			7'd127: ztab_rom = 22'd16513;
			default: ztab_rom = 22'd0;
		endcase
	endfunction
	function [21:0] zstep(input g32, input [6:0] n);
		reg [21:0] z;
		begin
			z = ztab_rom(n);
			zstep = g32 ? z : {1'b0, z[21:1]};
		end
	endfunction

	// the four pixels of a 4-byte group (obj_layout): pixel k's planes
	// 0..7 (MSB first) are bits 7-k and 3-k of bytes 0..3
	function [7:0] opix(input [31:0] g, input [1:0] k);
		opix = {g[7 - k], g[3 - k], g[15 - k], g[11 - k], g[23 - k], g[19 - k], g[31 - k], g[27 - k]};
	endfunction

	localparam S_IDLE = 0, S_W0 = 1, S_W0D = 2, S_W0C = 3, S_W1 = 4, S_W2 = 5, S_W3 = 6, S_W3D = 7,
	           S_CHK = 8, S_ROW = 9, S_FETCH = 10, S_WAIT = 11, S_DRAW = 12, S_NEXT = 13, S_W4 = 14, S_W4D = 15;
	reg [3:0]  st;
	reg [7:0]  yl;
	reg [6:0]  n;              // sprite index
	reg [12:0] base;
	reg [15:0] w0, w1, w2, w3, w6;     // Metal Hawk: w2 = word 3, w3 = word 7, w6 = word 6
	reg [1:0]  wsel;
	reg [7:0]  row_pix [0:31];
	reg [2:0]  nreq, nrx;
	reg [6:0]  j;
	reg [21:0] dxs, dys;
	reg [27:0] acc;

	wire        is32  = mh ? w6[3] : spr_fl ? w1[13] : w0[9];
	wire [6:0]  sizey = {1'b0, w0[15:10]} + 7'd1;
	wire [5:0]  sx0   = mh ? w2[15:10] : w3[15:10];
	// the screen width: MAME's (scalex * gw + 0x8000) >> 16; Metal Hawk's
	// scalex always divides by 0x20, so a 16-wide sprite is (sizex + 1) / 2
	wire [6:0]  sw    = mh ? (is32 ? {1'b0, sx0} : ({1'b0, sx0} + 7'd1) >> 1)
	                       : (is32 ? {1'b0, sx0} : {2'b0, sx0[5:1]});
	wire [6:0]  sh    = sizey;
	// Metal Hawk moves a smaller 32 x 32 sprite: x - (32 - w) / 8, y + (32 - h) / 12
	wire [5:0]  gx    = 6'd32 - sx0[5:0];
	wire [5:0]  gy    = 6'd32 - sizey[5:0];
	wire [2:0]  adjx  = (mh && is32 && sx0 < 6'd32) ? gx[5:3] : 3'd0;
	wire [1:0]  adjy  = (mh && is32 && sizey < 7'd32) ? (gy >= 6'd24 ? 2'd2 : gy >= 6'd12 ? 2'd1 : 2'd0) : 2'd0;
	wire signed [10:0] ypos = 11'sd433 - $signed({2'b0, w0[8:0]}) + $signed({9'd0, adjy});   // (0x1ff - y) - 0x50 + 2
	wire signed [12:0] xpos = (mh ? $signed({3'b0, w2[9:0]}) : $signed({2'b0, w2[10:0]})) - 13'sd73 - $signed({10'd0, adjx});
	wire signed [11:0] yrel = $signed({4'b0, yl}) - ypos;
	wire        gw32  = is32;
	wire [4:0]  qy    = (!is32 && w1[1]) ? 5'd16 : 5'd0;
	wire [4:0]  qx    = (!is32 && w1[0]) ? 5'd16 : 5'd0;
	wire        flipx = mh ? w6[1] : w1[14], flipy = mh ? w6[2] : w1[15];
	wire [11:0] sprn  = spr_fl ? {1'b0, w1[12:2]} : w1[13:2];
	wire [3:0]  spri  = mh ? w3[3:0] : {pri4 && w3[3], w3[2:0]};
	wire [3:0]  scol  = w3[7:4];

	// the row this line shows, and the drawn pixel's source column
	wire [6:0]  ii    = flipy ? sh - 7'd1 - yrel[6:0] : yrel[6:0];
	wire [28:0] rowp  = ii * dys;
	wire [4:0]  row   = rowp[20:16] + qy;
	wire [6:0]  jj    = flipx ? sw - 7'd1 - j : j;
	wire [28:0] colp  = jj * dxs;
	wire [4:0]  col   = colp[20:16];
	wire signed [13:0] xs = xpos + $signed({7'd0, j});
	wire [7:0]  pen   = row_pix[col];

	integer b;
	always @(posedge clk) begin
		lb_we <= 1'b0;
		if (reset) begin
			st <= S_IDLE; busy <= 1'b0; s_req <= 1'b0;
		end else case (st)
			S_IDLE: if (start) begin
				yl <= y; n <= 0; base <= {gfx_ctrl[3:0], 9'd0}; busy <= 1'b1; st <= S_W0;
			end
			// w0 first: most sprites are not on this line
			S_W0:  begin sr_addr <= mh ? {n, 3'd0} : base + {4'd0, n, 2'd0}; st <= S_W0D; end
			S_W0D: st <= S_W0C;
			S_W0C: begin
				w0 <= sr_data;
				sr_addr <= mh ? {n, 3'd1} : base + {4'd0, n, 2'd1}; st <= S_W1;
			end
			S_W1: begin
				// w0 is in: the line test (sh >= 2 is MAME's sizey - 1 != 0);
				// Metal Hawk's position also depends on word 6, so it tests later
				if (!mh && ($signed({4'b0, yl}) < ypos || $signed({4'b0, yl}) >= ypos + $signed({4'b0, sh}) || sh < 7'd2))
					st <= S_NEXT;
				else begin sr_addr <= mh ? {n, 3'd3} : base + {4'd0, n, 2'd2}; st <= S_W2; end
			end
			S_W2: begin w1 <= sr_data; sr_addr <= mh ? {n, 3'd6} : base + {4'd0, n, 2'd3}; st <= S_W3; end
			S_W3: begin w2 <= sr_data; if (mh) sr_addr <= {n, 3'd7}; st <= S_W3D; end
			S_W3D: begin
				if (mh) begin w6 <= sr_data; st <= S_W4; end
				else begin w3 <= sr_data; st <= S_CHK; end
			end
			S_W4: begin w3 <= sr_data; st <= S_W4D; end
			S_W4D: begin
				if ($signed({4'b0, yl}) < ypos || $signed({4'b0, yl}) >= ypos + $signed({4'b0, sh}) || sh < 7'd2) st <= S_NEXT;
				else st <= S_CHK;
			end
			S_CHK: begin
				if (sw == 0 || xpos + $signed({6'd0, sw}) <= 0 || xpos >= 13'sd288) st <= S_NEXT;
				else begin
					dxs <= zstep(gw32, sw); dys <= zstep(gw32, sh);
					st <= S_ROW;
				end
			end
			S_ROW: begin
				// the row's bursts: 4 for 32 wide, 2 for a 16-wide quarter
				nreq <= 0; nrx <= 0;
				s_req <= 1'b1; s_addr <= {mh && w6[0], sprn, row, qx[4:3]};
				st <= S_FETCH;
			end
			S_FETCH: if (s_ack) begin
				if (nreq + 1'd1 == (is32 ? 3'd4 : 3'd2)) begin s_req <= 1'b0; st <= S_WAIT; end
				else s_addr <= s_addr + 1'd1;
				nreq <= nreq + 1'd1;
			end
			S_WAIT: if (nrx == (is32 ? 3'd4 : 3'd2)) begin j <= 0; st <= S_DRAW; end
			S_DRAW: begin
				if (xs >= 0 && xs < 14'sd288 && pen != 8'hff) begin
					lb_we <= 1'b1; lb_x <= xs[8:0];
					lb_d  <= {1'b1, spri, scol, pen};
				end
				if (j + 1'd1 == sw) st <= S_NEXT;
				j <= j + 1'd1;
			end
			S_NEXT: begin
				if (n == 7'd127) begin busy <= 1'b0; st <= S_IDLE; end
				else begin n <= n + 1'd1; st <= S_W0; end
			end
			default: st <= S_IDLE;
		endcase
		// the row's bursts, in order: 8 pixels each (obj_layout, or raw bytes)
		if (!reset && s_valid) begin
			for (b = 0; b < 8; b = b + 1)
				row_pix[{nrx[1:0], b[2:0]}] <= mh ? s_data[8 * b +: 8] : opix(s_data[32 * b[2] +: 32], b[1:0]);
			nrx <= nrx + 1'd1;
		end
	end
endmodule

`timescale 1ns / 1ps
// kv260_ddr_fb.sv - Full MiSTer ascal DDR4 Triple-Buffered Framebuffer + 480i Deinterlacing.
//
// Features:
//   - Lock-free triple buffering (wr_buf, ready_buf, rd_buf) with 2-FF ASYNC_REG CDC
//     for tear-free async refresh-rate conversion (50/54.7/59.94/60 Hz -> 60 Hz DP).
//   - 480i Interlace support (vga_f1):
//       deint_mode = 2'b00: Progressive (dst_y = wr_y, rotate bank every VSync)
//       deint_mode = 2'b01: Bob         (dst_y = wr_y, rotate bank every field)
//       deint_mode = 2'b10: Weave       (dst_y = {wr_y, vga_f1}, rotate after odd field f1=1)
//   - 64-bit AXI4 Master (M_AXI) packing 2x RGB32 pixels per 64-bit beat:
//       * Strict APERTURE_MASK address clamping inside reserved DDR4 carveout
//       * Strict AXI4 4 KB boundary burst splitting (A3.4.1)
//       * Explicit awcache/arcache=4'b0011, awprot/arprot=3'b000
//       * bresp/rresp/rlast checking into sticky axi_err
//   - Clean 3-domain CDC: clk_video -> Gray-coded async FIFO -> m_axi_aclk ->
//     dual-clock ping-pong line cache -> clk_out.

module kv260_ddr_fb #(
	parameter [31:0] BASE_ADDR     = 32'h6000_0000,
	parameter [31:0] APERTURE_MASK = 32'h0FFF_FFFF,
	parameter [31:0] BANK_STRIDE   = 32'h0040_0000, // 4 MB per bank (3 banks = 12 MB)
	parameter [31:0] LINE_STRIDE   = 32'h0000_1000, // 4096 B per line (up to 1024 RGB32 px)
	parameter int    MAX_W         = 1024,
	parameter int    MAX_H         = 768,
	parameter int    BURST_BEATS   = 16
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
	input  wire        vga_f1,      // 0 = even field, 1 = odd field (480i)
	input  wire [1:0]  deint_mode,  // 00=prog, 01=bob, 10=weave

	// AXI4 64-bit Master domain (ZynqMP HP port)
	input  wire        m_axi_aclk,
	input  wire        m_axi_aresetn,

	output wire [3:0]  m_axi_awid,
	output reg  [31:0] m_axi_awaddr,
	output reg  [7:0]  m_axi_awlen,
	output wire [2:0]  m_axi_awsize,
	output wire [1:0]  m_axi_awburst,
	output wire        m_axi_awlock,
	output wire [3:0]  m_axi_awcache,
	output wire [2:0]  m_axi_awprot,
	output wire [3:0]  m_axi_awqos,
	output reg         m_axi_awvalid,
	input  wire        m_axi_awready,

	output reg  [63:0] m_axi_wdata,
	output wire [7:0]  m_axi_wstrb,
	output reg         m_axi_wlast,
	output reg         m_axi_wvalid,
	input  wire        m_axi_wready,

	/* verilator lint_off UNUSEDSIGNAL */
	input  wire [3:0]  m_axi_bid,
	/* verilator lint_on UNUSEDSIGNAL */
	input  wire [1:0]  m_axi_bresp,
	input  wire        m_axi_bvalid,
	output wire        m_axi_bready,

	output wire [3:0]  m_axi_arid,
	output reg  [31:0] m_axi_araddr,
	output reg  [7:0]  m_axi_arlen,
	output wire [2:0]  m_axi_arsize,
	output wire [1:0]  m_axi_arburst,
	output wire        m_axi_arlock,
	output wire [3:0]  m_axi_arcache,
	output wire [2:0]  m_axi_arprot,
	output wire [3:0]  m_axi_arqos,
	output reg         m_axi_arvalid,
	input  wire        m_axi_arready,

	/* verilator lint_off UNUSEDSIGNAL */
	input  wire [3:0]  m_axi_rid,
	/* verilator lint_on UNUSEDSIGNAL */
	input  wire [63:0] m_axi_rdata,
	input  wire [1:0]  m_axi_rresp,
	input  wire        m_axi_rlast,
	input  wire        m_axi_rvalid,
	output wire        m_axi_rready,

	// Display output domain
	input  wire        clk_out,
	input  wire        rst_out,
	/* verilator lint_off UNUSEDSIGNAL */
	input  wire [11:0] out_x,
	input  wire [11:0] out_y,
	input  wire [11:0] out_w,
	input  wire [11:0] out_h,
	/* verilator lint_on UNUSEDSIGNAL */
	input  wire        out_de,
	input  wire        out_vs,

	output reg  [7:0]  out_r,
	output reg  [7:0]  out_g,
	output reg  [7:0]  out_b,
	output reg         out_valid,

	// Telemetry & status
	output wire [1:0]  wr_buf_idx,
	output wire [1:0]  ready_buf_idx,
	output wire [1:0]  rd_buf_idx,
	output reg  [11:0] meas_w,
	output reg  [11:0] meas_h,
	output reg         axi_err,
	output reg  [31:0] frames_written
);

	localparam [10:0] MAX_W_U11 = MAX_W[10:0];
	localparam [10:0] MAX_H_U11 = MAX_H[10:0];
	localparam [4:0]  BURST_MAX = BURST_BEATS[4:0];

	// Static AXI4 tie-offs (FPGA Bug P2 compliant)
	assign m_axi_awid    = 4'd0;
	assign m_axi_awsize  = 3'b011; // 8 bytes (64-bit)
	assign m_axi_awburst = 2'b01;  // INCR
	assign m_axi_awlock  = 1'b0;
	assign m_axi_awcache = 4'b0011;
	assign m_axi_awprot  = 3'b000;
	assign m_axi_awqos   = 4'd0;
	assign m_axi_wstrb   = 8'hFF;

	assign m_axi_arid    = 4'd0;
	assign m_axi_arsize  = 3'b011; // 8 bytes (64-bit)
	assign m_axi_arburst = 2'b01;  // INCR
	assign m_axi_arlock  = 1'b0;
	assign m_axi_arcache = 4'b0011;
	assign m_axi_arprot  = 3'b000;
	assign m_axi_arqos   = 4'd0;

	// =========================================================================
	// 1. Triple-Buffer Bank CDC (clk_video <-> m_axi_aclk <-> clk_out)
	// =========================================================================
	reg [1:0]  wr_buf_vid;
	reg [11:0] meas_w_vid;
	reg [31:0] frames_written_vid;
	reg        wfifo_ovf;

	// Published from m_axi_aclk strictly after WS_B acks final burst of frame (EOF marker)
	reg [1:0]  ready_buf_axi;
	reg        ready_tog_axi;
	reg [11:0] meas_w_axi, meas_h_axi;
	reg [31:0] frames_written_axi;

	assign wr_buf_idx    = wr_buf_vid;
	assign ready_buf_idx = ready_buf_axi;

	reg [1:0]  rd_buf_out;
	reg        rd_buf_tog_out;
	assign rd_buf_idx = rd_buf_out;

	// Toggle-handshake CDC for rd_buf_out (clk_out -> clk_video, zero multi-bit skew)
	(* ASYNC_REG = "TRUE" *) reg rd_buf_tog_vid_s0, rd_buf_tog_vid_s1, rd_buf_tog_vid_s2;
	reg [1:0] rd_buf_vid_lat;
	always @(posedge clk_video) begin
		if (rst_video) begin
			rd_buf_tog_vid_s0 <= 1'b0;
			rd_buf_tog_vid_s1 <= 1'b0;
			rd_buf_tog_vid_s2 <= 1'b0;
			rd_buf_vid_lat    <= 2'd0;
		end else begin
			rd_buf_tog_vid_s0 <= rd_buf_tog_out;
			rd_buf_tog_vid_s1 <= rd_buf_tog_vid_s0;
			rd_buf_tog_vid_s2 <= rd_buf_tog_vid_s1;
			if (rd_buf_tog_vid_s1 != rd_buf_tog_vid_s2)
				rd_buf_vid_lat <= rd_buf_out;
		end
	end

	// Next free triple-buffer bank helper: pick bank != cur_ready && != cur_rd
	function automatic [1:0] pick_next_buf(input [1:0] cur_ready, input [1:0] cur_rd);
		begin
			if (cur_ready != 2'd0 && cur_rd != 2'd0)
				pick_next_buf = 2'd0;
			else if (cur_ready != 2'd1 && cur_rd != 2'd1)
				pick_next_buf = 2'd1;
			else
				pick_next_buf = 2'd2;
		end
	endfunction

	// =========================================================================
	// 2. Gray-Coded Async Write FIFO (clk_video -> m_axi_aclk)
	//    Entry (87b): {is_eof, buf[1:0], dst_y[10:0], beat_x[8:0], pix64[63:0]}
	//    When is_eof=1, pix64 carries {8'd0, meas_w[11:0], meas_h[11:0], frames[31:0]}.
	// =========================================================================
	localparam int WFIFO_AW    = 6; // 64 entries
	localparam int WFIFO_DEPTH = 1 << WFIFO_AW;
	localparam int WFIFO_W     = 1 + 2 + 11 + 9 + 64;

	(* ram_style = "distributed" *) reg [WFIFO_W-1:0] wfifo_mem [0:WFIFO_DEPTH-1];

	reg [WFIFO_AW:0] wfifo_wbin, wfifo_wgray;
	reg [WFIFO_AW:0] wfifo_rbin, wfifo_rgray;

	(* ASYNC_REG = "TRUE" *) reg [WFIFO_AW:0] wfifo_rgray_s0, wfifo_rgray_s1;
	(* ASYNC_REG = "TRUE" *) reg [WFIFO_AW:0] wfifo_wgray_s0, wfifo_wgray_s1;

	function automatic [WFIFO_AW:0] bin2gray(input [WFIFO_AW:0] b);
		bin2gray = b ^ (b >> 1);
	endfunction

	wire [WFIFO_AW:0] wfifo_wbin_next  = wfifo_wbin + {{WFIFO_AW{1'b0}}, 1'b1};
	wire [WFIFO_AW:0] wfifo_wgray_next = bin2gray(wfifo_wbin_next);
	wire wfifo_full = (wfifo_wgray_next == {~wfifo_rgray_s1[WFIFO_AW:WFIFO_AW-1],
	                                         wfifo_rgray_s1[WFIFO_AW-2:0]});

	wire wfifo_empty = (wfifo_rgray == wfifo_wgray_s1);

	always @(posedge clk_video) begin
		if (rst_video) begin
			wfifo_rgray_s0 <= {(WFIFO_AW+1){1'b0}};
			wfifo_rgray_s1 <= {(WFIFO_AW+1){1'b0}};
		end else begin
			wfifo_rgray_s0 <= wfifo_rgray;
			wfifo_rgray_s1 <= wfifo_rgray_s0;
		end
	end

	always @(posedge m_axi_aclk) begin
		if (!m_axi_aresetn) begin
			wfifo_wgray_s0 <= {(WFIFO_AW+1){1'b0}};
			wfifo_wgray_s1 <= {(WFIFO_AW+1){1'b0}};
		end else begin
			wfifo_wgray_s0 <= wfifo_wgray;
			wfifo_wgray_s1 <= wfifo_wgray_s0;
		end
	end

	// =========================================================================
	// 3. Video Input Packer & 480i Deinterlacing (clk_video)
	// =========================================================================
	reg [10:0] wr_x, wr_y;
	reg        pix_half;
	reg [31:0] pix_lo;
	reg        prev_de, prev_hs, prev_vs;
	reg        line_had_de, frame_had_de;
	reg        last_f1;

	wire [10:0] dst_y_cur = (deint_mode == 2'b10) ? {wr_y[9:0], vga_f1} : wr_y;
	wire [10:0] dst_y_eol = (deint_mode == 2'b10) ? {wr_y[9:0], last_f1} : wr_y;
	wire [31:0] cur_pix32 = {8'h00, vga_r, vga_g, vga_b};
	wire [11:0] eof_meas_h = (deint_mode == 2'b10) ? {1'b0, wr_y[9:0], 1'b0} : {1'b0, wr_y};
	wire [31:0] eof_frames = frames_written_vid + 32'd1;

	always @(posedge clk_video) begin
		if (rst_video) begin
			wr_buf_vid         <= 2'd0;
			meas_w_vid         <= 12'd0;
			frames_written_vid <= 32'd0;
			wfifo_ovf          <= 1'b0;
			wr_x               <= 11'd0;
			wr_y               <= 11'd0;
			pix_half           <= 1'b0;
			pix_lo             <= 32'd0;
			prev_de            <= 1'b0;
			prev_hs            <= 1'b0;
			prev_vs            <= 1'b0;
			line_had_de        <= 1'b0;
			frame_had_de       <= 1'b0;
			last_f1            <= 1'b0;
			wfifo_wbin         <= {(WFIFO_AW+1){1'b0}};
			wfifo_wgray        <= {(WFIFO_AW+1){1'b0}};
		end else if (ce_pixel) begin
			prev_de <= vga_de;
			prev_hs <= vga_hs;
			prev_vs <= vga_vs;

			if (vga_vs && !prev_vs) begin
				// VSync rising edge: push EOF marker into wfifo so m_axi_aclk publishes
				// ready_tog_axi strictly after WS_B acks the final AXI4 write burst.
				if (frame_had_de && ((deint_mode != 2'b10) || last_f1)) begin
					if (!wfifo_full) begin
						wfifo_mem[wfifo_wbin[WFIFO_AW-1:0]] <= {
							1'b1, wr_buf_vid, 11'd0, 9'd0,
							8'd0, meas_w_vid, eof_meas_h, eof_frames
						};
						wfifo_wbin  <= wfifo_wbin_next;
						wfifo_wgray <= wfifo_wgray_next;
					end else begin
						wfifo_ovf <= 1'b1;
					end
					wr_buf_vid         <= pick_next_buf(wr_buf_vid, rd_buf_vid_lat);
					frames_written_vid <= eof_frames;
				end
				wr_x         <= 11'd0;
				wr_y         <= 11'd0;
				pix_half     <= 1'b0;
				line_had_de  <= 1'b0;
				frame_had_de <= 1'b0;
			end else if (vga_de) begin
				line_had_de  <= 1'b1;
				frame_had_de <= 1'b1;
				last_f1      <= vga_f1;
				if (wr_x < MAX_W_U11 && dst_y_cur < MAX_H_U11) begin
					if (!pix_half) begin
						pix_lo   <= cur_pix32;
						pix_half <= 1'b1;
					end else begin
						pix_half <= 1'b0;
						if (!wfifo_full) begin
							wfifo_mem[wfifo_wbin[WFIFO_AW-1:0]] <= {
								1'b0, wr_buf_vid, dst_y_cur, wr_x[9:1], cur_pix32, pix_lo
							};
							wfifo_wbin  <= wfifo_wbin_next;
							wfifo_wgray <= wfifo_wgray_next;
						end else begin
							wfifo_ovf <= 1'b1;
						end
					end
				end
				wr_x <= wr_x + 11'd1;
			end else if ((prev_de && !vga_de) || (vga_hs && !prev_hs && line_had_de)) begin
				// End of active line (use last_f1 for weave odd-pixel flush)
				if (line_had_de) begin
					if (pix_half && wr_x <= MAX_W_U11 && dst_y_eol < MAX_H_U11) begin
						if (!wfifo_full) begin
							wfifo_mem[wfifo_wbin[WFIFO_AW-1:0]] <= {
								1'b0, wr_buf_vid, dst_y_eol, wr_x[9:1], 32'd0, pix_lo
							};
							wfifo_wbin  <= wfifo_wbin_next;
							wfifo_wgray <= wfifo_wgray_next;
						end else begin
							wfifo_ovf <= 1'b1;
						end
					end
					if (wr_x > 11'd0)
						meas_w_vid <= {1'b0, wr_x};
					wr_y        <= wr_y + 11'd1;
					wr_x        <= 11'd0;
					pix_half    <= 1'b0;
					line_had_de <= 1'b0;
				end
			end
		end
	end

	// =========================================================================
	// 4. AXI4 Write Burst Engine (m_axi_aclk) - 4 KB Split + APERTURE_MASK
	// =========================================================================
	reg [63:0] wb_data [0:BURST_BEATS-1];
	reg [1:0]  wb_buf;
	reg [10:0] wb_y;
	reg [8:0]  wb_beat;
	reg [4:0]  wb_cnt;
	reg [4:0]  wb_idx;
	reg [4:0]  wb_cur_len;

	localparam [1:0] WS_COLLECT = 2'd0;
	localparam [1:0] WS_AW      = 2'd1;
	localparam [1:0] WS_W       = 2'd2;
	localparam [1:0] WS_B       = 2'd3;
	reg [1:0] w_state;

	wire [WFIFO_W-1:0] wfifo_head = wfifo_mem[wfifo_rbin[WFIFO_AW-1:0]];
	wire        head_is_eof = wfifo_head[86];
	wire [1:0]  head_buf    = wfifo_head[85:84];
	wire [10:0] head_y      = wfifo_head[83:73];
	wire [8:0]  head_beat   = wfifo_head[72:64];
	wire [63:0] head_pix64  = wfifo_head[63:0];

	wire [8:0] wb_next_beat = wb_beat + {4'd0, wb_cnt};
	wire head_contig = !head_is_eof &&
	                   ((wb_cnt == 5'd0) ||
	                    ((head_buf == wb_buf) && (head_y == wb_y) && (head_beat == wb_next_beat)));

	wire [31:0] wr_raw_off  = ({30'd0, wb_buf} * BANK_STRIDE) +
	                          ({21'd0, wb_y}   * LINE_STRIDE) +
	                          {20'd0, wb_beat, 3'b000};
	wire [31:0] wr_addr_msk = BASE_ADDR + (wr_raw_off & APERTURE_MASK);
	wire [9:0]  wr_to_4k    = 10'd512 - {1'b0, wr_addr_msk[11:3]};
	wire [4:0]  wr_rem      = wb_cnt - wb_idx;
	wire [4:0]  wr_chunk    = ({5'd0, wr_rem} > wr_to_4k) ? wr_to_4k[4:0] : wr_rem;
	wire [3:0]  wb_idx_next = wb_idx[3:0] + 4'd1;

	assign m_axi_bready = (w_state == WS_B);

	reg axi_wr_err;

	always @(posedge m_axi_aclk) begin
		if (!m_axi_aresetn) begin
			w_state       <= WS_COLLECT;
			wfifo_rbin    <= {(WFIFO_AW+1){1'b0}};
			wfifo_rgray   <= {(WFIFO_AW+1){1'b0}};
			wb_buf        <= 2'd0;
			wb_y          <= 11'd0;
			wb_beat       <= 9'd0;
			wb_cnt        <= 5'd0;
			wb_idx        <= 5'd0;
			wb_cur_len    <= 5'd0;
			m_axi_awaddr  <= 32'd0;
			m_axi_awlen   <= 8'd0;
			m_axi_awvalid <= 1'b0;
			m_axi_wdata   <= 64'd0;
			m_axi_wlast        <= 1'b0;
			m_axi_wvalid       <= 1'b0;
			axi_wr_err         <= 1'b0;
			ready_buf_axi      <= 2'd0;
			ready_tog_axi      <= 1'b0;
			meas_w_axi         <= 12'd0;
			meas_h_axi         <= 12'd0;
			frames_written_axi <= 32'd0;
		end else begin
			case (w_state)
				WS_COLLECT: begin
					if (!wfifo_empty && head_is_eof && (wb_cnt == 5'd0)) begin
						// All prior bursts of this frame have been ACKed in WS_B; publish now!
						ready_buf_axi      <= head_buf;
						meas_w_axi         <= head_pix64[55:44];
						meas_h_axi         <= head_pix64[43:32];
						frames_written_axi <= head_pix64[31:0];
						ready_tog_axi      <= ~ready_tog_axi;
						wfifo_rbin         <= wfifo_rbin + {{WFIFO_AW{1'b0}}, 1'b1};
						wfifo_rgray        <= bin2gray(wfifo_rbin + {{WFIFO_AW{1'b0}}, 1'b1});
					end else if (!wfifo_empty && (wb_cnt < BURST_MAX) && head_contig) begin
						if (wb_cnt == 5'd0) begin
							wb_buf  <= head_buf;
							wb_y    <= head_y;
							wb_beat <= head_beat;
						end
						wb_data[wb_cnt[3:0]] <= head_pix64;
						wb_cnt      <= wb_cnt + 5'd1;
						wfifo_rbin  <= wfifo_rbin + {{WFIFO_AW{1'b0}}, 1'b1};
						wfifo_rgray <= bin2gray(wfifo_rbin + {{WFIFO_AW{1'b0}}, 1'b1});
					end else if (wb_cnt > 5'd0) begin
						// Emit AXI4 write burst (strictly 4 KB split)
						wb_idx        <= 5'd0;
						wb_cur_len    <= wr_chunk;
						m_axi_awaddr  <= wr_addr_msk;
						m_axi_awlen   <= {3'd0, wr_chunk - 5'd1};
						m_axi_awvalid <= 1'b1;
						w_state       <= WS_AW;
					end
				end

				WS_AW: begin
					if (m_axi_awvalid && m_axi_awready) begin
						m_axi_awvalid <= 1'b0;
						m_axi_wdata   <= wb_data[wb_idx[3:0]];
						m_axi_wlast   <= (wb_cur_len == 5'd1);
						m_axi_wvalid  <= 1'b1;
						w_state       <= WS_W;
					end
				end

				WS_W: begin
					if (m_axi_wvalid && m_axi_wready) begin
						if (m_axi_wlast) begin
							m_axi_wvalid <= 1'b0;
							m_axi_wlast  <= 1'b0;
							wb_idx       <= wb_idx + 5'd1;
							wb_beat      <= wb_beat + 9'd1;
							w_state      <= WS_B;
						end else begin
							wb_idx      <= wb_idx + 5'd1;
							wb_beat     <= wb_beat + 9'd1;
							wb_cur_len  <= wb_cur_len - 5'd1;
							m_axi_wdata <= wb_data[wb_idx_next];
							m_axi_wlast <= (wb_cur_len == 5'd2);
						end
					end
				end

				WS_B: begin
					if (m_axi_bvalid && m_axi_bready) begin
						if (m_axi_bresp != 2'b00)
							axi_wr_err <= 1'b1;
						if (wb_idx < wb_cnt) begin
							// Remaining beats after a 4 KB boundary split
							wb_cur_len    <= wr_chunk;
							m_axi_awaddr  <= wr_addr_msk;
							m_axi_awlen   <= {3'd0, wr_chunk - 5'd1};
							m_axi_awvalid <= 1'b1;
							w_state       <= WS_AW;
						end else begin
							wb_cnt  <= 5'd0;
							wb_idx  <= 5'd0;
							w_state <= WS_COLLECT;
						end
					end
				end

				default: w_state <= WS_COLLECT;
			endcase
		end
	end

	// =========================================================================
	// 5. Ping-Pong Dual-Clock Line Cache + AXI4 Read Prefetch (m_axi_aclk -> clk_out)
	// =========================================================================
	(* ram_style = "block" *) reg [63:0] rd_line_ram [0:1023]; // 2 lines x 512 x 64b

	// Prefetch request registers in clk_out
	reg        pref_tog_out;
	reg [1:0]  pref_buf_out;
	reg [10:0] pref_y_out;
	reg [9:0]  pref_beats_out;

	// Sync prefetch toggle into m_axi_aclk
	(* ASYNC_REG = "TRUE" *) reg pref_tog_axi_s0, pref_tog_axi_s1, pref_tog_axi_s2;
	always @(posedge m_axi_aclk) begin
		if (!m_axi_aresetn) begin
			pref_tog_axi_s0 <= 1'b0;
			pref_tog_axi_s1 <= 1'b0;
			pref_tog_axi_s2 <= 1'b0;
		end else begin
			pref_tog_axi_s0 <= pref_tog_out;
			pref_tog_axi_s1 <= pref_tog_axi_s0;
			pref_tog_axi_s2 <= pref_tog_axi_s1;
		end
	end
	wire pref_req_pulse = (pref_tog_axi_s1 != pref_tog_axi_s2);

	localparam [1:0] RS_IDLE = 2'd0;
	localparam [1:0] RS_AR   = 2'd1;
	localparam [1:0] RS_R    = 2'd2;
	reg [1:0]  r_state;
	reg        r_pend;
	reg [1:0]  r_buf, r_pend_buf;
	reg [10:0] r_y,   r_pend_y;
	reg [9:0]  r_rem, r_pend_beats;
	reg [8:0]  r_beat;
	reg [4:0]  r_burst_rem;
	reg        axi_rd_err;

	wire [31:0] rd_raw_off  = ({30'd0, r_buf} * BANK_STRIDE) +
	                          ({21'd0, r_y}   * LINE_STRIDE) +
	                          {20'd0, r_beat, 3'b000};
	wire [31:0] rd_addr_msk = BASE_ADDR + (rd_raw_off & APERTURE_MASK);
	wire [9:0]  rd_to_4k    = 10'd512 - {1'b0, rd_addr_msk[11:3]};
	wire [9:0]  rd_cap_max  = (r_rem > {5'd0, BURST_MAX}) ? {5'd0, BURST_MAX} : r_rem;
	wire [4:0]  rd_chunk    = (rd_cap_max > rd_to_4k) ? rd_to_4k[4:0] : rd_cap_max[4:0];

	assign m_axi_rready = (r_state == RS_R);

	always @(posedge m_axi_aclk) begin
		if (!m_axi_aresetn) begin
			r_state       <= RS_IDLE;
			r_pend        <= 1'b0;
			r_buf         <= 2'd0;
			r_y           <= 11'd0;
			r_rem         <= 10'd0;
			r_pend_buf    <= 2'd0;
			r_pend_y      <= 11'd0;
			r_pend_beats  <= 10'd0;
			r_beat        <= 9'd0;
			r_burst_rem   <= 5'd0;
			m_axi_araddr  <= 32'd0;
			m_axi_arlen   <= 8'd0;
			m_axi_arvalid <= 1'b0;
			axi_rd_err    <= 1'b0;
		end else begin
			if (pref_req_pulse) begin
				r_pend       <= 1'b1;
				r_pend_buf   <= pref_buf_out;
				r_pend_y     <= pref_y_out;
				r_pend_beats <= pref_beats_out;
			end

			case (r_state)
				RS_IDLE: begin
					if (r_pend && r_pend_beats > 10'd0) begin
						r_pend <= 1'b0;
						r_buf  <= r_pend_buf;
						r_y    <= r_pend_y;
						r_rem  <= r_pend_beats;
						r_beat <= 9'd0;
						r_state <= RS_AR;
					end
				end

				RS_AR: begin
					if (!m_axi_arvalid) begin
						m_axi_araddr  <= rd_addr_msk;
						m_axi_arlen   <= {3'd0, rd_chunk - 5'd1};
						m_axi_arvalid <= 1'b1;
						r_burst_rem   <= rd_chunk;
					end else if (m_axi_arready) begin
						m_axi_arvalid <= 1'b0;
						r_state       <= RS_R;
					end
				end

				RS_R: begin
					if (m_axi_rvalid && m_axi_rready) begin
						rd_line_ram[{r_y[0], r_beat}] <= m_axi_rdata;
						if (m_axi_rresp != 2'b00)
							axi_rd_err <= 1'b1;
						r_beat <= r_beat + 9'd1;
						if (r_rem > 10'd0)
							r_rem <= r_rem - 10'd1;
						if (r_burst_rem > 5'd0)
							r_burst_rem <= r_burst_rem - 5'd1;

						// Strictly exit RS_R only on m_axi_rlast (FPGA Bug P2 #12)
						if (m_axi_rlast) begin
							if (r_burst_rem != 5'd1)
								axi_rd_err <= 1'b1;
							if (r_rem <= 10'd1)
								r_state <= RS_IDLE;
							else
								r_state <= RS_AR;
						end else if (r_burst_rem == 5'd1) begin
							axi_rd_err <= 1'b1; // missing rlast
						end
					end
				end

				default: r_state <= RS_IDLE;
			endcase
		end
	end

	(* ASYNC_REG = "TRUE" *) reg wfifo_ovf_axi_s0, wfifo_ovf_axi_s1;
	always @(posedge m_axi_aclk) begin
		if (!m_axi_aresetn) begin
			wfifo_ovf_axi_s0 <= 1'b0;
			wfifo_ovf_axi_s1 <= 1'b0;
			axi_err          <= 1'b0;
		end else begin
			wfifo_ovf_axi_s0 <= wfifo_ovf;
			wfifo_ovf_axi_s1 <= wfifo_ovf_axi_s0;
			if (axi_wr_err || axi_rd_err || wfifo_ovf_axi_s1)
				axi_err <= 1'b1;
		end
	end

	// =========================================================================
	// 6. Display Output Readout & Line Prefetch Scheduler (clk_out)
	// =========================================================================
	(* ASYNC_REG = "TRUE" *) reg ready_tog_out_s0, ready_tog_out_s1, ready_tog_out_s2;
	reg [1:0]  ready_buf_lat_out;
	reg        prev_out_vs, prev_out_de;

	wire [11:0] eff_line_w   = (meas_w > 12'd0) ? meas_w : ((out_w > 12'd0) ? out_w : 12'd640);
	wire [11:0] eff_beats_12 = (eff_line_w + 12'd1) >> 1;
	wire [9:0]  eff_beats    = (eff_beats_12 > 12'd512) ? 10'd512 :
	                           (eff_beats_12 == 12'd0)  ? 10'd1   : eff_beats_12[9:0];

	always @(posedge clk_out) begin
		if (rst_out) begin
			ready_tog_out_s0  <= 1'b0;
			ready_tog_out_s1  <= 1'b0;
			ready_tog_out_s2  <= 1'b0;
			ready_buf_lat_out <= 2'd0;
			rd_buf_out        <= 2'd0;
			rd_buf_tog_out    <= 1'b0;
			meas_w            <= 12'd0;
			meas_h            <= 12'd0;
			frames_written    <= 32'd0;
			prev_out_vs       <= 1'b0;
			prev_out_de       <= 1'b0;
			pref_tog_out      <= 1'b0;
			pref_buf_out      <= 2'd0;
			pref_y_out        <= 11'd0;
			pref_beats_out    <= 10'd320;
		end else begin
			ready_tog_out_s0 <= ready_tog_axi;
			ready_tog_out_s1 <= ready_tog_out_s0;
			ready_tog_out_s2 <= ready_tog_out_s1;
			prev_out_vs      <= out_vs;
			prev_out_de      <= out_de;

			if (ready_tog_out_s1 != ready_tog_out_s2) begin
				ready_buf_lat_out <= ready_buf_axi;
				meas_w            <= meas_w_axi;
				meas_h            <= meas_h_axi;
				frames_written    <= frames_written_axi;
			end

			if (out_vs && !prev_out_vs) begin
				// Atomic tear-free bank swap at VBlank + toggle CDC + prefetch line 0
				rd_buf_out     <= ready_buf_lat_out;
				rd_buf_tog_out <= ~rd_buf_tog_out;
				pref_buf_out   <= ready_buf_lat_out;
				pref_y_out     <= 11'd0;
				pref_beats_out <= eff_beats;
				pref_tog_out   <= ~pref_tog_out;
			end else if (out_de && !prev_out_de) begin
				// Start of active line out_y: prefetch line out_y + 1 into alternate ping-pong bank
				if ({1'b0, out_y[10:0]} + 12'd1 < {1'b0, MAX_H_U11}) begin
					pref_buf_out   <= rd_buf_out;
					pref_y_out     <= out_y[10:0] + 11'd1;
					pref_beats_out <= eff_beats;
					pref_tog_out   <= ~pref_tog_out;
				end
			end
		end
	end

	// 2-stage synchronous line-cache readout (Stage 1: BRAM read, Stage 2: pixel unpack)
	/* verilator lint_off UNUSEDSIGNAL */
	reg [63:0] rd_q_s1;
	/* verilator lint_on UNUSEDSIGNAL */
	reg        rd_slot_s1, rd_de_s1;
	always @(posedge clk_out) begin
		rd_q_s1 <= rd_line_ram[{out_y[0], out_x[9:1]}];
	end

	always @(posedge clk_out) begin
		if (rst_out) begin
			rd_slot_s1 <= 1'b0;
			rd_de_s1   <= 1'b0;
			out_r      <= 8'd0;
			out_g      <= 8'd0;
			out_b      <= 8'd0;
			out_valid  <= 1'b0;
		end else begin
			rd_slot_s1 <= out_x[0];
			rd_de_s1   <= out_de;
			out_valid  <= rd_de_s1;
			if (rd_de_s1) begin
				if (rd_slot_s1) begin
					out_r <= rd_q_s1[55:48];
					out_g <= rd_q_s1[47:40];
					out_b <= rd_q_s1[39:32];
				end else begin
					out_r <= rd_q_s1[23:16];
					out_g <= rd_q_s1[15:8];
					out_b <= rd_q_s1[7:0];
				end
			end else begin
				out_r <= 8'd0;
				out_g <= 8'd0;
				out_b <= 8'd0;
			end
		end
	end

endmodule

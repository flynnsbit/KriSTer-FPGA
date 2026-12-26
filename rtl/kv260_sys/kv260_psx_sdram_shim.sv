`timescale 1ns / 1ps
// kv260_psx_sdram_shim.sv - Drop-in 32 MB HP1 DDR4-backed replacement for PSX_MiSTer rtl/sdram.sv.
// Routes PSX ch1 (32b/cache128b/dma128b reads), ch2 (32b writes), ch3 (BIOS/EXE/cheat R/W),
// and dmafifo (32b writes) to KV260's u_sdram_bridge (kv260_sdram_bridge, 64 KB URAM L1 + 32 MB DDR4)
// via a 4-phase toggle CDC between clk (clk_3x, 101.67 MHz) and b_clk (CLK_50M, 50 MHz).

/* verilator lint_off UNUSEDSIGNAL */
module sdram
(
	input              init,
	input              clk,         // ~101.67 MHz (clk_3x)
	input              clk_base,    // ~33.89 MHz  (clk_1x)
	input              SDRAM_EN,

	inout  wire [15:0] SDRAM_DQ,
	output wire [12:0] SDRAM_A,
	output wire        SDRAM_DQML,
	output wire        SDRAM_DQMH,
	output wire  [1:0] SDRAM_BA,
	output wire        SDRAM_nCS,
	output wire        SDRAM_nWE,
	output wire        SDRAM_nRAS,
	output wire        SDRAM_nCAS,
	output wire        SDRAM_CKE,
	output wire        SDRAM_CLK,

	input              refreshForce,
	output wire        ram_idle,

	input      [26:0]  ch1_addr,
	output reg [127:0] ch1_dout,
	output reg [31:0]  ch1_dout32,
	input      [15:0]  ch1_din,
	input              ch1_req,
	input              ch1_rnw,
	input              ch1_dma,
	input      [ 1:0]  ch1_cntDMA,
	input              ch1_cache,
	output reg         ch1_ready,
	output reg [ 3:0]  cache_wr,
	output reg [31:0]  cache_data,
	output reg [ 7:0]  cache_addr,
	output reg         dma_wr,
	output reg         dma_reqprocessed,
	output reg [31:0]  dma_data,

	input      [26:0]  ch2_addr,
	output reg [31:0]  ch2_dout,
	input      [31:0]  ch2_din,
	input              ch2_req,
	input              ch2_rnw,
	input      [3:0]   ch2_be,
	output reg         ch2_ready,

	input      [26:0]  ch3_addr,
	output reg [31:0]  ch3_dout,
	input      [31:0]  ch3_din,
	input              ch3_req,
	input              ch3_rnw,
	input      [3:0]   ch3_be,
	output reg         ch3_ready,

	input      [26:0]  dmafifo_adr,
	input      [31:0]  dmafifo_data,
	input              dmafifo_empty,
	output reg         dmafifo_read,

	// Direct connection to kv260_sdram_bridge (CLK_50M domain)
	input  wire        b_clk,
	output reg  [25:0] b_addr,
	output reg  [15:0] b_din,
	input  wire [15:0] b_dout,
	output reg         b_rd,
	output reg         b_wr,
	output reg  [1:0]  b_ds,
	input  wire        b_ready,
	input  wire        b_ack
);

	// Tie off unused physical SDRAM pins
	assign SDRAM_DQ   = 16'hZZZZ;
	assign SDRAM_A    = 13'd0;
	assign SDRAM_DQML = 1'b1;
	assign SDRAM_DQMH = 1'b1;
	assign SDRAM_BA   = 2'd0;
	assign SDRAM_nCS  = 1'b1;
	assign SDRAM_nWE  = 1'b1;
	assign SDRAM_nRAS = 1'b1;
	assign SDRAM_nCAS = 1'b1;
	assign SDRAM_CKE  = 1'b0;
	assign SDRAM_CLK  = 1'b0;

	// -------------------------------------------------------------------------
	// 1. clk_base (clk_1x) <-> clk (clk_3x) phase alignment & ready/DMA outputs
	// -------------------------------------------------------------------------
	reg clk1xToggle = 1'b0;
	reg clk1xToggle3x = 1'b0;
	reg clk3xIndex = 1'b0;

	reg ch1_ready_rc = 1'b0;
	reg ch2_ready_rc = 1'b0;
	reg ch3_ready_rc = 1'b0;
	reg dma_reqproc_rc = 1'b0;
	reg dma_done_rc = 1'b0;
	reg [1:0] dma_count_rc = 2'd0;
	reg [1:0] dma_count = 2'd0;
	reg [1:0] dma_counter = 2'd0;
	reg dma_ack_1x = 1'b0;
	reg ram_idle_1x = 1'b1;

	assign ram_idle = ram_idle_1x;

	always @(posedge clk_base) begin
		clk1xToggle      <= ~clk1xToggle;
		ch1_ready        <= ch1_ready_rc;
		ch2_ready        <= ch2_ready_rc;
		ch3_ready        <= ch3_ready_rc;
		dma_reqprocessed <= dma_reqproc_rc;

		if (ch1_ready_rc) begin
			ch1_dout32 <= ch1_dout[31:0];
		end

		dma_wr     <= 1'b0;
		dma_ack_1x <= 1'b0;
		if (dma_wr) begin
			if (dma_counter < dma_count) begin
				dma_wr      <= 1'b1;
				dma_counter <= dma_counter + 2'd1;
				if (dma_counter == 2'd0) dma_data <= ch1_dout[ 63:32];
				if (dma_counter == 2'd1) dma_data <= ch1_dout[ 95:64];
				if (dma_counter == 2'd2) dma_data <= ch1_dout[127:96];
			end
		end
		if (dma_done_rc) begin
			dma_ack_1x  <= 1'b1;
			dma_wr      <= 1'b1;
			dma_data    <= ch1_dout[31:0];
			dma_counter <= 2'd0;
			dma_count   <= dma_count_rc;
		end
	end

	// -------------------------------------------------------------------------
	// 2. 4-phase toggle CDC between clk (clk_3x) and b_clk (CLK_50M)
	// -------------------------------------------------------------------------
	reg        cdc_req_tog   = 1'b0;
	reg [25:0] cdc_req_addr  = 26'd0;
	reg [15:0] cdc_req_din   = 16'd0;
	reg [1:0]  cdc_req_ds    = 2'b11;
	reg        cdc_req_wr    = 1'b0;

	(* ASYNC_REG = "TRUE" *) reg cdc_req_s1 = 1'b0, cdc_req_s2 = 1'b0;
	reg        cdc_req_seen  = 1'b0;
	reg        cdc_ack_tog   = 1'b0;
	reg [15:0] cdc_ack_dout  = 16'd0;
	reg [1:0]  b_st          = 2'd0; // 0=IDLE, 1=WAIT_READY, 2=WAIT_ACK

	always @(posedge b_clk) begin
		cdc_req_s1 <= cdc_req_tog;
		cdc_req_s2 <= cdc_req_s1;
		b_rd <= 1'b0;
		b_wr <= 1'b0;

		case (b_st)
			2'd0: begin
				if (cdc_req_s2 != cdc_req_seen) begin
					cdc_req_seen <= cdc_req_s2;
					b_addr <= cdc_req_addr;
					b_din  <= cdc_req_din;
					b_ds   <= cdc_req_ds;
					if (b_ready) begin
						b_rd <= ~cdc_req_wr;
						b_wr <=  cdc_req_wr;
						b_st <= 2'd2;
					end else begin
						b_st <= 2'd1;
					end
				end
			end
			2'd1: begin
				if (b_ready) begin
					b_rd <= ~cdc_req_wr;
					b_wr <=  cdc_req_wr;
					b_st <= 2'd2;
				end
			end
			2'd2: begin
				if (b_ack) begin
					cdc_ack_dout <= b_dout;
					cdc_ack_tog  <= ~cdc_ack_tog;
					b_st         <= 2'd0;
				end
			end
			default: b_st <= 2'd0;
		endcase
	end

	(* ASYNC_REG = "TRUE" *) reg cdc_ack_s1 = 1'b0, cdc_ack_s2 = 1'b0;

	// -------------------------------------------------------------------------
	// 3. Main PSX SDRAM request arbiter & halfword sequencer (clk = clk_3x)
	// -------------------------------------------------------------------------
	localparam [2:0] ST_IDLE     = 3'd0;
	localparam [2:0] ST_ISSUE    = 3'd1;
	localparam [2:0] ST_WAIT_CDC = 3'd2;
	localparam [2:0] ST_FINISH   = 3'd3;

	reg [2:0]  st = ST_IDLE;
	reg [1:0]  cur_ch = 2'd0; // 0=ch1, 1=ch2, 2=ch3, 3=dmafifo
	reg [25:0] cur_addr = 26'd0;
	reg [31:0] cur_wdata = 32'd0;
	reg [3:0]  cur_be = 4'b1111;
	reg        cur_wr = 1'b0;
	reg        cur_cache = 1'b0;
	reg        cur_dma = 1'b0;
	reg [3:0]  cur_cache_mask = 4'b0001;
	reg [2:0]  hw_idx = 3'd0;    // 0..7 halfwords
	reg [2:0]  hw_total = 3'd1;  // last halfword index (1 for 32b, 7 for 128b)

	reg        ch1_rq = 1'b0, ch2_rq = 1'b0, ch3_rq = 1'b0;
	reg [26:0] ch1buf_addr = 27'd0;
	reg [15:0] ch1buf_din  = 16'd0;
	reg        ch1buf_rnw  = 1'b1;
	reg        ch1buf_dma  = 1'b0;
	reg [1:0]  ch1buf_cnt  = 2'd0;
	reg        ch1buf_cache = 1'b0;
	reg [26:0] ch2buf_addr = 27'd0;
	reg [31:0] ch2buf_din  = 32'd0;
	reg        ch2buf_rnw  = 1'b0;
	reg [3:0]  ch2buf_be   = 4'd0;
	reg [26:0] ch3buf_addr = 27'd0;
	reg [31:0] ch3buf_din  = 32'd0;
	reg        ch3buf_rnw  = 1'b0;
	reg [3:0]  ch3buf_be   = 4'd0;
	reg        cdc_wait_tog = 1'b0;

	always @(posedge clk) begin
		cdc_ack_s1 <= cdc_ack_tog;
		cdc_ack_s2 <= cdc_ack_s1;

		clk1xToggle3x <= clk1xToggle;
		clk3xIndex    <= (clk1xToggle3x != clk1xToggle);

		// Capture clk_1x requests and their payload registers on clk_1x edge
		ch1_rq <= ch1_rq | (ch1_req & clk3xIndex);
		ch2_rq <= ch2_rq | (ch2_req & clk3xIndex);
		ch3_rq <= ch3_rq | (ch3_req & clk3xIndex);
		if (ch1_req & clk3xIndex) begin
			ch1buf_addr  <= ch1_addr;
			ch1buf_din   <= ch1_din;
			ch1buf_rnw   <= ch1_rnw;
			ch1buf_dma   <= ch1_dma;
			ch1buf_cnt   <= ch1_cntDMA;
			ch1buf_cache <= ch1_cache;
		end
		if (ch2_req & clk3xIndex) begin
			ch2buf_addr  <= ch2_addr;
			ch2buf_din   <= ch2_din;
			ch2buf_rnw   <= ch2_rnw;
			ch2buf_be    <= ch2_be;
		end
		if (ch3_req & clk3xIndex) begin
			ch3buf_addr  <= ch3_addr;
			ch3buf_din   <= ch3_din;
			ch3buf_rnw   <= ch3_rnw;
			ch3buf_be    <= ch3_be;
		end

		// Clear ramclock flags once observed by clk_1x
		if (ch1_ready)        ch1_ready_rc   <= 1'b0;
		if (ch2_ready)        ch2_ready_rc   <= 1'b0;
		if (ch3_ready)        ch3_ready_rc   <= 1'b0;
		if (dma_reqprocessed) dma_reqproc_rc <= 1'b0;
		if (dma_ack_1x)       dma_done_rc    <= 1'b0;

		cache_wr     <= 4'b0000;
		dmafifo_read <= 1'b0;
		ram_idle_1x  <= (st == ST_IDLE) && !ch1_rq && !ch2_rq && !ch3_rq && dmafifo_empty;

		if (init) begin
			st             <= ST_IDLE;
			ch1_rq         <= 1'b0;
			ch2_rq         <= 1'b0;
			ch3_rq         <= 1'b0;
			ch1_ready_rc   <= 1'b0;
			ch2_ready_rc   <= 1'b0;
			ch3_ready_rc   <= 1'b0;
			dma_reqproc_rc <= 1'b0;
			dma_done_rc    <= 1'b0;
		end else begin
			case (st)
				ST_IDLE: begin
					if (ch1_ready_rc || ch2_ready_rc || ch3_ready_rc || dma_done_rc || dma_reqproc_rc) begin
						// Wait for clk_base (clk_1x) to observe previous completion pulse
					end else if (!dmafifo_empty) begin
						cur_ch       <= 2'd3;
						cur_addr     <= {dmafifo_adr[25:2], 2'b00};
						cur_wdata    <= dmafifo_data;
						cur_be       <= 4'b1111;
						cur_wr       <= 1'b1;
						cur_cache    <= 1'b0;
						cur_dma      <= 1'b0;
						hw_idx       <= 3'd0;
						hw_total     <= 3'd1;
						dmafifo_read <= 1'b1;
						st           <= ST_ISSUE;
					end else if (ch1_rq) begin
						cur_ch         <= 2'd0;
						cur_addr       <= {ch1buf_addr[25:2], 2'b00};
						cur_wdata      <= {16'd0, ch1buf_din};
						cur_be         <= 4'b1111;
						cur_wr         <= ~ch1buf_rnw;
						cur_cache      <= ch1buf_cache;
						cur_dma        <= ch1buf_dma;
						cache_addr     <= ch1buf_addr[11:4];
						cur_cache_mask <= (ch1buf_addr[3:2] == 2'b00) ? 4'b0001 :
						                  (ch1buf_addr[3:2] == 2'b01) ? 4'b0010 :
						                  (ch1buf_addr[3:2] == 2'b10) ? 4'b0100 : 4'b1000;
						dma_reqproc_rc <= ch1buf_dma;
						dma_count_rc   <= ch1buf_cnt;
						hw_idx         <= 3'd0;
						hw_total       <= ch1buf_cache ? 3'd7 :
						                  ch1buf_dma   ? {ch1buf_cnt, 1'b1} : 3'd1;
						ch1_rq         <= 1'b0;
						st             <= ST_ISSUE;
					end else if (ch2_rq) begin
						cur_ch       <= 2'd1;
						cur_addr     <= {ch2buf_addr[25:2], 2'b00};
						cur_wdata    <= ch2buf_din;
						cur_be       <= ch2buf_be;
						cur_wr       <= ~ch2buf_rnw;
						cur_cache    <= 1'b0;
						cur_dma      <= 1'b0;
						hw_idx       <= 3'd0;
						hw_total     <= 3'd1;
						ch2_rq       <= 1'b0;
						st           <= ST_ISSUE;
					end else if (ch3_rq) begin
						cur_ch       <= 2'd2;
						cur_addr     <= {ch3buf_addr[25:2], 2'b00};
						cur_wdata    <= ch3buf_din;
						cur_be       <= ch3buf_be;
						cur_wr       <= ~ch3buf_rnw;
						cur_cache    <= 1'b0;
						cur_dma      <= 1'b0;
						hw_idx       <= 3'd0;
						hw_total     <= 3'd1;
						ch3_rq       <= 1'b0;
						st           <= ST_ISSUE;
					end
				end

				ST_ISSUE: begin
					// Skip masked-off write halfwords (be == 2'b00)
					if (cur_wr && ((hw_idx[0] == 1'b0 && cur_be[1:0] == 2'b00) ||
					               (hw_idx[0] == 1'b1 && cur_be[3:2] == 2'b00))) begin
						if (hw_idx == hw_total) begin
							st <= ST_FINISH;
						end else begin
							hw_idx <= hw_idx + 3'd1;
						end
					end else begin
						// For cache burst, wrap within 16-byte line just like SDRAM BL=8
						if (cur_cache) begin
							cdc_req_addr <= {cur_addr[25:4], (cur_addr[3:1] + hw_idx), 1'b0};
						end else begin
							cdc_req_addr <= cur_addr + {22'd0, hw_idx, 1'b0};
						end
						cdc_req_din  <= hw_idx[0] ? cur_wdata[31:16] : cur_wdata[15:0];
						cdc_req_ds   <= cur_wr ? (hw_idx[0] ? cur_be[3:2] : cur_be[1:0]) : 2'b11;
						cdc_req_wr   <= cur_wr;
						cdc_wait_tog <= ~cdc_ack_s2;
						cdc_req_tog  <= ~cdc_req_tog;
						st           <= ST_WAIT_CDC;
					end
				end

				ST_WAIT_CDC: begin
					if (cdc_ack_s2 == cdc_wait_tog) begin
						if (!cur_wr) begin
							if (cur_ch == 2'd0) begin
								case (hw_idx)
									3'd0: ch1_dout[ 15:  0] <= cdc_ack_dout;
									3'd1: begin
										ch1_dout[ 31: 16] <= cdc_ack_dout;
										if (cur_cache) begin
											cache_data     <= {cdc_ack_dout, ch1_dout[15:0]};
											cache_wr       <= cur_cache_mask;
											cur_cache_mask <= {cur_cache_mask[2:0], 1'b0};
										end
									end
									3'd2: ch1_dout[ 47: 32] <= cdc_ack_dout;
									3'd3: begin
										ch1_dout[ 63: 48] <= cdc_ack_dout;
										if (cur_cache) begin
											cache_data     <= {cdc_ack_dout, ch1_dout[47:32]};
											cache_wr       <= cur_cache_mask;
											cur_cache_mask <= {cur_cache_mask[2:0], 1'b0};
										end
									end
									3'd4: ch1_dout[ 79: 64] <= cdc_ack_dout;
									3'd5: begin
										ch1_dout[ 95: 80] <= cdc_ack_dout;
										if (cur_cache) begin
											cache_data     <= {cdc_ack_dout, ch1_dout[79:64]};
											cache_wr       <= cur_cache_mask;
											cur_cache_mask <= {cur_cache_mask[2:0], 1'b0};
										end
									end
									3'd6: ch1_dout[111: 96] <= cdc_ack_dout;
									3'd7: begin
										ch1_dout[127:112] <= cdc_ack_dout;
										if (cur_cache) begin
											cache_data     <= {cdc_ack_dout, ch1_dout[111:96]};
											cache_wr       <= cur_cache_mask;
											cur_cache_mask <= {cur_cache_mask[2:0], 1'b0};
										end
									end
								endcase
							end else if (cur_ch == 2'd1) begin
								if (hw_idx[0] == 1'b0) ch2_dout[15:0]  <= cdc_ack_dout;
								else                   ch2_dout[31:16] <= cdc_ack_dout;
							end else if (cur_ch == 2'd2) begin
								if (hw_idx[0] == 1'b0) ch3_dout[15:0]  <= cdc_ack_dout;
								else                   ch3_dout[31:16] <= cdc_ack_dout;
							end
						end

						if (hw_idx == hw_total) begin
							st <= ST_FINISH;
						end else begin
							hw_idx <= hw_idx + 3'd1;
							st     <= ST_ISSUE;
						end
					end
				end

				ST_FINISH: begin
					if (cur_ch == 2'd0) begin
						if (cur_dma) dma_done_rc  <= 1'b1;
						else         ch1_ready_rc <= 1'b1;
					end else if (cur_ch == 2'd1) begin
						ch2_ready_rc <= 1'b1;
					end else if (cur_ch == 2'd2) begin
						ch3_ready_rc <= 1'b1;
					end
					st <= ST_IDLE;
				end

				default: st <= ST_IDLE;
			endcase
		end
	end

endmodule
/* verilator lint_on UNUSEDSIGNAL */

`timescale 1ns / 1ps
// kv260_sdram_bridge.sv - Drop-in MiSTer 16-bit SDRAM replacement for KV260.
//
// Direct-mapped write-back on-chip BRAM/URAM L1 cache (default 64 KB: 1024 lines
// x 64 bytes = 8 x 64-bit AXI4 beats per line) backed by a 64-bit AXI4 Master to
// KV260 DDR4.
//   - Cache hit:  1-cycle deterministic latency (ready stays 1, ack pulses next cycle)
//   - Cache miss: 8-beat AXI4 burst refill (+ dirty 8-beat write-back on eviction)
//   - addr[25:0]: 26-bit byte address (64 MB range, addr[0] ignored for 16-bit access)

module kv260_sdram_bridge #(
	parameter [31:0] BASE_ADDR   = 32'h5000_0000,
	parameter        CACHE_LINES = 1024,
	parameter        INDEX_BITS  = 10,
	parameter [3:0]  AXI_ID      = 4'h1
) (
	input  wire        clk,
	input  wire        rst,

	// Core-facing MiSTer 16-bit SDRAM contract
	/* verilator lint_off UNUSEDSIGNAL */
	input  wire [25:0] addr,
	/* verilator lint_on UNUSEDSIGNAL */
	input  wire [15:0] din,
	output reg  [15:0] dout,
	input  wire        rd,
	input  wire        wr,
	input  wire [1:0]  ds,
	output wire        ready,
	output reg         ack,

	// 64-bit AXI4 Master interface to KV260 DDR4
	output wire [3:0]  m_axi_awid,
	output reg  [31:0] m_axi_awaddr,
	output wire [7:0]  m_axi_awlen,
	output wire [2:0]  m_axi_awsize,
	output wire [1:0]  m_axi_awburst,
	output reg         m_axi_awvalid,
	input  wire        m_axi_awready,

	output reg  [63:0] m_axi_wdata,
	output wire [7:0]  m_axi_wstrb,
	output reg         m_axi_wlast,
	output reg         m_axi_wvalid,
	input  wire        m_axi_wready,

	/* verilator lint_off UNUSEDSIGNAL */
	input  wire [3:0]  m_axi_bid,
	input  wire [1:0]  m_axi_bresp,
	/* verilator lint_on UNUSEDSIGNAL */
	input  wire        m_axi_bvalid,
	output reg         m_axi_bready,

	output wire [3:0]  m_axi_arid,
	output reg  [31:0] m_axi_araddr,
	output wire [7:0]  m_axi_arlen,
	output wire [2:0]  m_axi_arsize,
	output wire [1:0]  m_axi_arburst,
	output reg         m_axi_arvalid,
	input  wire        m_axi_arready,

	/* verilator lint_off UNUSEDSIGNAL */
	input  wire [3:0]  m_axi_rid,
	input  wire [1:0]  m_axi_rresp,
	/* verilator lint_on UNUSEDSIGNAL */
	input  wire [63:0] m_axi_rdata,
	input  wire        m_axi_rlast,
	input  wire        m_axi_rvalid,
	output reg         m_axi_rready
);

	localparam TAG_BITS = 26 - 6 - INDEX_BITS;

	localparam [2:0] S_IDLE      = 3'd0;
	localparam [2:0] S_WB_AW     = 3'd1;
	localparam [2:0] S_WB_W      = 3'd2;
	localparam [2:0] S_WB_B      = 3'd3;
	localparam [2:0] S_REFILL_AR = 3'd4;
	localparam [2:0] S_REFILL_R  = 3'd5;
	localparam [2:0] S_COMPLETE  = 3'd6;

	// Fixed 8-beat (64-byte cache line) INCR AXI4 burst constants
	assign m_axi_awid    = AXI_ID;
	assign m_axi_awlen   = 8'd7;
	assign m_axi_awsize  = 3'b011; // 8 bytes
	assign m_axi_awburst = 2'b01;  // INCR
	assign m_axi_wstrb   = 8'hFF;
	assign m_axi_arid    = AXI_ID;
	assign m_axi_arlen   = 8'd7;
	assign m_axi_arsize  = 3'b011; // 8 bytes
	assign m_axi_arburst = 2'b01;  // INCR

	// On-chip L1 cache storage (BRAM/URAM)
	reg [63:0]         data_ram  [0 : CACHE_LINES * 8 - 1];
	reg [TAG_BITS-1:0] tag_ram   [0 : CACHE_LINES - 1];
	reg                valid_ram [0 : CACHE_LINES - 1];
	reg                dirty_ram [0 : CACHE_LINES - 1];

	reg [2:0]            state;
	reg [2:0]            beat_cnt;
	reg [INDEX_BITS-1:0] req_idx;
	reg [TAG_BITS-1:0]   req_tag;
	reg [2:0]            req_beat;
	reg [1:0]            req_hword;
	reg [15:0]           req_din;
	reg [1:0]            req_ds;
	reg                  req_wr;

	wire [TAG_BITS-1:0]   in_tag   = addr[25 : 6 + INDEX_BITS];
	wire [INDEX_BITS-1:0] in_idx   = addr[5 + INDEX_BITS : 6];
	wire [2:0]            in_beat  = addr[5:3];
	wire [1:0]            in_hword = addr[2:1];
	wire                  in_hit   = valid_ram[in_idx] && (tag_ram[in_idx] == in_tag);

	assign ready = (state == S_IDLE);

	function automatic [15:0] extract_hword(input [63:0] word, input [1:0] sel);
		begin
			case (sel)
				2'd0: extract_hword = word[15:0];
				2'd1: extract_hword = word[31:16];
				2'd2: extract_hword = word[47:32];
				2'd3: extract_hword = word[63:48];
			endcase
		end
	endfunction

	function automatic [63:0] merge_hword(
		input [63:0] orig,
		input [1:0]  sel,
		input [15:0] val,
		input [1:0]  byte_en
	);
		reg [63:0] res;
		begin
			res = orig;
			case (sel)
				2'd0: begin
					if (byte_en[0]) res[7:0]   = val[7:0];
					if (byte_en[1]) res[15:8]  = val[15:8];
				end
				2'd1: begin
					if (byte_en[0]) res[23:16] = val[7:0];
					if (byte_en[1]) res[31:24] = val[15:8];
				end
				2'd2: begin
					if (byte_en[0]) res[39:32] = val[7:0];
					if (byte_en[1]) res[47:40] = val[15:8];
				end
				2'd3: begin
					if (byte_en[0]) res[55:48] = val[7:0];
					if (byte_en[1]) res[63:56] = val[15:8];
				end
			endcase
			merge_hword = res;
		end
	endfunction

	integer i;

	always @(posedge clk) begin
		if (rst) begin
			state         <= S_IDLE;
			beat_cnt      <= 3'd0;
			req_idx       <= {INDEX_BITS{1'b0}};
			req_tag       <= {TAG_BITS{1'b0}};
			req_beat      <= 3'd0;
			req_hword     <= 2'd0;
			req_din       <= 16'd0;
			req_ds        <= 2'd0;
			req_wr        <= 1'b0;
			dout          <= 16'd0;
			ack           <= 1'b0;
			m_axi_awaddr  <= 32'd0;
			m_axi_awvalid <= 1'b0;
			m_axi_wdata   <= 64'd0;
			m_axi_wlast   <= 1'b0;
			m_axi_wvalid  <= 1'b0;
			m_axi_bready  <= 1'b0;
			m_axi_araddr  <= 32'd0;
			m_axi_arvalid <= 1'b0;
			m_axi_rready  <= 1'b0;
			for (i = 0; i < CACHE_LINES; i = i + 1) begin
				valid_ram[i] <= 1'b0;
				dirty_ram[i] <= 1'b0;
				tag_ram[i]   <= {TAG_BITS{1'b0}};
			end
		end else begin
			ack <= 1'b0;

			case (state)
				S_IDLE: begin
					if (rd || wr) begin
						if (in_hit) begin
							// 1-cycle deterministic cache hit!
							if (wr) begin
								data_ram[{in_idx, in_beat}] <= merge_hword(
									data_ram[{in_idx, in_beat}], in_hword, din, ds
								);
								dirty_ram[in_idx] <= 1'b1;
							end else begin
								dout <= extract_hword(data_ram[{in_idx, in_beat}], in_hword);
							end
							ack <= 1'b1;
						end else begin
							// Cache miss: latch request
							req_idx   <= in_idx;
							req_tag   <= in_tag;
							req_beat  <= in_beat;
							req_hword <= in_hword;
							req_din   <= din;
							req_ds    <= ds;
							req_wr    <= wr;
							if (valid_ram[in_idx] && dirty_ram[in_idx]) begin
								m_axi_awaddr  <= BASE_ADDR + {6'd0, tag_ram[in_idx], in_idx, 6'd0};
								m_axi_awvalid <= 1'b1;
								state         <= S_WB_AW;
							end else begin
								m_axi_araddr  <= BASE_ADDR + {6'd0, in_tag, in_idx, 6'd0};
								m_axi_arvalid <= 1'b1;
								state         <= S_REFILL_AR;
							end
						end
					end
				end

				S_WB_AW: begin
					if (m_axi_awvalid && m_axi_awready) begin
						m_axi_awvalid <= 1'b0;
						beat_cnt      <= 3'd0;
						m_axi_wdata   <= data_ram[{req_idx, 3'd0}];
						m_axi_wlast   <= 1'b0;
						m_axi_wvalid  <= 1'b1;
						state         <= S_WB_W;
					end
				end

				S_WB_W: begin
					if (m_axi_wvalid && m_axi_wready) begin
						if (beat_cnt == 3'd7) begin
							m_axi_wvalid <= 1'b0;
							m_axi_wlast  <= 1'b0;
							m_axi_bready <= 1'b1;
							state        <= S_WB_B;
						end else begin
							beat_cnt    <= beat_cnt + 3'd1;
							m_axi_wdata <= data_ram[{req_idx, beat_cnt + 3'd1}];
							m_axi_wlast <= (beat_cnt == 3'd6);
						end
					end
				end

				S_WB_B: begin
					if (m_axi_bvalid && m_axi_bready) begin
						m_axi_bready  <= 1'b0;
						m_axi_araddr  <= BASE_ADDR + {6'd0, req_tag, req_idx, 6'd0};
						m_axi_arvalid <= 1'b1;
						state         <= S_REFILL_AR;
					end
				end

				S_REFILL_AR: begin
					if (m_axi_arvalid && m_axi_arready) begin
						m_axi_arvalid <= 1'b0;
						beat_cnt      <= 3'd0;
						m_axi_rready  <= 1'b1;
						state         <= S_REFILL_R;
					end
				end

				S_REFILL_R: begin
					if (m_axi_rvalid && m_axi_rready) begin
						data_ram[{req_idx, beat_cnt}] <= m_axi_rdata;
						if (m_axi_rlast || (beat_cnt == 3'd7)) begin
							m_axi_rready       <= 1'b0;
							tag_ram[req_idx]   <= req_tag;
							valid_ram[req_idx] <= 1'b1;
							dirty_ram[req_idx] <= 1'b0;
							state              <= S_COMPLETE;
						end else begin
							beat_cnt <= beat_cnt + 3'd1;
						end
					end
				end

				S_COMPLETE: begin
					if (req_wr) begin
						data_ram[{req_idx, req_beat}] <= merge_hword(
							data_ram[{req_idx, req_beat}], req_hword, req_din, req_ds
						);
						dirty_ram[req_idx] <= 1'b1;
					end else begin
						dout <= extract_hword(data_ram[{req_idx, req_beat}], req_hword);
					end
					ack   <= 1'b1;
					state <= S_IDLE;
				end

				default: state <= S_IDLE;
			endcase
		end
	end
endmodule

`timescale 1ns / 1ps
// kv260_sdram_bridge.sv - Drop-in MiSTer 16-bit SDRAM replacement for KV260.
//
// Direct-mapped write-back on-chip BRAM L1 cache (default 64 KB: 1024 lines
// x 64 bytes = 8 x 64-bit AXI4 beats per line) backed by a 64-bit AXI4 Master to
// KV260 DDR4.
//   - Synthesizes cleanly to 16x RAMB36E2 (8 byte-lane sync RAMs) + 1x RAMB18E2 (meta_ram)
//   - S_INIT clears meta_ram over CACHE_LINES cycles after reset (ready=0 during init)
//   - Cache hit:  2-cycle deterministic pipelined BRAM latency (no comb tag->AXI path)
//   - Cache miss: 8-beat AXI4 burst refill (+ dirty 8-beat write-back on eviction)
//   - flush_req/flush_done: walks all lines, writes back dirty lines, invalidates cache
//   - addr[25:0]: 26-bit byte address (64 MB range, addr[0] ignored for 16-bit access)

module kv260_sdram_bridge #(
	parameter [31:0] BASE_ADDR     = 32'h4200_0000,
	parameter [31:0] APERTURE_MASK = 32'h01FF_FFFF,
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

	// Cache maintenance & sticky AXI error status
	input  wire        flush_req,
	output reg         flush_done,
	output reg         axi_err,

	// 64-bit AXI4 Master interface to KV260 DDR4
	output wire [3:0]  m_axi_awid,
	output reg  [31:0] m_axi_awaddr,
	output wire [7:0]  m_axi_awlen,
	output wire [2:0]  m_axi_awsize,
	output wire [1:0]  m_axi_awburst,
	output wire [3:0]  m_axi_awcache,
	output wire [2:0]  m_axi_awprot,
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
	output reg         m_axi_bready,

	output wire [3:0]  m_axi_arid,
	output reg  [31:0] m_axi_araddr,
	output wire [7:0]  m_axi_arlen,
	output wire [2:0]  m_axi_arsize,
	output wire [1:0]  m_axi_arburst,
	output wire [3:0]  m_axi_arcache,
	output wire [2:0]  m_axi_arprot,
	output reg         m_axi_arvalid,
	input  wire        m_axi_arready,

	/* verilator lint_off UNUSEDSIGNAL */
	input  wire [3:0]  m_axi_rid,
	/* verilator lint_on UNUSEDSIGNAL */
	input  wire [1:0]  m_axi_rresp,
	input  wire [63:0] m_axi_rdata,
	input  wire        m_axi_rlast,
	input  wire        m_axi_rvalid,
	output reg         m_axi_rready
);

	localparam TAG_BITS   = 26 - 6 - INDEX_BITS;
	localparam META_WIDTH = TAG_BITS + 2; // {valid, dirty, tag}
	localparam DATA_DEPTH = CACHE_LINES * 8;
	localparam DATA_AW    = INDEX_BITS + 3;

	localparam [3:0] S_INIT      = 4'd0;
	localparam [3:0] S_IDLE      = 4'd1;
	localparam [3:0] S_LOOKUP    = 4'd2;
	localparam [3:0] S_WB_PREP   = 4'd3;
	localparam [3:0] S_WB_AW     = 4'd4;
	localparam [3:0] S_WB_W      = 4'd5;
	localparam [3:0] S_WB_B      = 4'd6;
	localparam [3:0] S_REFILL_AR = 4'd7;
	localparam [3:0] S_REFILL_R  = 4'd8;
	localparam [3:0] S_COMPLETE  = 4'd9;
	localparam [3:0] S_FLUSH_RD  = 4'd10;
	localparam [3:0] S_FLUSH_CHK = 4'd11;

	// Fixed 8-beat (64-byte cache line) INCR AXI4 burst constants
	assign m_axi_awid    = AXI_ID;
	assign m_axi_awlen   = 8'd7;
	assign m_axi_awsize  = 3'b011; // 8 bytes
	assign m_axi_awburst = 2'b01;  // INCR
	assign m_axi_awcache = 4'b0011; // Normal Non-cacheable Bufferable
	assign m_axi_awprot  = 3'b000;
	assign m_axi_wstrb   = 8'hFF;
	assign m_axi_arid    = AXI_ID;
	assign m_axi_arlen   = 8'd7;
	assign m_axi_arsize  = 3'b011; // 8 bytes
	assign m_axi_arburst = 2'b01;  // INCR
	assign m_axi_arcache = 4'b0011;
	assign m_axi_arprot  = 3'b000;

	// -------------------------------------------------------------------------
	// Synchronous BRAM storage (NO async read, NO reset loop)
	// 8 byte-lane RAMs -> Vivado infers RAMB36E2 cleanly
	// -------------------------------------------------------------------------
	(* ram_style = "block" *) reg [7:0] data_ram_b0 [0 : DATA_DEPTH - 1];
	(* ram_style = "block" *) reg [7:0] data_ram_b1 [0 : DATA_DEPTH - 1];
	(* ram_style = "block" *) reg [7:0] data_ram_b2 [0 : DATA_DEPTH - 1];
	(* ram_style = "block" *) reg [7:0] data_ram_b3 [0 : DATA_DEPTH - 1];
	(* ram_style = "block" *) reg [7:0] data_ram_b4 [0 : DATA_DEPTH - 1];
	(* ram_style = "block" *) reg [7:0] data_ram_b5 [0 : DATA_DEPTH - 1];
	(* ram_style = "block" *) reg [7:0] data_ram_b6 [0 : DATA_DEPTH - 1];
	(* ram_style = "block" *) reg [7:0] data_ram_b7 [0 : DATA_DEPTH - 1];

	(* ram_style = "block" *) reg [META_WIDTH-1:0] meta_ram [0 : CACHE_LINES - 1];

	reg [3:0]            state;
	reg [2:0]            beat_cnt;
	reg [INDEX_BITS-1:0] init_cnt;
	reg [INDEX_BITS-1:0] flush_idx;
	reg                  flush_active;
	reg                  flush_pending;
	reg [INDEX_BITS-1:0] req_idx;
	reg [TAG_BITS-1:0]   req_tag;
	reg [TAG_BITS-1:0]   evict_tag;
	reg [2:0]            req_beat;
	reg [1:0]            req_hword;
	reg [15:0]           req_din;
	reg [1:0]            req_ds;
	reg                  req_wr;
	reg [63:0]           refill_word;
	reg                  refill_ok;

	wire [TAG_BITS-1:0]   in_tag   = addr[25 : 6 + INDEX_BITS];
	wire [INDEX_BITS-1:0] in_idx   = addr[5 + INDEX_BITS : 6];
	wire [2:0]            in_beat  = addr[5:3];
	wire [1:0]            in_hword = addr[2:1];

	assign ready = (state == S_IDLE) && !ack;

	// Registered BRAM read outputs
	reg [63:0]           d_rdata;
	reg [META_WIDTH-1:0] meta_rdata;

	wire                  m_valid    = meta_rdata[TAG_BITS + 1];
	wire                  m_dirty    = meta_rdata[TAG_BITS];
	wire [TAG_BITS-1:0]   m_tag      = meta_rdata[TAG_BITS - 1 : 0];
	wire                  lookup_hit = m_valid && (m_tag == req_tag);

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

	function automatic [7:0] hword_wstrb(input [1:0] sel, input [1:0] byte_en);
		begin
			case (sel)
				2'd0: hword_wstrb = {6'b000000, byte_en};
				2'd1: hword_wstrb = {4'b0000,   byte_en, 2'b00};
				2'd2: hword_wstrb = {2'b00,     byte_en, 4'b0000};
				2'd3: hword_wstrb = {           byte_en, 6'b000000};
			endcase
		end
	endfunction

	// -------------------------------------------------------------------------
	// Single-port BRAM address / write-enable / write-data muxes
	// -------------------------------------------------------------------------
	reg [DATA_AW-1:0] d_addr;
	reg [7:0]         d_we;
	reg [63:0]        d_wdata;

	always @(*) begin
		d_addr  = {req_idx, req_beat};
		d_we    = 8'h00;
		d_wdata = {4{req_din}};

		case (state)
			S_IDLE: begin
				d_addr = {in_idx, in_beat};
			end
			S_LOOKUP: begin
				d_addr = {req_idx, req_beat};
				if (lookup_hit && req_wr) begin
					d_we    = hword_wstrb(req_hword, req_ds);
					d_wdata = {4{req_din}};
				end
			end
			S_WB_PREP: begin
				d_addr = {req_idx, 3'd0};
			end
			S_WB_AW: begin
				d_addr = (m_axi_awvalid && m_axi_awready) ? {req_idx, 3'd1} : {req_idx, 3'd0};
			end
			S_WB_W: begin
				d_addr = (m_axi_wvalid && m_axi_wready)
				         ? {req_idx, beat_cnt + 3'd2}
				         : {req_idx, beat_cnt + 3'd1};
			end
			S_REFILL_R: begin
				d_addr  = {req_idx, beat_cnt};
				d_wdata = m_axi_rdata;
				if (m_axi_rvalid && m_axi_rready && refill_ok) begin
					d_we = 8'hFF;
				end
			end
			S_COMPLETE: begin
				d_addr = {req_idx, req_beat};
				if (req_wr) begin
					d_we    = hword_wstrb(req_hword, req_ds);
					d_wdata = {4{req_din}};
				end
			end
			default: begin
				d_addr = {req_idx, 3'd0};
			end
		endcase
	end

	reg [INDEX_BITS-1:0] meta_addr;
	reg                  meta_we;
	reg [META_WIDTH-1:0] meta_wdata;

	always @(*) begin
		meta_addr  = req_idx;
		meta_we    = 1'b0;
		meta_wdata = {META_WIDTH{1'b0}};

		case (state)
			S_INIT: begin
				meta_addr  = init_cnt;
				meta_we    = 1'b1;
				meta_wdata = {META_WIDTH{1'b0}};
			end
			S_IDLE: begin
				meta_addr = in_idx;
			end
			S_LOOKUP: begin
				meta_addr = req_idx;
				if (lookup_hit && req_wr) begin
					meta_we    = 1'b1;
					meta_wdata = {1'b1, 1'b1, req_tag};
				end
			end
			S_REFILL_R: begin
				meta_addr = req_idx;
				if (m_axi_rvalid && m_axi_rready && m_axi_rlast &&
				    (beat_cnt == 3'd7) && refill_ok && (m_axi_rresp == 2'b00)) begin
					meta_we    = 1'b1;
					meta_wdata = {1'b1, req_wr, req_tag};
				end
			end
			S_FLUSH_RD: begin
				meta_addr = flush_idx;
			end
			S_FLUSH_CHK: begin
				meta_addr  = flush_idx;
				meta_we    = 1'b1;
				meta_wdata = {META_WIDTH{1'b0}};
			end
			default: begin
				meta_addr = req_idx;
			end
		endcase
	end

	// Synchronous BRAM processes (no reset!)
	always @(posedge clk) begin
		if (d_we[0]) data_ram_b0[d_addr] <= d_wdata[7:0];
		if (d_we[1]) data_ram_b1[d_addr] <= d_wdata[15:8];
		if (d_we[2]) data_ram_b2[d_addr] <= d_wdata[23:16];
		if (d_we[3]) data_ram_b3[d_addr] <= d_wdata[31:24];
		if (d_we[4]) data_ram_b4[d_addr] <= d_wdata[39:32];
		if (d_we[5]) data_ram_b5[d_addr] <= d_wdata[47:40];
		if (d_we[6]) data_ram_b6[d_addr] <= d_wdata[55:48];
		if (d_we[7]) data_ram_b7[d_addr] <= d_wdata[63:56];
		d_rdata <= {
			data_ram_b7[d_addr], data_ram_b6[d_addr],
			data_ram_b5[d_addr], data_ram_b4[d_addr],
			data_ram_b3[d_addr], data_ram_b2[d_addr],
			data_ram_b1[d_addr], data_ram_b0[d_addr]
		};
	end

	always @(posedge clk) begin
		if (meta_we) meta_ram[meta_addr] <= meta_wdata;
		meta_rdata <= meta_ram[meta_addr];
	end

	// -------------------------------------------------------------------------
	// Control FSM
	// -------------------------------------------------------------------------
	localparam [INDEX_BITS-1:0] LAST_LINE = {INDEX_BITS{1'b1}};

	always @(posedge clk) begin
		if (rst) begin
			state         <= S_INIT;
			init_cnt      <= {INDEX_BITS{1'b0}};
			flush_idx     <= {INDEX_BITS{1'b0}};
			flush_active  <= 1'b0;
			flush_pending <= 1'b0;
			flush_done    <= 1'b0;
			axi_err       <= 1'b0;
			beat_cnt      <= 3'd0;
			req_idx       <= {INDEX_BITS{1'b0}};
			req_tag       <= {TAG_BITS{1'b0}};
			evict_tag     <= {TAG_BITS{1'b0}};
			req_beat      <= 3'd0;
			req_hword     <= 2'd0;
			req_din       <= 16'd0;
			req_ds        <= 2'd0;
			req_wr        <= 1'b0;
			refill_word   <= 64'd0;
			refill_ok     <= 1'b1;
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
		end else begin
			ack        <= 1'b0;
			flush_done <= 1'b0;
			if (flush_req && !flush_active)
				flush_pending <= 1'b1;

			case (state)
				S_INIT: begin
					if (init_cnt == LAST_LINE) begin
						state <= S_IDLE;
					end else begin
						init_cnt <= init_cnt + {{(INDEX_BITS-1){1'b0}}, 1'b1};
					end
				end

				S_IDLE: begin
					if (flush_req || flush_pending) begin
						flush_pending <= 1'b0;
						flush_active <= 1'b1;
						flush_idx    <= {INDEX_BITS{1'b0}};
						state        <= S_FLUSH_RD;
					end else if ((rd || wr) && !ack) begin
						req_idx   <= in_idx;
						req_tag   <= in_tag;
						req_beat  <= in_beat;
						req_hword <= in_hword;
						req_din   <= din;
						req_ds    <= ds;
						req_wr    <= wr;
						state     <= S_LOOKUP;
					end
				end

				S_LOOKUP: begin
					if (lookup_hit) begin
						if (!req_wr) begin
							dout <= extract_hword(d_rdata, req_hword);
						end
						ack   <= 1'b1;
						state <= S_IDLE;
					end else begin
						if (m_valid && m_dirty) begin
							evict_tag <= m_tag;
							state     <= S_WB_PREP;
						end else begin
							m_axi_araddr  <= BASE_ADDR + ({6'd0, req_tag, req_idx, 6'd0} & APERTURE_MASK);
							m_axi_arvalid <= 1'b1;
							state         <= S_REFILL_AR;
						end
					end
				end

				S_WB_PREP: begin
					m_axi_awaddr  <= BASE_ADDR + ({6'd0, evict_tag, req_idx, 6'd0} & APERTURE_MASK);
					m_axi_awvalid <= 1'b1;
					state         <= S_WB_AW;
				end

				S_WB_AW: begin
					if (m_axi_awvalid && m_axi_awready) begin
						m_axi_awvalid <= 1'b0;
						beat_cnt      <= 3'd0;
						m_axi_wdata   <= d_rdata;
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
							m_axi_wdata <= d_rdata;
							m_axi_wlast <= (beat_cnt == 3'd6);
						end
					end
				end

				S_WB_B: begin
					if (m_axi_bvalid && m_axi_bready) begin
						m_axi_bready <= 1'b0;
						if (m_axi_bresp != 2'b00) axi_err <= 1'b1;
						if (flush_active) begin
							if (flush_idx == LAST_LINE) begin
								flush_active <= 1'b0;
								flush_done   <= 1'b1;
								state        <= S_IDLE;
							end else begin
								flush_idx <= flush_idx + {{(INDEX_BITS-1){1'b0}}, 1'b1};
								state     <= S_FLUSH_RD;
							end
						end else begin
							m_axi_araddr  <= BASE_ADDR + ({6'd0, req_tag, req_idx, 6'd0} & APERTURE_MASK);
							m_axi_arvalid <= 1'b1;
							state         <= S_REFILL_AR;
						end
					end
				end

				S_REFILL_AR: begin
					if (m_axi_arvalid && m_axi_arready) begin
						m_axi_arvalid <= 1'b0;
						beat_cnt      <= 3'd0;
						refill_ok     <= 1'b1;
						m_axi_rready  <= 1'b1;
						state         <= S_REFILL_R;
					end
				end

				S_REFILL_R: begin
					if (m_axi_rvalid && m_axi_rready) begin
						if (beat_cnt == req_beat) refill_word <= m_axi_rdata;
						if (m_axi_rresp != 2'b00) begin
							axi_err   <= 1'b1;
							refill_ok <= 1'b0;
						end
						if (m_axi_rlast) begin
							m_axi_rready <= 1'b0;
							if ((beat_cnt == 3'd7) && refill_ok && (m_axi_rresp == 2'b00)) begin
								state <= S_COMPLETE;
							end else begin
								axi_err <= 1'b1;
								dout    <= 16'd0;
								ack     <= 1'b1;
								state   <= S_IDLE;
							end
						end else begin
							if (beat_cnt == 3'd7) begin
								axi_err   <= 1'b1;
								refill_ok <= 1'b0;
							end else begin
								beat_cnt <= beat_cnt + 3'd1;
							end
						end
					end
				end

				S_COMPLETE: begin
					if (!req_wr) begin
						dout <= extract_hword(refill_word, req_hword);
					end
					ack   <= 1'b1;
					state <= S_IDLE;
				end

				S_FLUSH_RD: begin
					state <= S_FLUSH_CHK;
				end

				S_FLUSH_CHK: begin
					if (m_valid && m_dirty) begin
						req_idx   <= flush_idx;
						evict_tag <= m_tag;
						state     <= S_WB_PREP;
					end else if (flush_idx == LAST_LINE) begin
						flush_active <= 1'b0;
						flush_done   <= 1'b1;
						state        <= S_IDLE;
					end else begin
						flush_idx <= flush_idx + {{(INDEX_BITS-1){1'b0}}, 1'b1};
						state     <= S_FLUSH_RD;
					end
				end

				default: state <= S_IDLE;
			endcase
		end
	end
endmodule

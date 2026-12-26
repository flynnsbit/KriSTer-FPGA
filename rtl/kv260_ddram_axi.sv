`timescale 1ns / 1ps
// kv260_ddram_axi.sv - MiSTer DDRAM (64-bit burst) -> AXI4 Master bridge for KV260 DDR4.
//
// Translates the exact MiSTer DDRAM interface (Avalon-MM 64-bit burst) to a
// 64-bit AXI4 Master suitable for ZynqMP S_AXI_HP0_FPD..HP3_FPD.
//   - Byte address = BASE_ADDR + ({DDRAM_ADDR[28:0], 3'b000} & APERTURE_MASK)
//     (guarantees MiSTer core cannot touch Linux DDR4 or wrap 32-bit address space)
//   - Automatically splits any burst that would cross an AXI4 4 KB boundary (A3.4.1)
//   - Drives explicit AXI4 awcache/arcache=4'b0011, awprot/arprot=3'b000
//   - Waits strictly for m_axi_rlast before ending R bursts; latches bresp/rresp errors

module kv260_ddram_axi #(
	parameter [31:0] BASE_ADDR     = 32'h4000_0000,
	parameter [31:0] APERTURE_MASK = 32'h0FFF_FFFF, // 256 MB reserved PL DDR4 aperture
	parameter [3:0]  AXI_ID        = 4'h0
) (
	input  wire        DDRAM_CLK,
	input  wire        rst,

	// MiSTer DDRAM core-facing interface
	output wire        DDRAM_BUSY,
	input  wire [7:0]  DDRAM_BURSTCNT,
	input  wire [28:0] DDRAM_ADDR,
	output reg  [63:0] DDRAM_DOUT,
	output reg         DDRAM_DOUT_READY,
	input  wire        DDRAM_RD,
	input  wire [63:0] DDRAM_DIN,
	input  wire [7:0]  DDRAM_BE,
	input  wire        DDRAM_WE,

	// Sticky AXI response error flag
	output reg         axi_err,

	// 64-bit AXI4 Master interface
	output wire [3:0]  m_axi_awid,
	output reg  [31:0] m_axi_awaddr,
	output reg  [7:0]  m_axi_awlen,
	output wire [2:0]  m_axi_awsize,
	output wire [1:0]  m_axi_awburst,
	output wire [3:0]  m_axi_awcache,
	output wire [2:0]  m_axi_awprot,
	output reg         m_axi_awvalid,
	input  wire        m_axi_awready,

	output reg  [63:0] m_axi_wdata,
	output reg  [7:0]  m_axi_wstrb,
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
	output reg  [7:0]  m_axi_arlen,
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

	localparam [2:0] ST_IDLE    = 3'd0;
	localparam [2:0] ST_RD_AR   = 3'd1;
	localparam [2:0] ST_RD_DATA = 3'd2;
	localparam [2:0] ST_WR_DATA = 3'd3;
	localparam [2:0] ST_WR_RESP = 3'd4;
	localparam [2:0] ST_WR_NEXT = 3'd5;

	reg [2:0]  state;
	reg [7:0]  sub_beats_left; // remaining beats in current AXI sub-burst
	reg [7:0]  rem_beats;      // remaining beats for subsequent 4 KB sub-burst(s)
	reg [31:0] cur_offset;     // byte offset within APERTURE_MASK for next sub-burst

	assign m_axi_awid    = AXI_ID;
	assign m_axi_awsize  = 3'b011; // 8 bytes (64-bit)
	assign m_axi_awburst = 2'b01;  // INCR
	assign m_axi_awcache = 4'b0011;
	assign m_axi_awprot  = 3'b000;
	assign m_axi_arid    = AXI_ID;
	assign m_axi_arsize  = 3'b011; // 8 bytes (64-bit)
	assign m_axi_arburst = 2'b01;  // INCR
	assign m_axi_arcache = 4'b0011;
	assign m_axi_arprot  = 3'b000;

	// Compute max beats in one AXI4 sub-burst without crossing a 4 KB boundary
	function automatic [7:0] calc_sub_beats(input [8:0] beat_in_4k, input [7:0] want_beats);
		reg [9:0] to_4k;
		begin
			to_4k = 10'd512 - {1'b0, beat_in_4k};
			if ({2'b00, want_beats} <= to_4k)
				calc_sub_beats = want_beats;
			else
				calc_sub_beats = to_4k[7:0];
		end
	endfunction

	wire [7:0]  init_total_beats = (DDRAM_BURSTCNT == 8'd0) ? 8'd1 : DDRAM_BURSTCNT;
	wire [31:0] init_offset      = ({DDRAM_ADDR, 3'b000}) & APERTURE_MASK;
	wire [7:0]  init_sub_beats   = calc_sub_beats(init_offset[11:3], init_total_beats);
	wire [7:0]  next_sub_beats   = calc_sub_beats(cur_offset[11:3], rem_beats);

	// Ready to accept a new request in ST_IDLE, next sub-burst beat in ST_WR_NEXT,
	// or next write beat in ST_WR_DATA when W slot is empty.
	// Also deassert DDRAM_BUSY while DDRAM_DOUT_READY is asserted so MiSTer cores
	// (e.g. Genesis/NeoGeo ddram.sv) that gate DDRAM_DOUT_READY inside if(!DDRAM_BUSY)
	// receive every beat of multi-beat read bursts (including across 4 KB sub-bursts).
	assign DDRAM_BUSY = DDRAM_DOUT_READY      ? 1'b0 :
	                    (state == ST_IDLE)    ? 1'b0 :
	                    (state == ST_WR_NEXT) ? 1'b0 :
	                    (state == ST_WR_DATA) ? m_axi_wvalid :
	                    1'b1;

	always @(posedge DDRAM_CLK) begin
		if (rst) begin
			state            <= ST_IDLE;
			sub_beats_left   <= 8'd0;
			rem_beats        <= 8'd0;
			cur_offset       <= 32'd0;
			axi_err          <= 1'b0;
			DDRAM_DOUT       <= 64'd0;
			DDRAM_DOUT_READY <= 1'b0;
			m_axi_awaddr     <= 32'd0;
			m_axi_awlen      <= 8'd0;
			m_axi_awvalid    <= 1'b0;
			m_axi_wdata      <= 64'd0;
			m_axi_wstrb      <= 8'd0;
			m_axi_wlast      <= 1'b0;
			m_axi_wvalid     <= 1'b0;
			m_axi_bready     <= 1'b0;
			m_axi_araddr     <= 32'd0;
			m_axi_arlen      <= 8'd0;
			m_axi_arvalid    <= 1'b0;
			m_axi_rready     <= 1'b0;
		end else begin
			DDRAM_DOUT_READY <= 1'b0;

			// Independent AW handshake completion while in write states
			if (m_axi_awvalid && m_axi_awready) begin
				m_axi_awvalid <= 1'b0;
			end

			case (state)
				ST_IDLE: begin
					if (DDRAM_WE) begin
						m_axi_awaddr   <= BASE_ADDR + init_offset;
						m_axi_awlen    <= init_sub_beats - 8'd1;
						m_axi_awvalid  <= 1'b1;
						m_axi_wdata    <= DDRAM_DIN;
						m_axi_wstrb    <= DDRAM_BE;
						m_axi_wlast    <= (init_sub_beats == 8'd1);
						m_axi_wvalid   <= 1'b1;
						sub_beats_left <= init_sub_beats - 8'd1;
						rem_beats      <= init_total_beats - init_sub_beats;
						cur_offset     <= (init_offset + {21'd0, init_sub_beats, 3'b000}) & APERTURE_MASK;
						state          <= ST_WR_DATA;
					end else if (DDRAM_RD) begin
						m_axi_araddr   <= BASE_ADDR + init_offset;
						m_axi_arlen    <= init_sub_beats - 8'd1;
						m_axi_arvalid  <= 1'b1;
						sub_beats_left <= init_sub_beats - 8'd1;
						rem_beats      <= init_total_beats - init_sub_beats;
						cur_offset     <= (init_offset + {21'd0, init_sub_beats, 3'b000}) & APERTURE_MASK;
						state          <= ST_RD_AR;
					end
				end

				ST_RD_AR: begin
					if (m_axi_arvalid && m_axi_arready) begin
						m_axi_arvalid <= 1'b0;
						m_axi_rready  <= 1'b1;
						state         <= ST_RD_DATA;
					end
				end

				ST_RD_DATA: begin
					if (m_axi_rvalid && m_axi_rready) begin
						DDRAM_DOUT       <= m_axi_rdata;
						DDRAM_DOUT_READY <= 1'b1;
						if (m_axi_rresp != 2'b00) axi_err <= 1'b1;
						if (m_axi_rlast) begin
							m_axi_rready <= 1'b0;
							if (sub_beats_left != 8'd0) axi_err <= 1'b1;
							if (rem_beats != 8'd0) begin
								m_axi_araddr   <= BASE_ADDR + cur_offset;
								m_axi_arlen    <= next_sub_beats - 8'd1;
								m_axi_arvalid  <= 1'b1;
								sub_beats_left <= next_sub_beats - 8'd1;
								rem_beats      <= rem_beats - next_sub_beats;
								cur_offset     <= (cur_offset + {21'd0, next_sub_beats, 3'b000}) & APERTURE_MASK;
								state          <= ST_RD_AR;
							end else begin
								state <= ST_IDLE;
							end
						end else begin
							if (sub_beats_left == 8'd0)
								axi_err <= 1'b1;
							else
								sub_beats_left <= sub_beats_left - 8'd1;
						end
					end
				end

				ST_WR_DATA: begin
					if (m_axi_wvalid) begin
						if (m_axi_wready) begin
							m_axi_wvalid <= 1'b0;
							if (m_axi_wlast) begin
								m_axi_bready <= 1'b1;
								state        <= ST_WR_RESP;
							end
						end
					end else begin
						// W slot is free; DDRAM_BUSY is 0 so core supplies next beat
						if (DDRAM_WE) begin
							m_axi_wdata    <= DDRAM_DIN;
							m_axi_wstrb    <= DDRAM_BE;
							m_axi_wlast    <= (sub_beats_left == 8'd1);
							m_axi_wvalid   <= 1'b1;
							sub_beats_left <= sub_beats_left - 8'd1;
						end
					end
				end

				ST_WR_RESP: begin
					if (m_axi_bvalid && m_axi_bready) begin
						m_axi_bready <= 1'b0;
						if (m_axi_bresp != 2'b00) axi_err <= 1'b1;
						if (!m_axi_awvalid) begin
							state <= (rem_beats != 8'd0) ? ST_WR_NEXT : ST_IDLE;
						end
					end else if (!m_axi_bready && !m_axi_awvalid) begin
						state <= (rem_beats != 8'd0) ? ST_WR_NEXT : ST_IDLE;
					end
				end

				ST_WR_NEXT: begin
					// Seamless continuation across 4 KB boundary
					if (DDRAM_WE) begin
						m_axi_awaddr   <= BASE_ADDR + cur_offset;
						m_axi_awlen    <= next_sub_beats - 8'd1;
						m_axi_awvalid  <= 1'b1;
						m_axi_wdata    <= DDRAM_DIN;
						m_axi_wstrb    <= DDRAM_BE;
						m_axi_wlast    <= (next_sub_beats == 8'd1);
						m_axi_wvalid   <= 1'b1;
						sub_beats_left <= next_sub_beats - 8'd1;
						rem_beats      <= rem_beats - next_sub_beats;
						cur_offset     <= (cur_offset + {21'd0, next_sub_beats, 3'b000}) & APERTURE_MASK;
						state          <= ST_WR_DATA;
					end
				end

				default: state <= ST_IDLE;
			endcase
		end
	end
endmodule

`timescale 1ns / 1ps
// kv260_ddram_axi.sv - MiSTer DDRAM (64-bit burst) -> AXI4 Master bridge for KV260 DDR4.
//
// Translates the exact MiSTer DDRAM interface (Avalon-MM 64-bit burst) to a
// 64-bit AXI4 Master suitable for ZynqMP S_AXI_HP0_FPD..HP3_FPD.
// Byte address = BASE_ADDR + {DDRAM_ADDR[28:0], 3'b000}.

module kv260_ddram_axi #(
	parameter [31:0] BASE_ADDR = 32'h4000_0000,
	parameter [3:0]  AXI_ID    = 4'h0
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

	// 64-bit AXI4 Master interface
	output wire [3:0]  m_axi_awid,
	output reg  [31:0] m_axi_awaddr,
	output reg  [7:0]  m_axi_awlen,
	output wire [2:0]  m_axi_awsize,
	output wire [1:0]  m_axi_awburst,
	output reg         m_axi_awvalid,
	input  wire        m_axi_awready,

	output reg  [63:0] m_axi_wdata,
	output reg  [7:0]  m_axi_wstrb,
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
	output reg  [7:0]  m_axi_arlen,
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

	localparam [2:0] ST_IDLE    = 3'd0;
	localparam [2:0] ST_RD_AR   = 3'd1;
	localparam [2:0] ST_RD_DATA = 3'd2;
	localparam [2:0] ST_WR_DATA = 3'd3;
	localparam [2:0] ST_WR_RESP = 3'd4;

	reg [2:0] state;
	reg [7:0] beats_left;

	assign m_axi_awid    = AXI_ID;
	assign m_axi_awsize  = 3'b011; // 8 bytes (64-bit)
	assign m_axi_awburst = 2'b01;  // INCR
	assign m_axi_arid    = AXI_ID;
	assign m_axi_arsize  = 3'b011; // 8 bytes (64-bit)
	assign m_axi_arburst = 2'b01;  // INCR

	wire [7:0] burst_len = (DDRAM_BURSTCNT == 8'd0) ? 8'd0 : (DDRAM_BURSTCNT - 8'd1);
	wire [31:0] req_byte_addr = BASE_ADDR + {DDRAM_ADDR, 3'b000};

	// Ready to accept a new request in ST_IDLE, or next write beat in ST_WR_DATA when W slot is empty
	assign DDRAM_BUSY = (state == ST_IDLE) ? 1'b0 :
	                    (state == ST_WR_DATA) ? m_axi_wvalid :
	                    1'b1;

	always @(posedge DDRAM_CLK) begin
		if (rst) begin
			state            <= ST_IDLE;
			beats_left       <= 8'd0;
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
						m_axi_awaddr  <= req_byte_addr;
						m_axi_awlen   <= burst_len;
						m_axi_awvalid <= 1'b1;
						m_axi_wdata   <= DDRAM_DIN;
						m_axi_wstrb   <= DDRAM_BE;
						m_axi_wlast   <= (burst_len == 8'd0);
						m_axi_wvalid  <= 1'b1;
						beats_left    <= burst_len;
						state         <= ST_WR_DATA;
					end else if (DDRAM_RD) begin
						m_axi_araddr  <= req_byte_addr;
						m_axi_arlen   <= burst_len;
						m_axi_arvalid <= 1'b1;
						beats_left    <= burst_len;
						state         <= ST_RD_AR;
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
						if (m_axi_rlast || (beats_left == 8'd0)) begin
							m_axi_rready <= 1'b0;
							state        <= ST_IDLE;
						end else begin
							beats_left <= beats_left - 8'd1;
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
							m_axi_wdata  <= DDRAM_DIN;
							m_axi_wstrb  <= DDRAM_BE;
							m_axi_wlast  <= (beats_left == 8'd1);
							m_axi_wvalid <= 1'b1;
							beats_left   <= beats_left - 8'd1;
						end
					end
				end

				ST_WR_RESP: begin
					if (m_axi_bvalid && m_axi_bready) begin
						m_axi_bready <= 1'b0;
						// Ensure AW was also accepted before returning to IDLE
						if (!m_axi_awvalid) begin
							state <= ST_IDLE;
						end
					end else if (!m_axi_bready && !m_axi_awvalid) begin
						state <= ST_IDLE;
					end
				end

				default: state <= ST_IDLE;
			endcase
		end
	end
endmodule

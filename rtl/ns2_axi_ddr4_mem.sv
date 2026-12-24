// DDR4 replacement for ns2_sdram + sdram.sv.
// ns2_mem's 4-bank 64-bit burst read + 16-bit download write handshake,
// mapped onto four independent 64-bit AXI4 masters in the clk_sys domain.
//
// Byte address: DDR_BASE_ADDR + {bank[1:0], waddr[21:0], 1'b0}
// Read burst returns 64 bits with byte n at [8*n +: 8], matching ns2_sdram.
module ns2_axi_ddr4_mem #(
	parameter [31:0] DDR_BASE_ADDR = 32'h4000_0000
) (
	input             clk,
	input             rst,

	input      [21:0] addr0, addr1, addr2, addr3,
	input      [3:0]  push,
	input      [3:0]  push_we,
	input      [63:0] push_din,
	input      [7:0]  push_dsn,
	output     [3:0]  req_full,
	output reg [3:0]  valid_t,
	output reg [63:0] data0, data1, data2, data3,

	input      [21:0] prog_addr,
	input      [1:0]  prog_ba,
	input      [15:0] prog_din,
	input      [1:0]  prog_dsn,
	input             prog_en,
	input             prog_req_t,
	output reg        prog_ack_t,

	// AXI4 masters, one per bank. 64-bit data, clk domain.
	output     [3:0]  m0_axi_awid,
	output     [31:0] m0_axi_awaddr,
	output     [7:0]  m0_axi_awlen,
	output     [2:0]  m0_axi_awsize,
	output     [1:0]  m0_axi_awburst,
	output            m0_axi_awvalid,
	input             m0_axi_awready,
	output     [63:0] m0_axi_wdata,
	output     [7:0]  m0_axi_wstrb,
	output            m0_axi_wlast,
	output            m0_axi_wvalid,
	input             m0_axi_wready,
	input      [3:0]  m0_axi_bid,
	input      [1:0]  m0_axi_bresp,
	input             m0_axi_bvalid,
	output            m0_axi_bready,
	output     [3:0]  m0_axi_arid,
	output     [31:0] m0_axi_araddr,
	output     [7:0]  m0_axi_arlen,
	output     [2:0]  m0_axi_arsize,
	output     [1:0]  m0_axi_arburst,
	output            m0_axi_arvalid,
	input             m0_axi_arready,
	input      [3:0]  m0_axi_rid,
	input      [63:0] m0_axi_rdata,
	input      [1:0]  m0_axi_rresp,
	input             m0_axi_rlast,
	input             m0_axi_rvalid,
	output            m0_axi_rready,

	output     [3:0]  m1_axi_awid,
	output     [31:0] m1_axi_awaddr,
	output     [7:0]  m1_axi_awlen,
	output     [2:0]  m1_axi_awsize,
	output     [1:0]  m1_axi_awburst,
	output            m1_axi_awvalid,
	input             m1_axi_awready,
	output     [63:0] m1_axi_wdata,
	output     [7:0]  m1_axi_wstrb,
	output            m1_axi_wlast,
	output            m1_axi_wvalid,
	input             m1_axi_wready,
	input      [3:0]  m1_axi_bid,
	input      [1:0]  m1_axi_bresp,
	input             m1_axi_bvalid,
	output            m1_axi_bready,
	output     [3:0]  m1_axi_arid,
	output     [31:0] m1_axi_araddr,
	output     [7:0]  m1_axi_arlen,
	output     [2:0]  m1_axi_arsize,
	output     [1:0]  m1_axi_arburst,
	output            m1_axi_arvalid,
	input             m1_axi_arready,
	input      [3:0]  m1_axi_rid,
	input      [63:0] m1_axi_rdata,
	input      [1:0]  m1_axi_rresp,
	input             m1_axi_rlast,
	input             m1_axi_rvalid,
	output            m1_axi_rready,

	output     [3:0]  m2_axi_awid,
	output     [31:0] m2_axi_awaddr,
	output     [7:0]  m2_axi_awlen,
	output     [2:0]  m2_axi_awsize,
	output     [1:0]  m2_axi_awburst,
	output            m2_axi_awvalid,
	input             m2_axi_awready,
	output     [63:0] m2_axi_wdata,
	output     [7:0]  m2_axi_wstrb,
	output            m2_axi_wlast,
	output            m2_axi_wvalid,
	input             m2_axi_wready,
	input      [3:0]  m2_axi_bid,
	input      [1:0]  m2_axi_bresp,
	input             m2_axi_bvalid,
	output            m2_axi_bready,
	output     [3:0]  m2_axi_arid,
	output     [31:0] m2_axi_araddr,
	output     [7:0]  m2_axi_arlen,
	output     [2:0]  m2_axi_arsize,
	output     [1:0]  m2_axi_arburst,
	output            m2_axi_arvalid,
	input             m2_axi_arready,
	input      [3:0]  m2_axi_rid,
	input      [63:0] m2_axi_rdata,
	input      [1:0]  m2_axi_rresp,
	input             m2_axi_rlast,
	input             m2_axi_rvalid,
	output            m2_axi_rready,

	output     [3:0]  m3_axi_awid,
	output     [31:0] m3_axi_awaddr,
	output     [7:0]  m3_axi_awlen,
	output     [2:0]  m3_axi_awsize,
	output     [1:0]  m3_axi_awburst,
	output            m3_axi_awvalid,
	input             m3_axi_awready,
	output     [63:0] m3_axi_wdata,
	output     [7:0]  m3_axi_wstrb,
	output            m3_axi_wlast,
	output            m3_axi_wvalid,
	input             m3_axi_wready,
	input      [3:0]  m3_axi_bid,
	input      [1:0]  m3_axi_bresp,
	input             m3_axi_bvalid,
	output            m3_axi_bready,
	output     [3:0]  m3_axi_arid,
	output     [31:0] m3_axi_araddr,
	output     [7:0]  m3_axi_arlen,
	output     [2:0]  m3_axi_arsize,
	output     [1:0]  m3_axi_arburst,
	output            m3_axi_arvalid,
	input             m3_axi_arready,
	input      [3:0]  m3_axi_rid,
	input      [63:0] m3_axi_rdata,
	input      [1:0]  m3_axi_rresp,
	input             m3_axi_rlast,
	input             m3_axi_rvalid,
	output            m3_axi_rready
);

	wire [21:0] ain [0:3];
	assign ain[0] = addr0;
	assign ain[1] = addr1;
	assign ain[2] = addr2;
	assign ain[3] = addr3;

	wire [3:0]  awvalid, wvalid, wlast, bready, arvalid, rready;
	wire [3:0]  awready, wready, bvalid, arready, rvalid, rlast;
	wire [31:0] awaddr [0:3];
	wire [31:0] araddr [0:3];
	wire [7:0]  awlen  [0:3];
	wire [7:0]  arlen  [0:3];
	wire [2:0]  awsize [0:3];
	wire [2:0]  arsize [0:3];
	wire [1:0]  awburst[0:3];
	wire [1:0]  arburst[0:3];
	wire [63:0] wdata  [0:3];
	wire [7:0]  wstrb  [0:3];
	wire [63:0] rdata  [0:3];
	wire [1:0]  bresp  [0:3];
	wire [1:0]  rresp  [0:3];

	assign m0_axi_awid = 4'd0; assign m0_axi_arid = 4'd0;
	assign m1_axi_awid = 4'd0; assign m1_axi_arid = 4'd0;
	assign m2_axi_awid = 4'd0; assign m2_axi_arid = 4'd0;
	assign m3_axi_awid = 4'd0; assign m3_axi_arid = 4'd0;

	assign m0_axi_awaddr = awaddr[0]; assign m0_axi_awlen = awlen[0]; assign m0_axi_awsize = awsize[0];
	assign m0_axi_awburst = awburst[0]; assign m0_axi_awvalid = awvalid[0]; assign awready[0] = m0_axi_awready;
	assign m0_axi_wdata = wdata[0]; assign m0_axi_wstrb = wstrb[0]; assign m0_axi_wlast = wlast[0];
	assign m0_axi_wvalid = wvalid[0]; assign wready[0] = m0_axi_wready;
	assign bvalid[0] = m0_axi_bvalid; assign bresp[0] = m0_axi_bresp; assign m0_axi_bready = bready[0];
	assign m0_axi_araddr = araddr[0]; assign m0_axi_arlen = arlen[0]; assign m0_axi_arsize = arsize[0];
	assign m0_axi_arburst = arburst[0]; assign m0_axi_arvalid = arvalid[0]; assign arready[0] = m0_axi_arready;
	assign rdata[0] = m0_axi_rdata; assign rresp[0] = m0_axi_rresp; assign rlast[0] = m0_axi_rlast;
	assign rvalid[0] = m0_axi_rvalid; assign m0_axi_rready = rready[0];

	assign m1_axi_awaddr = awaddr[1]; assign m1_axi_awlen = awlen[1]; assign m1_axi_awsize = awsize[1];
	assign m1_axi_awburst = awburst[1]; assign m1_axi_awvalid = awvalid[1]; assign awready[1] = m1_axi_awready;
	assign m1_axi_wdata = wdata[1]; assign m1_axi_wstrb = wstrb[1]; assign m1_axi_wlast = wlast[1];
	assign m1_axi_wvalid = wvalid[1]; assign wready[1] = m1_axi_wready;
	assign bvalid[1] = m1_axi_bvalid; assign bresp[1] = m1_axi_bresp; assign m1_axi_bready = bready[1];
	assign m1_axi_araddr = araddr[1]; assign m1_axi_arlen = arlen[1]; assign m1_axi_arsize = arsize[1];
	assign m1_axi_arburst = arburst[1]; assign m1_axi_arvalid = arvalid[1]; assign arready[1] = m1_axi_arready;
	assign rdata[1] = m1_axi_rdata; assign rresp[1] = m1_axi_rresp; assign rlast[1] = m1_axi_rlast;
	assign rvalid[1] = m1_axi_rvalid; assign m1_axi_rready = rready[1];

	assign m2_axi_awaddr = awaddr[2]; assign m2_axi_awlen = awlen[2]; assign m2_axi_awsize = awsize[2];
	assign m2_axi_awburst = awburst[2]; assign m2_axi_awvalid = awvalid[2]; assign awready[2] = m2_axi_awready;
	assign m2_axi_wdata = wdata[2]; assign m2_axi_wstrb = wstrb[2]; assign m2_axi_wlast = wlast[2];
	assign m2_axi_wvalid = wvalid[2]; assign wready[2] = m2_axi_wready;
	assign bvalid[2] = m2_axi_bvalid; assign bresp[2] = m2_axi_bresp; assign m2_axi_bready = bready[2];
	assign m2_axi_araddr = araddr[2]; assign m2_axi_arlen = arlen[2]; assign m2_axi_arsize = arsize[2];
	assign m2_axi_arburst = arburst[2]; assign m2_axi_arvalid = arvalid[2]; assign arready[2] = m2_axi_arready;
	assign rdata[2] = m2_axi_rdata; assign rresp[2] = m2_axi_rresp; assign rlast[2] = m2_axi_rlast;
	assign rvalid[2] = m2_axi_rvalid; assign m2_axi_rready = rready[2];

	assign m3_axi_awaddr = awaddr[3]; assign m3_axi_awlen = awlen[3]; assign m3_axi_awsize = awsize[3];
	assign m3_axi_awburst = awburst[3]; assign m3_axi_awvalid = awvalid[3]; assign awready[3] = m3_axi_awready;
	assign m3_axi_wdata = wdata[3]; assign m3_axi_wstrb = wstrb[3]; assign m3_axi_wlast = wlast[3];
	assign m3_axi_wvalid = wvalid[3]; assign wready[3] = m3_axi_wready;
	assign bvalid[3] = m3_axi_bvalid; assign bresp[3] = m3_axi_bresp; assign m3_axi_bready = bready[3];
	assign m3_axi_araddr = araddr[3]; assign m3_axi_arlen = arlen[3]; assign m3_axi_arsize = arsize[3];
	assign m3_axi_arburst = arburst[3]; assign m3_axi_arvalid = arvalid[3]; assign arready[3] = m3_axi_arready;
	assign rdata[3] = m3_axi_rdata; assign rresp[3] = m3_axi_rresp; assign rlast[3] = m3_axi_rlast;
	assign rvalid[3] = m3_axi_rvalid; assign m3_axi_rready = rready[3];

	// Download write engine: one outstanding 16-bit AXI write.
	reg        prog_seen;
	reg        wr_busy;
	reg [1:0]  wr_ba;
	reg [21:0] wr_addr;
	reg [15:0] wr_din;
	reg [1:0]  wr_dsn;
	reg        wr_aw_done, wr_w_done;

	wire [31:0] wr_byte_addr = DDR_BASE_ADDR + {7'd0, wr_ba, wr_addr, 1'b0};
	wire [7:0]  wr_strb      = {6'd0, ~wr_dsn} << {wr_addr[1:0], 1'b0};

	wire        wr_issue = wr_busy;
	wire [3:0]  bank_wr  = wr_issue ? (4'b0001 << wr_ba) : 4'b0000;

	always @(posedge clk) begin
		if (rst) begin
			prog_seen  <= 1'b0;
			prog_ack_t <= 1'b0;
			wr_busy    <= 1'b0;
			wr_aw_done <= 1'b0;
			wr_w_done  <= 1'b0;
			wr_ba      <= 2'd0;
			wr_addr    <= 22'd0;
			wr_din     <= 16'd0;
			wr_dsn     <= 2'b11;
		end else begin
			if (!wr_busy && prog_en && (prog_req_t != prog_seen)) begin
				wr_busy    <= 1'b1;
				wr_aw_done <= 1'b0;
				wr_w_done  <= 1'b0;
				wr_ba      <= prog_ba;
				wr_addr    <= prog_addr;
				wr_din     <= prog_din;
				wr_dsn     <= prog_dsn;
			end else if (wr_busy) begin
				if (awvalid[wr_ba] && awready[wr_ba]) wr_aw_done <= 1'b1;
				if (wvalid[wr_ba]  && wready[wr_ba])  wr_w_done  <= 1'b1;
				if (bvalid[wr_ba] && bready[wr_ba]) begin
					wr_busy    <= 1'b0;
					wr_aw_done <= 1'b0;
					wr_w_done  <= 1'b0;
					prog_seen  <= prog_req_t;
					prog_ack_t <= ~prog_ack_t;
				end
			end
		end
	end

	genvar g;
	generate for (g = 0; g < 4; g = g + 1) begin : g_bank
		reg [21:0] fifo_addr [0:3];
		reg        fifo_we   [0:3];
		reg [15:0] fifo_din  [0:3];
		reg [1:0]  fifo_dsn  [0:3];
		reg [2:0]  wp, rp;
		wire       full  = (wp[2] != rp[2]) && (wp[1:0] == rp[1:0]);
		wire       empty = (wp == rp);
		assign req_full[g] = full;

		always @(posedge clk) begin
			if (rst) begin
				wp <= 3'd0;
			end else if (push[g] && !full) begin
				fifo_addr[wp[1:0]] <= ain[g];
				fifo_we[wp[1:0]]   <= push_we[g];
				fifo_din[wp[1:0]]  <= push_din[16 * g +: 16];
				fifo_dsn[wp[1:0]]  <= push_dsn[2 * g +: 2];
				wp <= wp + 3'd1;
			end
		end

		// Read path: up to 4 outstanding, in-order return, 2-clock data hold.
		reg        rd_busy;
		reg [2:0]  outstanding;
		reg [63:0] ret_q [0:3];
		reg [2:0]  ret_wp, ret_rp;
		wire       ret_empty = (ret_wp == ret_rp);
		reg [1:0]  hold_cnt;
		reg        arvalid_r;
		reg [31:0] araddr_r;

		wire [21:0] hd_addr = fifo_addr[rp[1:0]];
		wire        hd_we   = fifo_we[rp[1:0]];
		wire [31:0] hd_byte = DDR_BASE_ADDR + {7'd0, g[1:0], hd_addr, 1'b0};

		// Client writes (WRAM_SD) share the download write channel of this bank.
		reg        cw_busy, cw_aw_done, cw_w_done;
		reg [21:0] cw_addr;
		reg [15:0] cw_din;
		reg [1:0]  cw_dsn;
		wire [31:0] cw_byte = DDR_BASE_ADDR + {7'd0, g[1:0], cw_addr, 1'b0};
		wire [7:0]  cw_strb = {6'd0, ~cw_dsn} << {cw_addr[1:0], 1'b0};

		wire this_prog = bank_wr[g];
		wire this_cw   = cw_busy && !this_prog;

		assign awvalid[g] = (this_prog && !wr_aw_done) || (this_cw && !cw_aw_done);
		assign awaddr[g]  = this_prog ? wr_byte_addr : cw_byte;
		assign awlen[g]   = 8'd0;
		assign awsize[g]  = 3'b001;
		assign awburst[g] = 2'b01;
		assign wvalid[g]  = (this_prog && !wr_w_done) || (this_cw && !cw_w_done);
		assign wdata[g]   = this_prog ? {4{wr_din}} : {4{cw_din}};
		assign wstrb[g]   = this_prog ? wr_strb : cw_strb;
		assign wlast[g]   = 1'b1;
		assign bready[g]  = 1'b1;

		assign arvalid[g] = arvalid_r;
		assign araddr[g]  = araddr_r;
		assign arlen[g]   = 8'd0;
		assign arsize[g]  = 3'b011;
		assign arburst[g] = 2'b01;
		assign rready[g]  = 1'b1;

		always @(posedge clk) begin
			if (rst) begin
				rp          <= 3'd0;
				rd_busy     <= 1'b0;
				outstanding <= 3'd0;
				ret_wp      <= 3'd0;
				ret_rp      <= 3'd0;
				hold_cnt    <= 2'd0;
				arvalid_r   <= 1'b0;
				araddr_r    <= 32'd0;
				cw_busy     <= 1'b0;
				cw_aw_done  <= 1'b0;
				cw_w_done   <= 1'b0;
				valid_t[g]  <= 1'b0;
			end else begin
				if (hold_cnt != 2'd0) hold_cnt <= hold_cnt - 2'd1;

				// Pop a client write from the request FIFO.
				if (!empty && hd_we && !cw_busy && !this_prog) begin
					cw_busy    <= 1'b1;
					cw_aw_done <= 1'b0;
					cw_w_done  <= 1'b0;
					cw_addr    <= hd_addr;
					cw_din     <= fifo_din[rp[1:0]];
					cw_dsn     <= fifo_dsn[rp[1:0]];
					rp         <= rp + 3'd1;
				end else if (cw_busy) begin
					if (awvalid[g] && awready[g] && this_cw) cw_aw_done <= 1'b1;
					if (wvalid[g]  && wready[g]  && this_cw) cw_w_done  <= 1'b1;
					if (bvalid[g] && !this_prog) begin
						cw_busy    <= 1'b0;
						cw_aw_done <= 1'b0;
						cw_w_done  <= 1'b0;
					end
				end

				// Issue a 64-bit read when the FIFO head is a read.
				if (!arvalid_r && !empty && !hd_we && !this_prog && !cw_busy && outstanding < 3'd4) begin
					arvalid_r   <= 1'b1;
					araddr_r    <= hd_byte;
					rp          <= rp + 3'd1;
					rd_busy     <= 1'b1;
				end else if (arvalid_r && arready[g]) begin
					arvalid_r <= 1'b0;
				end

				if (rvalid[g] && rready[g]) begin
					ret_q[ret_wp[1:0]] <= rdata[g];
					ret_wp <= ret_wp + 3'd1;
				end

				outstanding <= outstanding
					+ ((!arvalid_r && !empty && !hd_we && !this_prog && !cw_busy && outstanding < 3'd4) ? 3'd1 : 3'd0)
					- ((rvalid[g] && rready[g]) ? 3'd1 : 3'd0);

				if (!ret_empty && hold_cnt == 2'd0) begin
					case (g)
						0: data0 <= ret_q[ret_rp[1:0]];
						1: data1 <= ret_q[ret_rp[1:0]];
						2: data2 <= ret_q[ret_rp[1:0]];
						default: data3 <= ret_q[ret_rp[1:0]];
					endcase
					valid_t[g] <= ~valid_t[g];
					ret_rp     <= ret_rp + 3'd1;
					hold_cnt   <= 2'd2;
				end
			end
		end
	end endgenerate

endmodule

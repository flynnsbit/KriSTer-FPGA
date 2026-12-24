// 3-cabinet C139 LAN ring testbench wrapper:
//   - KV260 side: real kv260_ctrl_regs + real kv260_c139_fifo (TX/RX) + 2 real ns2_c139 (Cab 0 id=1, Cab 1 id=2)
//   - MiSTer side: real ns2_c139 (Cab 2 id=3, configurable virtual_ring)
module tb_c139_3cab_lan (
	input             clk,
	input             rst,

	// AXI4-Lite slave to KV260 ctrl regs
	input      [7:0]  s_axi_awaddr,
	input             s_axi_awvalid,
	output            s_axi_awready,
	input      [31:0] s_axi_wdata,
	input      [3:0]  s_axi_wstrb,
	input             s_axi_wvalid,
	output            s_axi_wready,
	output     [1:0]  s_axi_bresp,
	output            s_axi_bvalid,
	input             s_axi_bready,
	input      [7:0]  s_axi_araddr,
	input             s_axi_arvalid,
	output            s_axi_arready,
	output     [31:0] s_axi_rdata,
	output     [1:0]  s_axi_rresp,
	output            s_axi_rvalid,
	input             s_axi_rready,

	// Cab 0 (KV260 left) CPU interface
	input             c0_ram_cs, input c0_ram_we, input [12:0] c0_ram_addr, input [15:0] c0_ram_din, output [15:0] c0_ram_dout,
	input             c0_reg_cs, input c0_reg_we, input [2:0]  c0_reg_addr, input [15:0] c0_reg_din, output [15:0] c0_reg_dout,
	output            c0_sciirq,

	// Cab 1 (KV260 right) CPU interface
	input             c1_ram_cs, input c1_ram_we, input [12:0] c1_ram_addr, input [15:0] c1_ram_din, output [15:0] c1_ram_dout,
	input             c1_reg_cs, input c1_reg_we, input [2:0]  c1_reg_addr, input [15:0] c1_reg_din, output [15:0] c1_reg_dout,
	output            c1_sciirq,

	// Cab 2 (MiSTer .229) CPU & external link interface
	input             c2_link_up,
	input             c2_vring,
	input             c2_ram_cs, input c2_ram_we, input [12:0] c2_ram_addr, input [15:0] c2_ram_din, output [15:0] c2_ram_dout,
	input             c2_reg_cs, input c2_reg_we, input [2:0]  c2_reg_addr, input [15:0] c2_reg_din, output [15:0] c2_reg_dout,
	output            c2_sciirq,
	output            c2_tx_valid, input c2_tx_ready, output [7:0] c2_tx_data, output c2_tx_sof, output c2_tx_eof,
	input             c2_rx_valid, output c2_rx_ready, input [7:0] c2_rx_data, input c2_rx_sof, input c2_rx_eof
);
	wire soft_reset, pause, dl_mode, c139_link_en;
	wire c139_lan_mode, c139_tx_fifo_clr, c139_rx_fifo_clr;
	wire c139_tx_pop, c139_rx_push;
	wire [9:0] c139_rx_din, c139_tx_dout, c139_rx_dout;
	wire [9:0] c139_tx_count, c139_rx_count;
	wire c139_tx_empty, c139_tx_full, c139_rx_empty, c139_rx_full;
	wire c139_tx_ovf, c139_tx_udf, c139_rx_ovf;

	wire cab0_tx_valid, cab0_tx_ready, cab0_tx_sof, cab0_tx_eof;
	wire [7:0] cab0_tx_data;
	wire cab0_rx_valid, cab0_rx_ready, cab0_rx_sof, cab0_rx_eof;
	wire [7:0] cab0_rx_data;

	wire cab1_tx_valid, cab1_tx_ready, cab1_tx_sof, cab1_tx_eof;
	wire [7:0] cab1_tx_data;
	wire cab1_rx_valid, cab1_rx_ready, cab1_rx_sof, cab1_rx_eof;
	wire [7:0] cab1_rx_data;

	// Exact same ring mux as kv260_dirtfox_top.sv (NUM_CABS == 2)
	assign cab1_rx_valid = cab0_tx_valid;
	assign cab1_rx_data  = cab0_tx_data;
	assign cab1_rx_sof   = cab0_tx_sof;
	assign cab1_rx_eof   = cab0_tx_eof;
	assign cab0_tx_ready = cab1_rx_ready;

	assign cab0_rx_valid = c139_lan_mode ? ~c139_rx_empty    : cab1_tx_valid;
	assign cab0_rx_data  = c139_lan_mode ? c139_rx_dout[7:0] : cab1_tx_data;
	assign cab0_rx_sof   = c139_lan_mode ? c139_rx_dout[8]   : cab1_tx_sof;
	assign cab0_rx_eof   = c139_lan_mode ? c139_rx_dout[9]   : cab1_tx_eof;
	assign cab1_tx_ready = c139_lan_mode ? ~c139_tx_full     : cab0_rx_ready;

	wire c139_tx_push = c139_lan_mode && cab1_tx_valid && ~c139_tx_full;
	wire [9:0] c139_tx_din = {cab1_tx_eof, cab1_tx_sof, cab1_tx_data};
	wire c139_rx_pop  = c139_lan_mode && ~c139_rx_empty && cab0_rx_ready;
	wire c139_tx_eof_pulse = c139_tx_push && c139_tx_din[9];

	kv260_c139_fifo #(.WIDTH(10), .DEPTH(512), .AW(9)) u_c139_tx_fifo (
		.clk(clk), .rst(rst), .clr(c139_tx_fifo_clr),
		.push(c139_tx_push), .din(c139_tx_din),
		.pop(c139_tx_pop), .dout(c139_tx_dout),
		.count(c139_tx_count), .empty(c139_tx_empty), .full(c139_tx_full),
		.ovf(c139_tx_ovf), .udf(c139_tx_udf)
	);

	kv260_c139_fifo #(.WIDTH(10), .DEPTH(512), .AW(9)) u_c139_rx_fifo (
		.clk(clk), .rst(rst), .clr(c139_rx_fifo_clr),
		.push(c139_rx_push), .din(c139_rx_din),
		.pop(c139_rx_pop), .dout(c139_rx_dout),
		.count(c139_rx_count), .empty(c139_rx_empty), .full(c139_rx_full),
		.ovf(c139_rx_ovf), .udf()
	);

	kv260_ctrl_regs u_regs (
		.clk(clk), .rst(rst),
		.s_axi_awaddr(s_axi_awaddr), .s_axi_awvalid(s_axi_awvalid), .s_axi_awready(s_axi_awready),
		.s_axi_wdata(s_axi_wdata), .s_axi_wstrb(s_axi_wstrb), .s_axi_wvalid(s_axi_wvalid), .s_axi_wready(s_axi_wready),
		.s_axi_bresp(s_axi_bresp), .s_axi_bvalid(s_axi_bvalid), .s_axi_bready(s_axi_bready),
		.s_axi_araddr(s_axi_araddr), .s_axi_arvalid(s_axi_arvalid), .s_axi_arready(s_axi_arready),
		.s_axi_rdata(s_axi_rdata), .s_axi_rresp(s_axi_rresp), .s_axi_rvalid(s_axi_rvalid), .s_axi_rready(s_axi_rready),
		.pll_locked(1'b1), .cfg_ok(1'b1), .dl_wait(1'b0),
		.cab0_frame_cnt(8'd0), .cab1_frame_cnt(8'd0),
		.soft_reset(soft_reset), .pause(pause), .dl_mode(dl_mode), .c139_link_en(c139_link_en),
		.dl_addr(), .dl_data(), .dl_wr(),
		.cab0_btn(), .cab0_analog(), .cab0_dsw(),
		.cab1_btn(), .cab1_analog(), .cab1_dsw(),
		.c139_lan_mode(c139_lan_mode), .c139_tx_fifo_clr(c139_tx_fifo_clr), .c139_rx_fifo_clr(c139_rx_fifo_clr),
		.c139_tx_pop(c139_tx_pop), .c139_rx_push(c139_rx_push), .c139_rx_din(c139_rx_din),
		.c139_tx_dout(c139_tx_dout), .c139_tx_count(c139_tx_count), .c139_tx_empty(c139_tx_empty), .c139_tx_full(c139_tx_full),
		.c139_rx_count(c139_rx_count), .c139_rx_empty(c139_rx_empty), .c139_rx_full(c139_rx_full),
		.c139_tx_ovf(c139_tx_ovf), .c139_tx_udf(c139_tx_udf), .c139_rx_ovf(c139_rx_ovf),
		.c139_tx_eof_pulse(c139_tx_eof_pulse)
	);

	// Fast TICK_DIV=200 for fast simulation
	ns2_c139 #(.TICK_DIV(20'd200), .TX_TIMEOUT(12'd180)) u_cab0 (
		.clk(clk), .reset(rst | soft_reset),
		.ram_cs(c0_ram_cs), .ram_we(c0_ram_we), .ram_uds(1'b1), .ram_lds(1'b1),
		.ram_addr(c0_ram_addr), .ram_din(c0_ram_din), .ram_dout(c0_ram_dout),
		.reg_cs(c0_reg_cs), .reg_we(c0_reg_we), .reg_addr(c0_reg_addr), .reg_din(c0_reg_din), .reg_dout(c0_reg_dout),
		.sciirq(c0_sciirq),
		.link_up(c139_link_en), .virtual_ring(1'b0), .link_id(8'd1),
		.tx_valid(cab0_tx_valid), .tx_ready(cab0_tx_ready), .tx_data(cab0_tx_data), .tx_sof(cab0_tx_sof), .tx_eof(cab0_tx_eof),
		.rx_valid(cab0_rx_valid), .rx_ready(cab0_rx_ready), .rx_data(cab0_rx_data), .rx_sof(cab0_rx_sof), .rx_eof(cab0_rx_eof),
		.ss_on(1'b0), .ss_wr(1'b0), .ss_addr(13'd0), .ss_wdata(16'd0), .ss_rdata()
	);

	ns2_c139 #(.TICK_DIV(20'd200), .TX_TIMEOUT(12'd180)) u_cab1 (
		.clk(clk), .reset(rst | soft_reset),
		.ram_cs(c1_ram_cs), .ram_we(c1_ram_we), .ram_uds(1'b1), .ram_lds(1'b1),
		.ram_addr(c1_ram_addr), .ram_din(c1_ram_din), .ram_dout(c1_ram_dout),
		.reg_cs(c1_reg_cs), .reg_we(c1_reg_we), .reg_addr(c1_reg_addr), .reg_din(c1_reg_din), .reg_dout(c1_reg_dout),
		.sciirq(c1_sciirq),
		.link_up(c139_link_en), .virtual_ring(1'b0), .link_id(8'd2),
		.tx_valid(cab1_tx_valid), .tx_ready(cab1_tx_ready), .tx_data(cab1_tx_data), .tx_sof(cab1_tx_sof), .tx_eof(cab1_tx_eof),
		.rx_valid(cab1_rx_valid), .rx_ready(cab1_rx_ready), .rx_data(cab1_rx_data), .rx_sof(cab1_rx_sof), .rx_eof(cab1_rx_eof),
		.ss_on(1'b0), .ss_wr(1'b0), .ss_addr(13'd0), .ss_wdata(16'd0), .ss_rdata()
	);

	ns2_c139 #(.TICK_DIV(20'd200), .TX_TIMEOUT(12'd180)) u_mister_cab2 (
		.clk(clk), .reset(rst),
		.ram_cs(c2_ram_cs), .ram_we(c2_ram_we), .ram_uds(1'b1), .ram_lds(1'b1),
		.ram_addr(c2_ram_addr), .ram_din(c2_ram_din), .ram_dout(c2_ram_dout),
		.reg_cs(c2_reg_cs), .reg_we(c2_reg_we), .reg_addr(c2_reg_addr), .reg_din(c2_reg_din), .reg_dout(c2_reg_dout),
		.sciirq(c2_sciirq),
		.link_up(c2_link_up), .virtual_ring(c2_vring), .link_id(8'd3),
		.tx_valid(c2_tx_valid), .tx_ready(c2_tx_ready), .tx_data(c2_tx_data), .tx_sof(c2_tx_sof), .tx_eof(c2_tx_eof),
		.rx_valid(c2_rx_valid), .rx_ready(c2_rx_ready), .rx_data(c2_rx_data), .rx_sof(c2_rx_sof), .rx_eof(c2_rx_eof),
		.ss_on(1'b0), .ss_wr(1'b0), .ss_addr(13'd0), .ss_wdata(16'd0), .ss_rdata()
	);
endmodule

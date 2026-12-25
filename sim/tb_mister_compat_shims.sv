/* verilator lint_off PINCONNECTEMPTY */
`timescale 1ns / 1ps
module tb_mister_compat_shims (
	input  wire        clk,
	input  wire        clk2,
	input  wire        rst,
	input  wire        we,
	input  wire [7:0]  addr,
	input  wire [15:0] din,
	input  wire [1:0]  be,
	output wire [15:0] sp_q,
	output wire [15:0] dp_q,
	output wire [15:0] dpram_q,
	output wire [15:0] scfifo_q,
	output wire        scfifo_empty,
	output wire [15:0] dcfifo_q,
	output wire        dcfifo_empty,
	output wire [31:0] mult_res,
	output wire [15:0] div_q,
	output wire [15:0] div_r,
	input  wire        fifo_rd
);
	altsyncram #(
		.operation_mode("BIDIR_DUAL_PORT"),
		.width_a(16), .widthad_a(8), .width_byteena_a(2),
		.width_b(16), .widthad_b(8), .width_byteena_b(2),
		.address_reg_b("CLOCK0")
	) u_ram (
		.clock0(clk), .clock1(clk), .clocken0(1'b1), .clocken1(1'b1), .clocken2(1'b1), .clocken3(1'b1),
		.aclr0(1'b0), .aclr1(1'b0),
		.wren_a(we), .rden_a(1'b1), .address_a(addr), .data_a(din), .byteena_a(be), .q_a(sp_q),
		.wren_b(1'b0), .rden_b(1'b1), .address_b(addr), .data_b(16'd0), .byteena_b(2'b11), .q_b(dp_q),
		.addressstall_a(1'b0), .addressstall_b(1'b0), .eccstatus()
	);

	altdpram #(.width(16), .widthad(6)) u_dpram (
		.inclock(clk), .inclocken(1'b1), .outclock(clk), .outclocken(1'b1),
		.aclr(1'b0), .wren(we), .rden(1'b1), .wraddress(addr[5:0]), .rdaddress(addr[5:0]),
		.data(din), .byteena(1'b1), .q(dpram_q)
	);

	scfifo #(.lpm_width(16), .lpm_numwords(32), .lpm_widthu(5)) u_sc (
		.clock(clk), .aclr(rst), .sclr(1'b0), .wrreq(we), .rdreq(fifo_rd),
		.data(din), .q(scfifo_q), .empty(scfifo_empty), .full(), .almost_empty(), .almost_full(), .usedw()
	);

	dcfifo #(.lpm_width(16), .lpm_numwords(32), .lpm_widthu(5)) u_dc (
		.aclr(rst), .wrclk(clk), .wrreq(we), .data(din), .wrfull(), .wrempty(), .wrusedw(),
		.rdclk(clk2), .rdreq(fifo_rd), .q(dcfifo_q), .rdempty(dcfifo_empty), .rdfull(), .rdusedw()
	);

	lpm_mult #(.lpm_widtha(16), .lpm_widthb(16), .lpm_widthp(32), .lpm_pipeline(1)) u_mul (
		.clock(clk), .aclr(rst), .clken(1'b1), .dataa(din), .datab(16'd7), .sum(1'b0), .result(mult_res)
	);

	lpm_divide #(.lpm_widthn(16), .lpm_widthd(16), .lpm_pipeline(1)) u_div (
		.clock(clk), .aclr(rst), .clken(1'b1), .numer(din), .denom(16'd5), .quotient(div_q), .remain(div_r)
	);
endmodule

/* verilator lint_on PINCONNECTEMPTY */

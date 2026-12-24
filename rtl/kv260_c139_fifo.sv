// Synchronous FWFT FIFO for Namco C139 LAN ring bridge (512 x 10-bit: {eof, sof, data[7:0]}).
// Uses distributed LUTRAM (no initial block, clean Vivado 2024.1 synthesis, 0-cycle read latency).
module kv260_c139_fifo #(
	parameter WIDTH = 10,
	parameter DEPTH = 512,
	parameter AW    = 9
) (
	input                  clk,
	input                  rst,
	input                  clr,

	input                  push,
	input      [WIDTH-1:0] din,
	input                  pop,
	output     [WIDTH-1:0] dout,

	output     [AW:0]      count,
	output                 empty,
	output                 full,
	output reg             ovf,
	output reg             udf
);
	(* ram_style = "distributed" *) reg [WIDTH-1:0] mem [0:DEPTH-1];
	reg [AW:0] wr_ptr;
	reg [AW:0] rd_ptr;

	assign count = wr_ptr - rd_ptr;
	assign empty = (wr_ptr == rd_ptr);
	assign full  = (count == DEPTH[AW:0]);
	assign dout  = mem[rd_ptr[AW-1:0]];

	wire do_push = push && !full;
	wire do_pop  = pop  && !empty;

	always @(posedge clk) begin
		if (rst || clr) begin
			wr_ptr <= {(AW+1){1'b0}};
			rd_ptr <= {(AW+1){1'b0}};
			ovf    <= 1'b0;
			udf    <= 1'b0;
		end else begin
			ovf <= push && full;
			udf <= pop  && empty;
			if (do_push) begin
				mem[wr_ptr[AW-1:0]] <= din;
				wr_ptr <= wr_ptr + {{AW{1'b0}}, 1'b1};
			end
			if (do_pop) begin
				rd_ptr <= rd_ptr + {{AW{1'b0}}, 1'b1};
			end
		end
	end
endmodule

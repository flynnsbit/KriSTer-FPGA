// kv260_hps_io.sv - Reusable MiSTer hps_io equivalent over AXI4-Lite for KV260 PL cores.
//
// Register map (byte offsets):
//   0x00 STATUS_LO   (RW) : status[31:0]
//   0x04 STATUS_HI   (RW) : status[63:32]
//   0x08 JOY0        (RW) : 32-bit Player 1 joystick bitmask
//   0x0C JOY1        (RW) : 32-bit Player 2 joystick bitmask
//   0x10 JOY2        (RW) : 32-bit Player 3 joystick bitmask
//   0x14 JOY3        (RW) : 32-bit Player 4 joystick bitmask
//   0x18 PS2_KEY     (RW) : [10:0] {toggle, extended, pressed, scancode[7:0]}
//   0x1C MOUSE       (RW) : [24:0] {buttons[2:0], dy[7:0], dx[7:0], flags}, pulses strobe
//   0x20 IOCTL_CTRL  (RW) : [0]=ioctl_download, [15:8]=ioctl_index
//   0x24 IOCTL_ADDR  (RW) : [26:0] ioctl_addr (auto-increments by 2 on IOCTL_DATA write)
//   0x28 IOCTL_DATA  (WO) : [15:0] ioctl_dout, pulses ioctl_wr for 1 clk
//   0x30 SD_LBA      (RO) : [31:0] core-requested sd_lba
//   0x34 SD_STATUS   (RO) : [0]=sd_rd, [1]=sd_wr, [2]=sd_ack
//   0x38 SD_ACK      (WO) : [0]=set sd_ack

module kv260_hps_io (
	input  wire        clk,
	input  wire        rst,

	input  wire [7:0]  s_axi_awaddr,
	input  wire        s_axi_awvalid,
	output reg         s_axi_awready,
	input  wire [31:0] s_axi_wdata,
	/* verilator lint_off UNUSEDSIGNAL */
	input  wire [3:0]  s_axi_wstrb,
	/* verilator lint_on UNUSEDSIGNAL */
	input  wire        s_axi_wvalid,
	output reg         s_axi_wready,
	output reg  [1:0]  s_axi_bresp,
	output reg         s_axi_bvalid,
	input  wire        s_axi_bready,
	input  wire [7:0]  s_axi_araddr,
	input  wire        s_axi_arvalid,
	output reg         s_axi_arready,
	output reg  [31:0] s_axi_rdata,
	output reg  [1:0]  s_axi_rresp,
	output reg         s_axi_rvalid,
	input  wire        s_axi_rready,

	output reg  [63:0] status,
	output reg  [31:0] joystick_0,
	output reg  [31:0] joystick_1,
	output reg  [31:0] joystick_2,
	output reg  [31:0] joystick_3,
	output reg  [10:0] ps2_key,
	output reg  [24:0] ps2_mouse,
	output reg         ps2_mouse_strobe,

	output reg         ioctl_download,
	output reg  [7:0]  ioctl_index,
	output reg  [26:0] ioctl_addr,
	output reg  [15:0] ioctl_dout,
	output reg         ioctl_wr,

	input  wire [31:0] sd_lba,
	input  wire        sd_rd,
	input  wire        sd_wr,
	output reg         sd_ack
);

	reg       aw_hold, w_hold;
	reg [7:0] awaddr_r;
	reg [31:0] wdata_r;

	wire wr_fire = (aw_hold || (s_axi_awvalid && s_axi_awready)) &&
	               (w_hold  || (s_axi_wvalid  && s_axi_wready)) &&
	               !s_axi_bvalid;
	wire [7:0]  wr_addr = aw_hold ? awaddr_r : s_axi_awaddr;
	wire [31:0] wr_data = w_hold  ? wdata_r  : s_axi_wdata;

	always @(posedge clk) begin
		if (rst) begin
			s_axi_awready    <= 1'b0; s_axi_wready     <= 1'b0;
			s_axi_bresp      <= 2'b00; s_axi_bvalid    <= 1'b0;
			s_axi_arready    <= 1'b0; s_axi_rdata      <= 32'd0;
			s_axi_rresp      <= 2'b00; s_axi_rvalid    <= 1'b0;
			aw_hold          <= 1'b0; w_hold           <= 1'b0;
			awaddr_r         <= 8'd0; wdata_r          <= 32'd0;
			status           <= 64'd0;
			joystick_0       <= 32'd0; joystick_1      <= 32'd0;
			joystick_2       <= 32'd0; joystick_3      <= 32'd0;
			ps2_key          <= 11'd0; ps2_mouse       <= 25'd0;
			ps2_mouse_strobe <= 1'b0;
			ioctl_download   <= 1'b0; ioctl_index      <= 8'd0;
			ioctl_addr       <= 27'd0; ioctl_dout      <= 16'd0;
			ioctl_wr         <= 1'b0; sd_ack           <= 1'b0;
		end else begin
			s_axi_awready    <= 1'b0;
			s_axi_wready     <= 1'b0;
			s_axi_arready    <= 1'b0;
			ps2_mouse_strobe <= 1'b0;
			ioctl_wr         <= 1'b0;
			if (ioctl_wr) ioctl_addr <= ioctl_addr + 27'd2;

			if (!aw_hold && s_axi_awvalid && !s_axi_bvalid) begin
				s_axi_awready <= 1'b1; aw_hold <= 1'b1; awaddr_r <= s_axi_awaddr;
			end
			if (!w_hold && s_axi_wvalid && !s_axi_bvalid) begin
				s_axi_wready <= 1'b1; w_hold <= 1'b1; wdata_r <= s_axi_wdata;
			end

			if (wr_fire) begin
				aw_hold <= 1'b0; w_hold <= 1'b0;
				s_axi_bvalid <= 1'b1; s_axi_bresp <= 2'b00;
				case (wr_addr[7:0])
					8'h00: status[31:0]  <= wr_data;
					8'h04: status[63:32] <= wr_data;
					8'h08: joystick_0    <= wr_data;
					8'h0C: joystick_1    <= wr_data;
					8'h10: joystick_2    <= wr_data;
					8'h14: joystick_3    <= wr_data;
					8'h18: ps2_key       <= {~ps2_key[10], wr_data[9:0]};
					8'h1C: begin ps2_mouse <= wr_data[24:0]; ps2_mouse_strobe <= 1'b1; end
					8'h20: begin ioctl_download <= wr_data[0]; ioctl_index <= wr_data[15:8]; end
					8'h24: ioctl_addr    <= wr_data[26:0];
					8'h28: begin ioctl_dout <= wr_data[15:0]; ioctl_wr <= 1'b1; end
					8'h38: sd_ack        <= wr_data[0];
					default: ;
				endcase
			end else if (s_axi_bvalid && s_axi_bready) begin
				s_axi_bvalid <= 1'b0;
			end

			if (s_axi_arvalid && !s_axi_rvalid) begin
				s_axi_arready <= 1'b1; s_axi_rvalid <= 1'b1; s_axi_rresp <= 2'b00;
				case (s_axi_araddr[7:0])
					8'h00: s_axi_rdata <= status[31:0];
					8'h04: s_axi_rdata <= status[63:32];
					8'h08: s_axi_rdata <= joystick_0;
					8'h0C: s_axi_rdata <= joystick_1;
					8'h10: s_axi_rdata <= joystick_2;
					8'h14: s_axi_rdata <= joystick_3;
					8'h18: s_axi_rdata <= {21'd0, ps2_key};
					8'h1C: s_axi_rdata <= {7'd0, ps2_mouse};
					8'h20: s_axi_rdata <= {16'd0, ioctl_index, 7'd0, ioctl_download};
					8'h24: s_axi_rdata <= {5'd0, ioctl_addr};
					8'h30: s_axi_rdata <= sd_lba;
					8'h34: s_axi_rdata <= {29'd0, sd_ack, sd_wr, sd_rd};
					default: s_axi_rdata <= 32'd0;
				endcase
			end else if (s_axi_rvalid && s_axi_rready) begin
				s_axi_rvalid <= 1'b0;
			end
		end
	end
endmodule

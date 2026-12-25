`timescale 1ns / 1ps
// kv260_hps_io.sv - Reusable MiSTer hps_io v2 equivalent over AXI4-Lite for KV260 PL cores.
//
// Register map (byte offsets, 4 KB AXI4-Lite window):
//   0x000 STATUS_LO      (RW) : status[31:0]
//   0x004 STATUS_HI      (RW) : status[63:32]
//   0x008 JOY0           (RW) : 32-bit Player 1 joystick bitmask
//   0x00C JOY1           (RW) : 32-bit Player 2 joystick bitmask
//   0x010 JOY2           (RW) : 32-bit Player 3 joystick bitmask
//   0x014 JOY3           (RW) : 32-bit Player 4 joystick bitmask
//   0x018 PS2_KEY        (RW) : [10:0] {toggle, extended, pressed, scancode[7:0]}
//   0x01C MOUSE          (RW) : [24:0] {buttons[2:0], dy[7:0], dx[7:0], flags}, pulses strobe
//   0x020 IOCTL_CTRL     (RW) : [0]=ioctl_download, [15:8]=ioctl_index
//   0x024 IOCTL_ADDR     (RW) : [26:0] ioctl_addr (auto-increments by 2 on IOCTL_DATA write)
//   0x028 IOCTL_DATA     (WO) : [15:0] ioctl_dout, pulses ioctl_wr for 1 clk
//   0x02C IOCTL_WAIT     (RO) : [0]=ioctl_wait (core backpressure)
//   0x030 SD_LBA_0       (RO) : [31:0] slot 0 core-requested sd_lba
//   0x034 SD_STATUS      (RO) : [0]=sd_rd[0], [1]=sd_wr[0], [2]=sd_ack[0],
//                               [7:4]=sd_rd[3:0], [11:8]=sd_wr[3:0],
//                               [15:12]=sd_ack[3:0], [19:16]=img_readonly[3:0]
//   0x038 SD_ACK         (RW) : [3:0]=sd_ack[3:0] (bit 0 backward-compatible with v1)
//   0x03C SD_LBA_1       (RO) : [31:0] slot 1 core-requested sd_lba
//   0x040 SD_LBA_2       (RO) : [31:0] slot 2 core-requested sd_lba
//   0x044 SD_LBA_3       (RO) : [31:0] slot 3 core-requested sd_lba
//   0x048 IMG_SIZE_LO    (RW) : img_size[31:0]
//   0x04C IMG_SIZE_HI    (RW) : img_size[63:32]
//   0x050 IMG_MOUNT      (RW) : W: [3:0] pulses img_mounted[3:0] 1 clk, [7:4] sets img_readonly[3:0]
//                               R: [7:4]=img_readonly[3:0]
//   0x054 RTC_LO         (RW) : rtc[31:0]  BCD {day, hr, min, sec}
//   0x058 RTC_HI         (RW) : rtc[63:32] BCD {8'h00, dow, yr, mon}, write toggles rtc[64]
//   0x05C TIMESTAMP      (RW) : timestamp[31:0] Unix epoch seconds, write toggles timestamp[32]
//   0x060 JOY_ANALOG_L01 (RW) : {joystick_l_analog_1[15:0], joystick_l_analog_0[15:0]}
//   0x064 JOY_ANALOG_L23 (RW) : {joystick_l_analog_3[15:0], joystick_l_analog_2[15:0]}
//   0x068 JOY_ANALOG_R01 (RW) : {joystick_r_analog_1[15:0], joystick_r_analog_0[15:0]}
//   0x06C JOY_ANALOG_R23 (RW) : {joystick_r_analog_3[15:0], joystick_r_analog_2[15:0]}
//   0x070 SPINNER_01     (RW) : W: bit15 updates spinner_0 ({toggle, [7:0]}),
//                                  bit31 updates spinner_1 ({toggle, [23:16]})
//                               R: {7'd0, spinner_1[8:0], 7'd0, spinner_0[8:0]}
//   0x074 SPINNER_23     (RW) : W: bit15 updates spinner_2, bit31 updates spinner_3
//                               R: {7'd0, spinner_3[8:0], 7'd0, spinner_2[8:0]}
//   0x078 PADDLES        (RW) : {paddle_3[7:0], paddle_2[7:0], paddle_1[7:0], paddle_0[7:0]}
//   0x07C LIGHTGUN_XY    (RW) : {lightgun_y[15:0], lightgun_x[15:0]}
//   0x080 LIGHTGUN_TRIG  (RW) : [3:0]=lightgun_trig[3:0]
//   0x084 RUMBLE         (RO) : [3:0]=rumble[3:0] (core -> PS feedback)
//   0x088 UART_DATA      (RW) : W[7:0] pushes to PS->Core RX FIFO; R[7:0] pops Core->PS TX FIFO ([8]=valid)
//   0x08C UART_STATUS    (RO) : [6:0]=tx_count, [14:8]=rx_count, [16]=tx_full, [17]=rx_full
//   0x090 INFO_BK        (RW) : R: [0]=info_req_lat, [15:8]=info_code_lat, [16]=bk_dirty_lat, [17]=bk_save_ack
//                               W: [0]=1 clears info_req_lat, [1]=1 pulses bk_save_ack & clears bk_dirty_lat
//   0x200..0x3FF SD_BUFF (RW) : 512-byte dual-port sector buffer (128 x 32-bit words, byte-strobe aware)

module kv260_hps_io (
	input  wire        clk,
	input  wire        rst,

	// AXI4-Lite slave interface (12-bit byte address = 4 KB)
	input  wire [11:0] s_axi_awaddr,
	input  wire        s_axi_awvalid,
	output reg         s_axi_awready,
	input  wire [31:0] s_axi_wdata,
	input  wire [3:0]  s_axi_wstrb,
	input  wire        s_axi_wvalid,
	output reg         s_axi_wready,
	output reg  [1:0]  s_axi_bresp,
	output reg         s_axi_bvalid,
	input  wire        s_axi_bready,
	input  wire [11:0] s_axi_araddr,
	input  wire        s_axi_arvalid,
	output reg         s_axi_arready,
	output reg  [31:0] s_axi_rdata,
	output reg  [1:0]  s_axi_rresp,
	output reg         s_axi_rvalid,
	input  wire        s_axi_rready,

	// Status & standard controls (v1 compatible)
	output reg  [63:0] status,
	output reg  [31:0] joystick_0,
	output reg  [31:0] joystick_1,
	output reg  [31:0] joystick_2,
	output reg  [31:0] joystick_3,
	output reg  [10:0] ps2_key,
	output reg  [24:0] ps2_mouse,
	output reg         ps2_mouse_strobe,

	// ROM / asset ioctl streaming
	output reg         ioctl_download,
	output reg  [7:0]  ioctl_index,
	output reg  [26:0] ioctl_addr,
	output reg  [15:0] ioctl_dout,
	output reg         ioctl_wr,
	input  wire        ioctl_wait,

	// Multi-slot virtual block storage (VD=4) + 512-byte dual-port sector buffer
	output reg  [3:0]  img_mounted,
	output reg  [3:0]  img_readonly,
	output reg  [63:0] img_size,
	input  wire [31:0] sd_lba_0,
	input  wire [31:0] sd_lba_1,
	input  wire [31:0] sd_lba_2,
	input  wire [31:0] sd_lba_3,
	input  wire [3:0]  sd_rd,
	input  wire [3:0]  sd_wr,
	output reg  [3:0]  sd_ack,
	input  wire [8:0]  sd_buff_addr,
	input  wire [7:0]  sd_buff_din,
	input  wire        sd_buff_wr,
	output wire [7:0]  sd_buff_dout,

	// RTC & Unix timestamp
	output reg  [64:0] rtc,
	output reg  [32:0] timestamp,

	// Rich peripherals (dual analog, spinners, paddles, lightgun, rumble)
	output reg  [15:0] joystick_l_analog_0,
	output reg  [15:0] joystick_l_analog_1,
	output reg  [15:0] joystick_l_analog_2,
	output reg  [15:0] joystick_l_analog_3,
	output reg  [15:0] joystick_r_analog_0,
	output reg  [15:0] joystick_r_analog_1,
	output reg  [15:0] joystick_r_analog_2,
	output reg  [15:0] joystick_r_analog_3,
	output reg  [8:0]  spinner_0,
	output reg  [8:0]  spinner_1,
	output reg  [8:0]  spinner_2,
	output reg  [8:0]  spinner_3,
	output reg  [7:0]  paddle_0,
	output reg  [7:0]  paddle_1,
	output reg  [7:0]  paddle_2,
	output reg  [7:0]  paddle_3,
	output reg  [15:0] lightgun_x,
	output reg  [15:0] lightgun_y,
	output reg  [3:0]  lightgun_trig,
	input  wire [3:0]  rumble,

	// UART / Serial / MIDI 64-byte TX & RX FIFOs
	input  wire [7:0]  uart_tx_data,
	input  wire        uart_tx_valid,
	output wire        uart_tx_ready,
	output wire [7:0]  uart_rx_data,
	output wire        uart_rx_valid,
	input  wire        uart_rx_ready,

	// Core info toast & Backup RAM dirty/autosave handshake
	input  wire        info_req,
	input  wire [7:0]  info_code,
	input  wire        bk_dirty,
	output reg         bk_save_ack
);

	// -------------------------------------------------------------------------
	// AXI4-Lite write channel holding registers
	// -------------------------------------------------------------------------
	reg        aw_hold, w_hold;
	reg [11:0] awaddr_r;
	reg [31:0] wdata_r;
	reg [3:0]  wstrb_r;

	wire wr_fire = (aw_hold || (s_axi_awvalid && s_axi_awready)) &&
	               (w_hold  || (s_axi_wvalid  && s_axi_wready)) &&
	               !s_axi_bvalid;
	wire [11:0] wr_addr = aw_hold ? awaddr_r : s_axi_awaddr;
	wire [31:0] wr_data = w_hold  ? wdata_r  : s_axi_wdata;
	wire [3:0]  wr_strb = w_hold  ? wstrb_r  : s_axi_wstrb;

	wire rd_fire = s_axi_arvalid && !s_axi_rvalid;

	// -------------------------------------------------------------------------
	// 512-byte dual-port sector buffer (4 byte-lanes x 128 words = 512 bytes)
	// -------------------------------------------------------------------------
	reg [7:0] sd_buff_b0 [0:127];
	reg [7:0] sd_buff_b1 [0:127];
	reg [7:0] sd_buff_b2 [0:127];
	reg [7:0] sd_buff_b3 [0:127];

	wire [6:0] core_word_idx = sd_buff_addr[8:2];
	wire [1:0] core_byte_sel = sd_buff_addr[1:0];

	assign sd_buff_dout = (core_byte_sel == 2'd0) ? sd_buff_b0[core_word_idx] :
	                      (core_byte_sel == 2'd1) ? sd_buff_b1[core_word_idx] :
	                      (core_byte_sel == 2'd2) ? sd_buff_b2[core_word_idx] :
	                                                sd_buff_b3[core_word_idx];

	wire axi_wr_sdbuff = wr_fire && (wr_addr[11:9] == 3'b001); // 0x200..0x3FF
	wire axi_rd_sdbuff = rd_fire && (s_axi_araddr[11:9] == 3'b001);
	wire [6:0] axi_wr_word = wr_addr[8:2];
	wire [6:0] axi_rd_word = s_axi_araddr[8:2];

	// -------------------------------------------------------------------------
	// 64-byte UART TX (Core -> PS) and RX (PS -> Core) FIFOs
	// -------------------------------------------------------------------------
	reg [7:0] tx_fifo [0:63];
	reg [5:0] tx_wr_ptr, tx_rd_ptr;
	reg [6:0] tx_count;

	reg [7:0] rx_fifo [0:63];
	reg [5:0] rx_wr_ptr, rx_rd_ptr;
	reg [6:0] rx_count;

	assign uart_tx_ready = (tx_count < 7'd64);
	assign uart_rx_valid = (rx_count > 7'd0);
	assign uart_rx_data  = rx_fifo[rx_rd_ptr];

	wire tx_push = uart_tx_valid && uart_tx_ready;
	wire tx_pop  = rd_fire && (s_axi_araddr[11:0] == 12'h088) && (tx_count > 7'd0);
	wire rx_push = wr_fire && (wr_addr[11:0] == 12'h088) && (rx_count < 7'd64);
	wire rx_pop  = uart_rx_valid && uart_rx_ready;

	// -------------------------------------------------------------------------
	// Latched core info toast & backup RAM dirty flags
	// -------------------------------------------------------------------------
	reg       info_req_lat;
	reg [7:0] info_code_lat;
	reg       bk_dirty_lat;

	integer i;

	always @(posedge clk) begin
		if (rst) begin
			s_axi_awready       <= 1'b0;
			s_axi_wready        <= 1'b0;
			s_axi_bresp         <= 2'b00;
			s_axi_bvalid        <= 1'b0;
			s_axi_arready       <= 1'b0;
			s_axi_rdata         <= 32'd0;
			s_axi_rresp         <= 2'b00;
			s_axi_rvalid        <= 1'b0;
			aw_hold             <= 1'b0;
			w_hold              <= 1'b0;
			awaddr_r            <= 12'd0;
			wdata_r             <= 32'd0;
			wstrb_r             <= 4'd0;

			status              <= 64'd0;
			joystick_0          <= 32'd0;
			joystick_1          <= 32'd0;
			joystick_2          <= 32'd0;
			joystick_3          <= 32'd0;
			ps2_key             <= 11'd0;
			ps2_mouse           <= 25'd0;
			ps2_mouse_strobe    <= 1'b0;

			ioctl_download      <= 1'b0;
			ioctl_index         <= 8'd0;
			ioctl_addr          <= 27'd0;
			ioctl_dout          <= 16'd0;
			ioctl_wr            <= 1'b0;

			img_mounted         <= 4'd0;
			img_readonly        <= 4'd0;
			img_size            <= 64'd0;
			sd_ack              <= 4'd0;

			rtc                 <= 65'd0;
			timestamp           <= 33'd0;

			joystick_l_analog_0 <= 16'd0;
			joystick_l_analog_1 <= 16'd0;
			joystick_l_analog_2 <= 16'd0;
			joystick_l_analog_3 <= 16'd0;
			joystick_r_analog_0 <= 16'd0;
			joystick_r_analog_1 <= 16'd0;
			joystick_r_analog_2 <= 16'd0;
			joystick_r_analog_3 <= 16'd0;
			spinner_0           <= 9'd0;
			spinner_1           <= 9'd0;
			spinner_2           <= 9'd0;
			spinner_3           <= 9'd0;
			paddle_0            <= 8'd0;
			paddle_1            <= 8'd0;
			paddle_2            <= 8'd0;
			paddle_3            <= 8'd0;
			lightgun_x          <= 16'd0;
			lightgun_y          <= 16'd0;
			lightgun_trig       <= 4'd0;

			tx_wr_ptr           <= 6'd0;
			tx_rd_ptr           <= 6'd0;
			tx_count            <= 7'd0;
			rx_wr_ptr           <= 6'd0;
			rx_rd_ptr           <= 6'd0;
			rx_count            <= 7'd0;

			info_req_lat        <= 1'b0;
			info_code_lat       <= 8'd0;
			bk_dirty_lat        <= 1'b0;
			bk_save_ack         <= 1'b0;

			for (i = 0; i < 128; i = i + 1) begin
				sd_buff_b0[i] <= 8'd0;
				sd_buff_b1[i] <= 8'd0;
				sd_buff_b2[i] <= 8'd0;
				sd_buff_b3[i] <= 8'd0;
			end
		end else begin
			// Default single-cycle strobes
			s_axi_awready    <= 1'b0;
			s_axi_wready     <= 1'b0;
			s_axi_arready    <= 1'b0;
			ps2_mouse_strobe <= 1'b0;
			ioctl_wr         <= 1'b0;
			img_mounted      <= 4'd0;
			bk_save_ack      <= 1'b0;

			if (ioctl_wr) ioctl_addr <= ioctl_addr + 27'd2;

			// Latch core info_req / bk_dirty pulses
			if (info_req) begin
				info_req_lat  <= 1'b1;
				info_code_lat <= info_code;
			end
			if (bk_dirty) begin
				bk_dirty_lat <= 1'b1;
			end

			// Core-side 8-bit write to 512-byte sector buffer
			if (sd_buff_wr) begin
				case (core_byte_sel)
					2'd0: sd_buff_b0[core_word_idx] <= sd_buff_din;
					2'd1: sd_buff_b1[core_word_idx] <= sd_buff_din;
					2'd2: sd_buff_b2[core_word_idx] <= sd_buff_din;
					2'd3: sd_buff_b3[core_word_idx] <= sd_buff_din;
				endcase
			end

			// UART TX FIFO (Core -> PS)
			if (tx_push) begin
				tx_fifo[tx_wr_ptr] <= uart_tx_data;
				tx_wr_ptr          <= tx_wr_ptr + 6'd1;
			end
			if (tx_pop) begin
				tx_rd_ptr <= tx_rd_ptr + 6'd1;
			end
			case ({tx_push, tx_pop})
				2'b10: tx_count <= tx_count + 7'd1;
				2'b01: tx_count <= tx_count - 7'd1;
				default: ;
			endcase

			// UART RX FIFO (PS -> Core)
			if (rx_push) begin
				rx_fifo[rx_wr_ptr] <= wr_data[7:0];
				rx_wr_ptr          <= rx_wr_ptr + 6'd1;
			end
			if (rx_pop) begin
				rx_rd_ptr <= rx_rd_ptr + 6'd1;
			end
			case ({rx_push, rx_pop})
				2'b10: rx_count <= rx_count + 7'd1;
				2'b01: rx_count <= rx_count - 7'd1;
				default: ;
			endcase

			// AXI4-Lite write channel capture
			if (!aw_hold && s_axi_awvalid && !s_axi_bvalid) begin
				s_axi_awready <= 1'b1;
				aw_hold       <= 1'b1;
				awaddr_r      <= s_axi_awaddr;
			end
			if (!w_hold && s_axi_wvalid && !s_axi_bvalid) begin
				s_axi_wready <= 1'b1;
				w_hold       <= 1'b1;
				wdata_r      <= s_axi_wdata;
				wstrb_r      <= s_axi_wstrb;
			end

			if (wr_fire) begin
				aw_hold      <= 1'b0;
				w_hold       <= 1'b0;
				s_axi_bvalid <= 1'b1;
				s_axi_bresp  <= 2'b00;

				if (axi_wr_sdbuff) begin
					if (wr_strb[0]) sd_buff_b0[axi_wr_word] <= wr_data[7:0];
					if (wr_strb[1]) sd_buff_b1[axi_wr_word] <= wr_data[15:8];
					if (wr_strb[2]) sd_buff_b2[axi_wr_word] <= wr_data[23:16];
					if (wr_strb[3]) sd_buff_b3[axi_wr_word] <= wr_data[31:24];
				end else begin
					case (wr_addr[11:0])
						12'h000: status[31:0]  <= wr_data;
						12'h004: status[63:32] <= wr_data;
						12'h008: joystick_0    <= wr_data;
						12'h00C: joystick_1    <= wr_data;
						12'h010: joystick_2    <= wr_data;
						12'h014: joystick_3    <= wr_data;
						12'h018: ps2_key       <= {~ps2_key[10], wr_data[9:0]};
						12'h01C: begin
							ps2_mouse        <= wr_data[24:0];
							ps2_mouse_strobe <= 1'b1;
						end
						12'h020: begin
							ioctl_download <= wr_data[0];
							ioctl_index    <= wr_data[15:8];
						end
						12'h024: ioctl_addr    <= wr_data[26:0];
						12'h028: begin
							ioctl_dout <= wr_data[15:0];
							ioctl_wr   <= 1'b1;
						end
						12'h038: sd_ack        <= wr_data[3:0];
						12'h048: img_size[31:0]  <= wr_data;
						12'h04C: img_size[63:32] <= wr_data;
						12'h050: begin
							img_mounted  <= wr_data[3:0];
							img_readonly <= wr_data[7:4];
						end
						12'h054: rtc[31:0] <= wr_data;
						12'h058: begin
							rtc[63:32] <= wr_data;
							rtc[64]    <= ~rtc[64];
						end
						12'h05C: begin
							timestamp[31:0] <= wr_data;
							timestamp[32]   <= ~timestamp[32];
						end
						12'h060: begin
							joystick_l_analog_0 <= wr_data[15:0];
							joystick_l_analog_1 <= wr_data[31:16];
						end
						12'h064: begin
							joystick_l_analog_2 <= wr_data[15:0];
							joystick_l_analog_3 <= wr_data[31:16];
						end
						12'h068: begin
							joystick_r_analog_0 <= wr_data[15:0];
							joystick_r_analog_1 <= wr_data[31:16];
						end
						12'h06C: begin
							joystick_r_analog_2 <= wr_data[15:0];
							joystick_r_analog_3 <= wr_data[31:16];
						end
						12'h070: begin
							if (wr_data[15]) spinner_0 <= {~spinner_0[8], wr_data[7:0]};
							if (wr_data[31]) spinner_1 <= {~spinner_1[8], wr_data[23:16]};
						end
						12'h074: begin
							if (wr_data[15]) spinner_2 <= {~spinner_2[8], wr_data[7:0]};
							if (wr_data[31]) spinner_3 <= {~spinner_3[8], wr_data[23:16]};
						end
						12'h078: begin
							paddle_0 <= wr_data[7:0];
							paddle_1 <= wr_data[15:8];
							paddle_2 <= wr_data[23:16];
							paddle_3 <= wr_data[31:24];
						end
						12'h07C: begin
							lightgun_x <= wr_data[15:0];
							lightgun_y <= wr_data[31:16];
						end
						12'h080: lightgun_trig <= wr_data[3:0];
						12'h088: ; // Handled by rx_push above
						12'h090: begin
							if (wr_data[0]) info_req_lat <= 1'b0;
							if (wr_data[1]) begin
								bk_save_ack  <= 1'b1;
								bk_dirty_lat <= 1'b0;
							end
						end
						default: ;
					endcase
				end
			end else if (s_axi_bvalid && s_axi_bready) begin
				s_axi_bvalid <= 1'b0;
			end

			// AXI4-Lite read channel
			if (rd_fire) begin
				s_axi_arready <= 1'b1;
				s_axi_rvalid  <= 1'b1;
				s_axi_rresp   <= 2'b00;

				if (axi_rd_sdbuff) begin
					s_axi_rdata <= {sd_buff_b3[axi_rd_word], sd_buff_b2[axi_rd_word],
					                sd_buff_b1[axi_rd_word], sd_buff_b0[axi_rd_word]};
				end else begin
					case (s_axi_araddr[11:0])
						12'h000: s_axi_rdata <= status[31:0];
						12'h004: s_axi_rdata <= status[63:32];
						12'h008: s_axi_rdata <= joystick_0;
						12'h00C: s_axi_rdata <= joystick_1;
						12'h010: s_axi_rdata <= joystick_2;
						12'h014: s_axi_rdata <= joystick_3;
						12'h018: s_axi_rdata <= {21'd0, ps2_key};
						12'h01C: s_axi_rdata <= {7'd0, ps2_mouse};
						12'h020: s_axi_rdata <= {16'd0, ioctl_index, 7'd0, ioctl_download};
						12'h024: s_axi_rdata <= {5'd0, ioctl_addr};
						12'h02C: s_axi_rdata <= {31'd0, ioctl_wait};
						12'h030: s_axi_rdata <= sd_lba_0;
						12'h034: s_axi_rdata <= {12'd0, img_readonly, sd_ack, sd_wr, sd_rd,
						                         1'b0, sd_ack[0], sd_wr[0], sd_rd[0]};
						12'h038: s_axi_rdata <= {28'd0, sd_ack};
						12'h03C: s_axi_rdata <= sd_lba_1;
						12'h040: s_axi_rdata <= sd_lba_2;
						12'h044: s_axi_rdata <= sd_lba_3;
						12'h048: s_axi_rdata <= img_size[31:0];
						12'h04C: s_axi_rdata <= img_size[63:32];
						12'h050: s_axi_rdata <= {24'd0, img_readonly, 4'd0};
						12'h054: s_axi_rdata <= rtc[31:0];
						12'h058: s_axi_rdata <= rtc[63:32];
						12'h05C: s_axi_rdata <= timestamp[31:0];
						12'h060: s_axi_rdata <= {joystick_l_analog_1, joystick_l_analog_0};
						12'h064: s_axi_rdata <= {joystick_l_analog_3, joystick_l_analog_2};
						12'h068: s_axi_rdata <= {joystick_r_analog_1, joystick_r_analog_0};
						12'h06C: s_axi_rdata <= {joystick_r_analog_3, joystick_r_analog_2};
						12'h070: s_axi_rdata <= {7'd0, spinner_1, 7'd0, spinner_0};
						12'h074: s_axi_rdata <= {7'd0, spinner_3, 7'd0, spinner_2};
						12'h078: s_axi_rdata <= {paddle_3, paddle_2, paddle_1, paddle_0};
						12'h07C: s_axi_rdata <= {lightgun_y, lightgun_x};
						12'h080: s_axi_rdata <= {28'd0, lightgun_trig};
						12'h084: s_axi_rdata <= {28'd0, rumble};
						12'h088: s_axi_rdata <= (tx_count > 7'd0)
						                        ? {23'd0, 1'b1, tx_fifo[tx_rd_ptr]}
						                        : 32'd0;
						12'h08C: s_axi_rdata <= {14'd0, (rx_count == 7'd64), (tx_count == 7'd64),
						                         1'b0, rx_count, 1'b0, tx_count};
						12'h090: s_axi_rdata <= {14'd0, bk_save_ack, bk_dirty_lat,
						                         info_code_lat, 7'd0, info_req_lat};
						default: s_axi_rdata <= 32'd0;
					endcase
				end
			end else if (s_axi_rvalid && s_axi_rready) begin
				s_axi_rvalid <= 1'b0;
			end
		end
	end
endmodule

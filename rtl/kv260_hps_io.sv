`timescale 1ns / 1ps
// kv260_hps_io.sv - Reusable MiSTer hps_io v2 equivalent over AXI4-Lite for KV260 PL cores.
//
// Clocking (CDC-clean): Clock this module on core clk_sys behind a Vivado
// axi_clock_converter on S_AXI so all strobes (ioctl_wr, img_mounted, ps2_mouse_strobe,
// bk_save_ack, info_req, bk_dirty) are 100% synchronous to the core.
//
// Register map (byte offsets, decoded on [11:2], 4 KB AXI4-Lite window):
//   0x000 STATUS_LO      (RW) : status[31:0] (wstrb-aware)
//   0x004 STATUS_HI      (RW) : status[63:32] (wstrb-aware)
//   0x008 JOY0           (RW) : 32-bit Player 1 joystick bitmask (wstrb-aware)
//   0x00C JOY1           (RW) : 32-bit Player 2 joystick bitmask (wstrb-aware)
//   0x010 JOY2           (RW) : 32-bit Player 3 joystick bitmask (wstrb-aware)
//   0x014 JOY3           (RW) : 32-bit Player 4 joystick bitmask (wstrb-aware)
//   0x018 PS2_KEY        (RW) : [10:0] {toggle, extended, pressed, scancode[7:0]}
//   0x01C MOUSE          (RW) : [24:0] {buttons[2:0], dy[7:0], dx[7:0], flags}, pulses strobe
//   0x020 IOCTL_CTRL     (RW) : [0]=ioctl_download, [1]=ioctl_wide (0=8b/+1, 1=16b/+2), [15:8]=ioctl_index
//   0x024 IOCTL_ADDR     (RW) : [26:0] ioctl_addr (auto-inc by ioctl_wide?2:1 on IOCTL_DATA write)
//   0x028 IOCTL_DATA     (WO) : [15:0] ioctl_dout, toggles ioctl_wr_tog (4-phase CDC) & pulses ioctl_wr
//   0x02C IOCTL_WAIT     (RO) : [0]=ioctl_wait (core backpressure), [1]=ioctl_busy (CDC in-flight)
//   0x030 SD_LBA_0       (RO) : [31:0] slot 0 core-requested sd_lba
//   0x034 SD_STATUS      (RO) : [0]=sd_rd[0], [1]=sd_wr[0], [2]=sd_ack[0],
//                               [7:4]=sd_rd[3:0], [11:8]=sd_wr[3:0],
//                               [15:12]=sd_ack[3:0], [19:16]=img_readonly[3:0]
//   0x038 SD_ACK         (RW) : [3:0]=sd_ack[3:0], [4]=1 triggers 512B canonical MiSTer stream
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
//   0x070 SPINNER_01     (RW) : W: bit15 updates spinner_0, bit31 updates spinner_1
//   0x074 SPINNER_23     (RW) : W: bit15 updates spinner_2, bit31 updates spinner_3
//   0x078 PADDLES        (RW) : {paddle_3[7:0], paddle_2[7:0], paddle_1[7:0], paddle_0[7:0]}
//   0x07C LIGHTGUN_XY    (RW) : {lightgun_y[15:0], lightgun_x[15:0]}
//   0x080 LIGHTGUN_TRIG  (RW) : [3:0]=lightgun_trig[3:0]
//   0x084 RUMBLE         (RO) : [3:0]=rumble[3:0] (core -> PS feedback)
//   0x088 UART_DATA      (RW) : W[7:0] pushes PS->Core RX FIFO; R[7:0] pops Core->PS TX FIFO ([8]=valid)
//   0x08C UART_STATUS    (RO) : [6:0]=tx_count, [14:8]=rx_count, [16]=tx_full, [17]=rx_full, [18]=rx_overrun
//   0x090 INFO_BK        (RW) : R: [0]=info_req_lat, [15:8]=info_code_lat, [16]=bk_dirty_lat, [17]=bk_save_ack_lat
//                               W: [0]=1 clears info_req_lat, [1]=1 pulses bk_save_ack & sets bk_save_ack_lat & clears bk_dirty_lat,
//                                  [2]=1 clears rx_overrun, [3]=1 clears bk_save_ack_lat
//   0x094 EXT_CTRL       (RW) : W: [0]=ext_enable, [1]=ext_fpga
//                               R: [0]=ext_enable, [1]=ext_fpga, [2]=ext_busy (4-phase CDC), [3]=ext_dout_en
//   0x098 EXT_DATA       (RW) : W: [15:0]=ext_din & toggles ext_strobe_tog (4-phase CDC)
//                               R: [15:0]=ext_dout (latched from core EXT_BUS[15:0])
//   0x200..0x3FF SD_BUFF (RW) : 512-byte sector buffer (128 x 32-bit words, LUTRAM, byte-strobe aware)

module kv260_hps_io #(
	parameter bit WIDE = 1'b1 // 1 = 16-bit ioctl (+2 addr stride), 0 = 8-bit ioctl (+1 addr stride)
) (
	input  wire        clk,
	input  wire        rst,

	// AXI4-Lite slave interface (12-bit byte address = 4 KB)
	/* verilator lint_off UNUSEDSIGNAL */
	input  wire [11:0] s_axi_awaddr,
	/* verilator lint_on UNUSEDSIGNAL */
	input  wire        s_axi_awvalid,
	output reg         s_axi_awready,
	input  wire [31:0] s_axi_wdata,
	input  wire [3:0]  s_axi_wstrb,
	input  wire        s_axi_wvalid,
	output reg         s_axi_wready,
	output reg  [1:0]  s_axi_bresp,
	output reg         s_axi_bvalid,
	input  wire        s_axi_bready,
	/* verilator lint_off UNUSEDSIGNAL */
	input  wire [11:0] s_axi_araddr,
	/* verilator lint_on UNUSEDSIGNAL */
	input  wire        s_axi_arvalid,
	output wire        s_axi_arready,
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

	// ROM / asset ioctl streaming (4-phase toggle/ack CDC)
	output reg         ioctl_download,
	output reg  [7:0]  ioctl_index,
	output reg  [26:0] ioctl_addr,
	output reg  [15:0] ioctl_dout,
	output reg         ioctl_wr,
	output reg         ioctl_wr_tog,
	input  wire        ioctl_wr_ack,
	input  wire        ioctl_wait,

	// Multi-slot virtual block storage (VD=4) + 512-byte sector buffer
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
	// Canonical MiSTer hps_io master-driven sector stream outputs (optional)
	output reg  [8:0]  sd_buff_addr_out,
	output reg         sd_buff_wr_out,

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
	output reg         bk_save_ack,

	// MiSTer 36-bit EXT_BUS 4-phase CDC bridge (CD-ROM / hps_ext commands)
	output reg         ext_enable,
	output reg         ext_fpga,
	output reg  [15:0] ext_din,
	output reg         ext_strobe_tog,
	input  wire        ext_strobe_ack = 1'b0,
	input  wire [15:0] ext_dout       = 16'd0,
	input  wire        ext_dout_en    = 1'b0
);

	function automatic [31:0] apply_wstrb(input [31:0] cur_v, input [31:0] new_v, input [3:0] strb);
		begin
			apply_wstrb[7:0]   = strb[0] ? new_v[7:0]   : cur_v[7:0];
			apply_wstrb[15:8]  = strb[1] ? new_v[15:8]  : cur_v[15:8];
			apply_wstrb[23:16] = strb[2] ? new_v[23:16] : cur_v[23:16];
			apply_wstrb[31:24] = strb[3] ? new_v[31:24] : cur_v[31:24];
		end
	endfunction

	// -------------------------------------------------------------------------
	// AXI4-Lite write & read channel control (ARM AMBA A3.3.1 compliant)
	// -------------------------------------------------------------------------
	reg       aw_hold, w_hold;
	reg [9:0] awaddr_r; // word address [11:2]
	reg [31:0] wdata_r;
	reg [3:0]  wstrb_r;

	wire [9:0]  wr_word = aw_hold ? awaddr_r : s_axi_awaddr[11:2];
	wire [31:0] wr_data = w_hold  ? wdata_r  : s_axi_wdata;
	wire [3:0]  wr_strb = w_hold  ? wstrb_r  : s_axi_wstrb;

	// 2-FF CDC sync back from core clk_sys for ioctl_wr_ack, ioctl_wait, and ext_strobe_ack
	(* ASYNC_REG = "TRUE" *) reg ioctl_ack_s0, ioctl_ack_s1;
	(* ASYNC_REG = "TRUE" *) reg ioctl_wait_s0, ioctl_wait_s1;
	(* ASYNC_REG = "TRUE" *) reg ext_ack_s0, ext_ack_s1;
	reg        ioctl_wide;
	reg [26:0] ioctl_addr_next;
	reg [3:0]  img_mount_cnt;
	reg [3:0]  img_mount_val;

	always @(posedge clk) begin
		if (rst) begin
			ioctl_ack_s0  <= 1'b0;
			ioctl_ack_s1  <= 1'b0;
			ioctl_wait_s0 <= 1'b0;
			ioctl_wait_s1 <= 1'b0;
			ext_ack_s0    <= 1'b0;
			ext_ack_s1    <= 1'b0;
		end else begin
			ioctl_ack_s0  <= ioctl_wr_ack;
			ioctl_ack_s1  <= ioctl_ack_s0;
			ioctl_wait_s0 <= ioctl_wait;
			ioctl_wait_s1 <= ioctl_wait_s0;
			ext_ack_s0    <= ext_strobe_ack;
			ext_ack_s1    <= ext_ack_s0;
		end
	end
	wire ioctl_busy = (ioctl_wr_tog != ioctl_ack_s1);
	wire ext_busy   = (ext_strobe_tog != ext_ack_s1);

	// Stall IOCTL_DATA (0x028 -> word 10'h00A) write while core asserts ioctl_wait
	wire wr_stall = (wr_word == 10'h00A) && ioctl_wait_s1;
	wire wr_fire  = (aw_hold || (s_axi_awvalid && s_axi_awready)) &&
	                (w_hold  || (s_axi_wvalid  && s_axi_wready)) &&
	                !s_axi_bvalid && !wr_stall;

	// Strict A3.3.1 read handshake: s_axi_arready never depends on s_axi_arvalid;
	// s_axi_rvalid & tx_pop fire strictly on (s_axi_arvalid && s_axi_arready).
	assign s_axi_arready = !s_axi_rvalid;
	wire rd_fire         = s_axi_arvalid && s_axi_arready;
	wire [9:0] rd_word   = s_axi_araddr[11:2];

	// -------------------------------------------------------------------------
	// 512-byte sector buffer (4 x 128B LUTRAM, single muxed write port, NO reset loop)
	// -------------------------------------------------------------------------
	(* ram_style = "distributed" *) reg [7:0] sd_buff_b0 [0:127];
	(* ram_style = "distributed" *) reg [7:0] sd_buff_b1 [0:127];
	(* ram_style = "distributed" *) reg [7:0] sd_buff_b2 [0:127];
	(* ram_style = "distributed" *) reg [7:0] sd_buff_b3 [0:127];

	reg        sd_stream_active;
	wire [8:0] eff_core_addr = sd_stream_active ? sd_buff_addr_out : sd_buff_addr;
	wire [6:0] core_word_idx = eff_core_addr[8:2];
	wire [1:0] core_byte_sel = eff_core_addr[1:0];

	assign sd_buff_dout = (core_byte_sel == 2'd0) ? sd_buff_b0[core_word_idx] :
	                      (core_byte_sel == 2'd1) ? sd_buff_b1[core_word_idx] :
	                      (core_byte_sel == 2'd2) ? sd_buff_b2[core_word_idx] :
	                                                sd_buff_b3[core_word_idx];

	wire axi_wr_sdbuff = wr_fire && (wr_word[9:7] == 3'b001); // 0x200..0x3FF
	wire axi_rd_sdbuff = rd_fire && (rd_word[9:7] == 3'b001);
	wire [6:0] axi_wr_word = wr_word[6:0];
	wire [6:0] axi_rd_word = rd_word[6:0];

	// Single muxed write port per byte lane -> clean LUTRAM inference
	wire       sdb_we0 = (axi_wr_sdbuff && wr_strb[0]) || (sd_buff_wr && (sd_buff_addr[1:0] == 2'd0));
	wire       sdb_we1 = (axi_wr_sdbuff && wr_strb[1]) || (sd_buff_wr && (sd_buff_addr[1:0] == 2'd1));
	wire       sdb_we2 = (axi_wr_sdbuff && wr_strb[2]) || (sd_buff_wr && (sd_buff_addr[1:0] == 2'd2));
	wire       sdb_we3 = (axi_wr_sdbuff && wr_strb[3]) || (sd_buff_wr && (sd_buff_addr[1:0] == 2'd3));
	wire [6:0] sdb_wa0 = (axi_wr_sdbuff && wr_strb[0]) ? axi_wr_word : sd_buff_addr[8:2];
	wire [6:0] sdb_wa1 = (axi_wr_sdbuff && wr_strb[1]) ? axi_wr_word : sd_buff_addr[8:2];
	wire [6:0] sdb_wa2 = (axi_wr_sdbuff && wr_strb[2]) ? axi_wr_word : sd_buff_addr[8:2];
	wire [6:0] sdb_wa3 = (axi_wr_sdbuff && wr_strb[3]) ? axi_wr_word : sd_buff_addr[8:2];
	wire [7:0] sdb_wd0 = (axi_wr_sdbuff && wr_strb[0]) ? wr_data[7:0]   : sd_buff_din;
	wire [7:0] sdb_wd1 = (axi_wr_sdbuff && wr_strb[1]) ? wr_data[15:8]  : sd_buff_din;
	wire [7:0] sdb_wd2 = (axi_wr_sdbuff && wr_strb[2]) ? wr_data[23:16] : sd_buff_din;
	wire [7:0] sdb_wd3 = (axi_wr_sdbuff && wr_strb[3]) ? wr_data[31:24] : sd_buff_din;

	always @(posedge clk) begin
		if (sdb_we0) sd_buff_b0[sdb_wa0] <= sdb_wd0;
		if (sdb_we1) sd_buff_b1[sdb_wa1] <= sdb_wd1;
		if (sdb_we2) sd_buff_b2[sdb_wa2] <= sdb_wd2;
		if (sdb_we3) sd_buff_b3[sdb_wa3] <= sdb_wd3;
	end

	// -------------------------------------------------------------------------
	// 64-byte UART TX (Core -> PS) and RX (PS -> Core) FIFOs (LUTRAM)
	// -------------------------------------------------------------------------
	(* ram_style = "distributed" *) reg [7:0] tx_fifo [0:63];
	reg [5:0] tx_wr_ptr, tx_rd_ptr;
	reg [6:0] tx_count;

	(* ram_style = "distributed" *) reg [7:0] rx_fifo [0:63];
	reg [5:0] rx_wr_ptr, rx_rd_ptr;
	reg [6:0] rx_count;
	reg       rx_overrun;

	assign uart_tx_ready = (tx_count < 7'd64);
	assign uart_rx_valid = (rx_count > 7'd0);
	assign uart_rx_data  = rx_fifo[rx_rd_ptr];

	wire tx_push = uart_tx_valid && uart_tx_ready;
	wire tx_pop  = rd_fire && (rd_word == 10'h022) && (tx_count > 7'd0); // 0x088
	wire rx_wr_req = wr_fire && (wr_word == 10'h022) && wr_strb[0];
	wire rx_push = rx_wr_req && (rx_count < 7'd64);
	wire rx_pop  = uart_rx_valid && uart_rx_ready;

	// -------------------------------------------------------------------------
	// Latched core info toast & backup RAM dirty/ack flags
	// -------------------------------------------------------------------------
	reg       info_req_lat;
	reg [7:0] info_code_lat;
	reg       bk_dirty_lat;
	reg       bk_save_ack_lat;

	wire [26:0] ioctl_stride = ioctl_wide ? 27'd2 : 27'd1;

	always @(posedge clk) begin
		if (rst) begin
			s_axi_awready       <= 1'b0;
			s_axi_wready        <= 1'b0;
			s_axi_bresp         <= 2'b00;
			s_axi_bvalid        <= 1'b0;
			s_axi_rdata         <= 32'd0;
			s_axi_rresp         <= 2'b00;
			s_axi_rvalid        <= 1'b0;
			aw_hold             <= 1'b0;
			w_hold              <= 1'b0;
			awaddr_r            <= 10'd0;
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
			ioctl_wide          <= (WIDE != 0) ? 1'b1 : 1'b0;
			ioctl_index         <= 8'd0;
			ioctl_addr          <= 27'd0;
			ioctl_addr_next     <= 27'd0;
			ioctl_dout          <= 16'd0;
			ioctl_wr            <= 1'b0;
			ioctl_wr_tog        <= 1'b0;

			img_mounted         <= 4'd0;
			img_mount_cnt       <= 4'd0;
			img_mount_val       <= 4'd0;
			img_readonly        <= 4'd0;
			img_size            <= 64'd0;
			sd_ack              <= 4'd0;
			sd_stream_active    <= 1'b0;
			sd_buff_addr_out    <= 9'd0;
			sd_buff_wr_out      <= 1'b0;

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
			rx_overrun          <= 1'b0;

			info_req_lat        <= 1'b0;
			info_code_lat       <= 8'd0;
			bk_dirty_lat        <= 1'b0;
			bk_save_ack         <= 1'b0;
			bk_save_ack_lat     <= 1'b0;
			ext_enable          <= 1'b0;
			ext_fpga            <= 1'b0;
			ext_din             <= 16'd0;
			ext_strobe_tog      <= 1'b0;
		end else begin
			s_axi_awready    <= 1'b0;
			s_axi_wready     <= 1'b0;
			ps2_mouse_strobe <= 1'b0;
			ioctl_wr         <= 1'b0;
			if (img_mount_cnt != 4'd0) begin
				img_mount_cnt <= img_mount_cnt - 4'd1;
				img_mounted   <= img_mount_val;
			end else begin
				img_mounted   <= 4'd0;
			end
			bk_save_ack      <= 1'b0;

			// ioctl_addr stays latched static during 4-phase CDC; ioctl_addr_next advances on IOCTL_DATA write

			// Canonical MiSTer 512-byte sector stream engine
			if (sd_stream_active) begin
				sd_buff_wr_out <= 1'b1;
				if (sd_buff_wr_out) begin
					if (sd_buff_addr_out == 9'd511) begin
						sd_stream_active <= 1'b0;
						sd_buff_wr_out   <= 1'b0;
					end else begin
						sd_buff_addr_out <= sd_buff_addr_out + 9'd1;
					end
				end
			end else begin
				sd_buff_wr_out <= 1'b0;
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
			end else if (rx_wr_req && (rx_count == 7'd64)) begin
				rx_overrun <= 1'b1;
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
				awaddr_r      <= s_axi_awaddr[11:2];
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

				if (!axi_wr_sdbuff) begin
					case (wr_word)
						10'h000: status[31:0]  <= apply_wstrb(status[31:0],  wr_data, wr_strb);
						10'h001: status[63:32] <= apply_wstrb(status[63:32], wr_data, wr_strb);
						10'h002: joystick_0    <= apply_wstrb(joystick_0,    wr_data, wr_strb);
						10'h003: joystick_1    <= apply_wstrb(joystick_1,    wr_data, wr_strb);
						10'h004: joystick_2    <= apply_wstrb(joystick_2,    wr_data, wr_strb);
						10'h005: joystick_3    <= apply_wstrb(joystick_3,    wr_data, wr_strb);
						10'h006: begin // 0x018 PS2_KEY
							if (wr_strb[0] || wr_strb[1])
								ps2_key <= {~ps2_key[10], wr_data[9:0]};
						end
						10'h007: begin // 0x01C MOUSE
							ps2_mouse        <= wr_data[24:0];
							ps2_mouse_strobe <= 1'b1;
						end
						10'h008: begin // 0x020 IOCTL_CTRL
							if (wr_strb[0]) begin
								ioctl_download <= wr_data[0];
								ioctl_wide     <= wr_data[1];
							end
							if (wr_strb[1]) ioctl_index    <= wr_data[15:8];
						end
						10'h009: begin // 0x024 IOCTL_ADDR
							if (wr_strb[0]) ioctl_addr_next[7:0]   <= wr_data[7:0];
							if (wr_strb[1]) ioctl_addr_next[15:8]  <= wr_data[15:8];
							if (wr_strb[2]) ioctl_addr_next[23:16] <= wr_data[23:16];
							if (wr_strb[3]) ioctl_addr_next[26:24] <= wr_data[26:24];
							if (!ioctl_busy) begin
								if (wr_strb[0]) ioctl_addr[7:0]   <= wr_data[7:0];
								if (wr_strb[1]) ioctl_addr[15:8]  <= wr_data[15:8];
								if (wr_strb[2]) ioctl_addr[23:16] <= wr_data[23:16];
								if (wr_strb[3]) ioctl_addr[26:24] <= wr_data[26:24];
							end
						end
						10'h00A: begin // 0x028 IOCTL_DATA
							ioctl_addr      <= ioctl_addr_next;
							ioctl_addr_next <= ioctl_addr_next + ioctl_stride;
							if (wr_strb[0]) ioctl_dout[7:0]  <= wr_data[7:0];
							if (wr_strb[1]) ioctl_dout[15:8] <= wr_data[15:8];
							ioctl_wr        <= 1'b1;
							ioctl_wr_tog    <= ~ioctl_wr_tog;
						end
						10'h00E: begin // 0x038 SD_ACK
							if (wr_strb[0]) begin
								sd_ack <= wr_data[3:0];
								if (wr_data[4]) begin
									sd_stream_active <= 1'b1;
									sd_buff_addr_out <= 9'd0;
									sd_buff_wr_out   <= 1'b0;
								end
							end
						end
						10'h012: img_size[31:0]  <= apply_wstrb(img_size[31:0],  wr_data, wr_strb);
						10'h013: img_size[63:32] <= apply_wstrb(img_size[63:32], wr_data, wr_strb);
						10'h014: begin // 0x050 IMG_MOUNT
							if (wr_strb[0]) begin
								img_mounted   <= wr_data[3:0];
								img_mount_val <= wr_data[3:0];
								img_mount_cnt <= 4'd15; // 16-cycle stretch for safe CDC to slower core clk_sys
								img_readonly  <= wr_data[7:4];
							end
						end
						10'h015: rtc[31:0] <= apply_wstrb(rtc[31:0], wr_data, wr_strb);
						10'h016: begin // 0x058 RTC_HI
							rtc[63:32] <= apply_wstrb(rtc[63:32], wr_data, wr_strb);
							rtc[64]    <= ~rtc[64];
						end
						10'h017: begin // 0x05C TIMESTAMP
							timestamp[31:0] <= apply_wstrb(timestamp[31:0], wr_data, wr_strb);
							timestamp[32]   <= ~timestamp[32];
						end
						10'h018: begin // 0x060 JOY_ANALOG_L01
							if (wr_strb[0]) joystick_l_analog_0[7:0]  <= wr_data[7:0];
							if (wr_strb[1]) joystick_l_analog_0[15:8] <= wr_data[15:8];
							if (wr_strb[2]) joystick_l_analog_1[7:0]  <= wr_data[23:16];
							if (wr_strb[3]) joystick_l_analog_1[15:8] <= wr_data[31:24];
						end
						10'h019: begin // 0x064 JOY_ANALOG_L23
							if (wr_strb[0]) joystick_l_analog_2[7:0]  <= wr_data[7:0];
							if (wr_strb[1]) joystick_l_analog_2[15:8] <= wr_data[15:8];
							if (wr_strb[2]) joystick_l_analog_3[7:0]  <= wr_data[23:16];
							if (wr_strb[3]) joystick_l_analog_3[15:8] <= wr_data[31:24];
						end
						10'h01A: begin // 0x068 JOY_ANALOG_R01
							if (wr_strb[0]) joystick_r_analog_0[7:0]  <= wr_data[7:0];
							if (wr_strb[1]) joystick_r_analog_0[15:8] <= wr_data[15:8];
							if (wr_strb[2]) joystick_r_analog_1[7:0]  <= wr_data[23:16];
							if (wr_strb[3]) joystick_r_analog_1[15:8] <= wr_data[31:24];
						end
						10'h01B: begin // 0x06C JOY_ANALOG_R23
							if (wr_strb[0]) joystick_r_analog_2[7:0]  <= wr_data[7:0];
							if (wr_strb[1]) joystick_r_analog_2[15:8] <= wr_data[15:8];
							if (wr_strb[2]) joystick_r_analog_3[7:0]  <= wr_data[23:16];
							if (wr_strb[3]) joystick_r_analog_3[15:8] <= wr_data[31:24];
						end
						10'h01C: begin // 0x070 SPINNER_01
							if (wr_strb[1] && wr_data[15]) spinner_0 <= {~spinner_0[8], wr_data[7:0]};
							if (wr_strb[3] && wr_data[31]) spinner_1 <= {~spinner_1[8], wr_data[23:16]};
						end
						10'h01D: begin // 0x074 SPINNER_23
							if (wr_strb[1] && wr_data[15]) spinner_2 <= {~spinner_2[8], wr_data[7:0]};
							if (wr_strb[3] && wr_data[31]) spinner_3 <= {~spinner_3[8], wr_data[23:16]};
						end
						10'h01E: begin // 0x078 PADDLES
							if (wr_strb[0]) paddle_0 <= wr_data[7:0];
							if (wr_strb[1]) paddle_1 <= wr_data[15:8];
							if (wr_strb[2]) paddle_2 <= wr_data[23:16];
							if (wr_strb[3]) paddle_3 <= wr_data[31:24];
						end
						10'h01F: begin // 0x07C LIGHTGUN_XY
							if (wr_strb[0]) lightgun_x[7:0]  <= wr_data[7:0];
							if (wr_strb[1]) lightgun_x[15:8] <= wr_data[15:8];
							if (wr_strb[2]) lightgun_y[7:0]  <= wr_data[23:16];
							if (wr_strb[3]) lightgun_y[15:8] <= wr_data[31:24];
						end
						10'h020: begin // 0x080 LIGHTGUN_TRIG
							if (wr_strb[0]) lightgun_trig <= wr_data[3:0];
						end
						10'h022: ; // 0x088 UART_DATA handled by rx_push above
						10'h024: begin // 0x090 INFO_BK
							if (wr_strb[0]) begin
								if (wr_data[0]) info_req_lat    <= 1'b0;
								if (wr_data[1]) begin
									bk_save_ack     <= 1'b1;
									bk_save_ack_lat <= 1'b1;
									bk_dirty_lat    <= 1'b0;
								end
								if (wr_data[2]) rx_overrun      <= 1'b0;
								if (wr_data[3]) bk_save_ack_lat <= 1'b0;
							end
						end
						10'h025: begin // 0x094 EXT_CTRL
							if (wr_strb[0]) begin
								ext_enable <= wr_data[0];
								ext_fpga   <= wr_data[1];
							end
						end
						10'h026: begin // 0x098 EXT_DATA
							if (wr_strb[0]) ext_din[7:0]  <= wr_data[7:0];
							if (wr_strb[1]) ext_din[15:8] <= wr_data[15:8];
							ext_strobe_tog <= ~ext_strobe_tog;
						end
						default: ;
					endcase
				end
			end else if (s_axi_bvalid && s_axi_bready) begin
				s_axi_bvalid <= 1'b0;
			end

			// Core set-wins-over-AXI-clear for info_req & bk_dirty (P1-9)
			if (info_req) begin
				info_req_lat  <= 1'b1;
				info_code_lat <= info_code;
			end
			if (bk_dirty) begin
				bk_dirty_lat    <= 1'b1;
				bk_save_ack_lat <= 1'b0;
			end

			// AXI4-Lite read channel (strict A3.3.1: fires only on arvalid && arready)
			if (rd_fire) begin
				s_axi_rvalid <= 1'b1;
				s_axi_rresp  <= 2'b00;

				if (axi_rd_sdbuff) begin
					s_axi_rdata <= {sd_buff_b3[axi_rd_word], sd_buff_b2[axi_rd_word],
					                sd_buff_b1[axi_rd_word], sd_buff_b0[axi_rd_word]};
				end else begin
					case (rd_word)
						10'h000: s_axi_rdata <= status[31:0];
						10'h001: s_axi_rdata <= status[63:32];
						10'h002: s_axi_rdata <= joystick_0;
						10'h003: s_axi_rdata <= joystick_1;
						10'h004: s_axi_rdata <= joystick_2;
						10'h005: s_axi_rdata <= joystick_3;
						10'h006: s_axi_rdata <= {21'd0, ps2_key};
						10'h007: s_axi_rdata <= {7'd0, ps2_mouse};
						10'h008: s_axi_rdata <= {16'd0, ioctl_index, 6'd0, ioctl_wide, ioctl_download};
						10'h009: s_axi_rdata <= {5'd0, ioctl_addr_next};
						10'h00B: s_axi_rdata <= {30'd0, ioctl_busy, ioctl_wait_s1};
						10'h00C: s_axi_rdata <= sd_lba_0;
						10'h00D: s_axi_rdata <= {12'd0, img_readonly, sd_ack, sd_wr, sd_rd,
						                         1'b0, sd_ack[0], sd_wr[0], sd_rd[0]};
						10'h00E: s_axi_rdata <= {28'd0, sd_ack};
						10'h00F: s_axi_rdata <= sd_lba_1;
						10'h010: s_axi_rdata <= sd_lba_2;
						10'h011: s_axi_rdata <= sd_lba_3;
						10'h012: s_axi_rdata <= img_size[31:0];
						10'h013: s_axi_rdata <= img_size[63:32];
						10'h014: s_axi_rdata <= {24'd0, img_readonly, 4'd0};
						10'h015: s_axi_rdata <= rtc[31:0];
						10'h016: s_axi_rdata <= rtc[63:32];
						10'h017: s_axi_rdata <= timestamp[31:0];
						10'h018: s_axi_rdata <= {joystick_l_analog_1, joystick_l_analog_0};
						10'h019: s_axi_rdata <= {joystick_l_analog_3, joystick_l_analog_2};
						10'h01A: s_axi_rdata <= {joystick_r_analog_1, joystick_r_analog_0};
						10'h01B: s_axi_rdata <= {joystick_r_analog_3, joystick_r_analog_2};
						10'h01C: s_axi_rdata <= {7'd0, spinner_1, 7'd0, spinner_0};
						10'h01D: s_axi_rdata <= {7'd0, spinner_3, 7'd0, spinner_2};
						10'h01E: s_axi_rdata <= {paddle_3, paddle_2, paddle_1, paddle_0};
						10'h01F: s_axi_rdata <= {lightgun_y, lightgun_x};
						10'h020: s_axi_rdata <= {28'd0, lightgun_trig};
						10'h021: s_axi_rdata <= {28'd0, rumble};
						10'h022: s_axi_rdata <= (tx_count > 7'd0)
						                        ? {23'd0, 1'b1, tx_fifo[tx_rd_ptr]}
						                        : 32'd0;
						10'h023: s_axi_rdata <= {13'd0, rx_overrun, (rx_count == 7'd64),
						                         (tx_count == 7'd64),
						                         1'b0, rx_count, 1'b0, tx_count};
						10'h024: s_axi_rdata <= {14'd0, bk_save_ack_lat, bk_dirty_lat,
						                         info_code_lat, 7'd0, info_req_lat};
						10'h025: s_axi_rdata <= {28'd0, ext_dout_en, ext_busy, ext_fpga, ext_enable};
						10'h026: s_axi_rdata <= {16'd0, ext_dout};
						default: s_axi_rdata <= 32'd0;
					endcase
				end
			end else if (s_axi_rvalid && s_axi_rready) begin
				s_axi_rvalid <= 1'b0;
			end
		end
	end
endmodule

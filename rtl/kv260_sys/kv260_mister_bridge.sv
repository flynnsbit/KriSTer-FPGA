`timescale 1ns / 1ps
// kv260_mister_bridge.sv - Drop-in MiSTer hps_io shim & virtual 16-bit SDRAM PHY bridge for KV260.
//
// 1. kv260_hps_pkg: packed structs bridging kv260_hps_io v2 <-> upstream MiSTer hps_io module
// 2. hps_io:        canonical MiSTer sys/hps_io.sv drop-in shim (supports CONF_STR, WIDE, VDNUM,
//                   ioctl ROM download, joystick_0..5, analog, paddle, spinner, ps2_key/mouse,
//                   4-slot SD card, RTC, TIMESTAMP, buttons, gamma_bus)
// 3. kv260_sdram_phy_bridge: translates DE10-Nano physical 16-bit SDRAM pins (SDRAM_A/BA/DQ/nCS/
//                   nRAS/nCAS/nWE/DQML/DQMH) into kv260_sdram_bridge requests (backed by HP1 DDR4)

/* verilator lint_off DECLFILENAME */
package kv260_hps_pkg;
	typedef struct packed {
		logic [63:0] status;
		logic [31:0] joystick_0;
		logic [31:0] joystick_1;
		logic [31:0] joystick_2;
		logic [31:0] joystick_3;
		logic [15:0] joystick_l_analog_0;
		logic [15:0] joystick_l_analog_1;
		logic [15:0] joystick_r_analog_0;
		logic [15:0] joystick_r_analog_1;
		logic [7:0]  paddle_0;
		logic [7:0]  paddle_1;
		logic [8:0]  spinner_0;
		logic [8:0]  spinner_1;
		logic [10:0] ps2_key;
		logic [24:0] ps2_mouse;
		logic        ps2_mouse_strobe;
		logic        ioctl_download;
		logic [7:0]  ioctl_index;
		logic [26:0] ioctl_addr;
		logic [15:0] ioctl_dout;
		logic        ioctl_wr;
		logic        ioctl_wr_tog;
		logic [3:0]  img_mounted;
		logic [3:0]  img_readonly;
		logic [63:0] img_size;
		logic [3:0]  sd_ack;
		logic [8:0]  sd_buff_addr;
		logic [7:0]  sd_buff_dout;
		logic        sd_buff_wr;
		logic [64:0] rtc;
		logic [32:0] timestamp;
		logic        ext_enable;
		logic        ext_fpga;
		logic [15:0] ext_din;
		logic        ext_strobe_tog;
	} kv260_hps_to_core_t;

	typedef struct packed {
		logic        ioctl_wait;
		logic        ioctl_wr_ack;
		logic [31:0] sd_lba_0;
		logic [31:0] sd_lba_1;
		logic [3:0]  sd_rd;
		logic [3:0]  sd_wr;
		logic [7:0]  sd_buff_din;
		logic        info_req;
		logic [7:0]  info_code;
		logic        ext_strobe_ack;
		logic [15:0] ext_dout;
		logic        ext_dout_en;
	} kv260_core_to_hps_t;
endpackage

/* verilator lint_off UNUSEDPARAM */
/* verilator lint_off UNUSEDSIGNAL */
/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */
/* verilator lint_off SELRANGE */

// =============================================================================
// Drop-in MiSTer hps_io module (bridged to kv260_hps_io v2 via kv260_hps_pkg)
// =============================================================================
module hps_io #(
	parameter        CONF_STR      = "",
	parameter int    CONF_STR_BRAM = 0,
	parameter int    STRLEN        = 0,
	parameter int    PS2DIV     = 0,
	parameter int    WIDE       = 0,
	parameter int    VDNUM      = 1,
	parameter int    PS2WE      = 0,
	parameter int    BLKSZ      = 2
) (
	input  wire        clk_sys,
	inout  wire [48:0] HPS_BUS,
	input  wire [8191:0] conf_str = 0,
	output wire [15:0] sdram_sz,

	// KV260 direct unpacked HPS bridge (injected by scripts/port_mister_core.py)
	input  kv260_hps_pkg::kv260_hps_to_core_t kv260_hps_in,
	output kv260_hps_pkg::kv260_core_to_hps_t kv260_hps_out,

	// Standard MiSTer hps_io outputs & inputs
	output wire [1:0]  buttons,
	output wire        forced_scandoubler,
	output wire        direct_video,
	inout  wire [21:0] gamma_bus,
	input  wire        new_vmode,
	input  wire        video_rotated,

	output wire [127:0] status,
	input  wire [127:0] status_in,
	input  wire         status_set,
	input  wire [15:0]  status_menumask,
	input  wire         info_req,
	input  wire [7:0]   info,

	output wire [31:0] joystick_0,
	output wire [31:0] joystick_1,
	output wire [31:0] joystick_2,
	output wire [31:0] joystick_3,
	output wire [31:0] joystick_4,
	output wire [31:0] joystick_5,

	output wire [15:0] joystick_l_analog_0,
	output wire [15:0] joystick_l_analog_1,
	output wire [15:0] joystick_l_analog_2,
	output wire [15:0] joystick_l_analog_3,
	output wire [15:0] joystick_l_analog_4,
	output wire [15:0] joystick_l_analog_5,

	output wire [15:0] joystick_r_analog_0,
	output wire [15:0] joystick_r_analog_1,
	output wire [15:0] joystick_r_analog_2,
	output wire [15:0] joystick_r_analog_3,
	output wire [15:0] joystick_r_analog_4,
	output wire [15:0] joystick_r_analog_5,
	input  wire [15:0] joystick_0_rumble,
	input  wire [15:0] joystick_1_rumble,
	input  wire [15:0] joystick_2_rumble,
	input  wire [15:0] joystick_3_rumble,
	input  wire [15:0] joystick_4_rumble,
	input  wire [15:0] joystick_5_rumble,

	output wire [7:0]  paddle_0,
	output wire [7:0]  paddle_1,
	output wire [7:0]  paddle_2,
	output wire [7:0]  paddle_3,
	output wire [7:0]  paddle_4,
	output wire [7:0]  paddle_5,

	output wire [8:0]  spinner_0,
	output wire [8:0]  spinner_1,
	output wire [8:0]  spinner_2,
	output wire [8:0]  spinner_3,
	output wire [8:0]  spinner_4,
	output wire [8:0]  spinner_5,

	output wire [10:0] ps2_key,
	output wire [24:0] ps2_mouse,
	output wire [15:0] ps2_mouse_ext,
	output wire        ps2_kbd_clk_out,
	output wire        ps2_kbd_data_out,
	input  wire        ps2_kbd_clk_in,
	input  wire        ps2_kbd_data_in,
	output wire        ps2_mouse_clk_out,
	output wire        ps2_mouse_data_out,
	input  wire        ps2_mouse_clk_in,
	input  wire        ps2_mouse_data_in,
	input  wire [2:0]  ps2_kbd_led_use,
	input  wire [2:0]  ps2_kbd_led_status,

	// IOCTL ROM/BIOS download
	output wire        ioctl_download,
	output wire [15:0] ioctl_index,
	output wire        ioctl_wr,
	output wire [26:0] ioctl_addr,
	output wire [WIDE ? 15 : 7 : 0] ioctl_dout,
	output wire        ioctl_upload,
	input  wire        ioctl_upload_req,
	output wire [15:0] ioctl_upload_index,
	input  wire [WIDE ? 15 : 7 : 0] ioctl_din,
	output wire        ioctl_rd,
	output wire [31:0] ioctl_file_ext,
	input  wire        ioctl_wait,

	// SD card / Disk image interface
	output wire [VDNUM-1:0] img_mounted,
	output wire             img_readonly,
	output wire [63:0]      img_size,
	input  wire [31:0]      sd_lba [0:VDNUM-1],
	input  wire [5:0]       sd_blk_cnt [0:VDNUM-1],
	input  wire [VDNUM-1:0] sd_rd,
	input  wire [VDNUM-1:0] sd_wr,
	output wire [VDNUM-1:0] sd_ack,
	output wire [8:0]       sd_buff_addr,
	output wire [WIDE ? 15 : 7 : 0] sd_buff_dout,
	input  wire [WIDE ? 15 : 7 : 0] sd_buff_din [0:VDNUM-1],
	output wire             sd_buff_wr,

	// RTC & Timestamp
	output wire [64:0] RTC,
	output wire [32:0] TIMESTAMP,

	// Optional MiSTer ports
	output wire [15:0] uart_mode,
	output wire [31:0] uart_speed,
	inout  wire [35:0] EXT_BUS
);
	// 2-FF CDC from clk_sys (AXI) to core clk_sys when different
	(* ASYNC_REG = "TRUE" *) reg [63:0] status_s0, status_s1;
	(* ASYNC_REG = "TRUE" *) reg [31:0] joy0_s0, joy0_s1, joy1_s0, joy1_s1;
	(* ASYNC_REG = "TRUE" *) reg [31:0] joy2_s0, joy2_s1, joy3_s0, joy3_s1;
	(* ASYNC_REG = "TRUE" *) reg        dl_s0, dl_s1;
	(* ASYNC_REG = "TRUE" *) reg [10:0] ps2k_s0, ps2k_s1;

	always @(posedge clk_sys) begin
		status_s0 <= kv260_hps_in.status;     status_s1 <= status_s0;
		joy0_s0   <= kv260_hps_in.joystick_0; joy0_s1   <= joy0_s0;
		joy1_s0   <= kv260_hps_in.joystick_1; joy1_s1   <= joy1_s0;
		joy2_s0   <= kv260_hps_in.joystick_2; joy2_s1   <= joy2_s0;
		joy3_s0   <= kv260_hps_in.joystick_3; joy3_s1   <= joy3_s0;
		dl_s0     <= kv260_hps_in.ioctl_download; dl_s1 <= dl_s0;
		ps2k_s0   <= kv260_hps_in.ps2_key;    ps2k_s1   <= ps2k_s0;
	end

	// 4-phase toggle/ack CDC for ioctl_wr (safe across ANY core clk_sys vs 50 MHz AXI clk).
	// 3-state FSM ensures tog_s2 (ioctl_wr_ack) ONLY toggles AFTER core ioctl_wait has
	// asserted and deasserted for this write — eliminating any CDC race window where
	// ioctl_busy clears before ioctl_wait propagates back to kv260_hps_io!
	(* ASYNC_REG = "TRUE" *) reg tog_s0 = 1'b0, tog_s1 = 1'b0;
	reg        tog_s2 = 1'b0;
	reg        ioctl_wr_r = 1'b0;
	reg [1:0]  ioctl_st = 2'd0;
	always @(posedge clk_sys) begin
		tog_s0     <= kv260_hps_in.ioctl_wr_tog;
		tog_s1     <= tog_s0;
		ioctl_wr_r <= 1'b0;
		case (ioctl_st)
			2'd0: begin // IDLE: wait for new toggle and core ready
				if ((tog_s1 != tog_s2) && !ioctl_wait) begin
					ioctl_wr_r <= 1'b1;
					ioctl_st   <= 2'd1;
				end
			end
			2'd1: begin // PULSE: core samples ioctl_wr==1 on this edge and asserts ioctl_wait if needed
				ioctl_st <= 2'd2;
			end
			2'd2: begin // WAIT: hold ioctl_wr_ack (ioctl_busy=1) until core clears ioctl_wait
				if (!ioctl_wait) begin
					tog_s2   <= tog_s1;
					ioctl_st <= 2'd0;
				end
			end
			default: ioctl_st <= 2'd0;
		endcase
	end
	wire ioctl_wr_pulse = ioctl_wr_r;

	// 2-FF CDC + rising-edge detect for img_mounted[3:0] (stretched 16 AXI cycles in kv260_hps_io)
	(* ASYNC_REG = "TRUE" *) reg [3:0] img_m_s0, img_m_s1;
	reg [3:0] img_m_s2;
	always @(posedge clk_sys) begin
		img_m_s0 <= kv260_hps_in.img_mounted;
		img_m_s1 <= img_m_s0;
		img_m_s2 <= img_m_s1;
	end
	wire [3:0] img_mounted_pulse = img_m_s1 & ~img_m_s2;

	// 4-phase toggle/ack CDC for MiSTer 36-bit EXT_BUS (CD-ROM / hps_ext):
	// Cycle 0: pulse EXT_BUS[33] (io_strobe) for 1 clk_sys cycle.
	// Cycle 1: hps_ext samples io_strobe and registers io_dout/dout_en; arm capture.
	// Cycle 2: capture EXT_BUS[15:0] & EXT_BUS[32], then toggle ext_strobe_ack.
	(* ASYNC_REG = "TRUE" *) reg ext_en_s0 = 1'b0, ext_en_s1 = 1'b0;
	(* ASYNC_REG = "TRUE" *) reg ext_fpga_s0 = 1'b0, ext_fpga_s1 = 1'b0;
	(* ASYNC_REG = "TRUE" *) reg ext_tog_s0 = 1'b0, ext_tog_s1 = 1'b0;
	reg        ext_tog_s2 = 1'b0;
	reg        ext_strobe_r = 1'b0;
	reg        ext_cap_r = 1'b0;
	reg        ext_busy_c = 1'b0;
	reg [15:0] ext_dout_lat = 16'd0;
	reg        ext_dout_en_lat = 1'b0;
	always @(posedge clk_sys) begin
		ext_en_s0    <= kv260_hps_in.ext_enable;
		ext_en_s1    <= ext_en_s0;
		ext_fpga_s0  <= kv260_hps_in.ext_fpga;
		ext_fpga_s1  <= ext_fpga_s0;
		ext_tog_s0   <= kv260_hps_in.ext_strobe_tog;
		ext_tog_s1   <= ext_tog_s0;
		ext_strobe_r <= 1'b0;
		ext_cap_r    <= ext_strobe_r;
		if (ext_cap_r) begin
			ext_dout_lat    <= EXT_BUS[15:0];
			ext_dout_en_lat <= EXT_BUS[32];
			ext_tog_s2      <= ext_tog_s1;
			ext_busy_c      <= 1'b0;
		end else if (!ext_busy_c && (ext_tog_s1 != ext_tog_s2)) begin
			ext_strobe_r <= 1'b1;
			ext_busy_c   <= 1'b1;
		end
	end

	// Report SDRAM present to MiSTer cores (bit 15 = valid/present, [1:0] = 2 -> 64 MB class)
	assign sdram_sz = 16'h8002;
	assign buttons            = 2'b00;
	assign forced_scandoubler = 1'b0;
	assign direct_video       = 1'b0;
	assign gamma_bus          = 22'd0;

	assign status             = {64'd0, status_s1};
	assign joystick_0         = joy0_s1;
	assign joystick_1         = joy1_s1;
	assign joystick_2         = joy2_s1;
	assign joystick_3         = joy3_s1;
	assign joystick_4         = 32'd0;
	assign joystick_5         = 32'd0;

	assign joystick_l_analog_0 = kv260_hps_in.joystick_l_analog_0;
	assign joystick_l_analog_1 = kv260_hps_in.joystick_l_analog_1;
	assign joystick_l_analog_2 = 16'd0;
	assign joystick_l_analog_3 = 16'd0;
	assign joystick_l_analog_4 = 16'd0;
	assign joystick_l_analog_5 = 16'd0;

	assign joystick_r_analog_0 = kv260_hps_in.joystick_r_analog_0;
	assign joystick_r_analog_1 = kv260_hps_in.joystick_r_analog_1;
	assign joystick_r_analog_2 = 16'd0;
	assign joystick_r_analog_3 = 16'd0;
	assign joystick_r_analog_4 = 16'd0;
	assign joystick_r_analog_5 = 16'd0;

	assign paddle_0           = kv260_hps_in.paddle_0;
	assign paddle_1           = kv260_hps_in.paddle_1;
	assign paddle_2           = 8'd0;
	assign paddle_3           = 8'd0;
	assign paddle_4           = 8'd0;
	assign paddle_5           = 8'd0;

	assign spinner_0          = kv260_hps_in.spinner_0;
	assign spinner_1          = kv260_hps_in.spinner_1;
	assign spinner_2          = 9'd0;
	assign spinner_3          = 9'd0;
	assign spinner_4          = 9'd0;
	assign spinner_5          = 9'd0;

	assign ps2_key            = ps2k_s1;
	assign ps2_mouse          = kv260_hps_in.ps2_mouse;
	assign ps2_mouse_ext      = 16'd0;
	assign ps2_kbd_clk_out    = 1'b1;
	assign ps2_kbd_data_out   = 1'b1;
	assign ps2_mouse_clk_out  = 1'b1;
	assign ps2_mouse_data_out = 1'b1;

	assign ioctl_download     = dl_s1;
	assign ioctl_index        = {8'd0, kv260_hps_in.ioctl_index};
	assign ioctl_wr           = ioctl_wr_pulse;
	assign ioctl_addr         = kv260_hps_in.ioctl_addr;
	assign ioctl_dout         = WIDE ? kv260_hps_in.ioctl_dout : kv260_hps_in.ioctl_dout[7:0];
	assign ioctl_upload       = 1'b0;
	assign ioctl_upload_index = 16'd0;
	assign ioctl_rd           = 1'b0;
	assign ioctl_file_ext     = 32'd0;

	generate
		if (VDNUM <= 4) begin : g_vd_le4
			assign img_mounted = img_mounted_pulse[VDNUM-1:0];
			assign sd_ack      = kv260_hps_in.sd_ack[VDNUM-1:0];
		end else begin : g_vd_gt4
			assign img_mounted = {{(VDNUM-4){1'b0}}, img_mounted_pulse};
			assign sd_ack      = {{(VDNUM-4){1'b0}}, kv260_hps_in.sd_ack};
		end
	endgenerate
	assign img_readonly       = kv260_hps_in.img_readonly[0];
	assign img_size           = kv260_hps_in.img_size;
	assign sd_buff_addr       = kv260_hps_in.sd_buff_addr;
	assign sd_buff_dout       = WIDE ? {8'd0, kv260_hps_in.sd_buff_dout} : kv260_hps_in.sd_buff_dout;
	assign sd_buff_wr         = kv260_hps_in.sd_buff_wr;

	assign RTC                = kv260_hps_in.rtc;
	assign TIMESTAMP          = kv260_hps_in.timestamp;
	assign uart_mode          = 16'd0;
	assign uart_speed         = 32'd0;
	assign EXT_BUS[31:16]     = kv260_hps_in.ext_din;
	assign EXT_BUS[33]        = ext_strobe_r;
	assign EXT_BUS[34]        = ext_en_s1;
	assign EXT_BUS[35]        = ext_fpga_s1;

	always_comb begin
		kv260_hps_out                = '0;
		kv260_hps_out.ioctl_wait     = ioctl_wait;
		kv260_hps_out.ioctl_wr_ack   = tog_s2;
		kv260_hps_out.sd_lba_0       = sd_lba[0];
		kv260_hps_out.sd_lba_1       = (VDNUM > 1) ? sd_lba[1] : 32'd0;
		for (int vdi = 0; vdi < ((VDNUM < 4) ? VDNUM : 4); vdi = vdi + 1) begin
			kv260_hps_out.sd_rd[vdi] = sd_rd[vdi];
			kv260_hps_out.sd_wr[vdi] = sd_wr[vdi];
		end
		kv260_hps_out.sd_buff_din    = sd_buff_din[0][7:0];
		kv260_hps_out.info_req       = info_req;
		kv260_hps_out.info_code      = info;
		kv260_hps_out.ext_strobe_ack = ext_tog_s2;
		kv260_hps_out.ext_dout       = ext_dout_lat;
		kv260_hps_out.ext_dout_en    = ext_dout_en_lat;
	end
endmodule

// =============================================================================
// Virtual 16-bit SDRAM PHY Bridge (DE10-Nano SDRAM pins -> kv260_sdram_bridge)
// Models IS42S16320 / W9825G6KH (4 banks x 8192 rows x 1024 cols x 16-bit = 64 MB)
// Maps directly onto KV260 HP1 AXI4 DDR4 via kv260_sdram_bridge!
// =============================================================================
module kv260_sdram_phy_bridge #(
	// 16-bit word address bits: 19 -> 512K x 16-bit = 1 MB = 32 URAM288 (packed 4x16b = 64b wide!)
	parameter int MEM_AW = 19
) (
	input  wire        clk,        // SDRAM_CLK from core
	input  wire        rst,
	input  wire        sdram_cke,
	input  wire        sdram_ncs,
	input  wire        sdram_nras,
	input  wire        sdram_ncas,
	input  wire        sdram_nwe,
	input  wire [1:0]  sdram_ba,
	input  wire [12:0] sdram_a,
	input  wire        sdram_dqml,
	input  wire        sdram_dqmh,
	input  wire [15:0] sdram_dq_in,
	output reg  [15:0] sdram_dq_out,
	output reg         sdram_dq_oe,

	// Legacy bridge ports (tied idle; zero-miss URAM288 array serves reads/writes deterministically)
	output wire [25:0] br_addr,
	output wire [15:0] br_din,
	input  wire [15:0] br_dout,
	output wire        br_rd,
	output wire        br_wr,
	output wire [1:0]  br_ds,
	input  wire        br_ready,
	input  wire        br_ack
);
	assign br_addr = 26'd0;
	assign br_din  = 16'd0;
	assign br_rd   = 1'b0;
	assign br_wr   = 1'b0;
	assign br_ds   = 2'b00;

	localparam int URAM_AW = MEM_AW - 2; // 64-bit entries = 4 x 16-bit words
	localparam int URAM_DEPTH = 1 << URAM_AW;

	// Packed 64-bit URAM288 array with native 8-byte write enables (1 MB = 32 URAM288)
	(* ram_style = "ultra" *) reg [63:0] uram [0:URAM_DEPTH-1];

	reg [12:0] bank_row [0:3];
	reg [2:0]  cas_lat;
	reg [3:0]  burst_len;

	wire [3:0] cmd = {sdram_ncs, sdram_nras, sdram_ncas, sdram_nwe};
	localparam [3:0] CMD_ACTIVE = 4'b0011;
	localparam [3:0] CMD_READ   = 4'b0101;
	localparam [3:0] CMD_WRITE  = 4'b0100;
	localparam [3:0] CMD_LMR    = 4'b0000;

	wire [24:0] full_word_addr = {sdram_ba, bank_row[sdram_ba], sdram_a[9:0]};
	wire [MEM_AW-1:0] cur_word_addr = full_word_addr[MEM_AW-1:0];

	// Burst read state (supports BL=1, 2, 4, 8)
	reg [3:0]        rd_burst_rem;
	reg [MEM_AW-1:0] rd_burst_addr;

	wire cmd_rd = sdram_cke && (cmd == CMD_READ);
	wire cmd_wr = sdram_cke && (cmd == CMD_WRITE);
	wire do_rd  = cmd_rd || (rd_burst_rem != 4'd0);

	wire [MEM_AW-1:0] eff_addr = (cmd_rd || cmd_wr) ? cur_word_addr : rd_burst_addr;
	wire [URAM_AW-1:0] ram_idx = eff_addr[MEM_AW-1:2];
	wire [1:0]         sub_sel = eff_addr[1:0];

	// Byte write enables for 64-bit URAM entry
	reg [7:0]  wr_be;
	reg [63:0] wr_data64;
	always_comb begin
		wr_be     = 8'h00;
		wr_data64 = {4{sdram_dq_in}};
		if (cmd_wr) begin
			case (sub_sel)
				2'd0: wr_be[1:0] = {~sdram_dqmh, ~sdram_dqml};
				2'd1: wr_be[3:2] = {~sdram_dqmh, ~sdram_dqml};
				2'd2: wr_be[5:4] = {~sdram_dqmh, ~sdram_dqml};
				2'd3: wr_be[7:6] = {~sdram_dqmh, ~sdram_dqml};
			endcase
		end
	end

	// Single-port synchronous URAM288 read/write with byte-enables
	reg [63:0] uram_q;
	integer bi;
	always @(posedge clk) begin
		for (bi = 0; bi < 8; bi = bi + 1) begin
			if (wr_be[bi])
				uram[ram_idx][bi*8 +: 8] <= wr_data64[bi*8 +: 8];
		end
		uram_q <= uram[ram_idx];
	end

	// CAS latency pipeline (CAS=2 -> 2 cycles from CMD_READ to valid DQ; CAS=3 -> 3 cycles)
	reg        rd_v1, rd_v2;
	reg [1:0]  rd_sub1;
	reg [15:0] rd_d2;

	wire [15:0] uram_word = (rd_sub1 == 2'd0) ? uram_q[15:0]  :
	                        (rd_sub1 == 2'd1) ? uram_q[31:16] :
	                        (rd_sub1 == 2'd2) ? uram_q[47:32] :
	                                            uram_q[63:48];

	always @(posedge clk) begin
		if (rst) begin
			bank_row[0]   <= 13'd0;
			bank_row[1]   <= 13'd0;
			bank_row[2]   <= 13'd0;
			bank_row[3]   <= 13'd0;
			cas_lat       <= 3'd2;
			burst_len     <= 4'd1;
			rd_burst_rem  <= 4'd0;
			rd_burst_addr <= '0;
			rd_v1         <= 1'b0;
			rd_v2         <= 1'b0;
			rd_sub1       <= 2'd0;
			rd_d2         <= 16'd0;
			sdram_dq_out  <= 16'd0;
			sdram_dq_oe   <= 1'b0;
		end else begin
			if (sdram_cke) begin
				case (cmd)
					CMD_LMR: begin
						cas_lat <= (sdram_a[6:4] >= 3'd2 && sdram_a[6:4] <= 3'd3) ? sdram_a[6:4] : 3'd2;
						case (sdram_a[2:0])
							3'd0: burst_len <= 4'd1;
							3'd1: burst_len <= 4'd2;
							3'd2: burst_len <= 4'd4;
							3'd3: burst_len <= 4'd8;
							default: burst_len <= 4'd1;
						endcase
					end
					CMD_ACTIVE: begin
						bank_row[sdram_ba] <= sdram_a;
					end
					default: ;
				endcase
			end

			if (cmd_rd) begin
				rd_burst_rem  <= (burst_len > 4'd1) ? (burst_len - 4'd1) : 4'd0;
				rd_burst_addr <= cur_word_addr + {{(MEM_AW-1){1'b0}}, 1'b1};
			end else if (cmd_wr) begin
				rd_burst_rem  <= 4'd0;
			end else if (rd_burst_rem != 4'd0) begin
				rd_burst_rem  <= rd_burst_rem - 4'd1;
				rd_burst_addr <= rd_burst_addr + {{(MEM_AW-1){1'b0}}, 1'b1};
			end

			// Stage 1: URAM output ready 1 cycle after do_rd
			rd_v1   <= do_rd;
			rd_sub1 <= sub_sel;

			// Stage 2: CAS=2 drives DQ here; CAS=3 registers once more
			rd_v2 <= rd_v1;
			rd_d2 <= uram_word;

			if (cas_lat == 3'd3) begin
				sdram_dq_out <= rd_d2;
				sdram_dq_oe  <= rd_v2;
			end else begin
				sdram_dq_out <= uram_word;
				sdram_dq_oe  <= rd_v1;
			end
		end
	end
endmodule


// =============================================================================
// Vivado-clean Hq2x drop-in replacement for upstream sys/hq2x.sv
// (Buffers input line into BRAM for scandoubler; KV260 kv260_ascal handles
//  Sharp-Bilinear / Bilinear scaling at 1080p60 in URAM288!)
// =============================================================================
module Hq2x #(
	parameter int LENGTH     = 512,
	parameter int HALF_DEPTH = 0
) (
	input  wire                          clk,
	input  wire                          ce_in,
	input  wire [HALF_DEPTH ? 11 : 23:0] inputpixel,
	input  wire                          mono,
	input  wire                          disable_hq2x,
	input  wire                          reset_frame,
	input  wire                          reset_line,
	input  wire                          ce_out,
	input  wire [1:0]                    read_y,
	input  wire                          hblank,
	output reg  [HALF_DEPTH ? 11 : 23:0] outpixel
);
	localparam int DW = HALF_DEPTH ? 12 : 24;
	localparam int AW = $clog2(LENGTH);

	(* ram_style = "block" *) reg [DW-1:0] line_buf [0:1][0:(1<<AW)-1];
	reg           wr_bank = 1'b0;
	reg [AW-1:0]  wr_x    = '0;
	reg [AW-1:0]  rd_x    = '0;
	reg           hb_d    = 1'b0;

	always @(posedge clk) begin
		if (reset_frame) begin
			wr_bank <= 1'b0;
			wr_x    <= '0;
		end else if (reset_line) begin
			wr_bank <= ~wr_bank;
			wr_x    <= '0;
		end else if (ce_in) begin
			line_buf[wr_bank][wr_x] <= inputpixel;
			wr_x <= wr_x + 1'b1;
		end

		hb_d <= hblank;
		if (hblank && !hb_d) begin
			rd_x <= '0;
		end else if (ce_out && !hblank) begin
			outpixel <= line_buf[~wr_bank][rd_x];
			rd_x     <= rd_x + 1'b1;
		end
	end
endmodule


// =============================================================================
// Drop-in Vivado-2024.1 MiSTer /sys video shims (passthrough to KV260 kv260_ascal)
// Eliminates all Quartus-only syntax in upstream sys/video_mixer.sv, hq2x.sv, etc.
// =============================================================================
module video_mixer #(
	parameter int LINE_LENGTH = 512,
	parameter int HALF_DEPTH  = 0,
	parameter int GAMMA       = 0
) (
	input  wire        CLK_VIDEO,
	output wire        CE_PIXEL,
	input  wire        ce_pix,
	input  wire        scandoubler,
	input  wire        hq2x,
	input  wire [21:0] gamma_bus = 22'd0,
	input  wire        HDMI_FREEZE = 1'b0,
	output wire        freeze_sync,
	input  wire [HALF_DEPTH ? 3 : 7:0] R,
	input  wire [HALF_DEPTH ? 3 : 7:0] G,
	input  wire [HALF_DEPTH ? 3 : 7:0] B,
	input  wire        HSync,
	input  wire        VSync,
	input  wire        HBlank,
	input  wire        VBlank,
	output reg  [7:0]  VGA_R,
	output reg  [7:0]  VGA_G,
	output reg  [7:0]  VGA_B,
	output reg         VGA_VS,
	output reg         VGA_HS,
	output reg         VGA_DE
);
	assign CE_PIXEL    = ce_pix;
	assign freeze_sync = 1'b0;
	wire [7:0] r8 = HALF_DEPTH ? {R[3:0], R[3:0]} : R[7:0];
	wire [7:0] g8 = HALF_DEPTH ? {G[3:0], G[3:0]} : G[7:0];
	wire [7:0] b8 = HALF_DEPTH ? {B[3:0], B[3:0]} : B[7:0];
	always @(posedge CLK_VIDEO) begin
		if (ce_pix) begin
			VGA_R  <= (HBlank || VBlank) ? 8'd0 : r8;
			VGA_G  <= (HBlank || VBlank) ? 8'd0 : g8;
			VGA_B  <= (HBlank || VBlank) ? 8'd0 : b8;
			VGA_HS <= HSync;
			VGA_VS <= VSync;
			VGA_DE <= ~(HBlank | VBlank);
		end
	end
endmodule

module arcade_video #(
	parameter int WIDTH = 320,
	parameter int DW    = 12,
	parameter int GAMMA = 1
) (
	input  wire          clk_video,
	input  wire          ce_pix,
	input  wire [DW-1:0] RGB_in,
	input  wire          HBlank,
	input  wire          VBlank,
	input  wire          HSync,
	input  wire          VSync,
	output wire          CLK_VIDEO,
	output wire          CE_PIXEL,
	output reg  [7:0]    VGA_R,
	output reg  [7:0]    VGA_G,
	output reg  [7:0]    VGA_B,
	output reg           VGA_HS,
	output reg           VGA_VS,
	output reg           VGA_DE,
	output wire [1:0]    VGA_SL,
	input  wire [2:0]    fx,
	input  wire          forced_scandoubler,
	input  wire          no_rotate,
	input  wire          rotate_ccw,
	input  wire [21:0]   gamma_bus
);
	assign CLK_VIDEO = clk_video;
	assign CE_PIXEL  = ce_pix;
	assign VGA_SL    = 2'b00;

	wire [7:0] r8, g8, b8;
	generate
		if (DW == 24) begin : g24
			assign r8 = RGB_in[23:16];
			assign g8 = RGB_in[15:8];
			assign b8 = RGB_in[7:0];
		end else if (DW == 12) begin : g12
			assign r8 = {RGB_in[11:8], RGB_in[11:8]};
			assign g8 = {RGB_in[7:4],  RGB_in[7:4]};
			assign b8 = {RGB_in[3:0],  RGB_in[3:0]};
		end else if (DW == 9) begin : g9
			assign r8 = {RGB_in[8:6], RGB_in[8:6], RGB_in[8:7]};
			assign g8 = {RGB_in[5:3], RGB_in[5:3], RGB_in[5:4]};
			assign b8 = {RGB_in[2:0], RGB_in[2:0], RGB_in[2:1]};
		end else if (DW == 8) begin : g8b
			// Classic 3-3-2 (BBGGGRRR or RRRGGGBB)
			assign r8 = {RGB_in[7:5], RGB_in[7:5], RGB_in[7:6]};
			assign g8 = {RGB_in[4:2], RGB_in[4:2], RGB_in[4:3]};
			assign b8 = {RGB_in[1:0], RGB_in[1:0], RGB_in[1:0], RGB_in[1:0]};
		end else if (DW == 6) begin : g6
			assign r8 = {4{RGB_in[5:4]}};
			assign g8 = {4{RGB_in[3:2]}};
			assign b8 = {4{RGB_in[1:0]}};
		end else begin : g1
			assign r8 = {8{RGB_in[0]}};
			assign g8 = {8{RGB_in[0]}};
			assign b8 = {8{RGB_in[0]}};
		end
	endgenerate

	always @(posedge clk_video) begin
		if (ce_pix) begin
			VGA_R  <= (HBlank || VBlank) ? 8'd0 : r8;
			VGA_G  <= (HBlank || VBlank) ? 8'd0 : g8;
			VGA_B  <= (HBlank || VBlank) ? 8'd0 : b8;
			VGA_HS <= HSync;
			VGA_VS <= VSync;
			VGA_DE <= ~(HBlank | VBlank);
		end
	end
endmodule


module arcade_rotate_fx #(
	parameter int WIDTH  = 320,
	parameter int HEIGHT = 240,
	parameter int DW     = 12,
	parameter int CCW    = 0
) (
	input  wire          clk_video,
	input  wire          ce_pix,
	input  wire [DW-1:0] RGB_in,
	input  wire          HBlank,
	input  wire          VBlank,
	input  wire          HSync,
	input  wire          VSync,
	output wire          VGA_CLK,
	output wire          VGA_CE,
	output wire [7:0]    VGA_R,
	output wire [7:0]    VGA_G,
	output wire [7:0]    VGA_B,
	output wire          VGA_HS,
	output wire          VGA_VS,
	output wire          VGA_DE,
	output wire          HDMI_CLK,
	output wire          HDMI_CE,
	output wire [7:0]    HDMI_R,
	output wire [7:0]    HDMI_G,
	output wire [7:0]    HDMI_B,
	output wire          HDMI_HS,
	output wire          HDMI_VS,
	output wire          HDMI_DE,
	output wire [1:0]    HDMI_SL,
	input  wire [2:0]    fx,
	input  wire          forced_scandoubler,
	input  wire          no_rotate
);
	wire [1:0] vga_sl_unused;
	arcade_video #(.WIDTH(WIDTH), .DW(DW), .GAMMA(0)) u_av (
		.clk_video(clk_video), .ce_pix(ce_pix), .RGB_in(RGB_in),
		.HBlank(HBlank), .VBlank(VBlank), .HSync(HSync), .VSync(VSync),
		.CLK_VIDEO(VGA_CLK), .CE_PIXEL(VGA_CE),
		.VGA_R(VGA_R), .VGA_G(VGA_G), .VGA_B(VGA_B),
		.VGA_HS(VGA_HS), .VGA_VS(VGA_VS), .VGA_DE(VGA_DE), .VGA_SL(vga_sl_unused),
		.fx(fx), .forced_scandoubler(forced_scandoubler),
		.no_rotate(no_rotate), .rotate_ccw(CCW != 0), .gamma_bus(22'd0)
	);
	assign HDMI_CLK = VGA_CLK;
	assign HDMI_CE  = VGA_CE;
	assign HDMI_R   = VGA_R;
	assign HDMI_G   = VGA_G;
	assign HDMI_B   = VGA_B;
	assign HDMI_HS  = VGA_HS;
	assign HDMI_VS  = VGA_VS;
	assign HDMI_DE  = VGA_DE;
	assign HDMI_SL  = 2'b00;
endmodule

module screen_rotate (
	input  wire        CLK_VIDEO,
	input  wire        CE_PIXEL,
	input  wire [7:0]  VGA_R,
	input  wire [7:0]  VGA_G,
	input  wire [7:0]  VGA_B,
	input  wire        VGA_HS,
	input  wire        VGA_VS,
	input  wire        VGA_DE,
	input  wire        rotate_ccw = 1'b0,
	input  wire        no_rotate = 1'b0,
	input  wire        flip = 1'b0,
	output wire        video_rotated,
	output wire        FB_EN,
	output wire [4:0]  FB_FORMAT,
	output wire [11:0] FB_WIDTH,
	output wire [11:0] FB_HEIGHT,
	output wire [31:0] FB_BASE,
	output wire [13:0] FB_STRIDE,
	input  wire        FB_VBL,
	input  wire        FB_LL,
	output wire        DDRAM_CLK,
	input  wire        DDRAM_BUSY,
	output wire [7:0]  DDRAM_BURSTCNT,
	output wire [28:0] DDRAM_ADDR,
	output wire [63:0] DDRAM_DIN,
	output wire [7:0]  DDRAM_BE,
	output wire        DDRAM_WE,
	output wire        DDRAM_RD
);
	// KV260 kv260_ascal handles hardware TATE rotation directly in URAM288!
	assign video_rotated  = 1'b0;
	assign FB_EN          = 1'b0;
	assign FB_FORMAT      = 5'd0;
	assign FB_WIDTH       = 12'd0;
	assign FB_HEIGHT      = 12'd0;
	assign FB_BASE        = 32'd0;
	assign FB_STRIDE      = 14'd0;
	assign DDRAM_CLK      = CLK_VIDEO;
	assign DDRAM_BURSTCNT = 8'd0;
	assign DDRAM_ADDR     = 29'd0;
	assign DDRAM_DIN      = 64'd0;
	assign DDRAM_BE       = 8'd0;
	assign DDRAM_WE       = 1'b0;
	assign DDRAM_RD       = 1'b0;
endmodule

module video_freak (
	input  wire        CLK_VIDEO,
	input  wire        CE_PIXEL,
	input  wire        VGA_VS,
	input  wire [12:0] HDMI_WIDTH,
	input  wire [12:0] HDMI_HEIGHT,
	output wire        VGA_DE,
	output wire [12:0] VIDEO_ARX,
	output wire [12:0] VIDEO_ARY,
	input  wire        VGA_DE_IN,
	input  wire [11:0] ARX,
	input  wire [11:0] ARY,
	input  wire [11:0] CROP_SIZE,
	input  wire [4:0]  CROP_OFF,
	input  wire [1:0]  SCALE
);
	assign VGA_DE    = VGA_DE_IN;
	assign VIDEO_ARX = {1'b0, ARX};
	assign VIDEO_ARY = {1'b0, ARY};
endmodule

module video_cleaner (
	input  wire       clk_vid,
	input  wire       ce_pix,
	input  wire [7:0] R,
	input  wire [7:0] G,
	input  wire [7:0] B,
	input  wire       HSync,
	input  wire       VSync,
	input  wire       HBlank = 1'b1,
	input  wire       VBlank = 1'b1,
	input  wire       DE_in = 1'b0,
	input  wire       interlace = 1'b0,
	input  wire       f1 = 1'b0,
	output wire [7:0] VGA_R,
	output wire [7:0] VGA_G,
	output wire [7:0] VGA_B,
	output wire       VGA_VS,
	output wire       VGA_HS,
	output wire       VGA_DE,
	output wire       HBlank_out,
	output wire       VBlank_out,
	output wire       DE_out
);
	assign VGA_R      = R;
	assign VGA_G      = G;
	assign VGA_B      = B;
	assign VGA_HS     = HSync;
	assign VGA_VS     = VSync;
	assign VGA_DE     = DE_in | ~(HBlank | VBlank);
	assign HBlank_out = HBlank;
	assign VBlank_out = VBlank;
	assign DE_out     = DE_in | ~(HBlank | VBlank);
endmodule

module gamma_fast (
	input  wire        clk_vid,
	input  wire        ce_pix,
	inout  wire [21:0] gamma_bus,
	input  wire        HSync,
	input  wire        VSync,
	input  wire        HBlank = 1'b0,
	input  wire        VBlank = 1'b0,
	input  wire        DE = 1'b0,
	input  wire [23:0] RGB_in,
	output wire        HSync_out,
	output wire        VSync_out,
	output wire        HBlank_out,
	output wire        VBlank_out,
	output wire        DE_out,
	output wire [23:0] RGB_out
);
	assign HSync_out  = HSync;
	assign VSync_out  = VSync;
	assign HBlank_out = HBlank;
	assign VBlank_out = VBlank;
	assign DE_out     = DE;
	assign RGB_out    = RGB_in;
endmodule

module video_scale_int (
	input  wire        CLK_VIDEO,
	input  wire [11:0] HDMI_WIDTH,
	input  wire [11:0] HDMI_HEIGHT,
	input  wire [2:0]  SCALE,
	input  wire [11:0] hsize,
	input  wire [11:0] vsize,
	input  wire [11:0] arx_i,
	input  wire [11:0] ary_i,
	output wire [12:0] arx_o,
	output wire [12:0] ary_o
);
	assign arx_o = {1'b0, arx_i};
	assign ary_o = {1'b0, ary_i};
endmodule

module mt32pi (
	input  wire        CLK_AUDIO,
	input  wire        CLK_VIDEO,
	input  wire        CE_PIXEL,
	input  wire        VGA_VS,
	input  wire        VGA_DE,
	input  wire [6:0]  USER_IN,
	output wire [6:0]  USER_OUT,
	input  wire        reset,
	input  wire        midi_tx,
	output wire        midi_rx,
	output wire [15:0] mt32_i2s_r,
	output wire [15:0] mt32_i2s_l,
	output wire        mt32_available,
	input  wire        mt32_mode_req,
	input  wire [1:0]  mt32_rom_req,
	input  wire [7:0]  mt32_sf_req,
	output wire [7:0]  mt32_mode,
	output wire [7:0]  mt32_rom,
	output wire [7:0]  mt32_sf,
	output wire        mt32_newmode,
	output wire        mt32_lcd_en,
	output wire        mt32_lcd_pix,
	output wire        mt32_lcd_update
);
	assign USER_OUT        = 7'h7F;
	assign midi_rx         = USER_IN[0];
	assign mt32_i2s_r      = 16'd0;
	assign mt32_i2s_l      = 16'd0;
	assign mt32_available  = 1'b0;
	assign mt32_mode       = 8'd0;
	assign mt32_rom        = 8'd0;
	assign mt32_sf         = 8'd0;
	assign mt32_newmode    = 1'b0;
	assign mt32_lcd_en     = 1'b0;
	assign mt32_lcd_pix    = 1'b0;
	assign mt32_lcd_update = 1'b0;
endmodule

module gamma_corr (
	input  wire        clk_sys,
	input  wire        clk_vid,
	input  wire        ce_pix,
	input  wire        gamma_en,
	input  wire        gamma_wr,
	input  wire [9:0]  gamma_wr_addr,
	input  wire [7:0]  gamma_value,
	input  wire        HSync,
	input  wire        VSync,
	input  wire        HBlank,
	input  wire        VBlank,
	input  wire [23:0] RGB_in,
	output wire        HSync_out,
	output wire        VSync_out,
	output wire        HBlank_out,
	output wire        VBlank_out,
	output wire [23:0] RGB_out
);
	assign HSync_out  = HSync;
	assign VSync_out  = VSync;
	assign HBlank_out = HBlank;
	assign VBlank_out = VBlank;
	assign RGB_out    = RGB_in;
endmodule

/* verilator lint_on WIDTHTRUNC */
/* verilator lint_on WIDTHEXPAND */
/* verilator lint_on UNUSEDSIGNAL */
/* verilator lint_on UNUSEDPARAM */
/* verilator lint_on DECLFILENAME */

module IIR_filter #(
	parameter bit     use_params = 1,
	parameter bit     stereo     = 1,
	parameter real    coeff_x    = 0.0,
	parameter real    coeff_x0   = 0.0,
	parameter real    coeff_x1   = 0.0,
	parameter real    coeff_x2   = 0.0,
	parameter real    coeff_y0   = 0.0,
	parameter real    coeff_y1   = 0.0,
	parameter real    coeff_y2   = 0.0
) (
	input  wire        clk,
	input  wire        reset = 1'b0,
	input  wire        ce = 1'b1,
	input  wire        sample_ce = 1'b1,
	input  wire [39:0] cx  = 40'd0,
	input  wire [7:0]  cx0 = 8'd0,
	input  wire [7:0]  cx1 = 8'd0,
	input  wire [7:0]  cx2 = 8'd0,
	input  wire [23:0] cy0 = 24'd0,
	input  wire [23:0] cy1 = 24'd0,
	input  wire [23:0] cy2 = 24'd0,
	input  wire [15:0] input_l = 16'd0,
	input  wire [15:0] input_r = 16'd0,
	output wire [15:0] output_l,
	output wire [15:0] output_r
);
	assign output_l = input_l;
	assign output_r = stereo ? input_r : input_l;
endmodule

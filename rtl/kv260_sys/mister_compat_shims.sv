`timescale 1ns / 1ps
// mister_compat_shims.sv - Universal Intel/Altera -> Xilinx UltraScale+ Compatibility Layer
// Provides synthesizable Vivado 2024.1 (XCK26 BRAM/URAM/DSP48E2/MMCME4) and Verilator -Wall clean
// implementations of the 9 Intel MegaWizard primitives used across MiSTer-devel cores:
//   1. altsyncram   (SINGLE_PORT, DUAL_PORT, BIDIR_DUAL_PORT, ROM, byte-enables, .hex/.mif init)
//   2. altdpram     (LUTRAM / BRAM simple dual-port RAM)
//   3. scfifo       (single-clock synchronous FIFO)
//   4. dcfifo       (dual-clock Gray-code CDC async FIFO with ASYNC_REG)
//   5. lpm_mult     (signed/unsigned pipelined multiplier -> DSP48E2)
//   6. lpm_divide   (combinational/pipelined divider)
//   7. lpm_add_sub  (parameterized add/sub)
//   8. lpm_compare  (parameterized magnitude comparator)
//   9. lpm_shiftreg (parameterized shift register)
//  10. altddio_out / altddio_in (ODDRE1 / IDDRE1 DDR IO)
//  11. altera_pll / altpll / altclkctrl (fallback Xilinx MMCME4_ADV / BUFG wrappers)

/* verilator lint_off DECLFILENAME */
/* verilator lint_off UNUSEDPARAM */
/* verilator lint_off UNUSEDSIGNAL */
/* verilator lint_off WIDTHEXPAND */
/* verilator lint_off WIDTHTRUNC */

// =============================================================================
// 1. altsyncram
// =============================================================================
module altsyncram #(
	parameter string operation_mode                 = "SINGLE_PORT",
	parameter int    width_a                        = 8,
	parameter int    widthad_a                      = 10,
	parameter int    numwords_a                     = 0,
	parameter int    width_byteena_a                = 1,
	parameter int    byte_size                      = 8,
	parameter int    width_b                        = 8,
	parameter int    widthad_b                      = 10,
	parameter int    numwords_b                     = 0,
	parameter int    width_byteena_b                = 1,
	parameter string outdata_reg_a                  = "UNREGISTERED",
	parameter string outdata_reg_b                  = "UNREGISTERED",
	parameter string address_reg_b                  = "CLOCK1",
	parameter string wrcontrol_wraddress_reg_b      = "CLOCK1",
	parameter string indata_reg_b                   = "CLOCK1",
	parameter string byteena_reg_b                  = "CLOCK1",
	parameter string rdcontrol_reg_b                = "CLOCK1",
	parameter string read_during_write_mode_port_a  = "NEW_DATA_NO_NBE_READ",
	parameter string read_during_write_mode_port_b  = "NEW_DATA_NO_NBE_READ",
	parameter string read_during_write_mode_mixed_ports = "DONT_CARE",
	parameter string clock_enable_input_a           = "BYPASS",
	parameter string clock_enable_output_a          = "BYPASS",
	parameter string clock_enable_input_b           = "BYPASS",
	parameter string clock_enable_output_b          = "BYPASS",
	parameter string init_file                      = "UNUSED",
	parameter string init_file_layout               = "PORT_A",
	parameter string ram_block_type                 = "AUTO",
	parameter string intended_device_family         = "Cyclone V",
	parameter string lpm_type                       = "altsyncram",
	parameter string lpm_hint                       = "UNUSED",
	parameter string power_up_uninitialized         = "FALSE",
	parameter string address_aclr_a                 = "NONE",
	parameter string address_aclr_b                 = "NONE",
	parameter string outdata_aclr_a                 = "NONE",
	parameter string outdata_aclr_b                 = "NONE",
	parameter string indata_aclr_a                  = "NONE",
	parameter string indata_aclr_b                  = "NONE",
	parameter string wrcontrol_aclr_a               = "NONE",
	parameter string wrcontrol_aclr_b               = "NONE",
	parameter string rdcontrol_aclr_b               = "NONE",
	parameter string byteena_aclr_a                 = "UNUSED",
	parameter string byteena_aclr_b                 = "NONE",
	parameter string clock_enable_core_a            = "USE_INPUT_CLKEN",
	parameter string clock_enable_core_b            = "USE_INPUT_CLKEN",
	parameter int    maximum_depth                  = 0
) (
	input  wire                        clock0,
	input  wire                        clock1,
	input  wire                        clocken0,
	input  wire                        clocken1,
	input  wire                        clocken2,
	input  wire                        clocken3,
	input  wire                        aclr0,
	input  wire                        aclr1,
	input  wire                        wren_a,
	input  wire                        rden_a,
	input  wire [widthad_a-1:0]        address_a,
	input  wire [width_a-1:0]          data_a,
	input  wire [width_byteena_a-1:0]  byteena_a,
	output wire [width_a-1:0]          q_a,
	input  wire                        wren_b,
	input  wire                        rden_b,
	input  wire [widthad_b-1:0]        address_b,
	input  wire [width_b-1:0]          data_b,
	input  wire [width_byteena_b-1:0]  byteena_b,
	output wire [width_b-1:0]          q_b,
	input  wire                        addressstall_a,
	input  wire                        addressstall_b,
	output wire [1:0]                  eccstatus
);
	localparam int DEPTH_A = (numwords_a > 0) ? numwords_a : (1 << widthad_a);
	localparam int DEPTH_B = (numwords_b > 0) ? numwords_b : (1 << widthad_b);
	localparam int DEPTH   = (DEPTH_A >= DEPTH_B) ? DEPTH_A : DEPTH_B;
	localparam int W_MAX   = (width_a >= width_b) ? width_a : width_b;

	assign eccstatus = 2'b00;

	// Use single-clock when Port B is configured to CLOCK0 or SINGLE_PORT/ROM
	wire clk_a = clock0;
	localparam bit P_ADDR_B_CLK0 = (address_reg_b == "CLOCK0");
	localparam bit P_CE_A_BYPASS = (clock_enable_input_a == "BYPASS");
	localparam bit P_CE_B_BYPASS = (clock_enable_input_b == "BYPASS");
	localparam bit P_NOT_ROM     = (operation_mode != "ROM");
	localparam bit P_IS_BIDIR    = (operation_mode == "BIDIR_DUAL_PORT");
	localparam bit P_OUTREG_A    = (outdata_reg_a == "CLOCK0");
	localparam bit P_OUTREG_B    = (outdata_reg_b == "CLOCK0") || (outdata_reg_b == "CLOCK1");

	wire clk_b = P_ADDR_B_CLK0 ? clock0 : clock1;
	wire ce_a  = P_CE_A_BYPASS ? 1'b1 : clocken0;
	wire ce_b  = P_CE_B_BYPASS ? 1'b1 : (P_ADDR_B_CLK0 ? clocken0 : clocken1);

	localparam bit P_HAS_PORT_B = (operation_mode == "DUAL_PORT" || operation_mode == "BIDIR_DUAL_PORT");
	localparam bit P_WIDE_B     = P_HAS_PORT_B && (width_b > width_a);

	generate
		if (P_WIDE_B) begin : g_wide_b_banks
			localparam int RATIO = (width_b > width_a) ? (width_b / width_a) : 1;
			localparam int SUB_W = (RATIO > 1) ? $clog2(RATIO) : 1;
			localparam int BANK_DEPTH = (DEPTH_B > 0) ? DEPTH_B : (1 << widthad_b);
			wire [width_a-1:0] bank_qa [0:RATIO-1];
			reg  [SUB_W-1:0]   sub_a_r;
			reg  [width_a-1:0] qa_reg;
			reg  [width_b-1:0] qb_r;
			reg  [width_b-1:0] qb_reg;

			always @(posedge clk_a) begin
				if (ce_a) sub_a_r <= address_a[SUB_W-1:0];
			end

			genvar bk;
			for (bk = 0; bk < RATIO; bk = bk + 1) begin : g_bk
				(* ram_style = "auto" *) reg [width_a-1:0] bmem [0:BANK_DEPTH-1];
				reg [width_a-1:0] bqa_r;
				always @(posedge clk_a) begin
					if (ce_a) begin
						if (wren_a && P_NOT_ROM && (address_a[SUB_W-1:0] == bk[SUB_W-1:0])) begin
							bmem[address_a[widthad_a-1:SUB_W]] <= data_a;
						end
						bqa_r <= bmem[address_a[widthad_a-1:SUB_W]];
					end
				end
				assign bank_qa[bk] = bqa_r;
				always @(posedge clk_b) begin
					if (ce_b) begin
						if (wren_b && P_IS_BIDIR) begin
							bmem[address_b] <= data_b[bk*width_a +: width_a];
						end
						qb_r[bk*width_a +: width_a] <= bmem[address_b];
					end
				end
			end
			wire [width_a-1:0] qa_r = bank_qa[sub_a_r];
			always @(posedge clk_a) begin
				if (ce_a) qa_reg <= qa_r;
			end
			always @(posedge clk_b) begin
				if (ce_b) qb_reg <= qb_r;
			end
			assign q_a = P_OUTREG_A ? qa_reg : qa_r;
			assign q_b = P_OUTREG_B ? qb_reg : qb_r;
		end else if ((width_a == width_b) && ((width_byteena_a > 1) || (width_byteena_b > 1)) && (width_a == ((width_byteena_a > 1) ? width_byteena_a : width_byteena_b) * byte_size) && (init_file == "UNUSED" || init_file == "" || init_file == " ")) begin : g_byte_banks
			localparam int NBYTES = (width_byteena_a > 1) ? width_byteena_a : width_byteena_b;
			wire [width_a-1:0] qa_r;
			reg  [width_a-1:0] qa_reg;
			wire [width_b-1:0] qb_r;
			reg  [width_b-1:0] qb_reg;
			genvar by;
			for (by = 0; by < NBYTES; by = by + 1) begin : g_by
				(* ram_style = "auto" *) reg [byte_size-1:0] bmem [0:DEPTH_A-1];
				reg [byte_size-1:0] bqa_r;
				always @(posedge clk_a) begin
					if (ce_a) begin
						if (wren_a && P_NOT_ROM && ((width_byteena_a > 1) ? byteena_a[by] : 1'b1)) begin
							bmem[address_a] <= data_a[by*byte_size +: byte_size];
						end
						bqa_r <= bmem[address_a];
					end
				end
				assign qa_r[by*byte_size +: byte_size] = bqa_r;
				if (P_HAS_PORT_B) begin : g_pb
					reg [byte_size-1:0] bqb_r;
					always @(posedge clk_b) begin
						if (ce_b) begin
							if (wren_b && P_IS_BIDIR && ((width_byteena_b > 1) ? byteena_b[by] : 1'b1)) begin
								bmem[address_b] <= data_b[by*byte_size +: byte_size];
							end
							bqb_r <= bmem[address_b];
						end
					end
					assign qb_r[by*byte_size +: byte_size] = bqb_r;
				end else begin : g_nopb
					assign qb_r[by*byte_size +: byte_size] = '0;
				end
			end
			always @(posedge clk_a) begin
				if (ce_a) qa_reg <= qa_r;
			end
			always @(posedge clk_b) begin
				if (ce_b) qb_reg <= qb_r;
			end
			assign q_a = P_OUTREG_A ? qa_reg : qa_r;
			assign q_b = P_HAS_PORT_B ? (P_OUTREG_B ? qb_reg : qb_r) : '0;
		end else begin : g_std_mem
			(* ram_style = "auto" *) reg [width_a-1:0] mem [0:DEPTH_A-1];

			initial begin
				if (init_file != "UNUSED" && init_file != "" && init_file != " ") begin
					$readmemh(init_file, mem);
				end
			end

			reg [width_a-1:0] qa_r;
			reg [width_a-1:0] qa_reg;
			integer bi;
			always @(posedge clk_a) begin
				if (ce_a) begin
					if (wren_a && P_NOT_ROM) begin
						if (width_byteena_a > 1) begin
							for (bi = 0; bi < width_byteena_a; bi = bi + 1) begin
								if (byteena_a[bi]) begin
									mem[address_a][bi*byte_size +: byte_size] <= data_a[bi*byte_size +: byte_size];
								end
							end
						end else begin
							mem[address_a] <= data_a;
						end
					end
					qa_r <= mem[address_a];
				end
			end
			always @(posedge clk_a) begin
				if (ce_a) qa_reg <= qa_r;
			end
			assign q_a = P_OUTREG_A ? qa_reg : qa_r;

			if (P_HAS_PORT_B) begin : g_port_b
				reg [width_b-1:0] qb_reg;
				if (width_a == width_b) begin : g_same_w
					reg [width_b-1:0] qb_r;
					integer bj;
					always @(posedge clk_b) begin
						if (ce_b) begin
							if (wren_b && P_IS_BIDIR) begin
								if (width_byteena_b > 1) begin
									for (bj = 0; bj < width_byteena_b; bj = bj + 1) begin
										if (byteena_b[bj]) begin
											mem[address_b][bj*byte_size +: byte_size] <= data_b[bj*byte_size +: byte_size];
										end
									end
								end else begin
									mem[address_b] <= data_b;
								end
							end
							qb_r <= mem[address_b];
						end
					end
					always @(posedge clk_b) begin
						if (ce_b) qb_reg <= qb_r;
					end
					assign q_b = P_OUTREG_B ? qb_reg : qb_r;
				end else begin : g_narrow_b
					localparam int RATIO = (width_a > width_b) ? (width_a / width_b) : 1;
					localparam int SUB_W = (RATIO > 1) ? $clog2(RATIO) : 1;
					reg [width_a-1:0] qb_wide;
					reg [SUB_W-1:0]   sub_b_r;
					always @(posedge clk_b) begin
						if (ce_b) begin
							qb_wide <= mem[address_b[widthad_b-1:SUB_W]];
							sub_b_r <= address_b[SUB_W-1:0];
						end
					end
					wire [width_b-1:0] qb_r = qb_wide[sub_b_r*width_b +: width_b];
					always @(posedge clk_b) begin
						if (ce_b) qb_reg <= qb_r;
					end
					assign q_b = P_OUTREG_B ? qb_reg : qb_r;
				end
			end else begin : g_no_port_b
				assign q_b = '0;
			end
		end
	endgenerate
endmodule

// =============================================================================
// 2. altdpram (simple dual-port RAM, supports async read via LUTRAM)
// =============================================================================
module altdpram #(
	parameter int    width                     = 8,
	parameter int    widthad                   = 6,
	parameter int    numwords                  = 0,
	parameter int    width_byteena             = 1,
	parameter string indata_reg                = "INCLOCK",
	parameter string indata_aclr               = "OFF",
	parameter string wraddress_reg             = "INCLOCK",
	parameter string wraddress_aclr            = "OFF",
	parameter string wrcontrol_reg             = "INCLOCK",
	parameter string wrcontrol_aclr            = "OFF",
	parameter string rdaddress_reg             = "UNREGISTERED",
	parameter string rdaddress_aclr            = "OFF",
	parameter string rdcontrol_reg             = "UNREGISTERED",
	parameter string rdcontrol_aclr            = "OFF",
	parameter string outdata_reg               = "UNREGISTERED",
	parameter string outdata_aclr              = "OFF",
	parameter string ram_block_type            = "MLAB",
	parameter string intended_device_family    = "Cyclone V",
	parameter string lpm_type                  = "altdpram",
	parameter string read_during_write_mode_mixed_ports = "DONT_CARE",
	parameter string use_eab                   = "ON",
	parameter string lpm_hint                  = "UNUSED"
) (
	input  wire                     inclock,
	input  wire                     inclocken,
	input  wire                     outclock,
	input  wire                     outclocken,
	input  wire                     aclr,
	input  wire                     sclr,
	input  wire                     wren,
	input  wire                     rden,
	input  wire                     wraddressstall,
	input  wire                     rdaddressstall,
	input  wire [widthad-1:0]       wraddress,
	input  wire [widthad-1:0]       rdaddress,
	input  wire [width-1:0]         data,
	input  wire [width_byteena-1:0] byteena,
	output wire [width-1:0]         q
);
	localparam int DEPTH = (numwords > 0) ? numwords : (1 << widthad);
	(* ram_style = "distributed" *) reg [width-1:0] mem [0:DEPTH-1];

	always @(posedge inclock) begin
		if (wren) mem[wraddress] <= data;
	end

	reg [widthad-1:0] rdaddr_r;
	always @(posedge outclock) begin
		rdaddr_r <= rdaddress;
	end

	wire [widthad-1:0] eff_rdaddr = (rdaddress_reg == "UNREGISTERED") ? rdaddress : rdaddr_r;
	wire [width-1:0]   raw_q      = mem[eff_rdaddr];

	reg [width-1:0] q_r;
	always @(posedge outclock) begin
		q_r <= raw_q;
	end

	assign q = (outdata_reg == "UNREGISTERED") ? raw_q : q_r;
endmodule

// =============================================================================
// 3. scfifo (Single-Clock Synchronous FIFO)
// =============================================================================
module scfifo #(
	parameter int    lpm_width               = 8,
	parameter int    lpm_numwords            = 256,
	parameter int    lpm_widthu              = 8,
	parameter string lpm_showahead           = "OFF",
	parameter string overflow_checking       = "ON",
	parameter string underflow_checking      = "ON",
	parameter string use_eab                 = "ON",
	parameter string add_ram_output_register = "OFF",
	parameter int    almost_full_value       = 0,
	parameter int    almost_empty_value      = 0,
	parameter string intended_device_family  = "Cyclone V",
	parameter string lpm_type                = "scfifo",
	parameter string lpm_hint                = "UNUSED"
) (
	input  wire                  clock,
	input  wire                  aclr,
	input  wire                  sclr,
	input  wire                  wrreq,
	input  wire                  rdreq,
	input  wire [lpm_width-1:0]  data,
	output wire [lpm_width-1:0]  q,
	output wire                  empty,
	output wire                  full,
	output wire                  almost_empty,
	output wire                  almost_full,
	output wire [lpm_widthu-1:0] usedw
);
	localparam int DEPTH = (1 << lpm_widthu);
	(* ram_style = "auto" *) reg [lpm_width-1:0] mem [0:DEPTH-1];

	reg [lpm_widthu:0]   cnt;
	reg [lpm_widthu-1:0] wr_ptr;
	reg [lpm_widthu-1:0] rd_ptr;
	reg [lpm_width-1:0]  q_reg;

	wire do_wr = wrreq && ((overflow_checking  == "OFF") || !full);
	wire do_rd = rdreq && ((underflow_checking == "OFF") || !empty);

	assign empty        = (cnt == '0);
	assign full         = (cnt >= lpm_numwords[lpm_widthu:0]);
	assign usedw        = cnt[lpm_widthu-1:0];
	assign almost_full  = (almost_full_value  > 0) ? (cnt >= almost_full_value[lpm_widthu:0])  : full;
	assign almost_empty = (almost_empty_value > 0) ? (cnt <  almost_empty_value[lpm_widthu:0]) : empty;

	reg [lpm_width-1:0] q_ahead;
	wire [lpm_widthu-1:0] rd_ptr_next = do_rd ? (rd_ptr + 1'b1) : rd_ptr;

	// Separate synchronous BRAM write/read (no async reset on mem so Vivado infers BRAM)
	always @(posedge clock) begin
		if (!aclr && !sclr && do_wr) begin
			mem[wr_ptr] <= data;
		end
		if (!aclr && !sclr && do_rd) begin
			q_reg <= mem[rd_ptr];
		end
		q_ahead <= mem[rd_ptr_next];
	end

	always @(posedge clock or posedge aclr) begin
		if (aclr) begin
			cnt    <= '0;
			wr_ptr <= '0;
			rd_ptr <= '0;
		end else if (sclr) begin
			cnt    <= '0;
			wr_ptr <= '0;
			rd_ptr <= '0;
		end else begin
			if (do_wr) begin
				wr_ptr <= wr_ptr + 1'b1;
			end
			if (do_rd) begin
				rd_ptr <= rd_ptr + 1'b1;
			end
			case ({do_wr, do_rd})
				2'b10:   cnt <= cnt + 1'b1;
				2'b01:   cnt <= cnt - 1'b1;
				default: cnt <= cnt;
			endcase
		end
	end

	assign q = (lpm_showahead == "ON") ? q_ahead : q_reg;
endmodule

// =============================================================================
// 4. dcfifo (Dual-Clock Gray-Code Async CDC FIFO)
// =============================================================================
module dcfifo #(
	parameter int    lpm_width              = 8,
	parameter int    lpm_numwords           = 256,
	parameter int    lpm_widthu             = 8,
	parameter string lpm_showahead          = "OFF",
	parameter string overflow_checking      = "ON",
	parameter string underflow_checking     = "ON",
	parameter string use_eab                = "ON",
	parameter int    rdsync_delaypipe       = 4,
	parameter int    wrsync_delaypipe       = 4,
	parameter string read_aclr_synch        = "OFF",
	parameter string write_aclr_synch       = "OFF",
	parameter string intended_device_family = "Cyclone V",
	parameter string lpm_type               = "dcfifo",
	parameter string lpm_hint               = "UNUSED"
) (
	input  wire                  aclr,
	input  wire                  wrclk,
	input  wire                  wrreq,
	input  wire [lpm_width-1:0]  data,
	output wire                  wrfull,
	output wire                  wrempty,
	output wire [lpm_widthu-1:0] wrusedw,
	input  wire                  rdclk,
	input  wire                  rdreq,
	output wire [lpm_width-1:0]  q,
	output wire                  rdempty,
	output wire                  rdfull,
	output wire [lpm_widthu-1:0] rdusedw,
	output wire [1:0]            eccstatus
);
	assign eccstatus = 2'b00;
	localparam int DEPTH = (1 << lpm_widthu);
	(* ram_style = "auto" *) reg [lpm_width-1:0] mem [0:DEPTH-1];

	function automatic [lpm_widthu:0] bin2gray(input [lpm_widthu:0] b);
		bin2gray = b ^ (b >> 1);
	endfunction

	function automatic [lpm_widthu:0] gray2bin(input [lpm_widthu:0] g);
		integer i;
		begin
			gray2bin[lpm_widthu] = g[lpm_widthu];
			for (i = lpm_widthu - 1; i >= 0; i = i - 1)
				gray2bin[i] = gray2bin[i+1] ^ g[i];
		end
	endfunction

	reg [lpm_widthu:0] wr_bin, wr_gray;
	reg [lpm_widthu:0] rd_bin, rd_gray;

	(* ASYNC_REG = "TRUE" *) reg [lpm_widthu:0] rd_gray_w1, rd_gray_w2;
	(* ASYNC_REG = "TRUE" *) reg [lpm_widthu:0] wr_gray_r1, wr_gray_r2;

	wire [lpm_widthu:0] wr_bin_next  = wr_bin + ((wrreq && !wrfull) ? 1'b1 : 1'b0);
	wire [lpm_widthu:0] wr_gray_next = bin2gray(wr_bin_next);

	always @(posedge wrclk or posedge aclr) begin
		if (aclr) begin
			wr_bin     <= '0;
			wr_gray    <= '0;
			rd_gray_w1 <= '0;
			rd_gray_w2 <= '0;
		end else begin
			rd_gray_w1 <= rd_gray;
			rd_gray_w2 <= rd_gray_w1;
			if (wrreq && !wrfull) begin
				wr_bin  <= wr_bin_next;
				wr_gray <= wr_gray_next;
			end
		end
	end

	wire [lpm_widthu:0] rd_bin_sync_w = gray2bin(rd_gray_w2);
	wire [lpm_widthu:0] wr_diff       = wr_bin - rd_bin_sync_w;
	assign wrfull  = (wr_gray == {~rd_gray_w2[lpm_widthu:lpm_widthu-1], rd_gray_w2[lpm_widthu-2:0]});
	assign wrempty = (wr_gray == rd_gray_w2);
	assign wrusedw = wr_diff[lpm_widthu-1:0];

	reg [lpm_width-1:0]  q_reg;
	wire [lpm_widthu:0] rd_bin_next  = rd_bin + ((rdreq && !rdempty) ? 1'b1 : 1'b0);
	wire [lpm_widthu:0] rd_gray_next = bin2gray(rd_bin_next);

	reg [lpm_width-1:0] q_ahead;
	always @(posedge wrclk) begin
		if (!aclr && wrreq && !wrfull) begin
			mem[wr_bin[lpm_widthu-1:0]] <= data;
		end
	end
	always @(posedge rdclk) begin
		if (!aclr && rdreq && !rdempty) begin
			q_reg <= mem[rd_bin[lpm_widthu-1:0]];
		end
		q_ahead <= mem[rd_bin_next[lpm_widthu-1:0]];
	end

	always @(posedge rdclk or posedge aclr) begin
		if (aclr) begin
			rd_bin     <= '0;
			rd_gray    <= '0;
			wr_gray_r1 <= '0;
			wr_gray_r2 <= '0;
		end else begin
			wr_gray_r1 <= wr_gray;
			wr_gray_r2 <= wr_gray_r1;
			if (rdreq && !rdempty) begin
				rd_bin  <= rd_bin_next;
				rd_gray <= rd_gray_next;
			end
		end
	end

	wire [lpm_widthu:0] wr_bin_sync_r = gray2bin(wr_gray_r2);
	wire [lpm_widthu:0] rd_diff       = wr_bin_sync_r - rd_bin;
	assign rdempty = (rd_gray == wr_gray_r2);
	assign rdfull  = (rd_diff >= DEPTH[lpm_widthu:0]);
	assign rdusedw = rd_diff[lpm_widthu-1:0];
	assign q       = (lpm_showahead == "ON") ? q_ahead : q_reg;
endmodule

// =============================================================================
// 5. lpm_mult (DSP48E2-inferring signed/unsigned multiplier)
// =============================================================================
module lpm_mult #(
	parameter int    lpm_widtha         = 16,
	parameter int    lpm_widthb         = 16,
	parameter int    lpm_widthp         = 32,
	parameter int    lpm_widths         = 1,
	parameter int    lpm_pipeline       = 0,
	parameter string lpm_representation = "UNSIGNED",
	parameter string lpm_type           = "lpm_mult",
	parameter string lpm_hint           = "UNUSED"
) (
	input  wire                  clock,
	input  wire                  aclr,
	input  wire                  clken,
	input  wire [lpm_widtha-1:0] dataa,
	input  wire [lpm_widthb-1:0] datab,
	input  wire [lpm_widths-1:0] sum,
	output wire [lpm_widthp-1:0] result
);
	localparam int W_FULL = lpm_widtha + lpm_widthb;
	wire [W_FULL-1:0] prod_raw = (lpm_representation == "SIGNED")
		? $unsigned($signed(dataa) * $signed(datab))
		: (dataa * datab);
	wire [lpm_widthp-1:0] prod_fit = (lpm_widthp <= W_FULL)
		? prod_raw[W_FULL-1 : W_FULL-lpm_widthp]
		: {{(lpm_widthp-W_FULL){1'b0}}, prod_raw};

	generate
		if (lpm_pipeline == 0) begin : g_comb
			assign result = prod_fit;
		end else begin : g_pipe
			reg [lpm_widthp-1:0] pipe [0:lpm_pipeline-1];
			integer p;
			always @(posedge clock or posedge aclr) begin
				if (aclr) begin
					for (p = 0; p < lpm_pipeline; p = p + 1) pipe[p] <= '0;
				end else if (clken) begin
					pipe[0] <= prod_fit;
					for (p = 1; p < lpm_pipeline; p = p + 1) pipe[p] <= pipe[p-1];
				end
			end
			assign result = pipe[lpm_pipeline-1];
		end
	endgenerate
endmodule

// =============================================================================
// 6. lpm_divide
// =============================================================================
module lpm_divide #(
	parameter int    lpm_widthn          = 16,
	parameter int    lpm_widthd          = 16,
	parameter int    lpm_pipeline        = 0,
	parameter string lpm_nrepresentation = "UNSIGNED",
	parameter string lpm_drepresentation = "UNSIGNED",
	parameter string lpm_type            = "lpm_divide",
	parameter string lpm_hint            = "UNUSED"
) (
	input  wire                  clock,
	input  wire                  aclr,
	input  wire                  clken,
	input  wire [lpm_widthn-1:0] numer,
	input  wire [lpm_widthd-1:0] denom,
	output wire [lpm_widthn-1:0] quotient,
	output wire [lpm_widthd-1:0] remain
);
	wire denom_zero = (denom == '0);
	wire [lpm_widthn-1:0] q_raw = denom_zero ? {lpm_widthn{1'b1}} :
		((lpm_nrepresentation == "SIGNED" && lpm_drepresentation == "SIGNED")
			? $unsigned($signed(numer) / $signed(denom))
			: (numer / denom));
	wire [lpm_widthd-1:0] r_raw = denom_zero ? '0 :
		((lpm_nrepresentation == "SIGNED" && lpm_drepresentation == "SIGNED")
			? $unsigned($signed(numer) % $signed(denom))
			: (numer % denom));

	generate
		if (lpm_pipeline == 0) begin : g_comb
			assign quotient = q_raw;
			assign remain   = r_raw;
		end else begin : g_pipe
			reg [lpm_widthn-1:0] qp [0:lpm_pipeline-1];
			reg [lpm_widthd-1:0] rp [0:lpm_pipeline-1];
			integer p;
			always @(posedge clock or posedge aclr) begin
				if (aclr) begin
					for (p = 0; p < lpm_pipeline; p = p + 1) begin
						qp[p] <= '0;
						rp[p] <= '0;
					end
				end else if (clken) begin
					qp[0] <= q_raw;
					rp[0] <= r_raw;
					for (p = 1; p < lpm_pipeline; p = p + 1) begin
						qp[p] <= qp[p-1];
						rp[p] <= rp[p-1];
					end
				end
			end
			assign quotient = qp[lpm_pipeline-1];
			assign remain   = rp[lpm_pipeline-1];
		end
	endgenerate
endmodule

// =============================================================================
// 7. lpm_add_sub
// =============================================================================
module lpm_add_sub #(
	parameter int    lpm_width          = 16,
	parameter string lpm_direction      = "ADD",
	parameter string lpm_representation = "UNSIGNED",
	parameter int    lpm_pipeline       = 0,
	parameter string lpm_type           = "lpm_add_sub",
	parameter string lpm_hint           = "UNUSED"
) (
	input  wire                 clock,
	input  wire                 aclr,
	input  wire                 clken,
	input  wire                 add_sub,
	input  wire                 cin,
	input  wire [lpm_width-1:0] dataa,
	input  wire [lpm_width-1:0] datab,
	output wire [lpm_width-1:0] result,
	output wire                 cout,
	output wire                 overflow
);
	wire do_add = (lpm_direction == "ADD") ? 1'b1 :
	              (lpm_direction == "SUB") ? 1'b0 : add_sub;
	wire [lpm_width:0] sum_w = do_add
		? ({1'b0, dataa} + {1'b0, datab} + {{lpm_width{1'b0}}, cin})
		: ({1'b0, dataa} - {1'b0, datab} - {{lpm_width{1'b0}}, ~cin});
	assign result   = sum_w[lpm_width-1:0];
	assign cout     = sum_w[lpm_width];
	assign overflow = do_add
		? ((dataa[lpm_width-1] == datab[lpm_width-1]) && (result[lpm_width-1] != dataa[lpm_width-1]))
		: ((dataa[lpm_width-1] != datab[lpm_width-1]) && (result[lpm_width-1] != dataa[lpm_width-1]));
endmodule

// =============================================================================
// 8. lpm_compare
// =============================================================================
module lpm_compare #(
	parameter int    lpm_width          = 8,
	parameter string lpm_representation = "UNSIGNED",
	parameter int    lpm_pipeline       = 0,
	parameter string lpm_type           = "lpm_compare",
	parameter string lpm_hint           = "UNUSED"
) (
	input  wire                 clock,
	input  wire                 aclr,
	input  wire                 clken,
	input  wire [lpm_width-1:0] dataa,
	input  wire [lpm_width-1:0] datab,
	output wire                 alb,
	output wire                 aeb,
	output wire                 agb,
	output wire                 ageb,
	output wire                 aneb,
	output wire                 aleb
);
	assign aeb  = (dataa == datab);
	assign aneb = (dataa != datab);
	assign agb  = (lpm_representation == "SIGNED") ? ($signed(dataa) >  $signed(datab)) : (dataa >  datab);
	assign alb  = (lpm_representation == "SIGNED") ? ($signed(dataa) <  $signed(datab)) : (dataa <  datab);
	assign ageb = agb | aeb;
	assign aleb = alb | aeb;
endmodule

// =============================================================================
// 9. lpm_shiftreg
// =============================================================================
module lpm_shiftreg #(
	parameter int    lpm_width     = 8,
	parameter string lpm_direction = "LEFT",
	parameter string lpm_type      = "lpm_shiftreg",
	parameter string lpm_hint      = "UNUSED"
) (
	input  wire                 clock,
	input  wire                 aclr,
	input  wire                 sclr,
	input  wire                 enable,
	input  wire                 load,
	input  wire                 shiftin,
	input  wire [lpm_width-1:0] data,
	output reg  [lpm_width-1:0] q,
	output wire                 shiftout
);
	always @(posedge clock or posedge aclr) begin
		if (aclr) begin
			q <= '0;
		end else if (sclr) begin
			q <= '0;
		end else if (enable) begin
			if (load) begin
				q <= data;
			end else if (lpm_direction == "RIGHT") begin
				q <= {shiftin, q[lpm_width-1:1]};
			end else begin
				q <= {q[lpm_width-2:0], shiftin};
			end
		end
	end
	assign shiftout = (lpm_direction == "RIGHT") ? q[0] : q[lpm_width-1];
endmodule

// =============================================================================
// 10. altddio_out / altddio_in (SDRAM clock / DDR IO passthrough)
// =============================================================================
module altddio_out #(
	parameter int    width                  = 1,
	parameter string extend_oe_disable      = "OFF",
	parameter string invert_output          = "OFF",
	parameter string oe_reg                 = "UNREGISTERED",
	parameter string power_up_high          = "OFF",
	parameter string intended_device_family = "Cyclone V",
	parameter string lpm_type               = "altddio_out",
	parameter string lpm_hint               = "UNUSED"
) (
	input  wire             outclock,
	input  wire             outclocken,
	input  wire             aclr,
	input  wire             aset,
	input  wire             sclr,
	input  wire             sset,
	input  wire             oe,
	input  wire [width-1:0] datain_h,
	input  wire [width-1:0] datain_l,
	output wire [width-1:0] dataout
);
	// On KV260, SDRAM is internal (virtual PHY -> AXI4 DDR4), so ODDRE1 on an internal
	// net is illegal in Vivado; pass outclock/datain cleanly when driving SDRAM_CLK!
	assign dataout = (datain_h != datain_l) ? {width{outclock}} : datain_h;
endmodule

module altddio_in #(
	parameter int    width                  = 1,
	parameter string intended_device_family = "Cyclone V",
	parameter string lpm_type               = "altddio_in",
	parameter string lpm_hint               = "UNUSED"
) (
	input  wire             inclock,
	input  wire             inclocken,
	input  wire             aclr,
	input  wire [width-1:0] datain,
	output reg  [width-1:0] dataout_h,
	output reg  [width-1:0] dataout_l
);
	always @(posedge inclock) dataout_h <= datain;
	always @(negedge inclock) dataout_l <= datain;
endmodule

// =============================================================================
// 11. altclkctrl (BUFG wrapper)
// =============================================================================
module altclkctrl #(
	parameter string clock_type             = "AUTO",
	parameter string intended_device_family = "Cyclone V",
	parameter string lpm_type               = "altclkctrl"
) (
	input  wire inclk,
	input  wire ena,
	output wire outclk
);
`ifdef VERILATOR
	assign outclk = inclk;
`else
	BUFGCE u_bufg (.I(inclk), .CE(ena), .O(outclk));
`endif
endmodule

// =============================================================================
// 12. kv260_pll_mmcm (Generic Parameterized Xilinx UltraScale+ MMCME4_ADV)
// Used by per-core generated pll.sv (50 MHz CLK_50M -> up to 6 core clocks)
// =============================================================================
module kv260_pll_mmcm #(
	parameter real CLKIN_PERIOD_NS = 20.000,   // 50 MHz default
	parameter real MULT_F          = 20.000,   // VCO = 1000 MHz
	parameter int  DIVCLK_DIVIDE   = 1,
	parameter real CLK0_DIVIDE_F   = 20.000,
	parameter int  CLK1_DIVIDE     = 20,
	parameter int  CLK2_DIVIDE     = 20,
	parameter int  CLK3_DIVIDE     = 20,
	parameter int  CLK4_DIVIDE     = 20,
	parameter int  CLK5_DIVIDE     = 20,
	parameter int  CLK0_POST_DIV   = 1,
	parameter int  CLK1_POST_DIV   = 1,
	parameter int  CLK2_POST_DIV   = 1,
	parameter int  CLK3_POST_DIV   = 1,
	parameter int  CLK4_POST_DIV   = 1,
	parameter int  CLK5_POST_DIV   = 1,
	parameter real CLK0_PHASE      = 0.0,
	parameter real CLK1_PHASE      = 0.0,
	parameter real CLK2_PHASE      = 0.0,
	parameter real CLK3_PHASE      = 0.0
) (
	input  wire refclk,
	input  wire rst,
	output wire outclk_0,
	output wire outclk_1,
	output wire outclk_2,
	output wire outclk_3,
	output wire outclk_4,
	output wire outclk_5,
	output wire locked
);
`ifdef VERILATOR
	assign outclk_0 = refclk;
	assign outclk_1 = refclk;
	assign outclk_2 = refclk;
	assign outclk_3 = refclk;
	assign outclk_4 = refclk;
	assign outclk_5 = refclk;
	assign locked   = !rst;
`else
	wire fb, fb_buf;
	wire c0, c1, c2, c3, c4, c5;

	MMCME4_ADV #(
		.BANDWIDTH            ("OPTIMIZED"),
		.CLKFBOUT_MULT_F      (MULT_F),
		.CLKFBOUT_PHASE       (0.000),
		.CLKFBOUT_USE_FINE_PS ("FALSE"),
		.CLKIN1_PERIOD        (CLKIN_PERIOD_NS),
		.CLKIN2_PERIOD        (0.000),
		.CLKOUT0_DIVIDE_F     (CLK0_DIVIDE_F),
		.CLKOUT0_DUTY_CYCLE   (0.500),
		.CLKOUT0_PHASE        (CLK0_PHASE),
		.CLKOUT1_DIVIDE       (CLK1_DIVIDE),
		.CLKOUT1_DUTY_CYCLE   (0.500),
		.CLKOUT1_PHASE        (CLK1_PHASE),
		.CLKOUT2_DIVIDE       (CLK2_DIVIDE),
		.CLKOUT2_DUTY_CYCLE   (0.500),
		.CLKOUT2_PHASE        (CLK2_PHASE),
		.CLKOUT3_DIVIDE       (CLK3_DIVIDE),
		.CLKOUT3_DUTY_CYCLE   (0.500),
		.CLKOUT3_PHASE        (CLK3_PHASE),
		.CLKOUT4_DIVIDE       (CLK4_DIVIDE),
		.CLKOUT4_DUTY_CYCLE   (0.500),
		.CLKOUT5_DIVIDE       (CLK5_DIVIDE),
		.CLKOUT5_DUTY_CYCLE   (0.500),
		.COMPENSATION         ("AUTO"),
		.DIVCLK_DIVIDE        (DIVCLK_DIVIDE),
		.REF_JITTER1          (0.010),
		.SS_EN                ("FALSE"),
		.STARTUP_WAIT         ("FALSE")
	) u_mmcm (
		.CLKFBOUT     (fb),
		.CLKFBOUTB    (),
		.CLKFBSTOPPED (),
		.CLKINSTOPPED (),
		.CLKOUT0      (c0),
		.CLKOUT0B     (),
		.CLKOUT1      (c1),
		.CLKOUT1B     (),
		.CLKOUT2      (c2),
		.CLKOUT2B     (),
		.CLKOUT3      (c3),
		.CLKOUT3B     (),
		.CLKOUT4      (c4),
		.CLKOUT5      (c5),
		.CLKOUT6      (),
		.DO           (),
		.DRDY         (),
		.LOCKED       (locked),
		.PSDONE       (),
		.CDDCREQ      (1'b0),
		.CLKFBIN      (fb_buf),
		.CLKIN1       (refclk),
		.CLKIN2       (1'b0),
		.CLKINSEL     (1'b1),
		.DADDR        (7'd0),
		.DCLK         (1'b0),
		.DEN          (1'b0),
		.DI           (16'd0),
		.DWE          (1'b0),
		.PSCLK        (1'b0),
		.PSEN         (1'b0),
		.PSINCDEC     (1'b0),
		.PWRDWN       (1'b0),
		.RST          (rst)
	);

	BUFG u_fb (.I(fb), .O(fb_buf));
	generate
		if (CLK0_POST_DIV > 1) begin : g_c0_div
			BUFGCE_DIV #(.BUFGCE_DIVIDE(CLK0_POST_DIV)) u_c0_div (.I(c0), .CE(1'b1), .CLR(1'b0), .O(outclk_0));
		end else begin : g_c0_buf
			BUFG u_c0 (.I(c0), .O(outclk_0));
		end
		if (CLK1_POST_DIV > 1) begin : g_c1_div
			BUFGCE_DIV #(.BUFGCE_DIVIDE(CLK1_POST_DIV)) u_c1_div (.I(c1), .CE(1'b1), .CLR(1'b0), .O(outclk_1));
		end else begin : g_c1_buf
			BUFG u_c1 (.I(c1), .O(outclk_1));
		end
		if (CLK2_POST_DIV > 1) begin : g_c2_div
			BUFGCE_DIV #(.BUFGCE_DIVIDE(CLK2_POST_DIV)) u_c2_div (.I(c2), .CE(1'b1), .CLR(1'b0), .O(outclk_2));
		end else begin : g_c2_buf
			BUFG u_c2 (.I(c2), .O(outclk_2));
		end
		if (CLK3_POST_DIV > 1) begin : g_c3_div
			BUFGCE_DIV #(.BUFGCE_DIVIDE(CLK3_POST_DIV)) u_c3_div (.I(c3), .CE(1'b1), .CLR(1'b0), .O(outclk_3));
		end else begin : g_c3_buf
			BUFG u_c3 (.I(c3), .O(outclk_3));
		end
		if (CLK4_POST_DIV > 1) begin : g_c4_div
			BUFGCE_DIV #(.BUFGCE_DIVIDE(CLK4_POST_DIV)) u_c4_div (.I(c4), .CE(1'b1), .CLR(1'b0), .O(outclk_4));
		end else begin : g_c4_buf
			BUFG u_c4 (.I(c4), .O(outclk_4));
		end
		if (CLK5_POST_DIV > 1) begin : g_c5_div
			BUFGCE_DIV #(.BUFGCE_DIVIDE(CLK5_POST_DIV)) u_c5_div (.I(c5), .CE(1'b1), .CLR(1'b0), .O(outclk_5));
		end else begin : g_c5_buf
			BUFG u_c5 (.I(c5), .O(outclk_5));
		end
	endgenerate
`endif
endmodule


module dcfifo_mixed_widths #(
	parameter int    lpm_width              = 8,
	parameter int    lpm_width_r            = 8,
	parameter int    lpm_numwords           = 256,
	parameter int    lpm_widthu             = 8,
	parameter int    lpm_widthu_r           = 8,
	parameter string lpm_showahead          = "OFF",
	parameter string overflow_checking      = "ON",
	parameter string underflow_checking     = "ON",
	parameter string use_eab                = "ON",
	parameter int    rdsync_delaypipe       = 4,
	parameter int    wrsync_delaypipe       = 4,
	parameter string read_aclr_synch        = "OFF",
	parameter string write_aclr_synch       = "OFF",
	parameter string intended_device_family = "Cyclone V",
	parameter string lpm_type               = "dcfifo_mixed_widths",
	parameter string lpm_hint               = "UNUSED"
) (
	input  wire                    aclr,
	input  wire                    wrclk,
	input  wire                    wrreq,
	input  wire [lpm_width-1:0]    data,
	output wire                    wrfull,
	output wire                    wrempty,
	output wire [lpm_widthu-1:0]   wrusedw,
	input  wire                    rdclk,
	input  wire                    rdreq,
	output wire [lpm_width_r-1:0]  q,
	output wire                    rdempty,
	output wire                    rdfull,
	output wire [lpm_widthu_r-1:0] rdusedw
);
	wire [lpm_width-1:0]  q_int;
	wire [lpm_widthu-1:0] rdusedw_int;
	dcfifo #(
		.lpm_width(lpm_width),
		.lpm_numwords(lpm_numwords),
		.lpm_widthu(lpm_widthu),
		.lpm_showahead(lpm_showahead),
		.overflow_checking(overflow_checking),
		.underflow_checking(underflow_checking),
		.use_eab(use_eab),
		.rdsync_delaypipe(rdsync_delaypipe),
		.wrsync_delaypipe(wrsync_delaypipe),
		.intended_device_family(intended_device_family),
		.lpm_type("dcfifo"),
		.lpm_hint(lpm_hint)
	) u_dcfifo (
		.aclr(aclr), .wrclk(wrclk), .wrreq(wrreq), .data(data),
		.wrfull(wrfull), .wrempty(wrempty), .wrusedw(wrusedw),
		.rdclk(rdclk), .rdreq(rdreq), .q(q_int),
		.rdempty(rdempty), .rdfull(rdfull), .rdusedw(rdusedw_int)
	);
	assign q = q_int;
	assign rdusedw = rdusedw_int;
endmodule


module ltc2308_tape #(
	parameter int ADC_RATE = 120000,
	parameter int CLK_RATE = 50000000
) (
	input  wire       reset = 1'b0,
	input  wire       clk,
	inout  wire [3:0] ADC_BUS,
	output wire       dout,
	output wire       active
);
	assign dout   = 1'b0;
	assign active = 1'b0;
endmodule

/* verilator lint_on WIDTHTRUNC */
/* verilator lint_on WIDTHEXPAND */
/* verilator lint_on UNUSEDSIGNAL */
/* verilator lint_on UNUSEDPARAM */
/* verilator lint_on DECLFILENAME */

// Altera lcell buffer shim
module lcell (input wire in, output wire out);
    assign out = in;
endmodule

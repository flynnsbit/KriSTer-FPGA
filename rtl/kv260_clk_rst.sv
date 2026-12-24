// KV260 clocks and resets for the Dirt Fox / Namco System 2 port.
// Replaces Intel pll_ns2.v.
//   pl_clk0 : 100 MHz PL clock from the PS
//   pl_clk1 : 100 MHz PL clock from the PS (multiplied by u_mmcm_dp to 148.5 MHz)
//   clk_sys : 49.152542 MHz board clock (+11 ppm)
//   clk_dp  : 148.500 MHz CEA-861 1080p60 pixel clock (59.9994 Hz on 99.999 MHz ref)
`timescale 1ns/1ps
module kv260_clk_rst (
	input  wire pl_clk0,
	input  wire pl_clk1,
	input  wire pl_resetn,
	output wire clk_sys,
	output wire clk_dp,
	output wire rst_sys,
	output wire rst_dp,
	output wire pll_locked
);

`ifdef VERILATOR
	assign clk_sys = pl_clk0;
	assign clk_dp  = pl_clk1;

	reg [3:0] sys_rel = 4'd0;
	reg [3:0] dp_rel  = 4'd0;
	reg       rst_sys_r = 1'b1;
	reg       rst_dp_r  = 1'b1;
	reg       locked_r  = 1'b0;

	always @(posedge clk_sys) begin
		if (!pl_resetn) begin
			sys_rel   <= 4'd0;
			rst_sys_r <= 1'b1;
			locked_r  <= 1'b0;
		end else if (sys_rel != 4'd15) begin
			sys_rel   <= sys_rel + 4'd1;
			rst_sys_r <= 1'b1;
			locked_r  <= 1'b0;
		end else begin
			rst_sys_r <= 1'b0;
			locked_r  <= 1'b1;
		end
	end

	always @(posedge clk_dp) begin
		if (!pl_resetn) begin
			dp_rel   <= 4'd0;
			rst_dp_r <= 1'b1;
		end else if (dp_rel != 4'd15) begin
			dp_rel   <= dp_rel + 4'd1;
			rst_dp_r <= 1'b1;
		end else begin
			rst_dp_r <= 1'b0;
		end
	end

	assign rst_sys    = rst_sys_r;
	assign rst_dp     = rst_dp_r;
	assign pll_locked = locked_r;

`else
	wire clk_sys_mmcm, clk_fb, clk_fb_buf, locked_mmcm, clk_sys_buf;
	wire clk_dp_mmcm, clk_dp_fb, clk_dp_fb_buf, locked_dp, clk_dp_buf;

	// 100 MHz * 10.875 / 1 / 22.125 = 49.152542 MHz (+11 ppm). VCO = 1087.5 MHz.
	MMCME4_ADV #(
		.BANDWIDTH            ("OPTIMIZED"),
		.CLKFBOUT_MULT_F      (10.875),
		.CLKFBOUT_PHASE       (0.000),
		.CLKFBOUT_USE_FINE_PS ("FALSE"),
		.CLKIN1_PERIOD        (10.000),
		.CLKIN2_PERIOD        (0.000),
		.CLKOUT0_DIVIDE_F     (22.125),
		.CLKOUT0_DUTY_CYCLE   (0.500),
		.CLKOUT0_PHASE        (0.000),
		.CLKOUT0_USE_FINE_PS  ("FALSE"),
		.COMPENSATION         ("AUTO"),
		.DIVCLK_DIVIDE        (1),
		.IS_CLKINSEL_INVERTED (1'b0),
		.IS_PSEN_INVERTED     (1'b0),
		.IS_PSINCDEC_INVERTED (1'b0),
		.IS_PWRDWN_INVERTED   (1'b0),
		.IS_RST_INVERTED      (1'b1),
		.REF_JITTER1          (0.010),
		.REF_JITTER2          (0.010),
		.SS_EN                ("FALSE"),
		.STARTUP_WAIT         ("FALSE")
	) u_mmcm (
		.CLKFBOUT     (clk_fb),
		.CLKFBOUTB    (),
		.CLKFBSTOPPED (),
		.CLKINSTOPPED (),
		.CLKOUT0      (clk_sys_mmcm),
		.CLKOUT0B     (),
		.CLKOUT1      (),
		.CLKOUT1B     (),
		.CLKOUT2      (),
		.CLKOUT2B     (),
		.CLKOUT3      (),
		.CLKOUT3B     (),
		.CLKOUT4      (),
		.CLKOUT5      (),
		.CLKOUT6      (),
		.DO           (),
		.DRDY         (),
		.LOCKED       (locked_mmcm),
		.PSDONE       (),
		.CDDCREQ      (1'b0),
		.CLKFBIN      (clk_fb_buf),
		.CLKIN1       (pl_clk0),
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
		.RST          (pl_resetn)
	);

	// 100 MHz * 74.250 / 5 / 10.000 = 148.500000 MHz exact (59.9994 Hz on 99.999 MHz ref). VCO = 1485 MHz.
	MMCME4_ADV #(
		.BANDWIDTH            ("OPTIMIZED"),
		.CLKFBOUT_MULT_F      (74.250),
		.CLKFBOUT_PHASE       (0.000),
		.CLKFBOUT_USE_FINE_PS ("FALSE"),
		.CLKIN1_PERIOD        (10.000),
		.CLKIN2_PERIOD        (0.000),
		.CLKOUT0_DIVIDE_F     (10.000),
		.CLKOUT0_DUTY_CYCLE   (0.500),
		.CLKOUT0_PHASE        (0.000),
		.CLKOUT0_USE_FINE_PS  ("FALSE"),
		.COMPENSATION         ("AUTO"),
		.DIVCLK_DIVIDE        (5),
		.IS_CLKINSEL_INVERTED (1'b0),
		.IS_PSEN_INVERTED     (1'b0),
		.IS_PSINCDEC_INVERTED (1'b0),
		.IS_PWRDWN_INVERTED   (1'b0),
		.IS_RST_INVERTED      (1'b1),
		.REF_JITTER1          (0.010),
		.REF_JITTER2          (0.010),
		.SS_EN                ("FALSE"),
		.STARTUP_WAIT         ("FALSE")
	) u_mmcm_dp (
		.CLKFBOUT     (clk_dp_fb),
		.CLKFBOUTB    (),
		.CLKFBSTOPPED (),
		.CLKINSTOPPED (),
		.CLKOUT0      (clk_dp_mmcm),
		.CLKOUT0B     (),
		.CLKOUT1      (),
		.CLKOUT1B     (),
		.CLKOUT2      (),
		.CLKOUT2B     (),
		.CLKOUT3      (),
		.CLKOUT3B     (),
		.CLKOUT4      (),
		.CLKOUT5      (),
		.CLKOUT6      (),
		.DO           (),
		.DRDY         (),
		.LOCKED       (locked_dp),
		.PSDONE       (),
		.CDDCREQ      (1'b0),
		.CLKFBIN      (clk_dp_fb_buf),
		.CLKIN1       (pl_clk1),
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
		.RST          (pl_resetn)
	);

	BUFG u_bufg_fb    (.I(clk_fb),       .O(clk_fb_buf));
	BUFG u_bufg_sys   (.I(clk_sys_mmcm), .O(clk_sys_buf));
	BUFG u_bufg_dp_fb (.I(clk_dp_fb),    .O(clk_dp_fb_buf));
	BUFG u_bufg_dp    (.I(clk_dp_mmcm),  .O(clk_dp_buf));

	assign clk_sys    = clk_sys_buf;
	assign clk_dp     = clk_dp_buf;
	assign pll_locked = locked_mmcm & locked_dp;

	(* ASYNC_REG = "TRUE" *) reg [2:0] sys_lock_s = 3'b000;
	(* ASYNC_REG = "TRUE" *) reg [2:0] dp_lock_s  = 3'b000;
	reg [3:0] sys_rel = 4'd0;
	reg [3:0] dp_rel  = 4'd0;
	reg       rst_sys_r = 1'b1;
	reg       rst_dp_r  = 1'b1;

	always @(posedge clk_sys or negedge pl_resetn) begin
		if (!pl_resetn) begin
			sys_lock_s <= 3'b000;
			sys_rel    <= 4'd0;
			rst_sys_r  <= 1'b1;
		end else begin
			sys_lock_s <= {sys_lock_s[1:0], locked_mmcm};
			if (!sys_lock_s[2]) begin
				sys_rel   <= 4'd0;
				rst_sys_r <= 1'b1;
			end else if (sys_rel != 4'd15) begin
				sys_rel   <= sys_rel + 4'd1;
				rst_sys_r <= 1'b1;
			end else begin
				rst_sys_r <= 1'b0;
			end
		end
	end

	always @(posedge clk_dp or negedge pl_resetn) begin
		if (!pl_resetn) begin
			dp_lock_s <= 3'b000;
			dp_rel    <= 4'd0;
			rst_dp_r  <= 1'b1;
		end else begin
			dp_lock_s <= {dp_lock_s[1:0], locked_dp};
			if (!dp_lock_s[2]) begin
				dp_rel   <= 4'd0;
				rst_dp_r <= 1'b1;
			end else if (dp_rel != 4'd15) begin
				dp_rel   <= dp_rel + 4'd1;
				rst_dp_r <= 1'b1;
			end else begin
				rst_dp_r <= 1'b0;
			end
		end
	end

	assign rst_sys = rst_sys_r;
	assign rst_dp  = rst_dp_r;
`endif

endmodule

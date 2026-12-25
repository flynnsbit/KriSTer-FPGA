`timescale 1ns/10ps
// Xilinx UltraScale+ KV260 drop-in replacement for MiSTer_DVD dvd/sys_pll.sv
// Input:  100 MHz (ZynqMP pl_clk0 passed on emu.CLK_50M; 96.97 MHz actual PS PLL)
// VCO:    100 MHz * 27.0 / 2 = 1350.0 MHz (1309.1 MHz @ 96.97 MHz — dead-center in 800..1600 MHz!)
// Outputs:
//   outclk_0 : 27.000 MHz (1350 / 50) - MPEG-2 system / video clock (clk_sys)
//   outclk_1 : 90.000 MHz (1350 / 15) - DDRAM burst bridge clock    (clk_mem)
//   outclk_2 : 25.000 MHz (1350 / 54) - VGA 640x480 fallback clock  (clk_vid)
//   outclk_3 : 79.412 MHz (1350 / 17) - MPEG-2 decoder compute clk  (clk_dec)

module sys_pll (
    input  wire refclk,
    input  wire rst,
    output wire outclk_0,
    output wire outclk_1,
    output wire outclk_2,
    output wire outclk_3,
    output wire locked
);

`ifdef VERILATOR
    assign outclk_0 = refclk;
    assign outclk_1 = refclk;
    assign outclk_2 = refclk;
    assign outclk_3 = refclk;
    assign locked   = 1'b1;
`else
    wire clkfb_out, clkfb_buf;
    wire c0_raw, c1_raw, c2_raw, c3_raw;

    MMCME4_ADV #(
        .BANDWIDTH            ("OPTIMIZED"),
        .CLKFBOUT_MULT_F      (27.000),
        .CLKFBOUT_PHASE       (0.000),
        .CLKFBOUT_USE_FINE_PS ("FALSE"),
        .CLKIN1_PERIOD        (10.000),
        .CLKIN2_PERIOD        (0.000),
        .CLKOUT0_DIVIDE_F     (50.000),
        .CLKOUT0_DUTY_CYCLE   (0.500),
        .CLKOUT0_PHASE        (0.000),
        .CLKOUT0_USE_FINE_PS  ("FALSE"),
        .CLKOUT1_DIVIDE       (15),
        .CLKOUT1_DUTY_CYCLE   (0.500),
        .CLKOUT1_PHASE        (0.000),
        .CLKOUT1_USE_FINE_PS  ("FALSE"),
        .CLKOUT2_DIVIDE       (54),
        .CLKOUT2_DUTY_CYCLE   (0.500),
        .CLKOUT2_PHASE        (0.000),
        .CLKOUT2_USE_FINE_PS  ("FALSE"),
        .CLKOUT3_DIVIDE       (17),
        .CLKOUT3_DUTY_CYCLE   (0.500),
        .CLKOUT3_PHASE        (0.000),
        .CLKOUT3_USE_FINE_PS  ("FALSE"),
        .COMPENSATION         ("AUTO"),
        .DIVCLK_DIVIDE        (2),
        .IS_CLKINSEL_INVERTED (1'b0),
        .IS_PSEN_INVERTED     (1'b0),
        .IS_PSINCDEC_INVERTED (1'b0),
        .IS_PWRDWN_INVERTED   (1'b0),
        .IS_RST_INVERTED      (1'b0),
        .REF_JITTER1          (0.010),
        .STARTUP_WAIT         ("FALSE")
    ) u_mmcm_dvd (
        .CLKIN1       (refclk),
        .CLKIN2       (1'b0),
        .CLKINSEL     (1'b1),
        .CLKFBIN      (clkfb_buf),
        .CLKFBOUT     (clkfb_out),
        .CLKFBOUTB    (),
        .CLKOUT0      (c0_raw),
        .CLKOUT0B     (),
        .CLKOUT1      (c1_raw),
        .CLKOUT1B     (),
        .CLKOUT2      (c2_raw),
        .CLKOUT2B     (),
        .CLKOUT3      (c3_raw),
        .CLKOUT3B     (),
        .CLKOUT4      (),
        .CLKOUT5      (),
        .CLKOUT6      (),
        .LOCKED       (locked),
        .PWRDWN       (1'b0),
        .RST          (rst),
        .DADDR        (7'd0),
        .DCLK         (1'b0),
        .DEN          (1'b0),
        .DI           (16'd0),
        .DO           (),
        .DRDY         (),
        .DWE          (1'b0),
        .PSCLK        (1'b0),
        .PSEN         (1'b0),
        .PSINCDEC     (1'b0),
        .PSDONE       (),
        .CLKFBSTOPPED (),
        .CLKINSTOPPED (),
        .CDDCDONE     (),
        .CDDCREQ      (1'b0)
    );

    BUFG u_bufg_fb (.I(clkfb_out), .O(clkfb_buf));
    BUFG u_bufg_c0 (.I(c0_raw),    .O(outclk_0));
    BUFG u_bufg_c1 (.I(c1_raw),    .O(outclk_1));
    BUFG u_bufg_c2 (.I(c2_raw),    .O(outclk_2));
    BUFG u_bufg_c3 (.I(c3_raw),    .O(outclk_3));
`endif

endmodule

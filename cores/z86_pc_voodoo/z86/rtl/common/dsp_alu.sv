// Explicit UltraScale+ DSP48E2 ALU & Counter Offload Primitives:
// - `dsp_addsub48`: 0-LUT combinational <=48-bit conditional add/sub/neg/inc/cmp
//   (USE_MULT="NONE", PREG=0, ~0.85 ns). Maps unary negation (0 - x), constant
//   increment (x + 1), and comparators that Vivado `(* use_dsp = "yes" *)` skips.
// - `dsp_addsub_cs`: 1-DSP-depth Carry-Select 48..94-bit add/sub/cmp using 3x
//   DSP48E2 slices (~0.95 ns, faster than 9-CARRY8 chains).
// - `dsp_cnt48`: 0-LUT, 0-FF synchronous loadable/enableable/resettable <=48-bit
//   counter/accumulator using internal DSP48E2 PREG=1 (Tco ~0.35 ns).
//
// Behavioral SystemVerilog under `ifndef SYNTHESIS ensures bit-exact Verilator
// simulation and zero lint warnings; `ifdef SYNTHESIS instantiates DSP48E2.

module dsp_addsub48 #(
    parameter int W = 48
) (
    input  logic [W-1:0] a,
    input  logic [W-1:0] b,
    input  logic         en,
    input  logic         sub,
    input  logic         cin,
    output logic [W-1:0] y,
    output logic         cout
);
`ifdef SYNTHESIS
    logic [47:0] a_pad, b_pad, p_out;
    logic [3:0]  carryout_w;
    generate
        if (W < 48) begin : gen_pad
            assign a_pad = {{(48-W){1'b0}}, a};
            assign b_pad = {{(48-W){1'b0}}, b};
        end else begin : gen_full
            assign a_pad = a[47:0];
            assign b_pad = b[47:0];
        end
    endgenerate

    (* keep_hierarchy = "no" *)
    DSP48E2 #(
        .USE_MULT("NONE"),
        .USE_SIMD("ONE48"),
        .AREG(0), .ACASCREG(0), .BREG(0), .BCASCREG(0),
        .CREG(0), .DREG(0), .ADREG(0), .MREG(0), .PREG(0),
        .INMODEREG(0), .ALUMODEREG(0), .OPMODEREG(0),
        .CARRYINREG(0), .CARRYINSELREG(0),
        .AMULTSEL("A"), .BMULTSEL("B"), .PREADDINSEL("A"),
        .A_INPUT("DIRECT"), .B_INPUT("DIRECT"),
        .AUTORESET_PATDET("NO_RESET"), .AUTORESET_PRIORITY("RESET"),
        .USE_PATTERN_DETECT("NO_PATDET"), .USE_WIDEXOR("FALSE"),
        .RND(48'h0000_0000_0000)
    ) u_dsp (
        .CLK(1'b0),
        .A(b_pad[47:18]),
        .B(b_pad[17:0]),
        .C(a_pad),
        .D(27'd0),
        .ACIN(30'd0), .BCIN(18'd0), .PCIN(48'd0),
        .CARRYCASCIN(1'b0), .MULTSIGNIN(1'b0),
        .CARRYIN(en ? cin : 1'b0),
        .CARRYINSEL(3'b000),
        .ALUMODE(sub ? 4'b0011 : 4'b0000),
        .INMODE(5'b00000),
        .OPMODE({2'b00, 3'b011, 2'b00, en ? 2'b11 : 2'b00}),
        .CEA1(1'b0), .CEA2(1'b0), .CEAD(1'b0), .CEALUMODE(1'b0),
        .CEB1(1'b0), .CEB2(1'b0), .CEC(1'b0), .CECARRYIN(1'b0),
        .CECTRL(1'b0), .CED(1'b0), .CEINMODE(1'b0), .CEM(1'b0), .CEP(1'b0),
        .RSTA(1'b0), .RSTALLCARRYIN(1'b0), .RSTALUMODE(1'b0),
        .RSTB(1'b0), .RSTC(1'b0), .RSTCTRL(1'b0), .RSTD(1'b0),
        .RSTINMODE(1'b0), .RSTM(1'b0), .RSTP(1'b0),
        .P(p_out),
        .CARRYOUT(carryout_w),
        .ACOUT(), .BCOUT(), .PCOUT(), .CARRYCASCOUT(), .MULTSIGNOUT(),
        .OVERFLOW(), .UNDERFLOW(), .PATTERNBDETECT(), .PATTERNDETECT(),
        .XOROUT()
    );

    assign y = p_out[W-1:0];
    generate
        if (W < 48) begin : gen_cout_bit
            assign cout = p_out[W];
        end else begin : gen_cout_48
            assign cout = sub ? ~carryout_w[3] : carryout_w[3];
        end
    endgenerate
`else
    logic [W:0] res_w;
    always_comb begin
        if (!en) begin
            res_w = {1'b0, a};
        end else if (sub) begin
            res_w = {1'b0, a} - {1'b0, b} - {{W{1'b0}}, cin};
        end else begin
            res_w = {1'b0, a} + {1'b0, b} + {{W{1'b0}}, cin};
        end
    end
    assign y    = res_w[W-1:0];
    assign cout = res_w[W];
`endif
endmodule

module dsp_addsub_cs #(
    parameter int W = 71
) (
    input  logic [W-1:0] a,
    input  logic [W-1:0] b,
    input  logic         en,
    input  logic         sub,
    input  logic         cin,
    output logic [W-1:0] y,
    output logic         cout
);
    localparam int LO_W = 47;
    localparam int HI_W = W - LO_W;

    logic [LO_W-1:0] lo_y;
    logic            lo_cout;
    logic [HI_W-1:0] hi0_y, hi1_y;
    logic            hi0_cout, hi1_cout;

    dsp_addsub48 #(.W(LO_W)) u_lo (
        .a(a[LO_W-1:0]), .b(b[LO_W-1:0]),
        .en(en), .sub(sub), .cin(cin),
        .y(lo_y), .cout(lo_cout)
    );
    dsp_addsub48 #(.W(HI_W)) u_hi0 (
        .a(a[W-1:LO_W]), .b(b[W-1:LO_W]),
        .en(en), .sub(sub), .cin(1'b0),
        .y(hi0_y), .cout(hi0_cout)
    );
    dsp_addsub48 #(.W(HI_W)) u_hi1 (
        .a(a[W-1:LO_W]), .b(b[W-1:LO_W]),
        .en(en), .sub(sub), .cin(1'b1),
        .y(hi1_y), .cout(hi1_cout)
    );

    assign y    = {lo_cout ? hi1_y : hi0_y, lo_y};
    assign cout = lo_cout ? hi1_cout : hi0_cout;
endmodule

// 2-DSP48E2 serial cascade for 48..94-bit add/sub/neg/cmp on high-slack paths (>=2 ns slack).
// Uses ZERO carry-select mux LUTs (saves ~24 LUTs and 1 DSP vs dsp_addsub_cs).
module dsp_addsub_ser #(
    parameter int W = 64
) (
    input  logic [W-1:0] a,
    input  logic [W-1:0] b,
    input  logic         en,
    input  logic         sub,
    input  logic         cin,
    output logic [W-1:0] y,
    output logic         cout
);
    localparam int LO_W = 47;
    localparam int HI_W = W - LO_W;

    logic [LO_W-1:0] lo_y;
    logic            lo_cout;
    logic [HI_W-1:0] hi_y;

    dsp_addsub48 #(.W(LO_W)) u_lo (
        .a(a[LO_W-1:0]), .b(b[LO_W-1:0]),
        .en(en), .sub(sub), .cin(cin),
        .y(lo_y), .cout(lo_cout)
    );
    dsp_addsub48 #(.W(HI_W)) u_hi (
        .a(a[W-1:LO_W]), .b(b[W-1:LO_W]),
        .en(en), .sub(sub), .cin(lo_cout),
        .y(hi_y), .cout(cout)
    );

    assign y = {hi_y, lo_y};
endmodule

module dsp_cnt48 #(
    parameter int W = 32
) (
    input  logic         clk,
    input  logic         rst_n,
    input  logic         clr,
    input  logic         load_en,
    input  logic [W-1:0] load_val,
    input  logic         en,
    input  logic         sub,
    input  logic [W-1:0] step,
    input  logic         cin,
    output logic [W-1:0] q
);
`ifdef SYNTHESIS
    logic [47:0] load_pad, step_pad, p_out;
    generate
        if (W < 48) begin : gen_pad
            assign load_pad = {{(48-W){1'b0}}, load_val};
            assign step_pad = {{(48-W){1'b0}}, step};
        end else begin : gen_full
            assign load_pad = load_val[47:0];
            assign step_pad = step[47:0];
        end
    endgenerate

    (* keep_hierarchy = "no" *)
    DSP48E2 #(
        .USE_MULT("NONE"),
        .USE_SIMD("ONE48"),
        .AREG(0), .ACASCREG(0), .BREG(0), .BCASCREG(0),
        .CREG(0), .DREG(0), .ADREG(0), .MREG(0), .PREG(1),
        .INMODEREG(0), .ALUMODEREG(0), .OPMODEREG(0),
        .CARRYINREG(0), .CARRYINSELREG(0),
        .AMULTSEL("A"), .BMULTSEL("B"), .PREADDINSEL("A"),
        .A_INPUT("DIRECT"), .B_INPUT("DIRECT"),
        .AUTORESET_PATDET("NO_RESET"), .AUTORESET_PRIORITY("RESET"),
        .USE_PATTERN_DETECT("NO_PATDET"), .USE_WIDEXOR("FALSE"),
        .RND(48'h0000_0000_0000)
    ) u_dsp (
        .CLK(clk),
        .A(step_pad[47:18]),
        .B(step_pad[17:0]),
        .C(load_pad),
        .D(27'd0),
        .ACIN(30'd0), .BCIN(18'd0), .PCIN(48'd0),
        .CARRYCASCIN(1'b0), .MULTSIGNIN(1'b0),
        .CARRYIN(load_en ? 1'b0 : cin),
        .CARRYINSEL(3'b000),
        .ALUMODE((load_en || !sub) ? 4'b0000 : 4'b0011),
        .INMODE(5'b00000),
        .OPMODE(load_en ? 9'b00_011_00_00 : 9'b00_010_00_11),
        .CEA1(1'b0), .CEA2(1'b0), .CEAD(1'b0), .CEALUMODE(1'b0),
        .CEB1(1'b0), .CEB2(1'b0), .CEC(1'b0), .CECARRYIN(1'b0),
        .CECTRL(1'b0), .CED(1'b0), .CEINMODE(1'b0), .CEM(1'b0),
        .CEP(load_en || en),
        .RSTA(1'b0), .RSTALLCARRYIN(1'b0), .RSTALUMODE(1'b0),
        .RSTB(1'b0), .RSTC(1'b0), .RSTCTRL(1'b0), .RSTD(1'b0),
        .RSTINMODE(1'b0), .RSTM(1'b0),
        .RSTP((!rst_n) || clr),
        .P(p_out),
        .CARRYOUT(),
        .ACOUT(), .BCOUT(), .PCOUT(), .CARRYCASCOUT(), .MULTSIGNOUT(),
        .OVERFLOW(), .UNDERFLOW(), .PATTERNBDETECT(), .PATTERNDETECT(),
        .XOROUT()
    );

    assign q = p_out[W-1:0];
`else
    logic [W-1:0] q_r;
    always_ff @(posedge clk) begin
        if (!rst_n || clr) begin
            q_r <= '0;
        end else if (load_en) begin
            q_r <= load_val;
        end else if (en) begin
            if (sub) q_r <= q_r - step - {{(W-1){1'b0}}, cin};
            else     q_r <= q_r + step + {{(W-1){1'b0}}, cin};
        end
    end
    assign q = q_r;
`endif
endmodule

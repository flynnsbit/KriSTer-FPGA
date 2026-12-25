// ============================================================================
// kv260_dual_compositor.sv — Generic Dual-Core Split-Screen / PiP Compositor
// ============================================================================
// Zero-BRAM, 0-URAM, 1-cycle-pipelined 1080p60/4K30 hardware compositor so ANY
// two MiSTer cores can share a single HDMI/DP display and stereo 48 kHz audio:
//   comp_mode[1:0]:
//     2'd0: Full-screen Core A (100% bypass)
//     2'd1: Full-screen Core B (instant live switch)
//     2'd2: Side-by-Side Split-Screen (Core A Left half, Core B Right half,
//           2 px center divider; default audio L=Core A mono, R=Core B mono)
//     2'd3: Picture-in-Picture (Core A full-screen + Core B PIP_W x PIP_H inset
//           in configurable corner with 2 px border; default audio saturated mix)
//
//   pip_corner[1:0]:
//     2'd0: Top-Right    2'd1: Bottom-Right
//     2'd2: Top-Left     2'd3: Bottom-Left
//
//   audio_mode[1:0]:
//     2'd0: Auto (follows comp_mode: 0->A, 1->B, 2->Split L/R, 3->Saturated Mix)
//     2'd1: Force Core A stereo
//     2'd2: Force Core B stereo
//     2'd3: Force Split L=Core A mono, R=Core B mono
// ============================================================================

`timescale 1ns/1ps

module kv260_dual_compositor #(
    parameter [11:0] SCREEN_W   = 12'd1920,
    parameter [10:0] SCREEN_H   = 11'd1080,
    parameter [11:0] PIP_W      = 12'd480,
    parameter [10:0] PIP_H      = 11'd270,
    parameter [11:0] PIP_MARGIN = 12'd32,
    parameter [11:0] BORDER_PX  = 12'd2
) (
    // Control & Audio clock domain (clk_sys / clk_aud)
    input  wire               clk_aud,
    input  wire               rst_aud,
    input  wire [1:0]         comp_mode,
    input  wire [1:0]         pip_corner,
    input  wire [1:0]         audio_mode,
    input  wire               aud_valid,
    input  wire signed [15:0] a_aud_l,
    input  wire signed [15:0] a_aud_r,
    input  wire signed [15:0] b_aud_l,
    input  wire signed [15:0] b_aud_r,
    output reg                out_aud_valid,
    output reg  signed [15:0] out_aud_l,
    output reg  signed [15:0] out_aud_r,

    // Video pixel clock domain (clk_dp, 148.5 MHz 1080p60 / 297 MHz 4K30)
    input  wire               clk_dp,
    input  wire               rst_dp,
    input  wire [11:0]        hcnt,
    input  wire [10:0]        vcnt,
    input  wire               de,
    input  wire [7:0]         a_r,
    input  wire [7:0]         a_g,
    input  wire [7:0]         a_b,
    input  wire [7:0]         b_r,
    input  wire [7:0]         b_g,
    input  wire [7:0]         b_b,
    output reg                out_de,
    output reg  [7:0]         out_r,
    output reg  [7:0]         out_g,
    output reg  [7:0]         out_b
);

    localparam [11:0] HALF_W    = SCREEN_W >> 1;
    localparam [11:0] PIP_X_L   = PIP_MARGIN;
    localparam [11:0] PIP_X_R   = SCREEN_W - PIP_MARGIN - PIP_W;
    localparam [10:0] PIP_Y_T   = PIP_MARGIN[10:0];
    localparam [10:0] PIP_Y_B   = SCREEN_H - PIP_MARGIN[10:0] - PIP_H;
    localparam [10:0] BORDER_Y  = BORDER_PX[10:0];

    // Divider & PiP border colors
    localparam [7:0] DIV_R = 8'h38, DIV_G = 8'h40, DIV_B = 8'h48;
    localparam [7:0] BRD_R = 8'hD0, BRD_G = 8'hF0, BRD_B = 8'hFF;

    // -------------------------------------------------------------------------
    // 2-FF ASYNC_REG CDC for control registers into clk_dp
    // -------------------------------------------------------------------------
    (* ASYNC_REG = "TRUE" *) reg [1:0] mode_dp_s0, mode_dp_s1;
    (* ASYNC_REG = "TRUE" *) reg [1:0] corner_dp_s0, corner_dp_s1;

    always @(posedge clk_dp) begin
        if (rst_dp) begin
            mode_dp_s0   <= 2'd0;
            mode_dp_s1   <= 2'd0;
            corner_dp_s0 <= 2'd0;
            corner_dp_s1 <= 2'd0;
        end else begin
            mode_dp_s0   <= comp_mode;
            mode_dp_s1   <= mode_dp_s0;
            corner_dp_s0 <= pip_corner;
            corner_dp_s1 <= corner_dp_s0;
        end
    end

    // -------------------------------------------------------------------------
    // Video compositor (1-cycle registered, zero BRAM)
    // -------------------------------------------------------------------------
    wire [11:0] pip_x0 = corner_dp_s1[1] ? PIP_X_L : PIP_X_R;
    wire [10:0] pip_y0 = corner_dp_s1[0] ? PIP_Y_B : PIP_Y_T;

    wire in_pip_inner = (hcnt >= pip_x0) && (hcnt < (pip_x0 + PIP_W)) &&
                        (vcnt >= pip_y0) && (vcnt < (pip_y0 + PIP_H));

    wire in_pip_outer = (hcnt >= (pip_x0 - BORDER_PX)) &&
                        (hcnt <  (pip_x0 + PIP_W + BORDER_PX)) &&
                        (vcnt >= (pip_y0 - BORDER_Y)) &&
                        (vcnt <  (pip_y0 + PIP_H + BORDER_Y));

    wire on_center_div = (hcnt == (HALF_W - 12'd1)) || (hcnt == HALF_W);

    always @(posedge clk_dp) begin
        if (rst_dp) begin
            out_de <= 1'b0;
            out_r  <= 8'd0;
            out_g  <= 8'd0;
            out_b  <= 8'd0;
        end else begin
            out_de <= de;
            if (!de) begin
                out_r <= 8'd0;
                out_g <= 8'd0;
                out_b <= 8'd0;
            end else begin
                case (mode_dp_s1)
                    2'd0: begin
                        // Full-screen Core A bypass
                        out_r <= a_r;
                        out_g <= a_g;
                        out_b <= a_b;
                    end
                    2'd1: begin
                        // Full-screen Core B
                        out_r <= b_r;
                        out_g <= b_g;
                        out_b <= b_b;
                    end
                    2'd2: begin
                        // Side-by-side Split-Screen with 2 px center divider
                        if (on_center_div) begin
                            out_r <= DIV_R;
                            out_g <= DIV_G;
                            out_b <= DIV_B;
                        end else if (hcnt < HALF_W) begin
                            out_r <= a_r;
                            out_g <= a_g;
                            out_b <= a_b;
                        end else begin
                            out_r <= b_r;
                            out_g <= b_g;
                            out_b <= b_b;
                        end
                    end
                    default: begin
                        // Mode 3: Picture-in-Picture (Core A full + Core B inset + 2 px border)
                        if (in_pip_inner) begin
                            out_r <= b_r;
                            out_g <= b_g;
                            out_b <= b_b;
                        end else if (in_pip_outer) begin
                            out_r <= BRD_R;
                            out_g <= BRD_G;
                            out_b <= BRD_B;
                        end else begin
                            out_r <= a_r;
                            out_g <= a_g;
                            out_b <= a_b;
                        end
                    end
                endcase
            end
        end
    end

    // -------------------------------------------------------------------------
    // Audio router & saturating mixer (1-cycle registered in clk_aud)
    // -------------------------------------------------------------------------
    function automatic signed [15:0] sat16(input signed [17:0] val);
        begin
            if (val > 18'sd32767)
                sat16 = 16'sd32767;
            else if (val < -18'sd32768)
                sat16 = -16'sd32768;
            else
                sat16 = val[15:0];
        end
    endfunction

    /* verilator lint_off UNUSEDSIGNAL */
    wire signed [16:0] a_sum_lr = $signed({a_aud_l[15], a_aud_l}) + $signed({a_aud_r[15], a_aud_r});
    wire signed [16:0] b_sum_lr = $signed({b_aud_l[15], b_aud_l}) + $signed({b_aud_r[15], b_aud_r});
    /* verilator lint_on UNUSEDSIGNAL */
    wire signed [15:0] a_mono   = a_sum_lr[16:1];
    wire signed [15:0] b_mono   = b_sum_lr[16:1];

    wire signed [17:0] mix_l_ext = $signed({{2{a_aud_l[15]}}, a_aud_l}) + $signed({{2{b_aud_l[15]}}, b_aud_l});
    wire signed [17:0] mix_r_ext = $signed({{2{a_aud_r[15]}}, a_aud_r}) + $signed({{2{b_aud_r[15]}}, b_aud_r});

    // Resolve effective audio routing:
    //   0 = A stereo, 1 = B stereo, 2 = Split (L=A mono, R=B mono), 3 = Saturated Mix
    reg [1:0] eff_aud_mode;
    always @(*) begin
        case (audio_mode)
            2'd1:    eff_aud_mode = 2'd0;
            2'd2:    eff_aud_mode = 2'd1;
            2'd3:    eff_aud_mode = 2'd2;
            default: eff_aud_mode = comp_mode;
        endcase
    end

    always @(posedge clk_aud) begin
        if (rst_aud) begin
            out_aud_valid <= 1'b0;
            out_aud_l     <= 16'sd0;
            out_aud_r     <= 16'sd0;
        end else begin
            out_aud_valid <= aud_valid;
            if (aud_valid) begin
                case (eff_aud_mode)
                    2'd0: begin
                        out_aud_l <= a_aud_l;
                        out_aud_r <= a_aud_r;
                    end
                    2'd1: begin
                        out_aud_l <= b_aud_l;
                        out_aud_r <= b_aud_r;
                    end
                    2'd2: begin
                        out_aud_l <= a_mono;
                        out_aud_r <= b_mono;
                    end
                    default: begin
                        out_aud_l <= sat16(mix_l_ext);
                        out_aud_r <= sat16(mix_r_ext);
                    end
                endcase
            end
        end
    end

endmodule

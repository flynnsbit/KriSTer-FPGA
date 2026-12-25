// ============================================================================
// kv260_input_hud.sv — Real-Time Hardware HDMI Controller Input Overlay + FPS HUD
// ============================================================================
// Zero-BRAM, 1-cycle-pipelined hardware overlay for the 1080p60 DP video stream.
// Renders a crisp semi-transparent HUD in the bottom-left corner showing:
//   - MiSTer D-Pad (Right/Left/Down/Up: joystick_0[3:0])
//   - Select / Start pill buttons (joystick_0[11:10])
//   - 6 Action buttons (A/B/X/Y/L/R: joystick_0[9:4])
//   - Live 2-digit Core FPS readout + health dot (core_fps_bcd[7:0], e.g. 8'h60)
//
// Zero CPU overhead, zero input-display latency, toggleable via hud_enable.
// All clk_sys inputs are 2-FF ASYNC_REG synchronized into clk_dp.
// ============================================================================

`timescale 1ns/1ps

module kv260_input_hud #(
    parameter [11:0] HUD_X0 = 12'd32,
    parameter [10:0] HUD_Y0 = 11'd960
) (
    // Control / input domain (clk_sys)
    input  wire        clk_sys,
    input  wire        rst_sys,
    input  wire        hud_enable,
    input  wire [15:0] joystick_0,
    input  wire [7:0]  core_fps_bcd, // 2-digit BCD (e.g. 8'h60 for 60 fps)

    // DisplayPort video domain (clk_dp, 148.5 MHz)
    input  wire        clk_dp,
    input  wire        rst_dp,
    input  wire [11:0] hcnt,
    input  wire [10:0] vcnt,
    input  wire [7:0]  in_r,
    input  wire [7:0]  in_g,
    input  wire [7:0]  in_b,
    output reg  [7:0]  out_r,
    output reg  [7:0]  out_g,
    output reg  [7:0]  out_b
);

    // HUD bounding box: 288 x 88 pixels
    localparam [11:0] HUD_W = 12'd288;
    localparam [10:0] HUD_H = 11'd88;

    // ------------------------------------------------------------------------
    // 1. Control-domain register + 2-FF ASYNC_REG CDC into clk_dp
    // ------------------------------------------------------------------------
    reg        en_sys_r;
    reg [11:0] joy_sys_r;
    reg [7:0]  fps_sys_r;

    always @(posedge clk_sys) begin
        if (rst_sys) begin
            en_sys_r  <= 1'b0;
            joy_sys_r <= 12'd0;
            fps_sys_r <= 8'h00;
        end else begin
            en_sys_r  <= hud_enable;
            joy_sys_r <= joystick_0[11:0];
            fps_sys_r <= core_fps_bcd;
        end
    end

    (* ASYNC_REG = "TRUE" *) reg        en_dp_m1,  en_dp_s2;
    (* ASYNC_REG = "TRUE" *) reg [11:0] joy_dp_m1, joy_dp_s2;
    (* ASYNC_REG = "TRUE" *) reg [7:0]  fps_dp_m1, fps_dp_s2;

    always @(posedge clk_dp) begin
        if (rst_dp) begin
            en_dp_m1  <= 1'b0;  en_dp_s2  <= 1'b0;
            joy_dp_m1 <= 12'd0; joy_dp_s2 <= 12'd0;
            fps_dp_m1 <= 8'h00; fps_dp_s2 <= 8'h00;
        end else begin
            en_dp_m1  <= en_sys_r;  en_dp_s2  <= en_dp_m1;
            joy_dp_m1 <= joy_sys_r; joy_dp_s2 <= joy_dp_m1;
            fps_dp_m1 <= fps_sys_r; fps_dp_s2 <= fps_dp_m1;
        end
    end

    // Unused bits acknowledged cleanly
    wire _unused_ok = &{1'b0, joystick_0[15:12], lx_full[11:9], ly_full[10:7], d_dx[8:4], d_dx[1:0], d_dy[6:5], d_dy[1:0]};

    // ------------------------------------------------------------------------
    // 2. Local coordinates inside HUD box
    // ------------------------------------------------------------------------
    wire in_box = en_dp_s2 &&
                  (hcnt >= HUD_X0) && (hcnt < (HUD_X0 + HUD_W)) &&
                  (vcnt >= HUD_Y0) && (vcnt < (HUD_Y0 + HUD_H));

    wire [11:0] lx_full = hcnt - HUD_X0;
    wire [10:0] ly_full = vcnt - HUD_Y0;
    wire [8:0]  lx      = lx_full[8:0]; // 0..287
    wire [6:0]  ly      = ly_full[6:0]; // 0..87

    wire on_border = (lx == 9'd0) || (lx == 9'd287) ||
                     (ly == 7'd0) || (ly == 7'd87);

    // ------------------------------------------------------------------------
    // 3. D-Pad geometry (left side: center at lx=44, ly=44)
    //    MiSTer joystick_0: [0]=Right, [1]=Left, [2]=Down, [3]=Up
    // ------------------------------------------------------------------------
    wire dp_up     = (lx >= 9'd36) && (lx < 9'd52) && (ly >= 7'd16) && (ly < 7'd36);
    wire dp_down   = (lx >= 9'd36) && (lx < 9'd52) && (ly >= 7'd52) && (ly < 7'd72);
    wire dp_left   = (lx >= 9'd16) && (lx < 9'd36) && (ly >= 7'd36) && (ly < 7'd52);
    wire dp_right  = (lx >= 9'd52) && (lx < 9'd72) && (ly >= 7'd36) && (ly < 7'd52);
    wire dp_center = (lx >= 9'd36) && (lx < 9'd52) && (ly >= 7'd36) && (ly < 7'd52);

    wire in_dpad   = dp_up || dp_down || dp_left || dp_right || dp_center;
    wire dpad_lit  = (dp_right && joy_dp_s2[0]) ||
                     (dp_left  && joy_dp_s2[1]) ||
                     (dp_down  && joy_dp_s2[2]) ||
                     (dp_up    && joy_dp_s2[3]);

    // ------------------------------------------------------------------------
    // 4. Select & Start pill buttons (middle: lx=88..126)
    //    [10]=Select, [11]=Start
    // ------------------------------------------------------------------------
    wire btn_sel = (lx >= 9'd88) && (lx < 9'd124) && (ly >= 7'd28) && (ly < 7'd40);
    wire btn_sta = (lx >= 9'd88) && (lx < 9'd124) && (ly >= 7'd48) && (ly < 7'd60);
    wire in_meta = btn_sel || btn_sta;
    wire meta_lit = (btn_sel && joy_dp_s2[10]) || (btn_sta && joy_dp_s2[11]);

    // ------------------------------------------------------------------------
    // 5. 6 Action buttons (2 rows x 3 cols: lx=140..212, ly=20..68)
    //    Row 0 (top):    X=[6], Y=[7], L=[8]
    //    Row 1 (bottom): A=[4], B=[5], R=[9]
    // ------------------------------------------------------------------------
    wire btn_x = (lx >= 9'd140) && (lx < 9'd158) && (ly >= 7'd20) && (ly < 7'd38);
    wire btn_y = (lx >= 9'd166) && (lx < 9'd184) && (ly >= 7'd20) && (ly < 7'd38);
    wire btn_l = (lx >= 9'd192) && (lx < 9'd210) && (ly >= 7'd20) && (ly < 7'd38);
    wire btn_a = (lx >= 9'd140) && (lx < 9'd158) && (ly >= 7'd48) && (ly < 7'd66);
    wire btn_b = (lx >= 9'd166) && (lx < 9'd184) && (ly >= 7'd48) && (ly < 7'd66);
    wire btn_r = (lx >= 9'd192) && (lx < 9'd210) && (ly >= 7'd48) && (ly < 7'd66);

    wire in_act  = btn_a || btn_b || btn_x || btn_y || btn_l || btn_r;
    wire act_lit = (btn_a && joy_dp_s2[4]) || (btn_b && joy_dp_s2[5]) ||
                   (btn_x && joy_dp_s2[6]) || (btn_y && joy_dp_s2[7]) ||
                   (btn_l && joy_dp_s2[8]) || (btn_r && joy_dp_s2[9]);

    // ------------------------------------------------------------------------
    // 6. Live 2-digit BCD Core FPS readout (3x5 font scaled 4x -> 12x20 px each)
    //    Tens digit: lx=228..239, ly=24..43
    //    Ones digit: lx=246..257, ly=24..43
    //    Health dot: lx=264..273, ly=29..38
    // ------------------------------------------------------------------------
    function automatic [14:0] digit_3x5(input [3:0] d);
        case (d)
            4'd0: digit_3x5 = 15'b111_101_101_101_111;
            4'd1: digit_3x5 = 15'b010_110_010_010_111;
            4'd2: digit_3x5 = 15'b111_001_111_100_111;
            4'd3: digit_3x5 = 15'b111_001_111_001_111;
            4'd4: digit_3x5 = 15'b101_101_111_001_001;
            4'd5: digit_3x5 = 15'b111_100_111_001_111;
            4'd6: digit_3x5 = 15'b111_100_111_101_111;
            4'd7: digit_3x5 = 15'b111_001_001_001_001;
            4'd8: digit_3x5 = 15'b111_101_111_101_111;
            4'd9: digit_3x5 = 15'b111_101_111_001_111;
            default: digit_3x5 = 15'b000_000_000_000_000;
        endcase
    endfunction

    wire in_tens = (lx >= 9'd228) && (lx < 9'd240) && (ly >= 7'd24) && (ly < 7'd44);
    wire in_ones = (lx >= 9'd246) && (lx < 9'd258) && (ly >= 7'd24) && (ly < 7'd44);
    wire in_dot  = (lx >= 9'd264) && (lx < 9'd274) && (ly >= 7'd29) && (ly < 7'd39);

    wire [8:0] d_dx   = in_tens ? (lx - 9'd228) : (lx - 9'd246);
    wire [6:0] d_dy   = ly - 7'd24;
    wire [1:0] d_col  = d_dx[3:2]; // 0..2
    wire [2:0] d_row  = d_dy[4:2]; // 0..4
    wire [14:0] glyph = in_tens ? digit_3x5(fps_dp_s2[7:4]) : digit_3x5(fps_dp_s2[3:0]);
    wire [3:0] bit_ix = 4'd14 - ({1'b0, d_row} * 4'd3 + {2'b0, d_col});
    wire fps_px       = (in_tens || in_ones) && glyph[bit_ix];

    // Health color: green (>= 58), amber (>= 45), red (< 45)
    wire fps_good = (fps_dp_s2 >= 8'h58);
    wire fps_warn = (fps_dp_s2 >= 8'h45) && !fps_good;

    // ------------------------------------------------------------------------
    // 7. 1-cycle registered pixel compositor (alpha blend over background)
    // ------------------------------------------------------------------------
    always @(posedge clk_dp) begin
        if (rst_dp) begin
            out_r <= 8'd0;
            out_g <= 8'd0;
            out_b <= 8'd0;
        end else if (!in_box) begin
            // Clean 1-cycle bypass when disabled or outside HUD region
            out_r <= in_r;
            out_g <= in_g;
            out_b <= in_b;
        end else if (on_border) begin
            out_r <= 8'h38;
            out_g <= 8'hBD;
            out_b <= 8'hF8; // Crisp cyan border
        end else if (fps_px) begin
            out_r <= 8'hF8;
            out_g <= 8'hFA;
            out_b <= 8'hFC; // Bright white FPS digits
        end else if (in_dot) begin
            out_r <= fps_good ? 8'h22 : (fps_warn ? 8'hF5 : 8'hEF);
            out_g <= fps_good ? 8'hC5 : (fps_warn ? 8'h9E : 8'h44);
            out_b <= fps_good ? 8'h5E : (fps_warn ? 8'h0B : 8'h44);
        end else if (dpad_lit) begin
            out_r <= 8'h38;
            out_g <= 8'hE8;
            out_b <= 8'hFF; // Active D-Pad electric cyan
        end else if (act_lit) begin
            out_r <= 8'h34;
            out_g <= 8'hD3;
            out_b <= 8'h99; // Active action button bright emerald
        end else if (meta_lit) begin
            out_r <= 8'hFB;
            out_g <= 8'hBF;
            out_b <= 8'h24; // Active Start/Select amber gold
        end else if (in_dpad || in_act || in_meta) begin
            // Inactive button: 25% background + dark slate fill
            out_r <= {2'b00, in_r[7:2]} + 8'h30;
            out_g <= {2'b00, in_g[7:2]} + 8'h38;
            out_b <= {2'b00, in_b[7:2]} + 8'h44;
        end else begin
            // Semi-transparent HUD backdrop: 50% background + deep navy tint
            out_r <= {1'b0, in_r[7:1]} + 8'h08;
            out_g <= {1'b0, in_g[7:1]} + 8'h0E;
            out_b <= {1'b0, in_b[7:1]} + 8'h18;
        end
    end

endmodule

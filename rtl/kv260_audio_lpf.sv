// kv260_audio_lpf.sv - Reusable 48 kHz Stereo Audio Low-Pass Filter + Volume/Balance/Mono-Mix
// MiSTer Filters_audio equivalent (3-stage pipelined for 100+ MHz timing closure):
//   lpf_mode: 0 = bypass, 1 = 6 kHz, 2 = 10 kHz, 3 = 14 kHz (2-pole cascaded IIR, 12 dB/oct)
//   vol_l/vol_r: Q1.15 unsigned gain (16'h8000 = 1.0x unity, 16'hFFFF ~= 2.0x boost)
//   mono_mix: 1 = sum (L+R)/2 to both channels; mute: 1 = silence
`timescale 1ns/1ps

module kv260_audio_lpf (
    input  wire               clk,
    input  wire               rst,
    input  wire               sample_en,
    input  wire signed [15:0] in_l,
    input  wire signed [15:0] in_r,

    input  wire [1:0]         lpf_mode,
    input  wire [15:0]        vol_l,
    input  wire [15:0]        vol_r,
    input  wire               mono_mix,
    input  wire               mute,

    output reg                out_valid,
    output reg  signed [15:0] out_l,
    output reg  signed [15:0] out_r
);

    // Alpha in Q0.4 (1..16): 0=bypass(16), 1=6kHz(7/16), 2=10kHz(11/16), 3=14kHz(13/16)
    reg signed [5:0] alpha;
    always @(*) begin
        case (lpf_mode)
            2'd0:    alpha = 6'sd16;
            2'd1:    alpha = 6'sd7;
            2'd2:    alpha = 6'sd11;
            default: alpha = 6'sd13;
        endcase
    end

    // 24-bit Q16.8 internal filter states
    reg signed [23:0] s1_l, s2_l;
    reg signed [23:0] s1_r, s2_r;

    // Pipeline stage registers
    reg               en_s1, en_s2;
    reg signed [15:0] in_l_s1, in_r_s1;
    reg [1:0]         mode_s1;
    reg signed [15:0] mix_l_s2, mix_r_s2;

    // Stage 1: Pole 1 IIR (commits on sample_en)
    wire signed [23:0] x_l_q8 = {in_l, 8'd0};
    wire signed [23:0] x_r_q8 = {in_r, 8'd0};
    wire signed [24:0] d1_l   = $signed(x_l_q8) - $signed(s1_l);
    wire signed [24:0] d1_r   = $signed(x_r_q8) - $signed(s1_r);
    wire signed [30:0] p1_l   = d1_l * alpha;
    wire signed [30:0] p1_r   = d1_r * alpha;
    wire signed [23:0] n1_l   = s1_l + p1_l[27:4];
    wire signed [23:0] n1_r   = s1_r + p1_r[27:4];

    // Stage 2: Pole 2 IIR + mono mix (commits on en_s1, reads registered s1_l/s1_r)
    reg signed [5:0] alpha_s1;
    always @(*) begin
        case (mode_s1)
            2'd0:    alpha_s1 = 6'sd16;
            2'd1:    alpha_s1 = 6'sd7;
            2'd2:    alpha_s1 = 6'sd11;
            default: alpha_s1 = 6'sd13;
        endcase
    end
    wire signed [24:0] d2_l     = $signed(s1_l) - $signed(s2_l);
    wire signed [24:0] d2_r     = $signed(s1_r) - $signed(s2_r);
    wire signed [30:0] p2_l     = d2_l * alpha_s1;
    wire signed [30:0] p2_r     = d2_r * alpha_s1;
    wire signed [23:0] n2_l     = s2_l + p2_l[27:4];
    wire signed [23:0] n2_r     = s2_r + p2_r[27:4];
    wire signed [15:0] filt_l   = (mode_s1 == 2'd0) ? in_l_s1 : n2_l[23:8];
    wire signed [15:0] filt_r   = (mode_s1 == 2'd0) ? in_r_s1 : n2_r[23:8];
    wire signed [16:0] mono_sum = {filt_l[15], filt_l} + {filt_r[15], filt_r};
    wire signed [15:0] mix_l    = mono_mix ? mono_sum[16:1] : filt_l;
    wire signed [15:0] mix_r    = mono_mix ? mono_sum[16:1] : filt_r;

    // Stage 3: Q1.15 unsigned volume multiply + signed 16-bit saturation (commits on en_s2)
    wire signed [16:0] g_l      = {1'b0, vol_l};
    wire signed [16:0] g_r      = {1'b0, vol_r};
    wire signed [33:0] scaled_l = mix_l_s2 * g_l;
    wire signed [33:0] scaled_r = mix_r_s2 * g_r;
    wire signed [18:0] sh_l     = scaled_l[33:15];
    wire signed [18:0] sh_r     = scaled_r[33:15];
    wire _unused_ok = &{1'b0, p1_l[30:28], p1_l[3:0], p1_r[30:28], p1_r[3:0], p2_l[30:28], p2_l[3:0], p2_r[30:28], p2_r[3:0], mono_sum[0], scaled_l[14:0], scaled_r[14:0]};

    function automatic signed [15:0] sat16(input signed [18:0] v);
        if (v > 19'sd32767)       sat16 = 16'sd32767;
        else if (v < -19'sd32768) sat16 = -16'sd32768;
        else                      sat16 = v[15:0];
    endfunction

    always @(posedge clk) begin
        if (rst) begin
            s1_l      <= 24'sd0;
            s2_l      <= 24'sd0;
            s1_r      <= 24'sd0;
            s2_r      <= 24'sd0;
            en_s1     <= 1'b0;
            en_s2     <= 1'b0;
            in_l_s1   <= 16'sd0;
            in_r_s1   <= 16'sd0;
            mode_s1   <= 2'd0;
            mix_l_s2  <= 16'sd0;
            mix_r_s2  <= 16'sd0;
            out_valid <= 1'b0;
            out_l     <= 16'sd0;
            out_r     <= 16'sd0;
        end else begin
            // Stage 1
            en_s1 <= sample_en;
            if (sample_en) begin
                s1_l    <= (lpf_mode == 2'd0) ? x_l_q8 : n1_l;
                s1_r    <= (lpf_mode == 2'd0) ? x_r_q8 : n1_r;
                in_l_s1 <= in_l;
                in_r_s1 <= in_r;
                mode_s1 <= lpf_mode;
            end

            // Stage 2
            en_s2 <= en_s1;
            if (en_s1) begin
                s2_l     <= (mode_s1 == 2'd0) ? {in_l_s1, 8'd0} : n2_l;
                s2_r     <= (mode_s1 == 2'd0) ? {in_r_s1, 8'd0} : n2_r;
                mix_l_s2 <= mix_l;
                mix_r_s2 <= mix_r;
            end

            // Stage 3
            out_valid <= en_s2;
            if (en_s2) begin
                out_l <= mute ? 16'sd0 : sat16(sh_l);
                out_r <= mute ? 16'sd0 : sat16(sh_r);
            end
        end
    end

endmodule

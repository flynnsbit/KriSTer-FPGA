// ============================================================================
// kv260_latency_meter.sv — Hardware Zero-Lag Input-to-Display Latency Meter
// ============================================================================
// Measures exact microseconds from any rising edge on hps_io input_bits[15:0]
// to the next DisplayPort/HDMI VSync pulse (dp_vsync in clk_dp domain).
//
// Features:
//   - Sub-microsecond hardware timer (CYCLES_PER_US configurable, default 50)
//   - Rollover-safe 16-bit microsecond counter (clamps at 65535 us)
//   - Exact running min / max / average (16-cycle serial divider, 0 DSP, 0 BRAM)
//   - Toggle-synchronized CDC from clk_dp dp_vsync -> clk_sys
//   - Single-cycle clear_stats strobe
// ============================================================================

`timescale 1ns/1ps

module kv260_latency_meter #(
    parameter int CYCLES_PER_US = 50
) (
    // System / AXI-Lite clock domain
    input  wire        clk_sys,
    input  wire        rst_sys,
    input  wire [15:0] input_bits,
    input  wire        clear_stats,

    // DisplayPort / HDMI pixel clock domain
    input  wire        clk_dp,
    input  wire        rst_dp,
    input  wire        dp_vsync,

    // Telemetry outputs (clk_sys domain)
    output reg  [15:0] last_latency_us,
    output reg  [15:0] min_latency_us,
    output reg  [15:0] max_latency_us,
    output reg  [15:0] avg_latency_us,
    output reg  [15:0] sample_count,
    output reg         armed
);

    localparam int SUB_W = $clog2((CYCLES_PER_US < 2) ? 2 : CYCLES_PER_US);
    localparam [SUB_W-1:0] SUB_MAX = SUB_W'(CYCLES_PER_US - 1);

    // -------------------------------------------------------------------------
    // 1. Toggle-synchronized CDC for dp_vsync rising edge (clk_dp -> clk_sys)
    // -------------------------------------------------------------------------
    reg dp_vsync_d;
    reg vsync_tog_dp;
    always @(posedge clk_dp) begin
        if (rst_dp) begin
            dp_vsync_d   <= 1'b0;
            vsync_tog_dp <= 1'b0;
        end else begin
            dp_vsync_d <= dp_vsync;
            if (dp_vsync && !dp_vsync_d)
                vsync_tog_dp <= ~vsync_tog_dp;
        end
    end

    (* ASYNC_REG = "TRUE" *) reg vs_s0, vs_s1, vs_s2;
    always @(posedge clk_sys) begin
        if (rst_sys) begin
            vs_s0 <= 1'b0;
            vs_s1 <= 1'b0;
            vs_s2 <= 1'b0;
        end else begin
            vs_s0 <= vsync_tog_dp;
            vs_s1 <= vs_s0;
            vs_s2 <= vs_s1;
        end
    end
    wire vsync_pulse = vs_s1 ^ vs_s2;

    // -------------------------------------------------------------------------
    // 2. Input button rising-edge detector & microsecond timer (clk_sys)
    // -------------------------------------------------------------------------
    reg [15:0]      input_bits_d;
    reg [SUB_W-1:0] sub_cnt;
    reg [15:0]      us_cnt;
    reg [31:0]      sum_us;

    wire input_edge = |(input_bits & ~input_bits_d);

    // Tiny 32/16 -> 16 serial restoring divider for exact avg_latency_us (0 DSP)
    reg        div_busy;
    reg [5:0]  div_bit;
    reg [31:0] div_num;
    reg [15:0] div_den;
    reg [15:0] div_rem;
    reg [14:0] div_quo;

    wire [16:0] div_rem_next = {div_rem, div_num[31]};
    wire        div_ge       = (div_rem_next >= {1'b0, div_den});

    always @(posedge clk_sys) begin
        if (rst_sys) begin
            input_bits_d    <= 16'd0;
            armed           <= 1'b0;
            sub_cnt         <= {SUB_W{1'b0}};
            us_cnt          <= 16'd0;
            last_latency_us <= 16'd0;
            min_latency_us  <= 16'd0;
            max_latency_us  <= 16'd0;
            avg_latency_us  <= 16'd0;
            sample_count    <= 16'd0;
            sum_us          <= 32'd0;
            div_busy        <= 1'b0;
            div_bit         <= 6'd0;
            div_num         <= 32'd0;
            div_den         <= 16'd1;
            div_rem         <= 16'd0;
            div_quo         <= 15'd0;
        end else begin
            input_bits_d <= input_bits;

            if (clear_stats) begin
                armed           <= 1'b0;
                sub_cnt         <= {SUB_W{1'b0}};
                us_cnt          <= 16'd0;
                last_latency_us <= 16'd0;
                min_latency_us  <= 16'd0;
                max_latency_us  <= 16'd0;
                avg_latency_us  <= 16'd0;
                sample_count    <= 16'd0;
                sum_us          <= 32'd0;
                div_busy        <= 1'b0;
            end else begin
                // Serial divider progression
                if (div_busy) begin
                    div_num <= {div_num[30:0], 1'b0};
                    if (div_ge) begin
                        div_rem <= div_rem_next[15:0] - div_den;
                        div_quo <= {div_quo[13:0], 1'b1};
                    end else begin
                        div_rem <= div_rem_next[15:0];
                        div_quo <= {div_quo[13:0], 1'b0};
                    end
                    if (div_bit == 6'd31) begin
                        div_busy       <= 1'b0;
                        avg_latency_us <= {div_quo, div_ge};
                    end else begin
                        div_bit <= div_bit + 6'd1;
                    end
                end

                // Measurement FSM
                if (!armed) begin
                    if (input_edge) begin
                        armed   <= 1'b1;
                        sub_cnt <= {SUB_W{1'b0}};
                        us_cnt  <= 16'd0;
                    end
                end else begin
                    if (vsync_pulse) begin
                        armed           <= 1'b0;
                        last_latency_us <= us_cnt;
                        if (sample_count == 16'd0) begin
                            min_latency_us <= us_cnt;
                            max_latency_us <= us_cnt;
                        end else begin
                            if (us_cnt < min_latency_us)
                                min_latency_us <= us_cnt;
                            if (us_cnt > max_latency_us)
                                max_latency_us <= us_cnt;
                        end
                        if ((sample_count != 16'hFFFF) &&
                            (sum_us <= (32'hFFFF_FFFF - {16'd0, us_cnt}))) begin
                            sample_count <= sample_count + 16'd1;
                            sum_us       <= sum_us + {16'd0, us_cnt};
                            // Start exact serial average divide
                            div_busy     <= 1'b1;
                            div_bit      <= 6'd0;
                            div_num      <= sum_us + {16'd0, us_cnt};
                            div_den      <= sample_count + 16'd1;
                            div_rem      <= 16'd0;
                            div_quo      <= 15'd0;
                        end
                    end else begin
                        if (sub_cnt == SUB_MAX) begin
                            sub_cnt <= {SUB_W{1'b0}};
                            if (us_cnt != 16'hFFFF)
                                us_cnt <= us_cnt + 16'd1;
                        end else begin
                            sub_cnt <= sub_cnt + {{(SUB_W-1){1'b0}}, 1'b1};
                        end
                    end
                end
            end
        end
    end

endmodule

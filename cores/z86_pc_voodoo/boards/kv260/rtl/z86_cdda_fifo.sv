`timescale 1ns/1ps

// Dual-clock Block-RAM FIFO for PS-to-PL 48 kHz stereo 16-bit CD-DA Redbook PCM.
// Write domain: aclk (75-150 MHz AXI-Lite MMIO from z86_control).
// Read domain:  audio_clk (24.576 MHz, popped once per 48 kHz DP audio frame).
//
// Default depth = 4096 stereo frames (85.33 ms @ 48 kHz, 4x RAMB36E2 on XCK26).
// Features:
//  - Symmetric dual-domain reset synchronization: asserting EITHER !aresetn OR
//    !audio_aresetn (e.g. during audio_clk_wiz reconfiguration) resets both
//    domains cleanly without pointer desync, wr_free underflow, or false
//    underruns, holding status_out[27] (FLUSHING) high until both domains exit
//    reset.
//  - Gray-code pointer CDC with ASYNC_REG synchronizers & DONT_TOUCH sources
//    (constrained via set_bus_skew in video.xdc).
//  - 3-stage settled CDC rapid-drain hardware flush so a write immediately
//    followed by a flush pulse can never be stranded by CDC skew.
//  - Dedicated reset-free SDP RAM blocks for deterministic RAMB36E2 inference,
//    registered status_out for clean aclk timing, and signed anti-pop decay.
module z86_cdda_fifo #(
    parameter integer ADDR_BITS = 12
) (
    input  wire        aclk,
    input  wire        aresetn,
    input  wire        wr_en,
    input  wire [31:0] wr_data,
    input  wire        ctrl_enable,
    input  wire        ctrl_flush_pulse,
    input  wire        ctrl_underrun_clr_pulse,
    output reg  [31:0] status_out,
    output reg  [15:0] underrun_count_out,

    input  wire        audio_clk,
    input  wire        audio_aresetn,
    input  wire        audio_run,
    input  wire        sample_pop,
    output reg  [15:0] sample_l,
    output reg  [15:0] sample_r
);

localparam integer DEPTH = (1 << ADDR_BITS);

function [ADDR_BITS:0] bin2gray;
    input [ADDR_BITS:0] b;
    begin
        bin2gray = b ^ (b >> 1);
    end
endfunction

function [ADDR_BITS:0] gray2bin;
    input [ADDR_BITS:0] g;
    integer i;
    begin
        gray2bin[ADDR_BITS] = g[ADDR_BITS];
        for (i = ADDR_BITS - 1; i >= 0; i = i - 1)
            gray2bin[i] = gray2bin[i + 1] ^ g[i];
    end
endfunction

// ---------------- Dual-domain reset synchronization ----------------
// Four single-pin async-assert / sync-deassert reset bridges (zero combinational
// logic on async CLR pins) plus an acyclic peer-ready handshake:
//   1. Any low pulse on aresetn or audio_aresetn asserts both domains' resets.
//   2. audio_clk exits reset only after aclk has synchronously cleared its
//      write pointers/toggles to 0.
//   3. aclk exits reset only after audio_clk has synchronously cleared its
//      read pointers/toggles to 0 AND exited reset (rd_ready_reg == 1).
(* ASYNC_REG = "TRUE" *) reg [1:0] wr_from_sys_rstn;
(* ASYNC_REG = "TRUE" *) reg [1:0] wr_from_aud_rstn;
(* ASYNC_REG = "TRUE" *) reg [1:0] rd_from_sys_rstn;
(* ASYNC_REG = "TRUE" *) reg [1:0] rd_from_aud_rstn;

always @(posedge aclk or negedge aresetn) begin
    if (!aresetn)
        wr_from_sys_rstn <= 2'b00;
    else
        wr_from_sys_rstn <= {wr_from_sys_rstn[0], 1'b1};
end

always @(posedge aclk or negedge audio_aresetn) begin
    if (!audio_aresetn)
        wr_from_aud_rstn <= 2'b00;
    else
        wr_from_aud_rstn <= {wr_from_aud_rstn[0], 1'b1};
end

always @(posedge audio_clk or negedge aresetn) begin
    if (!aresetn)
        rd_from_sys_rstn <= 2'b00;
    else
        rd_from_sys_rstn <= {rd_from_sys_rstn[0], 1'b1};
end

always @(posedge audio_clk or negedge audio_aresetn) begin
    if (!audio_aresetn)
        rd_from_aud_rstn <= 2'b00;
    else
        rd_from_aud_rstn <= {rd_from_aud_rstn[0], 1'b1};
end

wire wr_local_rst_n = wr_from_sys_rstn[1] && wr_from_aud_rstn[1];
wire rd_local_rst_n = rd_from_sys_rstn[1] && rd_from_aud_rstn[1];

(* ASYNC_REG = "TRUE" *) reg [1:0] wr_sys_ready_in_rd;
(* ASYNC_REG = "TRUE" *) reg [1:0] wr_aud_ready_in_rd;
always @(posedge audio_clk) begin
    if (!rd_local_rst_n) begin
        wr_sys_ready_in_rd <= 2'b00;
        wr_aud_ready_in_rd <= 2'b00;
    end else begin
        wr_sys_ready_in_rd <= {wr_sys_ready_in_rd[0], wr_from_sys_rstn[1]};
        wr_aud_ready_in_rd <= {wr_aud_ready_in_rd[0], wr_from_aud_rstn[1]};
    end
end

wire rd_rst_n = rd_local_rst_n && wr_sys_ready_in_rd[1] && wr_aud_ready_in_rd[1];

reg rd_ready_reg;
always @(posedge audio_clk) begin
    if (!rd_rst_n)
        rd_ready_reg <= 1'b0;
    else
        rd_ready_reg <= 1'b1;
end

(* ASYNC_REG = "TRUE" *) reg [1:0] rd_sys_ready_in_wr;
(* ASYNC_REG = "TRUE" *) reg [1:0] rd_aud_ready_in_wr;
always @(posedge aclk) begin
    if (!wr_local_rst_n) begin
        rd_sys_ready_in_wr <= 2'b00;
        rd_aud_ready_in_wr <= 2'b00;
    end else begin
        rd_sys_ready_in_wr <= {rd_sys_ready_in_wr[0], rd_from_sys_rstn[1]};
        rd_aud_ready_in_wr <= {rd_aud_ready_in_wr[0], rd_from_aud_rstn[1]};
    end
end

wire wr_peer_local_ready = wr_local_rst_n && rd_sys_ready_in_wr[1] && rd_aud_ready_in_wr[1];

(* ASYNC_REG = "TRUE" *) reg [1:0] rd_fully_ready_in_wr;
always @(posedge aclk) begin
    if (!wr_peer_local_ready)
        rd_fully_ready_in_wr <= 2'b00;
    else
        rd_fully_ready_in_wr <= {rd_fully_ready_in_wr[0], rd_ready_reg};
end

wire wr_rst_n = wr_peer_local_ready && rd_fully_ready_in_wr[1];

// ---------------- Simple Dual-Port Block RAM ----------------
(* ram_style = "block" *) reg [31:0] mem [0:DEPTH-1];
reg [31:0] rd_mem_q;

// ---------------- Write clock domain (aclk) ----------------
reg [ADDR_BITS:0]                       wr_ptr_bin;
(* DONT_TOUCH = "TRUE" *) reg [ADDR_BITS:0] wr_ptr_gray;
(* DONT_TOUCH = "TRUE" *) reg               wr_flush_req;
reg                                     wr_underrun_sticky;

(* ASYNC_REG = "TRUE" *) reg [ADDR_BITS:0] rd_ptr_gray_sync1;
(* ASYNC_REG = "TRUE" *) reg [ADDR_BITS:0] rd_ptr_gray_sync2;
(* ASYNC_REG = "TRUE" *) reg               rd_flush_ack_sync1;
(* ASYNC_REG = "TRUE" *) reg               rd_flush_ack_sync2;
(* ASYNC_REG = "TRUE" *) reg               rd_ur_tog_sync1;
(* ASYNC_REG = "TRUE" *) reg               rd_ur_tog_sync2;
reg                                        rd_ur_tog_prev;

// ---------------- Read clock domain (audio_clk) ----------------
reg [ADDR_BITS:0]                       rd_ptr_bin;
(* DONT_TOUCH = "TRUE" *) reg [ADDR_BITS:0] rd_ptr_gray;
reg                                     rd_flush_ack;
reg                                     rd_ur_tog;
reg                                     rd_valid_d1;

(* ASYNC_REG = "TRUE" *) reg [ADDR_BITS:0] wr_ptr_gray_sync1;
(* ASYNC_REG = "TRUE" *) reg [ADDR_BITS:0] wr_ptr_gray_sync2;
(* ASYNC_REG = "TRUE" *) reg               wr_enable_sync1;
(* ASYNC_REG = "TRUE" *) reg               wr_enable_sync2;
(* ASYNC_REG = "TRUE" *) reg               wr_flush_req_sync1;
(* ASYNC_REG = "TRUE" *) reg               wr_flush_req_sync2;
reg                                        wr_flush_req_sync3;

// Write-side status & pointer math
wire [ADDR_BITS:0] rd_ptr_sync_bin = gray2bin(rd_ptr_gray_sync2);
wire [ADDR_BITS:0] wr_level_raw    = wr_ptr_bin - rd_ptr_sync_bin;
wire [12:0]        wr_level;
generate
    if (ADDR_BITS == 12) begin : gen_lvl_12
        assign wr_level = wr_level_raw;
    end else begin : gen_lvl_lt12
        assign wr_level = {{(12 - ADDR_BITS){1'b0}}, wr_level_raw};
    end
endgenerate
wire [12:0]        wr_free         = DEPTH[12:0] - wr_level;
wire               wr_flushing     = !wr_rst_n || (wr_flush_req != rd_flush_ack_sync2);
wire               wr_full         = (wr_ptr_gray == {~rd_ptr_gray_sync2[ADDR_BITS:ADDR_BITS-1],
                                                       rd_ptr_gray_sync2[ADDR_BITS-2:0]});
wire               wr_empty        = (wr_ptr_gray == rd_ptr_gray_sync2);
wire               wr_accept       = wr_rst_n && wr_en && !wr_full && !wr_flushing && !ctrl_flush_pulse;
wire [ADDR_BITS:0] wr_ptr_bin_next = wr_ptr_bin + {{ADDR_BITS{1'b0}}, 1'b1};
wire               wr_ur_pulse     = rd_ur_tog_sync2 ^ rd_ur_tog_prev;

// Read-side status & pointer math
wire               rd_empty         = (rd_ptr_gray == wr_ptr_gray_sync2);
wire               rd_flush_busy    = (wr_flush_req_sync2 != rd_flush_ack);
wire               rd_flush_settled = (wr_flush_req_sync3 == wr_flush_req_sync2);
wire               rd_enable        = wr_enable_sync2 && audio_run;
wire               rd_pop_valid     = rd_rst_n && sample_pop && rd_enable && !rd_flush_busy && !rd_empty;
wire               rd_advance       = rd_rst_n && ((rd_flush_busy && !rd_empty) || rd_pop_valid);
wire [ADDR_BITS:0] rd_ptr_bin_next  = rd_ptr_bin + {{ADDR_BITS{1'b0}}, 1'b1};

// Dedicated reset-free SDP Block RAM blocks for deterministic 4x RAMB36E2 inference
always @(posedge aclk) begin
    if (wr_accept)
        mem[wr_ptr_bin[ADDR_BITS-1:0]] <= wr_data;
end

always @(posedge audio_clk) begin
    if (rd_advance)
        rd_mem_q <= mem[rd_ptr_bin[ADDR_BITS-1:0]];
end

always @(posedge aclk) begin
    if (!wr_rst_n) begin
        wr_ptr_bin         <= {(ADDR_BITS+1){1'b0}};
        wr_ptr_gray        <= {(ADDR_BITS+1){1'b0}};
        wr_flush_req       <= 1'b0;
        wr_underrun_sticky <= 1'b0;
        underrun_count_out <= 16'd0;
        rd_ptr_gray_sync1  <= {(ADDR_BITS+1){1'b0}};
        rd_ptr_gray_sync2  <= {(ADDR_BITS+1){1'b0}};
        rd_flush_ack_sync1 <= 1'b0;
        rd_flush_ack_sync2 <= 1'b0;
        rd_ur_tog_sync1    <= 1'b0;
        rd_ur_tog_sync2    <= 1'b0;
        rd_ur_tog_prev     <= 1'b0;
        status_out         <= {1'b1, 1'b0, 1'b1, 1'b0, 1'b1, 1'b0, DEPTH[12:0], 13'd0};
    end else begin
        rd_ptr_gray_sync1  <= rd_ptr_gray;
        rd_ptr_gray_sync2  <= rd_ptr_gray_sync1;
        rd_flush_ack_sync1 <= rd_flush_ack;
        rd_flush_ack_sync2 <= rd_flush_ack_sync1;
        rd_ur_tog_sync1    <= rd_ur_tog;
        rd_ur_tog_sync2    <= rd_ur_tog_sync1;
        rd_ur_tog_prev     <= rd_ur_tog_sync2;

        if (ctrl_flush_pulse && !wr_flushing)
            wr_flush_req <= ~wr_flush_req;

        if (wr_accept) begin
            wr_ptr_bin  <= wr_ptr_bin_next;
            wr_ptr_gray <= bin2gray(wr_ptr_bin_next);
        end

        if (ctrl_underrun_clr_pulse) begin
            wr_underrun_sticky <= 1'b0;
            underrun_count_out <= 16'd0;
        end else if (wr_ur_pulse) begin
            wr_underrun_sticky <= 1'b1;
            if (underrun_count_out != 16'hffff)
                underrun_count_out <= underrun_count_out + 16'd1;
        end

        status_out <= {
            1'b1,                                                // [31]    PRESENT signature
            wr_full,                                             // [30]    FIFO full
            wr_empty,                                            // [29]    FIFO empty
            ctrl_enable,                                         // [28]    CD-DA enabled
            wr_flushing || ctrl_flush_pulse,                     // [27]    Hardware flush/reset busy
            ctrl_underrun_clr_pulse ? 1'b0 : wr_underrun_sticky, // [26]    Underrun sticky flag
            wr_free,                                             // [25:13] Free stereo frames (0..4096)
            wr_level                                             // [12:0]  Buffered stereo frames (0..4096)
        };
    end
end

wire signed [15:0] cur_l_s = $signed(sample_l);
wire signed [15:0] cur_r_s = $signed(sample_r);
wire signed [15:0] shift_l = cur_l_s >>> 1;
wire signed [15:0] shift_r = cur_r_s >>> 1;
wire [15:0]        decay_l = (cur_l_s == -16'sd1) ? 16'd0 : shift_l[15:0];
wire [15:0]        decay_r = (cur_r_s == -16'sd1) ? 16'd0 : shift_r[15:0];

always @(posedge audio_clk) begin
    if (!rd_rst_n) begin
        rd_ptr_bin         <= {(ADDR_BITS+1){1'b0}};
        rd_ptr_gray        <= {(ADDR_BITS+1){1'b0}};
        rd_flush_ack       <= 1'b0;
        rd_ur_tog          <= 1'b0;
        rd_valid_d1        <= 1'b0;
        sample_l           <= 16'd0;
        sample_r           <= 16'd0;
        wr_ptr_gray_sync1  <= {(ADDR_BITS+1){1'b0}};
        wr_ptr_gray_sync2  <= {(ADDR_BITS+1){1'b0}};
        wr_enable_sync1    <= 1'b0;
        wr_enable_sync2    <= 1'b0;
        wr_flush_req_sync1 <= 1'b0;
        wr_flush_req_sync2 <= 1'b0;
        wr_flush_req_sync3 <= 1'b0;
    end else begin
        wr_ptr_gray_sync1  <= wr_ptr_gray;
        wr_ptr_gray_sync2  <= wr_ptr_gray_sync1;
        wr_enable_sync1    <= ctrl_enable;
        wr_enable_sync2    <= wr_enable_sync1;
        wr_flush_req_sync1 <= wr_flush_req;
        wr_flush_req_sync2 <= wr_flush_req_sync1;
        wr_flush_req_sync3 <= wr_flush_req_sync2;

        rd_valid_d1 <= rd_pop_valid;

        if (rd_advance) begin
            rd_ptr_bin  <= rd_ptr_bin_next;
            rd_ptr_gray <= bin2gray(rd_ptr_bin_next);
        end

        // Require wr_flush_req_sync3 == wr_flush_req_sync2 before acknowledging
        // so any wr_ptr_gray update preceding wr_flush_req has crossed sync2 first.
        if (rd_flush_busy && rd_flush_settled && rd_empty)
            rd_flush_ack <= wr_flush_req_sync2;

        if (!audio_run) begin
            sample_l <= 16'd0;
            sample_r <= 16'd0;
        end else if (rd_valid_d1 && !rd_flush_busy && rd_enable) begin
            sample_l <= rd_mem_q[15:0];
            sample_r <= rd_mem_q[31:16];
        end else if (sample_pop && (!rd_enable || rd_flush_busy || rd_empty)) begin
            // Smooth exponential decay (~0.33 ms to exact 0) avoids DC pop on pause/stop/underrun
            sample_l <= decay_l;
            sample_r <= decay_r;
            if (rd_enable && !rd_flush_busy && rd_empty)
                rd_ur_tog <= ~rd_ur_tog;
        end
    end
end

endmodule

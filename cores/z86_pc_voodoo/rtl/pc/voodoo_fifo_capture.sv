// voodoo_fifo_capture.sv - SST-1 BAR0 MMIO -> shared DDR4 command FIFO (voodoo_shm.h ABI)
// Phase 8 Tier 3: 512-entry BRAM posted-write queue + up to 16-beat AXI4 INCR burst drain
// + batched HEAD_ADDR publication + non-blocking local status/register reads.
`timescale 1ns/1ps
module voodoo_fifo_capture #(
    parameter [31:0] SLICE_BASE    = 32'h4E00_0000,
    parameter [31:0] RING_ENTRIES  = 32'd1302528,    // 0x9F0000 / 8
    parameter        INIT_HEADER   = 1'b1,
    parameter        DIRECT_MIRROR = 1'b1
) (
    input  wire        clk,
    input  wire        rst_n,

    input  wire [7:0]  bar0_base,
    input  wire        mem_enable,
    input  wire [31:0] init_enable,

    input  wire        mmio_valid,
    input  wire        mmio_write,
    input  wire [31:0] mmio_addr,
    input  wire [3:0]  mmio_be,
    input  wire [31:0] mmio_wdata,
    output wire        mmio_hit,
    output wire        mmio_done,
    output reg  [31:0] mmio_rdata,

    input  wire        vretrace,
    input  wire [1:0]  displayed_buffer,

    output reg  [31:0] m_axi_awaddr,
    output reg  [7:0]  m_axi_awlen,
    output wire [2:0]  m_axi_awsize,
    output wire [1:0]  m_axi_awburst,
    output reg         m_axi_awvalid,
    input  wire        m_axi_awready,
    output reg  [63:0] m_axi_wdata,
    output reg  [7:0]  m_axi_wstrb,
    output reg         m_axi_wlast,
    output reg         m_axi_wvalid,
    input  wire        m_axi_wready,
    input  wire [1:0]  m_axi_bresp,
    input  wire        m_axi_bvalid,
    output reg         m_axi_bready,
    output reg  [31:0] m_axi_araddr,
    output wire [7:0]  m_axi_arlen,
    output wire [2:0]  m_axi_arsize,
    output wire [1:0]  m_axi_arburst,
    output reg         m_axi_arvalid,
    input  wire        m_axi_arready,
    input  wire [63:0] m_axi_rdata,
    input  wire [1:0]  m_axi_rresp,
    input  wire        m_axi_rvalid,
    output reg         m_axi_rready,

    output reg         hdr_ready,
    output reg  [31:0] head,
    output reg  [31:0] tail_shadow,
    output reg  [31:0] prod_dropped,
    output reg  [31:0] clamp_violations,
    output reg  [31:0] captured_writes,
    output wire [31:0] sst_status
);
    localparam [31:0] SLICE_END  = SLICE_BASE + 32'h0100_0000;
    localparam [31:0] HDR_OFF    = 32'h0000_0000;
    localparam [31:0] RING_OFF   = 32'h0001_0000;
    localparam [31:0] TMU0_OFF   = 32'h00A0_0000;
    localparam [31:0] LFB_OFF    = 32'h00E0_0000;
    localparam [31:0] HEAD_ADDR  = SLICE_BASE + 32'h40;
    localparam [31:0] TAIL_ADDR  = SLICE_BASE + 32'h80;
    localparam [31:0] LINE3_ADDR = SLICE_BASE + 32'hC0;
    localparam [31:0] FLAGS_ADDR = SLICE_BASE + 32'h30;

    assign m_axi_awsize  = 3'd3;
    assign m_axi_awburst = 2'b01;
    assign m_axi_arlen   = 8'd0;
    assign m_axi_arsize  = 3'd3;
    assign m_axi_arburst = 2'b01;

    assign mmio_hit = mem_enable && (mmio_addr[31:24] == bar0_base);
    wire [23:0] boff = {mmio_addr[23:2], 2'b00};
    wire [1:0]  lowest_be = mmio_be[0] ? 2'd0 : mmio_be[1] ? 2'd1 : mmio_be[2] ? 2'd2 : 2'd3;
    wire [23:0] boff_acc = boff | {22'd0, lowest_be};
    wire is_reg  = (boff[23:22] == 2'b00);
    wire is_lfb  = (boff[23:22] == 2'b01);
    wire is_tex0 = (boff[23:22] == 2'b10);
    wire is_status_rd   = is_reg && (boff[9:2] == 8'h00);
    wire is_fbiinit2_rd = is_reg && (boff[9:2] == 8'h86);
    wire is_dacdata_wr  = is_reg && (boff[9:2] == 8'h8b);
    wire is_sync_wr     = is_reg && ((boff[9:2] == 8'h48) ||
                                     (boff[9:2] == 8'h49));
    wire is_swap_wr     = is_reg &&  (boff[9:2] == 8'h4A);
    wire is_lfb_mirror_wr = DIRECT_MIRROR && (is_lfb && !boff_acc[21]);

    localparam [4:0] S_RESET_INIT = 5'd0,
                     S_INIT_WR    = 5'd1,
                     S_IDLE       = 5'd2,
                     S_RD_L3      = 5'd3,
                     S_RD_TAIL    = 5'd4,
                     S_CHECK      = 5'd5,
                     S_WR_ENTRY   = 5'd6,
                     S_WR_MIRROR  = 5'd7,
                     S_WR_HEAD    = 5'd8,
                     S_AXI_WR     = 5'd9,
                     S_AXI_WR_B   = 5'd10,
                     S_AXI_RD     = 5'd11,
                     S_AXI_RD_R   = 5'd12,
                     S_DONE       = 5'd13,
                     S_FULL_WAIT  = 5'd14,
                     S_RD_LFB     = 5'd15,
                     S_RD_FLAGS   = 5'd16,
                     S_RD_L3_EVAL = 5'd17;
    reg [4:0] state, ret_state, rd_ret_state;

    localparam int PQ_BITS  = 9;
    localparam int PQ_DEPTH = 512;
    (* ram_style = "block" *) reg [61:0] pq_mem [0:PQ_DEPTH-1];
    reg [PQ_BITS-1:0] pq_wptr, pq_rptr;
    reg [PQ_BITS:0]   pq_count;
    reg [PQ_BITS:0]   pq_lfb_cnt;
    reg [61:0]        pq_rdata;

    localparam [2:0] D_IDLE        = 3'd0,
                     D_PREFETCH    = 3'd1,
                     D_BURST_SEND  = 3'd2,
                     D_BURST_BWAIT = 3'd3,
                     D_MIRROR_SEND = 3'd4,
                     D_HEAD_SEND   = 3'd5;

    reg [2:0]  d_state;
    wire       drain_active = (d_state != D_IDLE);
    reg [4:0]  d_burst_len;
    reg [4:0]  d_beats_left;
    reg [6:0]  d_head_unpub;
    // Pipeline up to 7 outstanding HP2 write bursts; wait for b_inflight==0 only before HEAD_ADDR.
    reg [3:0]  b_inflight;
    reg        d_need_mirror;
    reg [23:0] d_off;
    reg [31:0] d_data;
    reg [3:0]  d_be;
    reg        d_tex0, d_lfb;

    wire [31:0] d_mirror_addr = d_tex0 ? (SLICE_BASE + TMU0_OFF + {10'd0, d_off[21:2], 2'b00})
                                       : (SLICE_BASE + LFB_OFF  + {11'd0, d_off[20:2], 2'b00});
    wire [7:0]  d_mirror_strb = d_mirror_addr[2] ? {d_be, 4'b0000} : {4'b0000, d_be};

    wire guest_axi_busy = (state == S_AXI_WR) || (state == S_AXI_WR_B) ||
                          (state == S_AXI_RD) || (state == S_AXI_RD_R) ||
                          (state == S_RESET_INIT) || (state == S_INIT_WR) ||
                          (state == S_WR_ENTRY) || (state == S_WR_MIRROR) ||
                          (state == S_WR_HEAD) || (state == S_RD_TAIL) ||
                          (state == S_CHECK);

    wire        pq_full  = (pq_count >= PQ_DEPTH);
    wire        pq_empty = (pq_count == 0);

    wire [31:0] head_dsp, head_ddr_dsp, slot_dsp, captured_writes_dsp, enq_seq_dsp, clamp_violations_dsp;
    wire [25:0] sync_timer_dsp;
    wire [31:0] head_minus_tail_c, pq_used, ring_free_q_w, ring_free_rd, slots_to_wrap;
    wire [31:0] l3_ring_used_c, head_p1_c, enq_seq_p1_c, slot_plus_blen_c, slot_minus_ring_c;
    wire [31:0] d0_c, d1_c, d2_c, d3_c;
    wire        pq_space_lt_c, ring_low_lt_c, head_tail_lt_c, slot_lt_ring_c;
    wire [31:0] pq_space_y, ring_low_y, head_tail_y;
    wire        u_hmt_co, u_pqu_co, u_rfq_co, u_rfr_co, u_stw_co, u_l3r_co, u_hp1_co, u_ep1_co;
    wire        u_spb_co, u_d0_co, u_d1_co, u_d2_co, u_d3_co;
    wire [31:0] pq_extra_c = {22'd0, pq_count} + {25'd0, d_head_unpub} + (drain_active ? 32'd16 : 32'd0);

    always @* begin
        head             = head_dsp;
        head_ddr         = head_ddr_dsp;
        slot             = slot_dsp;
        captured_writes  = captured_writes_dsp;
        enq_seq          = enq_seq_dsp;
        clamp_violations = clamp_violations_dsp;
        sync_timer       = sync_timer_dsp;
    end

    dsp_addsub48 #(.W(32)) u_head_minus_tail (
        .a(head_dsp), .b(tail_shadow), .en(1'b1), .sub(1'b1), .cin(1'b0),
        .y(head_minus_tail_c), .cout(u_hmt_co)
    );
    dsp_addsub48 #(.W(32)) u_pq_used (
        .a(head_minus_tail_c), .b(pq_extra_c), .en(1'b1), .sub(1'b0), .cin(1'b0),
        .y(pq_used), .cout(u_pqu_co)
    );
    dsp_addsub48 #(.W(32)) u_pq_space_cmp (
        .a(pq_used), .b(RING_ENTRIES - 32'd4), .en(1'b1), .sub(1'b1), .cin(1'b0),
        .y(pq_space_y), .cout(pq_space_lt_c)
    );
    dsp_addsub48 #(.W(32)) u_ring_low_cmp (
        .a(ring_used_q), .b(RING_ENTRIES - (RING_ENTRIES >> 4)), .en(1'b1), .sub(1'b1), .cin(1'b0),
        .y(ring_low_y), .cout(ring_low_lt_c)
    );
    dsp_addsub48 #(.W(32)) u_head_tail_cmp (
        .a(head_minus_tail_c), .b(RING_ENTRIES), .en(1'b1), .sub(1'b1), .cin(1'b0),
        .y(head_tail_y), .cout(head_tail_lt_c)
    );
    dsp_addsub48 #(.W(32)) u_ring_free_q (
        .a(RING_ENTRIES), .b(ring_used_q), .en(1'b1), .sub(1'b1), .cin(1'b0),
        .y(ring_free_q_w), .cout(u_rfq_co)
    );
    dsp_addsub48 #(.W(32)) u_ring_free_rd (
        .a(RING_ENTRIES), .b(l3_ring_used_q), .en(1'b1), .sub(1'b1), .cin(1'b0),
        .y(ring_free_rd), .cout(u_rfr_co)
    );
    dsp_addsub48 #(.W(32)) u_slots_to_wrap (
        .a(RING_ENTRIES), .b(slot_dsp), .en(1'b1), .sub(1'b1), .cin(1'b0),
        .y(slots_to_wrap), .cout(u_stw_co)
    );
    dsp_addsub48 #(.W(32)) u_l3_ring_used (
        .a(head_dsp), .b(rd_data_q[31:0]), .en(1'b1), .sub(1'b1), .cin(1'b0),
        .y(l3_ring_used_c), .cout(u_l3r_co)
    );
    dsp_addsub48 #(.W(32)) u_head_p1 (
        .a(head_dsp), .b(32'd0), .en(1'b1), .sub(1'b0), .cin(1'b1),
        .y(head_p1_c), .cout(u_hp1_co)
    );
    dsp_addsub48 #(.W(32)) u_enq_seq_p1 (
        .a(enq_seq_dsp), .b(32'd0), .en(1'b1), .sub(1'b0), .cin(1'b1),
        .y(enq_seq_p1_c), .cout(u_ep1_co)
    );
    dsp_addsub48 #(.W(32)) u_slot_plus_blen (
        .a(slot_dsp), .b({27'd0, d_burst_len}), .en(1'b1), .sub(1'b0), .cin(1'b0),
        .y(slot_plus_blen_c), .cout(u_spb_co)
    );
    dsp_addsub48 #(.W(32)) u_slot_minus_ring (
        .a(slot_plus_blen_c), .b(RING_ENTRIES), .en(1'b1), .sub(1'b1), .cin(1'b0),
        .y(slot_minus_ring_c), .cout(slot_lt_ring_c)
    );
    dsp_addsub48 #(.W(32)) u_swap_d0 (
        .a(rd_data_q[31:0]), .b(swap_seq[0]), .en(1'b1), .sub(1'b1), .cin(1'b0),
        .y(d0_c), .cout(u_d0_co)
    );
    dsp_addsub48 #(.W(32)) u_swap_d1 (
        .a(rd_data_q[31:0]), .b(swap_seq[1]), .en(1'b1), .sub(1'b1), .cin(1'b0),
        .y(d1_c), .cout(u_d1_co)
    );
    dsp_addsub48 #(.W(32)) u_swap_d2 (
        .a(rd_data_q[31:0]), .b(swap_seq[2]), .en(1'b1), .sub(1'b1), .cin(1'b0),
        .y(d2_c), .cout(u_d2_co)
    );
    dsp_addsub48 #(.W(32)) u_swap_d3 (
        .a(rd_data_q[31:0]), .b(swap_seq[3]), .en(1'b1), .sub(1'b1), .cin(1'b0),
        .y(d3_c), .cout(u_d3_co)
    );

    wire d_burst_bwait_fire = (d_state == D_BURST_BWAIT) && (!m_axi_awvalid || m_axi_awready);
    wire d_head_send_fire   = (d_state == D_HEAD_SEND) && m_axi_bvalid && m_axi_bready;
    wire s_wr_head_fire     = (state == S_WR_HEAD);
    wire s_idle_wr_be       = (state == S_IDLE) && mmio_valid && mmio_hit && mmio_write && (|mmio_be);
    wire clamp_inc_en       = ((state == S_AXI_WR) && !in_slice(w_addr)) ||
                              ((state == S_AXI_RD) && !in_slice(r_addr));
    wire sync_timer_clr     = (!(sync_req || swap_stall)) || !ring_pending ||
                              (tail_shadow != sync_seen_tail) ||
                              (s_idle_wr_be && is_sync_wr);
    wire sync_timer_inc     = !sync_timer_clr && !sync_expired && !(&sync_timer_dsp);

    dsp_cnt48 #(.W(32)) u_cnt_head (
        .clk(clk), .rst_n(rst_n), .clr(1'b0),
        .load_en(d_head_send_fire), .load_val(head_ddr_dsp),
        .en(s_wr_head_fire), .sub(1'b0), .step(32'd0), .cin(1'b1),
        .q(head_dsp)
    );
    dsp_cnt48 #(.W(32)) u_cnt_head_ddr (
        .clk(clk), .rst_n(rst_n), .clr(1'b0),
        .load_en(s_wr_head_fire && !d_burst_bwait_fire), .load_val(head_p1_c),
        .en(d_burst_bwait_fire), .sub(1'b0), .step({27'd0, d_burst_len}), .cin(1'b0),
        .q(head_ddr_dsp)
    );
    dsp_cnt48 #(.W(32)) u_cnt_captured_writes (
        .clk(clk), .rst_n(rst_n), .clr(1'b0),
        .load_en(1'b0), .load_val(32'd0),
        .en(d_burst_bwait_fire || s_wr_head_fire), .sub(1'b0),
        .step(d_burst_bwait_fire ? {27'd0, d_burst_len} : 32'd1), .cin(1'b0),
        .q(captured_writes_dsp)
    );
    dsp_cnt48 #(.W(32)) u_cnt_enq_seq (
        .clk(clk), .rst_n(rst_n), .clr(1'b0),
        .load_en(1'b0), .load_val(32'd0),
        .en(do_enq || s_wr_head_fire), .sub(1'b0), .step(32'd0), .cin(1'b1),
        .q(enq_seq_dsp)
    );
    dsp_cnt48 #(.W(32)) u_cnt_slot (
        .clk(clk), .rst_n(rst_n),
        .clr(!d_burst_bwait_fire && s_wr_head_fire && (slot_dsp == RING_ENTRIES - 32'd1)),
        .load_en(d_burst_bwait_fire && !slot_lt_ring_c), .load_val(slot_minus_ring_c),
        .en(d_burst_bwait_fire || s_wr_head_fire), .sub(1'b0),
        .step(d_burst_bwait_fire ? {27'd0, d_burst_len} : 32'd1), .cin(1'b0),
        .q(slot_dsp)
    );
    dsp_cnt48 #(.W(32)) u_cnt_clamp_violations (
        .clk(clk), .rst_n(rst_n), .clr(1'b0),
        .load_en(1'b0), .load_val(32'd0),
        .en(clamp_inc_en), .sub(1'b0), .step(32'd0), .cin(1'b1),
        .q(clamp_violations_dsp)
    );
    dsp_cnt48 #(.W(26)) u_cnt_sync_timer (
        .clk(clk), .rst_n(rst_n), .clr(sync_timer_clr),
        .load_en(1'b0), .load_val(26'd0),
        .en(sync_timer_inc), .sub(1'b0), .step(26'd0), .cin(1'b1),
        .q(sync_timer_dsp)
    );
    wire unused_voodoo_dsp = ^{u_hmt_co, u_pqu_co, u_rfq_co, u_rfr_co, u_stw_co, u_l3r_co,
                               u_hp1_co, u_ep1_co, u_spb_co, u_d0_co, u_d1_co, u_d2_co, u_d3_co,
                               pq_space_y, ring_low_y, head_tail_y};

    reg [31:0] slot;
    reg [31:0] head_ddr;
    reg [7:0]  dac_reg [0:7];
    reg [7:0]  dac_read_result;
    reg [31:0] fbiinit2_store;
    reg [31:0] fbiinit0_store, fbiinit1_store, fbiinit3_store, fbiinit4_store;
    integer di;
    reg [3:0]  init_idx;
    reg [23:0] req_off;
    reg [31:0] req_data;
    reg [3:0]  req_be;
    reg        req_tex0, req_lfb;
    reg [7:0]  full_timer;
    reg        vretrace_prev;
    reg [11:0] vline_div;
    reg [11:0] vretrace_line;

    reg [31:0] w_addr;
    reg [63:0] w_data;
    reg [7:0]  w_strb;
    reg [31:0] r_addr;
    reg [63:0] rd_data_q;

    function automatic in_slice(input [31:0] a);
        in_slice = (a >= SLICE_BASE) && (a < SLICE_END) && (a[2:0] == 3'b000);
    endfunction

    reg         mmio_done_q;
    reg         ring_space_ok_q;
    reg  [31:0] enq_seq;
    reg  [31:0] swap_seq [0:3];
    reg  [1:0]  swap_wr_ptr, swap_rd_ptr;
    reg  [2:0]  swap_cnt;
    reg         swap_ge2_q;
    reg         swap_drained_q;
    reg         swap_pub_pend;
    reg  [3:0]  l3_slot_done_q;
    reg         l3_head_eq_tail_q;
    reg  [31:0] l3_ring_used_q;
    wire        swap_stall = swap_ge2_q;

    // Registered ring occupancy derivatives to eliminate 32-bit subtractors on
    // read_needs_drain and sst_status -> mmio_rdata/CE paths.
    reg  [31:0] ring_used_q;
    reg         ring_low_q;
    reg  [15:0] memfifo_free_q;

    reg  [25:0] sync_timer;
    reg         sync_expired;
    reg  [31:0] sync_seen_tail;
    reg         daemon_alive;
    reg         sync_req;
    wire        ring_pending = (head != tail_shadow) || !pq_empty || drain_active || (d_head_unpub != 0) || (b_inflight != 4'd0);
    wire        sync_busy    = (sync_req || swap_ge2_q) && ring_pending && daemon_alive && !sync_expired;
    wire        busy = ((state != S_IDLE) && (state != S_DONE) && (state != S_RD_L3) && (state != S_RD_L3_EVAL) && (state != S_RD_FLAGS)) || sync_busy;
    wire [15:0] memfifo_free_rd = (ring_free_rd > 32'hFFFF) ? 16'hFFFF : ring_free_rd[15:0];
    wire [9:0]  pq_free_slots = PQ_DEPTH - pq_count;
    wire [5:0]  pci_fifo_free = (pq_free_slots >= 10'd63) ? 6'h3F : pq_free_slots[5:0];
    // SST-1 status[6] is active-low vertical retrace (1=active display, 0=in vblank/retrace).
    // Synthesize from the 60 Hz vretrace_line counter (0..479 active, 480..524 retrace) so it
    // toggles reliably even when VGA_ONDEMAND_SCANOUT=1 ties video_vsync to 0.
    wire        sst_vretrace_n = (vretrace_line < 12'd480);
    assign sst_status = {1'b0, swap_cnt[2:0], memfifo_free_q, displayed_buffer,
                         busy, 1'b0, busy, sst_vretrace_n, pci_fifo_free};

    // Refresh TAIL_ADDR whenever any swap is pending (!swap_drained_q) so swap_cnt
    // accurately decrements 1->0 for games polling grBufferNumPending()==0 (e.g. Carmageddon),
    // while still returning busy=0 for rem_swaps<2 (full triple buffering).
    wire read_needs_drain = (is_status_rd && (sync_req || !swap_drained_q || ring_low_q)) || (is_lfb && !boff[21]);
    wire drain_not_quiet  = !pq_empty || drain_active || (d_head_unpub != 0) || (b_inflight != 4'd0);

    wire [31:0] entry_addr    = SLICE_BASE + RING_OFF + {8'd0, slot[20:0], 3'b000};
    wire [9:0]  beats_to_4kb  = 10'd512 - {1'b0, entry_addr[11:3]};
    wire [4:0]  lim_q         = (pq_count >= 10'd16) ? 5'd16 : pq_count[4:0];
    wire [4:0]  lim_wrap      = (slots_to_wrap >= 32'd16) ? 5'd16 : slots_to_wrap[4:0];
    wire [4:0]  lim_4kb       = (beats_to_4kb >= 10'd16) ? 5'd16 : beats_to_4kb[4:0];
    wire [4:0]  lim_min1      = (lim_q < lim_wrap) ? lim_q : lim_wrap;
    wire [4:0]  lim_min2      = (lim_min1 < lim_4kb) ? lim_min1 : lim_4kb;
    wire [4:0]  next_burst_len = (pq_lfb_cnt == 0) ? ((lim_min2 == 0) ? 5'd1 : lim_min2) : 5'd1;

    reg [31:0] init_addr;
    reg [63:0] init_data;
    always @* begin
        case (init_idx)
            4'd0: begin init_addr = SLICE_BASE + 32'h00; init_data = {32'h0000_0001, 32'h3158_4456}; end
            4'd1: begin init_addr = SLICE_BASE + 32'h08; init_data = {32'h0100_0000, 32'h0001_0000}; end
            4'd2: begin init_addr = SLICE_BASE + 32'h10; init_data = {RING_ENTRIES,  32'h0001_0000}; end
            4'd3: begin init_addr = SLICE_BASE + 32'h18; init_data = {32'h0040_0000, 32'h00A0_0000}; end
            4'd4: begin init_addr = SLICE_BASE + 32'h20; init_data = {32'h0020_0000, 32'h00E0_0000}; end
            4'd5: begin init_addr = SLICE_BASE + 32'h28; init_data = {32'd480, 32'd640}; end
            4'd6: begin init_addr = SLICE_BASE + 32'h30; init_data = {32'd0, 32'h1 | (DIRECT_MIRROR ? 32'h2 : 32'h0)}; end
            4'd7: begin init_addr = SLICE_BASE + 32'h40; init_data = 64'd0; end
            default: begin init_addr = SLICE_BASE + 32'h80; init_data = 64'd0; end
        endcase
    end

    wire [31:0] mirror_addr = req_tex0 ? (SLICE_BASE + TMU0_OFF + {10'd0, req_off[21:2], 2'b00})
                                       : (SLICE_BASE + LFB_OFF  + {11'd0, req_off[20:2], 2'b00});
    wire        mirror_ok   = DIRECT_MIRROR && (req_lfb && !req_off[21]);
    wire [7:0]  mirror_strb = mirror_addr[2] ? {req_be, 4'b0000} : {4'b0000, req_be};
    wire [63:0] mirror_data = {req_data, req_data};

    wire do_enq = (state == S_IDLE) && mmio_valid && mmio_hit && mmio_write && (|mmio_be) &&
                  !pq_full && ring_space_ok_q && hdr_ready;
    wire do_enq_lfb = do_enq && is_lfb_mirror_wr;
    wire fast_wr_zero_be = (state == S_IDLE) && mmio_valid && mmio_hit && mmio_write && !(|mmio_be);
    wire fast_wr_accept  = do_enq || fast_wr_zero_be;
    assign mmio_done     = mmio_done_q || fast_wr_accept;

    // Batch HEAD_ADDR publication to 64 entries (4x fewer HP2 round-trips on Blood/Carmageddon)
    // while still flushing immediately on queue idle, swapbufferCMD, or sync/LFB read.
    wire want_head_pub = (d_head_unpub != 0) &&
                         ((d_head_unpub >= 7'd64) || pq_empty || swap_pub_pend ||
                          (mmio_valid && mmio_hit && !mmio_write && read_needs_drain));

    reg do_deq;
    reg do_deq_lfb;
    always @* begin
        do_deq = 1'b0;
        do_deq_lfb = 1'b0;
        if (d_state == D_IDLE && !guest_axi_busy && hdr_ready && !want_head_pub && !pq_empty && (b_inflight < 4'd6)) begin
            do_deq = 1'b1;
        end else if (d_state == D_PREFETCH && d_burst_len > 5'd1) begin
            do_deq = 1'b1;
        end else if (d_state == D_BURST_SEND && m_axi_wvalid && m_axi_wready && d_beats_left > 5'd2) begin
            do_deq = 1'b1;
        end
        if (d_state == D_PREFETCH && DIRECT_MIRROR && pq_rdata[61] && !pq_rdata[21]) begin
            do_deq_lfb = 1'b1;
        end
    end

    always @(posedge clk) begin
        if (do_deq)
            pq_rdata <= pq_mem[pq_rptr];
    end

    always @(posedge clk) begin
        if (!rst_n) begin
            state <= INIT_HEADER ? S_RESET_INIT : S_IDLE;
            ret_state <= S_IDLE;
            rd_ret_state <= S_IDLE;
            hdr_ready <= !INIT_HEADER;
            tail_shadow <= 32'd0;
            prod_dropped <= 32'd0;
            init_idx <= 4'd0;
            mmio_done_q <= 1'b0;
            ring_space_ok_q <= 1'b1;
            swap_wr_ptr <= 2'd0;
            swap_rd_ptr <= 2'd0;
            swap_cnt <= 3'd0;
            swap_ge2_q <= 1'b0;
            swap_drained_q <= 1'b1;
            swap_pub_pend <= 1'b0;
            l3_slot_done_q <= 4'd0;
            l3_head_eq_tail_q <= 1'b1;
            l3_ring_used_q <= 32'd0;
            ring_used_q <= 32'd0;
            ring_low_q <= 1'b0;
            memfifo_free_q <= 16'hFFFF;
            for (di = 0; di < 4; di = di + 1) swap_seq[di] <= 32'd0;
            mmio_rdata <= 32'd0;
            dac_read_result <= 8'd0;
            fbiinit2_store <= 32'd0;
            fbiinit0_store <= 32'd0;
            fbiinit1_store <= 32'd0;
            fbiinit3_store <= 32'd0;
            fbiinit4_store <= 32'd0;
            for (di = 0; di < 8; di = di + 1) dac_reg[di] <= 8'd0;
            m_axi_awvalid <= 1'b0;
            m_axi_awlen   <= 8'd0;
            m_axi_wvalid  <= 1'b0;
            m_axi_wlast   <= 1'b1;
            m_axi_bready  <= 1'b0;
            m_axi_arvalid <= 1'b0;
            m_axi_rready  <= 1'b0;
            m_axi_awaddr  <= SLICE_BASE;
            m_axi_araddr  <= SLICE_BASE;
            m_axi_wdata   <= 64'd0;
            m_axi_wstrb   <= 8'd0;
            full_timer    <= 8'd0;
            vretrace_prev <= 1'b0;
            vline_div     <= 12'd0;
            vretrace_line <= 12'd0;
            sync_expired  <= 1'b0;
            sync_seen_tail <= 32'd0;
            daemon_alive  <= 1'b0;
            sync_req      <= 1'b0;
            req_off <= 24'd0; req_data <= 32'd0; req_be <= 4'd0; req_tex0 <= 1'b0; req_lfb <= 1'b0;
            w_addr <= SLICE_BASE; w_data <= 64'd0; w_strb <= 8'd0; r_addr <= SLICE_BASE; rd_data_q <= 64'd0;
            pq_wptr <= 0; pq_rptr <= 0; pq_count <= 0; pq_lfb_cnt <= 0;
            d_state <= D_IDLE;
            d_burst_len <= 5'd0;
            d_beats_left <= 5'd0;
            d_head_unpub <= 7'd0;
            b_inflight   <= 4'd0;
            d_need_mirror <= 1'b0;
            d_off <= 24'd0; d_data <= 32'd0; d_be <= 4'd0; d_tex0 <= 1'b0; d_lfb <= 1'b0;
        end else begin
            mmio_done_q <= 1'b0;
            ring_space_ok_q <= pq_space_lt_c;
            ring_used_q <= head_minus_tail_c;
            ring_low_q <= !ring_low_lt_c;
            memfifo_free_q <= (ring_free_q_w > 32'hFFFF) ? 16'hFFFF : ring_free_q_w[15:0];
            if ((!(sync_req || swap_stall)) || !ring_pending || tail_shadow != sync_seen_tail) begin
                sync_seen_tail <= tail_shadow;
                sync_expired <= 1'b0;
            end else if (!sync_expired) begin
                if (&sync_timer) sync_expired <= 1'b1;
            end
            vretrace_prev <= vretrace;
            if (vretrace && !vretrace_prev) begin
                vline_div <= 12'd0;
                vretrace_line <= 12'd0;
            end else if (vline_div == 12'd3174) begin
                vline_div <= 12'd0;
                vretrace_line <= (vretrace_line == 12'd524) ? 12'd0 : (vretrace_line + 12'd1);
            end else begin
                vline_div <= vline_div + 12'd1;
            end

            case (state)
            S_RESET_INIT: begin
                w_addr <= init_addr; w_data <= init_data; w_strb <= 8'hFF;
                ret_state <= S_INIT_WR;
                state <= S_AXI_WR;
            end
            S_INIT_WR: begin
                if (init_idx == 4'd8) begin
                    hdr_ready <= 1'b1;
                    state <= S_IDLE;
                end else begin
                    init_idx <= init_idx + 4'd1;
                    state <= S_RESET_INIT;
                end
            end
            S_IDLE: begin
                if (mmio_valid && mmio_hit && !(!mmio_write && read_needs_drain && drain_not_quiet)) begin
                    if (!mmio_write) begin
                        if (is_status_rd) begin
                            if (sync_req || !swap_drained_q || ring_low_q) begin
                                r_addr <= TAIL_ADDR;
                                rd_ret_state <= S_RD_L3;
                                state <= S_AXI_RD;
                            end else begin
                                mmio_rdata <= sst_status & ~32'h0000_0380;
                                mmio_done_q <= 1'b1;
                                state <= S_DONE;
                            end
                        end else if (is_fbiinit2_rd && init_enable[2]) begin
                            mmio_rdata <= {24'd0, dac_read_result};
                            mmio_done_q <= 1'b1;
                            state <= S_DONE;
                        end else if (is_fbiinit2_rd) begin
                            mmio_rdata <= fbiinit2_store;
                            mmio_done_q <= 1'b1;
                            state <= S_DONE;
                        end else if (is_reg && boff[9:2] == 8'h84) begin
                            mmio_rdata <= fbiinit0_store;
                            mmio_done_q <= 1'b1;
                            state <= S_DONE;
                        end else if (is_reg && boff[9:2] == 8'h85) begin
                            mmio_rdata <= fbiinit1_store;
                            mmio_done_q <= 1'b1;
                            state <= S_DONE;
                        end else if (is_reg && boff[9:2] == 8'h87) begin
                            mmio_rdata <= fbiinit3_store;
                            mmio_done_q <= 1'b1;
                            state <= S_DONE;
                        end else if (is_reg && boff[9:2] == 8'h80) begin
                            mmio_rdata <= fbiinit4_store;
                            mmio_done_q <= 1'b1;
                            state <= S_DONE;
                        end else if (is_reg && boff[9:2] == 8'h81) begin
                            mmio_rdata <= {20'd0, vretrace_line};
                            mmio_done_q <= 1'b1;
                            state <= S_DONE;
                        end else if (is_reg && boff[9:2] == 8'h82) begin
                            mmio_rdata <= {6'd0, vline_div[11:2], 4'd0, vretrace_line};
                            mmio_done_q <= 1'b1;
                            state <= S_DONE;
                        end else if (is_lfb && !boff[21]) begin
                            req_off <= boff;
                            r_addr <= SLICE_BASE + LFB_OFF + {11'd0, boff[20:3], 3'b000};
                            rd_ret_state <= S_RD_LFB;
                            state <= S_AXI_RD;
                        end else begin
                            mmio_rdata <= 32'd0;
                            mmio_done_q <= 1'b1;
                            state <= S_DONE;
                        end
                    end else if (|mmio_be) begin
                        req_off  <= boff_acc;
                        req_data <= mmio_wdata;
                        if (is_dacdata_wr) begin
                            if (!mmio_wdata[11])
                                dac_reg[mmio_wdata[10:8]] <= mmio_wdata[7:0];
                            else begin
                                dac_read_result <= dac_reg[mmio_wdata[10:8]];
                                case (dac_reg[7])
                                    8'h01: dac_read_result <= 8'h55;
                                    8'h07: dac_read_result <= 8'h71;
                                    8'h0b: dac_read_result <= 8'h79;
                                    default: dac_read_result <= dac_reg[mmio_wdata[10:8]];
                                endcase
                            end
                        end
                        if (is_reg && boff[9:2] == 8'h86) fbiinit2_store <= mmio_wdata;
                        if (is_reg && boff[9:2] == 8'h84) fbiinit0_store <= mmio_wdata;
                        if (is_reg && boff[9:2] == 8'h85) fbiinit1_store <= mmio_wdata;
                        if (is_reg && boff[9:2] == 8'h87) fbiinit3_store <= mmio_wdata;
                        if (is_reg && boff[9:2] == 8'h80) fbiinit4_store <= mmio_wdata;
                        if (is_sync_wr) begin
                            sync_req <= 1'b1;
                            sync_expired <= 1'b0;
                        end
                        req_be   <= mmio_be;
                        req_tex0 <= is_tex0;
                        req_lfb  <= is_lfb;
                        if (!pq_full && ring_space_ok_q && hdr_ready) begin
                            pq_mem[pq_wptr] <= {is_lfb, is_tex0, mmio_be, mmio_wdata, boff_acc};
                            pq_wptr <= pq_wptr + 9'd1;
                            if (is_swap_wr) begin
                                swap_pub_pend <= 1'b1;
                                if (swap_cnt < 3'd4) begin
                                    swap_seq[swap_wr_ptr] <= enq_seq_p1_c;
                                    swap_wr_ptr <= swap_wr_ptr + 2'd1;
                                    swap_cnt <= swap_cnt + 3'd1;
                                    swap_ge2_q <= (swap_cnt >= 3'd1);
                                    swap_drained_q <= 1'b0;
                                end
                            end
                            // 1-cycle combinational accept via fast_wr_accept: stay in S_IDLE (no S_DONE bubble)
                            state <= S_IDLE;
                        end else if (pq_full || drain_not_quiet) begin
                            state <= S_IDLE;
                        end else if (!head_tail_lt_c) begin
                            r_addr <= TAIL_ADDR;
                            rd_ret_state <= S_RD_TAIL;
                            state <= S_AXI_RD;
                        end else begin
                            if (is_swap_wr) begin
                                swap_pub_pend <= 1'b1;
                                if (swap_cnt < 3'd4) begin
                                    swap_seq[swap_wr_ptr] <= enq_seq_p1_c;
                                    swap_wr_ptr <= swap_wr_ptr + 2'd1;
                                    swap_cnt <= swap_cnt + 3'd1;
                                    swap_ge2_q <= (swap_cnt >= 3'd1);
                                    swap_drained_q <= 1'b0;
                                end
                            end
                            state <= S_WR_ENTRY;
                        end
                    end else begin
                        // Zero-BE write accepted combinationally via fast_wr_zero_be
                        state <= S_IDLE;
                    end
                end
            end
            S_RD_L3: begin : s_rd_l3_blk
                // Stage 1: evaluate all 4 swap_seq comparisons in parallel via DSP48E2 subtractors
                // and capture tail_shadow + ring_used before S_RD_L3_EVAL.
                tail_shadow <= rd_data_q[31:0];
                l3_head_eq_tail_q <= (head == rd_data_q[31:0]);
                l3_ring_used_q <= l3_ring_used_c;
                l3_slot_done_q <= {!d3_c[31], !d2_c[31], !d1_c[31], !d0_c[31]};
                state <= S_RD_L3_EVAL;
            end
            S_RD_L3_EVAL: begin : s_rd_l3_eval_blk
                // Stage 2: pure FF/LUT prefix count of completed swaps (0 32-bit subtractors).
                reg       sd0, sd1, sd2, sd3;
                reg [2:0] done_swaps;
                reg [2:0] rem_swaps;
                sd0 = l3_slot_done_q[swap_rd_ptr];
                sd1 = l3_slot_done_q[swap_rd_ptr + 2'd1];
                sd2 = l3_slot_done_q[swap_rd_ptr + 2'd2];
                sd3 = l3_slot_done_q[swap_rd_ptr + 2'd3];
                if (swap_cnt >= 3'd1 && sd0) begin
                    if (swap_cnt >= 3'd2 && sd1) begin
                        if (swap_cnt >= 3'd3 && sd2) begin
                            if (swap_cnt >= 3'd4 && sd3) done_swaps = 3'd4;
                            else                         done_swaps = 3'd3;
                        end else                         done_swaps = 3'd2;
                    end else                             done_swaps = 3'd1;
                end else                                 done_swaps = 3'd0;
                rem_swaps = swap_cnt - done_swaps;
                swap_rd_ptr    <= swap_rd_ptr + done_swaps[1:0];
                swap_cnt       <= rem_swaps;
                swap_ge2_q     <= (rem_swaps >= 3'd2);
                swap_drained_q <= (rem_swaps == 3'd0);
                if ((sync_req && !l3_head_eq_tail_q) || (rem_swaps >= 3'd2)) begin
                    r_addr <= FLAGS_ADDR;
                    rd_ret_state <= S_RD_FLAGS;
                    state <= S_AXI_RD;
                end else begin
                    if (l3_head_eq_tail_q)
                        sync_req <= 1'b0;
                    mmio_rdata <= {1'b0, rem_swaps[2:0], memfifo_free_rd, displayed_buffer,
                                   3'b000, sst_vretrace_n, pci_fifo_free};
                    mmio_done_q <= 1'b1;
                    state <= S_DONE;
                end
            end
            S_RD_FLAGS: begin
                daemon_alive <= rd_data_q[8];
                if (rd_data_q[8] && !sync_expired &&
                    ((sync_req && (head != tail_shadow)) || swap_ge2_q))
                    mmio_rdata <= (sst_status & ~32'h0000_0100) | 32'h0000_0280;
                else begin
                    sync_req <= 1'b0;
                    if (!rd_data_q[8] || sync_expired) begin
                        swap_cnt       <= 3'd0;
                        swap_ge2_q     <= 1'b0;
                        swap_drained_q <= 1'b1;
                        swap_rd_ptr    <= swap_wr_ptr;
                    end
                    mmio_rdata <= sst_status & ~32'h0000_0380;
                end
                mmio_done_q <= 1'b1;
                state <= S_DONE;
            end
            S_RD_LFB: begin
                mmio_rdata <= req_off[2] ? rd_data_q[63:32] : rd_data_q[31:0];
                mmio_done_q <= 1'b1;
                state <= S_DONE;
            end
            S_RD_TAIL: begin
                tail_shadow <= rd_data_q[31:0];
                state <= S_CHECK;
            end
            S_CHECK: begin
                if (!head_tail_lt_c) begin
                    full_timer <= 8'd0;
                    state <= S_FULL_WAIT;
                end else
                    state <= S_WR_ENTRY;
            end
            S_FULL_WAIT: begin
                full_timer <= full_timer + 8'd1;
                if (&full_timer) begin
                    r_addr <= TAIL_ADDR;
                    rd_ret_state <= S_RD_TAIL;
                    state <= S_AXI_RD;
                end
            end
            S_WR_ENTRY: begin
                w_addr <= entry_addr;
                w_data <= {req_data, 8'd0, req_off};
                w_strb <= 8'hFF;
                ret_state <= mirror_ok ? S_WR_MIRROR : S_WR_HEAD;
                state <= S_AXI_WR;
            end
            S_WR_MIRROR: begin
                w_addr <= {mirror_addr[31:3], 3'b000};
                w_data <= mirror_data;
                w_strb <= mirror_strb;
                ret_state <= S_WR_HEAD;
                state <= S_AXI_WR;
            end
            S_WR_HEAD: begin
                w_addr <= HEAD_ADDR;
                w_data <= {32'd0, head_p1_c};
                w_strb <= 8'h0F;
                ret_state <= S_DONE;
                mmio_done_q <= 1'b0;
                state <= S_AXI_WR;
            end
            S_DONE: begin
                state <= S_IDLE;
            end
            S_AXI_WR: begin
                if (!in_slice(w_addr)) begin
                    state <= ret_state;
                    if (ret_state == S_DONE) mmio_done_q <= 1'b1;
                end else begin
                    m_axi_awaddr  <= w_addr;
                    m_axi_awlen   <= 8'd0;
                    m_axi_awvalid <= 1'b1;
                    m_axi_wdata   <= w_data;
                    m_axi_wstrb   <= w_strb;
                    m_axi_wlast   <= 1'b1;
                    m_axi_wvalid  <= 1'b1;
                    m_axi_bready  <= 1'b1;
                    state <= S_AXI_WR_B;
                end
            end
            S_AXI_WR_B: begin
                if (m_axi_awvalid && m_axi_awready) m_axi_awvalid <= 1'b0;
                if (m_axi_wvalid && m_axi_wready)   m_axi_wvalid  <= 1'b0;
                if (m_axi_bvalid && m_axi_bready) begin
                    m_axi_bready <= 1'b0;
                    state <= ret_state;
                    if (ret_state == S_DONE) mmio_done_q <= 1'b1;
                end
            end
            S_AXI_RD: begin
                if (!in_slice(r_addr)) begin
                    rd_data_q <= 64'd0;
                    state <= rd_ret_state;
                end else begin
                    m_axi_araddr  <= r_addr;
                    m_axi_arvalid <= 1'b1;
                    m_axi_rready  <= 1'b1;
                    state <= S_AXI_RD_R;
                end
            end
            S_AXI_RD_R: begin
                if (m_axi_arvalid && m_axi_arready) m_axi_arvalid <= 1'b0;
                if (m_axi_rvalid && m_axi_rready) begin
                    m_axi_rready <= 1'b0;
                    rd_data_q <= m_axi_rdata;
                    state <= rd_ret_state;
                end
            end
            default: state <= S_IDLE;
            endcase

            // ---------------- Tier 3 Burst Posted-Queue Drain FSM ----------------
            // Continuously accept AXI B responses for pipelined drain bursts.
            if (!guest_axi_busy) begin
                m_axi_bready <= (b_inflight != 4'd0) || (d_state == D_HEAD_SEND);
                if (m_axi_bvalid && m_axi_bready && (b_inflight != 4'd0))
                    b_inflight <= b_inflight - 4'd1;
            end

            case (d_state)
            D_IDLE: begin
                if (!guest_axi_busy && hdr_ready) begin
                    if (want_head_pub) begin
                        // Ensure all prior ring/mirror writes are visible in DDR before publishing HEAD_ADDR.
                        if (b_inflight == 4'd0) begin
                            m_axi_awaddr  <= HEAD_ADDR;
                            m_axi_awlen   <= 8'd0;
                            m_axi_awvalid <= 1'b1;
                            m_axi_wdata   <= {32'd0, head_ddr};
                            m_axi_wstrb   <= 8'h0F;
                            m_axi_wlast   <= 1'b1;
                            m_axi_wvalid  <= 1'b1;
                            m_axi_bready  <= 1'b1;
                            d_state <= D_HEAD_SEND;
                        end
                    end else if (!pq_empty && (b_inflight < 4'd6)) begin
                        d_burst_len  <= next_burst_len;
                        d_beats_left <= next_burst_len;
                        pq_rptr      <= pq_rptr + 9'd1;
                        d_state      <= D_PREFETCH;
                    end
                end
            end
            D_PREFETCH: begin
                {d_lfb, d_tex0, d_be, d_data, d_off} <= pq_rdata;
                d_need_mirror <= DIRECT_MIRROR && pq_rdata[61] && !pq_rdata[21];
                m_axi_awaddr  <= entry_addr;
                m_axi_awlen   <= {3'd0, d_burst_len - 5'd1};
                m_axi_awvalid <= 1'b1;
                m_axi_wdata   <= {pq_rdata[55:24], 8'd0, pq_rdata[23:0]};
                m_axi_wstrb   <= 8'hFF;
                m_axi_wlast   <= (d_burst_len == 5'd1);
                m_axi_wvalid  <= 1'b1;
                m_axi_bready  <= 1'b1;
                b_inflight    <= b_inflight + 4'd1 - ((m_axi_bvalid && m_axi_bready && b_inflight != 4'd0) ? 4'd1 : 4'd0);
                if (d_burst_len > 5'd1) begin
                    pq_rptr <= pq_rptr + 9'd1;
                end
                d_state <= D_BURST_SEND;
            end
            D_BURST_SEND: begin
                if (m_axi_awvalid && m_axi_awready) m_axi_awvalid <= 1'b0;
                if (m_axi_wvalid && m_axi_wready) begin
                    if (d_beats_left == 5'd1) begin
                        m_axi_wvalid <= 1'b0;
                        m_axi_wlast  <= 1'b0;
                        d_state      <= D_BURST_BWAIT;
                    end else begin
                        m_axi_wdata  <= {pq_rdata[55:24], 8'd0, pq_rdata[23:0]};
                        m_axi_wstrb  <= 8'hFF;
                        m_axi_wlast  <= (d_beats_left == 5'd2);
                        d_beats_left <= d_beats_left - 5'd1;
                        if (d_beats_left > 5'd2)
                            pq_rptr <= pq_rptr + 9'd1;
                    end
                end
            end
            D_BURST_BWAIT: begin
                if (m_axi_awvalid && m_axi_awready) m_axi_awvalid <= 1'b0;
                // Do NOT stall on BVALID: advance immediately once AW handshake completes!
                if (!m_axi_awvalid || m_axi_awready) begin
                    m_axi_awvalid   <= 1'b0;
                    d_head_unpub    <= d_head_unpub + {2'd0, d_burst_len};
                    if (d_need_mirror) begin
                        m_axi_awaddr  <= {d_mirror_addr[31:3], 3'b000};
                        m_axi_awlen   <= 8'd0;
                        m_axi_awvalid <= 1'b1;
                        m_axi_wdata   <= {d_data, d_data};
                        m_axi_wstrb   <= d_mirror_strb;
                        m_axi_wlast   <= 1'b1;
                        m_axi_wvalid  <= 1'b1;
                        m_axi_bready  <= 1'b1;
                        b_inflight    <= b_inflight + 4'd1 - ((m_axi_bvalid && m_axi_bready && b_inflight != 4'd0) ? 4'd1 : 4'd0);
                        d_state       <= D_MIRROR_SEND;
                    end else begin
                        d_state <= D_IDLE;
                    end
                end
            end
            D_MIRROR_SEND: begin
                if (m_axi_awvalid && m_axi_awready) m_axi_awvalid <= 1'b0;
                if (m_axi_wvalid && m_axi_wready)   m_axi_wvalid  <= 1'b0;
                // Pipeline mirror writes without waiting for BVALID (next burst starts immediately).
                if ((!m_axi_awvalid || m_axi_awready) && (!m_axi_wvalid || m_axi_wready)) begin
                    m_axi_awvalid <= 1'b0;
                    m_axi_wvalid  <= 1'b0;
                    d_state      <= D_IDLE;
                end
            end
            D_HEAD_SEND: begin
                if (m_axi_awvalid && m_axi_awready) m_axi_awvalid <= 1'b0;
                if (m_axi_wvalid && m_axi_wready)   m_axi_wvalid  <= 1'b0;
                if (m_axi_bvalid && m_axi_bready) begin
                    m_axi_bready <= 1'b0;
                    d_head_unpub <= 7'd0;
                    if (pq_empty) swap_pub_pend <= 1'b0;
                    d_state      <= D_IDLE;
                end
            end
            default: d_state <= D_IDLE;
            endcase

            pq_count   <= pq_count   + {9'd0, do_enq}     - {9'd0, do_deq};
            pq_lfb_cnt <= pq_lfb_cnt + {9'd0, do_enq_lfb} - {9'd0, do_deq_lfb};
        end
    end
endmodule

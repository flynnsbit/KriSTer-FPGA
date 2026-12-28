// voodoo_fifo_capture.sv - SST-1 BAR0 MMIO -> shared DDR4 command FIFO (voodoo_shm.h ABI)
// Phase 3A. Synthesizable. Single clock.
//
// Guest side: dword-aligned 32-bit memory cycle with byte enables (16-bit LFB/TMU writes supported).
//   mmio_addr is the full guest physical address. The cycle is claimed (mmio_hit) when mem_enable
//   and addr[31:24] == bar0_base. Writes complete (mmio_done) only after the ring entry and the
//   updated head are committed to DDR (posted-write ordering through BRESP), so the guest sees
//   back-pressure instead of drops. If the ring is full the write stalls (re-reading tail) - no drop.
//
// DDR side: AXI4 master, 64-bit data, single-beat INCR bursts, ID 0.
//   Every AW/AR address is checked against [SLICE_BASE, SLICE_BASE+16MB) in hardware; an
//   out-of-range address is never issued (counted in clamp_violations).
//
// Slice (offsets from SLICE_BASE), see voodoo_shm.h:
//   +0x000000 header   +0x010000 ring (8-byte entries)   +0xA00000 TMU0 mirror   +0xE00000 LFB shadow
// Ring entry = { offset[31:0] = BAR0 byte offset (low byte of access), value[31:0] } at
//   ring + slot*8, slot = head % RING_ENTRIES. TMU0 writes (BAR 0x800000-0xBFFFFF) are ALSO mirrored
//   to TMU0 mirror + (offset & 0x3FFFFC); LFB writes (0x400000-0x5FFFFF) to LFB shadow + (offset-0x400000).
//   TMU1 window (0xC00000+) only goes through the ring.
`timescale 1ns/1ps
module voodoo_fifo_capture #(
    parameter [31:0] SLICE_BASE   = 32'h5F00_0000,
    parameter [31:0] RING_ENTRIES = 32'd1302528,    // 0x9F0000 / 8
    parameter        INIT_HEADER  = 1'b1,           // write static header (line 0, head, tail) at reset
    parameter        DIRECT_MIRROR = 1'b1           // also mirror TMU0/LFB writes into the slice
) (
    input  wire        clk,
    input  wire        rst_n,

    // from PCI bridge
    input  wire [7:0]  bar0_base,
    input  wire        mem_enable,
    input  wire [31:0] init_enable,

    // guest MMIO cycle (held by master until mmio_done)
    input  wire        mmio_valid,
    input  wire        mmio_write,
    input  wire [31:0] mmio_addr,
    input  wire [3:0]  mmio_be,
    input  wire [31:0] mmio_wdata,
    output wire        mmio_hit,
    output reg         mmio_done,     // 1-cycle pulse: write committed / read data valid
    output reg  [31:0] mmio_rdata,

    // display / status side inputs
    input  wire        vretrace,
    input  wire [1:0]  displayed_buffer,

    // AXI4 master (64-bit)
    output reg  [31:0] m_axi_awaddr,
    output wire [7:0]  m_axi_awlen,
    output wire [2:0]  m_axi_awsize,
    output wire [1:0]  m_axi_awburst,
    output reg         m_axi_awvalid,
    input  wire        m_axi_awready,
    output reg  [63:0] m_axi_wdata,
    output reg  [7:0]  m_axi_wstrb,
    output wire        m_axi_wlast,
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

    // observability
    output reg         hdr_ready,
    output reg  [31:0] head,
    output reg  [31:0] tail_shadow,
    output reg  [31:0] prod_dropped,
    output reg  [31:0] clamp_violations,
    output reg  [31:0] captured_writes,
    output wire [31:0] sst_status
);
    localparam [31:0] SLICE_END  = SLICE_BASE + 32'h0100_0000;   // exclusive
    localparam [31:0] HDR_OFF    = 32'h0000_0000;
    localparam [31:0] RING_OFF   = 32'h0001_0000;
    localparam [31:0] TMU0_OFF   = 32'h00A0_0000;
    localparam [31:0] LFB_OFF    = 32'h00E0_0000;
    localparam [31:0] HEAD_ADDR  = SLICE_BASE + 32'h40;
    localparam [31:0] TAIL_ADDR  = SLICE_BASE + 32'h80;
    localparam [31:0] LINE3_ADDR = SLICE_BASE + 32'hC0;
    localparam [31:0] FLAGS_ADDR = SLICE_BASE + 32'h30;   // header flags; bit 8 = daemon alive

    assign m_axi_awlen   = 8'd0;
    assign m_axi_awsize  = 3'd3;
    assign m_axi_awburst = 2'b01;
    assign m_axi_wlast   = 1'b1;
    assign m_axi_arlen   = 8'd0;
    assign m_axi_arsize  = 3'd3;
    assign m_axi_arburst = 2'b01;

    // ---------------- guest decode ----------------
    assign mmio_hit = mem_enable && (mmio_addr[31:24] == bar0_base);
    wire [23:0] boff = {mmio_addr[23:2], 2'b00};
    wire [1:0]  lowest_be = mmio_be[0] ? 2'd0 : mmio_be[1] ? 2'd1 : mmio_be[2] ? 2'd2 : 2'd3;
    wire [23:0] boff_acc = boff | {22'd0, lowest_be};
    wire is_reg  = (boff[23:22] == 2'b00);
    wire is_lfb  = (boff[23:22] == 2'b01);
    wire is_tex0 = (boff[23:22] == 2'b10);
    wire is_status_rd = is_reg && (boff[9:2] == 8'h00) ;   // status aliases every 0x400? no: reg = off[9:2] within 1KB; chip bits [13:10]
    wire is_fbiinit2_rd = is_reg && (boff[9:2] == 8'h86); // 0x218
    wire is_dacdata_wr  = is_reg && (boff[9:2] == 8'h8b); // 0x22c
    wire is_sync_wr     = is_reg && ((boff[9:2] == 8'h48) || // 0x120 nopCMD
                                     (boff[9:2] == 8'h49) || // 0x124 fastfillCMD
                                     (boff[9:2] == 8'h4A));  // 0x128 swapbufferCMD

    // ---------------- state ----------------
    localparam [4:0] S_RESET_INIT = 5'd0,
                     S_INIT_WR    = 5'd1,
                     S_IDLE       = 5'd2,
                     S_RD_L3      = 5'd3,
                     S_RD_TAIL    = 5'd4,
                     S_CHECK      = 5'd5,
                     S_WR_ENTRY   = 5'd6,
                     S_WR_MIRROR  = 5'd7,
                     S_WR_HEAD    = 5'd8,
                     S_AXI_WR     = 5'd9,   // generic write engine, returns to ret_state
                     S_AXI_WR_B   = 5'd10,
                     S_AXI_RD     = 5'd11,
                     S_AXI_RD_R   = 5'd12,
                     S_DONE       = 5'd13,
                     S_FULL_WAIT  = 5'd14,
                     S_RD_LFB     = 5'd15,
                     S_RD_FLAGS   = 5'd16;
    reg [4:0] state, ret_state, rd_ret_state;

    // Tier 2 posted write queue: accept BAR0 writes without waiting for DDR BRESP.
    // Drain commits ring entry (and LFB mirror) before publishing HEAD.
    localparam int PQ_DEPTH = 16;
    reg [61:0] pq_mem [0:PQ_DEPTH-1];
    reg [3:0]  pq_wptr, pq_rptr;
    reg [4:0]  pq_count;
    reg        drain_active;
    reg [2:0]  drain_phase; // 0 entry, 1 mirror, 2 head
    reg [23:0] d_off;
    reg [31:0] d_data;
    reg [3:0]  d_be;
    reg        d_tex0, d_lfb;
    wire       d_mirror = DIRECT_MIRROR && (d_lfb && !d_off[21]);
    wire [31:0] d_mirror_addr = d_tex0 ? (SLICE_BASE + TMU0_OFF + {10'd0, d_off[21:2], 2'b00})
                                      : (SLICE_BASE + LFB_OFF  + {11'd0, d_off[20:2], 2'b00});
    wire [7:0]  d_mirror_strb = d_mirror_addr[2] ? {d_be, 4'b0000} : {4'b0000, d_be};
    wire        guest_axi_busy = (state == S_AXI_WR) || (state == S_AXI_WR_B) ||
                                 (state == S_AXI_RD) || (state == S_AXI_RD_R) ||
                                 (state == S_RESET_INIT) || (state == S_INIT_WR) ||
                                 (state == S_WR_ENTRY) || (state == S_WR_MIRROR) ||
                                 (state == S_WR_HEAD) || (state == S_RD_TAIL) ||
                                 (state == S_CHECK);
    wire        pq_full = (pq_count == PQ_DEPTH);
    wire        pq_empty = (pq_count == 5'd0);
    wire [31:0] pq_used = head - tail_shadow + {27'd0, pq_count} + {31'd0, drain_active};

    reg [31:0] slot;             // head % RING_ENTRIES
    reg        holdoff;          // completed cycle still held on the bus
    reg        hold_write;
    reg [31:0] hold_addr, hold_data;
    reg [3:0]  hold_be;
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
    reg [31:0] l3_status;
    reg [7:0] full_timer;   // re-poll tail every 256 clocks while stalled
    reg        vretrace_prev;
    reg [11:0] vline_div;
    reg [11:0] vretrace_line;

    // generic AXI write engine request
    reg [31:0] w_addr;
    reg [63:0] w_data;
    reg [7:0]  w_strb;
    reg [31:0] r_addr;
    reg [63:0] rd_data_q;

    function automatic in_slice(input [31:0] a);
        in_slice = (a >= SLICE_BASE) && (a < SLICE_END) && (a[2:0] == 3'b000);
    endfunction

    // status register: [5:0] PCI FIFO free (0x3f = empty), [6] vretrace, [7] FBI busy,
    // [8] TREX busy, [9] SST busy, [11:10] displayed buffer, [27:12] mem FIFO free (0xFFFF),
    // [30:28] swaps pending, [31] PCI interrupt.
    // busy only while a captured write is still in flight (the status read itself is not busy)
    // Phase 5F / FBI4MB fix: assert FBI/SST busy (bits 7 & 9; NEVER bit 8 TREX busy)
    // only while an explicit sync command (nopCMD / fastfillCMD / swapbufferCMD) is
    // pending consumption by a live daemon, so sst1InitIdle() waits until rendered
    // pixels have been written back to the LFB shadow, while non-sync writes such as
    // sst1InitSetGrxClk()'s 0xF00000 dummy write never trigger a spurious TREX-busy
    // reset (sst1InitResetTmus()) during the daemon's idle sleep window.
    // Bounded: if the tail does not advance for 2^26 clocks (~0.67 s at 100 MHz) the wait
    // is released, so DOS never hangs when the daemon is absent or stuck.
    reg  [25:0] sync_timer;
    reg         sync_expired;
    reg  [31:0] sync_seen_tail;
    reg         daemon_alive;
    reg         sync_req;
    wire        ring_pending = (head != tail_shadow);
    wire        sync_busy = sync_req && ring_pending && daemon_alive && !sync_expired;
    wire busy = ((state != S_IDLE) && (state != S_DONE) && (state != S_RD_L3) && (state != S_RD_FLAGS)) || sync_busy;
    wire [31:0] ring_used = head - tail_shadow;
    wire [31:0] ring_free = RING_ENTRIES - ring_used;
    wire        ring_low  = (ring_used >= (RING_ENTRIES - (RING_ENTRIES >> 4)));
    wire [15:0] memfifo_free = (ring_free > 32'hFFFF) ? 16'hFFFF : ring_free[15:0];
    wire [31:0] ring_free_rd = RING_ENTRIES - (head - rd_data_q[31:0]);
    wire [15:0] memfifo_free_rd = (ring_free_rd > 32'hFFFF) ? 16'hFFFF : ring_free_rd[15:0];
    assign sst_status = {1'b0, 3'd0, memfifo_free, displayed_buffer,
                         busy, 1'b0, busy, vretrace, 6'h3F};

    // header init table (64-bit beats)
    reg [31:0] init_addr;
    reg [63:0] init_data;
    always @* begin
        case (init_idx)
            4'd0: begin init_addr = SLICE_BASE + 32'h00; init_data = {32'h0000_0001, 32'h3158_4456}; end // version, magic
            4'd1: begin init_addr = SLICE_BASE + 32'h08; init_data = {32'h0100_0000, 32'h0001_0000}; end // slice, hdr
            4'd2: begin init_addr = SLICE_BASE + 32'h10; init_data = {RING_ENTRIES,  32'h0001_0000}; end
            4'd3: begin init_addr = SLICE_BASE + 32'h18; init_data = {32'h0040_0000, 32'h00A0_0000}; end
            4'd4: begin init_addr = SLICE_BASE + 32'h20; init_data = {32'h0020_0000, 32'h00E0_0000}; end
            4'd5: begin init_addr = SLICE_BASE + 32'h28; init_data = {32'd480, 32'd640}; end
            4'd6: begin init_addr = SLICE_BASE + 32'h30; init_data = {32'd0, 32'h1 | (DIRECT_MIRROR ? 32'h2 : 32'h0)}; end
            4'd7: begin init_addr = SLICE_BASE + 32'h40; init_data = 64'd0; end // head, prod_dropped
            default: begin init_addr = SLICE_BASE + 32'h80; init_data = 64'd0; end // tail
        endcase
    end

    wire [31:0] entry_addr  = SLICE_BASE + RING_OFF + {8'd0, slot[20:0], 3'b000};
    wire [31:0] mirror_addr = req_tex0 ? (SLICE_BASE + TMU0_OFF + {10'd0, req_off[21:2], 2'b00})
                                       : (SLICE_BASE + LFB_OFF  + {11'd0, req_off[20:2], 2'b00});
    // Tier 2: TMU0 mirror writes are unused by the daemon (it rebuilds TMU RAM from ring entries).
    // Keep the direct mirror only for LFB writes so texture downloads cost one AXI write, not two.
    wire        mirror_ok   = DIRECT_MIRROR && (req_lfb && !req_off[21]);
    // mirror strobes: 64-bit beat lane = addr[2]
    wire [7:0]  mirror_strb = mirror_addr[2] ? {req_be, 4'b0000} : {4'b0000, req_be};
    wire [63:0] mirror_data = {req_data, req_data};

    always @(posedge clk) begin
        if (!rst_n) begin
            state <= INIT_HEADER ? S_RESET_INIT : S_IDLE;
            ret_state <= S_IDLE;
            rd_ret_state <= S_IDLE;
            hdr_ready <= !INIT_HEADER;
            head <= 32'd0;
            slot <= 32'd0;
            tail_shadow <= 32'd0;
            prod_dropped <= 32'd0;
            clamp_violations <= 32'd0;
            captured_writes <= 32'd0;
            init_idx <= 4'd0;
            mmio_done <= 1'b0;
            mmio_rdata <= 32'd0;
            holdoff <= 1'b0;
            hold_write <= 1'b0;
            hold_addr <= 32'd0;
            hold_data <= 32'd0;
            hold_be <= 4'd0;
            dac_read_result <= 8'd0;
            fbiinit2_store <= 32'd0;
            fbiinit0_store <= 32'd0;
            fbiinit1_store <= 32'd0;
            fbiinit3_store <= 32'd0;
            fbiinit4_store <= 32'd0;
            for (di = 0; di < 8; di = di + 1) dac_reg[di] <= 8'd0;
            m_axi_awvalid <= 1'b0;
            m_axi_wvalid <= 1'b0;
            m_axi_bready <= 1'b0;
            m_axi_arvalid <= 1'b0;
            m_axi_rready <= 1'b0;
            m_axi_awaddr <= SLICE_BASE;
            m_axi_araddr <= SLICE_BASE;
            m_axi_wdata <= 64'd0;
            m_axi_wstrb <= 8'd0;
            full_timer <= 8'd0;
            vretrace_prev <= 1'b0;
            vline_div <= 12'd0;
            vretrace_line <= 12'd0;
            l3_status <= 32'd0;
            sync_timer <= 26'd0;
            sync_expired <= 1'b0;
            sync_seen_tail <= 32'd0;
            daemon_alive <= 1'b0;
            sync_req <= 1'b0;
            req_off <= 24'd0; req_data <= 32'd0; req_be <= 4'd0; req_tex0 <= 1'b0; req_lfb <= 1'b0;
            w_addr <= SLICE_BASE; w_data <= 64'd0; w_strb <= 8'd0; r_addr <= SLICE_BASE; rd_data_q <= 64'd0;
            pq_wptr <= 4'd0; pq_rptr <= 4'd0; pq_count <= 5'd0;
            drain_active <= 1'b0; drain_phase <= 3'd0;
            d_off <= 24'd0; d_data <= 32'd0; d_be <= 4'd0; d_tex0 <= 1'b0; d_lfb <= 1'b0;
        end else begin
            mmio_done <= 1'b0;
            if (!sync_req || !ring_pending || tail_shadow != sync_seen_tail) begin
                sync_seen_tail <= tail_shadow;
                sync_timer <= 26'd0;
                sync_expired <= 1'b0;
            end else if (!sync_expired) begin
                if (&sync_timer) sync_expired <= 1'b1;
                else sync_timer <= sync_timer + 26'd1;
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
                // Phase 5H: S_DONE already burns the 1-cycle turnaround while mmio_done==1,
                // so any mmio_valid present on the next cycle in S_IDLE is a brand-new EBL
                // transaction (including back-to-back identical posted-UC writes). Do NOT
                // use holdoff, which permanently deadlocks back-to-back identical writes!
                if (mmio_valid && mmio_hit && !(!mmio_write && (!pq_empty || drain_active))) begin
                    if (!mmio_write) begin
                        // reads: status from header mirror + local state; other regs read as 0
                        if (is_status_rd) begin
                            if (sync_req || ring_low) begin
                                r_addr <= TAIL_ADDR;
                                rd_ret_state <= S_RD_L3;
                                state <= S_AXI_RD;
                            end else begin
                                mmio_rdata <= sst_status & ~32'h0000_0380;
                                mmio_done <= 1'b1;
                                state <= S_DONE;
                            end
                        end else if (is_fbiinit2_rd && init_enable[2]) begin
                            mmio_rdata <= {24'd0, dac_read_result};
                            mmio_done <= 1'b1;
                            state <= S_DONE;
                        end else if (is_fbiinit2_rd) begin
                            mmio_rdata <= fbiinit2_store;
                            mmio_done <= 1'b1;
                            state <= S_DONE;
                        end else if (is_reg && boff[9:2] == 8'h84) begin // fbiInit0 0x210
                            mmio_rdata <= fbiinit0_store;
                            mmio_done <= 1'b1;
                            state <= S_DONE;
                        end else if (is_reg && boff[9:2] == 8'h85) begin // fbiInit1 0x214
                            mmio_rdata <= fbiinit1_store;
                            mmio_done <= 1'b1;
                            state <= S_DONE;
                        end else if (is_reg && boff[9:2] == 8'h87) begin // fbiInit3 0x21c
                            mmio_rdata <= fbiinit3_store;
                            mmio_done <= 1'b1;
                            state <= S_DONE;
                        end else if (is_reg && boff[9:2] == 8'h80) begin // fbiInit4 0x200
                            mmio_rdata <= fbiinit4_store;
                            mmio_done <= 1'b1;
                            state <= S_DONE;
                        end else if (is_reg && boff[9:2] == 8'h81) begin // vRetrace 0x204
                            mmio_rdata <= {20'd0, vretrace_line};
                            mmio_done <= 1'b1;
                            state <= S_DONE;
                        end else if (is_reg && boff[9:2] == 8'h82) begin // hvRetrace 0x208
                            mmio_rdata <= {6'd0, vline_div[11:2], 4'd0, vretrace_line};
                            mmio_done <= 1'b1;
                            state <= S_DONE;
                        end else if (is_lfb && !boff[21]) begin // LFB 0x400000..0x5FFFFF readback from DDR4 shadow
                            req_off <= boff;
                            r_addr <= SLICE_BASE + LFB_OFF + {11'd0, boff[20:3], 3'b000};
                            rd_ret_state <= S_RD_LFB;
                            state <= S_AXI_RD;
                        end else begin
                            mmio_rdata <= 32'd0;
                            mmio_done <= 1'b1;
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
                            sync_timer <= 26'd0;
                            sync_expired <= 1'b0;
                        end
                        req_be   <= mmio_be;
                        req_tex0 <= is_tex0;
                        req_lfb  <= is_lfb;
                        // Post the write if the local queue and the ring both have room.
                        if (!pq_full && (pq_used < RING_ENTRIES) && hdr_ready) begin
                            pq_mem[pq_wptr] <= {is_lfb, is_tex0, mmio_be, mmio_wdata, boff_acc};
                            pq_wptr <= pq_wptr + 4'd1;
                            mmio_done <= 1'b1;
                            state <= S_DONE;
                        end else if (pq_full || !pq_empty || drain_active) begin
                            // Queue full or drain still committing: stall this write.
                            state <= S_IDLE;
                        end else
                        // refresh tail if our shadow says full
                        if ((head - tail_shadow) >= RING_ENTRIES) begin
                            r_addr <= TAIL_ADDR;
                            rd_ret_state <= S_RD_TAIL;
                            state <= S_AXI_RD;
                        end else begin
                            state <= S_WR_ENTRY;
                        end
                    end else begin
                        mmio_done <= 1'b1;   // zero-BE write: ignore
                        state <= S_DONE;
                    end
                end
            end
            S_RD_L3: begin
                // sst_status mirror at 0xCC (upper dword of line 3). Use it for bits we do not
                // track locally? The daemon does not currently publish it; local state is authoritative.
                tail_shadow <= rd_data_q[31:0];
                if (sync_req && (head != rd_data_q[31:0])) begin
                    r_addr <= FLAGS_ADDR;
                    rd_ret_state <= S_RD_FLAGS;
                    state <= S_AXI_RD;
                end else begin
                    if (head == rd_data_q[31:0])
                        sync_req <= 1'b0;
                    mmio_rdata <= {1'b0, 3'd0, memfifo_free_rd, displayed_buffer,
                                   3'b000, vretrace, 6'h3F};
                    mmio_done <= 1'b1;
                    state <= S_DONE;
                end
            end
            S_RD_FLAGS: begin
                daemon_alive <= rd_data_q[8];
                if (sync_req && rd_data_q[8] && !sync_expired && (head != tail_shadow))
                    mmio_rdata <= (sst_status & ~32'h0000_0100) | 32'h0000_0280; // FBI/SST busy while daemon lags (never TREX bit 8)
                else begin
                    sync_req <= 1'b0;
                    mmio_rdata <= sst_status & ~32'h0000_0380;
                end
                mmio_done <= 1'b1;
                state <= S_DONE;
            end
            S_RD_LFB: begin
                mmio_rdata <= req_off[2] ? rd_data_q[63:32] : rd_data_q[31:0];
                mmio_done <= 1'b1;
                state <= S_DONE;
            end
            S_RD_TAIL: begin
                tail_shadow <= rd_data_q[31:0];
                state <= S_CHECK;
            end
            S_CHECK: begin
                if ((head - tail_shadow) >= RING_ENTRIES) begin
                    full_timer <= 8'd0;
                    state <= S_FULL_WAIT;       // stall guest (mmio_done held off)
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
                // publish head AFTER the entry (and mirror) BRESP: ordering guaranteed
                w_addr <= HEAD_ADDR;
                w_data <= {32'd0, head + 32'd1};
                w_strb <= 8'h0F;
                ret_state <= S_DONE;
                captured_writes <= captured_writes + 32'd1;
                head <= head + 32'd1;
                slot <= (slot == RING_ENTRIES - 1) ? 32'd0 : slot + 32'd1;
                mmio_done <= 1'b0;
                state <= S_AXI_WR;
            end
            S_DONE: begin
                // Return to idle unconditionally. mmio_done was a one-cycle pulse in the
                // previous cycle; the z86 EBL posted-UC write queue may present the next
                // write immediately without dropping valid, so waiting for !mmio_valid
                // deadlocks back-to-back BAR0 writes. If the same request is still held,
                // it cannot be re-accepted before this state is left, and a held request
                // is only re-sampled from S_IDLE on the following cycle after the master
                // has seen ready.
                state <= S_IDLE;
            end

            // ---------- AXI write engine ----------
            S_AXI_WR: begin
                if (!in_slice(w_addr)) begin
                    clamp_violations <= clamp_violations + 32'd1;
                    state <= ret_state;          // never issue
                    if (ret_state == S_DONE) mmio_done <= 1'b1;
                end else begin
                    m_axi_awaddr  <= w_addr;
                    m_axi_awvalid <= 1'b1;
                    m_axi_wdata   <= w_data;
                    m_axi_wstrb   <= w_strb;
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
                    if (ret_state == S_DONE) mmio_done <= 1'b1;
                    if (ret_state == S_INIT_WR) init_idx <= init_idx; 
                end
            end
            // ---------- AXI read engine ----------
            S_AXI_RD: begin
                if (!in_slice(r_addr)) begin
                    clamp_violations <= clamp_violations + 32'd1;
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

            // Posted-queue drain. Does not run while the guest FSM owns AXI.
            if (!drain_active && !pq_empty && !guest_axi_busy && hdr_ready) begin
                {d_lfb, d_tex0, d_be, d_data, d_off} <= pq_mem[pq_rptr];
                pq_rptr <= pq_rptr + 4'd1;
                drain_active <= 1'b1;
                drain_phase <= 3'd0;
                m_axi_awaddr  <= SLICE_BASE + RING_OFF + {8'd0, slot[20:0], 3'b000};
                m_axi_awvalid <= 1'b1;
                m_axi_wdata   <= {pq_mem[pq_rptr][55:24], 8'd0, pq_mem[pq_rptr][23:0]};
                m_axi_wstrb   <= 8'hFF;
                m_axi_wvalid  <= 1'b1;
                m_axi_bready  <= 1'b1;
            end else if (drain_active) begin
                if (m_axi_awvalid && m_axi_awready) m_axi_awvalid <= 1'b0;
                if (m_axi_wvalid && m_axi_wready)   m_axi_wvalid  <= 1'b0;
                if (m_axi_bvalid && m_axi_bready) begin
                    m_axi_bready <= 1'b0;
                    if (drain_phase == 3'd0 && d_mirror) begin
                        drain_phase <= 3'd1;
                        m_axi_awaddr  <= {d_mirror_addr[31:3], 3'b000};
                        m_axi_awvalid <= 1'b1;
                        m_axi_wdata   <= {d_data, d_data};
                        m_axi_wstrb   <= d_mirror_strb;
                        m_axi_wvalid  <= 1'b1;
                        m_axi_bready  <= 1'b1;
                    end else if (drain_phase != 3'd2) begin
                        drain_phase <= 3'd2;
                        m_axi_awaddr  <= HEAD_ADDR;
                        m_axi_awvalid <= 1'b1;
                        m_axi_wdata   <= {32'd0, head + 32'd1};
                        m_axi_wstrb   <= 8'h0F;
                        m_axi_wvalid  <= 1'b1;
                        m_axi_bready  <= 1'b1;
                        captured_writes <= captured_writes + 32'd1;
                        head <= head + 32'd1;
                        slot <= (slot == RING_ENTRIES - 1) ? 32'd0 : slot + 32'd1;
                    end else begin
                        drain_active <= 1'b0;
                    end
                end
            end

            // occupancy: enqueue and dequeue may coincide
            if ((state == S_IDLE) && mmio_valid && mmio_hit && mmio_write && (|mmio_be) &&
                !pq_full && (pq_used < RING_ENTRIES) && hdr_ready) begin
                if (!( !drain_active && !pq_empty && !guest_axi_busy && hdr_ready ))
                    pq_count <= pq_count + 5'd1;
                else
                    pq_count <= pq_count; // enqueue + start-drain dequeue
            end else if (!drain_active && !pq_empty && !guest_axi_busy && hdr_ready) begin
                pq_count <= pq_count - 5'd1;
            end
        end
    end
endmodule

// KV260 UltraScale+ BRAM-clean override of MiSTer_DVD dvd/audio_ring.sv
// Identical cycle-exact FWFT interface, with mem (32 KB -> 8x RAMB36E2) and
// dmem (64x53 -> 1x RAMB18E2) in clean sync-only always_ff @(posedge clk) blocks.
`timescale 1ns/1ps

module audio_ring #(
    parameter int BYTE_DEPTH  = 8192,
    parameter int FRAME_DEPTH = 64,
    parameter     CB_INIT     = ""
) (
    input  wire        clk,
    input  wire        rst_n,

    input  wire  [7:0] aud_byte,
    input  wire        aud_valid,
    input  wire  [1:0] aud_type,
    input  wire        aud_frame_start,
    input  wire        drop_pulse,
    input  wire [32:0] aud_frame_pts,
    input  wire        aud_frame_pts_valid,
    input  wire        aud_frame_seamless,
    output wire        aud_ready,

    output wire  [7:0] out_byte,
    output wire        out_valid,
    input  wire        out_ready,
    input  wire        cp_step,

    output wire        frame_valid,
    output wire [15:0] frame_len,
    output wire  [1:0] frame_type,
    output wire [32:0] frame_pts,
    output wire        frame_pts_valid,
    output wire        frame_seamless,
    input  wire        frame_pop,

    output wire [15:0] frames_available,
    output wire [15:0] bytes_available,
    output wire [15:0] overflow_count,
    output wire        almost_full
);

    localparam int BYTE_AW  = $clog2(BYTE_DEPTH);
    localparam int FRAME_AW = $clog2(FRAME_DEPTH);
    localparam int DESC_W   = 1 + 1 + 33 + 16 + 2;

    (* ram_style = "block" *) logic [7:0]        mem  [0:BYTE_DEPTH-1];
    (* ram_style = "block" *) logic [DESC_W-1:0] dmem [0:FRAME_DEPTH-1];
    initial if (CB_INIT != "") $readmemh(CB_INIT, mem);

    logic [BYTE_AW-1:0]  wr_ptr, rd_ptr, frame_start_wrptr;
    logic [BYTE_AW:0]    fill, avail, cur_len;
    logic [1:0]          cur_type;
    logic [32:0]         cur_pts;
    logic                cur_pts_valid, cur_seamless, cur_dropping, frame_open;
    logic [2:0]          drop_cnt;

    logic [FRAME_AW-1:0] d_wr, d_rd;
    logic [FRAME_AW:0]   q_cnt;
    logic [DESC_W-1:0]   head_desc;
    logic                head_v;
    logic [7:0]          out_byte_q;
    logic [15:0]         overflow_q;

    logic [FRAME_AW+1:0] total_frames;
    assign total_frames = q_cnt + (head_v ? 1'b1 : 1'b0);

    assign aud_ready        = 1'b1;
    assign out_valid        = (avail != 0);
    assign out_byte         = out_byte_q;
    assign frame_valid      = head_v;
    assign frame_type       = head_desc[1:0];
    assign frame_len        = head_desc[17:2];
    assign frame_pts        = head_desc[50:18];
    assign frame_pts_valid  = head_desc[51];
    assign frame_seamless   = head_desc[52];
    assign frames_available = {{(16-(FRAME_AW+2)){1'b0}}, total_frames};
    wire [16:0] avail_ext   = {{(17-(BYTE_AW+1)){1'b0}}, avail};
    assign bytes_available  = (avail_ext > 17'd65535) ? 16'hFFFF : avail_ext[15:0];
    wire [15:0] cur_len16   = cur_len;
    assign overflow_count   = overflow_q;

    localparam int BP_BYTE_HEADROOM  = 6144;
    localparam int BP_FRAME_HEADROOM = 8;
    assign almost_full = (fill         >= (BYTE_DEPTH  - BP_BYTE_HEADROOM)) ||
                         (total_frames >= (FRAME_DEPTH - BP_FRAME_HEADROOM));

    // Combinational next-cycle control for clean sync-only BRAM ports
    wire do_pop_c       = out_valid && out_ready;
    wire start_c        = aud_valid && aud_frame_start;
    wire fin_c          = start_c && frame_open;
    wire [BYTE_AW:0] fill_t0 = fill - (do_pop_c ? 1'b1 : 1'b0);
    wire do_commit_c    = fin_c && !cur_dropping && (cur_len != 0) && (q_cnt != FRAME_DEPTH[FRAME_AW:0]);
    wire do_drop_c      = fin_c && !do_commit_c && (cur_dropping || (cur_len != 0));
    wire [BYTE_AW-1:0] wr_addr_c = do_drop_c ? frame_start_wrptr : wr_ptr;
    wire [BYTE_AW:0]   fill_t_c  = do_drop_c ? (fill_t0 - cur_len[BYTE_AW:0]) : fill_t0;
    wire has_space_c    = (fill_t_c < BYTE_DEPTH[BYTE_AW:0]) && (drop_cnt == 3'd0);
    wire mem_we_c       = rst_n && ((start_c && has_space_c) || (!start_c && aud_valid && frame_open && !cur_dropping && has_space_c));
    wire [BYTE_AW-1:0] rd_addr_next = (!rst_n) ? '0 : ((do_pop_c || cp_step) ? (rd_ptr + 1'b1) : rd_ptr);

    wire do_pop_head_c  = frame_pop && head_v;
    wire head_free_nx_c = (!head_v) || do_pop_head_c;
    wire do_issue_c     = rst_n && head_free_nx_c && (q_cnt != 0);
    wire dmem_we_c      = rst_n && do_commit_c;
    wire [DESC_W-1:0] dmem_wdata_c = {cur_seamless, cur_pts_valid, cur_pts, cur_len16, cur_type};

    // Clean synchronous-only BRAM inference (NO async reset sensitivity!)
    always_ff @(posedge clk) begin
        if (mem_we_c)
            mem[wr_addr_c] <= aud_byte;
        out_byte_q <= mem[rd_addr_next];
    end

    always_ff @(posedge clk) begin
        if (dmem_we_c)
            dmem[d_wr] <= dmem_wdata_c;
        if (do_issue_c)
            head_desc <= dmem[d_rd];
    end

    always_ff @(posedge clk or negedge rst_n) begin : ring_proc
        logic [BYTE_AW:0] avail_t;
        if (!rst_n) begin
            wr_ptr            <= '0;
            rd_ptr            <= '0;
            fill              <= '0;
            avail             <= '0;
            frame_start_wrptr <= '0;
            cur_len           <= '0;
            cur_type          <= '0;
            cur_pts           <= '0;
            cur_pts_valid     <= 1'b0;
            cur_seamless      <= 1'b0;
            cur_dropping      <= 1'b0;
            frame_open        <= 1'b0;
            drop_cnt          <= 3'd0;
            d_wr              <= '0;
            d_rd              <= '0;
            q_cnt             <= '0;
            head_v            <= 1'b0;
            overflow_q        <= '0;
        end else begin
            avail_t = avail - (do_pop_c ? 1'b1 : 1'b0);

            if (do_drop_c)
                overflow_q <= overflow_q + 1'b1;

            if (do_commit_c) begin
                d_wr    <= d_wr + 1'b1;
                avail_t  = avail_t + cur_len[BYTE_AW:0];
            end

            if (do_issue_c) begin
                head_v <= 1'b1;
                d_rd   <= d_rd + 1'b1;
            end else if (do_pop_head_c) begin
                head_v <= 1'b0;
            end

            case ({do_commit_c, do_issue_c})
                2'b10:   q_cnt <= q_cnt + 1'b1;
                2'b01:   q_cnt <= q_cnt - 1'b1;
                default: q_cnt <= q_cnt;
            endcase

            if (start_c) begin
                frame_start_wrptr <= wr_addr_c;
                cur_type          <= aud_type;
                cur_pts           <= aud_frame_pts;
                cur_pts_valid     <= aud_frame_pts_valid;
                cur_seamless      <= aud_frame_seamless;
                frame_open        <= 1'b1;
                if (has_space_c) begin
                    wr_ptr       <= wr_addr_c + 1'b1;
                    fill         <= fill_t_c + 1'b1;
                    cur_len      <= 1'b1;
                    cur_dropping <= 1'b0;
                end else begin
                    wr_ptr       <= wr_addr_c;
                    fill         <= fill_t_c;
                    cur_len      <= '0;
                    cur_dropping <= 1'b1;
                end
            end else if (aud_valid && frame_open) begin
                if (!cur_dropping && has_space_c) begin
                    wr_ptr       <= wr_addr_c + 1'b1;
                    fill         <= fill_t_c + 1'b1;
                    cur_len      <= cur_len + 1'b1;
                end else begin
                    wr_ptr       <= wr_addr_c;
                    fill         <= fill_t_c;
                    cur_dropping <= 1'b1;
                end
            end else begin
                wr_ptr <= wr_addr_c;
                fill   <= fill_t_c;
            end

            if (drop_pulse) begin
                drop_cnt <= 3'd4;
                if (frame_open) cur_dropping <= 1'b1;
            end else if (start_c && drop_cnt != 3'd0) begin
                drop_cnt <= drop_cnt - 1'b1;
            end

            avail <= avail_t;
            if (do_pop_c || cp_step) rd_ptr <= rd_ptr + 1'b1;
        end
    end

endmodule

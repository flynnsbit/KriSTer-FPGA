`timescale 1ns/1ps
module tb_voodoo_fifo_burst;
    reg clk = 0;
    always #5 clk = ~clk;

    reg rst_n = 0;
    reg [7:0] bar0_base = 8'hF0;
    reg mem_enable = 1;
    reg [31:0] init_enable = 32'h0;
    reg mmio_valid = 0, mmio_write = 0;
    reg [31:0] mmio_addr = 0, mmio_wdata = 0;
    reg [3:0] mmio_be = 4'hF;
    wire mmio_hit, mmio_done;
    wire [31:0] mmio_rdata;

    wire [31:0] awaddr, araddr;
    wire [7:0] awlen, arlen;
    wire [2:0] awsize, arsize;
    wire [1:0] awburst, arburst;
    wire awvalid, wlast, wvalid, bready, arvalid, rready;
    wire [63:0] wdata;
    wire [7:0] wstrb;
    reg awready = 1, wready = 1, bvalid = 0, arready = 1, rvalid = 0;
    reg [1:0] bresp = 0, rresp = 0;
    reg [63:0] rdata = 0;

    wire hdr_ready;
    wire [31:0] head, tail_shadow, prod_dropped, clamp_violations, captured_writes, sst_status;

    localparam [31:0] SLICE_BASE = 32'h5F00_0000;
    localparam [31:0] RING_ENT   = 32'd64; // small ring to test wrap!

    voodoo_fifo_capture #(
        .SLICE_BASE(SLICE_BASE),
        .RING_ENTRIES(RING_ENT),
        .INIT_HEADER(1'b1),
        .DIRECT_MIRROR(1'b1)
    ) dut (
        .clk(clk), .rst_n(rst_n),
        .bar0_base(bar0_base), .mem_enable(mem_enable), .init_enable(init_enable),
        .mmio_valid(mmio_valid), .mmio_write(mmio_write), .mmio_addr(mmio_addr),
        .mmio_be(mmio_be), .mmio_wdata(mmio_wdata),
        .mmio_hit(mmio_hit), .mmio_done(mmio_done), .mmio_rdata(mmio_rdata),
        .vretrace(1'b0), .displayed_buffer(2'd0),
        .m_axi_awaddr(awaddr), .m_axi_awlen(awlen), .m_axi_awsize(awsize), .m_axi_awburst(awburst),
        .m_axi_awvalid(awvalid), .m_axi_awready(awready),
        .m_axi_wdata(wdata), .m_axi_wstrb(wstrb), .m_axi_wlast(wlast),
        .m_axi_wvalid(wvalid), .m_axi_wready(wready),
        .m_axi_bresp(bresp), .m_axi_bvalid(bvalid), .m_axi_bready(bready),
        .m_axi_araddr(araddr), .m_axi_arlen(arlen), .m_axi_arsize(arsize), .m_axi_arburst(arburst),
        .m_axi_arvalid(arvalid), .m_axi_arready(arready),
        .m_axi_rdata(rdata), .m_axi_rresp(rresp), .m_axi_rvalid(rvalid), .m_axi_rready(rready),
        .hdr_ready(hdr_ready), .head(head), .tail_shadow(tail_shadow),
        .prod_dropped(prod_dropped), .clamp_violations(clamp_violations),
        .captured_writes(captured_writes), .sst_status(sst_status)
    );

    // Simple AXI4 slave memory model with 4KB boundary check + realistic BRESP latency + ring/LFB verification
    reg [63:0] ring_mem [0:RING_ENT-1];
    reg [63:0] lfb_mem  [0:1023];
    reg [31:0] hdr_head = 0, hdr_tail = 0, hdr_flags = 32'h103;
    integer total_aw = 0, max_burst = 0, head_writes = 0, errors = 0;

    reg        wr_in_prog = 0;
    reg [31:0] cur_awaddr;
    reg [7:0]  cur_awlen, cur_beat;
    integer    b_delay = 0;

    always @(posedge clk) begin
        if (!rst_n) begin
            wr_in_prog <= 0; bvalid <= 0; rvalid <= 0; b_delay <= 0;
        end else begin
            // AW accept
            if (awvalid && awready) begin
                total_aw = total_aw + 1;
                if (awlen + 1 > max_burst) max_burst = awlen + 1;
                // Check 4KB boundary compliance
                if ((awaddr[11:0] + ((awlen + 1) * 8)) > 4096) begin
                    $display("ERR: 4KB boundary crossed awaddr=%08x awlen=%0d", awaddr, awlen);
                    errors = errors + 1;
                end
                cur_awaddr = awaddr;
                cur_awlen  = awlen;
                cur_beat   = 0;
                wr_in_prog = 1;
            end
            // W accept
            if (wvalid && wready) begin
                automatic reg [31:0] beat_addr = cur_awaddr + (cur_beat * 8);
                if (beat_addr >= SLICE_BASE + 32'h0001_0000 && beat_addr < SLICE_BASE + 32'h0001_0000 + RING_ENT*8) begin
                    ring_mem[(beat_addr - (SLICE_BASE + 32'h0001_0000)) >> 3] = wdata;
                end else if (beat_addr == SLICE_BASE + 32'h40) begin
                    hdr_head = wdata[31:0];
                    head_writes = head_writes + 1;
                end else if (beat_addr >= SLICE_BASE + 32'h00E0_0000 && beat_addr < SLICE_BASE + 32'h00E0_2000) begin
                    integer idx = (beat_addr - (SLICE_BASE + 32'h00E0_0000)) >> 3;
                    for (integer b = 0; b < 8; b = b + 1)
                        if (wstrb[b]) lfb_mem[idx][b*8 +: 8] = wdata[b*8 +: 8];
                end
                if (wlast != (cur_beat == cur_awlen)) begin
                    $display("ERR: WLAST mismatch beat=%0d awlen=%0d wlast=%b", cur_beat, cur_awlen, wlast);
                    errors = errors + 1;
                end
                cur_beat = cur_beat + 1;
                if (wlast) begin
                    wr_in_prog = 0;
                    b_delay = 30; // 5-cycle DDR latency
                end
            end
            if (b_delay > 0) begin
                b_delay = b_delay - 1;
                if (b_delay == 0) bvalid <= 1;
            end else if (bvalid && bready) begin
                bvalid <= 0;
            end

            // AR/R
            if (arvalid && arready) begin
                if (araddr == SLICE_BASE + 32'h80) rdata <= {32'd0, hdr_tail};
                else if (araddr == SLICE_BASE + 32'h30) rdata <= {32'd0, hdr_flags};
                else if (araddr >= SLICE_BASE + 32'h00E0_0000 && araddr < SLICE_BASE + 32'h00E0_2000)
                    rdata <= lfb_mem[(araddr - (SLICE_BASE + 32'h00E0_0000)) >> 3];
                else rdata <= 64'd0;
                rvalid <= 1;
            end else if (rvalid && rready) begin
                rvalid <= 0;
            end
        end
    end

    task automatic mmio_wr(input [23:0] off, input [31:0] val);
        begin
            @(posedge clk);
            mmio_valid <= 1; mmio_write <= 1; mmio_addr <= {bar0_base, off};
            mmio_be <= 4'hF; mmio_wdata <= val;
            @(posedge clk);
            while (!mmio_done) @(posedge clk);
            mmio_valid <= 0;
        end
    endtask

    task automatic mmio_rd(input [23:0] off, output [31:0] val);
        begin
            @(posedge clk);
            mmio_valid <= 1; mmio_write <= 0; mmio_addr <= {bar0_base, off};
            mmio_be <= 4'hF;
            @(posedge clk);
            while (!mmio_done) @(posedge clk);
            val = mmio_rdata;
            mmio_valid <= 0;
        end
    endtask

    integer i, c0, c1;
    reg [31:0] rv;
    initial begin
        #30 rst_n = 1;
        wait(hdr_ready);
        $display("HDR_READY at t=%0t", $time);

        // Test 1: 31 back-to-back triangle register writes + 1 status read in the middle!
        c0 = $time;
        for (i = 0; i < 31; i = i + 1) begin
            mmio_wr(24'h000008 + (i*4), 32'hA000_0000 + i);
            if (i == 15) begin
                // Non-sync status read must NOT stall for DDR drain!
                mmio_rd(24'h000000, rv);
            end
        end
        c1 = $time;
        $display("31_REG_WRITES + 1_STATUS_RD took %0d ns (%0d cycles)", c1 - c0, (c1 - c0)/10);

        // Wait for drain to finish
        repeat (600) @(posedge clk);
        if (hdr_head !== 31) begin $display("ERR: hdr_head=%0d expected 31", hdr_head); errors++; end
        for (i = 0; i < 31; i = i + 1) begin
            if (ring_mem[i] !== {32'(32'hA000_0000 + i), 8'd0, 24'(24'h000008 + i*4)}) begin
                $display("ERR: ring[%0d] = %016x", i, ring_mem[i]); errors++;
            end
        end
        $display("AFTER TEST 1: max_burst=%0d head_writes=%0d (vs 31 unbatched!)", max_burst, head_writes);
        if (max_burst < 8) begin $display("ERR: burst too small (%0d)", max_burst); errors++; end
        if (head_writes > 4) begin $display("ERR: too many head_writes (%0d)", head_writes); errors++; end

        // Advance tail so ring has room for wrap test
        hdr_tail = 31;

        // Test 2: LFB write + immediate LFB readback (must wait for drain & mirror!)
        mmio_wr(24'h400010, 32'hCAFE_BABE);
        mmio_rd(24'h400010, rv);
        if (rv !== 32'hCAFE_BABE) begin $display("ERR: LFB readback %08x != CAFEBABE", rv); errors++; end
        else $display("LFB READBACK OK: %08x", rv);

        // Test 3: Ring wrap across slot 63 -> 0 (write 40 more entries)
        hdr_tail = 32;
        for (i = 0; i < 40; i = i + 1) begin
            mmio_wr(24'h000020 + (i*4), 32'hBEEF_0000 + i);
        end
        repeat (600) @(posedge clk);
        if (hdr_head !== 72) begin $display("ERR: wrap hdr_head=%0d expected 72", hdr_head); errors++; end
        for (i = 0; i < 40; i = i + 1) begin
            integer s = (32 + i) % RING_ENT;
            if (ring_mem[s] !== {32'(32'hBEEF_0000 + i), 8'd0, 24'(24'h000020 + i*4)}) begin
                $display("ERR: wrap ring[%0d] = %016x", s, ring_mem[s]); errors++;
            end
        end
        if (clamp_violations !== 0) begin $display("ERR: clamp_violations=%0d", clamp_violations); errors++; end

        if (errors == 0) $display("ALL_TESTS_PASSED! max_burst=%0d total_head_writes=%0d", max_burst, head_writes);
        else $display("FAILED with %0d errors", errors);
        $finish;
    end
endmodule

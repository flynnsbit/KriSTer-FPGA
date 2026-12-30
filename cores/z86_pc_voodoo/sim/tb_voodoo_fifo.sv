`timescale 1ns/1ps
module tb_voodoo_fifo;
  reg clk = 0;
  always #5 clk = ~clk;
  integer cyc = 0;
  always @(posedge clk) begin
    cyc <= cyc + 1;
    if (cyc > 2000) begin
      $display("TIMEOUT state=%0d d_state=%0d pq_cnt=%0d head=%0d mem_head=%0d", dut.state, dut.d_state, dut.pq_count, head, mem_head);
      $fatal(1);
    end
  end

  reg rst_n = 0;
  reg mmio_valid = 0, mmio_write = 0;
  reg [31:0] mmio_addr = 0, mmio_wdata = 0;
  reg [3:0] mmio_be = 4'hF;
  wire mmio_hit, mmio_done;
  wire [31:0] mmio_rdata;
  wire [31:0] m_axi_awaddr, m_axi_araddr;
  wire [7:0]  m_axi_awlen, m_axi_arlen, m_axi_wstrb;
  wire [2:0]  m_axi_awsize, m_axi_arsize;
  wire [1:0]  m_axi_awburst, m_axi_arburst;
  wire        m_axi_awvalid, m_axi_wlast, m_axi_wvalid, m_axi_bready, m_axi_arvalid, m_axi_rready;
  wire [63:0] m_axi_wdata;
  reg         m_axi_bvalid = 0, m_axi_rvalid = 0;
  reg  [63:0] m_axi_rdata = 0;
  wire        hdr_ready;
  wire [31:0] head, tail_shadow, prod_dropped, clamp_violations, captured_writes, sst_status;

  reg [31:0] mem_head = 0;
  reg [31:0] mem_tail = 0;
  reg [63:0] mem_flags = 64'h0000_0000_0000_0103; // daemon_alive=1
  reg [31:0] aw_q [0:15];
  reg [3:0]  aw_wp = 0, aw_rp = 0;
  reg [3:0]  b_pend = 0;

  always @(posedge clk) begin
    if (!rst_n) begin
      m_axi_bvalid <= 0; m_axi_rvalid <= 0; aw_wp <= 0; aw_rp <= 0; b_pend <= 0;
    end else begin
      if (m_axi_awvalid) begin
        aw_q[aw_wp] <= m_axi_awaddr;
        aw_wp <= aw_wp + 4'd1;
      end
      if (m_axi_wvalid) begin
        reg [31:0] cur_aw;
        cur_aw = (aw_wp == aw_rp && m_axi_awvalid) ? m_axi_awaddr : aw_q[aw_rp];
        if (cur_aw == 32'h4E00_0040) mem_head <= m_axi_wdata[31:0];
        if (m_axi_wlast) begin
          aw_rp <= aw_rp + 4'd1;
          b_pend <= b_pend + 4'd1 - ((m_axi_bvalid && m_axi_bready) ? 4'd1 : 4'd0);
          m_axi_bvalid <= 1'b1;
        end else if (m_axi_bvalid && m_axi_bready) begin
          b_pend <= b_pend - 4'd1;
          m_axi_bvalid <= (b_pend > 4'd1);
        end
      end else if (m_axi_bvalid && m_axi_bready) begin
        b_pend <= b_pend - 4'd1;
        m_axi_bvalid <= (b_pend > 4'd1);
      end
      if (m_axi_arvalid && !m_axi_rvalid) begin
        m_axi_rvalid <= 1'b1;
        if (m_axi_araddr == 32'h4E00_0080)      m_axi_rdata <= {32'd0, mem_tail};
        else if (m_axi_araddr == 32'h4E00_0030) m_axi_rdata <= mem_flags;
        else                                    m_axi_rdata <= 64'd0;
      end else if (m_axi_rvalid && m_axi_rready) begin
        m_axi_rvalid <= 1'b0;
      end
    end
  end

  voodoo_fifo_capture #(.INIT_HEADER(1)) dut (
    .clk(clk), .rst_n(rst_n),
    .bar0_base(8'hE0), .mem_enable(1'b1), .init_enable(32'd0),
    .mmio_valid(mmio_valid), .mmio_write(mmio_write), .mmio_addr(mmio_addr),
    .mmio_be(mmio_be), .mmio_wdata(mmio_wdata),
    .mmio_hit(mmio_hit), .mmio_done(mmio_done), .mmio_rdata(mmio_rdata),
    .vretrace(1'b0), .displayed_buffer(2'd0),
    .m_axi_awaddr(m_axi_awaddr), .m_axi_awlen(m_axi_awlen), .m_axi_awsize(m_axi_awsize),
    .m_axi_awburst(m_axi_awburst), .m_axi_awvalid(m_axi_awvalid), .m_axi_awready(1'b1),
    .m_axi_wdata(m_axi_wdata), .m_axi_wstrb(m_axi_wstrb), .m_axi_wlast(m_axi_wlast),
    .m_axi_wvalid(m_axi_wvalid), .m_axi_wready(1'b1),
    .m_axi_bresp(2'b00), .m_axi_bvalid(m_axi_bvalid), .m_axi_bready(m_axi_bready),
    .m_axi_araddr(m_axi_araddr), .m_axi_arlen(m_axi_arlen), .m_axi_arsize(m_axi_arsize),
    .m_axi_arburst(m_axi_arburst), .m_axi_arvalid(m_axi_arvalid), .m_axi_arready(1'b1),
    .m_axi_rdata(m_axi_rdata), .m_axi_rresp(2'b00), .m_axi_rvalid(m_axi_rvalid), .m_axi_rready(m_axi_rready),
    .hdr_ready(hdr_ready), .head(head), .tail_shadow(tail_shadow),
    .prod_dropped(prod_dropped), .clamp_violations(clamp_violations),
    .captured_writes(captured_writes), .sst_status(sst_status)
  );

  task automatic do_wr(input [31:0] off, input [31:0] val);
    begin
      @(negedge clk);
      mmio_valid = 1; mmio_write = 1; mmio_addr = 32'hE000_0000 | off; mmio_wdata = val; mmio_be = 4'hF;
      @(posedge clk);
      while (!mmio_done) @(posedge clk);
      @(negedge clk);
      mmio_valid = 0; mmio_write = 0;
    end
  endtask

  task automatic do_rd(input [31:0] off, output [31:0] val);
    begin
      @(negedge clk);
      mmio_valid = 1; mmio_write = 0; mmio_addr = 32'hE000_0000 | off; mmio_be = 4'hF;
      @(posedge clk);
      while (!mmio_done) @(posedge clk);
      val = mmio_rdata;
      @(negedge clk);
      mmio_valid = 0;
    end
  endtask

  reg [31:0] st;
  initial begin
    repeat(4) @(posedge clk);
    rst_n = 1;
    while (!hdr_ready) @(posedge clk);
    // 1. Issue a draw + 1 swapbufferCMD (0x128)
    do_wr(32'h080, 32'h12345678);
    do_wr(32'h128, 32'd1);
    // 2. Poll SST1_STATUS while daemon has NOT consumed yet (mem_tail=0)
    do_rd(32'h000, st);
    $display("T1 (pending swap, tail=0): st=0x%08x swaps=%0d busy=%0d mem_head=%0d", st, st[30:28], st[7]|st[9], mem_head);
    if (st[30:28] !== 3'd1 || (st[7]|st[9]) !== 1'b0 || mem_head !== 32'd2) begin $display("FAIL T1"); $fatal(1); end
    // 3. Daemon consumes head -> Carmageddon polls grBufferNumPending()!
    mem_tail = mem_head;
    do_rd(32'h000, st);
    $display("T2 (daemon drained, tail=head=%0d): st=0x%08x swaps=%0d busy=%0d", mem_tail, st, st[30:28], st[7]|st[9]);
    if (st[30:28] !== 3'd0 || (st[7]|st[9]) !== 1'b0) begin $display("FAIL T2"); $fatal(1); end
    // 4. Issue 2 swaps without daemon draining -> must report swaps=2, busy=1
    do_wr(32'h128, 32'd1);
    do_wr(32'h128, 32'd1);
    do_rd(32'h000, st);
    $display("T3 (2 swaps pending, mem_head=%0d): st=0x%08x swaps=%0d busy=%0d", mem_head, st, st[30:28], st[7]|st[9]);
    if (st[30:28] !== 3'd2 || (st[7]|st[9]) !== 1'b1 || mem_head !== 32'd4) begin $display("FAIL T3"); $fatal(1); end
    // 5. Daemon drains 1 swap -> must report swaps=1, busy=0
    mem_tail = 32'd3;
    do_rd(32'h000, st);
    $display("T4 (1 of 2 drained, tail=3): st=0x%08x swaps=%0d busy=%0d", st, st[30:28], st[7]|st[9]);
    if (st[30:28] !== 3'd1 || (st[7]|st[9]) !== 1'b0) begin $display("FAIL T4"); $fatal(1); end
    // 6. Daemon drains all -> must report swaps=0, busy=0
    mem_tail = mem_head;
    do_rd(32'h000, st);
    $display("T5 (all drained, tail=4): st=0x%08x swaps=%0d busy=%0d", st, st[30:28], st[7]|st[9]);
    if (st[30:28] !== 3'd0 || (st[7]|st[9]) !== 1'b0) begin $display("FAIL T5"); $fatal(1); end
    $display("ALL 5 VOODOO_FIFO_CAPTURE CARMAGEDDON + TRIPLE-BUFFER TESTS PASSED!");
    $finish;
  end
endmodule

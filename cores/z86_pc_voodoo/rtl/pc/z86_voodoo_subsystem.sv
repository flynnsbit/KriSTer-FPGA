// z86_voodoo_subsystem.sv - PCI config bridge + SST-1 BAR0 FIFO capture, as one block to drop
// beside rtl/pc/system.sv in z86_pc (KV260). Phase 3A. See z86_pc_voodoo_integration.md.
//
// CPU IO port:   dword IO cycle from z86 (cpu_addr[31:2], cpu_be, cpu_dout). Only 0xCF8-0xCFF claimed.
// CPU MEM port:  dword memory cycle from z86 (post-cache, physical). Claimed when inside BAR0 and
//                Voodoo Memory Space Enable is set.
// Both ports use valid / done: the master holds valid until done pulses, then drops valid.
// AXI4 master: 64-bit, to a free S_AXI_HP port (or an interconnect into HP), addresses clamped to
//              0x5F000000-0x5FFFFFFF.
`timescale 1ns/1ps
module z86_voodoo_subsystem #(
    parameter [31:0] SLICE_BASE   = 32'h5F00_0000,
    parameter [31:0] RING_ENTRIES = 32'd1302528,
    parameter [4:0]  VOODOO_DEV   = 5'd1
) (
    input  wire        clk,
    input  wire        rst_n,

    input  wire        io_valid,
    input  wire        io_write,
    input  wire [15:0] io_addr,
    input  wire [3:0]  io_be,
    input  wire [31:0] io_wdata,
    output wire        io_sel,
    output wire        io_ready,
    output wire        io_rvalid,
    output wire [31:0] io_rdata,

    input  wire        mem_valid,
    input  wire        mem_write,
    input  wire [31:0] mem_addr,
    input  wire [3:0]  mem_be,
    input  wire [31:0] mem_wdata,
    output wire        mem_hit,
    output wire        mem_done,
    output wire [31:0] mem_rdata,

    output wire [31:0] device_mmio_base,
    output wire        device_mmio_enable,

    input  wire        vretrace,
    input  wire [1:0]  displayed_buffer,
    output wire [31:0] init_enable,
    output wire [31:0] sst_status,
    output wire        hdr_ready,
    output wire [31:0] head,
    output wire [31:0] clamp_violations,

    output wire [31:0] m_axi_awaddr,
    output wire [7:0]  m_axi_awlen,
    output wire [2:0]  m_axi_awsize,
    output wire [1:0]  m_axi_awburst,
    output wire        m_axi_awvalid,
    input  wire        m_axi_awready,
    output wire [63:0] m_axi_wdata,
    output wire [7:0]  m_axi_wstrb,
    output wire        m_axi_wlast,
    output wire        m_axi_wvalid,
    input  wire        m_axi_wready,
    input  wire [1:0]  m_axi_bresp,
    input  wire        m_axi_bvalid,
    output wire        m_axi_bready,
    output wire [31:0] m_axi_araddr,
    output wire [7:0]  m_axi_arlen,
    output wire [2:0]  m_axi_arsize,
    output wire [1:0]  m_axi_arburst,
    output wire        m_axi_arvalid,
    input  wire        m_axi_arready,
    input  wire [63:0] m_axi_rdata,
    input  wire [1:0]  m_axi_rresp,
    input  wire        m_axi_rvalid,
    output wire        m_axi_rready
);
    wire [7:0]  bar0_base;
    wire        mem_enable;
    wire [31:0] vclk_enable, voodoo_cfg;
    wire [31:0] tail_shadow, prod_dropped, captured_writes;

    assign device_mmio_base   = {bar0_base, 24'd0};
    assign device_mmio_enable = mem_enable;

    voodoo_pci_bridge #(.VOODOO_DEV(VOODOO_DEV)) u_pci (
        .clk(clk), .rst_n(rst_n),
        .io_valid(io_valid), .io_write(io_write), .io_addr(io_addr), .io_be(io_be), .io_wdata(io_wdata),
        .io_ready(io_ready), .io_sel(io_sel), .io_rvalid(io_rvalid), .io_rdata(io_rdata),
        .bar0_base(bar0_base), .mem_enable(mem_enable),
        .init_enable(init_enable), .vclk_enable(vclk_enable), .voodoo_cfg(voodoo_cfg)
    );

    voodoo_fifo_capture #(.SLICE_BASE(SLICE_BASE), .RING_ENTRIES(RING_ENTRIES)) u_cap (
        .clk(clk), .rst_n(rst_n),
        .bar0_base(bar0_base), .mem_enable(mem_enable), .init_enable(init_enable),
        .mmio_valid(mem_valid), .mmio_write(mem_write), .mmio_addr(mem_addr), .mmio_be(mem_be),
        .mmio_wdata(mem_wdata), .mmio_hit(mem_hit), .mmio_done(mem_done), .mmio_rdata(mem_rdata),
        .vretrace(vretrace), .displayed_buffer(displayed_buffer),
        .m_axi_awaddr(m_axi_awaddr), .m_axi_awlen(m_axi_awlen), .m_axi_awsize(m_axi_awsize),
        .m_axi_awburst(m_axi_awburst), .m_axi_awvalid(m_axi_awvalid), .m_axi_awready(m_axi_awready),
        .m_axi_wdata(m_axi_wdata), .m_axi_wstrb(m_axi_wstrb), .m_axi_wlast(m_axi_wlast),
        .m_axi_wvalid(m_axi_wvalid), .m_axi_wready(m_axi_wready),
        .m_axi_bresp(m_axi_bresp), .m_axi_bvalid(m_axi_bvalid), .m_axi_bready(m_axi_bready),
        .m_axi_araddr(m_axi_araddr), .m_axi_arlen(m_axi_arlen), .m_axi_arsize(m_axi_arsize),
        .m_axi_arburst(m_axi_arburst), .m_axi_arvalid(m_axi_arvalid), .m_axi_arready(m_axi_arready),
        .m_axi_rdata(m_axi_rdata), .m_axi_rresp(m_axi_rresp), .m_axi_rvalid(m_axi_rvalid),
        .m_axi_rready(m_axi_rready),
        .hdr_ready(hdr_ready), .head(head), .tail_shadow(tail_shadow), .prod_dropped(prod_dropped),
        .clamp_violations(clamp_violations), .captured_writes(captured_writes), .sst_status(sst_status)
    );

    wire _unused = &{1'b0, vclk_enable, voodoo_cfg, tail_shadow, prod_dropped, captured_writes};
endmodule

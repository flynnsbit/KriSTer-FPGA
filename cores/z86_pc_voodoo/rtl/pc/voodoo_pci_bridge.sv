// voodoo_pci_bridge.sv - PCI Configuration Mechanism #1 + minimal host bridge + 3dfx Voodoo1 SST-1
// config space, for z86_pc (KV260). Phase 3A. Synthesizable.
//
// IO side: one dword-aligned IO cycle per request (z86 presents IO as {addr[31:2], be[3:0], din[31:0]}).
//   io_addr is the dword-aligned byte port address; io_be selects bytes (8/16/32-bit accesses).
//   Request is accepted when io_valid && io_ready. Read data is returned on the io_rvalid pulse
//   (one cycle after accept), byte lanes in their natural position.
`timescale 1ns/1ps
module voodoo_pci_bridge #(
    parameter [4:0] VOODOO_DEV = 5'd1          // Bus 0, Dev 1, Func 0 = Voodoo1
) (
    input  wire        clk,
    input  wire        rst_n,

    input  wire        io_valid,
    input  wire        io_write,
    input  wire [15:0] io_addr,      // dword aligned
    input  wire [3:0]  io_be,
    input  wire [31:0] io_wdata,
    output wire        io_ready,
    output wire        io_sel,       // address is 0xCF8-0xCFF
    output reg         io_rvalid,
    output reg  [31:0] io_rdata,

    output wire [7:0]  bar0_base,    // BAR0[31:24]
    output wire        mem_enable,   // Voodoo Command[1]
    output wire [31:0] init_enable,  // SST-1 PCI config 0x40
    output wire [31:0] vclk_enable,  // 0x44
    output wire [31:0] voodoo_cfg    // 0x54
);
    localparam [31:0] BAR0_MASK = 32'hFF00_0000;   // 16 MB window

    assign io_sel   = (io_addr[15:3] == 13'h19F);  // 0xCF8..0xCFF
    assign io_ready = 1'b1;                        // single-cycle config access

    reg [31:0] cfg_addr;                           // CONFIG_ADDRESS

    // host bridge (Bus0 Dev0 Func0) 8086:1237
    reg [15:0] hb_cmd;
    // Voodoo1 (Bus0 Dev1 Func0) 121A:0001
    reg [15:0] vd_cmd;
    reg [31:0] vd_bar0;
    reg [7:0]  vd_lat;
    reg [7:0]  vd_intline;
    reg [31:0] vd_init_en, vd_vclk_en, vd_bus1, vd_cfg54;

    assign bar0_base   = vd_bar0[31:24];
    assign mem_enable  = vd_cmd[1];
    assign init_enable = vd_init_en;
    assign vclk_enable = vd_vclk_en;
    assign voodoo_cfg  = vd_cfg54;

    wire        cfg_en   = cfg_addr[31];
    wire [7:0]  cfg_bus  = cfg_addr[23:16];
    wire [4:0]  cfg_dev  = cfg_addr[15:11];
    wire [2:0]  cfg_func = cfg_addr[10:8];
    wire [7:0]  cfg_reg  = cfg_addr[7:0];

    wire sel_hb = cfg_en && cfg_bus == 8'd0 && cfg_func == 3'd0 && cfg_dev == 5'd0;
    wire sel_vd = cfg_en && cfg_bus == 8'd0 && cfg_func == 3'd0 && cfg_dev == VOODOO_DEV;

    function automatic [31:0] hb_read(input [5:0] r);
        case (r)
            6'h00: hb_read = 32'h1237_8086;
            6'h01: hb_read = {16'h0000, hb_cmd};
            6'h02: hb_read = 32'h0600_0002;          // host bridge, rev 2
            default: hb_read = 32'h0000_0000;
        endcase
    endfunction

    function automatic [31:0] vd_read(input [5:0] r);
        case (r)
            6'h00: vd_read = 32'h0001_121A;          // 3dfx Voodoo Graphics
            6'h01: vd_read = {16'h0200, vd_cmd};     // status: DEVSEL medium
            6'h02: vd_read = 32'h0400_0001;          // multimedia video, rev 1
            6'h03: vd_read = {8'h00, vd_lat, 16'h0000}; // header type 0
            6'h04: vd_read = (vd_bar0 & BAR0_MASK);  // 32-bit, non-prefetchable memory BAR
            6'h0B: vd_read = 32'h0001_121A;          // subsystem
            6'h0F: vd_read = {16'h0000, 8'h01, vd_intline};
            6'h10: vd_read = vd_init_en;             // 0x40 initEnable
            6'h11: vd_read = vd_vclk_en;             // 0x44
            6'h12: vd_read = vd_bus1;                // 0x48
            6'h15: vd_read = vd_cfg54;               // 0x54 voodooConfig
            default: vd_read = 32'h0000_0000;
        endcase
    endfunction

    function automatic [31:0] merge(input [31:0] old, input [31:0] nw, input [3:0] be);
        integer i;
        begin
            merge = old;
            for (i = 0; i < 4; i = i + 1) if (be[i]) merge[i*8 +: 8] = nw[i*8 +: 8];
        end
    endfunction

    wire is_addr_port = (io_addr[2] == 1'b0);  // 0xCF8
    wire accept = io_valid && io_ready && io_sel;

    always @(posedge clk) begin
        if (!rst_n) begin
            cfg_addr   <= 32'd0;
            hb_cmd     <= 16'h0000;
            vd_cmd     <= 16'h0000;
            vd_bar0    <= 32'd0;
            vd_lat     <= 8'd0;
            vd_intline <= 8'd0;
            vd_init_en <= 32'd0;
            vd_vclk_en <= 32'd0;
            vd_bus1    <= 32'd0;
            vd_cfg54   <= 32'd0;
            io_rvalid  <= 1'b0;
            io_rdata   <= 32'hFFFF_FFFF;
        end else begin
            io_rvalid <= 1'b0;
            if (accept && io_write) begin
                if (is_addr_port) begin
                    cfg_addr <= merge(cfg_addr, io_wdata, io_be);
                end else if (sel_hb) begin
                    if (cfg_reg[7:2] == 6'h01) hb_cmd <= merge({16'd0, hb_cmd}, io_wdata, io_be & 4'b0011) & 32'h0000_FFFF;
                end else if (sel_vd) begin
                    case (cfg_reg[7:2])
                        6'h01: vd_cmd     <= merge({16'd0, vd_cmd}, io_wdata, io_be & 4'b0011) & 32'h0000_FFFF;
                        6'h03: if (io_be[1]) vd_lat <= io_wdata[15:8];
                        6'h04: vd_bar0    <= merge(vd_bar0, io_wdata, io_be) & BAR0_MASK;
                        6'h0F: if (io_be[0]) vd_intline <= io_wdata[7:0];
                        6'h10: vd_init_en <= merge(vd_init_en, io_wdata, io_be);
                        6'h11: vd_vclk_en <= merge(vd_vclk_en, io_wdata, io_be);
                        6'h12: vd_bus1    <= merge(vd_bus1, io_wdata, io_be);
                        6'h15: vd_cfg54   <= merge(vd_cfg54, io_wdata, io_be);
                        default: ;
                    endcase
                end
            end
            if (accept && !io_write) begin
                io_rvalid <= 1'b1;
                if (is_addr_port)   io_rdata <= cfg_addr;
                else if (sel_hb)    io_rdata <= hb_read(cfg_reg[7:2]);
                else if (sel_vd)    io_rdata <= vd_read(cfg_reg[7:2]);
                else                io_rdata <= 32'hFFFF_FFFF;   // no device
            end
        end
    end
endmodule

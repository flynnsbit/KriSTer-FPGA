`timescale 1ns / 1ps
// kv260_dvd_bd_top.sv - Full ZynqMP KV260 top-level for MiSTer_DVD v0.12.0
//
// Integrates upstream owenb321/MiSTer_DVD v0.12.0 (dvd/emu.sv unmodified!) with:
//   - kv260_clk_rst (49.1525 MHz clk_plat, 148.5 MHz clk_dp, 24.576 MHz clk_aud)
//   - sys_pll MMCME4_ADV inside emu (100 MHz -> 27/90/25.3125/81 MHz exact!)
//   - HPS_BUS[48:0] zero-tristate CDC-safe 2-FF toggle tunnel to cores/mister_dvd/rtl/hps_io.sv
//   - Dual 64-bit AXI4 DDR4 masters:
//       HP0 (0x4000_0000..0x41FF_FFFF, 32 MB): emu.DDRAM  (MPEG-2 framestores @ 90 MHz)
//       HP1 (0x4200_0000..0x43FF_FFFF, 32 MB): emu.DDRAM2 (DTS codebooks     @ 27 MHz)
//   - kv260_ascal (720x480 URAM288 double-buffered scaler, Sharp-Bilinear, dynamic 4:3/16:9, TATE)
//   - kv260_gamma_lut -> kv260_crt_filter -> kv260_osd_overlay -> 1080p60 CEA-861 DP Live Video
//   - kv260_audio_lpf -> 48 kHz DPDMA PCM FIFO + IEC 60958 / AES3 DisplayPort Live Audio

module kv260_dvd_bd_top #(
    parameter int FB_W = 720,
    parameter int FB_H = 480
) (
    input  wire        pl_clk0,
    input  wire        pl_clk1,
    input  wire        pl_resetn,

    output wire        clk_sys_out,
    output wire        rst_sys_n_out,
    output wire        clk_dp_out,
    output wire        clk_aud_out,
    output wire        clk_ddram0_out,
    output wire        clk_ddram1_out,

    // ZynqMP PS AXI4-Lite Slave (16 KB @ 0x8000_0000, clocked on clk_sys_out)
    input  wire [13:0] s_axi_awaddr,
    input  wire        s_axi_awvalid,
    output wire        s_axi_awready,
    input  wire [31:0] s_axi_wdata,
    input  wire [3:0]  s_axi_wstrb,
    input  wire        s_axi_wvalid,
    output wire        s_axi_wready,
    output wire [1:0]  s_axi_bresp,
    output wire        s_axi_bvalid,
    input  wire        s_axi_bready,
    input  wire [13:0] s_axi_araddr,
    input  wire        s_axi_arvalid,
    output wire        s_axi_arready,
    output wire [31:0] s_axi_rdata,
    output wire [1:0]  s_axi_rresp,
    output wire        s_axi_rvalid,
    input  wire        s_axi_rready,

    // HP0 64-bit AXI4 Master (emu.DDRAM @ 90 MHz: 0x4000_0000..0x41FF_FFFF)
    output wire [3:0]  m_axi_ddram0_awid,
    output wire [31:0] m_axi_ddram0_awaddr,
    output wire [7:0]  m_axi_ddram0_awlen,
    output wire [2:0]  m_axi_ddram0_awsize,
    output wire [1:0]  m_axi_ddram0_awburst,
    output wire [3:0]  m_axi_ddram0_awcache,
    output wire [2:0]  m_axi_ddram0_awprot,
    output wire        m_axi_ddram0_awvalid,
    input  wire        m_axi_ddram0_awready,
    output wire [63:0] m_axi_ddram0_wdata,
    output wire [7:0]  m_axi_ddram0_wstrb,
    output wire        m_axi_ddram0_wlast,
    output wire        m_axi_ddram0_wvalid,
    input  wire        m_axi_ddram0_wready,
    input  wire [3:0]  m_axi_ddram0_bid,
    input  wire [1:0]  m_axi_ddram0_bresp,
    input  wire        m_axi_ddram0_bvalid,
    output wire        m_axi_ddram0_bready,
    output wire [3:0]  m_axi_ddram0_arid,
    output wire [31:0] m_axi_ddram0_araddr,
    output wire [7:0]  m_axi_ddram0_arlen,
    output wire [2:0]  m_axi_ddram0_arsize,
    output wire [1:0]  m_axi_ddram0_arburst,
    output wire [3:0]  m_axi_ddram0_arcache,
    output wire [2:0]  m_axi_ddram0_arprot,
    output wire        m_axi_ddram0_arvalid,
    input  wire        m_axi_ddram0_arready,
    input  wire [3:0]  m_axi_ddram0_rid,
    input  wire [1:0]  m_axi_ddram0_rresp,
    input  wire [63:0] m_axi_ddram0_rdata,
    input  wire        m_axi_ddram0_rlast,
    input  wire        m_axi_ddram0_rvalid,
    output wire        m_axi_ddram0_rready,

    // HP1 64-bit AXI4 Master (emu.DDRAM2 @ 27 MHz: 0x4200_0000..0x43FF_FFFF)
    output wire [3:0]  m_axi_ddram1_awid,
    output wire [31:0] m_axi_ddram1_awaddr,
    output wire [7:0]  m_axi_ddram1_awlen,
    output wire [2:0]  m_axi_ddram1_awsize,
    output wire [1:0]  m_axi_ddram1_awburst,
    output wire [3:0]  m_axi_ddram1_awcache,
    output wire [2:0]  m_axi_ddram1_awprot,
    output wire        m_axi_ddram1_awvalid,
    input  wire        m_axi_ddram1_awready,
    output wire [63:0] m_axi_ddram1_wdata,
    output wire [7:0]  m_axi_ddram1_wstrb,
    output wire        m_axi_ddram1_wlast,
    output wire        m_axi_ddram1_wvalid,
    input  wire        m_axi_ddram1_wready,
    input  wire [3:0]  m_axi_ddram1_bid,
    input  wire [1:0]  m_axi_ddram1_bresp,
    input  wire        m_axi_ddram1_bvalid,
    output wire        m_axi_ddram1_bready,
    output wire [3:0]  m_axi_ddram1_arid,
    output wire [31:0] m_axi_ddram1_araddr,
    output wire [7:0]  m_axi_ddram1_arlen,
    output wire [2:0]  m_axi_ddram1_arsize,
    output wire [1:0]  m_axi_ddram1_arburst,
    output wire [3:0]  m_axi_ddram1_arcache,
    output wire [2:0]  m_axi_ddram1_arprot,
    output wire        m_axi_ddram1_arvalid,
    input  wire        m_axi_ddram1_arready,
    input  wire [3:0]  m_axi_ddram1_rid,
    input  wire [1:0]  m_axi_ddram1_rresp,
    input  wire [63:0] m_axi_ddram1_rdata,
    input  wire        m_axi_ddram1_rlast,
    input  wire        m_axi_ddram1_rvalid,
    output wire        m_axi_ddram1_rready,

    // DisplayPort Live Video (1080p60 @ 148.5 MHz)
    output wire [35:0] dp_live_video_in_pixel1,
    output reg         dp_live_video_in_hsync,
    output reg         dp_live_video_in_vsync,
    output reg         dp_live_video_in_de,

    // DisplayPort Live Audio (48 kHz IEC 60958 @ 24.576 MHz)
    output reg  [31:0] dp_s_axis_audio_tdata,
    output reg         dp_s_axis_audio_tid,
    output reg         dp_s_axis_audio_tvalid,
    input  wire        dp_s_axis_audio_tready
);

    // =========================================================================
    // 1. Platform Clocks & Resets (49.1525 MHz, 148.5 MHz, 24.576 MHz)
    // =========================================================================
    wire clk_plat, clk_dp, rst_plat, rst_dp, pll_locked;

    kv260_clk_rst u_clk (
        .pl_clk0    (pl_clk0),
        .pl_clk1    (pl_clk1),
        .pl_resetn  (pl_resetn),
        .clk_sys    (clk_plat),
        .clk_dp     (clk_dp),
        .rst_sys    (rst_plat),
        .rst_dp     (rst_dp),
        .pll_locked (pll_locked)
    );

    assign clk_sys_out   = clk_plat;
    assign rst_sys_n_out = ~rst_plat;
    assign clk_dp_out    = clk_dp;

    wire clk_aud;
`ifdef VERILATOR
    reg clk_aud_r = 1'b0;
    always @(posedge clk_plat) clk_aud_r <= ~clk_aud_r;
    assign clk_aud = clk_aud_r;
`else
    BUFGCE_DIV #(.BUFGCE_DIVIDE(2)) u_bufg_aud (
        .I   (clk_plat),
        .CE  (1'b1),
        .CLR (1'b0),
        .O   (clk_aud)
    );
`endif
    assign clk_aud_out = clk_aud;

    // 48 kHz Audio Tick (clk_plat / 1024 = 48.0005 kHz)
    reg [9:0] aud_div;
    wire aud_sample_en = (aud_div == 10'd0);
    always @(posedge clk_plat) begin
        if (rst_plat) aud_div <= 10'd0;
        else          aud_div <= aud_div + 10'd1;
    end

    // =========================================================================
    // 2. CEA-861 1920x1080@60 DisplayPort Timing Generator (148.5 MHz)
    // =========================================================================
    localparam [11:0] H_ACTIVE = 12'd1920;
    localparam [11:0] H_FP     = 12'd88;
    localparam [11:0] H_SYNC   = 12'd44;
    localparam [11:0] H_TOTAL  = 12'd2200;
    localparam [10:0] V_ACTIVE = 11'd1080;
    localparam [10:0] V_FP     = 11'd4;
    localparam [10:0] V_SYNC   = 11'd5;
    localparam [10:0] V_TOTAL  = 11'd1125;

    reg [11:0] hcnt;
    reg [10:0] vcnt;
    wire h_last  = (hcnt == H_TOTAL - 12'd1);
    wire v_last  = (vcnt == V_TOTAL - 11'd1);
    wire hsync_w = (hcnt >= H_ACTIVE + H_FP) && (hcnt < H_ACTIVE + H_FP + H_SYNC);
    wire vsync_w = (vcnt >= V_ACTIVE + V_FP) && (vcnt < V_ACTIVE + V_FP + V_SYNC);
    wire de_w    = (hcnt < H_ACTIVE) && (vcnt < V_ACTIVE);

    always @(posedge clk_dp) begin
        if (rst_dp) begin
            hcnt <= 12'd0;
            vcnt <= 11'd0;
        end else if (h_last) begin
            hcnt <= 12'd0;
            vcnt <= v_last ? 11'd0 : (vcnt + 11'd1);
        end else begin
            hcnt <= hcnt + 12'd1;
        end
    end

    reg [8:0] hs_d, vs_d, de_d;
    always @(posedge clk_dp) begin
        if (rst_dp) begin
            hs_d <= 9'd0;
            vs_d <= 9'd0;
            de_d <= 9'd0;
        end else begin
            hs_d <= {hs_d[7:0], hsync_w};
            vs_d <= {vs_d[7:0], vsync_w};
            de_d <= {de_d[7:0], de_w};
        end
    end

    // =========================================================================
    // 3. Deadlock-Free 3-Way AXI4-Lite Router (clk_plat)
    //    0x0000..0x0FFF -> HPS_BUS tunnel (MiSTer_DVD hps_io)
    //    0x1000..0x1FFF -> kv260_gamma_lut
    //    0x2000..0x2FFF -> Platform sys regs (CRT/OSD/Audio/ASCAL/DIAG/FPS/PCM)
    //    0x3000..0x3FFF -> DECERR default slave
    // =========================================================================
    reg        wr_aw_cap, wr_w_cap, wr_in_flight;
    reg [13:0] wr_aw_addr_r;
    reg [31:0] wr_w_data_r;
    reg [3:0]  wr_w_strb_r;
    reg        wr_sub_aw_done, wr_sub_w_done;
    reg        wr_decerr_bvalid;
    wire [1:0] wr_sel = wr_aw_addr_r[13:12];

    assign s_axi_awready = !wr_aw_cap && !wr_in_flight;
    assign s_axi_wready  = !wr_w_cap  && !wr_in_flight;

    wire sub_wr_hps_awvalid = wr_in_flight && (wr_sel == 2'b00) && !wr_sub_aw_done;
    wire sub_wr_hps_wvalid  = wr_in_flight && (wr_sel == 2'b00) && !wr_sub_w_done;
    wire sub_wr_gam_awvalid = wr_in_flight && (wr_sel == 2'b01) && !wr_sub_aw_done;
    wire sub_wr_gam_wvalid  = wr_in_flight && (wr_sel == 2'b01) && !wr_sub_w_done;
    wire sub_wr_sys_awvalid = wr_in_flight && (wr_sel == 2'b10) && !wr_sub_aw_done;
    wire sub_wr_sys_wvalid  = wr_in_flight && (wr_sel == 2'b10) && !wr_sub_w_done;

    wire hps_awready, hps_wready, hps_bvalid;
    wire [1:0] hps_bresp;
    wire gam_awready, gam_wready, gam_bvalid;
    wire [1:0] gam_bresp;
    reg  sys_awready, sys_wready, sys_bvalid;

    assign s_axi_bvalid = wr_in_flight ? (
        (wr_sel == 2'b00) ? hps_bvalid :
        (wr_sel == 2'b01) ? gam_bvalid :
        (wr_sel == 2'b10) ? sys_bvalid :
                            wr_decerr_bvalid) : 1'b0;
    assign s_axi_bresp  =
        (wr_sel == 2'b00) ? hps_bresp :
        (wr_sel == 2'b01) ? gam_bresp :
        (wr_sel == 2'b10) ? 2'b00 :
                            2'b11;

    always @(posedge clk_plat) begin
        if (rst_plat) begin
            wr_aw_cap        <= 1'b0;
            wr_w_cap         <= 1'b0;
            wr_in_flight     <= 1'b0;
            wr_aw_addr_r     <= 14'd0;
            wr_w_data_r      <= 32'd0;
            wr_w_strb_r      <= 4'd0;
            wr_sub_aw_done   <= 1'b0;
            wr_sub_w_done    <= 1'b0;
            wr_decerr_bvalid <= 1'b0;
        end else begin
            if (s_axi_awvalid && s_axi_awready) begin
                wr_aw_cap    <= 1'b1;
                wr_aw_addr_r <= s_axi_awaddr;
            end
            if (s_axi_wvalid && s_axi_wready) begin
                wr_w_cap    <= 1'b1;
                wr_w_data_r <= s_axi_wdata;
                wr_w_strb_r <= s_axi_wstrb;
            end
            if (!wr_in_flight &&
                (wr_aw_cap || (s_axi_awvalid && s_axi_awready)) &&
                (wr_w_cap  || (s_axi_wvalid  && s_axi_wready))) begin
                wr_in_flight     <= 1'b1;
                wr_aw_cap        <= 1'b0;
                wr_w_cap         <= 1'b0;
                wr_sub_aw_done   <= 1'b0;
                wr_sub_w_done    <= 1'b0;
                wr_decerr_bvalid <= ((wr_aw_cap ? wr_aw_addr_r[13:12] : s_axi_awaddr[13:12]) == 2'b11);
            end
            if (wr_in_flight) begin
                if ((sub_wr_hps_awvalid && hps_awready) ||
                    (sub_wr_gam_awvalid && gam_awready) ||
                    (sub_wr_sys_awvalid && sys_awready))
                    wr_sub_aw_done <= 1'b1;
                if ((sub_wr_hps_wvalid && hps_wready) ||
                    (sub_wr_gam_wvalid && gam_wready) ||
                    (sub_wr_sys_wvalid && sys_wready))
                    wr_sub_w_done <= 1'b1;
                if (s_axi_bvalid && s_axi_bready) begin
                    wr_in_flight     <= 1'b0;
                    wr_decerr_bvalid <= 1'b0;
                end
            end
        end
    end

    reg        rd_in_flight, rd_sub_ar_done, rd_decerr_rvalid;
    reg [13:0] rd_ar_addr_r;
    wire [1:0] rd_sel = rd_ar_addr_r[13:12];

    assign s_axi_arready = !rd_in_flight;
    wire sub_rd_hps_arvalid = rd_in_flight && (rd_sel == 2'b00) && !rd_sub_ar_done;
    wire sub_rd_gam_arvalid = rd_in_flight && (rd_sel == 2'b01) && !rd_sub_ar_done;
    wire sub_rd_sys_arvalid = rd_in_flight && (rd_sel == 2'b10) && !rd_sub_ar_done;

    wire hps_arready, hps_rvalid;
    wire [31:0] hps_rdata;
    wire [1:0]  hps_rresp;
    wire gam_arready, gam_rvalid;
    wire [31:0] gam_rdata;
    wire [1:0]  gam_rresp;
    reg  sys_rvalid;
    reg [31:0] sys_rdata;
    wire sys_arready = !sys_rvalid;

    assign s_axi_rvalid = rd_in_flight ? (
        (rd_sel == 2'b00) ? hps_rvalid :
        (rd_sel == 2'b01) ? gam_rvalid :
        (rd_sel == 2'b10) ? sys_rvalid :
                            rd_decerr_rvalid) : 1'b0;
    assign s_axi_rdata =
        (rd_sel == 2'b00) ? hps_rdata :
        (rd_sel == 2'b01) ? gam_rdata :
        (rd_sel == 2'b10) ? sys_rdata :
                            32'hDEAD_DEC0;
    assign s_axi_rresp =
        (rd_sel == 2'b00) ? hps_rresp :
        (rd_sel == 2'b01) ? gam_rresp :
        (rd_sel == 2'b10) ? 2'b00 :
                            2'b11;

    always @(posedge clk_plat) begin
        if (rst_plat) begin
            rd_in_flight     <= 1'b0;
            rd_sub_ar_done   <= 1'b0;
            rd_decerr_rvalid <= 1'b0;
            rd_ar_addr_r     <= 14'd0;
        end else begin
            if (s_axi_arvalid && s_axi_arready) begin
                rd_in_flight     <= 1'b1;
                rd_sub_ar_done   <= 1'b0;
                rd_ar_addr_r     <= s_axi_araddr;
                rd_decerr_rvalid <= (s_axi_araddr[13:12] == 2'b11);
            end
            if (rd_in_flight) begin
                if ((sub_rd_hps_arvalid && hps_arready) ||
                    (sub_rd_gam_arvalid && gam_arready) ||
                    (sub_rd_sys_arvalid && sys_arready))
                    rd_sub_ar_done <= 1'b1;
                if (s_axi_rvalid && s_axi_rready) begin
                    rd_in_flight     <= 1'b0;
                    rd_decerr_rvalid <= 1'b0;
                end
            end
        end
    end

    // =========================================================================
    // 4. HPS_BUS[48:0] CDC-Safe Toggle Tunnel Master (clk_plat <-> emu clk_sys)
    //    Includes emu_locked gate + 1024-cycle safety timeout so PS AXI never hangs!
    // =========================================================================
    wire        emu_locked;
    (* ASYNC_REG = "TRUE" *) reg [1:0] emu_lock_sync;
    always @(posedge clk_plat) emu_lock_sync <= {emu_lock_sync[0], emu_locked};
    wire emu_locked_p = emu_lock_sync[1];

    wire [48:0] hps_bus_w;
    reg  [15:0] tun_tx_data;
    reg  [11:0] tun_tx_addr;
    reg         tun_tx_wr;
    reg         tun_tx_hi;
    reg         tun_tx_req_tog;

    assign hps_bus_w[15:0]  = tun_tx_data;
    assign hps_bus_w[27:16] = tun_tx_addr;
    assign hps_bus_w[28]    = tun_tx_wr;
    assign hps_bus_w[29]    = tun_tx_hi;
    assign hps_bus_w[30]    = tun_tx_req_tog;
    assign hps_bus_w[31]    = rst_plat;

    wire [15:0] tun_rx_rdata   = hps_bus_w[47:32];
    wire        tun_rx_ack_raw = hps_bus_w[48];

    (* ASYNC_REG = "TRUE" *) reg [2:0] ack_sync;
    always @(posedge clk_plat) begin
        if (rst_plat) ack_sync <= 3'd0;
        else          ack_sync <= {ack_sync[1:0], tun_rx_ack_raw};
    end
    wire tun_ack_edge = (ack_sync[2] != ack_sync[1]);

    localparam [2:0] TS_IDLE    = 3'd0;
    localparam [2:0] TS_LO_WAIT = 3'd1;
    localparam [2:0] TS_HI_WAIT = 3'd2;
    localparam [2:0] TS_RESP    = 3'd3;

    reg  [2:0] tun_state;
    reg [31:0] tun_wdata_q;
    reg [31:0] tun_rdata_q;
    reg  [9:0] tun_tmo;
    reg        tun_is_wr;
    reg        hps_awready_r, hps_wready_r, hps_bvalid_r;
    reg        hps_arready_r, hps_rvalid_r;

    assign hps_awready = hps_awready_r;
    assign hps_wready  = hps_wready_r;
    assign hps_bvalid  = hps_bvalid_r;
    assign hps_bresp   = 2'b00;
    assign hps_arready = hps_arready_r;
    assign hps_rvalid  = hps_rvalid_r;
    assign hps_rdata   = tun_rdata_q;
    assign hps_rresp   = 2'b00;

    always @(posedge clk_plat) begin
        if (rst_plat) begin
            tun_state      <= TS_IDLE;
            tun_tx_data    <= 16'd0;
            tun_tx_addr    <= 12'd0;
            tun_tx_wr      <= 1'b0;
            tun_tx_hi      <= 1'b0;
            tun_tx_req_tog <= 1'b0;
            tun_wdata_q    <= 32'd0;
            tun_rdata_q    <= 32'd0;
            tun_tmo        <= 10'd0;
            tun_is_wr      <= 1'b0;
            hps_awready_r  <= 1'b0;
            hps_wready_r   <= 1'b0;
            hps_bvalid_r   <= 1'b0;
            hps_arready_r  <= 1'b0;
            hps_rvalid_r   <= 1'b0;
        end else begin
            hps_awready_r <= 1'b0;
            hps_wready_r  <= 1'b0;
            hps_arready_r <= 1'b0;

            case (tun_state)
                TS_IDLE: begin
                    if (sub_wr_hps_awvalid && sub_wr_hps_wvalid && !hps_bvalid_r) begin
                        hps_awready_r <= 1'b1;
                        hps_wready_r  <= 1'b1;
                        tun_is_wr     <= 1'b1;
                        tun_wdata_q   <= wr_w_data_r;
                        tun_tx_addr   <= wr_aw_addr_r[11:0];
                        tun_tx_wr     <= 1'b1;
                        tun_tx_hi     <= 1'b0;
                        tun_tx_data   <= wr_w_data_r[15:0];
                        tun_tmo       <= 10'd0;
                        if (emu_locked_p) begin
                            tun_tx_req_tog <= ~tun_tx_req_tog;
                            tun_state      <= TS_LO_WAIT;
                        end else begin
                            hps_bvalid_r <= 1'b1;
                            tun_state    <= TS_RESP;
                        end
                    end else if (sub_rd_hps_arvalid && !hps_rvalid_r) begin
                        hps_arready_r <= 1'b1;
                        tun_is_wr     <= 1'b0;
                        tun_tx_addr   <= rd_ar_addr_r[11:0];
                        tun_tx_wr     <= 1'b0;
                        tun_tx_hi     <= 1'b0;
                        tun_tx_data   <= 16'd0;
                        tun_tmo       <= 10'd0;
                        if (emu_locked_p) begin
                            tun_tx_req_tog <= ~tun_tx_req_tog;
                            tun_state      <= TS_LO_WAIT;
                        end else begin
                            tun_rdata_q  <= 32'hDEAD_0001;
                            hps_rvalid_r <= 1'b1;
                            tun_state    <= TS_RESP;
                        end
                    end
                end
                TS_LO_WAIT: begin
                    tun_tmo <= tun_tmo + 10'd1;
                    if (tun_ack_edge) begin
                        if (!tun_is_wr) tun_rdata_q[15:0] <= tun_rx_rdata;
                        tun_tx_hi      <= 1'b1;
                        tun_tx_data    <= tun_wdata_q[31:16];
                        tun_tx_req_tog <= ~tun_tx_req_tog;
                        tun_tmo        <= 10'd0;
                        tun_state      <= TS_HI_WAIT;
                    end else if (tun_tmo == 10'h3FF) begin
                        tun_rdata_q <= 32'hDEAD_0002;
                        if (tun_is_wr) hps_bvalid_r <= 1'b1;
                        else           hps_rvalid_r <= 1'b1;
                        tun_state <= TS_RESP;
                    end
                end
                TS_HI_WAIT: begin
                    tun_tmo <= tun_tmo + 10'd1;
                    if (tun_ack_edge) begin
                        if (!tun_is_wr) tun_rdata_q[31:16] <= tun_rx_rdata;
                        if (tun_is_wr)  hps_bvalid_r       <= 1'b1;
                        else            hps_rvalid_r       <= 1'b1;
                        tun_state <= TS_RESP;
                    end else if (tun_tmo == 10'h3FF) begin
                        tun_rdata_q <= 32'hDEAD_0003;
                        if (tun_is_wr) hps_bvalid_r <= 1'b1;
                        else           hps_rvalid_r <= 1'b1;
                        tun_state <= TS_RESP;
                    end
                end
                TS_RESP: begin
                    if (hps_bvalid_r && (wr_sel == 2'b00) && s_axi_bready) begin
                        hps_bvalid_r <= 1'b0;
                        tun_state    <= TS_IDLE;
                    end else if (hps_rvalid_r && (rd_sel == 2'b00) && s_axi_rready) begin
                        hps_rvalid_r <= 1'b0;
                        tun_state    <= TS_IDLE;
                    end
                end
                default: tun_state <= TS_IDLE;
            endcase
        end
    end

    // =========================================================================
    // 5. Upstream MiSTer_DVD v0.12.0 'emu' Instance (100% unmodified!)
    // =========================================================================
    wire        core_clk_video, core_ce_pixel;
    wire [12:0] core_arx, core_ary;
    wire [7:0]  core_vga_r, core_vga_g, core_vga_b;
    wire        core_vga_hs, core_vga_vs, core_vga_de, core_vga_f1;
    wire signed [15:0] core_audio_l, core_audio_r;

    wire        ddram0_clk, ddram0_busy, ddram0_dout_ready, ddram0_rd, ddram0_we;
    wire [7:0]  ddram0_burstcnt, ddram0_be;
    wire [28:0] ddram0_addr;
    wire [63:0] ddram0_dout, ddram0_din;

    wire        ddram1_clk, ddram1_busy, ddram1_dout_ready, ddram1_rd, ddram1_we;
    wire [7:0]  ddram1_burstcnt, ddram1_be;
    wire [28:0] ddram1_addr;
    wire [63:0] ddram1_dout, ddram1_din;

    wire [3:0]  adc_bus_unused = 4'd0;

    emu u_emu (
        .CLK_50M          (pl_clk0),
        .RESET            (rst_plat),
        .HPS_BUS          (hps_bus_w),

        .HDMI_WIDTH       (12'd1920),
        .HDMI_HEIGHT      (12'd1080),
        .HDMI_FREEZE      (),
        .HDMI_BLACKOUT    (),
        .HDMI_BOB_DEINT   (),
        .VGA_DISABLE      (),
        .VGA_DITHER       (),

        .CLK_SYS          (),
        .CLK_MEM          (),

        .VIDEO_ARX        (core_arx),
        .VIDEO_ARY        (core_ary),

        .VGA_R            (core_vga_r),
        .VGA_G            (core_vga_g),
        .VGA_B            (core_vga_b),
        .VGA_HS           (core_vga_hs),
        .VGA_VS           (core_vga_vs),
        .VGA_DE           (core_vga_de),
        .VGA_F1           (core_vga_f1),
        .VGA_SL           (),
        .VGA_SCALER       (),
        .VGA_CS           (),
        .VGA_CS_EN        (),

        .BUTTONS          (),
        .LED_USER         (),
        .LED_POWER        (),
        .LED_DISK         (),

        .AUDIO_L          (core_audio_l),
        .AUDIO_R          (core_audio_r),
        .AUDIO_S          (),
        .AUDIO_MIX        (),
        .AUDIO_96K        (1'b0),

        .SPDIF_PASS       (),
        .SPDIF_PASS_EN    (),
        .HDMI_BS_SCK      (),
        .HDMI_BS_WS       (),
        .HDMI_BS_SD       (),
        .HDMI_BS_EN       (),

        .ADC_BUS          (adc_bus_unused),
        .SD_SCK           (),
        .SD_MOSI          (),
        .SD_MISO          (1'b1),
        .SD_CS            (),
        .SD_CD            (1'b1),

        .DDRAM_CLK        (ddram0_clk),
        .DDRAM_BUSY       (ddram0_busy),
        .DDRAM_BURSTCNT   (ddram0_burstcnt),
        .DDRAM_ADDR       (ddram0_addr),
        .DDRAM_DOUT       (ddram0_dout),
        .DDRAM_DOUT_READY (ddram0_dout_ready),
        .DDRAM_RD         (ddram0_rd),
        .DDRAM_DIN        (ddram0_din),
        .DDRAM_BE         (ddram0_be),
        .DDRAM_WE         (ddram0_we),

        .DDRAM2_CLK       (ddram1_clk),
        .DDRAM2_BUSY      (ddram1_busy),
        .DDRAM2_BURSTCNT  (ddram1_burstcnt),
        .DDRAM2_ADDR      (ddram1_addr),
        .DDRAM2_DOUT      (ddram1_dout),
        .DDRAM2_DOUT_READY(ddram1_dout_ready),
        .DDRAM2_RD        (ddram1_rd),
        .DDRAM2_DIN       (ddram1_din),
        .DDRAM2_BE        (ddram1_be),
        .DDRAM2_WE        (ddram1_we),

        .UART_CTS         (1'b0),
        .UART_RTS         (),
        .UART_RXD         (1'b1),
        .UART_TXD         (),
        .UART_DTR         (),
        .UART_DSR         (1'b0),

        .USER_OUT         (),
        .USER_IN          (7'd0),
        .OSD_STATUS       (1'b0),

        .CLK_VIDEO        (core_clk_video),
        .CE_PIXEL         (core_ce_pixel),
        .CLK_AUDIO        (clk_aud),
        .LOCKED           (emu_locked)
    );

    assign clk_ddram0_out = ddram0_clk;
    assign clk_ddram1_out = ddram1_clk;

    // =========================================================================
    // 6. Dual 64-bit AXI4 DDR4 Bridges (HP0 = MPEG-2, HP1 = DTS codebooks)
    // =========================================================================
    (* ASYNC_REG = "TRUE" *) reg [1:0] rst_ddram0_sync, rst_ddram1_sync;
    always @(posedge ddram0_clk) rst_ddram0_sync <= {rst_ddram0_sync[0], rst_plat || !emu_locked};
    always @(posedge ddram1_clk) rst_ddram1_sync <= {rst_ddram1_sync[0], rst_plat || !emu_locked};

    wire ddram0_axi_err, ddram1_axi_err;

    kv260_ddram_axi #(
        .BASE_ADDR     (32'h4000_0000),
        .APERTURE_MASK (32'h01FF_FFFF)
    ) u_ddram0 (
        .DDRAM_CLK        (ddram0_clk),
        .rst              (rst_ddram0_sync[1]),
        .DDRAM_BUSY       (ddram0_busy),
        .DDRAM_BURSTCNT   (ddram0_burstcnt),
        .DDRAM_ADDR       (ddram0_addr),
        .DDRAM_DOUT       (ddram0_dout),
        .DDRAM_DOUT_READY (ddram0_dout_ready),
        .DDRAM_RD         (ddram0_rd),
        .DDRAM_DIN        (ddram0_din),
        .DDRAM_BE         (ddram0_be),
        .DDRAM_WE         (ddram0_we),
        .axi_err          (ddram0_axi_err),
        .m_axi_awid       (m_axi_ddram0_awid),
        .m_axi_awaddr     (m_axi_ddram0_awaddr),
        .m_axi_awlen      (m_axi_ddram0_awlen),
        .m_axi_awsize     (m_axi_ddram0_awsize),
        .m_axi_awburst    (m_axi_ddram0_awburst),
        .m_axi_awcache    (m_axi_ddram0_awcache),
        .m_axi_awprot     (m_axi_ddram0_awprot),
        .m_axi_awvalid    (m_axi_ddram0_awvalid),
        .m_axi_awready    (m_axi_ddram0_awready),
        .m_axi_wdata      (m_axi_ddram0_wdata),
        .m_axi_wstrb      (m_axi_ddram0_wstrb),
        .m_axi_wlast      (m_axi_ddram0_wlast),
        .m_axi_wvalid     (m_axi_ddram0_wvalid),
        .m_axi_wready     (m_axi_ddram0_wready),
        .m_axi_bid        (m_axi_ddram0_bid),
        .m_axi_bresp      (m_axi_ddram0_bresp),
        .m_axi_bvalid     (m_axi_ddram0_bvalid),
        .m_axi_bready     (m_axi_ddram0_bready),
        .m_axi_arid       (m_axi_ddram0_arid),
        .m_axi_araddr     (m_axi_ddram0_araddr),
        .m_axi_arlen      (m_axi_ddram0_arlen),
        .m_axi_arsize     (m_axi_ddram0_arsize),
        .m_axi_arburst    (m_axi_ddram0_arburst),
        .m_axi_arcache    (m_axi_ddram0_arcache),
        .m_axi_arprot     (m_axi_ddram0_arprot),
        .m_axi_arvalid    (m_axi_ddram0_arvalid),
        .m_axi_arready    (m_axi_ddram0_arready),
        .m_axi_rid        (m_axi_ddram0_rid),
        .m_axi_rresp      (m_axi_ddram0_rresp),
        .m_axi_rdata      (m_axi_ddram0_rdata),
        .m_axi_rlast      (m_axi_ddram0_rlast),
        .m_axi_rvalid     (m_axi_ddram0_rvalid),
        .m_axi_rready     (m_axi_ddram0_rready)
    );

    kv260_ddram_axi #(
        .BASE_ADDR     (32'h4200_0000),
        .APERTURE_MASK (32'h01FF_FFFF)
    ) u_ddram1 (
        .DDRAM_CLK        (ddram1_clk),
        .rst              (rst_ddram1_sync[1]),
        .DDRAM_BUSY       (ddram1_busy),
        .DDRAM_BURSTCNT   (ddram1_burstcnt),
        .DDRAM_ADDR       (ddram1_addr),
        .DDRAM_DOUT       (ddram1_dout),
        .DDRAM_DOUT_READY (ddram1_dout_ready),
        .DDRAM_RD         (ddram1_rd),
        .DDRAM_DIN        (ddram1_din),
        .DDRAM_BE         (ddram1_be),
        .DDRAM_WE         (ddram1_we),
        .axi_err          (ddram1_axi_err),
        .m_axi_awid       (m_axi_ddram1_awid),
        .m_axi_awaddr     (m_axi_ddram1_awaddr),
        .m_axi_awlen      (m_axi_ddram1_awlen),
        .m_axi_awsize     (m_axi_ddram1_awsize),
        .m_axi_awburst    (m_axi_ddram1_awburst),
        .m_axi_awcache    (m_axi_ddram1_awcache),
        .m_axi_awprot     (m_axi_ddram1_awprot),
        .m_axi_awvalid    (m_axi_ddram1_awvalid),
        .m_axi_awready    (m_axi_ddram1_awready),
        .m_axi_wdata      (m_axi_ddram1_wdata),
        .m_axi_wstrb      (m_axi_ddram1_wstrb),
        .m_axi_wlast      (m_axi_ddram1_wlast),
        .m_axi_wvalid     (m_axi_ddram1_wvalid),
        .m_axi_wready     (m_axi_ddram1_wready),
        .m_axi_bid        (m_axi_ddram1_bid),
        .m_axi_bresp      (m_axi_ddram1_bresp),
        .m_axi_bvalid     (m_axi_ddram1_bvalid),
        .m_axi_bready     (m_axi_ddram1_bready),
        .m_axi_arid       (m_axi_ddram1_arid),
        .m_axi_araddr     (m_axi_ddram1_araddr),
        .m_axi_arlen      (m_axi_ddram1_arlen),
        .m_axi_arsize     (m_axi_ddram1_arsize),
        .m_axi_arburst    (m_axi_ddram1_arburst),
        .m_axi_arcache    (m_axi_ddram1_arcache),
        .m_axi_arprot     (m_axi_ddram1_arprot),
        .m_axi_arvalid    (m_axi_ddram1_arvalid),
        .m_axi_arready    (m_axi_ddram1_arready),
        .m_axi_rid        (m_axi_ddram1_rid),
        .m_axi_rresp      (m_axi_ddram1_rresp),
        .m_axi_rdata      (m_axi_ddram1_rdata),
        .m_axi_rlast      (m_axi_ddram1_rlast),
        .m_axi_rvalid     (m_axi_ddram1_rvalid),
        .m_axi_rready     (m_axi_ddram1_rready)
    );

    // =========================================================================
    // 7. Platform Sys Regs (0x2000..0x2FFF: 100% compatible with kv260-webui v6)
    // =========================================================================
    reg [7:0]  crt_ctrl_reg, osd_ctrl_reg;
    reg        osd_wr_en_reg;
    reg [9:0]  osd_wr_addr_reg;
    reg [15:0] osd_wr_data_reg;
    reg [1:0]  aud_lpf_mode_reg;
    reg        aud_mono_reg, aud_mute_reg, aud_test_tone_reg;
    reg [15:0] aud_vol_l_reg, aud_vol_r_reg;
    reg [5:0]  ascal_ctrl_reg;
    reg        pcm_fifo_clr_reg, aud_peak_clr_reg;

    wire [11:0] ascal_meas_w, ascal_meas_h;
    (* ASYNC_REG = "TRUE" *) reg [11:0] ascal_meas_w_s0, ascal_meas_w_s1;
    (* ASYNC_REG = "TRUE" *) reg [11:0] ascal_meas_h_s0, ascal_meas_h_s1;
    always @(posedge clk_plat) begin
        if (rst_plat) begin
            ascal_meas_w_s0 <= 12'd0; ascal_meas_w_s1 <= 12'd0;
            ascal_meas_h_s0 <= 12'd0; ascal_meas_h_s1 <= 12'd0;
        end else begin
            ascal_meas_w_s0 <= ascal_meas_w; ascal_meas_w_s1 <= ascal_meas_w_s0;
            ascal_meas_h_s0 <= ascal_meas_h; ascal_meas_h_s1 <= ascal_meas_h_s0;
        end
    end

    (* ASYNC_REG = "TRUE" *) reg core_vs_s0, core_vs_s1;
    reg        core_vs_s2;
    reg [31:0] core_ftime_cnt, core_ftime_lat, core_frame_cnt;
    always @(posedge clk_plat) begin
        if (rst_plat) begin
            core_vs_s0 <= 1'b0; core_vs_s1 <= 1'b0; core_vs_s2 <= 1'b0;
            core_ftime_cnt <= 32'd0; core_ftime_lat <= 32'd0; core_frame_cnt <= 32'd0;
        end else begin
            core_vs_s0 <= core_vga_vs;
            core_vs_s1 <= core_vs_s0;
            core_vs_s2 <= core_vs_s1;
            if (core_vs_s1 && !core_vs_s2) begin
                if (core_frame_cnt != 32'd0) core_ftime_lat <= core_ftime_cnt;
                core_ftime_cnt <= 32'd1;
                core_frame_cnt <= core_frame_cnt + 32'd1;
            end else if (core_ftime_cnt != 32'hFFFF_FFFF) begin
                core_ftime_cnt <= core_ftime_cnt + 32'd1;
            end
        end
    end

    wire [31:0] emu_diag = {16'hD7D0, emu_locked_p, ddram0_axi_err, ddram1_axi_err, 5'd0, core_frame_cnt[7:0]};

    reg [31:0] pcm_fifo_dout;
    reg [11:0] pcm_fifo_cnt;
    reg [7:0]  pcm_fifo_ovf;
    wire       pcm_fifo_empty = (pcm_fifo_cnt == 12'd0);
    wire       pcm_fifo_full  = (pcm_fifo_cnt >= 12'd2048);
    reg [15:0] aud_peak_l, aud_peak_r;

    reg        sys_aw_seen, sys_w_seen;
    reg [7:0]  sys_aw_addr_lat;
    reg [31:0] sys_w_data_lat;

    always @(posedge clk_plat) begin
        if (rst_plat) begin
            sys_awready       <= 1'b0;
            sys_wready        <= 1'b0;
            sys_bvalid        <= 1'b0;
            sys_rvalid        <= 1'b0;
            sys_rdata         <= 32'd0;
            sys_aw_seen       <= 1'b0;
            sys_w_seen        <= 1'b0;
            sys_aw_addr_lat   <= 8'd0;
            sys_w_data_lat    <= 32'd0;
            crt_ctrl_reg      <= 8'd0;
            osd_ctrl_reg      <= 8'd0;
            osd_wr_en_reg     <= 1'b0;
            osd_wr_addr_reg   <= 10'd0;
            osd_wr_data_reg   <= 16'd0;
            aud_lpf_mode_reg  <= 2'd0;
            aud_mono_reg      <= 1'b0;
            aud_mute_reg      <= 1'b0;
            aud_test_tone_reg <= 1'b0;
            aud_vol_l_reg     <= 16'h8000;
            aud_vol_r_reg     <= 16'h8000;
            ascal_ctrl_reg    <= 6'b01_0000; // Default: Sharp-Bilinear
            pcm_fifo_clr_reg  <= 1'b0;
            aud_peak_clr_reg  <= 1'b0;
        end else begin
            osd_wr_en_reg    <= 1'b0;
            pcm_fifo_clr_reg <= 1'b0;
            aud_peak_clr_reg <= 1'b0;
            sys_awready      <= 1'b0;
            sys_wready       <= 1'b0;

            if (sub_wr_sys_awvalid && !sys_aw_seen && !sys_bvalid) begin
                sys_awready     <= 1'b1;
                sys_aw_seen     <= 1'b1;
                sys_aw_addr_lat <= wr_aw_addr_r[7:0];
            end
            if (sub_wr_sys_wvalid && !sys_w_seen && !sys_bvalid) begin
                sys_wready     <= 1'b1;
                sys_w_seen     <= 1'b1;
                sys_w_data_lat <= wr_w_data_r;
            end
            if (sys_aw_seen && sys_w_seen) begin
                sys_aw_seen <= 1'b0;
                sys_w_seen  <= 1'b0;
                sys_bvalid  <= 1'b1;
                case (sys_aw_addr_lat)
                    8'h00: crt_ctrl_reg <= sys_w_data_lat[7:0];
                    8'h04: osd_ctrl_reg <= sys_w_data_lat[7:0];
                    8'h08: begin
                        osd_wr_en_reg   <= 1'b1;
                        osd_wr_addr_reg <= sys_w_data_lat[9:0];
                        osd_wr_data_reg <= sys_w_data_lat[25:10];
                    end
                    8'h0C: begin
                        aud_lpf_mode_reg  <= sys_w_data_lat[1:0];
                        aud_mono_reg      <= sys_w_data_lat[2];
                        aud_mute_reg      <= sys_w_data_lat[3];
                        aud_test_tone_reg <= sys_w_data_lat[4];
                        if (sys_w_data_lat[15:8]  != 8'd0) aud_vol_l_reg <= {sys_w_data_lat[15:8],  8'h00};
                        if (sys_w_data_lat[23:16] != 8'd0) aud_vol_r_reg <= {sys_w_data_lat[23:16], 8'h00};
                    end
                    8'h10: ascal_ctrl_reg   <= sys_w_data_lat[5:0];
                    8'h2C: pcm_fifo_clr_reg <= sys_w_data_lat[0];
                    8'h30: aud_peak_clr_reg <= 1'b1;
                    default: ;
                endcase
            end
            if (sys_bvalid && (wr_sel == 2'b10) && s_axi_bready)
                sys_bvalid <= 1'b0;

            if (sub_rd_sys_arvalid && sys_arready) begin
                sys_rvalid <= 1'b1;
                case (rd_ar_addr_r[7:0])
                    8'h00: sys_rdata <= {24'd0, crt_ctrl_reg};
                    8'h04: sys_rdata <= {24'd0, osd_ctrl_reg};
                    8'h0C: sys_rdata <= {8'd0, aud_vol_r_reg[15:8], aud_vol_l_reg[15:8], 3'd0, aud_test_tone_reg, aud_mute_reg, aud_mono_reg, aud_lpf_mode_reg};
                    8'h10: sys_rdata <= {26'd0, ascal_ctrl_reg};
                    8'h14: sys_rdata <= {8'd0, ascal_meas_h_s1, ascal_meas_w_s1};
                    8'h18: sys_rdata <= emu_diag;
                    8'h1C: sys_rdata <= {29'd0, ddram1_axi_err, ddram0_axi_err, emu_locked_p};
                    8'h20: sys_rdata <= core_ftime_lat;
                    8'h24: sys_rdata <= core_frame_cnt;
                    8'h28: sys_rdata <= pcm_fifo_dout;
                    8'h2C: sys_rdata <= {pcm_fifo_ovf, 10'd0, pcm_fifo_full, pcm_fifo_empty, pcm_fifo_cnt};
                    8'h30: sys_rdata <= {aud_peak_r, aud_peak_l};
                    default: sys_rdata <= 32'd0;
                endcase
            end
            if (sys_rvalid && (rd_sel == 2'b10) && s_axi_rready)
                sys_rvalid <= 1'b0;
        end
    end

    // =========================================================================
    // 8. Video Pipeline: kv260_ascal (720x480 URAM288) -> gamma -> crt -> osd -> DP
    // =========================================================================
    (* ASYNC_REG = "TRUE" *) reg [1:0] rst_video_sync;
    always @(posedge core_clk_video) rst_video_sync <= {rst_video_sync[0], rst_plat || !emu_locked};
    wire rst_video = rst_video_sync[1];

    (* ASYNC_REG = "TRUE" *) reg [2:0] ascal_rot_s0, ascal_rot_s1;
    always @(posedge core_clk_video) begin
        if (rst_video) begin ascal_rot_s0 <= 3'd0; ascal_rot_s1 <= 3'd0; end
        else           begin ascal_rot_s0 <= ascal_ctrl_reg[2:0]; ascal_rot_s1 <= ascal_rot_s0; end
    end
    wire [1:0] eff_rotate = ascal_rot_s1[2] ? ascal_rot_s1[1:0] : 2'd0;

    (* ASYNC_REG = "TRUE" *) reg [1:0] ascal_flt_s0, ascal_flt_s1;
    always @(posedge clk_dp) begin
        if (rst_dp) begin ascal_flt_s0 <= 2'd0; ascal_flt_s1 <= 2'd0; end
        else        begin ascal_flt_s0 <= ascal_ctrl_reg[5:4]; ascal_flt_s1 <= ascal_flt_s0; end
    end

    wire [7:0] ascal_r, ascal_g, ascal_b;
    wire       ascal_valid, ascal_in_vp;

    kv260_ascal #(.FB_W(FB_W), .FB_H(FB_H)) u_ascal (
        .clk_video     (core_clk_video),
        .rst_video     (rst_video),
        .ce_pixel      (core_ce_pixel),
        .vga_r         (core_vga_r),
        .vga_g         (core_vga_g),
        .vga_b         (core_vga_b),
        .vga_hs        (core_vga_hs),
        .vga_vs        (core_vga_vs),
        .vga_de        (core_vga_de),
        .vga_f1        (core_vga_f1),
        .video_arx     (core_arx),
        .video_ary     (core_ary),
        .rotate        (eff_rotate),
        .clk_out       (clk_dp),
        .rst_out       (rst_dp),
        .out_w         (H_ACTIVE),
        .out_h         ({1'b0, V_ACTIVE}),
        .out_x         (hcnt),
        .out_y         ({1'b0, vcnt}),
        .out_de        (de_w),
        .filter_mode   (ascal_flt_s1),
        .out_r         (ascal_r),
        .out_g         (ascal_g),
        .out_b         (ascal_b),
        .out_valid     (ascal_valid),
        .out_in_vp     (ascal_in_vp),
        .meas_src_w    (ascal_meas_w),
        .meas_src_h    (ascal_meas_h),
        .vp_x0         (),
        .vp_y0         (),
        .vp_w          (),
        .vp_h          (),
        .cfg_ready     (),
        .fb_wr_idx     (),
        .fb_rd_idx     (),
        .ddr_wr_valid  (),
        .ddr_wr_pix_idx(),
        .ddr_wr_rgb    ()
    );

    wire [7:0] gam_r, gam_g, gam_b;
    kv260_gamma_lut u_gamma_lut (
        .s_axi_clk    (clk_plat),
        .s_axi_rst    (rst_plat),
        .clk          (clk_dp),
        .rst          (rst_dp),
        .s_axi_awaddr (wr_aw_addr_r[7:0]),
        .s_axi_awvalid(sub_wr_gam_awvalid),
        .s_axi_awready(gam_awready),
        .s_axi_wdata  (wr_w_data_r),
        .s_axi_wstrb  (wr_w_strb_r),
        .s_axi_wvalid (sub_wr_gam_wvalid),
        .s_axi_wready (gam_wready),
        .s_axi_bresp  (gam_bresp),
        .s_axi_bvalid (gam_bvalid),
        .s_axi_bready (wr_in_flight && (wr_sel == 2'b01) && s_axi_bready),
        .s_axi_araddr (rd_ar_addr_r[7:0]),
        .s_axi_arvalid(sub_rd_gam_arvalid),
        .s_axi_arready(gam_arready),
        .s_axi_rdata  (gam_rdata),
        .s_axi_rresp  (gam_rresp),
        .s_axi_rvalid (gam_rvalid),
        .s_axi_rready (rd_in_flight && (rd_sel == 2'b01) && s_axi_rready),
        .in_valid     (ascal_valid),
        .in_r         (ascal_r),
        .in_g         (ascal_g),
        .in_b         (ascal_b),
        .out_valid    (),
        .out_r        (gam_r),
        .out_g        (gam_g),
        .out_b        (gam_b)
    );

    reg [11:0] dp_hcnt_d   [0:8];
    reg [10:0] dp_vcnt_d   [0:8];
    reg        dp_h_last_d [0:8];
    reg        dp_v_last_d [0:8];
    integer di;
    always @(posedge clk_dp) begin
        if (rst_dp) begin
            for (di = 0; di < 9; di = di + 1) begin
                dp_hcnt_d[di]   <= 12'd0;
                dp_vcnt_d[di]   <= 11'd0;
                dp_h_last_d[di] <= 1'b0;
                dp_v_last_d[di] <= 1'b0;
            end
        end else begin
            dp_hcnt_d[0]   <= hcnt;
            dp_vcnt_d[0]   <= vcnt;
            dp_h_last_d[0] <= h_last;
            dp_v_last_d[0] <= v_last;
            for (di = 1; di < 9; di = di + 1) begin
                dp_hcnt_d[di]   <= dp_hcnt_d[di-1];
                dp_vcnt_d[di]   <= dp_vcnt_d[di-1];
                dp_h_last_d[di] <= dp_h_last_d[di-1];
                dp_v_last_d[di] <= dp_v_last_d[di-1];
            end
        end
    end

    (* ASYNC_REG = "TRUE" *) reg [7:0] crt_ctrl_dp_s0, crt_ctrl_dp_s1;
    always @(posedge clk_dp) begin
        if (rst_dp) begin crt_ctrl_dp_s0 <= 8'd0; crt_ctrl_dp_s1 <= 8'd0; end
        else        begin crt_ctrl_dp_s0 <= crt_ctrl_reg; crt_ctrl_dp_s1 <= crt_ctrl_dp_s0; end
    end

    reg gam_in_vp;
    reg [1:0] x_mod3_cnt, y_sub_cnt;
    always @(posedge clk_dp) begin
        if (rst_dp) begin
            gam_in_vp <= 1'b0; x_mod3_cnt <= 2'd0; y_sub_cnt <= 2'd0;
        end else begin
            gam_in_vp <= ascal_in_vp;
            if (dp_h_last_d[7]) begin
                x_mod3_cnt <= 2'd0;
                y_sub_cnt  <= (y_sub_cnt == 2'd2) ? 2'd0 : (y_sub_cnt + 2'd1);
            end else begin
                x_mod3_cnt <= (x_mod3_cnt == 2'd2) ? 2'd0 : (x_mod3_cnt + 2'd1);
            end
            if (dp_v_last_d[7]) y_sub_cnt <= 2'd0;
        end
    end

    wire [7:0] crt_r, crt_g, crt_b, dp_r, dp_g, dp_b;
    kv260_crt_filter u_crt_filter (
        .clk_dp  (clk_dp),
        .rst_dp  (rst_dp),
        .crt_ctrl(crt_ctrl_dp_s1),
        .active  (gam_in_vp),
        .x_mod3  (x_mod3_cnt),
        .y_sub   (y_sub_cnt),
        .vcnt_low(dp_vcnt_d[8][1:0]),
        .in_r    (gam_r),
        .in_g    (gam_g),
        .in_b    (gam_b),
        .out_r   (crt_r),
        .out_g   (crt_g),
        .out_b   (crt_b)
    );

    kv260_osd_overlay u_osd_overlay (
        .clk_sys    (clk_plat),
        .rst_sys    (rst_plat),
        .osd_wr_en  (osd_wr_en_reg),
        .osd_wr_addr(osd_wr_addr_reg),
        .osd_wr_data(osd_wr_data_reg),
        .osd_ctrl   (osd_ctrl_reg),
        .clk_dp     (clk_dp),
        .rst_dp     (rst_dp),
        .hcnt       (dp_hcnt_d[6]),
        .vcnt       (dp_vcnt_d[6]),
        .h_last     (dp_h_last_d[6]),
        .v_last     (dp_v_last_d[6]),
        .in_r       (crt_r),
        .in_g       (crt_g),
        .in_b       (crt_b),
        .out_r      (dp_r),
        .out_g      (dp_g),
        .out_b      (dp_b)
    );

    reg [7:0] vid_r, vid_g, vid_b;
    always @(posedge clk_dp) begin
        if (rst_dp) begin
            vid_r <= 8'd0; vid_g <= 8'd0; vid_b <= 8'd0;
            dp_live_video_in_hsync <= 1'b0;
            dp_live_video_in_vsync <= 1'b0;
            dp_live_video_in_de    <= 1'b0;
        end else begin
            vid_r <= de_d[8] ? dp_r : 8'd0;
            vid_g <= de_d[8] ? dp_g : 8'd0;
            vid_b <= de_d[8] ? dp_b : 8'd0;
            dp_live_video_in_hsync <= hs_d[8];
            dp_live_video_in_vsync <= vs_d[8];
            dp_live_video_in_de    <= de_d[8];
        end
    end
    assign dp_live_video_in_pixel1 = {vid_r, 4'b0, vid_g, 4'b0, vid_b, 4'b0};

    // =========================================================================
    // 9. Audio Pipeline: emu AUDIO_L/R -> LPF -> 2048-frame PCM FIFO + DP Live Audio
    // =========================================================================
    wire pcm_fifo_pop = sub_rd_sys_arvalid && sys_arready && (rd_ar_addr_r[7:0] == 8'h28);

    reg [6:0] aud_tone_cnt;
    always @(posedge clk_plat) begin
        if (rst_plat) aud_tone_cnt <= 7'd0;
        else if (aud_sample_en)
            aud_tone_cnt <= (aud_tone_cnt == 7'd95) ? 7'd0 : (aud_tone_cnt + 7'd1);
    end
    wire signed [15:0] tone_l = (aud_tone_cnt < 7'd24 || (aud_tone_cnt >= 7'd48 && aud_tone_cnt < 7'd72)) ? 16'sd8192 : -16'sd8192;
    wire signed [15:0] tone_r = (aud_tone_cnt < 7'd48) ? 16'sd8192 : -16'sd8192;

    (* ASYNC_REG = "TRUE" *) reg signed [15:0] core_aud_l_s0, core_aud_l_s1;
    (* ASYNC_REG = "TRUE" *) reg signed [15:0] core_aud_r_s0, core_aud_r_s1;
    always @(posedge clk_plat) begin
        core_aud_l_s0 <= core_audio_l; core_aud_l_s1 <= core_aud_l_s0;
        core_aud_r_s0 <= core_audio_r; core_aud_r_s1 <= core_aud_r_s0;
    end

    wire signed [15:0] lpf_in_l = aud_test_tone_reg ? tone_l : core_aud_l_s1;
    wire signed [15:0] lpf_in_r = aud_test_tone_reg ? tone_r : core_aud_r_s1;
    wire               aud_out_valid;
    wire signed [15:0] aud_out_l, aud_out_r;

    kv260_audio_lpf u_audio_lpf (
        .clk      (clk_plat),
        .rst      (rst_plat),
        .sample_en(aud_sample_en),
        .in_l     (lpf_in_l),
        .in_r     (lpf_in_r),
        .lpf_mode (aud_lpf_mode_reg),
        .vol_l    (aud_vol_l_reg),
        .vol_r    (aud_vol_r_reg),
        .mono_mix (aud_mono_reg),
        .mute     (aud_mute_reg),
        .out_valid(aud_out_valid),
        .out_l    (aud_out_l),
        .out_r    (aud_out_r)
    );

    (* ram_style = "ultra" *) reg [31:0] pcm_mem [0:2047];
    reg [10:0] pcm_wr_ptr, pcm_rd_ptr;
    wire [10:0] pcm_rd_next = pcm_rd_ptr + 11'd1;
    wire        pcm_do_pop  = pcm_fifo_pop && !pcm_fifo_empty;
    wire        pcm_do_wr   = aud_out_valid && (!pcm_fifo_full || pcm_do_pop);
    wire [31:0] pcm_wr_word = {aud_out_r, aud_out_l};
    wire [15:0] abs_l = aud_out_l[15] ? (~aud_out_l + 16'd1) : aud_out_l;
    wire [15:0] abs_r = aud_out_r[15] ? (~aud_out_r + 16'd1) : aud_out_r;

    always @(posedge clk_plat) begin
        if (rst_plat || pcm_fifo_clr_reg) begin
            pcm_wr_ptr <= 11'd0; pcm_rd_ptr <= 11'd0;
            pcm_fifo_cnt <= 12'd0; pcm_fifo_ovf <= 8'd0; pcm_fifo_dout <= 32'd0;
        end else begin
            if (aud_out_valid && pcm_fifo_full && !pcm_do_pop && pcm_fifo_ovf != 8'hFF)
                pcm_fifo_ovf <= pcm_fifo_ovf + 8'd1;
            if (pcm_do_wr) begin
                pcm_mem[pcm_wr_ptr] <= pcm_wr_word;
                pcm_wr_ptr <= pcm_wr_ptr + 11'd1;
            end
            if (pcm_do_pop) pcm_rd_ptr <= pcm_rd_next;
            case ({pcm_do_wr, pcm_do_pop})
                2'b10: pcm_fifo_cnt <= pcm_fifo_cnt + 12'd1;
                2'b01: pcm_fifo_cnt <= pcm_fifo_cnt - 12'd1;
                default: ;
            endcase
            if (pcm_fifo_empty && pcm_do_wr) pcm_fifo_dout <= pcm_wr_word;
            else if (pcm_do_pop) begin
                if (pcm_fifo_cnt == 12'd1 && pcm_do_wr) pcm_fifo_dout <= pcm_wr_word;
                else if (pcm_fifo_cnt > 12'd1)          pcm_fifo_dout <= pcm_mem[pcm_rd_next];
                else                                    pcm_fifo_dout <= 32'd0;
            end
        end
    end

    always @(posedge clk_plat) begin
        if (rst_plat || aud_peak_clr_reg) begin aud_peak_l <= 16'd0; aud_peak_r <= 16'd0; end
        else if (aud_out_valid) begin
            if (abs_l > aud_peak_l) aud_peak_l <= abs_l;
            if (abs_r > aud_peak_r) aud_peak_r <= abs_r;
        end
    end

    // IEC 60958 / AES3 DisplayPort Live Audio Packetizer (24.576 MHz)
    reg signed [15:0] hold_l, hold_r;
    reg               aud_tgl;
    always @(posedge clk_plat) begin
        if (rst_plat) begin hold_l <= 16'sd0; hold_r <= 16'sd0; aud_tgl <= 1'b0; end
        else if (aud_out_valid) begin hold_l <= aud_out_l; hold_r <= aud_out_r; aud_tgl <= ~aud_tgl; end
    end

    (* ASYNC_REG = "TRUE" *) reg [2:0] tgl_a;
    reg [8:0] aud_dly;
    reg       aud_dly_run;
    always @(posedge clk_aud) begin
        if (rst_plat) begin tgl_a <= 3'd0; aud_dly <= 9'd0; aud_dly_run <= 1'b0; end
        else begin
            tgl_a <= {tgl_a[1:0], aud_tgl};
            if (tgl_a[2] ^ tgl_a[1]) begin aud_dly <= 9'd0; aud_dly_run <= 1'b1; end
            else if (aud_dly_run)    aud_dly <= aud_dly + 9'd1;
        end
    end
    wire aud_sample_stb = aud_dly_run && (aud_dly == 9'd250);

    reg signed [15:0] a_l, a_r;
    reg               a_new;
    always @(posedge clk_aud) begin
        if (rst_plat) begin a_l <= 16'sd0; a_r <= 16'sd0; a_new <= 1'b0; end
        else begin
            a_new <= aud_sample_stb;
            if (aud_sample_stb) begin a_l <= hold_l; a_r <= hold_r; end
        end
    end

    localparam [3:0] PRE_B = 4'b0001, PRE_M = 4'b0010, PRE_W = 4'b0011;
    function automatic [31:0] iec_subframe(input [3:0] pre, input signed [15:0] s, input c);
        reg [31:0] w;
        begin
            w = {1'b0, c, 1'b0, 1'b0, s, 8'd0, pre};
            w[31] = ^w[30:4];
            iec_subframe = w;
        end
    endfunction

    reg [7:0] aud_frm;
    reg       aud_chan, aud_started;
    wire      cs_bit = (aud_frm == 8'd25);
    wire [7:0] next_frm = (aud_frm == 8'd191) ? 8'd0 : (aud_frm + 8'd1);

    always @(posedge clk_aud) begin
        if (rst_plat) begin
            aud_frm <= 8'd0; aud_chan <= 1'b0; aud_started <= 1'b0;
            dp_s_axis_audio_tvalid <= 1'b0; dp_s_axis_audio_tid <= 1'b0; dp_s_axis_audio_tdata <= 32'd0;
        end else begin
            if (!aud_started && a_new) begin
                aud_started            <= 1'b1;
                dp_s_axis_audio_tvalid <= 1'b1;
                dp_s_axis_audio_tid    <= 1'b0;
                dp_s_axis_audio_tdata  <= iec_subframe(PRE_B, a_l, 1'b0);
                aud_chan               <= 1'b0;
            end else if (aud_started && dp_s_axis_audio_tready) begin
                if (!aud_chan) begin
                    aud_chan              <= 1'b1;
                    dp_s_axis_audio_tid   <= 1'b1;
                    dp_s_axis_audio_tdata <= iec_subframe(PRE_W, a_r, cs_bit);
                end else begin
                    aud_chan              <= 1'b0;
                    aud_frm               <= next_frm;
                    dp_s_axis_audio_tid   <= 1'b0;
                    dp_s_axis_audio_tdata <= iec_subframe((next_frm == 8'd0) ? PRE_B : PRE_M, a_l, (next_frm == 8'd25));
                end
            end
        end
    end

endmodule

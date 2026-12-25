// kv260_gamma_lut.sv - Reusable 256x8-bit per-channel RGB Gamma LUT with AXI4-Lite loader
// Loadable from standard MiSTer /media/fat/gamma/*.txt tables; 1-cycle pipelined video path.
// Dual-clock: AXI4-Lite slave & LUT writes in s_axi_clk domain; video lookup in clk (clk_dp) domain.
// Register map (8-bit byte offset):
//   0x00 CTRL      : bit 0 = gamma_en (0 = identity bypass, 1 = LUT active)
//   0x04 LUT_INDEX : [7:0] entry index (0..255), [9:8] ch (0=R,1=G,2=B,3=ALL), [10] auto_inc
//   0x08 LUT_DATA  : W [7:0] -> selected channel(s)[idx] (inc idx if auto_inc); R -> {8'h0,B,G,R}
//   0x0C STATUS    : {24'h47414D, 7'h0, gamma_en} ("GAM")
`timescale 1ns/1ps

module kv260_gamma_lut (
    // AXI4-Lite clock/reset domain (clk_sys)
    input  wire        s_axi_clk,
    input  wire        s_axi_rst,

    // Video pixel clock/reset domain (clk_dp)
    input  wire        clk,
    input  wire        rst,

    // AXI4-Lite Slave interface (8-bit byte address, ARM AMBA A3.3.1 compliant, s_axi_clk domain)
    input  wire [7:0]  s_axi_awaddr,
    input  wire        s_axi_awvalid,
    output reg         s_axi_awready,
    input  wire [31:0] s_axi_wdata,
    input  wire [3:0]  s_axi_wstrb,
    input  wire        s_axi_wvalid,
    output reg         s_axi_wready,
    output wire [1:0]  s_axi_bresp,
    output reg         s_axi_bvalid,
    input  wire        s_axi_bready,

    input  wire [7:0]  s_axi_araddr,
    input  wire        s_axi_arvalid,
    output wire        s_axi_arready,
    output reg  [31:0] s_axi_rdata,
    output wire [1:0]  s_axi_rresp,
    output reg         s_axi_rvalid,
    input  wire        s_axi_rready,

    // 1-cycle pipelined RGB888 video stream (clk domain)
    input  wire        in_valid,
    input  wire [7:0]  in_r,
    input  wire [7:0]  in_g,
    input  wire [7:0]  in_b,

    output reg         out_valid,
    output reg  [7:0]  out_r,
    output reg  [7:0]  out_g,
    output reg  [7:0]  out_b
);

    assign s_axi_bresp   = 2'b00;
    assign s_axi_rresp   = 2'b00;
    assign s_axi_arready = !s_axi_rvalid;

    // 256x8 per-channel SDP LUTRAM (s_axi_clk write, clk video read)
    (* ram_style = "distributed" *) reg [7:0] r_lut [0:255];
    (* ram_style = "distributed" *) reg [7:0] g_lut [0:255];
    (* ram_style = "distributed" *) reg [7:0] b_lut [0:255];

    // Shadow readback LUTRAM (s_axi_clk write & s_axi_clk read -> clean 1W1R SDP per domain)
    (* ram_style = "distributed" *) reg [7:0] r_lut_rb [0:255];
    (* ram_style = "distributed" *) reg [7:0] g_lut_rb [0:255];
    (* ram_style = "distributed" *) reg [7:0] b_lut_rb [0:255];

    integer init_i;
    initial begin
        for (init_i = 0; init_i < 256; init_i = init_i + 1) begin
            r_lut[init_i]    = init_i[7:0];
            g_lut[init_i]    = init_i[7:0];
            b_lut[init_i]    = init_i[7:0];
            r_lut_rb[init_i] = init_i[7:0];
            g_lut_rb[init_i] = init_i[7:0];
            b_lut_rb[init_i] = init_i[7:0];
        end
    end

    reg       gamma_en;
    reg [7:0] lut_idx;
    reg [1:0] lut_ch;
    reg       lut_auto_inc;

    // AXI-Lite write channel latches (s_axi_clk domain)
    reg        aw_latched;
    reg [1:0]  aw_addr_r;
    reg        w_latched;
    reg [10:0] w_data_r;
    reg [1:0]  w_strb_r;
    wire _unused_ok = &{1'b0, s_axi_awaddr[7:4], s_axi_awaddr[1:0], s_axi_araddr[7:4], s_axi_araddr[1:0], s_axi_wdata[31:11], s_axi_wstrb[3:2]};

    wire do_write = aw_latched && w_latched && !s_axi_bvalid;
    wire do_read  = s_axi_arvalid && s_axi_arready;

    always @(posedge s_axi_clk) begin
        if (s_axi_rst) begin
            gamma_en      <= 1'b0;
            lut_idx       <= 8'd0;
            lut_ch        <= 2'd3;
            lut_auto_inc  <= 1'b1;

            s_axi_awready <= 1'b0;
            s_axi_wready  <= 1'b0;
            s_axi_bvalid  <= 1'b0;
            aw_latched    <= 1'b0;
            aw_addr_r     <= 2'd0;
            w_latched     <= 1'b0;
            w_data_r      <= 11'd0;
            w_strb_r      <= 2'd0;

            s_axi_rvalid  <= 1'b0;
            s_axi_rdata   <= 32'd0;
        end else begin
            // Write address handshake
            if (!aw_latched && s_axi_awvalid && !s_axi_awready) begin
                s_axi_awready <= 1'b1;
                aw_latched    <= 1'b1;
                aw_addr_r     <= s_axi_awaddr[3:2];
            end else begin
                s_axi_awready <= 1'b0;
            end

            // Write data handshake
            if (!w_latched && s_axi_wvalid && !s_axi_wready) begin
                s_axi_wready <= 1'b1;
                w_latched    <= 1'b1;
                w_data_r     <= s_axi_wdata[10:0];
                w_strb_r     <= s_axi_wstrb[1:0];
            end else begin
                s_axi_wready <= 1'b0;
            end

            // Complete write
            if (do_write) begin
                aw_latched   <= 1'b0;
                w_latched    <= 1'b0;
                s_axi_bvalid <= 1'b1;

                case (aw_addr_r)
                    2'd0: begin // 0x00 CTRL
                        if (w_strb_r[0]) gamma_en <= w_data_r[0];
                    end
                    2'd1: begin // 0x04 LUT_INDEX
                        if (w_strb_r[0]) lut_idx <= w_data_r[7:0];
                        if (w_strb_r[1]) begin
                            lut_ch       <= w_data_r[9:8];
                            lut_auto_inc <= w_data_r[10];
                        end
                    end
                    2'd2: begin // 0x08 LUT_DATA
                        if (w_strb_r[0]) begin
                            if (lut_ch == 2'd0 || lut_ch == 2'd3) begin
                                r_lut[lut_idx]    <= w_data_r[7:0];
                                r_lut_rb[lut_idx] <= w_data_r[7:0];
                            end
                            if (lut_ch == 2'd1 || lut_ch == 2'd3) begin
                                g_lut[lut_idx]    <= w_data_r[7:0];
                                g_lut_rb[lut_idx] <= w_data_r[7:0];
                            end
                            if (lut_ch == 2'd2 || lut_ch == 2'd3) begin
                                b_lut[lut_idx]    <= w_data_r[7:0];
                                b_lut_rb[lut_idx] <= w_data_r[7:0];
                            end
                            if (lut_auto_inc) lut_idx <= lut_idx + 8'd1;
                        end
                    end
                    default: begin end
                endcase
            end else if (s_axi_bvalid && s_axi_bready) begin
                s_axi_bvalid <= 1'b0;
            end

            // Read channel (strict A3.3.1: fires only on arvalid && arready)
            if (do_read) begin
                s_axi_rvalid <= 1'b1;
                case (s_axi_araddr[3:2])
                    2'd0: s_axi_rdata <= {31'd0, gamma_en};
                    2'd1: s_axi_rdata <= {21'd0, lut_auto_inc, lut_ch, lut_idx};
                    2'd2: s_axi_rdata <= {8'd0, b_lut_rb[lut_idx], g_lut_rb[lut_idx], r_lut_rb[lut_idx]};
                    2'd3: s_axi_rdata <= {24'h47414D, 7'd0, gamma_en};
                endcase
            end else if (s_axi_rvalid && s_axi_rready) begin
                s_axi_rvalid <= 1'b0;
            end
        end
    end

    // 2-FF CDC for gamma_en into pixel clock domain
    (* ASYNC_REG = "TRUE" *) reg [1:0] gamma_en_sync;
    always @(posedge clk) begin
        if (rst)
            gamma_en_sync <= 2'b00;
        else
            gamma_en_sync <= {gamma_en_sync[0], gamma_en};
    end
    wire gamma_en_pix = gamma_en_sync[1];

    // 1-cycle pipelined video path (clk domain)
    always @(posedge clk) begin
        if (rst) begin
            out_valid <= 1'b0;
            out_r     <= 8'd0;
            out_g     <= 8'd0;
            out_b     <= 8'd0;
        end else begin
            out_valid <= in_valid;
            if (gamma_en_pix) begin
                out_r <= r_lut[in_r];
                out_g <= g_lut[in_g];
                out_b <= b_lut[in_b];
            end else begin
                out_r <= in_r;
                out_g <= in_g;
                out_b <= in_b;
            end
        end
    end

endmodule

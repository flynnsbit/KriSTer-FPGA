`timescale 1ns/1ps
// KV260 drop-in hps_io shim for MiSTer_DVD v0.12.0 (BLKSZ=4 -> 2048-byte DVD ISO sectors).
// Communicates with kv260_dvd_bd_top over HPS_BUS[48:0] using a zero-tristate,
// CDC-safe 2-FF toggle handshake (split single-driver bits: [31:0] M->S, [48:32] S->M).

module hps_io #(
    parameter        CONF_STR      = "",
    parameter        CONF_STR_BRAM = 0,
    parameter        PS2DIV        = 0,
    parameter        WIDE          = 0,
    parameter        VDNUM         = 1,
    parameter        BLKSZ         = 2,
    parameter        PS2WE         = 0,
    parameter        STRLEN        = 1,
    parameter        F12KEYMOD     = 0
) (
    input  wire        clk_sys,
    inout  wire [48:0] HPS_BUS,

    output reg  [31:0] joystick_0 = 32'd0,
    output reg  [31:0] joystick_1 = 32'd0,
    output reg  [31:0] joystick_2 = 32'd0,
    output reg  [31:0] joystick_3 = 32'd0,
    output reg  [31:0] joystick_4 = 32'd0,
    output reg  [31:0] joystick_5 = 32'd0,

    output reg  [15:0] joystick_l_analog_0 = 16'd0,
    output reg  [15:0] joystick_l_analog_1 = 16'd0,
    output reg  [15:0] joystick_l_analog_2 = 16'd0,
    output reg  [15:0] joystick_l_analog_3 = 16'd0,
    output reg  [15:0] joystick_l_analog_4 = 16'd0,
    output reg  [15:0] joystick_l_analog_5 = 16'd0,

    output reg  [15:0] joystick_r_analog_0 = 16'd0,
    output reg  [15:0] joystick_r_analog_1 = 16'd0,
    output reg  [15:0] joystick_r_analog_2 = 16'd0,
    output reg  [15:0] joystick_r_analog_3 = 16'd0,
    output reg  [15:0] joystick_r_analog_4 = 16'd0,
    output reg  [15:0] joystick_r_analog_5 = 16'd0,

    input  wire [15:0] joystick_0_rumble,
    input  wire [15:0] joystick_1_rumble,
    input  wire [15:0] joystick_2_rumble,
    input  wire [15:0] joystick_3_rumble,
    input  wire [15:0] joystick_4_rumble,
    input  wire [15:0] joystick_5_rumble,

    output reg   [7:0] paddle_0 = 8'd0,
    output reg   [7:0] paddle_1 = 8'd0,
    output reg   [7:0] paddle_2 = 8'd0,
    output reg   [7:0] paddle_3 = 8'd0,
    output reg   [7:0] paddle_4 = 8'd0,
    output reg   [7:0] paddle_5 = 8'd0,

    output reg   [8:0] spinner_0 = 9'd0,
    output reg   [8:0] spinner_1 = 9'd0,
    output reg   [8:0] spinner_2 = 9'd0,
    output reg   [8:0] spinner_3 = 9'd0,
    output reg   [8:0] spinner_4 = 9'd0,
    output reg   [8:0] spinner_5 = 9'd0,

    output wire        ps2_kbd_clk_out,
    output wire        ps2_kbd_data_out,
    input  wire        ps2_kbd_clk_in,
    input  wire        ps2_kbd_data_in,
    input  wire  [2:0] ps2_kbd_led_status,
    input  wire  [2:0] ps2_kbd_led_use,

    output wire        ps2_mouse_clk_out,
    output wire        ps2_mouse_data_out,
    input  wire        ps2_mouse_clk_in,
    input  wire        ps2_mouse_data_in,

    output reg  [10:0] ps2_key = 11'd0,
    output reg  [24:0] ps2_mouse = 25'd0,
    output reg  [15:0] ps2_mouse_ext = 16'd0,

    output reg   [1:0] buttons = 2'd0,
    output wire        forced_scandoubler,
    output wire        direct_video,

    // DVD-FORK MiSTer.ini video / HDMI bitstream flags
    output wire        ini_vga_scaler,
    output wire        ini_csync,
    output wire        ini_ypbpr,
    output wire        ini_sog,
    output wire        ini_hdmi_bs_ok,
    output wire        ini_hdmi_no_dts,
    output reg         cfg_seen = 1'b1,
    output reg         cfg_wr   = 1'b0,

    output wire [21:0] gamma_bus,

    output reg [127:0] status = 128'd0,
    input  wire [15:0] status_menumask,
    input  wire        status_set,
    input  wire [31:0] status_in,
    input  wire        info_req,
    input  wire  [7:0] info,

    // Virtual SD / DVD ISO block interface (BLKSZ=4 -> 2048-byte sectors)
    input  wire [31:0] sd_lba[VDNUM],
    input  wire  [5:0] sd_blk_cnt[VDNUM],
    input  wire [VDNUM-1:0] sd_rd,
    input  wire [VDNUM-1:0] sd_wr,
    output reg  [VDNUM-1:0] sd_ack = {VDNUM{1'b0}},

    output reg  [13:0] sd_buff_addr = 14'd0,
    output reg   [7:0] sd_buff_dout = 8'd0,
    input  wire  [7:0] sd_buff_din[VDNUM],
    output reg         sd_buff_wr = 1'b0,

    output reg  [VDNUM-1:0] img_mounted = {VDNUM{1'b0}},
    output reg         img_readonly = 1'b1,
    output reg  [63:0] img_size = 64'd0,

    // IOCTL file download interface
    output reg         ioctl_download = 1'b0,
    output reg   [7:0] ioctl_index = 8'd0,
    output reg         ioctl_wr = 1'b0,
    output reg  [26:0] ioctl_addr = 27'd0,
    output reg  [15:0] ioctl_dout = 16'd0,
    output reg         ioctl_upload = 1'b0,
    output reg   [7:0] ioctl_upload_index = 8'd0,
    input  wire  [7:0] ioctl_din,
    output reg         ioctl_rd = 1'b0,
    output reg  [31:0] ioctl_file_ext = 32'd0,
    input  wire        ioctl_wait,

    // RTC & Unix timestamp
    output reg  [64:0] RTC = 65'd0,
    output reg  [32:0] TIMESTAMP = 33'd0,

    // Telemetry EXT_BUS (unused on KV260 MMIO path; tie control inputs low)
    inout  wire [35:0] EXT_BUS
);

    // Static defaults for digital 1080p60 HDMI KV260 output
    assign ps2_kbd_clk_out    = 1'b1;
    assign ps2_kbd_data_out   = 1'b1;
    assign ps2_mouse_clk_out  = 1'b1;
    assign ps2_mouse_data_out = 1'b1;
    assign forced_scandoubler = 1'b0;
    assign direct_video       = 1'b0;
    assign ini_vga_scaler     = 1'b0;
    assign ini_csync          = 1'b0;
    assign ini_ypbpr          = 1'b0;
    assign ini_sog            = 1'b0;
    assign ini_hdmi_bs_ok     = 1'b0;
    assign ini_hdmi_no_dts    = 1'b0;
    assign gamma_bus          = 22'd0;

    // EXT_BUS master control lines (bits 35:16 driven by hps_io, bits 15:0 & 32 by core)
    assign EXT_BUS[35:33] = 3'b000;
    assign EXT_BUS[31:16] = 16'd0;

    // =========================================================================
    // HPS_BUS[48:0] Zero-Tristate Split-Bit CDC Register Tunnel
    //   HPS_BUS[15:0]  : tx_data[15:0]  (input)
    //   HPS_BUS[27:16] : tx_addr[11:0]  (input)
    //   HPS_BUS[28]    : tx_wr          (input)
    //   HPS_BUS[29]    : tx_hi          (input)
    //   HPS_BUS[30]    : tx_req_tog     (input)
    //   HPS_BUS[31]    : tx_rst         (input)
    //   HPS_BUS[47:32] : rx_rdata[15:0] (output)
    //   HPS_BUS[48]    : rx_ack_tog     (output)
    // =========================================================================
    wire [15:0] tx_data    = HPS_BUS[15:0];
    wire [11:0] tx_addr    = HPS_BUS[27:16];
    wire        tx_wr      = HPS_BUS[28];
    wire        tx_hi      = HPS_BUS[29];
    wire        tx_req_tog = HPS_BUS[30];
    wire        tx_rst_raw = HPS_BUS[31];

    reg  [15:0] rx_rdata   = 16'd0;
    reg         rx_ack_tog = 1'b0;
    assign HPS_BUS[47:32]  = rx_rdata;
    assign HPS_BUS[48]     = rx_ack_tog;

    (* ASYNC_REG = "TRUE" *) reg [2:0] req_sync = 3'd0;
    (* ASYNC_REG = "TRUE" *) reg [1:0] rst_sync = 2'b11;
    wire rst_s = rst_sync[1];

    always @(posedge clk_sys) begin
        rst_sync <= {rst_sync[0], tx_rst_raw};
        if (rst_s)
            req_sync <= 3'd0;
        else
            req_sync <= {req_sync[1:0], tx_req_tog};
    end

    wire req_fire = (req_sync[2] != req_sync[1]);

    // =========================================================================
    // 2048-byte DVD Sector BRAM (512 x 32-bit words -> 1x RAMB18E2, no reset loop)
    // =========================================================================
    (* ram_style = "block" *) reg [31:0] sec_ram [0:511];
    reg  [8:0] sec_wr_ptr = 9'd0;

    // Sector stream-out FSM (reads 512 x 32-bit words -> 2048 bytes to dvd_iso_reader)
    localparam [1:0] SS_IDLE  = 2'd0;
    localparam [1:0] SS_FETCH = 2'd1;
    localparam [1:0] SS_EMIT  = 2'd2;
    localparam [1:0] SS_DONE  = 2'd3;

    reg  [1:0] ss_state   = SS_IDLE;
    reg  [8:0] ss_word    = 9'd0;
    reg  [1:0] ss_byte    = 2'd0;
    reg [31:0] ss_word_q  = 32'd0;
    reg [31:0] sec_rd_q   = 32'd0;
    reg        ss_start   = 1'b0;

    // Synchronous BRAM read port
    always @(posedge clk_sys) begin
        sec_rd_q <= sec_ram[ss_word];
    end

    // Write assembly & read shadow
    reg [15:0] wr_lo_lat = 16'd0;
    reg [31:0] rd_word_lat = 32'd0;
    wire [31:0] wr_full = {tx_data, wr_lo_lat};

    // Combinational read mux for 32-bit registers
    reg [31:0] reg_rd_val;
    always @(*) begin
        case (tx_addr[9:2])
            8'h00: reg_rd_val = status[31:0];
            8'h01: reg_rd_val = status[63:32];
            8'h02: reg_rd_val = joystick_0;
            8'h06: reg_rd_val = {21'd0, ps2_key};
            8'h0B: reg_rd_val = {4'd0, ioctl_addr, ioctl_wait};
            8'h11: reg_rd_val = img_size[31:0];
            8'h12: reg_rd_val = img_size[63:32];
            8'h14: reg_rd_val = sd_lba[0];
            8'h18: reg_rd_val = {status_menumask, 4'd0, ss_word, 1'b0, (ss_state != SS_IDLE), sd_rd[0]};
            8'h1E: reg_rd_val = TIMESTAMP[31:0];
            8'h1F: reg_rd_val = {31'd0, TIMESTAMP[32]};
            8'h25: reg_rd_val = status[95:64];
            8'h26: reg_rd_val = status[127:96];
            8'h27: reg_rd_val = 32'h4456_4432; // "DVD2"
            default: reg_rd_val = 32'd0;
        endcase
    end

    // Main register + sector streaming state machine (clk_sys = 27 MHz)
    always @(posedge clk_sys) begin
        if (rst_s) begin
            rx_rdata       <= 16'd0;
            rx_ack_tog     <= 1'b0;
            wr_lo_lat      <= 16'd0;
            rd_word_lat    <= 32'd0;
            status         <= 128'd0;
            joystick_0     <= 32'd0;
            ps2_key        <= 11'd0;
            buttons        <= 2'd0;
            ioctl_download <= 1'b0;
            ioctl_index    <= 8'd0;
            ioctl_wr       <= 1'b0;
            ioctl_addr     <= 27'd0;
            ioctl_dout     <= 16'd0;
            img_mounted    <= {VDNUM{1'b0}};
            img_readonly   <= 1'b1;
            img_size       <= 64'd0;
            TIMESTAMP      <= 33'd0;
            sec_wr_ptr     <= 9'd0;
            ss_state       <= SS_IDLE;
            ss_word        <= 9'd0;
            ss_byte        <= 2'd0;
            ss_word_q      <= 32'd0;
            ss_start       <= 1'b0;
            sd_ack         <= {VDNUM{1'b0}};
            sd_buff_addr   <= 14'd0;
            sd_buff_dout   <= 8'd0;
            sd_buff_wr     <= 1'b0;
            cfg_seen       <= 1'b1;
            cfg_wr         <= 1'b0;
        end else begin
            ioctl_wr    <= 1'b0;
            img_mounted <= {VDNUM{1'b0}};
            ss_start    <= 1'b0;
            sd_buff_wr  <= 1'b0;
            cfg_wr      <= 1'b0;

            // Handle HPS_BUS tunnel half-word transaction
            if (req_fire) begin
                rx_ack_tog <= req_sync[1];
                if (tx_wr) begin
                    if (!tx_hi) begin
                        wr_lo_lat <= tx_data;
                    end else begin
                        case (tx_addr[9:2])
                            8'h00: status[31:0]   <= wr_full;
                            8'h01: status[63:32]  <= wr_full;
                            8'h02: joystick_0     <= wr_full;
                            8'h06: ps2_key        <= wr_full[31] ? {~ps2_key[10], wr_full[9:0]} : wr_full[10:0];
                            8'h08: begin
                                ioctl_download <= wr_full[0];
                                ioctl_index    <= wr_full[15:8];
                                if (wr_full[31]) ioctl_addr <= 27'd0;
                            end
                            8'h0A: begin
                                ioctl_dout <= wr_full[15:0];
                                ioctl_wr   <= 1'b1;
                                ioctl_addr <= ioctl_addr + (WIDE ? 27'd2 : 27'd1);
                            end
                            8'h10: begin
                                img_mounted[0] <= wr_full[0];
                                img_readonly   <= wr_full[1];
                            end
                            8'h11: img_size[31:0]  <= wr_full;
                            8'h12: img_size[63:32] <= wr_full;
                            8'h19: begin
                                if (wr_full[0] && ss_state == SS_IDLE) ss_start <= 1'b1;
                                if (wr_full[1]) sec_wr_ptr <= 9'd0;
                                buttons <= wr_full[3:2];
                            end
                            8'h1A: begin
                                sec_ram[sec_wr_ptr] <= wr_full;
                                sec_wr_ptr <= sec_wr_ptr + 9'd1;
                            end
                            8'h1E: TIMESTAMP[31:0] <= wr_full;
                            8'h1F: TIMESTAMP[32]   <= wr_full[0];
                            8'h25: status[95:64]   <= wr_full;
                            8'h26: status[127:96]  <= wr_full;
                            default: ;
                        endcase
                    end
                end else begin
                    if (!tx_hi) begin
                        rd_word_lat <= reg_rd_val;
                        rx_rdata    <= reg_rd_val[15:0];
                    end else begin
                        rx_rdata    <= rd_word_lat[31:16];
                    end
                end
            end

            // 2048-byte DVD sector stream-out FSM (matches MiSTer hps_io BLKSZ=4 contract)
            case (ss_state)
                SS_IDLE: begin
                    sd_ack <= {VDNUM{1'b0}};
                    if (ss_start) begin
                        sd_ack[0] <= 1'b1;
                        ss_word   <= 9'd0;
                        ss_byte   <= 2'd0;
                        ss_state  <= SS_FETCH;
                    end
                end
                SS_FETCH: begin
                    // Wait 1 cycle for synchronous sec_ram[ss_word] read
                    ss_word_q <= sec_rd_q;
                    ss_byte   <= 2'd0;
                    ss_state  <= SS_EMIT;
                end
                SS_EMIT: begin
                    sd_buff_addr <= {3'd0, ss_word, ss_byte};
                    sd_buff_wr   <= 1'b1;
                    case (ss_byte)
                        2'd0: sd_buff_dout <= ss_word_q[7:0];
                        2'd1: sd_buff_dout <= ss_word_q[15:8];
                        2'd2: sd_buff_dout <= ss_word_q[23:16];
                        2'd3: sd_buff_dout <= ss_word_q[31:24];
                    endcase
                    if (ss_byte == 2'd3) begin
                        if (ss_word == 9'd511) begin
                            ss_state <= SS_DONE;
                        end else begin
                            ss_word  <= ss_word + 9'd1;
                            ss_state <= SS_FETCH;
                        end
                    end else begin
                        ss_byte <= ss_byte + 2'd1;
                    end
                end
                SS_DONE: begin
                    sd_ack[0] <= 1'b0;
                    ss_state  <= SS_IDLE;
                end
            endcase
        end
    end

endmodule

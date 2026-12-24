// Capture each cabinet's 288x224 raster, rotate 90 deg CW into a 224x288
// ping-pong framebuffer (single-clock UltraRAM in clk_dp via Gray-coded async
// pixel FIFO from clk_sys), and scan out CEA-861 1920x1080@60 with 3x nearest
// neighbour scaling onto DisplayPort live video.
module kv260_pix_afifo #(
	parameter WIDTH = 41
) (
	input                  wr_clk,
	input                  wr_rst,
	input                  wr_en,
	input      [WIDTH-1:0] wr_data,
	input                  rd_clk,
	input                  rd_rst,
	output                 rd_valid,
	output     [WIDTH-1:0] rd_data
);
	(* ram_style = "distributed" *) reg [WIDTH-1:0] mem [0:15];
	reg [4:0] wr_bin, wr_gray;
	reg [4:0] rd_bin, rd_gray;
	(* ASYNC_REG = "TRUE" *) reg [4:0] wr_gray_s1, wr_gray_s2;

	wire [4:0] wr_bin_next  = wr_bin + 5'd1;
	wire [4:0] wr_gray_next = wr_bin_next ^ {1'b0, wr_bin_next[4:1]};

	always @(posedge wr_clk) begin
		if (wr_rst) begin
			wr_bin  <= 5'd0;
			wr_gray <= 5'd0;
		end else if (wr_en) begin
			mem[wr_bin[3:0]] <= wr_data;
			wr_bin  <= wr_bin_next;
			wr_gray <= wr_gray_next;
		end
	end

	always @(posedge rd_clk) begin
		if (rd_rst) begin
			wr_gray_s1 <= 5'd0;
			wr_gray_s2 <= 5'd0;
		end else begin
			wr_gray_s1 <= wr_gray;
			wr_gray_s2 <= wr_gray_s1;
		end
	end

	wire empty = (rd_gray == wr_gray_s2);
	wire [4:0] rd_bin_next  = rd_bin + 5'd1;
	wire [4:0] rd_gray_next = rd_bin_next ^ {1'b0, rd_bin_next[4:1]};

	reg             rd_valid_r;
	reg [WIDTH-1:0] rd_data_r;

	always @(posedge rd_clk) begin
		if (rd_rst) begin
			rd_bin     <= 5'd0;
			rd_gray    <= 5'd0;
			rd_valid_r <= 1'b0;
			rd_data_r  <= {WIDTH{1'b0}};
		end else if (!empty) begin
			rd_data_r  <= mem[rd_bin[3:0]];
			rd_valid_r <= 1'b1;
			rd_bin     <= rd_bin_next;
			rd_gray    <= rd_gray_next;
		end else begin
			rd_valid_r <= 1'b0;
		end
	end

	assign rd_valid = rd_valid_r;
	assign rd_data  = rd_data_r;
endmodule

module kv260_fb_uram (
	input         clk,
	input         rst,
	input         wr_en,
	input         wr_bank,
	input  [15:0] wr_addr,
	input  [23:0] wr_data,
	input  [15:0] rd_addr,
	output [47:0] rd_data
);
	wire [5:0]  wea  = wr_en ? (wr_bank ? 6'b111000 : 6'b000111) : 6'b000000;
	wire [47:0] dina = {wr_data, wr_data};

`ifdef VERILATOR
	reg [23:0] mem0 [0:65535];
	reg [23:0] mem1 [0:65535];
	reg [47:0] d1, d2;
	always @(posedge clk) begin
		if (wr_en) begin
			if (!wr_bank) mem0[wr_addr] <= wr_data;
			else          mem1[wr_addr] <= wr_data;
		end
		d1 <= {mem1[rd_addr], mem0[rd_addr]};
		d2 <= d1;
	end
	assign rd_data = d2;
`else
	xpm_memory_sdpram #(
		.ADDR_WIDTH_A            (16),
		.ADDR_WIDTH_B            (16),
		.AUTO_SLEEP_TIME         (0),
		.BYTE_WRITE_WIDTH_A      (8),
		.CASCADE_HEIGHT          (0),
		.CLOCKING_MODE           ("common_clock"),
		.ECC_BIT_RANGE           ("7:0"),
		.ECC_MODE                ("no_ecc"),
		.ECC_TYPE                ("none"),
		.IGNORE_INIT_SYNTH       (0),
		.MEMORY_INIT_FILE        ("none"),
		.MEMORY_INIT_PARAM       ("0"),
		.MEMORY_OPTIMIZATION     ("true"),
		.MEMORY_PRIMITIVE        ("ultra"),
		.MEMORY_SIZE             (65536 * 48),
		.MESSAGE_CONTROL         (0),
		.RAM_DECOMP              ("auto"),
		.READ_DATA_WIDTH_B       (48),
		.READ_LATENCY_B          (2),
		.READ_RESET_VALUE_B      ("0"),
		.RST_MODE_A              ("SYNC"),
		.RST_MODE_B              ("SYNC"),
		.SIM_ASSERT_CHK          (0),
		.USE_EMBEDDED_CONSTRAINT (0),
		.USE_MEM_INIT            (0),
		.USE_MEM_INIT_MMI        (0),
		.WAKEUP_TIME             ("disable_sleep"),
		.WRITE_DATA_WIDTH_A      (48),
		.WRITE_MODE_B            ("read_first"),
		.WRITE_PROTECT           (1)
	) u_uram (
		.clka           (clk),
		.clkb           (clk),
		.ena            (wr_en),
		.wea            (wea),
		.addra          (wr_addr),
		.dina           (dina),
		.enb            (1'b1),
		.addrb          (rd_addr),
		.doutb          (rd_data),
		.regceb         (1'b1),
		.rstb           (rst),
		.sleep          (1'b0),
		.injectdbiterra (1'b0),
		.injectsbiterra (1'b0),
		.dbiterrb       (),
		.sbiterrb       ()
	);
`endif
endmodule

module kv260_video_out #(
	parameter NUM_CABS = 1
) (
	input             clk_sys,
	input             rst_sys,
	input             clk_dp,
	input             rst_dp,

	input      [8:0]  cab0_out_x,
	input      [7:0]  cab0_out_y,
	input             cab0_out_valid,
	input      [7:0]  cab0_red,
	input      [7:0]  cab0_green,
	input      [7:0]  cab0_blue,
	input      [8:0]  cab0_vcnt,

	input      [8:0]  cab1_out_x,
	input      [7:0]  cab1_out_y,
	input             cab1_out_valid,
	input      [7:0]  cab1_red,
	input      [7:0]  cab1_green,
	input      [7:0]  cab1_blue,
	input      [8:0]  cab1_vcnt,

	output reg [7:0]  vid_r,
	output reg [7:0]  vid_g,
	output reg [7:0]  vid_b,
	output reg        vid_hsync,
	output reg        vid_vsync,
	output reg        vid_de,

	input      [7:0]  osd_ctrl,
	input         osd_wr_en,
	input  [7:0]  crt_ctrl,
	input      [9:0]  osd_wr_addr,
	input      [15:0] osd_wr_data,

	output     [35:0] dp_live_video_in_pixel1,
	output            dp_live_video_in_hsync,
	output            dp_live_video_in_vsync,
	output            dp_live_video_in_de
);
	localparam H_ACTIVE = 1920;
	localparam H_FP     = 88;
	localparam H_SYNC   = 44;
	localparam H_BP     = 148;
	localparam H_TOTAL  = 2200;
	localparam V_ACTIVE = 1080;
	localparam V_FP     = 4;
	localparam V_SYNC   = 5;
	localparam V_BP     = 36;
	localparam V_TOTAL  = 1125;

	reg        wr_bank [0:1];
	reg [8:0]  vcnt_d  [0:1];

	wire [7:0]  ux0 = 8'd223 - cab0_out_y;
	wire [8:0]  uy0 = cab0_out_x;
	wire [15:0] wr_addr0 = {uy0[8:0], 7'd0} + {1'b0, uy0[8:0], 6'd0} + {2'b0, uy0[8:0], 5'd0} + {8'd0, ux0};
	wire        wr_en0   = cab0_out_valid && (cab0_out_x < 9'd288) && (cab0_out_y < 8'd224);

	wire [7:0]  ux1 = 8'd223 - cab1_out_y;
	wire [8:0]  uy1 = cab1_out_x;
	wire [15:0] wr_addr1 = {uy1[8:0], 7'd0} + {1'b0, uy1[8:0], 6'd0} + {2'b0, uy1[8:0], 5'd0} + {8'd0, ux1};
	wire        wr_en1   = (NUM_CABS == 2) && cab1_out_valid && (cab1_out_x < 9'd288) && (cab1_out_y < 8'd224);

	always @(posedge clk_sys) begin
		if (rst_sys) begin
			wr_bank[0] <= 1'b0;
			wr_bank[1] <= 1'b0;
			vcnt_d[0]  <= 9'd0;
			vcnt_d[1]  <= 9'd0;
		end else begin
			vcnt_d[0] <= cab0_vcnt;
			if (cab0_vcnt >= 9'd224 && vcnt_d[0] < 9'd224) begin
				wr_bank[0] <= ~wr_bank[0];
			end
			if (NUM_CABS == 2) begin
				vcnt_d[1] <= cab1_vcnt;
				if (cab1_vcnt >= 9'd224 && vcnt_d[1] < 9'd224) begin
					wr_bank[1] <= ~wr_bank[1];
				end
			end
		end
	end

	wire        f0_valid;
	wire [40:0] f0_data;
	kv260_pix_afifo #(.WIDTH(41)) u_fifo0 (
		.wr_clk(clk_sys), .wr_rst(rst_sys),
		.wr_en(wr_en0), .wr_data({wr_bank[0], wr_addr0, cab0_red, cab0_green, cab0_blue}),
		.rd_clk(clk_dp), .rd_rst(rst_dp),
		.rd_valid(f0_valid), .rd_data(f0_data)
	);

	reg [11:0] hcnt;
	reg [10:0] vcnt;
	wire       h_last = (hcnt == H_TOTAL - 1);
	wire       v_last = (vcnt == V_TOTAL - 1);
	wire       hsync_w = (hcnt >= H_ACTIVE + H_FP) && (hcnt < H_ACTIVE + H_FP + H_SYNC);
	wire       vsync_w = (vcnt >= V_ACTIVE + V_FP) && (vcnt < V_ACTIVE + V_FP + V_SYNC);
	wire       de_w    = (hcnt < H_ACTIVE) && (vcnt < V_ACTIVE);
	wire       vsync_rise = vsync_w && (vcnt == V_ACTIVE + V_FP) && (hcnt == 12'd0);

	localparam [11:0] X0_START = (NUM_CABS == 1) ? 12'd624 : 12'd272;
	localparam [11:0] X0_END   = (NUM_CABS == 1) ? 12'd1295 : 12'd943;
	localparam [11:0] X1_START = 12'd976;
	localparam [11:0] X1_END   = 12'd1647;

	reg [8:0] src_y;
	reg [1:0] y_sub;
	reg [7:0] src_x0;
	reg [1:0] x0_sub;
	reg [7:0] src_x1;
	reg [1:0] x1_sub;

	always @(posedge clk_dp) begin
		if (rst_dp) begin
			hcnt   <= 12'd0;
			vcnt   <= 11'd0;
			src_y  <= 9'd0;
			y_sub  <= 2'd0;
			src_x0 <= 8'd0;
			x0_sub <= 2'd0;
			src_x1 <= 8'd0;
			x1_sub <= 2'd0;
		end else begin
			if (h_last) begin
				hcnt <= 12'd0;
				if (v_last) begin
					vcnt  <= 11'd0;
					src_y <= 9'd0;
					y_sub <= 2'd0;
				end else begin
					vcnt <= vcnt + 11'd1;
					if (vcnt < 11'd108 || vcnt >= 11'd971) begin
						src_y <= 9'd0;
						y_sub <= 2'd0;
					end else if (y_sub == 2'd2) begin
						y_sub <= 2'd0;
						src_y <= src_y + 9'd1;
					end else begin
						y_sub <= y_sub + 2'd1;
					end
				end
				src_x0 <= 8'd0;
				x0_sub <= 2'd0;
				src_x1 <= 8'd0;
				x1_sub <= 2'd0;
			end else begin
				hcnt <= hcnt + 12'd1;
				if (hcnt < X0_START || hcnt >= X0_END) begin
					src_x0 <= 8'd0;
					x0_sub <= 2'd0;
				end else if (x0_sub == 2'd2) begin
					x0_sub <= 2'd0;
					src_x0 <= src_x0 + 8'd1;
				end else begin
					x0_sub <= x0_sub + 2'd1;
				end

				if (hcnt < X1_START || hcnt >= X1_END) begin
					src_x1 <= 8'd0;
					x1_sub <= 2'd0;
				end else if (x1_sub == 2'd2) begin
					x1_sub <= 2'd0;
					src_x1 <= src_x1 + 8'd1;
				end else begin
					x1_sub <= x1_sub + 2'd1;
				end
			end
		end
	end

	(* ASYNC_REG = "TRUE" *) reg [1:0] wrb0_dp, wrb1_dp;
	always @(posedge clk_dp) begin
		if (rst_dp) begin
			wrb0_dp <= 2'b00;
			wrb1_dp <= 2'b00;
		end else begin
			wrb0_dp <= {wrb0_dp[0], wr_bank[0]};
			wrb1_dp <= {wrb1_dp[0], wr_bank[1]};
		end
	end

	reg rd_sel0, rd_sel1;
	always @(posedge clk_dp) begin
		if (rst_dp) begin
			rd_sel0 <= 1'b0;
			rd_sel1 <= 1'b0;
		end else if (vsync_rise) begin
			rd_sel0 <= ~wrb0_dp[1];
			rd_sel1 <= ~wrb1_dp[1];
		end
	end

	wire in_y     = (vcnt >= 11'd108) && (vcnt <= 11'd971);
	wire in_x0    = (hcnt >= X0_START) && (hcnt <= X0_END);
	wire in_x1    = (hcnt >= X1_START) && (hcnt <= X1_END);
	wire cab0_hit = de_w && in_y && in_x0;
	wire cab1_hit = de_w && in_y && (NUM_CABS == 2) && in_x1;

	wire [15:0] y_row    = {src_y, 7'd0} + {1'b0, src_y, 6'd0} + {2'b0, src_y, 5'd0};
	wire [15:0] rd_addr0 = y_row + {8'd0, src_x0};
	wire [15:0] rd_addr1 = y_row + {8'd0, src_x1};

	wire [47:0] fb0_dout;
	kv260_fb_uram u_fb0 (
		.clk(clk_dp), .rst(rst_dp),
		.wr_en(f0_valid), .wr_bank(f0_data[40]), .wr_addr(f0_data[39:24]), .wr_data(f0_data[23:0]),
		.rd_addr(rd_addr0), .rd_data(fb0_dout)
	);

	wire [47:0] fb1_dout;
	generate
		if (NUM_CABS == 2) begin : gen_fb1
			wire        f1_valid;
			wire [40:0] f1_data;
			kv260_pix_afifo #(.WIDTH(41)) u_fifo1 (
				.wr_clk(clk_sys), .wr_rst(rst_sys),
				.wr_en(wr_en1), .wr_data({wr_bank[1], wr_addr1, cab1_red, cab1_green, cab1_blue}),
				.rd_clk(clk_dp), .rd_rst(rst_dp),
				.rd_valid(f1_valid), .rd_data(f1_data)
			);
			kv260_fb_uram u_fb1 (
				.clk(clk_dp), .rst(rst_dp),
				.wr_en(f1_valid), .wr_bank(f1_data[40]), .wr_addr(f1_data[39:24]), .wr_data(f1_data[23:0]),
				.rd_addr(rd_addr1), .rd_data(fb1_dout)
			);
		end else begin : gen_no_fb1
			assign fb1_dout = 48'd0;
		end
	endgenerate

	reg [1:0] cab0_hit_d, cab1_hit_d, de_d, hs_d, vs_d, rd_sel0_d, rd_sel1_d;
	reg [1:0] ysub_d0, ysub_d1, xmod_d0, xmod_d1, vlow_d0, vlow_d1;
	reg [1:0] h_mod3;
	always @(posedge clk_dp) begin
		if (rst_dp || h_last) h_mod3 <= 2'd0;
		else h_mod3 <= (h_mod3 == 2'd2) ? 2'd0 : (h_mod3 + 2'd1);
		cab0_hit_d <= {cab0_hit_d[0], cab0_hit};
		cab1_hit_d <= {cab1_hit_d[0], cab1_hit};
		de_d       <= {de_d[0], de_w};
		hs_d       <= {hs_d[0], hsync_w};
		vs_d       <= {vs_d[0], vsync_w};
		rd_sel0_d  <= {rd_sel0_d[0], rd_sel0};
		rd_sel1_d  <= {rd_sel1_d[0], rd_sel1};
		ysub_d0    <= y_sub;   ysub_d1 <= ysub_d0;
		xmod_d0    <= h_mod3;  xmod_d1 <= xmod_d0;
		vlow_d0    <= vcnt[1:0]; vlow_d1 <= vlow_d0;
	end

	wire [23:0] pix0 = rd_sel0_d[1] ? fb0_dout[47:24] : fb0_dout[23:0];
	wire [23:0] pix1 = rd_sel1_d[1] ? fb1_dout[47:24] : fb1_dout[23:0];

	wire [7:0] base_r = cab0_hit_d[1] ? pix0[23:16] : (cab1_hit_d[1] ? pix1[23:16] : 8'd0);
	wire [7:0] base_g = cab0_hit_d[1] ? pix0[15:8]  : (cab1_hit_d[1] ? pix1[15:8]  : 8'd0);
	wire [7:0] base_b = cab0_hit_d[1] ? pix0[7:0]   : (cab1_hit_d[1] ? pix1[7:0]   : 8'd0);

	wire [7:0] crt_r, crt_g, crt_b;
	kv260_crt_filter u_crt (
		.clk_dp(clk_dp), .rst_dp(rst_dp), .crt_ctrl(crt_ctrl),
		.active(cab0_hit_d[1] | cab1_hit_d[1]),
		.x_mod3(xmod_d1), .y_sub(ysub_d1), .vcnt_low(vlow_d1),
		.in_r(base_r), .in_g(base_g), .in_b(base_b),
		.out_r(crt_r), .out_g(crt_g), .out_b(crt_b)
	);

	wire [7:0] osd_r, osd_g, osd_b;
	kv260_osd_overlay u_osd (
		.clk_sys(clk_sys), .rst_sys(rst_sys),
		.osd_wr_en(osd_wr_en), .osd_wr_addr(osd_wr_addr), .osd_wr_data(osd_wr_data), .osd_ctrl(osd_ctrl),
		.clk_dp(clk_dp), .rst_dp(rst_dp),
		.hcnt(hcnt), .vcnt(vcnt), .h_last(h_last), .v_last(v_last),
		.in_r(crt_r), .in_g(crt_g), .in_b(crt_b),
		.out_r(osd_r), .out_g(osd_g), .out_b(osd_b)
	);

	always @(posedge clk_dp) begin
		if (rst_dp) begin
			vid_r     <= 8'd0;
			vid_g     <= 8'd0;
			vid_b     <= 8'd0;
			vid_hsync <= 1'b0;
			vid_vsync <= 1'b0;
			vid_de    <= 1'b0;
		end else begin
			vid_hsync <= hs_d[1];
			vid_vsync <= vs_d[1];
			vid_de    <= de_d[1];
			vid_r     <= osd_r;
			vid_g     <= osd_g;
			vid_b     <= osd_b;
		end
	end

	// UG1085 Table 33-15: pixel1 = {G, 4'b0, B, 4'b0, R, 4'b0}
	assign dp_live_video_in_pixel1 = {vid_r, 4'b0, vid_g, 4'b0, vid_b, 4'b0};
	assign dp_live_video_in_hsync  = vid_hsync;
	assign dp_live_video_in_vsync  = vid_vsync;
	assign dp_live_video_in_de     = vid_de;

endmodule

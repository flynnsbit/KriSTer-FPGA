// 32-bit AXI4-Lite slave: control, status, ROM download, cabinet inputs, C139 LAN bridge.
// Register map (base 0x80000000; all reads are non-destructive):
//   0x00 CTRL          (RW): [0]=soft_reset, [1]=pause, [2]=dl_mode, [3]=c139_link_en
//   0x04 STATUS        (RO): [0]=pll_locked, [1]=cfg_ok, [2]=dl_wait, [15:8]=cab0_fc, [23:16]=cab1_fc
//   0x08 DL_ADDR       (RW): [24:0] ROM download address
//   0x0C DL_DATA       (RW): [15:0] ROM download data (write triggers dl_wr)
//   0x10 CAB0_BTN      (RW): Cabinet 0 digital inputs
//   0x14 CAB0_ANALOG   (RW): Cabinet 0 analog stick
//   0x18 CAB0_DSW      (RW): Cabinet 0 DIP switches
//   0x20 CAB1_BTN      (RW): Cabinet 1 digital inputs
//   0x24 CAB1_ANALOG   (RW): Cabinet 1 analog stick
//   0x28 CAB1_DSW      (RW): Cabinet 1 DIP switches
//   0x30 C139_CTRL     (RW): [0]=lan_mode (0=internal 2P ring, 1=external LAN bridge),
//                            [1]=tx_fifo_clr (WO pulse), [2]=rx_fifo_clr (WO pulse)
//   0x34 C139_STATUS   (RO): [9:0]=tx_count, [10]=tx_empty, [11]=tx_full,
//                            [12]=lan_mode, [13]=c139_link_en,
//                            [25:16]=rx_count, [26]=rx_empty, [27]=rx_full
//   0x38 C139_TX_PEEK  (RO): [7:0]=data, [8]=sof, [9]=eof, [15]=valid (!tx_empty) [non-destructive]
//   0x3C C139_TX_POP   (WO): write any value to pop 1 entry from TX FIFO
//   0x40 C139_RX_PUSH  (WO): write [7:0]=data, [8]=sof, [9]=eof to push 1 entry into RX FIFO
//   0x44 C139_COUNTERS (RO/W1C): [7:0]=tx_ovf, [15:8]=tx_udf, [23:16]=rx_ovf, [31:24]=tx_frames
//   0x48 AUDIO_CTRL    (RW): [0]=audio_mode (0=split L=Cab0 mono / R=Cab1 mono, 1=blended stereo),
//                            [1]=mute all, [2]=test tones (L 1 kHz, R 500 Hz), [3]=mute Cab 0, [4]=mute Cab 1
//   0x4C AUDIO_PEAK    (RO): [15:0]=Cab 0 mono peak |sample|, [31:16]=Cab 1 mono peak; clears on read
//   0x50 AUDIO_STATUS  (RO): [15:0]=48 kHz frames sent to DP (wraps), [23:16]=dropped frames,
//                            [31:24]=tready stall cycles (both saturate at 255)
//   0x54 AUDIO_FIFO_DATA(RO): [15:0]=Left S16_LE, [31:16]=Right S16_LE (pops 1 frame on read)
//   0x58 AUDIO_FIFO_STAT(RO): [11:0]=count (0..2048), [12]=empty, [13]=full, [23:16]=ovf_cnt
//   0x60 OSD_CTRL      (RW): [0]=en, [4:1]=hi_row, [5]=hi_en, [7:6]=alpha_mode
//   0x64 OSD_ADDR      (RW): [9:0]=cell_addr (0..639; auto-increments on OSD_DATA write)
//   0x68 OSD_DATA      (WO): [7:0]=ASCII char, [15:8]=attr (writes cell & increments OSD_ADDR)
module kv260_ctrl_regs (
	input             clk,
	input             rst,

	input      [7:0]  s_axi_awaddr,
	input             s_axi_awvalid,
	output reg        s_axi_awready,
	input      [31:0] s_axi_wdata,
	input      [3:0]  s_axi_wstrb,
	input             s_axi_wvalid,
	output reg        s_axi_wready,
	output reg [1:0]  s_axi_bresp,
	output reg        s_axi_bvalid,
	input             s_axi_bready,
	input      [7:0]  s_axi_araddr,
	input             s_axi_arvalid,
	output reg        s_axi_arready,
	output reg [31:0] s_axi_rdata,
	output reg [1:0]  s_axi_rresp,
	output reg        s_axi_rvalid,
	input             s_axi_rready,

	input             pll_locked,
	input             cfg_ok,
	input             dl_wait,
	input      [7:0]  cab0_frame_cnt,
	input      [7:0]  cab1_frame_cnt,

	output reg        soft_reset,
	output reg        pause,
	output reg        dl_mode,
	output reg        c139_link_en,
	output reg [24:0] dl_addr,
	output reg [15:0] dl_data,
	output reg        dl_wr,
	output reg [31:0] cab0_btn,
	output reg [31:0] cab0_analog,
	output reg [7:0]  cab0_dsw,
	output reg [31:0] cab1_btn,
	output reg [31:0] cab1_analog,
	output reg [7:0]  cab1_dsw,

	// C139 LAN bridge interface
	output reg        c139_lan_mode,
	output reg        c139_tx_fifo_clr,
	output reg        c139_rx_fifo_clr,
	output reg        c139_tx_pop,
	output reg        c139_rx_push,
	output reg [9:0]  c139_rx_din,
	input      [9:0]  c139_tx_dout,
	input      [9:0]  c139_tx_count,
	input             c139_tx_empty,
	input             c139_tx_full,
	input      [9:0]  c139_rx_count,
	input             c139_rx_empty,
	input             c139_rx_full,
	input             c139_tx_ovf,
	input             c139_tx_udf,
	input             c139_rx_ovf,
	input             c139_tx_eof_pulse,

	// DP live audio control / debug
	output reg        audio_mode,
	output reg        audio_mute,
	output reg        audio_test,
	output reg        audio_mute_cab0,
	output reg        audio_mute_cab1,
	output reg        audio_peak_clr,
	input      [15:0] audio_peak_cab0,
	input      [15:0] audio_peak_cab1,
	input      [15:0] audio_frames,
	input      [7:0]  audio_drops,
	input      [7:0]  audio_stalls,
	output reg        audio_fifo_clr,
	output reg        audio_fifo_pop,
	input      [31:0] audio_fifo_dout,
	input      [11:0] audio_fifo_count,
	input             audio_fifo_empty,
	input             audio_fifo_full,
	input      [7:0]  audio_fifo_ovf,

	// PL OSD overlay interface
	output reg [7:0]  osd_ctrl,
	output reg        osd_wr_en,
	output reg [7:0]  crt_ctrl,
	output reg [9:0]  osd_wr_addr,
	output reg [15:0] osd_wr_data
);
	reg [7:0] awaddr_r;
	reg       aw_hold, w_hold;
	reg [31:0] wdata_r;
	reg [3:0]  wstrb_r;

	reg [7:0] tx_ovf_cnt;
	reg [7:0] tx_udf_cnt;
	reg [7:0] rx_ovf_cnt;
	reg [7:0] tx_frames_cnt;

	wire wr_fire = (aw_hold || (s_axi_awvalid && s_axi_awready)) &&
	               (w_hold  || (s_axi_wvalid  && s_axi_wready)) &&
	               !s_axi_bvalid;
	wire [7:0] wr_addr = aw_hold ? awaddr_r : s_axi_awaddr;
	wire [31:0] wr_data = w_hold ? wdata_r : s_axi_wdata;

	always @(posedge clk) begin
		if (rst) begin
			s_axi_awready    <= 1'b0;
			s_axi_wready     <= 1'b0;
			s_axi_bvalid     <= 1'b0;
			s_axi_bresp      <= 2'b00;
			s_axi_arready    <= 1'b0;
			s_axi_rvalid     <= 1'b0;
			s_axi_rresp      <= 2'b00;
			s_axi_rdata      <= 32'd0;
			aw_hold          <= 1'b0;
			w_hold           <= 1'b0;
			awaddr_r         <= 8'd0;
			wdata_r          <= 32'd0;
			wstrb_r          <= 4'd0;
			soft_reset       <= 1'b0;
			pause            <= 1'b0;
			dl_mode          <= 1'b0;
			c139_link_en     <= 1'b0;
			dl_addr          <= 25'd0;
			dl_data          <= 16'd0;
			dl_wr            <= 1'b0;
			cab0_btn         <= 32'd0;
			cab0_analog      <= 32'd0;
			cab0_dsw         <= 8'hFF;
			cab1_btn         <= 32'd0;
			cab1_analog      <= 32'd0;
			cab1_dsw         <= 8'hFF;
			c139_lan_mode    <= 1'b0;
			c139_tx_fifo_clr <= 1'b0;
			c139_rx_fifo_clr <= 1'b0;
			c139_tx_pop      <= 1'b0;
			c139_rx_push     <= 1'b0;
			c139_rx_din      <= 10'd0;
			tx_ovf_cnt       <= 8'd0;
			tx_udf_cnt       <= 8'd0;
			rx_ovf_cnt       <= 8'd0;
			tx_frames_cnt    <= 8'd0;
			audio_mode       <= 1'b0;
			audio_mute       <= 1'b0;
			audio_test       <= 1'b0;
			audio_mute_cab0  <= 1'b0;
			audio_mute_cab1  <= 1'b0;
			audio_peak_clr   <= 1'b0;
			audio_fifo_clr   <= 1'b0;
			audio_fifo_pop   <= 1'b0;
			osd_ctrl         <= 8'd0;
			osd_wr_en        <= 1'b0;
			osd_wr_addr      <= 10'd0;
			osd_wr_data      <= 16'd0;
			crt_ctrl         <= 8'd0;
		end else begin
			dl_wr            <= 1'b0;
			audio_peak_clr   <= 1'b0;
			audio_fifo_clr   <= 1'b0;
			audio_fifo_pop   <= 1'b0;
			osd_wr_en        <= 1'b0;
			if (osd_wr_en) begin
				osd_wr_addr <= (osd_wr_addr == 10'd639) ? 10'd0 : (osd_wr_addr + 10'd1);
			end
			c139_tx_fifo_clr <= 1'b0;
			c139_rx_fifo_clr <= 1'b0;
			c139_tx_pop      <= 1'b0;
			c139_rx_push     <= 1'b0;
			s_axi_awready    <= 1'b0;
			s_axi_wready     <= 1'b0;
			s_axi_arready    <= 1'b0;

			if (c139_tx_ovf && tx_ovf_cnt != 8'hFF) tx_ovf_cnt <= tx_ovf_cnt + 8'd1;
			if (c139_tx_udf && tx_udf_cnt != 8'hFF) tx_udf_cnt <= tx_udf_cnt + 8'd1;
			if (c139_rx_ovf && rx_ovf_cnt != 8'hFF) rx_ovf_cnt <= rx_ovf_cnt + 8'd1;
			if (c139_tx_eof_pulse)                  tx_frames_cnt <= tx_frames_cnt + 8'd1;

			if (!aw_hold && s_axi_awvalid && !s_axi_bvalid) begin
				s_axi_awready <= 1'b1;
				aw_hold       <= 1'b1;
				awaddr_r      <= s_axi_awaddr;
			end
			if (!w_hold && s_axi_wvalid && !s_axi_bvalid) begin
				s_axi_wready <= 1'b1;
				w_hold       <= 1'b1;
				wdata_r      <= s_axi_wdata;
				wstrb_r      <= s_axi_wstrb;
			end

			if (wr_fire) begin
				aw_hold      <= 1'b0;
				w_hold       <= 1'b0;
				s_axi_bvalid <= 1'b1;
				s_axi_bresp  <= 2'b00;
				case (wr_addr[7:0])
					8'h00: begin
						soft_reset   <= wr_data[0];
						pause        <= wr_data[1];
						dl_mode      <= wr_data[2];
						c139_link_en <= wr_data[3];
					end
					8'h08: dl_addr <= wr_data[24:0];
					8'h0C: begin
						dl_data <= wr_data[15:0];
						dl_wr   <= 1'b1;
					end
					8'h10: cab0_btn    <= wr_data;
					8'h14: cab0_analog <= wr_data;
					8'h18: cab0_dsw    <= wr_data[7:0];
					8'h20: cab1_btn    <= wr_data;
					8'h24: cab1_analog <= wr_data;
					8'h28: cab1_dsw    <= wr_data[7:0];
					8'h30: begin
						c139_lan_mode    <= wr_data[0];
						c139_tx_fifo_clr <= wr_data[1];
						c139_rx_fifo_clr <= wr_data[2];
						if (wr_data[1]) begin
							tx_ovf_cnt <= 8'd0;
							tx_udf_cnt <= 8'd0;
						end
						if (wr_data[2]) begin
							rx_ovf_cnt <= 8'd0;
						end
					end
					8'h3C: c139_tx_pop <= 1'b1;
					8'h40: begin
						c139_rx_push <= 1'b1;
						c139_rx_din  <= wr_data[9:0];
					end
					8'h48: begin
						audio_mode <= wr_data[0];
						audio_mute <= wr_data[1];
						audio_test      <= wr_data[2];
						audio_mute_cab0 <= wr_data[3];
						audio_mute_cab1 <= wr_data[4];
						audio_fifo_clr  <= wr_data[5];
					end
					8'h44: begin
						if (wr_data[0]) begin
							tx_ovf_cnt    <= 8'd0;
							tx_udf_cnt    <= 8'd0;
							rx_ovf_cnt    <= 8'd0;
							tx_frames_cnt <= 8'd0;
						end
					end
					8'h60: osd_ctrl <= wr_data[7:0];
					8'h64: osd_wr_addr <= (wr_data[9:0] > 10'd639) ? 10'd0 : wr_data[9:0];
					8'h68: begin
						osd_wr_data <= wr_data[15:0];
						osd_wr_en   <= 1'b1;
					end
					8'h6C: crt_ctrl <= wr_data[7:0];
					default: ;
				endcase
			end else if (s_axi_bvalid && s_axi_bready) begin
				s_axi_bvalid <= 1'b0;
			end

			if (s_axi_arvalid && !s_axi_rvalid) begin
				s_axi_arready <= 1'b1;
				s_axi_rvalid  <= 1'b1;
				s_axi_rresp   <= 2'b00;
				case (s_axi_araddr[7:0])
					8'h00: s_axi_rdata <= {28'd0, c139_link_en, dl_mode, pause, soft_reset};
					8'h04: s_axi_rdata <= {8'd0, cab1_frame_cnt, cab0_frame_cnt, 5'd0, dl_wait, cfg_ok, pll_locked};
					8'h08: s_axi_rdata <= {7'd0, dl_addr};
					8'h0C: s_axi_rdata <= {16'd0, dl_data};
					8'h10: s_axi_rdata <= cab0_btn;
					8'h14: s_axi_rdata <= cab0_analog;
					8'h18: s_axi_rdata <= {24'd0, cab0_dsw};
					8'h20: s_axi_rdata <= cab1_btn;
					8'h24: s_axi_rdata <= cab1_analog;
					8'h28: s_axi_rdata <= {24'd0, cab1_dsw};
					8'h30: s_axi_rdata <= {31'd0, c139_lan_mode};
					8'h34: s_axi_rdata <= {4'd0, c139_rx_full, c139_rx_empty, c139_rx_count,
					                       2'd0, c139_link_en, c139_lan_mode, c139_tx_full, c139_tx_empty, c139_tx_count};
					8'h38: s_axi_rdata <= {16'd0, ~c139_tx_empty, 5'd0, c139_tx_dout};
					8'h3C: s_axi_rdata <= 32'd0;
					8'h40: s_axi_rdata <= 32'd0;
					8'h44: s_axi_rdata <= {tx_frames_cnt, rx_ovf_cnt, tx_udf_cnt, tx_ovf_cnt};
					8'h48: s_axi_rdata <= {27'd0, audio_mute_cab1, audio_mute_cab0, audio_test, audio_mute, audio_mode};
					8'h4C: begin
						s_axi_rdata <= {audio_peak_cab1, audio_peak_cab0};
						audio_peak_clr <= 1'b1;
					end
					8'h50: s_axi_rdata <= {audio_stalls, audio_drops, audio_frames};
					8'h54: begin
						s_axi_rdata    <= audio_fifo_empty ? 32'd0 : audio_fifo_dout;
						audio_fifo_pop <= ~audio_fifo_empty;
					end
					8'h58: s_axi_rdata <= {8'd0, audio_fifo_ovf, 2'd0, audio_fifo_full, audio_fifo_empty, audio_fifo_count};
					8'h60: s_axi_rdata <= {24'd0, osd_ctrl};
					8'h64: s_axi_rdata <= {22'd0, osd_wr_addr};
					8'h68: s_axi_rdata <= {16'd0, osd_wr_data};
					8'h6C: s_axi_rdata <= {24'd0, crt_ctrl};
					default: s_axi_rdata <= 32'd0;
				endcase
			end else if (s_axi_rvalid && s_axi_rready) begin
				s_axi_rvalid <= 1'b0;
			end
		end
	end
endmodule

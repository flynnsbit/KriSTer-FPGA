// Namco C139 — Cycle-Accurate Serial Interface Controller (Quartus M10K-optimized)
// Based on Namco System 2 Assault schematics (p. 5-18/5-19) and MAME PR #13421.
//
// Host 68000 interface:
//   0x480000 - 0x483FFF : 8K x 16-bit word-mapped SRAM (M5M5179P 8K x 9-bit;
//                         bit 8 = 0x0100 sync/EOF marker; bits 15:9 preserved)
//   0x4A0000 - 0x4A000F : 8 x 16-bit control/status registers (REG_0..REG_7)

module ns2_c139 #(
	parameter [19:0] TICK_DIV    = 20'd81920,  // 49.152 MHz / 600 Hz
	parameter [11:0] TX_TIMEOUT  = 12'd180     // ~300 ms at 600 Hz tick
) (
	input             clk,
	input             reset,

	// 68000 SRAM port (0x480000 - 0x483FFF, word address [12:0])
	input             ram_cs,
	input             ram_we,
	input             ram_uds,
	input             ram_lds,
	input      [12:0] ram_addr,
	input      [15:0] ram_din,
	output     [15:0] ram_dout,

	// 68000 Register port (0x4A0000 - 0x4A000F, word address [2:0])
	input             reg_cs,
	input             reg_we,
	input      [2:0]  reg_addr,
	input      [15:0] reg_din,
	output reg [15:0] reg_dout,

	// Interrupt pulse to Master & Slave C148 (SCIRQ -> IRQ4)
	output reg        sciirq,

	// Link configuration
	input             link_up,
	input             virtual_ring,
	input      [7:0]  link_id,

	// External Link TX byte stream
	output reg        tx_valid,
	input             tx_ready,
	output reg [7:0]  tx_data,
	output reg        tx_sof,
	output reg        tx_eof,

	// External Link RX byte stream
	input             rx_valid,
	output            rx_ready,
	input      [7:0]  rx_data,
	input             rx_sof,
	input             rx_eof,

	// Savestate port (8K x 16-bit RAM)
	input             ss_on,
	input             ss_wr,
	input      [12:0] ss_addr,
	input      [15:0] ss_wdata,
	output     [15:0] ss_rdata
);
	localparam [2:0] REG_0_STATUS   = 3'd0;
	localparam [2:0] REG_1_MODE     = 3'd1;
	localparam [2:0] REG_2_CONTROL  = 3'd2;
	localparam [2:0] REG_3_START    = 3'd3;
	localparam [2:0] REG_4_RXSIZE   = 3'd4;
	localparam [2:0] REG_5_TXSIZE   = 3'd5;
	localparam [2:0] REG_6_RXOFFSET = 3'd6;
	localparam [2:0] REG_7_TXOFFSET = 3'd7;

	// ------------------------------------------------------------------
	// 1. 8K x 16-bit M10K Main SRAM (exact Intel single-port template -> 16 M10K, 0 FFs)
	// ------------------------------------------------------------------
	(* ramstyle = "M10K" *) reg [7:0] ram_h [0:8191];
	(* ramstyle = "M10K" *) reg [7:0] ram_l [0:8191];

	wire        pa_busy = ss_on || ram_cs;
	wire [12:0] pa_addr = ss_on ? ss_addr : ram_addr;
	wire [15:0] pa_din  = ss_on ? ss_wdata : ram_din;
	wire        pa_we_h = ss_on ? ss_wr : (ram_cs && ram_we && ram_uds);
	wire        pa_we_l = ss_on ? ss_wr : (ram_cs && ram_we && ram_lds);

	reg        pb_we;
	reg [12:0] pb_addr;
	reg [15:0] pb_din;

	wire [12:0] m_addr = pa_busy ? pa_addr : pb_addr;
	wire [15:0] m_din  = pa_busy ? pa_din  : pb_din;
	wire        m_we_h = pa_busy ? pa_we_h : pb_we;
	wire        m_we_l = pa_busy ? pa_we_l : pb_we;

	reg [15:0] m_q;
	always @(posedge clk) begin
		if (m_we_h) ram_h[m_addr] <= m_din[15:8];
		if (m_we_l) ram_l[m_addr] <= m_din[7:0];
		m_q <= {ram_h[m_addr], ram_l[m_addr]};
	end
	assign ram_dout = m_q;
	assign ss_rdata = m_q;

	// ------------------------------------------------------------------
	// 2. 512 x 8-bit RX Packet Buffer (Simple Dual-Port M10K -> 1 M10K, 0 FFs)
	// ------------------------------------------------------------------
	(* ramstyle = "no_rw_check, M10K" *) reg [7:0] rx_buf [0:511];
	reg        rx_buf_we;
	reg [8:0]  rx_buf_wa;
	reg [7:0]  rx_buf_wd;
	reg [8:0]  rx_buf_ra;
	reg [7:0]  rx_buf_rq;
	always @(posedge clk) begin
		if (rx_buf_we) rx_buf[rx_buf_wa] <= rx_buf_wd;
		rx_buf_rq <= rx_buf[rx_buf_ra];
	end

	// ------------------------------------------------------------------
	// 3. 512 x 8-bit Relay TX Buffer (Simple Dual-Port M10K -> 1 M10K, 0 FFs)
	// ------------------------------------------------------------------
	(* ramstyle = "no_rw_check, M10K" *) reg [7:0] relay_buf [0:511];
	reg        rl_buf_we;
	reg [8:0]  rl_buf_wa;
	reg [7:0]  rl_buf_wd;
	reg [8:0]  rl_buf_ra;
	reg [7:0]  rl_buf_rq;
	always @(posedge clk) begin
		if (rl_buf_we) relay_buf[rl_buf_wa] <= rl_buf_wd;
		rl_buf_rq <= relay_buf[rl_buf_ra];
	end

	// ------------------------------------------------------------------
	// Registers & Protocol State
	// ------------------------------------------------------------------
	reg [15:0] regs [0:7];
	reg        reg_f3_byte;
	reg [12:0] last_tx_wr;
	reg        tx_block;
	reg [11:0] tx_watchdog;

	reg [19:0] tick_cnt;
	wire       comm_tick = (tick_cnt == 20'd0);

	// RX capture state (also captures 4-byte header in FFs for instant FSM access!)
	reg [9:0]  rx_wr_ptr;
	reg        rx_receiving;
	reg        rx_pkt_full;
	reg [9:0]  rx_pkt_len;
	reg [7:0]  rx_hdr0, rx_hdr1, rx_hdr3;
	reg [3:0]  rx_hdr2;

	// Relay state
	reg        relay_pending;
	reg [9:0]  relay_len;
	reg [9:0]  relay_idx;

	assign rx_ready = link_up && !rx_pkt_full;

	// ------------------------------------------------------------------
	// Main C139 DMA / TX / RX FSM
	// ------------------------------------------------------------------
	localparam [3:0]
		ST_IDLE        = 4'd0,
		ST_RX_LO_REQ   = 4'd1,
		ST_RX_LO_RD    = 4'd2,
		ST_RX_HI_RD    = 4'd3,
		ST_RX_DONE     = 4'd4,
		ST_RELAY_REQ   = 4'd5,
		ST_RELAY_SEND  = 4'd6,
		ST_TX_SCAN_REQ = 4'd7,
		ST_TX_SCAN_RD  = 4'd8,
		ST_TX_HDR      = 4'd9,
		ST_TX_WORD_REQ = 4'd10,
		ST_TX_WORD_LO  = 4'd11,
		ST_TX_WORD_HI  = 4'd12;

	reg [3:0]  fsm;
	reg [11:0] dma_words_left;
	reg [11:0] dma_word_idx;
	reg [12:0] dma_ram_ptr;
	reg [12:0] dma_ram_mask;
	reg [7:0]  rx_origin;
	reg [7:0]  rx_hops;
	reg [11:0] rx_words_total;
	reg [7:0]  rx_lo_lat;

	// Mode 0x09 sync-bit scanner
	reg [12:0] scan_base;
	reg [2:0]  scan_sub;
	reg [8:0]  scan_off;
	reg [11:0] tx_words_total;
	reg [1:0]  tx_hdr_idx;
	reg [7:0]  tx_word_hi_lat;

	always @(*) begin
		reg_dout = regs[reg_addr];
	end

	wire [3:0] cur_mode = regs[REG_1_MODE][3:0];

	wire mode_can_tx =
		(cur_mode == 4'h8 && regs[REG_2_CONTROL] == 16'h0003 && regs[REG_5_TXSIZE] != 16'd0) ||
		(cur_mode == 4'h9) ||
		(cur_mode == 4'hC && regs[REG_2_CONTROL] == 16'h0003 && regs[REG_3_START] == 16'd0 && regs[REG_5_TXSIZE] != 16'd0) ||
		(cur_mode == 4'hD && regs[REG_3_START] == 16'd0 && regs[REG_5_TXSIZE] != 16'd0);

	integer k;
	always @(posedge clk) begin
		sciirq    <= 1'b0;
		pb_we     <= 1'b0;
		rx_buf_we <= 1'b0;
		rl_buf_we <= 1'b0;

		if (reset) begin
			for (k = 0; k < 8; k = k + 1) regs[k] <= 16'd0;
			regs[REG_0_STATUS] <= 16'h0004;
			reg_f3_byte   <= 1'b0;
			last_tx_wr    <= 13'd0;
			tx_block      <= 1'b0;
			tx_watchdog   <= 12'd0;
			tick_cnt      <= TICK_DIV;
			rx_wr_ptr     <= 10'd0;
			rx_receiving  <= 1'b0;
			rx_pkt_full   <= 1'b0;
			rx_pkt_len    <= 10'd0;
			rx_hdr0 <= 8'd0; rx_hdr1 <= 8'd0; rx_hdr2 <= 4'd0; rx_hdr3 <= 8'd0;
			relay_pending <= 1'b0;
			relay_len     <= 10'd0;
			relay_idx     <= 10'd0;
			fsm           <= ST_IDLE;
			tx_valid      <= 1'b0;
			tx_data       <= 8'd0;
			tx_sof        <= 1'b0;
			tx_eof        <= 1'b0;
			pb_addr       <= 13'd0;
			pb_din        <= 16'd0;
			rx_buf_wa     <= 9'd0; rx_buf_wd <= 8'd0; rx_buf_ra <= 9'd0;
			rl_buf_wa     <= 9'd0; rl_buf_wd <= 8'd0; rl_buf_ra <= 9'd0;
			dma_words_left <= 12'd0;
			dma_word_idx   <= 12'd0;
			dma_ram_ptr    <= 13'd0;
			dma_ram_mask   <= 13'h0fff;
			rx_origin      <= 8'd0;
			rx_hops        <= 8'd0;
			rx_words_total <= 12'd0;
			rx_lo_lat      <= 8'd0;
			scan_base      <= 13'd0;
			scan_sub       <= 3'd0;
			scan_off       <= 9'd0;
			tx_words_total <= 12'd0;
			tx_hdr_idx     <= 2'd0;
			tx_word_hi_lat <= 8'd0;
		end else begin
			// 1. Periodic Tick & Watchdog
			if (tick_cnt == 20'd0) tick_cnt <= TICK_DIV;
			else tick_cnt <= tick_cnt - 20'd1;

			if (!link_up) begin
				tx_block      <= 1'b0;
				tx_watchdog   <= 12'd0;
				rx_receiving  <= 1'b0;
				rx_pkt_full   <= 1'b0;
				relay_pending <= 1'b0;
				if (tx_valid && tx_ready) tx_valid <= 1'b0;
			end else if (comm_tick) begin
				if (tx_block) begin
					if (tx_watchdog >= TX_TIMEOUT) begin
						tx_block    <= 1'b0;
						tx_watchdog <= 12'd0;
					end else begin
						tx_watchdog <= tx_watchdog + 12'd1;
					end
				end else begin
					tx_watchdog <= 12'd0;
				end
			end

			// 2. Track CPU RAM writes
			if (!ss_on && ram_cs && ram_we && !ram_addr[12])
				last_tx_wr <= ram_addr;

			// 3. External Link RX Byte Capture -> rx_buf M10K + 4-byte header FFs
			if (link_up && rx_valid && rx_ready) begin
				if (rx_sof) begin
					rx_buf_we    <= 1'b1;
					rx_buf_wa    <= 9'd0;
					rx_buf_wd    <= rx_data;
					rx_hdr0      <= rx_data;
					rx_wr_ptr    <= 10'd1;
					rx_receiving <= 1'b1;
					if (rx_eof) begin
						rx_pkt_len   <= 10'd1;
						rx_pkt_full  <= 1'b1;
						rx_receiving <= 1'b0;
					end
				end else if (rx_receiving) begin
					if (rx_wr_ptr < 10'd512) begin
						rx_buf_we <= 1'b1;
						rx_buf_wa <= rx_wr_ptr[8:0];
						rx_buf_wd <= rx_data;
						if (rx_wr_ptr == 10'd1) rx_hdr1 <= rx_data;
						if (rx_wr_ptr == 10'd2) rx_hdr2 <= rx_data[3:0];
						if (rx_wr_ptr == 10'd3) rx_hdr3 <= rx_data;
						rx_wr_ptr <= rx_wr_ptr + 10'd1;
					end
					if (rx_eof) begin
						rx_pkt_len   <= (rx_wr_ptr < 10'd512) ? (rx_wr_ptr + 10'd1) : 10'd512;
						rx_pkt_full  <= 1'b1;
						rx_receiving <= 1'b0;
					end
				end
			end

			// 4. TX Stream Handshake Clear
			if (tx_valid && tx_ready) begin
				tx_valid <= 1'b0;
				tx_sof   <= 1'b0;
				tx_eof   <= 1'b0;
			end

			// 5. Main DMA / Protocol FSM
			case (fsm)
				ST_IDLE: begin
					if (link_up) begin
						if (relay_pending && (!tx_valid || tx_ready)) begin
							relay_idx <= 10'd0;
							rl_buf_ra <= 9'd0;
							fsm       <= ST_RELAY_REQ;
						end else if (rx_pkt_full && regs[REG_0_STATUS] != 16'h0006) begin
							rx_origin      <= rx_hdr0;
							rx_words_total <= {rx_hdr2, rx_hdr1};
							rx_hops        <= rx_hdr3;
							dma_word_idx   <= 12'd0;
							dma_words_left <= {rx_hdr2, rx_hdr1};
							dma_ram_ptr    <= {1'b1, regs[REG_6_RXOFFSET][11:0]};
							if (!virtual_ring && rx_hdr0 != link_id && rx_pkt_len >= 10'd4)
								relay_len <= rx_pkt_len;
							rx_buf_ra <= 9'd4;
							fsm       <= ST_RX_LO_REQ;
						end else if (comm_tick && regs[REG_0_STATUS] == 16'h0006) begin
							sciirq <= 1'b1;
						end else if (comm_tick && !tx_block && regs[REG_0_STATUS] != 16'h0006 && mode_can_tx) begin
							dma_ram_mask <= (cur_mode == 4'hD) ? 13'h1fff : 13'h0fff;
							if (cur_mode == 4'h9) begin
								scan_base <= reg_f3_byte ? {1'b0, regs[REG_7_TXOFFSET][12:1]} : {1'b0, regs[REG_7_TXOFFSET][11:0]};
								scan_sub  <= 3'd0;
								scan_off  <= 9'd0;
								pb_addr   <= (reg_f3_byte ? {1'b0, regs[REG_7_TXOFFSET][12:1]} : {1'b0, regs[REG_7_TXOFFSET][11:0]}) & 13'h0fff;
								fsm       <= ST_TX_SCAN_REQ;
							end else begin
								dma_ram_ptr    <= (reg_f3_byte ? {1'b0, regs[REG_7_TXOFFSET][12:1]} : {1'b0, regs[REG_7_TXOFFSET][11:0]})
								                  & ((cur_mode == 4'hD) ? 13'h1fff : 13'h0fff);
								tx_words_total <= (regs[REG_5_TXSIZE][11:0] > 12'd252) ? 12'd252 : regs[REG_5_TXSIZE][11:0];
								dma_words_left <= (regs[REG_5_TXSIZE][11:0] > 12'd252) ? 12'd252 : regs[REG_5_TXSIZE][11:0];
								dma_word_idx   <= 12'd0;
								tx_hdr_idx     <= 2'd0;
								fsm            <= ST_TX_HDR;
							end
						end
					end
				end

				// Wait 1 cycle for rx_buf[lo] read; also issue rx_buf[hi] read
				ST_RX_LO_REQ: begin
					if (dma_words_left == 12'd0 || dma_word_idx >= 12'd254) begin
						fsm <= ST_RX_DONE;
					end else begin
						rx_buf_ra <= 9'd4 + {dma_word_idx[7:0], 1'b1};
						fsm       <= ST_RX_LO_RD;
					end
				end

				// Capture rx_buf[lo] and copy to relay_buf[lo] if relaying
				ST_RX_LO_RD: begin
					rx_lo_lat <= rx_buf_rq;
					if (!virtual_ring && rx_origin != link_id) begin
						rl_buf_we <= 1'b1;
						rl_buf_wa <= 9'd4 + {dma_word_idx[7:0], 1'b0};
						rl_buf_wd <= rx_buf_rq;
					end
					fsm <= ST_RX_HI_RD;
				end

				// Capture rx_buf[hi], write 16-bit word to main SRAM (yield if pa_busy)
				ST_RX_HI_RD: begin
					if (!pa_busy) begin
						pb_we   <= 1'b1;
						pb_addr <= dma_ram_ptr;
						// Mode 0x09 link count (MAME PR #13421 hack: buffer[0x07] = hops).
						// Dirt Fox's 32-word packet is the LAST 32 words of the received frame:
						// it ends on the bit-8 sync word. With TXOFFSET pointing at the slot
						// (byte addressing) the frame is 160 words with a 128-word prefix, so the
						// packet's hop word (packet word 2) is frame word rx_words_total-30
						// (130), not frame word 2. For a bare 32-word frame this equals 2.
						if (rx_origin == link_id && cur_mode == 4'h9 &&
						    rx_words_total >= 12'd30 && dma_word_idx == rx_words_total - 12'd30)
							pb_din <= {rx_buf_rq, rx_hops};
						else
							pb_din <= {rx_buf_rq, rx_lo_lat};

						if (!virtual_ring && rx_origin != link_id) begin
							rl_buf_we <= 1'b1;
							rl_buf_wa <= 9'd4 + {dma_word_idx[7:0], 1'b1};
							rl_buf_wd <= rx_buf_rq;
						end

						dma_ram_ptr    <= {1'b1, (dma_ram_ptr[11:0] + 12'd1)};
						dma_word_idx   <= dma_word_idx + 12'd1;
						dma_words_left <= dma_words_left - 12'd1;
						rx_buf_ra      <= 9'd4 + {(dma_word_idx[7:0] + 8'd1), 1'b0};
						fsm            <= ST_RX_LO_REQ;
					end
				end

				ST_RX_DONE: begin
					rx_pkt_full <= 1'b0;
					if (!virtual_ring && rx_origin != link_id && rx_pkt_len >= 10'd4) begin
						relay_pending <= 1'b1;
					end else if (rx_origin == link_id) begin
						tx_block    <= 1'b0;
						tx_watchdog <= 12'd0;
						if (cur_mode == 4'h9)
							regs[REG_5_TXSIZE] <= 16'd0;
					end

					regs[REG_0_STATUS]   <= 16'h0006;
					regs[REG_6_RXOFFSET] <= {4'd0, (regs[REG_6_RXOFFSET][11:0] + rx_words_total)};
					if (cur_mode != 4'hD)
						regs[REG_4_RXSIZE] <= {4'd0, (regs[REG_4_RXSIZE][11:0] + rx_words_total)};
					else
						regs[REG_4_RXSIZE] <= {4'd0, (regs[REG_4_RXSIZE][11:0] - rx_words_total)};
					sciirq <= 1'b1;
					fsm    <= ST_IDLE;
				end

				// Wait 1 cycle for relay_buf M10K read
				ST_RELAY_REQ: begin
					fsm <= ST_RELAY_SEND;
				end

				// Forward relayed frame (bytes 0..3 from header FFs with hop+1, bytes 4+ from relay_buf M10K)
				ST_RELAY_SEND: begin
					if (!tx_valid || tx_ready) begin
						tx_valid <= 1'b1;
						tx_sof   <= (relay_idx == 10'd0);
						tx_eof   <= (relay_idx + 10'd1 >= relay_len);
						case (relay_idx)
							10'd0:   tx_data <= rx_origin;
							10'd1:   tx_data <= rx_words_total[7:0];
							10'd2:   tx_data <= {4'd0, rx_words_total[11:8]};
							10'd3:   tx_data <= rx_hops + 8'd1;
							default: tx_data <= rl_buf_rq;
						endcase
						if (relay_idx + 10'd1 >= relay_len) begin
							relay_pending <= 1'b0;
							fsm           <= ST_IDLE;
						end else begin
							relay_idx <= relay_idx + 10'd1;
							rl_buf_ra <= relay_idx[8:0] + 9'd1;
							fsm       <= ST_RELAY_REQ;
						end
					end
				end

				// Mode 0x09: wait 1 cycle for BRAM read (yield on pa_busy, preempt on rx_pkt_full)
				ST_TX_SCAN_REQ: begin
					if (rx_pkt_full && regs[REG_0_STATUS] != 16'h0006)
						fsm <= ST_IDLE;
					else if (!pa_busy)
						fsm <= ST_TX_SCAN_RD;
				end

				ST_TX_SCAN_RD: begin
					if (rx_pkt_full && regs[REG_0_STATUS] != 16'h0006) begin
						fsm <= ST_IDLE;
					end else if (scan_sub == 3'd0 && scan_off == 9'd0 && (m_q[8:0] == 9'h1ff)) begin
						fsm <= ST_IDLE;
					end else if (m_q[8]) begin
						if (scan_off == 9'd0) begin
							// Word 0 of this 128-word sub-slot has bit 8 set (e.g. peer RX
							// freshness counter 0x0100..0x01FF in Dirt Fox): skip this sub-slot.
							if (scan_sub == 3'd7) begin
								regs[REG_7_TXOFFSET] <= regs[REG_7_TXOFFSET] + (reg_f3_byte ? 16'h0100 : 16'h0080);
								fsm <= ST_IDLE;
							end else begin
								scan_sub <= scan_sub + 3'd1;
								scan_off <= 9'd0;
								pb_addr  <= (scan_base + {3'd0, (scan_sub + 3'd1), 7'd0}) & 13'h0fff;
								fsm      <= ST_TX_SCAN_REQ;
							end
						end else begin
							if (scan_sub != 3'd0)
								regs[REG_7_TXOFFSET] <= regs[REG_7_TXOFFSET] + (reg_f3_byte ? {5'd0, scan_sub, 8'd0} : {6'd0, scan_sub, 7'd0});
							dma_ram_ptr    <= (scan_base + {3'd0, scan_sub, 7'd0}) & 13'h0fff;
							tx_words_total <= (({3'd0, scan_off} + 12'd1) > 12'd252) ? 12'd252 : ({3'd0, scan_off} + 12'd1);
							dma_words_left <= (({3'd0, scan_off} + 12'd1) > 12'd252) ? 12'd252 : ({3'd0, scan_off} + 12'd1);
							dma_word_idx   <= 12'd0;
							tx_hdr_idx     <= 2'd0;
							fsm            <= ST_TX_HDR;
						end
					end else if (scan_off == 9'd127) begin
						if (scan_sub == 3'd7) begin
							fsm <= ST_IDLE;
						end else begin
							scan_sub <= scan_sub + 3'd1;
							scan_off <= 9'd0;
							pb_addr  <= (scan_base + {3'd0, (scan_sub + 3'd1), 7'd0}) & 13'h0fff;
							fsm      <= ST_TX_SCAN_REQ;
						end
					end else begin
						scan_off <= scan_off + 9'd1;
						pb_addr  <= (scan_base + {3'd0, scan_sub, 7'd0} + {4'd0, (scan_off + 9'd1)}) & 13'h0fff;
						fsm      <= ST_TX_SCAN_REQ;
					end
				end

				ST_TX_HDR: begin
					if (!tx_valid || tx_ready) begin
						tx_valid <= 1'b1;
						tx_sof   <= (tx_hdr_idx == 2'd0);
						tx_eof   <= 1'b0;
						case (tx_hdr_idx)
							2'd0: tx_data <= link_id;
							2'd1: tx_data <= tx_words_total[7:0];
							2'd2: tx_data <= {4'd0, tx_words_total[11:8]};
							2'd3: tx_data <= 8'd1;
						endcase
						if (tx_hdr_idx == 2'd3) begin
							pb_addr <= dma_ram_ptr & dma_ram_mask;
							fsm     <= ST_TX_WORD_REQ;
						end else begin
							tx_hdr_idx <= tx_hdr_idx + 2'd1;
						end
					end
				end

				ST_TX_WORD_REQ: begin
					if (!pa_busy) fsm <= ST_TX_WORD_LO;
				end

				ST_TX_WORD_LO: begin
					if (!tx_valid || tx_ready) begin
						tx_valid       <= 1'b1;
						tx_data        <= m_q[7:0];
						tx_sof         <= 1'b0;
						tx_eof         <= 1'b0;
						tx_word_hi_lat <= (dma_words_left == 12'd1) ? 8'h01 : {7'd0, m_q[8]};
						fsm            <= ST_TX_WORD_HI;
					end
				end

				ST_TX_WORD_HI: begin
					if (!tx_valid || tx_ready) begin
						tx_valid <= 1'b1;
						tx_data  <= tx_word_hi_lat;
						tx_sof   <= 1'b0;
						tx_eof   <= (dma_words_left == 12'd1);
						if (dma_words_left == 12'd1) begin
							tx_block    <= 1'b1;
							tx_watchdog <= 12'd0;
							last_tx_wr  <= 13'd0;
							if (cur_mode == 4'hC || cur_mode == 4'hD)
								regs[REG_5_TXSIZE] <= 16'd0;
							fsm <= ST_IDLE;
						end else begin
							dma_words_left <= dma_words_left - 12'd1;
							dma_word_idx   <= dma_word_idx + 12'd1;
							dma_ram_ptr    <= (dma_ram_ptr + 13'd1) & dma_ram_mask;
							pb_addr        <= (dma_ram_ptr + 13'd1) & dma_ram_mask;
							fsm            <= ST_TX_WORD_REQ;
						end
					end
				end

				default: fsm <= ST_IDLE;
			endcase

			// 6. 68000 Register Writes (CPU wins)
			if (reg_cs && reg_we) begin
				regs[reg_addr] <= reg_din;
				if (reg_addr == REG_0_STATUS && reg_din == 16'd0)
					regs[REG_0_STATUS] <= 16'h0004;
				if (reg_addr == REG_1_MODE && reg_din >= 16'h000f)
					regs[REG_1_MODE] <= {12'd0, reg_din[3:0]};
				if (cur_mode == 4'hF && reg_addr == REG_3_START)
					reg_f3_byte <= reg_din[1];
				if (reg_addr == REG_1_MODE && reg_din[3:0] == 4'h9 && last_tx_wr != 13'd0)
					tx_block <= 1'b0;
				if (reg_addr == REG_2_CONTROL && reg_din == 16'h0003)
					tx_block <= 1'b0;
				if (reg_addr == REG_5_TXSIZE && reg_din != 16'd0)
					tx_block <= 1'b0;
				if (cur_mode == 4'h8 && reg_addr == REG_2_CONTROL) begin
					if (reg_din == 16'h0001) last_tx_wr <= 13'd0;
					else if (reg_din == 16'h0003) regs[REG_5_TXSIZE] <= {3'd0, last_tx_wr} + 16'd2;
				end
			end
		end
	end
endmodule

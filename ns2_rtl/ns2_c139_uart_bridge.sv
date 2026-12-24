// Namco C139 <-> MiSTer HPS UART Bridge (SLIP-framed byte stream)
// Connects ns2_c139's framed TX/RX byte stream to DE10-Nano UART_TXD / UART_RXD
// (/dev/ttyS1 on HPS Linux) for zero-patch MiSTer internet multiplayer via dirtfox-netd.
//
// SLIP Framing (RFC 1055):
//   0xC0 = END (frame delimiter; also sent before SOF to resync cleanly)
//   0xDB 0xDC = escaped 0xC0
//   0xDB 0xDD = escaped 0xDB
// Default baud: 49.152 MHz / 53 = 927,396 baud (~0.6% from 921,600 baud, well within +/-2% UART tolerance).
// (Also works at 115,200 baud with BAUD_DIV = 427.)

module ns2_c139_uart_bridge #(
	parameter [15:0] BAUD_DIV = 16'd53  // ~921,600 baud @ 49.152 MHz
) (
	input            clk,
	input            reset,

	// From ns2_c139 TX stream
	input            c139_tx_valid,
	output reg       c139_tx_ready,
	input      [7:0] c139_tx_data,
	input            c139_tx_sof,
	input            c139_tx_eof,

	// To ns2_c139 RX stream
	output reg       c139_rx_valid,
	input            c139_rx_ready,
	output reg [7:0] c139_rx_data,
	output reg       c139_rx_sof,
	output reg       c139_rx_eof,

	// Physical UART pins to MiSTer HPS (/dev/ttyS1)
	output reg       uart_txd,
	input            uart_rxd
);
	localparam [7:0] SLIP_END     = 8'hC0;
	localparam [7:0] SLIP_ESC     = 8'hDB;
	localparam [7:0] SLIP_ESC_END = 8'hDC;
	localparam [7:0] SLIP_ESC_ESC = 8'hDD;

	// ------------------------------------------------------------------
	// UART Transmitter (8N1)
	// ------------------------------------------------------------------
	reg        utx_busy;
	reg [15:0] utx_cnt;
	reg [3:0]  utx_bit;
	reg [9:0]  utx_shift;
	reg        utx_go;
	reg [7:0]  utx_byte;

	always @(posedge clk) begin
		if (reset) begin
			uart_txd  <= 1'b1;
			utx_busy  <= 1'b0;
			utx_cnt   <= 16'd0;
			utx_bit   <= 4'd0;
			utx_shift <= 10'h3FF;
		end else if (!utx_busy) begin
			uart_txd <= 1'b1;
			if (utx_go) begin
				utx_shift <= {1'b1, utx_byte, 1'b0};
				utx_busy  <= 1'b1;
				utx_bit   <= 4'd0;
				utx_cnt   <= BAUD_DIV - 16'd1;
			end
		end else begin
			uart_txd <= utx_shift[0];
			if (utx_cnt == 16'd0) begin
				utx_cnt   <= BAUD_DIV - 16'd1;
				utx_shift <= {1'b1, utx_shift[9:1]};
				if (utx_bit == 4'd9)
					utx_busy <= 1'b0;
				else
					utx_bit <= utx_bit + 4'd1;
			end else begin
				utx_cnt <= utx_cnt - 16'd1;
			end
		end
	end

	// SLIP TX encoder FSM
	localparam [2:0] TX_IDLE = 3'd0, TX_SOF_END = 3'd1, TX_DATA = 3'd2, TX_ESC2 = 3'd3, TX_EOF_END = 3'd4;
	reg [2:0] tx_st;
	reg [7:0] tx_lat;
	reg       tx_lat_eof;

	always @(posedge clk) begin
		utx_go        <= 1'b0;
		c139_tx_ready <= 1'b0;
		if (reset) begin
			tx_st      <= TX_IDLE;
			tx_lat     <= 8'd0;
			tx_lat_eof <= 1'b0;
		end else begin
			case (tx_st)
				TX_IDLE: begin
					if (c139_tx_valid && !utx_busy && !utx_go) begin
						c139_tx_ready <= 1'b1;
						tx_lat        <= c139_tx_data;
						tx_lat_eof    <= c139_tx_eof;
						if (c139_tx_sof) begin
							utx_byte <= SLIP_END;
							utx_go   <= 1'b1;
							tx_st    <= TX_SOF_END;
						end else begin
							tx_st    <= TX_DATA;
						end
					end
				end
				TX_SOF_END: if (!utx_busy && !utx_go) tx_st <= TX_DATA;
				TX_DATA: if (!utx_busy && !utx_go) begin
					if (tx_lat == SLIP_END || tx_lat == SLIP_ESC) begin
						utx_byte <= SLIP_ESC;
						utx_go   <= 1'b1;
						tx_st    <= TX_ESC2;
					end else begin
						utx_byte <= tx_lat;
						utx_go   <= 1'b1;
						tx_st    <= tx_lat_eof ? TX_EOF_END : TX_IDLE;
					end
				end
				TX_ESC2: if (!utx_busy && !utx_go) begin
					utx_byte <= (tx_lat == SLIP_END) ? SLIP_ESC_END : SLIP_ESC_ESC;
					utx_go   <= 1'b1;
					tx_st    <= tx_lat_eof ? TX_EOF_END : TX_IDLE;
				end
				TX_EOF_END: if (!utx_busy && !utx_go) begin
					utx_byte <= SLIP_END;
					utx_go   <= 1'b1;
					tx_st    <= TX_IDLE;
				end
				default: tx_st <= TX_IDLE;
			endcase
		end
	end

	// ------------------------------------------------------------------
	// UART Receiver (8N1) + SLIP RX Decoder
	// ------------------------------------------------------------------
	reg [2:0]  rxd_sync;
	reg        urx_busy;
	reg [15:0] urx_cnt;
	reg [3:0]  urx_bit;
	reg [7:0]  urx_shift;
	reg        urx_valid;
	reg [7:0]  urx_byte;

	always @(posedge clk) begin
		urx_valid <= 1'b0;
		if (reset) begin
			rxd_sync  <= 3'b111;
			urx_busy  <= 1'b0;
			urx_cnt   <= 16'd0;
			urx_bit   <= 4'd0;
			urx_shift <= 8'd0;
			urx_byte  <= 8'd0;
		end else begin
			rxd_sync <= {rxd_sync[1:0], uart_rxd};
			if (!urx_busy) begin
				if (rxd_sync[2] && !rxd_sync[1]) begin // start bit falling edge
					urx_busy <= 1'b1;
					urx_bit  <= 4'd0;
					urx_cnt  <= {1'b0, BAUD_DIV[15:1]} + BAUD_DIV - 16'd1; // mid of bit 0
				end
			end else if (urx_cnt == 16'd0) begin
				if (urx_bit == 4'd8) begin
					urx_busy  <= 1'b0;
					if (rxd_sync[2]) begin // valid stop bit
						urx_valid <= 1'b1;
						urx_byte  <= urx_shift;
					end
				end else begin
					urx_shift <= {rxd_sync[2], urx_shift[7:1]};
					urx_bit   <= urx_bit + 4'd1;
					urx_cnt   <= BAUD_DIV - 16'd1;
				end
			end else begin
				urx_cnt <= urx_cnt - 16'd1;
			end
		end
	end

	// SLIP RX decoder -> 1-byte lookahead so EOF rides on the last payload byte
	reg       slip_esc;
	reg       hold_valid;
	reg [7:0] hold_byte;
	reg       hold_sof;

	always @(posedge clk) begin
		if (c139_rx_valid && c139_rx_ready)
			c139_rx_valid <= 1'b0;

		if (reset) begin
			slip_esc      <= 1'b0;
			hold_valid    <= 1'b0;
			hold_byte     <= 8'd0;
			hold_sof      <= 1'b0;
			c139_rx_valid <= 1'b0;
			c139_rx_data  <= 8'd0;
			c139_rx_sof   <= 1'b0;
			c139_rx_eof   <= 1'b0;
		end else if (urx_valid) begin
			if (urx_byte == SLIP_END) begin
				slip_esc <= 1'b0;
				if (hold_valid) begin
					// Emit final held byte with EOF=1
					c139_rx_valid <= 1'b1;
					c139_rx_data  <= hold_byte;
					c139_rx_sof   <= hold_sof;
					c139_rx_eof   <= 1'b1;
					hold_valid    <= 1'b0;
				end
			end else if (urx_byte == SLIP_ESC) begin
				slip_esc <= 1'b1;
			end else begin
				reg [7:0] dec;
				dec = slip_esc ? ((urx_byte == SLIP_ESC_END) ? SLIP_END :
				                  (urx_byte == SLIP_ESC_ESC) ? SLIP_ESC : urx_byte)
				               : urx_byte;
				slip_esc <= 1'b0;
				if (hold_valid) begin
					c139_rx_valid <= 1'b1;
					c139_rx_data  <= hold_byte;
					c139_rx_sof   <= hold_sof;
					c139_rx_eof   <= 1'b0;
					hold_byte     <= dec;
					hold_sof      <= 1'b0;
				end else begin
					hold_valid    <= 1'b1;
					hold_byte     <= dec;
					hold_sof      <= 1'b1;
				end
			end
		end
	end
endmodule

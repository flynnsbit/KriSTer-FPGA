// KV260 Dirt Fox DisplayPort/HDMI split Left/Right 48 kHz stereo audio.
//
// Per cabinet: YM2151 (jt51, 55.93 kHz) and C140 (21.333 kHz) each through the
// MiSTer ns2_fir4 anti-imaging interpolator, then mixed with the MiSTer gains
// (cfg bytes 36/37, defaults C140 96/128, YM 102/128) and saturated to 16 bit,
// exactly as NamcoS2.sv does.
//
// Routing (audio_mode):
//   0 = split  : DP Left  = Cab 0 mono ((L+R)/2), DP Right = Cab 1 mono
//   1 = blend  : DP Left  = (Cab0 L + Cab1 L)/2, DP Right = (Cab0 R + Cab1 R)/2
// audio_mute forces silence. audio_test replaces the game audio with PL test
// tones: Left 1 kHz square (Cab 0 path), Right 500 Hz square (Cab 1 path).
//
// Output: IEC 60958 / AES3 32-bit subframes on the ZynqMP DP live audio port
//   tdata[3:0]   preamble 0001 = B (left, start of 192-frame block)
//                        0010 = M (left), 0011 = W (right)
//   tdata[27:4]  24-bit sample word, 16-bit PCM in [27:12]
//   tdata[28] V=0 (valid), [29] U=0, [30] C = channel status bit, [31] P even parity
//   tid = 0 for the left subframe, 1 for the right subframe (channel ID)
// One stereo frame every 512 clk_aud cycles = 48 kHz (clk_aud = 24.576 MHz).
//
// CDC: clk_aud is clk_sys / 2 (BUFGCE_DIV), so both are synchronous. The
// 48 kHz tick is made in clk_sys (every 1024 clocks) and the mixed samples are
// latched on it; clk_aud samples the held values mid-period.
module kv260_dp_audio (
	input                    clk_sys,
	input                    rst_sys,
	input                    clk_aud,       // 24.576 MHz

	input  signed [15:0]     cab0_ym_l, cab0_ym_r,
	input                    cab0_ym_sample,
	input  signed [15:0]     cab0_c140_l, cab0_c140_r,
	input                    cab0_c140_sample,
	input  signed [15:0]     cab1_ym_l, cab1_ym_r,
	input                    cab1_ym_sample,
	input  signed [15:0]     cab1_c140_l, cab1_c140_r,
	input                    cab1_c140_sample,
	input      [7:0]         cfg_g_c140,    // 0 -> 96
	input      [7:0]         cfg_g_ym,      // 0 -> 102

	input                    audio_mode,
	input                    audio_mute,
	input                    audio_test,
	input                    audio_mute_cab0,
	input                    audio_mute_cab1,

	output reg [31:0]        dp_s_axis_audio_tdata,
	output reg [7:0]         dp_s_axis_audio_tid,
	output reg               dp_s_axis_audio_tvalid,
	input                    dp_s_axis_audio_tready,

	// debug (clk_sys domain)
	output reg [15:0]        peak_cab0,     // peak |mono| since last peak_clr
	output reg [15:0]        peak_cab1,
	input                    peak_clr,      // pulse (clk_sys)
	output reg [15:0]        frames_cnt,    // 48 kHz frames sent (wraps)
	output reg [7:0]         drop_cnt,      // frames dropped (tready low)
	output reg [7:0]         stall_cnt,     // cycles with tvalid && !tready (sat)

	// 2048-frame 48 kHz stereo S16_LE PCM FIFO (clk_sys domain, for PS ALSA DPDMA playback)
	input                    pcm_fifo_clr,
	input                    pcm_fifo_pop,
	output reg [31:0]        pcm_fifo_dout,
	output     [11:0]        pcm_fifo_count,
	output                   pcm_fifo_empty,
	output                   pcm_fifo_full,
	output reg [7:0]         pcm_fifo_ovf
);
	// ------------------------------------------------------------------
	// MiSTer-identical per-cabinet mix (clk_sys)
	// ------------------------------------------------------------------
	wire signed [15:0] c0_c140f_l, c0_c140f_r, c0_ymf_l, c0_ymf_r;
	wire signed [15:0] c1_c140f_l, c1_c140f_r, c1_ymf_l, c1_ymf_r;

	reg c0_ym_d, c1_ym_d;
	always @(posedge clk_sys) begin
		c0_ym_d <= cab0_ym_sample;
		c1_ym_d <= cab1_ym_sample;
	end

	ns2_fir4 #(.CHIP(0), .SPACE(12'd576)) c0_c140_fir (.clk(clk_sys), .reset(rst_sys), .in_stb(cab0_c140_sample),
		.in_l(cab0_c140_l), .in_r(cab0_c140_r), .out_l(c0_c140f_l), .out_r(c0_c140f_r));
	ns2_fir4 #(.CHIP(1), .SPACE(12'd219)) c0_ym_fir (.clk(clk_sys), .reset(rst_sys), .in_stb(cab0_ym_sample && !c0_ym_d),
		.in_l(cab0_ym_l), .in_r(cab0_ym_r), .out_l(c0_ymf_l), .out_r(c0_ymf_r));
	ns2_fir4 #(.CHIP(0), .SPACE(12'd576)) c1_c140_fir (.clk(clk_sys), .reset(rst_sys), .in_stb(cab1_c140_sample),
		.in_l(cab1_c140_l), .in_r(cab1_c140_r), .out_l(c1_c140f_l), .out_r(c1_c140f_r));
	ns2_fir4 #(.CHIP(1), .SPACE(12'd219)) c1_ym_fir (.clk(clk_sys), .reset(rst_sys), .in_stb(cab1_ym_sample && !c1_ym_d),
		.in_l(cab1_ym_l), .in_r(cab1_ym_r), .out_l(c1_ymf_l), .out_r(c1_ymf_r));

	wire [7:0] g_c140 = cfg_g_c140 != 8'd0 ? cfg_g_c140 : 8'd96;
	wire [7:0] g_ym   = cfg_g_ym   != 8'd0 ? cfg_g_ym   : 8'd102;

	function automatic signed [15:0] sat18(input signed [17:0] v);
		sat18 = v > 18'sd32767 ? 16'sh7fff : v < -18'sd32768 ? -16'sh8000 : v[15:0];
	endfunction

	reg signed [24:0] c0_ym_pl, c0_ym_pr, c0_c_pl, c0_c_pr;
	reg signed [24:0] c1_ym_pl, c1_ym_pr, c1_c_pl, c1_c_pr;
	reg signed [17:0] c0_mix_l, c0_mix_r, c1_mix_l, c1_mix_r;
	reg signed [15:0] c0_l, c0_r, c1_l, c1_r;
	always @(posedge clk_sys) begin
		c0_ym_pl <= c0_ymf_l * $signed({1'b0, g_ym});   c0_ym_pr <= c0_ymf_r * $signed({1'b0, g_ym});
		c0_c_pl  <= c0_c140f_l * $signed({1'b0, g_c140}); c0_c_pr <= c0_c140f_r * $signed({1'b0, g_c140});
		c1_ym_pl <= c1_ymf_l * $signed({1'b0, g_ym});   c1_ym_pr <= c1_ymf_r * $signed({1'b0, g_ym});
		c1_c_pl  <= c1_c140f_l * $signed({1'b0, g_c140}); c1_c_pr <= c1_c140f_r * $signed({1'b0, g_c140});
		c0_mix_l <= 18'(c0_ym_pl >>> 7) + 18'(c0_c_pl >>> 7);
		c0_mix_r <= 18'(c0_ym_pr >>> 7) + 18'(c0_c_pr >>> 7);
		c1_mix_l <= 18'(c1_ym_pl >>> 7) + 18'(c1_c_pl >>> 7);
		c1_mix_r <= 18'(c1_ym_pr >>> 7) + 18'(c1_c_pr >>> 7);
		c0_l <= sat18(c0_mix_l); c0_r <= sat18(c0_mix_r);
		c1_l <= sat18(c1_mix_l); c1_r <= sat18(c1_mix_r);
	end

	wire signed [16:0] c0_mono_s = {c0_l[15], c0_l} + {c0_r[15], c0_r};
	wire signed [16:0] c1_mono_s = {c1_l[15], c1_l} + {c1_r[15], c1_r};
	wire signed [15:0] c0_mono = c0_mono_s[16:1];
	wire signed [15:0] c1_mono = c1_mono_s[16:1];
	wire signed [16:0] bl_l_s = {c0_l[15], c0_l} + {c1_l[15], c1_l};
	wire signed [16:0] bl_r_s = {c0_r[15], c0_r} + {c1_r[15], c1_r};

	// test tones: 48 samples per period
	reg [9:0] tick_cnt;
	wire      tick = (tick_cnt == 10'd1023);
	reg [5:0] t1k, t500;
	always @(posedge clk_sys) begin
		if (rst_sys) begin
			tick_cnt <= 10'd0; t1k <= 6'd0; t500 <= 6'd0;
		end else begin
			tick_cnt <= tick_cnt + 10'd1;
			if (tick) begin
				t1k  <= (t1k  == 6'd47) ? 6'd0 : t1k + 6'd1;
				t500 <= (t500 == 6'd47) ? 6'd0 : t500 + 6'd1;
			end
		end
	end
	wire signed [15:0] tone_1k = (t1k  < 6'd24) ?  16'sd8192 : -16'sd8192;   // 1 kHz
	// 500 Hz: period 96 samples -> use a separate divider
	reg t500_half;
	wire signed [15:0] tone_500 = (t500 < 6'd24) ? (t500_half ? -16'sd8192 : 16'sd8192)
	                                            : (t500_half ?  16'sd8192 : -16'sd8192);
	always @(posedge clk_sys) begin
		if (rst_sys) t500_half <= 1'b0;
		else if (tick && t500 == 6'd47) t500_half <= ~t500_half;
	end

	// per-cabinet mute gating
	wire signed [15:0] c0_l_m    = audio_mute_cab0 ? 16'sd0 : c0_l;
	wire signed [15:0] c0_r_m    = audio_mute_cab0 ? 16'sd0 : c0_r;
	wire signed [15:0] c1_l_m    = audio_mute_cab1 ? 16'sd0 : c1_l;
	wire signed [15:0] c1_r_m    = audio_mute_cab1 ? 16'sd0 : c1_r;
	wire signed [15:0] c0_mono_m = audio_mute_cab0 ? 16'sd0 : c0_mono;
	wire signed [15:0] c1_mono_m = audio_mute_cab1 ? 16'sd0 : c1_mono;
	wire signed [16:0] bl_l_m    = {c0_l_m[15], c0_l_m} + {c1_l_m[15], c1_l_m};
	wire signed [16:0] bl_r_m    = {c0_r_m[15], c0_r_m} + {c1_r_m[15], c1_r_m};

	// route
	reg signed [15:0] out_l_c, out_r_c;
	always @(*) begin
		if (audio_mute) begin
			out_l_c = 16'sd0; out_r_c = 16'sd0;
		end else if (audio_test) begin
			out_l_c = audio_mute_cab0 ? 16'sd0 : tone_1k;
			out_r_c = audio_mute_cab1 ? 16'sd0 : tone_500;
		end else if (!audio_mode) begin
			out_l_c = c0_mono_m; out_r_c = c1_mono_m;
		end else begin
			out_l_c = bl_l_m[16:1]; out_r_c = bl_r_m[16:1];
		end
	end

	// latch on the 48 kHz tick (held stable for 1024 clk_sys = 512 clk_aud)
	reg signed [15:0] hold_l, hold_r;
	always @(posedge clk_sys) begin
		if (rst_sys) begin
			hold_l <= 16'sd0; hold_r <= 16'sd0;
		end else if (tick) begin
			hold_l <= out_l_c; hold_r <= out_r_c;
		end
	end

	// 2048-frame 48 kHz stereo S16_LE PCM FIFO (clk_sys domain, FWFT, 2x RAMB36E2)
	// Word layout: [15:0] = Left (Cab 0), [31:16] = Right (Cab 1) -> matches ALSA S16_LE 2ch
	(* ram_style = "block" *) reg [31:0] pcm_mem [0:2047];
	reg [10:0] pcm_wr_ptr, pcm_rd_ptr;
	reg [11:0] pcm_cnt;
	wire [31:0] pcm_wr_word = {out_r_c, out_l_c};
	assign pcm_fifo_count = pcm_cnt;
	assign pcm_fifo_empty = (pcm_cnt == 12'd0);
	assign pcm_fifo_full  = (pcm_cnt == 12'd2048);

	wire pcm_do_wr  = tick && !pcm_fifo_full;
	wire pcm_do_pop = pcm_fifo_pop && !pcm_fifo_empty;
	wire [10:0] pcm_rd_next = pcm_rd_ptr + 11'd1;

	always @(posedge clk_sys) begin
		if (rst_sys || pcm_fifo_clr) begin
			pcm_wr_ptr    <= 11'd0;
			pcm_rd_ptr    <= 11'd0;
			pcm_cnt       <= 12'd0;
			pcm_fifo_dout <= 32'd0;
			pcm_fifo_ovf  <= 8'd0;
		end else begin
			if (tick && pcm_fifo_full && pcm_fifo_ovf != 8'hFF)
				pcm_fifo_ovf <= pcm_fifo_ovf + 8'd1;

			if (pcm_do_wr) begin
				pcm_mem[pcm_wr_ptr] <= pcm_wr_word;
				pcm_wr_ptr <= pcm_wr_ptr + 11'd1;
			end

			if (pcm_do_pop)
				pcm_rd_ptr <= pcm_rd_next;

			case ({pcm_do_wr, pcm_do_pop})
				2'b10: pcm_cnt <= pcm_cnt + 12'd1;
				2'b01: pcm_cnt <= pcm_cnt - 12'd1;
				default: ;
			endcase

			// FWFT output register (zero read-during-write collision)
			if (pcm_fifo_empty && pcm_do_wr) begin
				pcm_fifo_dout <= pcm_wr_word;
			end else if (pcm_do_pop) begin
				if (pcm_cnt == 12'd1 && pcm_do_wr)
					pcm_fifo_dout <= pcm_wr_word;
				else if (pcm_cnt > 12'd1)
					pcm_fifo_dout <= pcm_mem[pcm_rd_next];
				else
					pcm_fifo_dout <= 32'd0;
			end
		end
	end

	// peaks of the cabinet mono mixes
	wire [15:0] c0_abs = c0_mono[15] ? (~c0_mono + 16'd1) : c0_mono;
	wire [15:0] c1_abs = c1_mono[15] ? (~c1_mono + 16'd1) : c1_mono;
	always @(posedge clk_sys) begin
		if (rst_sys) begin
			peak_cab0 <= 16'd0; peak_cab1 <= 16'd0;
		end else if (peak_clr) begin
			peak_cab0 <= c0_abs; peak_cab1 <= c1_abs;
		end else begin
			if (c0_abs > peak_cab0) peak_cab0 <= c0_abs;
			if (c1_abs > peak_cab1) peak_cab1 <= c1_abs;
		end
	end

	// ------------------------------------------------------------------
	// clk_aud domain. hold_l/hold_r change just after the clk_sys edge where
	// tick_cnt became 0. Toggle a flag there; clk_aud syncs it (3 FF) and
	// samples the held values ~500 clk_sys clocks later, mid-period.
	// ------------------------------------------------------------------
	reg tgl;
	always @(posedge clk_sys) begin
		if (rst_sys) tgl <= 1'b0;
		else if (tick_cnt == 10'd0) tgl <= ~tgl;
	end
	(* ASYNC_REG = "TRUE" *) reg [2:0] tgl_a;
	initial tgl_a = 3'd0;
	always @(posedge clk_aud) tgl_a <= {tgl_a[1:0], tgl};
	wire tgl_evt = tgl_a[2] ^ tgl_a[1];
	reg [8:0] dly;
	reg       dly_run;
	initial begin dly = 9'd0; dly_run = 1'b0; end
	always @(posedge clk_aud) begin
		if (tgl_evt) begin dly <= 9'd0; dly_run <= 1'b1; end
		else if (dly_run) dly <= dly + 9'd1;
	end
	wire aud_sample_stb = dly_run && (dly == 9'd250);

	reg signed [15:0] a_l, a_r;
	reg        a_new;
	always @(posedge clk_aud) begin
		a_new <= aud_sample_stb;
		if (aud_sample_stb) begin
			a_l <= hold_l;
			a_r <= hold_r;
		end
	end

	// channel status (consumer, LPCM, 48 kHz): byte 3 bits 24..27 = 0100
	reg [7:0] frm;            // 0..191
	wire      cs_bit_l, cs_bit_r;
	// both channels: bit 24..27 = 0100 -> bit 26 set
	assign cs_bit_l = (frm == 8'd25);
	assign cs_bit_r = (frm == 8'd25);

	localparam [3:0] PRE_B = 4'b0001, PRE_M = 4'b0010, PRE_W = 4'b0011;

	function automatic [31:0] subframe(input [3:0] pre, input signed [15:0] s, input c);
		reg [31:0] w;
		begin
			w = {1'b0, c, 1'b0, 1'b0, s, 8'd0, pre};
			w[31] = ^w[30:4];
			subframe = w;
		end
	endfunction

	// Output: TREADY-paced (as in the proven KV260 z486/MD live-audio packetizer).
	// A subframe is offered continuously; the DP live-audio port asserts TREADY
	// only in its own acceptance windows, so offering data only around our own
	// 48 kHz tick misses most windows (measured ~15k frames/s on hardware).
	// Left then right alternate on each handshake; samples are the latest held pair.
	reg        chan;          // 0 = left subframe offered, 1 = right
	reg [31:0] w_l_c, w_r_c;
	always @(*) begin
		w_l_c = subframe((frm == 8'd0) ? PRE_B : PRE_M, a_l, cs_bit_l);
		w_r_c = subframe(PRE_W, a_r, cs_bit_r);
	end
	reg started;
	always @(posedge clk_aud) begin
		if (rst_sys) begin
			chan <= 1'b0; frm <= 8'd0; started <= 1'b0;
			dp_s_axis_audio_tvalid <= 1'b0; dp_s_axis_audio_tdata <= 32'd0; dp_s_axis_audio_tid <= 8'd0;
			frames_cnt <= 16'd0; drop_cnt <= 8'd0; stall_cnt <= 8'd0;
		end else begin
			if (dp_s_axis_audio_tvalid && !dp_s_axis_audio_tready && stall_cnt != 8'hFF)
				stall_cnt <= stall_cnt + 8'd1;
			if (!started && a_new) begin
				started <= 1'b1;
				dp_s_axis_audio_tvalid <= 1'b1;
				dp_s_axis_audio_tdata  <= subframe(PRE_B, a_l, 1'b0);
				dp_s_axis_audio_tid    <= 8'd0;
				chan <= 1'b0;
			end else if (started && dp_s_axis_audio_tready) begin
				// offered subframe accepted this cycle; present the next one
				if (a_new && drop_cnt != 8'hFF) drop_cnt <= drop_cnt + 8'd1; // debug: accepted while a newer 48 kHz sample arrived
				if (!chan) begin
					chan <= 1'b1;
					dp_s_axis_audio_tdata <= w_r_c;
					dp_s_axis_audio_tid   <= 8'd1;
				end else begin
					chan <= 1'b0;
					frm  <= (frm == 8'd191) ? 8'd0 : frm + 8'd1;
					dp_s_axis_audio_tdata <= subframe((frm == 8'd191) ? PRE_B : PRE_M, a_l, ((frm == 8'd191) ? 1'b0 : ((frm + 8'd1) == 8'd25)));
					dp_s_axis_audio_tid   <= 8'd0;
					frames_cnt <= frames_cnt + 16'd1;
				end
			// else: hold the offered subframe stable while TREADY is low (AXI-Stream rule)
			end
		end
	end
endmodule

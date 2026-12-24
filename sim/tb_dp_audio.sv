// Unit test wrapper for kv260_dp_audio: drives synthetic YM/C140 sources.
module tb_dp_audio (
	input clk_sys,
	input rst_sys,
	input clk_aud,
	input signed [15:0] c0_ym, c0_c140, c1_ym, c1_c140,
	input c0_ym_stb, c0_c140_stb, c1_ym_stb, c1_c140_stb,
	input audio_mode, audio_mute, audio_test,
	input tready,
	input peak_clr,
	output [31:0] tdata,
	output [7:0] tid,
	output tvalid,
	output [15:0] peak0, peak1, frames,
	output [7:0] drops, stalls,
	input pcm_fifo_clr, pcm_fifo_pop,
	output [31:0] pcm_fifo_dout,
	output [11:0] pcm_fifo_count,
	output pcm_fifo_empty, pcm_fifo_full,
	output [7:0] pcm_fifo_ovf
);
	kv260_dp_audio dut (
		.clk_sys(clk_sys), .rst_sys(rst_sys), .clk_aud(clk_aud),
		.cab0_ym_l(c0_ym), .cab0_ym_r(c0_ym), .cab0_ym_sample(c0_ym_stb),
		.cab0_c140_l(c0_c140), .cab0_c140_r(c0_c140), .cab0_c140_sample(c0_c140_stb),
		.cab1_ym_l(c1_ym), .cab1_ym_r(c1_ym), .cab1_ym_sample(c1_ym_stb),
		.cab1_c140_l(c1_c140), .cab1_c140_r(c1_c140), .cab1_c140_sample(c1_c140_stb),
		.cfg_g_c140(8'd0), .cfg_g_ym(8'd0),
		.audio_mode(audio_mode), .audio_mute(audio_mute), .audio_test(audio_test), .audio_mute_cab0(1'b0), .audio_mute_cab1(1'b0),
		.dp_s_axis_audio_tdata(tdata), .dp_s_axis_audio_tid(tid),
		.dp_s_axis_audio_tvalid(tvalid), .dp_s_axis_audio_tready(tready),
		.peak_cab0(peak0), .peak_cab1(peak1), .peak_clr(peak_clr),
		.frames_cnt(frames), .drop_cnt(drops), .stall_cnt(stalls),
		.pcm_fifo_clr(pcm_fifo_clr), .pcm_fifo_pop(pcm_fifo_pop),
		.pcm_fifo_dout(pcm_fifo_dout), .pcm_fifo_count(pcm_fifo_count),
		.pcm_fifo_empty(pcm_fifo_empty), .pcm_fifo_full(pcm_fifo_full),
		.pcm_fifo_ovf(pcm_fifo_ovf)
	);
endmodule

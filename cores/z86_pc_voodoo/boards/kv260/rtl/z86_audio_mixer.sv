module z86_audio_mixer (
    input  wire        clk,
    input  wire        reset,
    input  wire        aclk,
    input  wire        aresetn,
    input  wire        audio_aresetn,
    input  wire        audio_run,
    input  wire        speaker_out,
    input  wire        sbp,
    input  wire  [1:0] vol_spk,
    input  wire  [4:0] vol_master_l,
    input  wire  [4:0] vol_master_r,
    input  wire  [4:0] vol_voice_l,
    input  wire  [4:0] vol_voice_r,
    input  wire  [4:0] vol_midi_l,
    input  wire  [4:0] vol_midi_r,
    input  wire  [4:0] vol_cd_l,
    input  wire  [4:0] vol_cd_r,
    input  wire        vol_cd_en_l,
    input  wire        vol_cd_en_r,
    input  wire  [8:0] sample_cms_l,
    input  wire  [8:0] sample_cms_r,
    input  wire [15:0] sample_sb_l,
    input  wire [15:0] sample_sb_r,
    input  wire [15:0] sample_opl_l,
    input  wire [15:0] sample_opl_r,
    input  wire        cdda_wr_en,
    input  wire [31:0] cdda_wr_data,
    input  wire        cdda_enable,
    input  wire        cdda_flush,
    input  wire        cdda_underrun_clr,
    input  wire        cdda_sample_pop,
    output wire [31:0] cdda_status,
    output wire [15:0] cdda_underrun_count,
    output wire [15:0] sample_l,
    output wire [15:0] sample_r
);

wire speaker_audio;
reg [16:0] speaker_sample;
reg signed [18:0] mix_sum_l;
reg signed [18:0] mix_sum_r;
reg [15:0] mix_dry_l;
reg [15:0] mix_dry_r;
reg [15:0] sample_l_r;
reg [15:0] sample_r_r;

synchronizer speaker_sync (
    .clk(clk),
    .in(speaker_out),
    .out(speaker_audio)
);

wire [15:0] cdda_fifo_l;
wire [15:0] cdda_fifo_r;

z86_cdda_fifo #(.ADDR_BITS(12)) cdda_fifo (
    .aclk(aclk),
    .aresetn(aresetn),
    .wr_en(cdda_wr_en),
    .wr_data(cdda_wr_data),
    .ctrl_enable(cdda_enable),
    .ctrl_flush_pulse(cdda_flush),
    .ctrl_underrun_clr_pulse(cdda_underrun_clr),
    .status_out(cdda_status),
    .underrun_count_out(cdda_underrun_count),
    .audio_clk(clk),
    .audio_aresetn(audio_aresetn),
    .audio_run(audio_run),
    .sample_pop(cdda_sample_pop),
    .sample_l(cdda_fifo_l),
    .sample_r(cdda_fifo_r)
);

wire [15:0] cdda_in_l = vol_cd_en_l ? cdda_fifo_l : 16'd0;
wire [15:0] cdda_in_r = vol_cd_en_r ? cdda_fifo_r : 16'd0;

wire [15:0] master_l;
wire [15:0] master_r;
wire [15:0] sb_l;
wire [15:0] sb_r;
wire [15:0] opl_l;
wire [15:0] opl_r;
wire [15:0] cd_l;
wire [15:0] cd_r;
wire volume_valid;

// Time-multiplexes a single DSP48 across 8 channels (8 cycles = 325 ns @ 24.576 MHz).
sb_volume #(.NUM_CH(8), .SAMPLE_WIDTH(16)) volume (
    .clk(clk),
    .sbp(sbp),
    .volumes_in({vol_master_l, vol_master_r,
                 vol_voice_l,  vol_voice_r,
                 vol_midi_l,   vol_midi_r,
                 vol_cd_l,     vol_cd_r}),
    .samples_in({mix_dry_l,    mix_dry_r,
                 sample_sb_l,  sample_sb_r,
                 sample_opl_l, sample_opl_r,
                 cdda_in_l,    cdda_in_r}),
    .samples_out({master_l, master_r,
                  sb_l,     sb_r,
                  opl_l,    opl_r,
                  cd_l,     cd_r}),
    .valid(volume_valid)
);

always @(posedge clk) begin
    if (reset) begin
        speaker_sample <= 17'd0;
        mix_sum_l <= 19'sd0;
        mix_sum_r <= 19'sd0;
        mix_dry_l <= 16'd0;
        mix_dry_r <= 16'd0;
        sample_l_r <= 16'd0;
        sample_r_r <= 16'd0;
    end else begin
        speaker_sample <= ({5'd0, speaker_audio, 11'd0} >> ~vol_spk);

        if (volume_valid) begin
            sample_l_r <= master_l;
            sample_r_r <= master_r;
            mix_sum_l <= $signed({2'b00, speaker_sample})
                       + $signed({5'b00000, sample_cms_l, sample_cms_l[8:4]})
                       + $signed({{3{sb_l[15]}}, sb_l})
                       + $signed({{3{opl_l[15]}}, opl_l})
                       + $signed({{3{cd_l[15]}}, cd_l});
            mix_sum_r <= $signed({2'b00, speaker_sample})
                       + $signed({5'b00000, sample_cms_r, sample_cms_r[8:4]})
                       + $signed({{3{sb_r[15]}}, sb_r})
                       + $signed({{3{opl_r[15]}}, opl_r})
                       + $signed({{3{cd_r[15]}}, cd_r});
        end

        if (mix_sum_l > 19'sd32767)
            mix_dry_l <= 16'h7fff;
        else if (mix_sum_l < -19'sd32768)
            mix_dry_l <= 16'h8000;
        else
            mix_dry_l <= mix_sum_l[15:0];

        if (mix_sum_r > 19'sd32767)
            mix_dry_r <= 16'h7fff;
        else if (mix_sum_r < -19'sd32768)
            mix_dry_r <= 16'h8000;
        else
            mix_dry_r <= mix_sum_r[15:0];
    end
end

assign sample_l = sample_l_r;
assign sample_r = sample_r_r;

endmodule

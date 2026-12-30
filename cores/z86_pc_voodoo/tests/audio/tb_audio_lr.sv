module tb_audio_lr;
    reg clk = 0;       // 100 MHz
    reg audio_clk = 0; // 24.576 MHz
    reg reset = 1;
    always #5 clk = ~clk;
    always #20 audio_clk = ~audio_clk;

    reg [15:0] sb_l = 0, sb_r = 0;
    reg        cdda_wr_en = 0;
    reg [31:0] cdda_wr_data = 0;
    reg        cdda_enable = 0;
    wire       sample_pop_aud;
    wire [15:0] mix_l, mix_r;
    wire [31:0] cdda_status;
    wire [15:0] cdda_underrun;

    // Sync sample_pop_aud (audio_clk) -> clk domain (1-cycle pulse)
    reg pop_s0 = 0, pop_s1 = 0, pop_s2 = 0;
    always @(posedge clk) begin
        pop_s0 <= sample_pop_aud; pop_s1 <= pop_s0; pop_s2 <= pop_s1;
    end
    wire pop_clk = pop_s1 & ~pop_s2;

    z86_audio_mixer u_mix (
        .clk(clk), .reset(reset),
        .aclk(clk), .aresetn(~reset),
        .audio_aresetn(~reset), .audio_run(1'b1),
        .speaker_out(1'b0), .sbp(1'b0), .vol_spk(2'b00),
        .vol_master_l(5'd31), .vol_master_r(5'd31),
        .vol_voice_l(5'd31),  .vol_voice_r(5'd31),
        .vol_midi_l(5'd0),    .vol_midi_r(5'd0),
        .vol_cd_l(5'd31),     .vol_cd_r(5'd31),
        .vol_cd_en_l(1'b1),   .vol_cd_en_r(1'b1),
        .sample_cms_l(9'd0),  .sample_cms_r(9'd0),
        .sample_sb_l(sb_l),   .sample_sb_r(sb_r),
        .sample_opl_l(16'd0), .sample_opl_r(16'd0),
        .cdda_wr_en(cdda_wr_en), .cdda_wr_data(cdda_wr_data),
        .cdda_enable(cdda_enable), .cdda_flush(1'b0), .cdda_underrun_clr(1'b0),
        .cdda_sample_pop(pop_clk),
        .cdda_status(cdda_status), .cdda_underrun_count(cdda_underrun),
        .sample_l(mix_l), .sample_r(mix_r)
    );

    wire [31:0] m_tdata;
    wire [7:0]  m_tid;
    wire        m_tvalid;
    reg         m_tready = 0;

    // Drive m_tready at 96 kHz (every 260 audio_clk cycles -> 48 kHz L+R)
    integer rdy_div = 0;
    always @(posedge audio_clk) begin
        if (reset) begin rdy_div <= 0; m_tready <= 0; end
        else if (rdy_div == 259) begin rdy_div <= 0; m_tready <= 1; end
        else begin rdy_div <= rdy_div + 1; m_tready <= 0; end
    end

    z86_dp_audio u_dp (
        .clk(audio_clk), .resetn(~reset),
        .sample_l(mix_l), .sample_r(mix_r),
        .boost(2'b00),
        .m_axis_tdata(m_tdata), .m_axis_tid(m_tid),
        .m_axis_tvalid(m_tvalid), .m_axis_tready(m_tready),
        .sample_pop(sample_pop_aud)
    );

    integer fd;
    integer s_idx = 0;
    integer sb_hold = 0;
    reg signed [15:0] cur_sb = 0;
    reg signed [15:0] cap_l = 0;
    integer cap_cnt = 0;

    // Update 11.025 kHz ZOH SB 445 Hz sine on every 4th pop_clk
    always @(posedge clk) begin
        if (reset) begin
            s_idx <= 0; sb_hold <= 0; sb_l <= 0; sb_r <= 0;
        end else if (pop_clk) begin
            if (sb_hold == 0) begin
                cur_sb = $rtoi(20000.0 * $sin(6.28318530718 * 445.0 * s_idx / 48000.0));
            end
            sb_hold <= (sb_hold == 3) ? 0 : sb_hold + 1;
            sb_l <= cur_sb;
            sb_r <= cur_sb;
            s_idx <= s_idx + 1;
        end
    end

    always @(posedge audio_clk) begin
        if (!reset && m_tvalid && m_tready) begin
            if (m_tid[0] == 1'b0) cap_l <= m_tdata[27:12];
            else begin
                $fwrite(fd, "%0d %0d %0d\n", $signed(cur_sb), $signed(cap_l), $signed(m_tdata[27:12]));
                if (cap_cnt < 8) $display("pop=%0d sb=%0d filt=%0d mixL=%0d mixR=%0d tdata=%08x", cap_cnt, $signed(sb_l), $signed(u_mix.sb_filt_l), $signed(mix_l), $signed(mix_r), m_tdata); cap_cnt <= cap_cnt + 1;
            end
        end
    end

    initial begin
        fd = $fopen("audio_lr_out.txt", "w");
        #200 reset = 0;
        wait(cap_cnt >= 1024);
        $fclose(fd);
        $display("AUDIO_SIM_DONE samples=%0d", cap_cnt);
        $finish;
    end
endmodule

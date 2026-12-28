set_clock_groups -asynchronous \
    -group [get_clocks -quiet -of_objects [get_pins -hierarchical -filter {NAME =~ */scanout/aclk}]] \
    -group [get_clocks -quiet -of_objects [get_pins -hierarchical -filter {NAME =~ */scanout/video_clk}]]

# The sound generators use handshake synchronizers and the remaining mixer
# controls use two-flop synchronizers when crossing from the system clock.
# The dedicated audio-clock MMCM is not phase-related to the system clock.
set_clock_groups -asynchronous \
    -group [get_clocks -quiet clk_pl_0] \
    -group [get_clocks -quiet clk_out1_z86_platform_audio_clk_wiz_0]

# Bound bus skew on the 13-bit Gray-coded CDC pointers and flush toggle inside
# z86_cdda_fifo below one source clock period (aclk <= 150 MHz / 6.67 ns,
# audio_clk = 24.576 MHz / 40.69 ns). Vivado enforces set_bus_skew even when
# set_clock_groups -asynchronous is active between the two clocks.
set_bus_skew \
    -from [get_cells -quiet -hierarchical -filter {IS_SEQUENTIAL && (NAME =~ */cdda_fifo/wr_ptr_gray_reg[*] || NAME =~ */cdda_fifo/wr_flush_req_reg)}] \
    -to [get_cells -quiet -hierarchical -filter {IS_SEQUENTIAL && (NAME =~ */cdda_fifo/wr_ptr_gray_sync1_reg[*] || NAME =~ */cdda_fifo/wr_flush_req_sync1_reg)}] \
    6.000

set_bus_skew \
    -from [get_cells -quiet -hierarchical -filter {IS_SEQUENTIAL && NAME =~ */cdda_fifo/rd_ptr_gray_reg[*]}] \
    -to [get_cells -quiet -hierarchical -filter {IS_SEQUENTIAL && NAME =~ */cdda_fifo/rd_ptr_gray_sync1_reg[*]}] \
    20.000

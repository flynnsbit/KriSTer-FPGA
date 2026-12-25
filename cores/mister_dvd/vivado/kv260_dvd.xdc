# KV260 timing constraints for MiSTer_DVD v0.12.0
# Async clock groups between ZynqMP PS clocks, platform MMCM clocks, and MiSTer_DVD sys_pll clocks.
set_clock_groups -asynchronous \
  -group [get_clocks -include_generated_clocks -of_objects [get_pins -hier -filter {NAME =~ */zynq_ps/pl_clk0}]] \
  -group [get_clocks -of_objects [get_pins -hier -filter {NAME =~ */u_clk/u_mmcm_sys/CLKOUT0}]] \
  -group [get_clocks -of_objects [get_pins -hier -filter {NAME =~ */u_clk/u_mmcm_dp/CLKOUT0}]] \
  -group [get_clocks -of_objects [get_pins -hier -filter {NAME =~ */u_emu/sys_pll/u_mmcm_dvd/CLKOUT0}]] \
  -group [get_clocks -of_objects [get_pins -hier -filter {NAME =~ */u_emu/sys_pll/u_mmcm_dvd/CLKOUT1}]] \
  -group [get_clocks -of_objects [get_pins -hier -filter {NAME =~ */u_emu/sys_pll/u_mmcm_dvd/CLKOUT2}]] \
  -group [get_clocks -of_objects [get_pins -hier -filter {NAME =~ */u_emu/sys_pll/u_mmcm_dvd/CLKOUT3}]]

# AMD Kria KV260 Timing Constraints for kv260_sys_top + mister_template_emu
set_clock_groups -asynchronous \
  -group [get_clocks -include_generated_clocks -of_objects [get_pins -hier -filter {NAME =~ *u_clk/u_mmcm/CLKOUT0}]] \
  -group [get_clocks -include_generated_clocks -of_objects [get_pins -hier -filter {NAME =~ *pl_clk1*}]]

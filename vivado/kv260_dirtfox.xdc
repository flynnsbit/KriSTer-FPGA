# AMD Kria KV260 Timing & Memory Constraints for Dirt Fox (Namco System 2)
set_clock_groups -asynchronous \
  -group [get_clocks -include_generated_clocks -of_objects [get_pins -hier -filter {NAME =~ *u_clk/u_mmcm/CLKOUT0}]] \
  -group [get_clocks -include_generated_clocks -of_objects [get_pins -hier -filter {NAME =~ *pl_clk1*}]]

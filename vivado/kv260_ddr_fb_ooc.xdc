# Out-of-Context timing constraints for kv260_ddr_fb on KV260 (xck26-sfvc784-2LV-c)
create_clock -period 20.000 -name clk_video  [get_ports clk_video]
create_clock -period 10.000 -name m_axi_aclk [get_ports m_axi_aclk]
create_clock -period 6.734  -name clk_out    [get_ports clk_out]

set_clock_groups -asynchronous \
  -group [get_clocks clk_video] \
  -group [get_clocks m_axi_aclk] \
  -group [get_clocks clk_out]

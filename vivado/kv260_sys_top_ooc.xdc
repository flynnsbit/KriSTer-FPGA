# Out-of-context timing constraints for kv260_sys_top (xck26-sfvc784-2LV-c)
# 100 MHz system / AXI4-Lite / HP0-HP1 DDR4 clock (tougher than 50 MHz MiSTer CLK_50M)
create_clock -name clk_sys -period 10.000 [get_ports clk_sys]
# 148.5 MHz 1080p60 DisplayPort / HDMI pixel clock
create_clock -name clk_dp  -period 6.734  [get_ports clk_dp]

# Asynchronous clock domain boundary handled inside kv260_ascal (double-buffered CDC)
set_clock_groups -asynchronous -group [get_clocks clk_sys] -group [get_clocks clk_dp]

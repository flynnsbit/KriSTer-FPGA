# Out-of-context timing constraints for kv260_latency_meter (xck26-sfvc784-2LV-c)
create_clock -name clk_sys -period 10.000 [get_ports clk_sys]
create_clock -name clk_dp  -period 6.734  [get_ports clk_dp]
set_clock_groups -asynchronous -group [get_clocks clk_sys] -group [get_clocks clk_dp]

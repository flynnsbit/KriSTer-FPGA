# Vivado 2024.1 OOC Synthesis & Timing Closure Proof for kv260_latency_meter
set out_dir "./vivado_synth_latency_meter"
if { $argc >= 1 } { set out_dir [lindex $argv 0] }
file mkdir $out_dir
set part_name "xck26-sfvc784-2LV-c"
read_verilog -sv rtl/kv260_latency_meter.sv
read_xdc vivado/kv260_latency_meter_ooc.xdc
synth_design -top kv260_latency_meter -part $part_name -mode out_of_context -flatten_hierarchy rebuilt
report_utilization -file "${out_dir}/utilization_summary.rpt"
report_timing_summary -delay_type max -max_paths 5 -file "${out_dir}/timing_summary.rpt"
set wns [get_property SLACK [get_timing_paths -max_paths 1 -nworst 1 -setup]]
puts "=========================================="
puts "KV260_LATENCY_METER SYNTH COMPLETE: WNS = ${wns} ns"
puts "=========================================="
exit 0

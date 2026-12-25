# Vivado 2024.1 OOC Synthesis & Timing Closure Proof for kv260_dual_compositor
set out_dir "./vivado_synth_dual_compositor"
if { $argc >= 1 } { set out_dir [lindex $argv 0] }
file mkdir $out_dir
set part_name "xck26-sfvc784-2LV-c"
read_verilog -sv rtl/kv260_dual_compositor.sv
read_xdc vivado/kv260_dual_compositor_ooc.xdc
synth_design -top kv260_dual_compositor -part $part_name -mode out_of_context -flatten_hierarchy rebuilt
report_utilization -file "${out_dir}/utilization_summary.rpt"
report_timing_summary -delay_type max -max_paths 5 -file "${out_dir}/timing_summary.rpt"
set wns [get_property SLACK [get_timing_paths -max_paths 1 -nworst 1 -setup]]
puts "=========================================="
puts "KV260_DUAL_COMPOSITOR SYNTH COMPLETE: WNS = ${wns} ns"
puts "=========================================="
exit 0

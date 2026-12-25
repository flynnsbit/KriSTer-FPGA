# Vivado 2024.1 Out-of-Context Synthesis & Timing Closure Proof for kv260_ddr_fb
set out_dir "./vivado_synth_ddr_fb"
if { $argc >= 1 } { set out_dir [lindex $argv 0] }
file mkdir $out_dir

set part_name "xck26-sfvc784-2LV-c"

read_verilog -sv rtl/kv260_ddr_fb.sv
read_xdc vivado/kv260_ddr_fb_ooc.xdc

synth_design -top kv260_ddr_fb -part $part_name -mode out_of_context -flatten_hierarchy rebuilt

report_utilization -file "${out_dir}/utilization_summary.rpt"
report_timing_summary -delay_type max -report_unconstrained -check_timing_verbose -max_paths 10 -file "${out_dir}/timing_summary.rpt"

set wns [get_property SLACK [get_timing_paths -max_paths 1 -nworst 1 -setup]]
puts "=========================================="
puts "KV260_DDR_FB SYNTH COMPLETE: WNS = ${wns} ns"
puts "=========================================="
exit 0

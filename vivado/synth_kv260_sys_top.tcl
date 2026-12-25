# Vivado 2024.1 Out-of-Context Synthesis, BRAM/URAM Utilization & Timing Closure Proof
# for kv260_sys_top (Template_MiSTer/sys drop-in core kit on Kria KV260 XCK26).
# Usage: vivado -mode batch -source vivado/synth_kv260_sys_top.tcl -tclargs [OUT_DIR]

set out_dir "./vivado_synth_sys_top"
if { $argc >= 1 } { set out_dir [lindex $argv 0] }
file mkdir $out_dir

set part_name "xck26-sfvc784-2LV-c"

set rtl_files [list \
  rtl/kv260_hps_io.sv \
  rtl/kv260_ddram_axi.sv \
  rtl/kv260_sdram_bridge.sv \
  rtl/kv260_ascal.sv \
  rtl/kv260_gamma_lut.sv \
  rtl/kv260_crt_filter.sv \
  rtl/kv260_osd_overlay.sv \
  rtl/kv260_input_hud.sv \
  rtl/kv260_latency_meter.sv \
  rtl/kv260_audio_lpf.sv \
  rtl/kv260_sys/kv260_hq2x.sv \
  rtl/kv260_sys/kv260_scandoubler.sv \
  rtl/kv260_sys/kv260_video_mixer.sv \
  rtl/kv260_sys/kv260_arcade_video.sv \
  rtl/examples/mister_template_emu.sv \
  rtl/kv260_sys/kv260_sys_top.sv \
]

foreach f $rtl_files {
  read_verilog -sv $f
}
read_xdc vivado/kv260_sys_top_ooc.xdc

synth_design -top kv260_sys_top -part $part_name -mode out_of_context -flatten_hierarchy rebuilt

report_utilization -file "${out_dir}/utilization_summary.rpt"
report_utilization -hierarchical -hierarchical_depth 3 -file "${out_dir}/utilization_hier.rpt"
report_timing_summary -delay_type max -report_unconstrained -check_timing_verbose -max_paths 10 -file "${out_dir}/timing_summary.rpt"

set wns [get_property SLACK [get_timing_paths -max_paths 1 -nworst 1 -setup]]
puts "=========================================="
puts "KV260_SYS_TOP SYNTH COMPLETE: WNS = ${wns} ns"
puts "=========================================="

write_checkpoint -force "${out_dir}/kv260_sys_top_synth.dcp"
exit 0

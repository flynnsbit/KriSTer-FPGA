# AMD Kria KV260 (XCK26) Full ZynqMP Bitstream Build for Template_MiSTer/sys + mister_breakout_emu (60 FPS Arcade Breakout)
# Usage: vivado -mode batch -source vivado/build_kv260_template.tcl -tclargs [BUILD_DIR]
set proj_name "mister_breakout_kv260"
if { $argc >= 1 } {
  set build_dir [lindex $argv 0]
} elseif { [file isdirectory "/data/misterplex"] } {
  set build_dir "/data/misterplex/vivado_build_breakout"
} else {
  set build_dir "./vivado_build_breakout"
}
set part_name "xck26-sfvc784-2LV-c"

file mkdir $build_dir
create_project -force $proj_name $build_dir -part $part_name
catch { set_property board_part xilinx.com:kv260_som:part0:1.4 [current_project] }

set rtl_files [list \
  rtl/kv260_clk_rst.sv \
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
  rtl/examples/mister_breakout_emu.sv \
  rtl/kv260_sys/kv260_sys_top.sv \
  rtl/kv260_sys/kv260_template_bd_top.sv \
  rtl/kv260_sys/kv260_template_bd_wrapper.v \
]

add_files -norecurse $rtl_files
add_files -fileset constrs_1 -norecurse vivado/kv260_template.xdc
update_compile_order -fileset sources_1

create_bd_design "mister_breakout_bd"
set ps [create_bd_cell -type ip -vlnv xilinx.com:ip:zynq_ultra_ps_e:* zynq_ps]
catch { apply_bd_automation -rule xilinx.com:bd_rule:zynq_ultra_ps_e -config {apply_board_preset "1"} $ps }

# Exact proven KV260 PS config (M_AXI_HPM0_LPD @ 0x80000000, HP0+HP1 64-bit DDR4, DP Live Video + Audio)
set_property -dict [list \
  CONFIG.PSU__DDRC__CWL {12} \
  CONFIG.PSU__FPGA_PL0_ENABLE {1} \
  CONFIG.PSU__CRL_APB__PL0_REF_CTRL__FREQMHZ {100} \
  CONFIG.PSU__FPGA_PL1_ENABLE {1} \
  CONFIG.PSU__CRL_APB__PL1_REF_CTRL__FREQMHZ {100} \
  CONFIG.PSU__USE__M_AXI_GP0 {0} \
  CONFIG.PSU__USE__M_AXI_GP1 {0} \
  CONFIG.PSU__USE__M_AXI_GP2 {1} \
  CONFIG.PSU__USE__S_AXI_GP2 {1} \
  CONFIG.PSU__USE__S_AXI_GP3 {1} \
  CONFIG.PSU__USE__S_AXI_GP4 {0} \
  CONFIG.PSU__USE__S_AXI_GP5 {0} \
  CONFIG.PSU__SAXIGP2__DATA_WIDTH {64} \
  CONFIG.PSU__SAXIGP3__DATA_WIDTH {64} \
  CONFIG.PSU__DISPLAYPORT__PERIPHERAL__ENABLE {1} \
  CONFIG.PSU__USE__VIDEO {1} \
  CONFIG.PSU__USE__AUDIO {1} ] $ps

set tmpl [create_bd_cell -type module -reference kv260_template_bd_wrapper template_0]

set rst_ps [create_bd_cell -type ip -vlnv xilinx.com:ip:proc_sys_reset:* rst_ps_100m]
connect_bd_net [get_bd_pins zynq_ps/pl_clk0] [get_bd_pins rst_ps_100m/slowest_sync_clk]
connect_bd_net [get_bd_pins zynq_ps/pl_resetn0] [get_bd_pins rst_ps_100m/ext_reset_in]

# Clocks, reset, DisplayPort live video & audio
connect_bd_net [get_bd_pins zynq_ps/pl_clk0] \
  [get_bd_pins template_0/pl_clk0] \
  [get_bd_pins zynq_ps/maxihpm0_lpd_aclk] \
  [get_bd_pins zynq_ps/saxihp0_fpd_aclk] \
  [get_bd_pins zynq_ps/saxihp1_fpd_aclk]

connect_bd_net [get_bd_pins zynq_ps/pl_clk1]       [get_bd_pins template_0/pl_clk1]
connect_bd_net [get_bd_pins template_0/clk_dp_out] [get_bd_pins zynq_ps/dp_video_in_clk]
connect_bd_net [get_bd_pins zynq_ps/pl_resetn0]    [get_bd_pins template_0/pl_resetn]

connect_bd_net [get_bd_pins template_0/dp_live_video_in_pixel1] [get_bd_pins zynq_ps/dp_live_video_in_pixel1]
connect_bd_net [get_bd_pins template_0/dp_live_video_in_hsync]  [get_bd_pins zynq_ps/dp_live_video_in_hsync]
connect_bd_net [get_bd_pins template_0/dp_live_video_in_vsync]  [get_bd_pins zynq_ps/dp_live_video_in_vsync]
connect_bd_net [get_bd_pins template_0/dp_live_video_in_de]     [get_bd_pins zynq_ps/dp_live_video_in_de]

connect_bd_net [get_bd_pins template_0/clk_aud_out]     [get_bd_pins zynq_ps/dp_s_axis_audio_clk]
connect_bd_intf_net [get_bd_intf_pins template_0/dp_audio] [get_bd_intf_pins zynq_ps/S_AXIS_AUDIO]

# AXI4-Lite control slave (0x8000_0000, 16 KB) via SmartConnect (pl_clk0 <-> clk_sys_out)
set sc_ctrl [create_bd_cell -type ip -vlnv xilinx.com:ip:smartconnect:* sc_ctrl]
set_property -dict [list CONFIG.NUM_SI {1} CONFIG.NUM_MI {1} CONFIG.NUM_CLKS {2}] $sc_ctrl
connect_bd_net [get_bd_pins zynq_ps/pl_clk0]        [get_bd_pins sc_ctrl/aclk]
connect_bd_net [get_bd_pins template_0/clk_sys_out] [get_bd_pins sc_ctrl/aclk1]
connect_bd_net [get_bd_pins rst_ps_100m/peripheral_aresetn] [get_bd_pins sc_ctrl/aresetn]
connect_bd_intf_net [get_bd_intf_pins zynq_ps/M_AXI_HPM0_LPD] [get_bd_intf_pins sc_ctrl/S00_AXI]
connect_bd_intf_net [get_bd_intf_pins sc_ctrl/M00_AXI]        [get_bd_intf_pins template_0/s_axi]

# HP0 SmartConnect: DDRAM (0x4000_0000..0x41FF_FFFF reserved DDR4)
set sc_ddram [create_bd_cell -type ip -vlnv xilinx.com:ip:smartconnect:* sc_ddram]
set_property -dict [list CONFIG.NUM_SI {1} CONFIG.NUM_MI {1} CONFIG.NUM_CLKS {2}] $sc_ddram
connect_bd_net [get_bd_pins zynq_ps/pl_clk0]        [get_bd_pins sc_ddram/aclk]
connect_bd_net [get_bd_pins template_0/clk_sys_out] [get_bd_pins sc_ddram/aclk1]
connect_bd_net [get_bd_pins rst_ps_100m/peripheral_aresetn] [get_bd_pins sc_ddram/aresetn]
connect_bd_intf_net [get_bd_intf_pins template_0/m_axi_ddram] [get_bd_intf_pins sc_ddram/S00_AXI]
connect_bd_intf_net [get_bd_intf_pins sc_ddram/M00_AXI]       [get_bd_intf_pins zynq_ps/S_AXI_HP0_FPD]

# HP1 SmartConnect: SDRAM L1 cache (0x4200_0000..0x43FF_FFFF reserved DDR4)
set sc_sdram [create_bd_cell -type ip -vlnv xilinx.com:ip:smartconnect:* sc_sdram]
set_property -dict [list CONFIG.NUM_SI {1} CONFIG.NUM_MI {1} CONFIG.NUM_CLKS {2}] $sc_sdram
connect_bd_net [get_bd_pins zynq_ps/pl_clk0]        [get_bd_pins sc_sdram/aclk]
connect_bd_net [get_bd_pins template_0/clk_sys_out] [get_bd_pins sc_sdram/aclk1]
connect_bd_net [get_bd_pins rst_ps_100m/peripheral_aresetn] [get_bd_pins sc_sdram/aresetn]
connect_bd_intf_net [get_bd_intf_pins template_0/m_axi_sdram] [get_bd_intf_pins sc_sdram/S00_AXI]
connect_bd_intf_net [get_bd_intf_pins sc_sdram/M00_AXI]       [get_bd_intf_pins zynq_ps/S_AXI_HP1_FPD]

assign_bd_address
# Ensure template_0/s_axi is mapped strictly at 0x80000000 (16 KB)
set ctrl_seg [get_bd_addr_segs -of_objects [get_bd_addr_spaces zynq_ps/Data] -filter {NAME =~ *template_0*}]
if { [llength $ctrl_seg] > 0 } {
  set_property offset 0x80000000 $ctrl_seg
  set_property range  16K        $ctrl_seg
}
validate_bd_design
save_bd_design

make_wrapper -files [get_files $build_dir/$proj_name.srcs/sources_1/bd/mister_breakout_bd/mister_breakout_bd.bd] -top
add_files -norecurse $build_dir/$proj_name.gen/sources_1/bd/mister_breakout_bd/hdl/mister_breakout_bd_wrapper.v
set_property top mister_breakout_bd_wrapper [current_fileset]

launch_runs synth_1 -jobs 16
wait_on_run synth_1
if { [get_property PROGRESS [get_runs synth_1]] != "100%" } {
  error "synth_1 failed"
}
set_property STEPS.WRITE_BITSTREAM.ARGS.BIN_FILE true [get_runs impl_1]
launch_runs impl_1 -to_step write_bitstream -jobs 16
wait_on_run impl_1
if { [get_property PROGRESS [get_runs impl_1]] != "100%" } {
  error "impl_1 failed"
}

open_run impl_1
report_utilization -hierarchical -file $build_dir/utilization.rpt
report_utilization -file $build_dir/utilization_summary.rpt
report_timing_summary -file $build_dir/timing_summary.rpt
set wns [get_property SLACK [get_timing_paths -max_paths 1 -nworst 1 -setup]]
puts "======================================================="
puts "BUILD COMPLETE: $build_dir/$proj_name.runs/impl_1/mister_breakout_bd_wrapper.bit"
puts "PLACED & ROUTED WNS = ${wns} ns"
puts "======================================================="

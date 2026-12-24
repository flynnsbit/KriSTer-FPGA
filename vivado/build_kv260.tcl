# AMD Kria KV260 (XCK26) Vivado Build Script for Dirt Fox (Namco System 2)
# Usage: vivado -mode batch -source vivado/build_kv260.tcl -tclargs [NUM_CABS=2|1] [BUILD_DIR]
set num_cabs 2
if { $argc >= 1 } { set num_cabs [lindex $argv 0] }
set proj_name "dirtfox_kv260_c${num_cabs}"
if { $argc >= 2 } {
  set build_dir [lindex $argv 1]
} elseif { [file isdirectory "/data/misterplex"] } {
  set build_dir "/data/misterplex/dirtfox-build/vivado_build_c${num_cabs}"
} else {
  set build_dir "./vivado_build_c${num_cabs}"
}
set part_name "xck26-sfvc784-2LV-c"

file mkdir $build_dir
create_project -force $proj_name $build_dir -part $part_name
catch { set_property board_part xilinx.com:kv260_som:part0:1.4 [current_project] }

set ns2_files [list \
  ns2_rtl/ns2_board.sv ns2_rtl/ns2_main.sv ns2_rtl/ns2_cpu.sv ns2_rtl/ns2_c148.sv \
  ns2_rtl/ns2_c139.sv ns2_rtl/ns2_key.sv ns2_rtl/ns2_video.sv ns2_rtl/ns2_c123.sv \
  ns2_rtl/ns2_roz.sv ns2_rtl/ns2_c45.sv ns2_rtl/ns2_c169.sv ns2_rtl/ns2_c355.sv \
  ns2_rtl/ns2_sprite_a.sv ns2_rtl/ns2_c65.sv ns2_rtl/ns2_c68.sv ns2_rtl/ns2_m740.sv \
  ns2_rtl/ns2_sound.sv ns2_rtl/ns2_ym_fifo.sv ns2_rtl/ns2_c140.sv ns2_rtl/ns2_fir4.sv \
  ns2_rtl/ns2_rom_cache.sv ns2_rtl/ns2_controls.sv ns2_rtl/ns2_wram_cache.sv \
  ns2_rtl/ns2_mem.sv ns2_rtl/ns2_bank_arb.sv ns2_rtl/ns2_tile_filter.sv \
  ns2_rtl/ns2_hd63705.v ns2_rtl/ns2_hd63705_ctrl.v ns2_rtl/ns2_hd63705_alu.v ns2_rtl/ns2_hd63705_regs.v \
  ns2_rtl/savestate/ss_m68k_park.sv ns2_rtl/savestate/ss_m6809_park.sv \
  ns2_rtl/third_party/fx68k/fx68k.sv ns2_rtl/third_party/fx68k/fx68kAlu.sv ns2_rtl/third_party/fx68k/uaddrPla.sv \
  ns2_rtl/third_party/mc6809/mc6809is.v ]
foreach f [glob -nocomplain ns2_rtl/third_party/jt51/hdl/*.v] { lappend ns2_files $f }
foreach pat [list ns2_rtl/*.vh ns2_rtl/*.svh ns2_rtl/third_party/fx68k/*.vh ns2_rtl/third_party/fx68k/*.svh ns2_rtl/third_party/jt51/hdl/*.vh rtl/*.vh rtl/*.svh] {
  foreach f [glob -nocomplain $pat] { lappend ns2_files $f }
}

set kv_files [list \
  rtl/kv260_clk_rst.sv \
  rtl/ns2_axi_ddr4_mem.sv \
  rtl/kv260_osd_overlay.sv \
  rtl/kv260_crt_filter.sv \
  rtl/kv260_video_out.sv \
  rtl/kv260_c139_fifo.sv \
  rtl/kv260_ctrl_regs.sv \
  rtl/kv260_dp_audio.sv \
  rtl/kv260_dirtfox_top.sv \
  rtl/kv260_dirtfox_bd_mod.v ]

add_files -norecurse [concat $ns2_files $kv_files]
add_files -norecurse [list ns2_rtl/63705.uc ns2_rtl/third_party/fx68k/microrom.mem ns2_rtl/third_party/fx68k/nanorom.mem]
set_property include_dirs [list ns2_rtl ns2_rtl/third_party/fx68k rtl] [current_fileset]
foreach f [get_files -quiet *.vh] { set_property file_type {Verilog Header} $f }
set_property file_type SystemVerilog [get_files *mc6809is.v]
add_files -fileset constrs_1 -norecurse vivado/kv260_dirtfox.xdc
update_compile_order -fileset sources_1

create_bd_design "kv260_dirtfox_bd"
set ps [create_bd_cell -type ip -vlnv xilinx.com:ip:zynq_ultra_ps_e:* zynq_ps]
catch { apply_bd_automation -rule xilinx.com:bd_rule:zynq_ultra_ps_e -config {apply_board_preset "1"} $ps }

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
  CONFIG.PSU__USE__S_AXI_GP4 {1} \
  CONFIG.PSU__USE__S_AXI_GP5 {1} \
  CONFIG.PSU__SAXIGP2__DATA_WIDTH {64} \
  CONFIG.PSU__SAXIGP3__DATA_WIDTH {64} \
  CONFIG.PSU__SAXIGP4__DATA_WIDTH {64} \
  CONFIG.PSU__SAXIGP5__DATA_WIDTH {64} \
  CONFIG.PSU__DISPLAYPORT__PERIPHERAL__ENABLE {1} \
  CONFIG.PSU__USE__VIDEO {1} \
  CONFIG.PSU__USE__AUDIO {1} ] $ps

set df [create_bd_cell -type module -reference kv260_dirtfox_bd_mod dirtfox_0]
set_property CONFIG.NUM_CABS $num_cabs $df

# Processor System Reset for pl_clk0 (100 MHz)
set rst_ps [create_bd_cell -type ip -vlnv xilinx.com:ip:proc_sys_reset:* rst_ps_100m]
connect_bd_net [get_bd_pins zynq_ps/pl_clk0] [get_bd_pins rst_ps_100m/slowest_sync_clk]
connect_bd_net [get_bd_pins zynq_ps/pl_resetn0] [get_bd_pins rst_ps_100m/ext_reset_in]

# Tie off testbench streaming download pins (PS uses AXI-Lite ctrl regs)
set c0_1  [create_bd_cell -type ip -vlnv xilinx.com:ip:xlconstant:* const_0_1]
set_property -dict [list CONFIG.CONST_WIDTH {1}  CONFIG.CONST_VAL {0}] $c0_1
set c0_25 [create_bd_cell -type ip -vlnv xilinx.com:ip:xlconstant:* const_0_25]
set_property -dict [list CONFIG.CONST_WIDTH {25} CONFIG.CONST_VAL {0}] $c0_25
set c0_16 [create_bd_cell -type ip -vlnv xilinx.com:ip:xlconstant:* const_0_16]
set_property -dict [list CONFIG.CONST_WIDTH {16} CONFIG.CONST_VAL {0}] $c0_16
connect_bd_net [get_bd_pins const_0_1/dout]  [get_bd_pins dirtfox_0/dl_en] [get_bd_pins dirtfox_0/dl_wr]
connect_bd_net [get_bd_pins const_0_25/dout] [get_bd_pins dirtfox_0/dl_addr]
connect_bd_net [get_bd_pins const_0_16/dout] [get_bd_pins dirtfox_0/dl_data]

# Clocks, reset, DisplayPort live video
connect_bd_net [get_bd_pins zynq_ps/pl_clk0] \
  [get_bd_pins dirtfox_0/pl_clk0] \
  [get_bd_pins zynq_ps/maxihpm0_lpd_aclk] \
  [get_bd_pins zynq_ps/saxihp0_fpd_aclk] \
  [get_bd_pins zynq_ps/saxihp1_fpd_aclk] \
  [get_bd_pins zynq_ps/saxihp2_fpd_aclk] \
  [get_bd_pins zynq_ps/saxihp3_fpd_aclk]

connect_bd_net [get_bd_pins zynq_ps/pl_clk1] [get_bd_pins dirtfox_0/pl_clk1]
connect_bd_net [get_bd_pins dirtfox_0/clk_dp_out] [get_bd_pins zynq_ps/dp_video_in_clk]
connect_bd_net [get_bd_pins zynq_ps/pl_resetn0] [get_bd_pins dirtfox_0/pl_resetn]

connect_bd_net [get_bd_pins dirtfox_0/dp_live_video_in_pixel1] [get_bd_pins zynq_ps/dp_live_video_in_pixel1]
connect_bd_net [get_bd_pins dirtfox_0/dp_live_video_in_hsync]  [get_bd_pins zynq_ps/dp_live_video_in_hsync]
connect_bd_net [get_bd_pins dirtfox_0/dp_live_video_in_vsync]  [get_bd_pins zynq_ps/dp_live_video_in_vsync]
connect_bd_net [get_bd_pins dirtfox_0/dp_live_video_in_de]     [get_bd_pins zynq_ps/dp_live_video_in_de]

# DisplayPort live audio from PL: 24.576 MHz (clk_sys/2), IEC60958 subframes, TID = channel
connect_bd_net [get_bd_pins dirtfox_0/clk_aud_out]             [get_bd_pins zynq_ps/dp_s_axis_audio_clk]
connect_bd_intf_net [get_bd_intf_pins dirtfox_0/dp_audio]      [get_bd_intf_pins zynq_ps/S_AXIS_AUDIO]

# AXI4-Lite control slave (0x8000_0000) and AXI4 DDR4 masters via SmartConnect (2 clocks: pl_clk0 + clk_sys_out)
set sc_ctrl [create_bd_cell -type ip -vlnv xilinx.com:ip:smartconnect:* sc_ctrl]
set_property -dict [list CONFIG.NUM_SI {1} CONFIG.NUM_MI {1} CONFIG.NUM_CLKS {2}] $sc_ctrl
connect_bd_net [get_bd_pins zynq_ps/pl_clk0] [get_bd_pins sc_ctrl/aclk]
connect_bd_net [get_bd_pins dirtfox_0/clk_sys_out] [get_bd_pins sc_ctrl/aclk1]
connect_bd_net [get_bd_pins rst_ps_100m/peripheral_aresetn] [get_bd_pins sc_ctrl/aresetn]
connect_bd_intf_net [get_bd_intf_pins zynq_ps/M_AXI_HPM0_LPD] [get_bd_intf_pins sc_ctrl/S00_AXI]
connect_bd_intf_net [get_bd_intf_pins sc_ctrl/M00_AXI] [get_bd_intf_pins dirtfox_0/s_axi]

# 4 independent SmartConnects (1 per DDR4 bank -> HP0..HP3) so all masters see full DDR_LOW (0x4000_0000..0x43FF_FFFF)
for {set b 0} {$b < 4} {incr b} {
  set sc [create_bd_cell -type ip -vlnv xilinx.com:ip:smartconnect:* sc_ddr${b}]
  set_property -dict [list CONFIG.NUM_SI $num_cabs CONFIG.NUM_MI {1} CONFIG.NUM_CLKS {2}] $sc
  connect_bd_net [get_bd_pins zynq_ps/pl_clk0] [get_bd_pins sc_ddr${b}/aclk]
  connect_bd_net [get_bd_pins dirtfox_0/clk_sys_out] [get_bd_pins sc_ddr${b}/aclk1]
  connect_bd_net [get_bd_pins rst_ps_100m/peripheral_aresetn] [get_bd_pins sc_ddr${b}/aresetn]
  connect_bd_intf_net [get_bd_intf_pins dirtfox_0/m${b}_axi] [get_bd_intf_pins sc_ddr${b}/S00_AXI]
  if { $num_cabs >= 2 } {
    set m_hi [expr {$b + 4}]
    connect_bd_intf_net [get_bd_intf_pins dirtfox_0/m${m_hi}_axi] [get_bd_intf_pins sc_ddr${b}/S01_AXI]
  }
  connect_bd_intf_net [get_bd_intf_pins sc_ddr${b}/M00_AXI] [get_bd_intf_pins zynq_ps/S_AXI_HP${b}_FPD]
}

assign_bd_address
# Ensure dirtfox_0/s_axi is mapped at 0x80000000 (4K) to match pl.dtsi
set ctrl_seg [get_bd_addr_segs -of_objects [get_bd_addr_spaces zynq_ps/Data] -filter {NAME =~ *dirtfox_0*}]
if { [llength $ctrl_seg] > 0 } {
  set_property offset 0x80000000 $ctrl_seg
  set_property range  4K         $ctrl_seg
}
validate_bd_design
save_bd_design
make_wrapper -files [get_files $build_dir/$proj_name.srcs/sources_1/bd/kv260_dirtfox_bd/kv260_dirtfox_bd.bd] -top
add_files -norecurse $build_dir/$proj_name.gen/sources_1/bd/kv260_dirtfox_bd/hdl/kv260_dirtfox_bd_wrapper.v
set_property top kv260_dirtfox_bd_wrapper [current_fileset]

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
write_hw_platform -fixed -include_bit -force -file $build_dir/$proj_name.xsa
puts "BUILD COMPLETE: $build_dir/$proj_name.runs/impl_1/kv260_dirtfox_bd_wrapper.bit"

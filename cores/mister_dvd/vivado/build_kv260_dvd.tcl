# Vivado 2024.1 batch build for MiSTer_DVD v0.12.0 on Kria KV260 (xck26-sfvc784-2LV-c)
# Run with CWD = /data/misterplex/kv260-cores/MiSTer_DVD so all $readmemh("dvd/...") paths resolve!
set script_dir [file dirname [file normalize [info script]]]
set repo_dir   [file normalize "$script_dir/../../.."]
set dvd_dir    [pwd]
set build_dir  "/data/misterplex/kv260-cores/MiSTer_DVD_vivado"
set proj_name  "kv260_mister_dvd"

file delete -force $build_dir
file mkdir $build_dir

create_project $proj_name $build_dir -part xck26-sfvc784-2LV-c -force
set_property target_language Verilog [current_project]

# 1. KV260 platform RTL + MiSTer_DVD KV260 shims (sys_pll, hps_io, kv260_dvd_bd_top)
set plat_files [list \
  "$repo_dir/rtl/kv260_clk_rst.sv" \
  "$repo_dir/rtl/kv260_ddram_axi.sv" \
  "$repo_dir/rtl/kv260_ascal.sv" \
  "$repo_dir/rtl/kv260_gamma_lut.sv" \
  "$repo_dir/rtl/kv260_crt_filter.sv" \
  "$repo_dir/rtl/kv260_osd_overlay.sv" \
  "$repo_dir/rtl/kv260_audio_lpf.sv" \
  "$repo_dir/cores/mister_dvd/rtl/sys_pll.sv" \
  "$repo_dir/cores/mister_dvd/rtl/hps_io.sv" \
  "$repo_dir/cores/mister_dvd/rtl/audio_ring.sv" \
  "$repo_dir/cores/mister_dvd/rtl/kv260_dvd_bd_top.sv" \
  "$repo_dir/cores/mister_dvd/rtl/kv260_dvd_bd_wrapper.v" \
]
add_files -norecurse $plat_files

# 2. Upstream MiSTer_DVD v0.12.0 RTL (parsed straight from DVD.qsf, skipping dvd/sys_pll.sv)
set qsf_fp [open "$dvd_dir/DVD.qsf" r]
set qsf_txt [read $qsf_fp]
close $qsf_fp

set dvd_sv_files {}
set dvd_v_files  {}
foreach line [split $qsf_txt "\n"] {
  if {[regexp {set_global_assignment -name SYSTEMVERILOG_FILE\s+(\S+)} $line -> rel]} {
    if {$rel eq "dvd/sys_pll.sv" || $rel eq "dvd/audio_ring.sv"} { continue }
    lappend dvd_sv_files "$dvd_dir/$rel"
  } elseif {[regexp {set_global_assignment -name VERILOG_FILE\s+(\S+)} $line -> rel]} {
    lappend dvd_v_files "$dvd_dir/$rel"
  }
}
lappend dvd_v_files "$dvd_dir/sys/i2s.v"

add_files -norecurse $dvd_sv_files
add_files -norecurse $dvd_v_files
set_property file_type SystemVerilog [get_files "$dvd_dir/sys/i2s.v"]

# Set include dirs matching DVD.qsf SEARCH_PATH (dvd/mem_override MUST precede rtl/mpeg2!)
set_property include_dirs [list \
  "$repo_dir/cores/mister_dvd/rtl" \
  "$dvd_dir/rtl/mpeg2" \
  "$dvd_dir/dvd/ac3" \
  "$dvd_dir/dvd/dts" \
  "$dvd_dir/dvd/nav" \
  "$dvd_dir" \
] [current_fileset]


# Add all Verilog/SV header files explicitly as Verilog Header for Vivado BD module reference
set hdr_files [list \
  "$repo_dir/cores/mister_dvd/rtl/build_id.v" \
  "$dvd_dir/rtl/mpeg2/fifo_size.v" \
  "$dvd_dir/rtl/mpeg2/mem_codes.v" \
  "$dvd_dir/rtl/mpeg2/field_polarity.vh" \
  "$dvd_dir/rtl/mpeg2/modeline.v" \
  "$dvd_dir/rtl/mpeg2/motcomp_dctcodes.v" \
  "$dvd_dir/rtl/mpeg2/regfile_codes.v" \
  "$dvd_dir/rtl/mpeg2/resample_codes.v" \
  "$dvd_dir/rtl/mpeg2/timescale.v" \
  "$dvd_dir/rtl/mpeg2/vlc_tables.v" \
  "$dvd_dir/rtl/mpeg2/vld_codes.v" \
  "$dvd_dir/rtl/mpeg2/zigzag_table.v" \
  "$dvd_dir/dvd/ac3/ac3_defs.svh" \
  "$dvd_dir/dvd/ac3/ac3_imdct_tables.svh" \
  "$dvd_dir/dvd/ac3/ac3_mant_tables.svh" \
  "$dvd_dir/dvd/ac3/ac3_tables.svh" \
  "$dvd_dir/dvd/dts/dts_cb.svh" \
  "$dvd_dir/dvd/dts/dts_ucode.svh" \
  "$dvd_dir/dvd/dts/dts_vec.svh" \
  "$dvd_dir/dvd/dts/imdct_isa.svh" \
]
add_files -norecurse $hdr_files
foreach hf $hdr_files {
  set_property file_type {Verilog Header} [get_files $hf]
}

# Add all .mem initialization files so Vivado finds them cleanly in synth_1
set mem_files [glob -nocomplain "$dvd_dir/dvd/*.mem" "$dvd_dir/dvd/*/*.mem"]
if {[llength $mem_files] > 0} {
  add_files -norecurse $mem_files
}

# Constraints
add_files -fileset constrs_1 -norecurse "$script_dir/kv260_dvd.xdc"
update_compile_order -fileset sources_1

# 3. Create ZynqMP Block Design
create_bd_design "mister_dvd_bd"

set zynq_ps [create_bd_cell -type ip -vlnv xilinx.com:ip:zynq_ultra_ps_e:* zynq_ps]
set_property -dict [list \
  CONFIG.PSU__USE__M_AXI_GP0 {0} \
  CONFIG.PSU__USE__M_AXI_GP1 {0} \
  CONFIG.PSU__USE__M_AXI_GP2 {1} \
  CONFIG.PSU__USE__S_AXI_GP2 {1} \
  CONFIG.PSU__SAXIGP2__DATA_WIDTH {64} \
  CONFIG.PSU__USE__S_AXI_GP3 {1} \
  CONFIG.PSU__SAXIGP3__DATA_WIDTH {64} \
  CONFIG.PSU__USE__VIDEO {1} \
  CONFIG.PSU__DISPLAYPORT__PERIPHERAL__ENABLE {1} \
  CONFIG.PSU__USE__AUDIO {1} \
  CONFIG.PSU__CRL_APB__PL0_REF_CTRL__FREQMHZ {100} \
  CONFIG.PSU__CRL_APB__PL1_REF_CTRL__FREQMHZ {100} \
  CONFIG.PSU__FPGA_PL0_ENABLE {1} \
  CONFIG.PSU__FPGA_PL1_ENABLE {1} \
] $zynq_ps

set dvd_0 [create_bd_cell -type module -reference kv260_dvd_bd_wrapper dvd_0]

connect_bd_net [get_bd_pins zynq_ps/pl_clk0]   [get_bd_pins dvd_0/pl_clk0]
connect_bd_net [get_bd_pins zynq_ps/pl_clk1]   [get_bd_pins dvd_0/pl_clk1]
connect_bd_net [get_bd_pins zynq_ps/pl_resetn0] [get_bd_pins dvd_0/pl_resetn]

# Live Video + Live Audio to ZynqMP DisplayPort
connect_bd_net [get_bd_pins dvd_0/clk_dp_out]              [get_bd_pins zynq_ps/dp_video_in_clk]
connect_bd_net [get_bd_pins dvd_0/dp_live_video_in_pixel1] [get_bd_pins zynq_ps/dp_live_video_in_pixel1]
connect_bd_net [get_bd_pins dvd_0/dp_live_video_in_hsync]  [get_bd_pins zynq_ps/dp_live_video_in_hsync]
connect_bd_net [get_bd_pins dvd_0/dp_live_video_in_vsync]  [get_bd_pins zynq_ps/dp_live_video_in_vsync]
connect_bd_net [get_bd_pins dvd_0/dp_live_video_in_de]     [get_bd_pins zynq_ps/dp_live_video_in_de]

connect_bd_net [get_bd_pins dvd_0/clk_aud_out]             [get_bd_pins zynq_ps/dp_s_axis_audio_clk]
connect_bd_net [get_bd_pins dvd_0/dp_s_axis_audio_tdata]   [get_bd_pins zynq_ps/dp_s_axis_audio_tdata]
connect_bd_net [get_bd_pins dvd_0/dp_s_axis_audio_tid]     [get_bd_pins zynq_ps/dp_s_axis_audio_tid]
connect_bd_net [get_bd_pins dvd_0/dp_s_axis_audio_tvalid]  [get_bd_pins zynq_ps/dp_s_axis_audio_tvalid]
connect_bd_net [get_bd_pins zynq_ps/dp_s_axis_audio_tready] [get_bd_pins dvd_0/dp_s_axis_audio_tready]

# PS AXI clocks
connect_bd_net [get_bd_pins zynq_ps/pl_clk0] [get_bd_pins zynq_ps/maxihpm0_lpd_aclk]
connect_bd_net [get_bd_pins zynq_ps/pl_clk0] [get_bd_pins zynq_ps/saxihp0_fpd_aclk]
connect_bd_net [get_bd_pins zynq_ps/pl_clk0] [get_bd_pins zynq_ps/saxihp1_fpd_aclk]

# Processor System Reset for pl_clk0
set rst_ps [create_bd_cell -type ip -vlnv xilinx.com:ip:proc_sys_reset:* rst_ps_100m]
connect_bd_net [get_bd_pins zynq_ps/pl_clk0]    [get_bd_pins rst_ps_100m/slowest_sync_clk]
connect_bd_net [get_bd_pins zynq_ps/pl_resetn0] [get_bd_pins rst_ps_100m/ext_reset_in]

# SmartConnect for PS -> dvd_0/s_axi (100 MHz -> 49.1525 MHz)
set sc_ctrl [create_bd_cell -type ip -vlnv xilinx.com:ip:smartconnect:* sc_ctrl]
set_property -dict [list CONFIG.NUM_SI {1} CONFIG.NUM_MI {1} CONFIG.NUM_CLKS {2}] $sc_ctrl
connect_bd_net [get_bd_pins zynq_ps/pl_clk0]      [get_bd_pins sc_ctrl/aclk]
connect_bd_net [get_bd_pins dvd_0/clk_sys_out]    [get_bd_pins sc_ctrl/aclk1]
connect_bd_net [get_bd_pins rst_ps_100m/peripheral_aresetn] [get_bd_pins sc_ctrl/aresetn]
connect_bd_intf_net [get_bd_intf_pins zynq_ps/M_AXI_HPM0_LPD] [get_bd_intf_pins sc_ctrl/S00_AXI]
connect_bd_intf_net [get_bd_intf_pins sc_ctrl/M00_AXI]        [get_bd_intf_pins dvd_0/s_axi]

# HP0 SmartConnect: emu.DDRAM @ 90 MHz -> ZynqMP HP0 (0x4000_0000..0x41FF_FFFF)
set sc_hp0 [create_bd_cell -type ip -vlnv xilinx.com:ip:smartconnect:* sc_hp0]
set_property -dict [list CONFIG.NUM_SI {1} CONFIG.NUM_MI {1} CONFIG.NUM_CLKS {2}] $sc_hp0
connect_bd_net [get_bd_pins zynq_ps/pl_clk0]        [get_bd_pins sc_hp0/aclk]
connect_bd_net [get_bd_pins dvd_0/clk_ddram0_out]   [get_bd_pins sc_hp0/aclk1]
connect_bd_net [get_bd_pins rst_ps_100m/peripheral_aresetn] [get_bd_pins sc_hp0/aresetn]
connect_bd_intf_net [get_bd_intf_pins dvd_0/m_axi_ddram0] [get_bd_intf_pins sc_hp0/S00_AXI]
connect_bd_intf_net [get_bd_intf_pins sc_hp0/M00_AXI]     [get_bd_intf_pins zynq_ps/S_AXI_HP0_FPD]

# HP1 SmartConnect: emu.DDRAM2 @ 27 MHz -> ZynqMP HP1 (0x4200_0000..0x43FF_FFFF)
set sc_hp1 [create_bd_cell -type ip -vlnv xilinx.com:ip:smartconnect:* sc_hp1]
set_property -dict [list CONFIG.NUM_SI {1} CONFIG.NUM_MI {1} CONFIG.NUM_CLKS {2}] $sc_hp1
connect_bd_net [get_bd_pins zynq_ps/pl_clk0]        [get_bd_pins sc_hp1/aclk]
connect_bd_net [get_bd_pins dvd_0/clk_ddram1_out]   [get_bd_pins sc_hp1/aclk1]
connect_bd_net [get_bd_pins rst_ps_100m/peripheral_aresetn] [get_bd_pins sc_hp1/aresetn]
connect_bd_intf_net [get_bd_intf_pins dvd_0/m_axi_ddram1] [get_bd_intf_pins sc_hp1/S00_AXI]
connect_bd_intf_net [get_bd_intf_pins sc_hp1/M00_AXI]     [get_bd_intf_pins zynq_ps/S_AXI_HP1_FPD]

assign_bd_address
set ctrl_seg [get_bd_addr_segs -of_objects [get_bd_addr_spaces zynq_ps/Data] -filter {NAME =~ *dvd_0*}]
if { [llength $ctrl_seg] > 0 } {
  set_property offset 0x80000000 $ctrl_seg
  set_property range  16K        $ctrl_seg
}
validate_bd_design
save_bd_design

make_wrapper -files [get_files $build_dir/$proj_name.srcs/sources_1/bd/mister_dvd_bd/mister_dvd_bd.bd] -top
add_files -norecurse $build_dir/$proj_name.gen/sources_1/bd/mister_dvd_bd/hdl/mister_dvd_bd_wrapper.v
set_property top mister_dvd_bd_wrapper [current_fileset]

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
puts "BUILD COMPLETE: $build_dir/$proj_name.runs/impl_1/mister_dvd_bd_wrapper.bit"
puts "PLACED & ROUTED WNS = ${wns} ns"
puts "======================================================="

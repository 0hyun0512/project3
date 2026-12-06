# Canonical Zybo build entry point. Existing projects are never overwritten.
# Batch: vivado -mode batch -source CODE/zybo/build.tcl -tclargs 20 [output_dir] [build|design]
# Default: build bitstream + project3.xsa. Use design mode to inspect the block diagram only.
set source_dir [file dirname [file normalize [info script]]]
set variant 20
if {[info exists argv] && [llength $argv] >= 1} {set variant [lindex $argv 0]}
if {$variant ni {10 20}} {error "Variant must be 10 or 20"}
set build_dir [file join $source_dir build-$variant]
if {[info exists argv] && [llength $argv] >= 2} {set build_dir [file normalize [lindex $argv 1]]}
set run_mode build
if {[info exists argv] && [llength $argv] >= 3} {set run_mode [lindex $argv 2]}
if {$run_mode ni {build design}} {error "Mode must be build or design"}
if {[llength [get_projects -quiet]]} {error "Close the existing project before sourcing this script"}
if {[file exists [file join $build_dir project3.xpr]]} {error "Project already exists: $build_dir"}
# GUI-installed Board Store packages may not be on a fresh batch session's repo path.
if {[info exists env(EXAMSHIELD_BOARD_REPO)]} {
    set_param board.repoPaths [concat [get_param board.repoPaths] [list $env(EXAMSHIELD_BOARD_REPO)]]
} elseif {[info exists env(APPDATA)]} {
    set cached [glob -nocomplain -directory $env(APPDATA) Xilinx/Vivado/*/xhub/board_store/*/XilinxBoardStore/Vivado/*/boards/Digilent]
    if {[llength $cached]} {set_param board.repoPaths [concat [get_param board.repoPaths] $cached]}
}
set boards [get_board_parts -quiet "*:zybo-z7-$variant:*"]
if {![llength $boards]} {error "Install Digilent Zybo Z7-$variant board files first"}
set board [lindex [lsort -dictionary $boards] end]
create_project project3 $build_dir -part [get_property PART_NAME $board]
set_property board_part $board [current_project]
set_property target_language Verilog [current_project]
add_files [file join $source_dir filter.v]
add_files -fileset constrs_1 [file join $source_dir pins.xdc]
update_compile_order -fileset sources_1
create_bd_design system
set ps [create_bd_cell -type ip -vlnv xilinx.com:ip:processing_system7 ps]
apply_bd_automation -rule xilinx.com:bd_rule:processing_system7 -config {make_external "FIXED_IO, DDR" apply_board_preset "1" Master "Disable" Slave "Disable"} $ps
set_property -dict {CONFIG.PCW_USE_M_AXI_GP0 1 CONFIG.PCW_EN_CLK0_PORT 1 CONFIG.PCW_FPGA0_PERIPHERAL_FREQMHZ 50 CONFIG.PCW_UART1_PERIPHERAL_ENABLE 1 CONFIG.PCW_UART1_UART1_IO {MIO 48 .. 49} CONFIG.PCW_USE_FABRIC_INTERRUPT 1 CONFIG.PCW_IRQ_F2P_INTR 1} $ps
set gpio [create_bd_cell -type ip -vlnv xilinx.com:ip:axi_gpio radio_io]
set_property -dict {CONFIG.C_GPIO_WIDTH 4 CONFIG.C_ALL_OUTPUTS 1 CONFIG.C_DOUT_DEFAULT 0x00000004 CONFIG.C_IS_DUAL 1 CONFIG.C_GPIO2_WIDTH 1 CONFIG.C_ALL_INPUTS_2 1} $gpio
set fir_io [create_bd_cell -type ip -vlnv xilinx.com:ip:axi_gpio fir_io]
set_property -dict {CONFIG.C_GPIO_WIDTH 14 CONFIG.C_ALL_OUTPUTS 1 CONFIG.C_IS_DUAL 1 CONFIG.C_GPIO2_WIDTH 32 CONFIG.C_ALL_INPUTS_2 1} $fir_io
set uart [create_bd_cell -type ip -vlnv xilinx.com:ip:axi_uartlite esp_uart]
set_property -dict {CONFIG.C_BAUDRATE 115200 CONFIG.C_DATA_BITS 8 CONFIG.C_USE_PARITY 0} $uart
foreach peripheral [list $gpio $fir_io $uart] {
    apply_bd_automation -rule xilinx.com:bd_rule:axi4 -config [list Master /ps/M_AXI_GP0 Clk_master /ps/FCLK_CLK0 Clk_slave /ps/FCLK_CLK0 Clk_xbar /ps/FCLK_CLK0] [get_bd_intf_pins $peripheral/S_AXI]
}
foreach {name index} {radio_sck 0 radio_mosi 1 radio_csn 2 radio_ce 3} {
    set slice [create_bd_cell -type ip -vlnv xilinx.com:ip:xlslice slice_$name]
    set_property -dict [list CONFIG.DIN_WIDTH 4 CONFIG.DIN_FROM $index CONFIG.DIN_TO $index CONFIG.DOUT_WIDTH 1] $slice
    connect_bd_net [get_bd_pins radio_io/gpio_io_o] [get_bd_pins $slice/Din]
    connect_bd_net [get_bd_pins $slice/Dout] [create_bd_port -dir O $name]
}
connect_bd_net [get_bd_pins radio_io/gpio2_io_i] [create_bd_port -dir I radio_miso]
connect_bd_net [get_bd_pins esp_uart/tx] [create_bd_port -dir O esp_tx]
connect_bd_net [get_bd_pins esp_uart/rx] [create_bd_port -dir I esp_rx]
set concat [create_bd_cell -type ip -vlnv xilinx.com:ip:xlconcat irq_concat]
set_property CONFIG.NUM_PORTS 1 $concat
connect_bd_net [get_bd_pins esp_uart/interrupt] [get_bd_pins irq_concat/In0]
connect_bd_net [get_bd_pins irq_concat/dout] [get_bd_pins ps/IRQ_F2P]
set fir [create_bd_cell -type module -reference filter coil_filter]
connect_bd_net [get_bd_pins ps/FCLK_CLK0] [get_bd_pins $fir/clk]
connect_bd_net [get_bd_pins fir_io/s_axi_aresetn] [get_bd_pins $fir/resetn]
connect_bd_net [get_bd_pins fir_io/gpio_io_o] [get_bd_pins $fir/control]
connect_bd_net [get_bd_pins fir_io/gpio2_io_i] [get_bd_pins $fir/energy]
assign_bd_address -offset 0x41200000 -range 64K [get_bd_addr_segs radio_io/S_AXI/Reg]
assign_bd_address -offset 0x41210000 -range 64K [get_bd_addr_segs fir_io/S_AXI/Reg]
assign_bd_address -offset 0x40600000 -range 64K [get_bd_addr_segs esp_uart/S_AXI/Reg]
validate_bd_design
save_bd_design
add_files [make_wrapper -files [get_files system.bd] -top]
set_property top system_wrapper [current_fileset]
update_compile_order -fileset sources_1
puts "READY: open_bd_design \[get_files system.bd\] ; source [file join $source_dir build_bitstream.tcl]"

if {$run_mode eq "build"} {source [file join $source_dir build_bitstream.tcl]}

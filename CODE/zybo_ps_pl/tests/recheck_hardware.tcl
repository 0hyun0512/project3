open_project ../vivado_build/examshield.xpr
open_bd_design [get_files system.bd]
set_property CONFIG.PCW_FPGA0_PERIPHERAL_FREQMHZ 50 [get_bd_cells ps]
validate_bd_design
save_bd_design
close_project
source synth_filter.tcl

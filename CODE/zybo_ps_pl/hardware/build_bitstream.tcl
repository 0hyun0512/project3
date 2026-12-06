# Run only after reviewing create_design.tcl's block design.
if {![llength [get_projects -quiet]]} {error "Open examshield.xpr first"}
generate_target all [get_files system.bd]
launch_runs impl_1 -to_step write_bitstream -jobs 4
wait_on_run impl_1
if {[get_property PROGRESS [get_runs impl_1]] ne "100%" ||
    [get_property STATUS [get_runs impl_1]] ne "write_bitstream Complete!"} {
    error "Implementation/bitstream failed; inspect run logs"
}
set build_dir [get_property DIRECTORY [current_project]]
open_run impl_1
report_timing_summary -file [file join $build_dir timing_summary.rpt]
report_utilization -hierarchical -file [file join $build_dir utilization.rpt]
set timing_paths [get_timing_paths -quiet -max_paths 1 -nworst 1]
if {![llength $timing_paths] || [get_property SLACK [lindex $timing_paths 0]] < 0} {
    error "Timing failed or unavailable; do not use XSA before fixing timing"
}
write_hw_platform -fixed -include_bit -force -file [file join $build_dir examshield.xsa]
puts "EXPORTED: [file join $build_dir examshield.xsa]"

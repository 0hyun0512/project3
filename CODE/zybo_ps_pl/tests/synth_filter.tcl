# Run in an ASCII-only verification folder; synthesis and timing only, no board programming.
read_verilog ../hardware/filter.v
synth_design -top filter -part xc7z020clg400-1 -mode out_of_context
create_clock -period 20 [get_ports clk]
set_input_delay 1 -clock [get_clocks clk] [get_ports {control[*] resetn}]
set_output_delay 1 -clock [get_clocks clk] [get_ports {energy[*]}]
report_utilization -hierarchical -file filter_utilization.rpt
report_timing_summary -file filter_timing.rpt
write_checkpoint -force filter_synth.dcp

# Program the Zybo Z7 over JTAG and run the FreeRTOS app (Xilinx SDK 2017.4 xsct).
# Board: USB-JTAG/UART cable connected, JP5 set to JTAG, power switch ON.
set here [file dirname [file normalize [info script]]]
set variant 20
if {[info exists argv]} { foreach a $argv { if {$a in {10 20}} { set variant $a } } }
puts "Zybo Z7 variant: $variant"
set hw   [file join $here sdk_ws_$variant hw0]
set elf  [file join $here sdk_ws_$variant project3_app Debug project3_app.elf]
foreach f [list [file join $hw system_wrapper.bit] [file join $hw ps7_init.tcl] $elf] {
    if {![file exists $f]} { error "Missing file: $f" }
}
connect
# hw_server needs a moment to scan the JTAG chain after it is started.
set found 0
for {set i 0} {$i < 15} {incr i} {
    if {![catch {targets -filter {name =~ "APU*"}} hit] && [string length [string trim $hit]] > 0} { set found 1; break }
    after 1000
}
puts "JTAG targets:"; puts [targets]
if {!$found} { error "No Zynq found on JTAG: check power LED, PROG/UART USB port, JP5=JTAG, cable driver" }
targets -set -nocase -filter {name =~ "APU*"}
rst -system
after 2000
fpga -file [file join $hw system_wrapper.bit]
targets -set -nocase -filter {name =~ "APU*"}
source [file join $hw ps7_init.tcl]
ps7_init
ps7_post_config
targets -set -nocase -filter {name =~ "*A9*#0"}
# PL sanity check before starting the app: AXI GPIO data registers must be readable.
targets -set -nocase -filter {name =~ "APU*"}
foreach {label addr} {radio_io 0x41200000 fir_io 0x41210000 esp_uart_status 0x40600008} {
    if {[catch {mrd $addr} r]} { puts "PL CHECK $label: ERROR $r" } else { puts "PL CHECK $label: $r" }
}
targets -set -nocase -filter {name =~ "*A9*#0"}
# Quick DDR check where the app will live: all four bytes of each word must read back.
set pats {0x00000000 0xFFFFFFFF 0xAAAAAAAA 0x55555555 0x12345678 0x87654321 0xEA000000 0xE59FF014}
set ddr_ok 1
for {set i 0} {$i < 8} {incr i} { mwr [expr {0x00100000 + 4*$i}] [lindex $pats $i] }
set vals [mrd -value 0x00100000 8]
for {set i 0} {$i < 8} {incr i} {
    if {[lindex $vals $i] != [expr {[lindex $pats $i]}]} {
        set ddr_ok 0
        puts [format "DDR CHECK word %d: wrote 0x%08X read 0x%08X" $i [lindex $pats $i] [lindex $vals $i]]
    }
}
if {!$ddr_ok} { error "DDR CHECK FAILED: memory does not hold data, the app cannot run" }
puts "DDR CHECK OK"
dow $elf
con
puts "PROGRAMMED AND RUNNING"
# Health snapshot 2 s after start: where is the CPU and is the FreeRTOS tick moving?
after 2000
foreach {label script} {
    STOP {stop}
    PC {rrd pc}
    TICKS {print xTickCount}
    SCHED {print xSchedulerRunning}
    BACKTRACE {bt}
    CONTINUE {con}
} { if {[catch $script r]} { puts "HEALTH $label: ERROR $r" } else { puts "HEALTH $label: $r" } }

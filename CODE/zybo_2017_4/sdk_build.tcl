# Xilinx SDK 2017.4 (xsct) setup + build for the project3 Zybo FreeRTOS app.
# Run from CODE/zybo: xsct sdk_build.tcl [10|20]  (default 20 = Zybo Z7-20 / xc7z020)
# 2026-12-06 18:3x: sources are the 2017.4 port of CODE/zybo (GitHub 358871d):
#   main.c, debug_log.c/.h, wifi_trend.c/.h, app_config.h + ../common/*.h (included as "../common/radio.h").
set here [file dirname [file normalize [info script]]]
set variant 20
if {[info exists argv]} { foreach a $argv { if {$a in {10 20}} { set variant $a } } }
puts "Zybo Z7 variant: $variant"
set ws   [file join $here sdk_ws_$variant]
set hdf  [file join $here build-$variant project3.hdf]
if {![file exists $hdf]} { error "HDF not found: $hdf (run the Vivado build first)" }

# Only the app sources go into sdk_src, so importsources never copies build output.
set src [file join $here sdk_src]
file delete -force $src
file mkdir $src
foreach f {main.c debug_log.c debug_log.h wifi_trend.c wifi_trend.h app_config.h} {
    if {![file exists [file join $here $f]]} { error "Missing source: $f" }
    file copy -force [file join $here $f] [file join $src $f]
}

# Fresh workspace every time, so a rebuilt HDF (and its linker script) is always picked up.
file delete -force $ws
file mkdir $ws
setws $ws
createhw -name hw0 -hwspec $hdf
createbsp -name bsp0 -hwproject hw0 -proc ps7_cortexa9_0 -os freertos901_xilinx
# PC console on PS UART1 (USB-UART), 1 ms tick (main.c checks configTICK_RATE_HZ == 1000).
configbsp -bsp bsp0 stdin ps7_uart_1
configbsp -bsp bsp0 stdout ps7_uart_1
configbsp -bsp bsp0 tick_rate 1000
# Task stacks (4096+1536+2048+2048 words) + queues (12 KB log, 8 KB ESP bytes, 14 KB debug) need far more than 64 KB.
configbsp -bsp bsp0 total_heap_size 262144
updatemss -mss [file join $ws bsp0 system.mss]
regenbsp -bsp bsp0

createapp -name project3_app -hwproject hw0 -bsp bsp0 -proc ps7_cortexa9_0 -os freertos901_xilinx -lang C -app {Empty Application}
importsources -name project3_app -path $src
# main.c / debug_log.h include "../common/*.h" relative to src/, so the headers live in project3_app/common.
set app_src [file join $ws project3_app src]
file mkdir [file join $ws project3_app common]
foreach header [glob [file join $here .. common *.h]] {
    file copy -force $header [file join $ws project3_app common]
}
# wifi_trend.c uses sqrt() -> link libm.
configapp -app project3_app -add libraries m

# newlib heap/stack (printf of %f uses malloc): 256 KB heap, 64 KB stack.
set ld [file join $app_src lscript.ld]
if {[file exists $ld]} {
    set fh [open $ld r]; set text [read $fh]; close $fh
    set n1 [regsub {(_STACK_SIZE\s*=\s*DEFINED\(_STACK_SIZE\)\s*\?\s*_STACK_SIZE\s*:\s*)0x[0-9A-Fa-f]+} $text {\10x10000} text]
    set n2 [regsub {(_HEAP_SIZE\s*=\s*DEFINED\(_HEAP_SIZE\)\s*\?\s*_HEAP_SIZE\s*:\s*)0x[0-9A-Fa-f]+} $text {\10x40000} text]
    set fh [open $ld w]; puts -nonewline $fh $text; close $fh
    puts "LSCRIPT stack patched: $n1, heap patched: $n2"
} else {
    puts "WARNING: lscript.ld not found, default heap/stack kept"
}

projects -build
set elf [glob -nocomplain [file join $ws project3_app Debug *.elf]]
if {[llength $elf] != 1} { error "ELF not produced" }
puts "ELF READY: [lindex $elf 0]"

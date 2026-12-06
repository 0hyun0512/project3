# Zybo Z7-20 PL self-test over JTAG (Xilinx SDK 2017.4 xsct). Start it with run_pl_selftest.bat.
# Loads the bitstream and PS init only. The FreeRTOS app is NOT started; run run_program_zybo.bat afterwards.
#  1) coil_filter (3-band FIR + SNR gate, filter.v of commit 1cf1c55): no wiring needed
#  2) ESP32 UART pins (AXI UART Lite): one jumper wire JD1 <-> JD2
#  3) nRF SPI pins (AXI GPIO): one jumper wire from JC3 (MISO) to JC1, JC2, JC4 or JC7
# Never put a jumper on a Pmod GND or 3.3V pin (pins 5, 6, 11, 12).
set here [file dirname [file normalize [info script]]]
set hw [file join $here sdk_ws_20 hw0]
foreach f [list [file join $hw system_wrapper.bit] [file join $hw ps7_init.tcl]] {
    if {![file exists $f]} { error "Missing file: $f (run run_all_20.bat first)" }
}
connect
set found 0
for {set i 0} {$i < 15} {incr i} {
    if {![catch {targets -filter {name =~ "APU*"}} hit] && [string length [string trim $hit]] > 0} { set found 1; break }
    after 1000
}
if {!$found} { error "No Zynq found on JTAG: check power, USB cable, JP5=JTAG" }
targets -set -nocase -filter {name =~ "APU*"}
rst -system
after 2000
fpga -file [file join $hw system_wrapper.bit]
targets -set -nocase -filter {name =~ "APU*"}
source [file join $hw ps7_init.tcl]
ps7_init
ps7_post_config
# xsct refuses PL addresses until they are in its memory map.
memmap -addr 0x40000000 -size 0x40000000 -flags 3

proc plrd {addr} { return [expr {[mrd -value $addr] & 0xFFFFFFFF}] }

# ---------- 1) FIR filter: control[11:0] sample, [12] strobe, [13] clear ----------
# filter.v (8 kHz): A = [1 2 2 2 1] >> 1, B = [1 2 0 -2 -1], C = [1 -2 2 -2 1] >> 1
# energy = B^2 if B^2 > A^2 + C^2, else B^2 >> 3
proc fir_expect {x x1 x2 x3 x4} {
    set lp [expr {($x + 2*$x1 + 2*$x2 + 2*$x3 + $x4) >> 1}]
    set bp [expr {$x + 2*$x1 - 2*$x3 - $x4}]
    set hp [expr {($x - 2*$x1 + 2*$x2 - 2*$x3 + $x4) >> 1}]
    set sb [expr {$bp * $bp}]
    return [expr {$sb > $lp*$lp + $hp*$hp ? $sb : ($sb >> 3)}]
}
proc fir_run {name samples} {
    mwr 0x41210000 0x2000
    mwr 0x41210000 0
    set hist {0 0 0 0}
    set ok 1
    set got_list {}
    foreach x $samples {
        set code [expr {$x & 0xFFF}]
        mwr 0x41210000 $code
        mwr 0x41210000 [expr {$code | 0x1000}]
        set got [plrd 0x41210008]
        lassign $hist x1 x2 x3 x4
        set want [fir_expect $x $x1 $x2 $x3 $x4]
        set hist [list $x $x1 $x2 $x3]
        if {$got != $want} {
            set ok 0
            puts [format "   MISMATCH input %d: energy %d, expected %d" $x $got $want]
        }
        lappend got_list $got
    }
    mwr 0x41210000 0
    puts [format "FIR %-22s %s" $name [expr {$ok ? "PASS" : "FAIL"}]]
    puts "   input : $samples"
    puts "   energy: $got_list"
    return [list $ok $got_list]
}
set sine {0 707 1000 707 0 -707 -1000 -707 0 707 1000 707 0 -707 -1000 -707}
set fir_ok 1
foreach {key name samples} [list \
        imp  "impulse (taps)"        {1000 0 0 0 0 0} \
        dc   "DC 0 Hz"               {500 500 500 500 500 500 500 500 500 500 500 500} \
        1k   "1 kHz sine"            $sine \
        4k   "4 kHz (Nyquist)"       {1000 -1000 1000 -1000 1000 -1000 1000 -1000 1000 -1000 1000 -1000} \
        full "full scale -2048/2047" {2047 -2048 2047 -2048 0 0}] {
    lassign [fir_run $name $samples] ok energies
    if {!$ok} { set fir_ok 0 }
    set peak 0
    foreach e [lrange $energies end-3 end] { if {$e > $peak} { set peak $e } }
    set steady($key) $peak
}
puts [format "FIR band-pass check (peak energy after settling): DC %d, 1 kHz %d, 4 kHz %d" \
    $steady(dc) $steady(1k) $steady(4k)]

# ---------- 2) ESP32 UART pins: AXI UART Lite, JD1 = TX (T14), JD2 = RX (T15) ----------
# Registers: 0x0 RX FIFO, 0x4 TX FIFO, 0x8 STATUS (bit0 RX valid, bit2 TX empty), 0xC CONTROL (bit0/1 reset FIFOs)
mwr 0x4060000C 0x3
after 20
for {set i 0} {$i < 32 && ([plrd 0x40600008] & 1)} {incr i} { plrd 0x40600000 }
set sent {0x55 0xA3 0x0F 0xF0 0x5A}
foreach b $sent { mwr 0x40600004 $b }
after 50
set stat [plrd 0x40600008]
set tx_done [expr {($stat >> 2) & 1}]
set got {}
for {set i 0} {$i < 16 && ([plrd 0x40600008] & 1)} {incr i} { lappend got [format "0x%02X" [expr {[plrd 0x40600000] & 0xFF}]] }
set want {}
foreach b $sent { lappend want [format "0x%02X" $b] }
puts "UART TX FIFO emptied (UART core clocking out data): [expr {$tx_done ? "yes" : "NO"}]"
puts "UART sent    : $want"
puts "UART received: $got"
if {$got eq $want} {
    set uart_result "PASS (JD1 TX -> JD2 RX loopback)"
} elseif {[llength $got] == 0} {
    set uart_result "NOT TESTED (nothing came back: no jumper on JD1-JD2)"
} else {
    set uart_result "FAIL (bytes differ: check the jumper sits on JD1 and JD2; without a jumper JD2 floats and this line means nothing)"
}
puts "UART: $uart_result"

# ---------- 3) nRF SPI pins (meaningless while an nRF module is plugged into JC: it drives MISO itself): AXI GPIO ch1 out bit0 SCK, bit1 MOSI, bit2 CSN, bit3 CE; ch2 in bit0 MISO ----------
set pins {0 "SCK (JC1)" 1 "MOSI (JC2)" 2 "CSN (JC4)" 3 "CE (JC7)"}
set spi_ok {}
foreach {bit label} $pins {
    set match 1
    foreach v {1 0 1 0 1 0} {
        mwr 0x41200000 [expr {$v << $bit}]
        after 2
        if {([plrd 0x41200008] & 1) != $v} { set match 0 }
    }
    puts [format "SPI %-10s -> MISO (JC3): %s" $label [expr {$match ? "FOLLOWS" : "no"}]]
    if {$match} { lappend spi_ok $label }
}
mwr 0x41200000 0x4
if {[llength $spi_ok] == 1} {
    set spi_result "PASS for [lindex $spi_ok 0] and MISO (JC3)"
} elseif {[llength $spi_ok] == 0} {
    set spi_result "NOT TESTED (MISO follows no output: no jumper on JC3)"
} else {
    set spi_result "CHECK WIRING (MISO follows several outputs: $spi_ok)"
}

puts ""
puts "===== SUMMARY ====="
puts "FIR filter    : [expr {$fir_ok ? "PASS" : "FAIL"}]"
puts "ESP32 UART    : $uart_result"
puts "nRF SPI pins  : $spi_result"
puts "The FreeRTOS app is not running now. Run run_program_zybo.bat to start it again."

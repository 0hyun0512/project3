@echo off
rem Zybo PL self-test: FIR filter, ESP32 UART pins, nRF SPI pins. Output: pl_selftest.log
cd /d "%~dp0"
echo Zybo PL self-test over JTAG (about 20 s)...
call "C:\Users\oyb03\SDK\2017.4\bin\xsct.bat" pl_selftest.tcl > pl_selftest.log 2>&1
type pl_selftest.log
echo.
echo ===== Saved to pl_selftest.log =====
pause

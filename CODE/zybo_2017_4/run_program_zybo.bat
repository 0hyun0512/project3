@echo off
rem Program Zybo Z7-20 (bitstream + FreeRTOS app) over JTAG with Xilinx SDK 2017.4
cd /d "%~dp0"
echo Programming Zybo... output goes to program_zybo.log
call "C:\Users\oyb03\SDK\2017.4\bin\xsct.bat" program_zybo.tcl 20 > program_zybo.log 2>&1
type program_zybo.log
echo.
echo ===== Done. See program_zybo.log =====
pause

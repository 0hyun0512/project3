@echo off
rem Software-only rebuild for Zybo Z7-20 (hardware unchanged): SDK build + JTAG program + serial check.
rem Uses the existing build-20\project3.hdf. Run run_all_20.bat instead after build_2017.tcl/filter.v/pins.xdc change.
cd /d "%~dp0"
if not exist "build-20\project3.hdf" (echo build-20\project3.hdf not found. Run run_all_20.bat first. & goto end)
echo [1/3] SDK build (about 1-2 min). Log: sdk_build20.log
call "C:\Users\oyb03\SDK\2017.4\bin\xsct.bat" sdk_build.tcl 20 > sdk_build20.log 2>&1
if not exist "sdk_ws_20\project3_app\Debug\project3_app.elf" (echo SDK build FAILED. See sdk_build20.log & goto end)
echo [2/3] Programming Zybo over JTAG. Log: program_zybo20.log
call "C:\Users\oyb03\SDK\2017.4\bin\xsct.bat" program_zybo.tcl 20 > program_zybo20.log 2>&1
type program_zybo20.log
echo [3/3] Serial check (sends S to the Zybo UART). Log: serial_test.log
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0serial_test.ps1"
:end
echo.
echo ===== Finished =====
pause

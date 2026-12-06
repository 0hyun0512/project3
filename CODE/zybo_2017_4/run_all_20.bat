@echo off
rem One-click build + program + serial check for Zybo Z7-20 (xc7z020)
cd /d "%~dp0"
rem Remove the previous HDF so a failed build cannot fall back to old hardware.
if exist "build-20\project3.hdf" del /q "build-20\project3.hdf"
echo [1/4] Vivado build for Zybo Z7-20 (about 5-10 min). Log: build20.log
call "C:\Users\oyb03\Vivado\2017.4\bin\vivado.bat" -mode batch -log build20.log -journal build20.jou -notrace -source build_2017.tcl -tclargs 20 > nul 2>&1
if not exist "build-20\project3.hdf" (echo Vivado build FAILED. See build20.log & goto end)
echo [2/4] SDK build. Log: sdk_build20.log
call "C:\Users\oyb03\SDK\2017.4\bin\xsct.bat" sdk_build.tcl 20 > sdk_build20.log 2>&1
if not exist "sdk_ws_20\project3_app\Debug\project3_app.elf" (echo SDK build FAILED. See sdk_build20.log & goto end)
echo [3/4] Programming Zybo over JTAG. Log: program_zybo20.log
call "C:\Users\oyb03\SDK\2017.4\bin\xsct.bat" program_zybo.tcl 20 > program_zybo20.log 2>&1
type program_zybo20.log
echo [4/4] Serial check (sends S to the Zybo UART). Log: serial_test.log
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0serial_test.ps1"
:end
echo.
echo ===== Finished =====
pause

@echo off
rem Send S to the Zybo over USB-UART and save the reply to serial_test.log
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0serial_test.ps1"
echo.
echo ===== Saved to serial_test.log =====
pause

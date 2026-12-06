@echo off
rem Live view of the Zybo PC UART (COM11). Keys are shown in the window. Close with X.
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0serial_live.ps1"
pause

@echo off
rem Double-click this file to install, update or repair NFS GT.
rem No administrator rights are needed. Nothing else is needed.
setlocal
cd /d "%~dp0"
powershell -NoProfile -STA -ExecutionPolicy Bypass -File "%~dp0Install-NFSGT.ps1" %*
echo.
echo You can close this window.
pause >nul

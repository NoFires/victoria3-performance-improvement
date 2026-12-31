@echo off
chcp 65001 >nul
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0setup_steam_launch.ps1" -Lang zh %*
set "V3_EXIT=%ERRORLEVEL%"
echo.
pause
exit /b %V3_EXIT%

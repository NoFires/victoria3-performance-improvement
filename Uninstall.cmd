@echo off
setlocal DisableDelayedExpansion
set "ps=%ProgramFiles%\PowerShell\7\pwsh.exe"
if not exist "%ps%" set "ps=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
if "%~1"=="" goto interactive
"%ps%" -NoProfile -File "%~dp0install_chain.ps1" -Uninstall -GameDir "%~f1"
exit /b %errorlevel%

:interactive
"%ps%" -NoProfile -File "%~dp0install_chain.ps1" -Uninstall
set "result=%errorlevel%"
pause
exit /b %result%

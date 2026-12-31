@echo off
chcp 65001 >nul
setlocal
title V3ModFramework 管理器
python "%~dp0tools\v3mf_manager.py" %*
set "EXIT_CODE=%ERRORLEVEL%"
if not "%EXIT_CODE%"=="0" (
    echo.
    echo [提示] 管理器异常退出，退出码=%EXIT_CODE%。
    pause
)
exit /b %EXIT_CODE%

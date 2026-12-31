@echo off
chcp 65001 >nul
setlocal
title V3ModFramework 一键编译框架与示例
python "%~dp0tools\v3mf_build.py" --all %*
set "EXIT_CODE=%ERRORLEVEL%"
if not "%EXIT_CODE%"=="0" (
    echo.
    echo [失败] 编译或自检未通过，退出码=%EXIT_CODE%。
    pause
) else (
    echo.
    echo [成功] 全部编译与检查任务已完成。
    if "%~1"=="" pause
)
exit /b %EXIT_CODE%

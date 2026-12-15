@echo off
setlocal
cd /d "%~dp0.."

where py >nul 2>&1
if %errorlevel%==0 (
    py -3 tools\generate_secrets.py
) else (
    python tools\generate_secrets.py
)

if errorlevel 1 (
    echo.
    echo secrets.h の生成に失敗しました。.env と Python の設定を確認してください。
    pause
    exit /b 1
)

echo.
echo secrets.h を生成しました。
pause

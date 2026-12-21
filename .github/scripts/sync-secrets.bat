@echo off
setlocal
chcp 65001 >nul
title Sync GitHub Secrets (.env.secrets)

cd /d "%~dp0..\.."

powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0sync-secrets.ps1"
set "EXIT_CODE=%ERRORLEVEL%"

echo.
pause
exit /b %EXIT_CODE%

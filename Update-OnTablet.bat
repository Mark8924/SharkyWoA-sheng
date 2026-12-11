@echo off
setlocal EnableExtensions DisableDelayedExpansion
title SharkyWoA-sheng Direct On-Tablet Updater (Xiaomi Pad 6S Pro)

set "ROOT_DIR=%~dp0"
if "%ROOT_DIR:~-1%"=="\" set "ROOT_DIR=%ROOT_DIR:~0,-1%"
set "PS1=%ROOT_DIR%\scripts\Update-OnTablet.ps1"

if not exist "%PS1%" (
    echo [ERROR] Missing "%PS1%".
    echo         Please extract the entire SharkyWoA-sheng release ZIP before running Update-OnTablet.bat.
    pause
    exit /b 1
)

net session >nul 2>&1
if errorlevel 1 (
    echo [INFO] Requesting Administrator privileges ^(UAC^)...
    powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath 'cmd.exe' -Verb RunAs -ArgumentList '/c \"\"%~f0\" %*\"'"
    exit /b %errorlevel%
)

powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%PS1%" -PackageRoot "%ROOT_DIR%" %*
set "RC=%ERRORLEVEL%"
exit /b %RC%

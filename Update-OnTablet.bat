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

REM Check true Administrator token without relying on "net session" (which fails when LanmanServer is stopped).
REM When UAC elevation is needed, elevate directly into Update-OnTablet.ps1 instead of re-invoking this .bat,
REM making an infinite UAC relaunch loop impossible.
"%SystemRoot%\System32\fltmc.exe" >nul 2>&1
if not errorlevel 1 goto :run_direct

set "WS_ROOT=%ROOT_DIR%"
set "WS_PS1=%PS1%"
set "WS_ARGS=%*"

powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -Command "$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator); if ($isAdmin) { exit 200 }; Write-Host '[INFO] Requesting Administrator privileges (UAC)...'; $q = [char]34; $argLine = '-NoLogo -NoProfile -ExecutionPolicy Bypass -File ' + $q + $env:WS_PS1 + $q + ' -PackageRoot ' + $q + $env:WS_ROOT + $q; if ($env:WS_ARGS) { $argLine = $argLine + ' ' + $env:WS_ARGS }; try { $p = Start-Process -FilePath 'powershell.exe' -Verb RunAs -ArgumentList $argLine -Wait -PassThru; exit $p.ExitCode } catch { Write-Host ('[ERROR] UAC elevation failed or was cancelled: ' + $_.Exception.Message); exit 199 }"
set "ELEV_RC=%ERRORLEVEL%"
if "%ELEV_RC%"=="200" goto :run_direct
if "%ELEV_RC%"=="199" (
    pause
    exit /b 1
)
exit /b %ELEV_RC%

:run_direct
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%PS1%" -PackageRoot "%ROOT_DIR%" %*
set "RC=%ERRORLEVEL%"
exit /b %RC%

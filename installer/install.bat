@echo off
setlocal EnableExtensions DisableDelayedExpansion
set "ERRORLEVEL="
set "PYTHONUTF8=1"
set "PYTHONIOENCODING=utf-8"
title WinSheng One-Click Windows 11 26H2 ARM64 Installer (Xiaomi Pad 6S Pro)

set "BAT_SELF=%~f0"
set "BAT_ORIG_CWD=%CD%"
set "BAT_RAW_ARGS=%*"
set "SCRIPT_DIR=%~dp0"
set "RELEASE_DIR="
set "WORK_DIR_OVERRIDE="
if defined WORK_DIR set "WORK_DIR_OVERRIDE=%WORK_DIR%"
set "UEFI_IMG_OVERRIDE="
if defined UEFI_IMG set "UEFI_IMG_OVERRIDE=%UEFI_IMG%"

REM Official Microsoft static CDN for Windows 11 ARM64 (en-US, multi-edition, 6.80 GiB)
set "DEFAULT_WIN11_ISO_URL=https://software-static.download.prss.microsoft.com/dbazure/888969d5-f34g-4e03-ac9d-1f9786c66749/26200.6584.250915-1905.25h2_ge_release_svc_refresh_CLIENT_CONSUMER_A64FRE_en-us.iso"
set "DEFAULT_WIN11_ISO_BYTES=7299147776"
set "DEFAULT_WIN11_ISO_NAME=Win11_ARM64_en-US.iso"

set "ACTION="
set "ACTION_FROM_CLI=0"
set "ACTION_CONFLICT="
set "INSTALL_ONLY_USED="
set "RESTORE_ONLY_USED="
set "RAM_GB="
set "MODE="
set "WIN_GB="
set "REPARTITION="
set "WIPE_USERDATA="
set "WIN_USER="
set "WIN_PASS="
set "PASS_SPECIFIED=0"
set "ISO_PATH="
set "AUTO_DOWNLOAD_ISO=0"
set "FLASH_UEFI="
set "BOOT_RESTORE="
set "STOCK_BOOT="
set "BACKUP_GPT="
set "WIM_INDEX="
set "NON_INTERACTIVE=0"
set "DRY_RUN=0"
set "CONFIRM_SINGLE_BOOT=0"
set "CONFIRM_LEGACY_SLOT=0"
set "FASTBOOT_EXE="
set "WS_ELEVATED=0"
set "WS_ELEV_EXTRA="

:parse_args
if "%~1"=="" if "%1"=="" goto :args_done
if "%~1"=="" (
    echo [ERROR] Unexpected empty argument in command line.
    goto :usage_err
)
if /i "%~1"=="-h" goto :usage
if /i "%~1"=="--help" goto :usage
if /i "%~1"=="--release-dir" (
    call :require_opt_val "%~1" "%~2"
    if errorlevel 1 goto :usage_err
    set "RELEASE_DIR=%~2"
    shift
    shift
    goto :parse_args
)
if /i "%~1"=="--action" (
    call :require_opt_val "%~1" "%~2"
    if errorlevel 1 goto :usage_err
    call :set_action_cli "%~2"
    shift
    shift
    goto :parse_args
)
if /i "%~1"=="--update-drivers" (
    call :set_action_cli "update-drivers"
    shift
    goto :parse_args
)
if /i "%~1"=="--restore-android" (
    call :set_action_cli "restore-android"
    shift
    goto :parse_args
)
if /i "%~1"=="--ram" (
    call :require_opt_val "%~1" "%~2"
    if errorlevel 1 goto :usage_err
    set "RAM_GB=%~2"
    set "INSTALL_ONLY_USED=1"
    shift
    shift
    goto :parse_args
)
if /i "%~1"=="--mode" (
    call :require_opt_val "%~1" "%~2"
    if errorlevel 1 goto :usage_err
    set "MODE=%~2"
    set "INSTALL_ONLY_USED=1"
    shift
    shift
    goto :parse_args
)
if /i "%~1"=="--win-gb" (
    call :require_opt_val "%~1" "%~2"
    if errorlevel 1 goto :usage_err
    set "WIN_GB=%~2"
    set "INSTALL_ONLY_USED=1"
    shift
    shift
    goto :parse_args
)
if /i "%~1"=="--repartition" (
    call :require_opt_val "%~1" "%~2"
    if errorlevel 1 goto :usage_err
    set "REPARTITION=%~2"
    set "INSTALL_ONLY_USED=1"
    shift
    shift
    goto :parse_args
)
if /i "%~1"=="--wipe-userdata" (
    call :require_opt_val "%~1" "%~2"
    if errorlevel 1 goto :usage_err
    set "WIPE_USERDATA=%~2"
    shift
    shift
    goto :parse_args
)
if /i "%~1"=="--user" (
    call :require_opt_val "%~1" "%~2"
    if errorlevel 1 goto :usage_err
    set "WIN_USER=%~2"
    set "INSTALL_ONLY_USED=1"
    shift
    shift
    goto :parse_args
)
if /i "%~1"=="--pass" (
    if "%2"=="" (
        echo [ERROR] Missing value for option "--pass" ^(pass "" for empty password^).
        goto :usage_err
    )
    call :check_pass_val "%~2"
    if errorlevel 1 goto :usage_err
    set "WIN_PASS=%~2"
    set "PASS_SPECIFIED=1"
    set "INSTALL_ONLY_USED=1"
    shift
    shift
    goto :parse_args
)
if /i "%~1"=="--iso" (
    call :require_opt_val "%~1" "%~2"
    if errorlevel 1 goto :usage_err
    set "ISO_PATH=%~2"
    set "INSTALL_ONLY_USED=1"
    shift
    shift
    goto :parse_args
)
if /i "%~1"=="--download-iso" (
    set "AUTO_DOWNLOAD_ISO=1"
    set "INSTALL_ONLY_USED=1"
    shift
    goto :parse_args
)
if /i "%~1"=="--index" (
    call :require_opt_val "%~1" "%~2"
    if errorlevel 1 goto :usage_err
    set "WIM_INDEX=%~2"
    set "INSTALL_ONLY_USED=1"
    shift
    shift
    goto :parse_args
)
if /i "%~1"=="--uefi" (
    call :require_opt_val "%~1" "%~2"
    if errorlevel 1 goto :usage_err
    set "UEFI_IMG_OVERRIDE=%~2"
    set "INSTALL_ONLY_USED=1"
    shift
    shift
    goto :parse_args
)
if /i "%~1"=="--flash-uefi" (
    call :require_opt_val "%~1" "%~2"
    if errorlevel 1 goto :usage_err
    set "FLASH_UEFI=%~2"
    set "INSTALL_ONLY_USED=1"
    shift
    shift
    goto :parse_args
)
if /i "%~1"=="--confirm-single-boot" (
    set "CONFIRM_SINGLE_BOOT=1"
    set "INSTALL_ONLY_USED=1"
    shift
    goto :parse_args
)
if /i "%~1"=="--confirm-legacy-slot" (
    set "CONFIRM_LEGACY_SLOT=1"
    set "INSTALL_ONLY_USED=1"
    shift
    goto :parse_args
)
if /i "%~1"=="--boot-restore" (
    call :require_opt_val "%~1" "%~2"
    if errorlevel 1 goto :usage_err
    set "BOOT_RESTORE=%~2"
    set "RESTORE_ONLY_USED=1"
    shift
    shift
    goto :parse_args
)
if /i "%~1"=="--stock-boot" (
    call :require_opt_val "%~1" "%~2"
    if errorlevel 1 goto :usage_err
    set "STOCK_BOOT=%~2"
    set "RESTORE_ONLY_USED=1"
    shift
    shift
    goto :parse_args
)
if /i "%~1"=="--backup-gpt" (
    call :require_opt_val "%~1" "%~2"
    if errorlevel 1 goto :usage_err
    set "BACKUP_GPT=%~2"
    set "RESTORE_ONLY_USED=1"
    shift
    shift
    goto :parse_args
)
if /i "%~1"=="--non-interactive" (
    set "NON_INTERACTIVE=1"
    shift
    goto :parse_args
)
if /i "%~1"=="--dry-run" (
    set "DRY_RUN=1"
    shift
    goto :parse_args
)
if /i "%~1"=="--ws-elevated" (
    set "WS_ELEVATED=1"
    shift
    goto :parse_args
)
if /i "%~1"=="--ws-cwd" (
    if not "%~2"=="" cd /d "%~2" >nul 2>&1
    shift
    shift
    goto :parse_args
)
echo [ERROR] Unknown option: %~1
goto :usage_err

:usage
echo Usage: install.bat [options]
echo   --release-dir ^<dir^>       Path to extracted SharkyWoA-sheng folder
echo   --action install^|update-drivers^|restore-android
echo                             Action: fresh install, update all drivers + UEFI, or restore stock single-boot Android
echo   --update-drivers          Shorthand for --action update-drivers ^(update all drivers + UEFI^)
echo   --restore-android         Shorthand for --action restore-android ^(remove Dual-Boot Windows ^& restore stock Android GPT^)
echo   --ram 8^|12^|16             Tablet RAM variant ^(selects UEFI memory map, default: interactive prompt^)
echo   --mode dual^|single        Layout mode ^(default: interactive prompt^)
echo   --win-gb ^<GB^>             Windows partition size in GB for dual-boot fresh install ^(min 32, default 64^)
echo   --repartition yes^|no      Resize userdata in dual-boot fresh install ^(default: yes; erases Android userdata+metadata^)
echo   --wipe-userdata yes^|no    Erase Android userdata+metadata ^(fresh dual-boot repartition requires yes; restore-android defaults to no^)
echo   --user ^<username^>         Windows local administrator username ^(default: sheng^)
echo   --pass ^<password^>         Windows password ^(empty allowed for auto-logon^)
echo   --iso ^<path\to\win11.iso^> Path to local Windows 11 ARM64 ISO
echo   --download-iso            Auto-download official en-US Windows 11 ARM64 ISO from Microsoft CDN
echo   --index ^<N^>               WIM/ESD edition index for fresh install ^(default: auto-detect Pro / IoT Enterprise LTSC^)
echo   --uefi ^<path\to\uefi.img^> Override UEFI image ^(default: selected dist\UEFI-sheng image^)
echo   --flash-uefi dualboot^|auto^|legacy-slot^|no  dualboot=single-slot multi-OS ^(alias: yes^), auto=in-place update, legacy-slot=fresh install only, no=temp boot
echo   --confirm-single-boot     Non-interactive confirmation that erasing 'super' ^& 'rescue' in --mode single is intended
echo   --confirm-legacy-slot     Non-interactive confirmation that active boot slot is Stock HyperOS before --flash-uefi legacy-slot
echo   --boot-restore keep^|switch-slot^|flash     Boot action for --restore-android: keep, switch-slot ^(legacy 2-slot^), or flash stock boot.img
echo   --stock-boot ^<boot.img^>   Genuine stock HyperOS boot.img for --restore-android ^(implies --boot-restore flash^)
echo   --backup-gpt ^<gpt.bin^>    Optional original 45,056-byte stock gpt_both0.bin backup for --restore-android
echo   --non-interactive         Do not prompt or pause ^(use CLI flags / defaults^)
echo   --dry-run                 Generate/verify payload or GPT only; do not touch tablet
exit /b 0

:usage_err
call :maybe_pause
exit /b 1

:args_done
echo ========================================================================
echo   WinSheng One-Click Windows 11 26H2 ARM64 Installer ^(Xiaomi Pad 6S Pro^)
echo   Windows Host Edition ^(Synced with install.sh^)
echo ========================================================================
echo.

if defined ACTION_CONFLICT (
    echo [ERROR] Conflicting actions specified: %ACTION_CONFLICT%
    call :maybe_pause
    exit /b 1
)

REM --- 0. Smart on-tablet detection: offer zero-PC direct Update-OnTablet.bat when run ON the ARM64 tablet ---
set "HANDOFF_DONE=0"
set "HANDOFF_RC=0"
if /i not "%ACTION%"=="restore-android" if "%NON_INTERACTIVE%"=="0" if "%DRY_RUN%"=="0" if /i "%PROCESSOR_ARCHITECTURE%"=="ARM64" (
    if exist "%SCRIPT_DIR%..\Update-OnTablet.bat" (
        if exist "C:\WinSheng" call :offer_tablet_handoff
    )
)
if "%HANDOFF_DONE%"=="1" exit /b %HANDOFF_RC%

REM --- 1. Discover Python 3.9+ executable (avoid Microsoft Store stub) ---
set "PYTHON_EXE="
set "PYTHON_ARG="
call :find_python
if not defined PYTHON_EXE (
    echo [ERROR] Python 3.9+ is required to generate WinSheng payload and GPT images.
    echo         Install Python 3 from https://www.python.org/downloads/ and re-run.
    call :maybe_pause
    exit /b 1
)
echo [OK] Using Python: "%PYTHON_EXE%" %PYTHON_ARG%

REM --- 1b. Select & validate operation FIRST (so release discovery matches action and restore-android skips UAC/ISO) ---
if "%NON_INTERACTIVE%"=="0" (
    if not defined ACTION (
        echo.
        echo Select operation:
        echo   1^) Fresh Install            ^(Install Windows 11 26H2 ARM64 + all signed SM8550 drivers ^& UMDs^)
        echo   2^) Update All Drivers + UEFI ^(Keep existing Windows 11 ^& personal data, update drivers/UMDs/firmware + in-place UEFI^)
        echo   3^) Restore Stock Android    ^(Remove Dual-Boot Windows partitions ^& restore full-disk Android userdata; no ISO/UAC needed^)
        set "ACTION_CHOICE="
        set /p "ACTION_CHOICE=Enter choice [1/2/3] (default 1): "
        call :resolve_action_choice
        if errorlevel 1 (
            call :maybe_pause
            exit /b 1
        )
    )
)
if not defined ACTION set "ACTION=install"
if /i "%ACTION%"=="restore-android" (
    set "ACTION=restore-android"
) else if /i "%ACTION%"=="update-drivers" (
    set "ACTION=update-drivers"
) else if /i "%ACTION%"=="install" (
    set "ACTION=install"
) else (
    echo [ERROR] Invalid --action "%ACTION%". Expected "install", "update-drivers", or "restore-android".
    call :maybe_pause
    exit /b 1
)
if "%ACTION%"=="restore-android" if defined INSTALL_ONLY_USED (
    echo [ERROR] Install/update-only options cannot be combined with --action restore-android.
    call :maybe_pause
    exit /b 1
)
if not "%ACTION%"=="restore-android" if defined RESTORE_ONLY_USED (
    echo [ERROR] Restore-only options ^(--boot-restore/--stock-boot/--backup-gpt^) require --action restore-android.
    call :maybe_pause
    exit /b 1
)

REM --- 2. Locate & validate SharkyWoA release package directory layout compatible with selected ACTION ---
set "REPO_ROOT="
set "INSTALLER_DIR="
call :resolve_release_layout
if not "%ERRORLEVEL%"=="0" (
    call :maybe_pause
    exit /b 1
)
if defined WORK_DIR_OVERRIDE (
    set "WORK_DIR=%WORK_DIR_OVERRIDE%"
) else (
    set "WORK_DIR=%REPO_ROOT%\out_installer"
)
echo [OK] Release root : "%REPO_ROOT%"
echo [OK] Installer dir: "%INSTALLER_DIR%"

if "%ACTION%"=="restore-android" goto :do_restore_android

if not exist "%REPO_ROOT%\scripts\FixWcn7850PciePm.ps1" (
    echo [WARN] scripts\FixWcn7850PciePm.ps1 not found under "%REPO_ROOT%" ^(are you on an older release?^).
)

REM --- 2b. Check WIM/ISO engine: prefer fast zero-UAC 7z + wimlib-imagex if present; else Admin DISM ---
set "SEVENZIP_EXE="
set "WIMLIB_EXE="
set "USE_WIMLIB=0"
set "NEED_ISO_ENGINE=1"
if "%DRY_RUN%"=="1" if "%NON_INTERACTIVE%"=="1" if not defined ISO_PATH set "NEED_ISO_ENGINE=0"
call :find_wim_tools
if "%USE_WIMLIB%"=="1" (
    echo [OK] Fast WIM/ISO engine: "%SEVENZIP_EXE%" + "%WIMLIB_EXE%"
) else if "%NEED_ISO_ENGINE%"=="0" (
    echo [OK] Dry-run without ISO: skipping WIM/ISO engine check and UAC elevation.
) else (
    call :check_is_admin
    if errorlevel 1 (
        if "%WS_ELEVATED%"=="1" (
            echo [ERROR] Administrator privileges are still unavailable after UAC elevation.
            echo         Right-click install.bat and choose "Run as administrator",
            echo         or place 7-Zip + wimlib-imagex.exe under tools\wimlib\ for non-admin operation.
            call :maybe_pause
            exit /b 1
        )
        if "%ACTION_FROM_CLI%"=="0" set "WS_ELEV_EXTRA=--action %ACTION%"
        echo [INFO] Requesting Administrator privileges ^(UAC^) for Windows Mount-DiskImage / DISM...
        call :elevate_uac
        if errorlevel 1 (
            call :maybe_pause
            exit /b 1
        )
        exit /b 0
    )
    echo [OK] WIM/ISO engine: Windows built-in Mount-DiskImage + DISM ^(Administrator^)
)

set "HAS_PAYLOAD_ACTION=0"
findstr /i /c:"--action" "%INSTALLER_DIR%\generate_payload.py" >nul 2>&1
if not errorlevel 1 set "HAS_PAYLOAD_ACTION=1"
set "HAS_PAYLOAD_UEFI=0"
findstr /i /c:"--uefi-img" "%INSTALLER_DIR%\generate_payload.py" >nul 2>&1
if not errorlevel 1 set "HAS_PAYLOAD_UEFI=1"
set "HAS_PAYLOAD_NONINT=0"
findstr /i /c:"--non-interactive" "%INSTALLER_DIR%\generate_payload.py" >nul 2>&1
if not errorlevel 1 set "HAS_PAYLOAD_NONINT=1"

if "%ACTION%"=="update-drivers" if "%HAS_PAYLOAD_ACTION%"=="0" (
    echo [ERROR] --update-drivers is not supported by this generate_payload.py!
    call :maybe_pause
    exit /b 1
)

REM --- 3. Interactive prompts (matching install.sh order, skipped if --non-interactive) ---
if "%NON_INTERACTIVE%"=="0" (
    if not defined ISO_PATH if "%AUTO_DOWNLOAD_ISO%"=="0" (
        echo.
        for %%I in ("%SCRIPT_DIR%*.iso") do (
            echo [TIP] Found local ISO next to script: "%%~fI"
        )
        echo Select Windows 11 ARM64 ISO source:
        echo   1^) Auto-download official en-US Windows 11 ARM64 ISO from Microsoft CDN ^(~6.80 GiB, resumable^)
        echo   2^) Use an existing local ISO file
        set "ISO_SRC_CHOICE="
        set /p "ISO_SRC_CHOICE=Enter choice [1/2] (default 1): "
        call :resolve_iso_src_choice
        if errorlevel 1 (
            call :maybe_pause
            exit /b 1
        )
    )
)

if "%NON_INTERACTIVE%"=="0" (
    if not defined RAM_GB if not defined UEFI_IMG_OVERRIDE (
        echo.
        echo Select tablet RAM variant ^(UEFI Memory Map^):
        echo   1^) 8GB RAM  ^(UEFI-sheng.img^)
        echo   2^) 12GB RAM ^(UEFI-sheng-12gb.img^)
        echo   3^) 16GB RAM ^(UEFI-sheng-16gb.img^)
        set "RAM_CHOICE="
        set /p "RAM_CHOICE=Enter choice [1/2/3] (default 1): "
        call :resolve_ram_choice
        if errorlevel 1 (
            call :maybe_pause
            exit /b 1
        )
    )
)
if not defined RAM_GB set "RAM_GB=8"
if not "%RAM_GB%"=="8" if not "%RAM_GB%"=="12" if not "%RAM_GB%"=="16" (
    echo [ERROR] Invalid --ram "%RAM_GB%". Expected "8", "12", or "16".
    call :maybe_pause
    exit /b 1
)

if defined UEFI_IMG_OVERRIDE (
    set "UEFI_IMG=%UEFI_IMG_OVERRIDE:"=%"
) else (
    if "%RAM_GB%"=="12" (
        set "UEFI_IMG=%REPO_ROOT%\dist\UEFI-sheng-12gb.img"
    ) else if "%RAM_GB%"=="16" (
        set "UEFI_IMG=%REPO_ROOT%\dist\UEFI-sheng-16gb.img"
    ) else (
        set "UEFI_IMG=%REPO_ROOT%\dist\UEFI-sheng.img"
    )
)
for %%F in ("%UEFI_IMG%") do set "UEFI_BASENAME=%%~nxF"
set "DUALBOOT_SHIM=%REPO_ROOT%\dist\BootShim.Dualboot.bin"
if "%RAM_GB%"=="12" (
    set "UEFI_FD=%REPO_ROOT%\dist\SILICIUM_UEFI_12GB.fd"
) else if "%RAM_GB%"=="16" (
    set "UEFI_FD=%REPO_ROOT%\dist\SILICIUM_UEFI_16GB.fd"
) else (
    set "UEFI_FD=%REPO_ROOT%\dist\SILICIUM_UEFI.fd"
)

if "%NON_INTERACTIVE%"=="0" (
    if not defined MODE (
        echo.
        if "%ACTION%"=="update-drivers" (
            echo Select existing Windows partition layout:
            echo   1^) Dual-Boot  ^(WINESP + WINSTAGE + WIN11^)
            echo   2^) Single-Boot ^(rescue + super + userdata^)
        ) else (
            echo Select installation mode:
            echo   1^) Dual-Boot  ^(Keep HyperOS Android + Windows 11; fresh repartition erases Android userdata^)
            echo   2^) Single-Boot ^(Full-disk Windows 11 on userdata; ERASES HyperOS Android 'super' ^& 'rescue'^)
        )
        set "MODE_CHOICE="
        set /p "MODE_CHOICE=Enter choice [1/2] (default 1): "
        call :resolve_mode_choice
        if errorlevel 1 (
            call :maybe_pause
            exit /b 1
        )
    )
)
if not defined MODE set "MODE=dual"
if /i not "%MODE%"=="dual" if /i not "%MODE%"=="single" (
    echo [ERROR] Invalid mode "%MODE%". Expected "dual" or "single".
    call :maybe_pause
    exit /b 1
)

if /i "%MODE%"=="dual" (
    set "MODE=dual"
    set "ESP_PART=30"
    set "STAGE_PART_NUM=31"
    set "WIN_PART=32"
    set "STAGE_PART=winstage"
    set "ESP_NAME=winesp"
) else (
    set "MODE=single"
    set "ESP_PART=27"
    set "STAGE_PART_NUM=28"
    set "WIN_PART=29"
    set "STAGE_PART=super"
    set "ESP_NAME=rescue"
)

if "%NON_INTERACTIVE%"=="1" goto :after_prompts
if not "%ACTION%"=="install" goto :prompt_flash_uefi
if "%MODE%"=="dual" if not defined REPARTITION (
    set "REPART_IN="
    set /p "REPART_IN=Repartition / shrink userdata for Windows? [Y/n] (default Y): "
    call :resolve_repart_choice
    if errorlevel 1 (
        call :maybe_pause
        exit /b 1
    )
)
if "%MODE%"=="dual" if /i "%REPARTITION%"=="yes" if not defined WIN_GB (
    set /p "WIN_GB=Enter Windows partition size in GB (min 32, default 64): "
)
if "%MODE%"=="dual" if /i "%REPARTITION%"=="yes" (
    set "WS_PROMPT_WIPE=0"
    if not defined WIPE_USERDATA set "WS_PROMPT_WIPE=1"
    if /i "%WIPE_USERDATA%"=="yes" set "WS_PROMPT_WIPE=1"
)
if "%MODE%"=="dual" if /i "%REPARTITION%"=="yes" if "%WS_PROMPT_WIPE%"=="1" (
    echo.
    echo [WARNING] Fresh Dual-Boot repartition shrinks LUN 0 'userdata' without resizing Android's filesystem.
    echo           To prevent Android F2FS corruption, shrunk 'userdata' + 'metadata' MUST be erased
    echo           ^(HyperOS system 'super' is preserved; Android will boot fresh with the new size^).
    set "WIPE_IN="
    set /p "WIPE_IN=Confirm erasing Android userdata + metadata for fresh repartition? [y/N]: "
    call :resolve_wipe_choice
    if errorlevel 1 (
        call :maybe_pause
        exit /b 1
    )
)
if "%MODE%"=="dual" if /i "%REPARTITION%"=="yes" if /i "%WIPE_USERDATA%"=="no" (
    echo [ABORT] Fresh Dual-Boot repartition cancelled. Device was NOT modified.
    echo         If Dual-Boot partitions already exist, re-run and choose N for repartition ^(--repartition no^).
    call :maybe_pause
    exit /b 1
)
if not defined WIN_USER (
    set /p "WIN_USER=Enter Windows username (default sheng): "
)
if "%PASS_SPECIFIED%"=="0" if not defined WIN_PASS (
    set /p "WIN_PASS=Enter Windows password (leave empty for passwordless auto-logon): "
)
:prompt_flash_uefi
if not defined FLASH_UEFI (
    echo.
    if "%ACTION%"=="update-drivers" (
        echo Select UEFI update method:
        echo   1^) Auto in-place update ^(default: WinPE auto-detects Single-Slot Dualboot or legacy UEFI and updates in-place, NEVER overwrites HyperOS^)
        echo   2^) Install or migrate from legacy 2-slot to Single-Slot Multi-OS Sharky Boot Menu ^(patches HyperOS slot in-place; auto-switches from legacy 2-slot^)
        echo   3^) Temporary fastboot boot only ^(do not modify any boot partition^)
        set "FLASH_UEFI_CHOICE="
        set /p "FLASH_UEFI_CHOICE=Enter choice [1/2/3] (default 1): "
    ) else (
        echo Select UEFI boot method:
        echo   1^) Single-Slot Multi-OS Sharky Boot Menu ^(recommended: patches active HyperOS boot slot in-place, supports Windows/HyperOS/Linux/Fastboot^)
        echo   2^) Temporary fastboot boot only ^(does not modify boot_a/boot_b^)
        echo   3^) Legacy 2-slot ^(fresh install only; requires active slot to be Stock HyperOS^)
        set "FLASH_UEFI_CHOICE="
        set /p "FLASH_UEFI_CHOICE=Enter choice [1/2/3] (default 1): "
    )
    call :resolve_flash_uefi_choice
    if errorlevel 1 (
        call :maybe_pause
        exit /b 1
    )
)
:after_prompts

if "%ACTION%"=="update-drivers" (
    if defined REPARTITION (
        echo [ERROR] --repartition cannot be used with --action update-drivers.
        call :maybe_pause
        exit /b 1
    )
    if defined WIPE_USERDATA (
        echo [ERROR] --wipe-userdata cannot be used with --action update-drivers.
        call :maybe_pause
        exit /b 1
    )
    set "REPARTITION=no"
) else if "%MODE%"=="single" (
    if defined REPARTITION (
        echo [ERROR] --repartition cannot be used with --mode single.
        call :maybe_pause
        exit /b 1
    )
    set "REPARTITION=no"
) else (
    if not defined REPARTITION set "REPARTITION=yes"
)
if /i not "%REPARTITION%"=="yes" if /i not "%REPARTITION%"=="no" (
    echo [ERROR] Invalid --repartition value "%REPARTITION%". Expected "yes" or "no".
    call :maybe_pause
    exit /b 1
)
if /i "%REPARTITION%"=="yes" set "REPARTITION=yes"
if /i "%REPARTITION%"=="no" set "REPARTITION=no"

if not "%ACTION%"=="install" goto :wipe_not_fresh_repart
if not "%MODE%"=="dual" goto :wipe_not_fresh_repart
if not "%REPARTITION%"=="yes" goto :wipe_not_fresh_repart
if not defined WIPE_USERDATA set "WIPE_USERDATA=yes"
goto :wipe_validate
:wipe_not_fresh_repart
if defined WIPE_USERDATA (
    echo [ERROR] --wipe-userdata is only valid for fresh Dual-Boot repartition ^(--action install --mode dual --repartition yes^) or --restore-android.
    call :maybe_pause
    exit /b 1
)
set "WIPE_USERDATA=no"
:wipe_validate
if /i not "%WIPE_USERDATA%"=="yes" if /i not "%WIPE_USERDATA%"=="no" (
    echo [ERROR] Invalid --wipe-userdata value "%WIPE_USERDATA%". Expected "yes" or "no".
    call :maybe_pause
    exit /b 1
)
if /i "%WIPE_USERDATA%"=="yes" set "WIPE_USERDATA=yes"
if /i "%WIPE_USERDATA%"=="no" set "WIPE_USERDATA=no"
if "%ACTION%"=="install" if "%MODE%"=="dual" if "%REPARTITION%"=="yes" if "%WIPE_USERDATA%"=="no" (
    echo [ERROR] Fresh Dual-Boot repartition shrinks the GPT userdata entry without resizing Android's filesystem;
    echo         '--wipe-userdata no' would corrupt an existing Android filesystem when Windows partitions are written into its tail.
    echo         Use '--wipe-userdata yes' ^(default for fresh repartition^), or '--repartition no' to reinstall on an existing Dual-Boot layout without wiping Android userdata.
    call :maybe_pause
    exit /b 1
)
if not defined FLASH_UEFI (
    if "%ACTION%"=="update-drivers" (
        set "FLASH_UEFI=auto"
    ) else (
        set "FLASH_UEFI=no"
    )
)
if /i "%FLASH_UEFI%"=="yes" set "FLASH_UEFI=dualboot"
if /i not "%FLASH_UEFI%"=="auto" if /i not "%FLASH_UEFI%"=="dualboot" if /i not "%FLASH_UEFI%"=="legacy-slot" if /i not "%FLASH_UEFI%"=="no" (
    echo [ERROR] Invalid --flash-uefi value "%FLASH_UEFI%". Expected "dualboot", "auto", "legacy-slot", or "no".
    call :maybe_pause
    exit /b 1
)
if /i "%FLASH_UEFI%"=="auto" set "FLASH_UEFI=auto"
if /i "%FLASH_UEFI%"=="dualboot" set "FLASH_UEFI=dualboot"
if /i "%FLASH_UEFI%"=="legacy-slot" set "FLASH_UEFI=legacy-slot"
if /i "%FLASH_UEFI%"=="no" set "FLASH_UEFI=no"
if "%ACTION%"=="install" if "%FLASH_UEFI%"=="auto" set "FLASH_UEFI=no"
if "%FLASH_UEFI%"=="legacy-slot" (
    if "%ACTION%"=="update-drivers" (
        echo [ERROR] --flash-uefi legacy-slot is disabled for update-drivers because Fastboot cannot inspect boot_a/boot_b and would overwrite HyperOS if UEFI is already active.
        echo         Use '--flash-uefi auto' or '--flash-uefi dualboot' instead.
        call :maybe_pause
        exit /b 1
    )
    if "%MODE%"=="dual" if "%REPARTITION%"=="no" (
        echo [ERROR] --flash-uefi legacy-slot is disabled for existing Dual-Boot installs ^(--repartition no^) because Fastboot cannot inspect boot_a/boot_b.
        echo         Use '--flash-uefi auto' or '--flash-uefi dualboot' instead.
        call :maybe_pause
        exit /b 1
    )
    if "%DRY_RUN%"=="0" if "%NON_INTERACTIVE%"=="1" if not "%CONFIRM_LEGACY_SLOT%"=="1" (
        echo [ERROR] --flash-uefi legacy-slot in --non-interactive mode requires --confirm-legacy-slot.
        echo         Fastboot cannot inspect boot_a/boot_b; prefer '--flash-uefi dualboot'.
        call :maybe_pause
        exit /b 1
    )
)
if "%MODE%"=="single" if "%DRY_RUN%"=="0" if "%NON_INTERACTIVE%"=="1" if not "%CONFIRM_SINGLE_BOOT%"=="1" (
    echo [ERROR] --mode single in --non-interactive mode requires --confirm-single-boot.
    echo         Single-Boot Windows shares the exact same 29-partition GPT as Stock Android; Fastboot cannot tell them apart,
    echo         and continuing WILL ERASE 'super' and 'rescue' ^(destroying HyperOS Android if present^).
    call :maybe_pause
    exit /b 1
)
if "%FLASH_UEFI%"=="dualboot" (
    if not exist "%DUALBOOT_SHIM%" (
        echo [ERROR] Single-slot Dualboot requires "%DUALBOOT_SHIM%"!
        call :maybe_pause
        exit /b 1
    )
    if not exist "%UEFI_FD%" (
        echo [ERROR] Single-slot Dualboot requires "%UEFI_FD%"!
        call :maybe_pause
        exit /b 1
    )
)
if /i "%WIPE_USERDATA%"=="yes" (set "WIPE_USERDATA=yes") else (set "WIPE_USERDATA=no")

if not defined WIN_GB set "WIN_GB=64"
if not defined WIN_USER set "WIN_USER=sheng"

call :validate_uint "%WIN_GB%"
if errorlevel 1 (
    echo [ERROR] Invalid Windows partition size: "%WIN_GB%". Must be an integer ^>= 32.
    call :maybe_pause
    exit /b 1
)
if "%ACTION%"=="install" if "%MODE%"=="dual" if %WIN_GB% LSS 32 (
    echo [ERROR] Windows partition size must be at least 32 GB ^(got %WIN_GB% GB^).
    call :maybe_pause
    exit /b 1
)

if defined WIM_INDEX (
    call :validate_wim_index
    if errorlevel 1 (
        call :maybe_pause
        exit /b 1
    )
)

if not exist "%WORK_DIR%" mkdir "%WORK_DIR%"

REM Handle --download-iso (matches install.sh download_official_iso)
if "%AUTO_DOWNLOAD_ISO%"=="1" if defined ISO_PATH (
    echo [ERROR] Cannot combine --iso and --download-iso; choose only one ISO source.
    call :maybe_pause
    exit /b 1
)
if "%AUTO_DOWNLOAD_ISO%"=="1" if not defined ISO_PATH (
    if "%DRY_RUN%"=="1" (
        echo [DRY-RUN] Would auto-download official en-US ISO from Microsoft CDN to "%WORK_DIR%\%DEFAULT_WIN11_ISO_NAME%"
    ) else (
        call :download_official_iso
        if errorlevel 1 (
            call :maybe_pause
            exit /b 1
        )
    )
)

REM Strip surrounding quotes from ISO_PATH (drag-and-drop / "Copy as path" in Explorer)
if defined ISO_PATH set "ISO_PATH=%ISO_PATH:"=%"
if not defined ISO_PATH if "%DRY_RUN%"=="0" (
    echo [ERROR] Path to Windows 11 ARM64 ISO is required ^(pass --iso ^<path^> or --download-iso^).
    call :maybe_pause
    exit /b 1
)
if defined ISO_PATH if not exist "%ISO_PATH%" (
    echo [ERROR] ISO file not found: "%ISO_PATH%"
    call :maybe_pause
    exit /b 1
)

if "%DRY_RUN%"=="0" (
    if not exist "%UEFI_IMG%" (
        echo [ERROR] Missing UEFI image: "%UEFI_IMG%"
        if "%RAM_GB%"=="12" echo         Tip: 12GB RAM UEFI ^(dist\UEFI-sheng-12gb.img^) requires SharkyWoA-sheng v1.0.1+!
        call :maybe_pause
        exit /b 1
    )
    call :ensure_fastboot
    if errorlevel 1 (
        call :maybe_pause
        exit /b 1
    )
) else (
    if not exist "%UEFI_IMG%" (
        echo [WARN] UEFI image not found at "%UEFI_IMG%" ^(continuing because --dry-run is active^).
    )
)

set "PAYLOAD_DIR=%WORK_DIR%\payload"
set "STAGE_IMG=%WORK_DIR%\winstage.img"
set "WIM_MNT=%WORK_DIR%\wim_mnt"
set "INDEX_FILE=%WORK_DIR%\effective_wim_index.txt"
set "LOCALE_FILE=%WORK_DIR%\detected_iso_locale.txt"

echo.
echo Configuration Summary:
if "%ACTION%"=="update-drivers" (
    echo   Action      : update-drivers ^(Update All Drivers + UEFI^)
) else (
    echo   Action      : %ACTION%
)
if defined UEFI_IMG_OVERRIDE echo   RAM / UEFI  : custom ^("%UEFI_BASENAME%"^)
if not defined UEFI_IMG_OVERRIDE echo   RAM / UEFI  : %RAM_GB%GB ^("%UEFI_BASENAME%"^)
if "%FLASH_UEFI%"=="dualboot" (
    echo   UEFI Flash  : Single-slot Multi-OS Sharky Boot Menu ^(in-place patch of active HyperOS boot slot inside WinPE^)
) else if "%FLASH_UEFI%"=="auto" (
    echo   UEFI Flash  : Auto in-place update of existing Single-slot Dualboot or legacy UEFI slot inside WinPE ^(HyperOS untouched^)
) else if "%FLASH_UEFI%"=="legacy-slot" (
    echo   UEFI Flash  : Legacy 2-slot: flash to inactive boot slot ^& switch active ^(keeps Android intact^)
) else (
    echo   UEFI Flash  : Temporary fastboot boot only
)
echo   Mode        : %MODE%
if "%ACTION%"=="install" goto :summary_install
echo   Data Safety : Existing Windows partition ^& Android userdata will NOT be formatted
goto :summary_iso
:summary_install
if "%MODE%"=="dual" echo   Repartition : %REPARTITION% ^(Windows = %WIN_GB% GB, ESP = 300 MiB, WipeUserdata = %WIPE_USERDATA%^)
echo   Username    : "%WIN_USER%"
if defined WIN_PASS echo   Password    : ********
if not defined WIN_PASS echo   Password    : ^<empty / auto-logon^>
if defined WIM_INDEX echo   WIM Index   : %WIM_INDEX% ^(user specified^)
if not defined WIM_INDEX echo   WIM Index   : ^<auto-detect Pro / IoT Enterprise LTSC from ISO^>
:summary_iso
if defined ISO_PATH echo   ISO         : "%ISO_PATH%"
if not defined ISO_PATH echo   ISO         : ^<none^>
if "%DRY_RUN%"=="1" echo   Dry-Run     : YES ^(no device flashing^)
echo.

REM --- Step 1/5: Extract ISO (WinPE-only for update-drivers, or full edition inspect + split for install) ---
set "EFFECTIVE_INDEX=3"
if defined WIM_INDEX set "EFFECTIVE_INDEX=%WIM_INDEX%"
set "ISO_LOCALE="
if not defined ISO_PATH (
    echo [1/5] No ISO supplied ^(dry-run^); cleaning previous payload dir and skipping ISO extraction...
    if exist "%PAYLOAD_DIR%" rmdir /s /q "%PAYLOAD_DIR%"
    goto :step2_payload
)
if "%ACTION%"=="update-drivers" (
    echo [1/5] Extracting WinPE ^(boot.wim^) from ISO ^(skipping install.wim split^)...
) else (
    echo [1/5] Extracting ISO, inspecting Windows editions, and splitting install image...
)
set "WS_ACTION=%ACTION%"
set "WS_ISO_PATH=%ISO_PATH%"
set "WS_PAYLOAD_DIR=%PAYLOAD_DIR%"
set "WS_WORK_DIR=%WORK_DIR%"
set "WS_WIM_INDEX=%WIM_INDEX%"
set "WS_INDEX_FILE=%INDEX_FILE%"
set "WS_LOCALE_FILE=%LOCALE_FILE%"
set "WS_NON_INTERACTIVE=%NON_INTERACTIVE%"
set "WS_USE_WIMLIB=%USE_WIMLIB%"
set "WS_7Z_EXE=%SEVENZIP_EXE%"
set "WS_WIMLIB_EXE=%WIMLIB_EXE%"
call :run_py_helper extract-iso
if errorlevel 1 (
    echo [ERROR] ISO extraction / WIM splitting failed!
    call :maybe_pause
    exit /b 1
)

if "%ACTION%"=="install" (
    if exist "%INDEX_FILE%" set /p EFFECTIVE_INDEX=<"%INDEX_FILE%"
    if exist "%LOCALE_FILE%" set /p ISO_LOCALE=<"%LOCALE_FILE%"
)
if "%ACTION%"=="install" if not defined EFFECTIVE_INDEX set "EFFECTIVE_INDEX=1"
if "%ACTION%"=="install" echo [OK] Effective WIM index for WinPE: %EFFECTIVE_INDEX%

:step2_payload
REM --- Step 2/5: Generate WinPE scripts, optional unattend.xml, and driver/firmware/Wi-Fi PM bundle ---
echo [2/5] Generating WinPE scripts and driver/firmware bundle ^(action=%ACTION%^)...
set "GEN_NONINT_ARG="
if "%NON_INTERACTIVE%"=="1" if "%HAS_PAYLOAD_NONINT%"=="1" set "GEN_NONINT_ARG=--non-interactive"
set "GEN_USE_IMG=0"
set "GEN_USE_DB=0"
if "%FLASH_UEFI%"=="dualboot" goto :set_gen_dualboot
if "%FLASH_UEFI%"=="auto" goto :set_gen_auto
goto :run_gen_payload
:set_gen_dualboot
if not exist "%DUALBOOT_SHIM%" goto :run_gen_payload
if not exist "%UEFI_FD%" goto :run_gen_payload
set "GEN_USE_DB=1"
if exist "%UEFI_IMG%" set "GEN_USE_IMG=1"
goto :run_gen_payload
:set_gen_auto
if exist "%UEFI_IMG%" set "GEN_USE_IMG=1"
if exist "%UEFI_IMG%" if exist "%DUALBOOT_SHIM%" if exist "%UEFI_FD%" set "GEN_USE_DB=1"
:run_gen_payload
if not "%HAS_PAYLOAD_ACTION%"=="1" goto :gen_payload_legacy
if "%GEN_USE_IMG%"=="1" if "%GEN_USE_DB%"=="1" goto :gen_payload_img_db
if "%GEN_USE_DB%"=="1" goto :gen_payload_db
if "%GEN_USE_IMG%"=="1" goto :gen_payload_img
goto :gen_payload_plain

:gen_payload_legacy
"%PYTHON_EXE%" %PYTHON_ARG% "%INSTALLER_DIR%\generate_payload.py" --mode "%MODE%" --win-gb %WIN_GB% --esp-part %ESP_PART% --stage-part %STAGE_PART_NUM% --win-part %WIN_PART% --username "%WIN_USER%" --password "%WIN_PASS%" --index %EFFECTIVE_INDEX% --out "%PAYLOAD_DIR%" --skip-iso
goto :after_gen_payload

:gen_payload_img_db
"%PYTHON_EXE%" %PYTHON_ARG% "%INSTALLER_DIR%\generate_payload.py" --action "%ACTION%" --mode "%MODE%" --win-gb %WIN_GB% --esp-part %ESP_PART% --stage-part %STAGE_PART_NUM% --win-part %WIN_PART% --username "%WIN_USER%" --password "%WIN_PASS%" --index %EFFECTIVE_INDEX% %GEN_NONINT_ARG% --flash-uefi "%FLASH_UEFI%" --uefi-img "%UEFI_IMG%" --dualboot-shim "%DUALBOOT_SHIM%" --uefi-fd "%UEFI_FD%" --out "%PAYLOAD_DIR%" --skip-iso
goto :after_gen_payload

:gen_payload_db
"%PYTHON_EXE%" %PYTHON_ARG% "%INSTALLER_DIR%\generate_payload.py" --action "%ACTION%" --mode "%MODE%" --win-gb %WIN_GB% --esp-part %ESP_PART% --stage-part %STAGE_PART_NUM% --win-part %WIN_PART% --username "%WIN_USER%" --password "%WIN_PASS%" --index %EFFECTIVE_INDEX% %GEN_NONINT_ARG% --flash-uefi "%FLASH_UEFI%" --dualboot-shim "%DUALBOOT_SHIM%" --uefi-fd "%UEFI_FD%" --out "%PAYLOAD_DIR%" --skip-iso
goto :after_gen_payload

:gen_payload_img
"%PYTHON_EXE%" %PYTHON_ARG% "%INSTALLER_DIR%\generate_payload.py" --action "%ACTION%" --mode "%MODE%" --win-gb %WIN_GB% --esp-part %ESP_PART% --stage-part %STAGE_PART_NUM% --win-part %WIN_PART% --username "%WIN_USER%" --password "%WIN_PASS%" --index %EFFECTIVE_INDEX% %GEN_NONINT_ARG% --flash-uefi "%FLASH_UEFI%" --uefi-img "%UEFI_IMG%" --out "%PAYLOAD_DIR%" --skip-iso
goto :after_gen_payload

:gen_payload_plain
"%PYTHON_EXE%" %PYTHON_ARG% "%INSTALLER_DIR%\generate_payload.py" --action "%ACTION%" --mode "%MODE%" --win-gb %WIN_GB% --esp-part %ESP_PART% --stage-part %STAGE_PART_NUM% --win-part %WIN_PART% --username "%WIN_USER%" --password "%WIN_PASS%" --index %EFFECTIVE_INDEX% %GEN_NONINT_ARG% --flash-uefi "%FLASH_UEFI%" --out "%PAYLOAD_DIR%" --skip-iso

:after_gen_payload
if not "%ERRORLEVEL%"=="0" (
    echo [ERROR] Payload generation failed!
    goto :fail
)

REM Sync unattend.xml locale with detected ISO language on fresh install
if "%ACTION%"=="install" if defined ISO_LOCALE if exist "%PAYLOAD_DIR%\unattend.xml" (
    set "WS_ISO_LOCALE=%ISO_LOCALE%"
    call :run_py_helper sync-locale
)

if not defined ISO_PATH (
    echo [3/5] No ISO supplied ^(dry-run^); skipping boot.wim injection and winstage.img build.
    echo.
    echo [DRY-RUN] Payload ready at: "%PAYLOAD_DIR%"
    echo [DRY-RUN] Skipping device flashing.
    call :maybe_pause
    exit /b 0
)

REM --- Step 3/5: Inject WinPE automation into boot.wim ---
echo [3/5] Injecting WinPE automation into sources\boot.wim...
set "WS_WIM_MNT=%WIM_MNT%"
set "WS_REPO_ROOT=%REPO_ROOT%"
set "WS_FLASH_UEFI=%FLASH_UEFI%"
call :run_py_helper inject-pe
if errorlevel 1 (
    echo [ERROR] WinPE boot.wim injection failed!
    call :maybe_pause
    exit /b 1
)

REM --- Step 4/5: Build & readback-verify 4K-sector raw FAT32 staging image ---
echo [4/5] Building ^& verifying 4K-sector FAT32 staging image ^(winstage.img^)...
if exist "%STAGE_IMG%" del /f /q "%STAGE_IMG%"
if "%DRY_RUN%"=="1" (
    set "WS_CLEAN_PAYLOAD=0"
) else (
    set "WS_CLEAN_PAYLOAD=1"
)
set "WS_STAGE_IMG=%STAGE_IMG%"
set "WS_MODE=%MODE%"
call :run_py_helper build-stage
if errorlevel 1 (
    echo [ERROR] Failed to build / verify winstage.img!
    call :maybe_pause
    exit /b 1
)

if "%DRY_RUN%"=="1" (
    echo.
    echo [DRY-RUN] Payload ready at: "%PAYLOAD_DIR%"
    echo [DRY-RUN] Staging image ready at: "%STAGE_IMG%"
    echo [DRY-RUN] Skipping device flashing.
    call :maybe_pause
    exit /b 0
)

REM --- Step 5/5: Strict Fastboot device safety checks, repartition, stage flash, optional slot UEFI flash, and boot ---
echo [5/5] Waiting for a SINGLE Xiaomi Pad 6S Pro ^(sheng^) in ABL Fastboot mode...
set "SERIAL="
call :wait_and_verify_fastboot
if not "%ERRORLEVEL%"=="0" goto :fail
echo [OK] Verified single fastboot device: serial=%SERIAL% ^(product=sheng, unlocked=yes^)

set "LEGACY_CUR_SLOT="
set "LEGACY_OTHER_SLOT="
if "%FLASH_UEFI%"=="legacy-slot" (
    call :preflight_legacy_slot
    if errorlevel 1 goto :fail
)

if "%ACTION%"=="install" if "%MODE%"=="dual" if /i "%REPARTITION%"=="yes" (
    call :step5a_repart_dual
    if errorlevel 1 goto :fail
)
if not "%ACTION%"=="install" goto :verify_layout_after_repart
if not "%MODE%"=="dual" goto :verify_layout_after_repart
if /i not "%REPARTITION%"=="yes" goto :verify_layout_after_repart
goto :after_layout_verify
:verify_layout_after_repart
echo [5a/5] Skipping GPT repartition ^(action=%ACTION%, mode=%MODE%, repartition=%REPARTITION%^).
if "%MODE%"=="dual" if exist "%REPO_ROOT%\out_installer\repartition.pending" (
    echo [ERROR] Unfinished GPT repartition detected ^(%REPO_ROOT%\out_installer\repartition.pending^).
    echo         Refusing No Partition resume without completing userdata/metadata erase.
    goto :fail
)
call :verify_mode_layout "%MODE%"
if not "%ERRORLEVEL%"=="0" goto :fail
:after_layout_verify

if "%MODE%"=="single" (
    call :confirm_single_boot_erase
    if errorlevel 1 goto :fail
)

echo [5b/5] Streaming 4K FAT32 WinPE image to '%STAGE_PART%', then clearing previous ESP ^('%ESP_NAME%'^)...
"%FASTBOOT_EXE%" -s "%SERIAL%" erase "%STAGE_PART%"
if not "%ERRORLEVEL%"=="0" (
    echo [ERROR] Failed to erase '%STAGE_PART%' before flashing!
    goto :fail
)
if exist "%INSTALLER_DIR%\flash_raw_sparse.py" (
    "%PYTHON_EXE%" %PYTHON_ARG% "%INSTALLER_DIR%\flash_raw_sparse.py" --serial "%SERIAL%" --partition "%STAGE_PART%" --image "%STAGE_IMG%"
) else (
    "%FASTBOOT_EXE%" -s "%SERIAL%" -S 448M flash "%STAGE_PART%" "%STAGE_IMG%"
)
if not "%ERRORLEVEL%"=="0" (
    echo [ERROR] Failed to flash '%STAGE_PART%'! Previous ESP '%ESP_NAME%' was NOT erased.
    goto :fail
)
del /f /q "%STAGE_IMG%"
REM Erase previous ESP ONLY after winstage has flashed cleanly (install.sh parity)
"%FASTBOOT_EXE%" -s "%SERIAL%" erase "%ESP_NAME%"
if not "%ERRORLEVEL%"=="0" (
    echo [ERROR] Failed to erase previous ESP '%ESP_NAME%'!
    goto :fail
)
echo [5b/5] Rebooting Fastboot cleanly to flush ABL download buffer before booting UEFI...
"%FASTBOOT_EXE%" -s "%SERIAL%" reboot bootloader
if not "%ERRORLEVEL%"=="0" (
    echo [ERROR] Failed to reboot to bootloader after staging flash!
    goto :fail
)
call :wait_fastboot_ready
if not "%ERRORLEVEL%"=="0" goto :fail

if "%FLASH_UEFI%"=="legacy-slot" (
    call :flash_inactive_uefi_slot
    if errorlevel 1 goto :fail
)

if "%ACTION%"=="update-drivers" (
    echo [5c/5] Booting WinSheng UEFI ^("%UEFI_BASENAME%"^) into unattended WinPE Driver + UEFI Updater...
    echo        Existing Windows 11 ^& personal files will be preserved while updating all signed drivers + UMDs + firmware.
) else (
    echo [5c/5] Booting WinSheng UEFI ^("%UEFI_BASENAME%"^) into unattended WinPE installer...
)
"%FASTBOOT_EXE%" -s "%SERIAL%" boot "%UEFI_IMG%"
if not "%ERRORLEVEL%"=="0" (
    echo [ERROR] fastboot boot "%UEFI_IMG%" failed!
    goto :fail
)
echo.
if "%ACTION%"=="update-drivers" (
    echo [OK] WinPE Driver + UEFI Updater launched! Drivers, UMDs, firmware, Wi-Fi PM, and UEFI will update automatically.
) else (
    echo [OK] WinPE installer launched! Windows 11 26H2 ARM64 will install automatically.
)
if "%FLASH_UEFI%"=="dualboot" (
    echo      WinPE will patch your active HyperOS boot slot in-place for Single-Slot Multi-OS Sharky Boot Menu.
    echo      Every reboot ^(from Windows OR HyperOS^) will enter Sharky Boot Menu automatically!
) else if "%FLASH_UEFI%"=="auto" (
    echo      WinPE will automatically update your existing Single-Slot Dualboot or legacy UEFI slot in-place ^(HyperOS untouched^).
) else if "%FLASH_UEFI%"=="legacy-slot" (
    echo      UEFI flashed to boot_%OTHER_SLOT% ^(active^); stock Android preserved on boot_%CUR_SLOT%.
    echo      Rebooting will enter Sharky Boot Menu ^(Windows / HyperOS / Fastboot^).
) else (
    echo      Dual-Boot tip: reboot normally for Android, or fastboot boot "%UEFI_BASENAME%" for Windows 11.
)
call :maybe_pause
exit /b 0

:do_restore_android
if "%DRY_RUN%"=="0" (
    call :ensure_fastboot
    if errorlevel 1 (
        call :maybe_pause
        exit /b 1
    )
)
set "WS_INSTALLER_DIR=%INSTALLER_DIR%"
set "WS_WORK_DIR=%WORK_DIR%"
set "WS_BOOT_RESTORE=%BOOT_RESTORE%"
set "WS_STOCK_BOOT=%STOCK_BOOT%"
set "WS_BACKUP_GPT=%BACKUP_GPT%"
set "WS_WIPE_USERDATA=%WIPE_USERDATA%"
set "WS_NON_INTERACTIVE=%NON_INTERACTIVE%"
set "WS_DRY_RUN=%DRY_RUN%"
call :run_py_helper run-restore-android
if not "%ERRORLEVEL%"=="0" goto :fail
call :maybe_pause
exit /b 0

:ensure_fastboot
set "WS_EFB_OUT=%TEMP%\winsheng_efb_%RANDOM%_%RANDOM%.txt"
"%PYTHON_EXE%" %PYTHON_ARG% "%INSTALLER_DIR%\ensure_fastboot.py" --release-dir "%REPO_ROOT%" --work-dir "%WORK_DIR%" --out-file "%WS_EFB_OUT%" >nul
if not "%ERRORLEVEL%"=="0" (
    if exist "%WS_EFB_OUT%" del /f /q "%WS_EFB_OUT%" >nul 2>&1
    echo [ERROR] Could not provision a modern Android Platform-Tools fastboot.exe!
    exit /b 1
)
set "FASTBOOT_EXE="
if exist "%WS_EFB_OUT%" (
    set /p FASTBOOT_EXE=<"%WS_EFB_OUT%"
    del /f /q "%WS_EFB_OUT%" >nul 2>&1
)
if not defined FASTBOOT_EXE (
    echo [ERROR] ensure_fastboot.py returned an empty fastboot path!
    exit /b 1
)
if not exist "%FASTBOOT_EXE%" (
    echo [ERROR] Resolved fastboot binary does not exist: "%FASTBOOT_EXE%"
    exit /b 1
)
set "WINSHENG_FASTBOOT=%FASTBOOT_EXE%"
for %%F in ("%FASTBOOT_EXE%") do set "PATH=%%~dpF;%PATH%"
exit /b 0

:wipe_shrunk_userdata
echo [5a/5] Formatting shrunk Android userdata ^& metadata ^(--wipe-userdata=yes^)...
"%FASTBOOT_EXE%" -s "%SERIAL%" erase userdata
if not "%ERRORLEVEL%"=="0" (
    echo [ERROR] Failed to erase Android userdata!
    exit /b 1
)
"%FASTBOOT_EXE%" -s "%SERIAL%" erase metadata
if not "%ERRORLEVEL%"=="0" (
    echo [ERROR] Failed to erase Android metadata!
    exit /b 1
)
exit /b 0

:fail
call :maybe_pause
exit /b 1

REM ============================================================================
REM Helper Subroutines
REM ============================================================================
:require_opt_val
set "OPT_NAME=%~1"
set "OPT_VAL=%~2"
if not defined OPT_VAL (
    echo [ERROR] Missing value for option "%OPT_NAME%".
    exit /b 1
)
set "OPT_TRIM="
for /f "tokens=* delims= 	" %%A in ("%OPT_VAL%") do set "OPT_TRIM=%%A"
if not defined OPT_TRIM (
    echo [ERROR] Whitespace-only value is not allowed for option "%OPT_NAME%".
    exit /b 1
)
if "%OPT_TRIM:~0,1%"=="-" (
    echo [ERROR] Invalid or missing value for option "%OPT_NAME%" ^(got "%OPT_VAL%"^).
    exit /b 1
)
exit /b 0

:check_pass_val
set "PASS_CHK=%~1"
if defined PASS_CHK if "%PASS_CHK:~0,1%"=="-" (
    echo [ERROR] Invalid option-shaped value for "--pass" ^(got "%PASS_CHK%"^; pass "" for empty password^).
    exit /b 1
)
exit /b 0

:wait_and_verify_fastboot
set "WS_FB_OUT=%TEMP%\winsheng_fb_%RANDOM%_%RANDOM%.txt"
"%PYTHON_EXE%" %PYTHON_ARG% "%INSTALLER_DIR%\restore_android.py" --helper wait-verify-device > "%WS_FB_OUT%"
if not "%ERRORLEVEL%"=="0" (
    if exist "%WS_FB_OUT%" del /f /q "%WS_FB_OUT%" >nul 2>&1
    exit /b 1
)
set "SERIAL="
if exist "%WS_FB_OUT%" (
    set /p SERIAL=<"%WS_FB_OUT%"
    del /f /q "%WS_FB_OUT%" >nul 2>&1
)
if not defined SERIAL exit /b 1
exit /b 0

:preflight_fresh_repart
set "WS_UD_OUT=%TEMP%\winsheng_ud_%RANDOM%_%RANDOM%.txt"
"%PYTHON_EXE%" %PYTHON_ARG% "%INSTALLER_DIR%\restore_android.py" --helper preflight-fresh-repart --serial "%SERIAL%" > "%WS_UD_OUT%"
if not "%ERRORLEVEL%"=="0" (
    if exist "%WS_UD_OUT%" del /f /q "%WS_UD_OUT%" >nul 2>&1
    exit /b 1
)
set "UDATA_SZ="
if exist "%WS_UD_OUT%" (
    set /p UDATA_SZ=<"%WS_UD_OUT%"
    del /f /q "%WS_UD_OUT%" >nul 2>&1
)
if not defined UDATA_SZ exit /b 1
echo [OK] Verified clean stock LUN 0 userdata size: %UDATA_SZ%
exit /b 0

:verify_repart_dual
"%PYTHON_EXE%" %PYTHON_ARG% "%INSTALLER_DIR%\restore_android.py" --helper verify-mode --serial "%SERIAL%" --mode dual --expected-win-gb %WIN_GB% --expected-total-userdata %UDATA_SZ%
if not "%ERRORLEVEL%"=="0" exit /b 1
exit /b 0

:verify_mode_layout
if not "%~3"=="" (
    "%PYTHON_EXE%" %PYTHON_ARG% "%INSTALLER_DIR%\restore_android.py" --helper verify-mode --serial "%SERIAL%" --mode "%~1" --expected-win-gb %~2 --expected-total-userdata %~3
) else if not "%~2"=="" (
    "%PYTHON_EXE%" %PYTHON_ARG% "%INSTALLER_DIR%\restore_android.py" --helper verify-mode --serial "%SERIAL%" --mode "%~1" --expected-win-gb %~2
) else (
    "%PYTHON_EXE%" %PYTHON_ARG% "%INSTALLER_DIR%\restore_android.py" --helper verify-mode --serial "%SERIAL%" --mode "%~1"
)
if not "%ERRORLEVEL%"=="0" exit /b 1
exit /b 0

:set_action_cli
set "NEXT_ACT=%~1"
if defined ACTION (
    if /i not "%ACTION%"=="%NEXT_ACT%" set "ACTION_CONFLICT=%ACTION% vs %NEXT_ACT%"
)
set "ACTION=%NEXT_ACT%"
set "ACTION_FROM_CLI=1"
exit /b 0
:run_py_helper
"%PYTHON_EXE%" %PYTHON_ARG% -c "import sys; s=open(sys.argv[1],'r',encoding='utf-8').read().replace('\r\n','\n'); exec(compile(s.rsplit('\n#===WINSHENG_HOST_HELPER_PY===\n',1)[1], sys.argv[1], 'exec'), {'__name__':'__main__'})" "%BAT_SELF%" "%~1"
exit /b %ERRORLEVEL%

:maybe_pause
if "%NON_INTERACTIVE%"=="0" pause
exit /b 0

:step5a_repart_dual
echo [5a/5] Updating LUN 0 Dual-Boot GPT via native Fastboot ^(HyperOS 1/2/3/4 compatible^)...
echo        Protected partitions 1..28 ^(xbl/abl/persist/modemst/super^) will NEVER be touched.
call :preflight_fresh_repart
if not "%ERRORLEVEL%"=="0" exit /b 1
call :run_dual_gpt
if not "%ERRORLEVEL%"=="0" exit /b 1
if not exist "%REPO_ROOT%\out_installer" mkdir "%REPO_ROOT%\out_installer" >nul 2>&1
copy /Y "%WORK_DIR%\gpt_both0_dual.bin" "%REPO_ROOT%\out_installer\repartition.pending" >nul
"%FASTBOOT_EXE%" -s "%SERIAL%" flash partition:0 "%WORK_DIR%\gpt_both0_dual.bin"
if not "%ERRORLEVEL%"=="0" (
    echo [ERROR] Failed to flash Dual-Boot GPT!
    exit /b 1
)
"%FASTBOOT_EXE%" -s "%SERIAL%" reboot bootloader
if not "%ERRORLEVEL%"=="0" (
    echo [ERROR] Failed to reboot to bootloader after GPT update!
    exit /b 1
)
call :wait_fastboot_ready
if not "%ERRORLEVEL%"=="0" exit /b 1
REM Verify Dual-Boot partitions, requested WIN_GB, and exact pre-repartition total capacity BEFORE optional userdata erase!
call :verify_repart_dual
if not "%ERRORLEVEL%"=="0" exit /b 1
if not "%WIPE_USERDATA%"=="yes" exit /b 0
call :wipe_shrunk_userdata
if not "%ERRORLEVEL%"=="0" exit /b 1
if exist "%REPO_ROOT%\out_installer\repartition.pending" del /f /q "%REPO_ROOT%\out_installer\repartition.pending" >nul 2>&1
exit /b 0

:find_python
set "PY_FIND_TMP=%TEMP%\winsheng_py_%RANDOM%_%RANDOM%.txt"
del /f /q "%PY_FIND_TMP%" >nul 2>&1
python -c "import ctypes,sys; sys.exit(1) if sys.version_info<(3,9) else None; p=sys.executable; cp=ctypes.windll.kernel32.GetConsoleCP(); enc=f'cp{cp}' if cp else 'mbcs'; enc_ok=lambda s:(s.encode(enc,'replace').decode(enc)==s); out=p if enc_ok(p) else (lambda b:(ctypes.windll.kernel32.GetShortPathNameW(p,b,len(b)),b.value)[1])(ctypes.create_unicode_buffer(32768)); open(sys.argv[1],'wb').write(out.encode(enc)+b'\r\n')" "%PY_FIND_TMP%" >nul 2>&1
if "%ERRORLEVEL%"=="0" if exist "%PY_FIND_TMP%" (
    set /p PYTHON_EXE=<"%PY_FIND_TMP%"
    del /f /q "%PY_FIND_TMP%" >nul 2>&1
    if defined PYTHON_EXE exit /b 0
)
del /f /q "%PY_FIND_TMP%" >nul 2>&1
py -3 -c "import ctypes,sys; sys.exit(1) if sys.version_info<(3,9) else None; p=sys.executable; cp=ctypes.windll.kernel32.GetConsoleCP(); enc=f'cp{cp}' if cp else 'mbcs'; enc_ok=lambda s:(s.encode(enc,'replace').decode(enc)==s); out=p if enc_ok(p) else (lambda b:(ctypes.windll.kernel32.GetShortPathNameW(p,b,len(b)),b.value)[1])(ctypes.create_unicode_buffer(32768)); open(sys.argv[1],'wb').write(out.encode(enc)+b'\r\n')" "%PY_FIND_TMP%" >nul 2>&1
if "%ERRORLEVEL%"=="0" if exist "%PY_FIND_TMP%" (
    set /p PYTHON_EXE=<"%PY_FIND_TMP%"
    del /f /q "%PY_FIND_TMP%" >nul 2>&1
    if defined PYTHON_EXE exit /b 0
)
del /f /q "%PY_FIND_TMP%" >nul 2>&1
for /d %%D in ("%LOCALAPPDATA%\Programs\Python\Python*" "C:\Python*") do (
    if not defined PYTHON_EXE if exist "%%~D\python.exe" call :probe_python_candidate "%%~D\python.exe"
)
if defined PYTHON_EXE exit /b 0
exit /b 1

:probe_python_candidate
"%~1" -c "import sys; sys.exit(0 if sys.version_info >= (3, 9) else 1)" >nul 2>&1
if not "%ERRORLEVEL%"=="0" exit /b 1
set "PYTHON_EXE=%~1"
exit /b 0

:find_wim_tools
for /f "delims=" %%Z in ('where 7z.exe 2^>nul') do if not defined SEVENZIP_EXE set "SEVENZIP_EXE=%%Z"
if not defined SEVENZIP_EXE if exist "%ProgramFiles%\7-Zip\7z.exe" set "SEVENZIP_EXE=%ProgramFiles%\7-Zip\7z.exe"
if not defined SEVENZIP_EXE if exist "%ProgramFiles(x86)%\7-Zip\7z.exe" set "SEVENZIP_EXE=%ProgramFiles(x86)%\7-Zip\7z.exe"

for /f "delims=" %%W in ('where wimlib-imagex.exe 2^>nul') do if not defined WIMLIB_EXE set "WIMLIB_EXE=%%W"
if not defined WIMLIB_EXE if exist "%SCRIPT_DIR%tools\wimlib\wimlib-imagex.exe" set "WIMLIB_EXE=%SCRIPT_DIR%tools\wimlib\wimlib-imagex.exe"
if not defined WIMLIB_EXE if exist "%REPO_ROOT%\tools\wimlib\wimlib-imagex.exe" set "WIMLIB_EXE=%REPO_ROOT%\tools\wimlib\wimlib-imagex.exe"
if not defined WIMLIB_EXE if exist "%REPO_ROOT%\..\tools\wimlib\wimlib-imagex.exe" set "WIMLIB_EXE=%REPO_ROOT%\..\tools\wimlib\wimlib-imagex.exe"
if not defined WIMLIB_EXE if exist "%SCRIPT_DIR%..\..\tools\wimlib\wimlib-imagex.exe" set "WIMLIB_EXE=%SCRIPT_DIR%..\..\tools\wimlib\wimlib-imagex.exe"

if defined SEVENZIP_EXE if defined WIMLIB_EXE set "USE_WIMLIB=1"
exit /b 0

:check_is_admin
"%SystemRoot%\System32\fltmc.exe" >nul 2>&1
if not errorlevel 1 exit /b 0
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -Command "if (([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { exit 0 } else { exit 1 }" >nul 2>&1
exit /b %ERRORLEVEL%

:elevate_uac
powershell -NoProfile -ExecutionPolicy Bypass -Command "try { $q = [char]34; $inner = $q + $env:BAT_SELF + $q + ' --ws-elevated --ws-cwd ' + $q + $env:BAT_ORIG_CWD + $q; if ($env:WS_ELEV_EXTRA) { $inner = $inner + ' ' + $env:WS_ELEV_EXTRA }; if ($env:BAT_RAW_ARGS) { $inner = $inner + ' ' + $env:BAT_RAW_ARGS }; $argLine = '/c ' + $q + $inner + $q; $p = Start-Process -FilePath 'cmd.exe' -ArgumentList $argLine -Verb RunAs -Wait -PassThru; if ($p.ExitCode -ne 0) { exit 1 } else { exit 0 } } catch { Write-Host '[ERROR] UAC elevation failed or was cancelled.'; exit 1 }"
if not "%ERRORLEVEL%"=="0" exit /b 1
exit /b 0

:try_release_root
set "CAND=%~f1"
if "%ACTION%"=="restore-android" (
    if exist "%CAND%\installer\restore_android.py" if exist "%CAND%\installer\gen_dual_gpt.py" if exist "%CAND%\installer\patch_dualboot.py" if exist "%CAND%\installer\ensure_fastboot.py" (
        findstr /c:"validate_backup_stock_gpt" "%CAND%\installer\gen_dual_gpt.py" >nul 2>&1
        if not errorlevel 1 (
            findstr /c:"validate_stock_boot_bytes" "%CAND%\installer\patch_dualboot.py" >nul 2>&1
            if not errorlevel 1 (
                findstr /c:"check_getvar_all_no_foreign_parts" "%CAND%\installer\restore_android.py" >nul 2>&1
                if not errorlevel 1 (
                    findstr /c:"preflight-fresh-repart" "%CAND%\installer\restore_android.py" >nul 2>&1
                    if not errorlevel 1 (
                        findstr /c:"expected-total-userdata" "%CAND%\installer\restore_android.py" >nul 2>&1
                        if not errorlevel 1 (
                            set "REPO_ROOT=%CAND%"
                            set "INSTALLER_DIR=%CAND%\installer"
                            exit /b 0
                        )
                    )
                )
            )
        )
    )
    exit /b 1
)
if exist "%CAND%\installer\generate_payload.py" if exist "%CAND%\installer\gen_dual_gpt.py" if exist "%CAND%\installer\restore_android.py" if exist "%CAND%\installer\patch_dualboot.py" if exist "%CAND%\installer\ensure_fastboot.py" if exist "%CAND%\dist\UEFI-sheng.img" if exist "%CAND%\dist\drivers" (
    findstr /c:"--fastboot-hex" "%CAND%\installer\gen_dual_gpt.py" >nul 2>&1
    if not errorlevel 1 (
        findstr /c:"validate_stock_boot_bytes" "%CAND%\installer\patch_dualboot.py" >nul 2>&1
        if not errorlevel 1 (
            findstr /c:"check_getvar_all_no_foreign_parts" "%CAND%\installer\restore_android.py" >nul 2>&1
            if not errorlevel 1 (
                findstr /c:"preflight-fresh-repart" "%CAND%\installer\restore_android.py" >nul 2>&1
                if not errorlevel 1 (
                    findstr /c:"expected-total-userdata" "%CAND%\installer\restore_android.py" >nul 2>&1
                    if not errorlevel 1 (
                        set "REPO_ROOT=%CAND%"
                        set "INSTALLER_DIR=%CAND%\installer"
                        exit /b 0
                    )
                )
            )
        )
    )
)
exit /b 1

:find_release_via_py
set "WS_RELEASE_DIR=%~1"
set "WS_SCRIPT_DIR=%SCRIPT_DIR%"
set "WS_ORIG_CWD=%CD%"
set "WS_ACTION=%ACTION%"
set "WS_OUT_FILE=%TEMP%\winsheng_rel_%RANDOM%_%RANDOM%.txt"
if exist "%WS_OUT_FILE%" del /f /q "%WS_OUT_FILE%" >nul 2>&1
call :run_py_helper find-release
if errorlevel 1 (
    if exist "%WS_OUT_FILE%" del /f /q "%WS_OUT_FILE%" >nul 2>&1
    exit /b 1
)
set "FOUND_REL="
if exist "%WS_OUT_FILE%" (
    set /p FOUND_REL=<"%WS_OUT_FILE%"
    del /f /q "%WS_OUT_FILE%" >nul 2>&1
)
if not defined FOUND_REL exit /b 1
call :try_release_root "%FOUND_REL%"
exit /b %ERRORLEVEL%

:resolve_release_layout
if not defined RELEASE_DIR goto :auto_find_release
set "RELEASE_DIR=%RELEASE_DIR:"=%"
call :find_release_via_py "%RELEASE_DIR%"
if not errorlevel 1 exit /b 0
echo [ERROR] Invalid --release-dir: "%RELEASE_DIR%"
echo         Expected installer\generate_payload.py, installer\gen_dual_gpt.py, dist\UEFI-sheng.img, and dist\drivers.
exit /b 1
:auto_find_release
call :try_release_root "%SCRIPT_DIR%.."
if not errorlevel 1 exit /b 0
call :try_release_root "%SCRIPT_DIR%."
if not errorlevel 1 exit /b 0
call :find_release_via_py ""
if not errorlevel 1 exit /b 0

echo.
echo [ERROR] SharkyWoA release files were not found next to this script!
echo         Expected layout:
echo           ^<SharkyWoA-sheng^>\installer\generate_payload.py
echo           ^<SharkyWoA-sheng^>\installer\gen_dual_gpt.py
echo           ^<SharkyWoA-sheng^>\dist\UEFI-sheng.img ^(8GB^) / UEFI-sheng-12gb.img ^(12GB^) / UEFI-sheng-16gb.img ^(16GB^)
echo           ^<SharkyWoA-sheng^>\dist\drivers\
echo         Tip: Keep this install.bat inside "SharkyWoA-sheng\installer\", or pass --release-dir ^<extracted_folder^>.
if "%NON_INTERACTIVE%"=="1" exit /b 1
echo.
set "MANUAL_REL="
set /p "MANUAL_REL=Or paste/drag the extracted SharkyWoA-sheng folder path now: "
if not defined MANUAL_REL exit /b 1
set "MANUAL_REL=%MANUAL_REL:"=%"
call :find_release_via_py "%MANUAL_REL%"
if not errorlevel 1 exit /b 0
echo [ERROR] Could not find SharkyWoA release files under: "%MANUAL_REL%"
exit /b 1

:resolve_iso_src_choice
if not defined ISO_SRC_CHOICE set "ISO_SRC_CHOICE=1"
if "%ISO_SRC_CHOICE%"=="1" (
    set "AUTO_DOWNLOAD_ISO=1"
    exit /b 0
)
if "%ISO_SRC_CHOICE%"=="2" goto :pick_local_iso
echo [ERROR] Invalid choice "%ISO_SRC_CHOICE%". Enter 1 for Microsoft CDN auto-download or 2 for local ISO.
exit /b 1

:pick_local_iso
set "WS_SCRIPT_DIR=%SCRIPT_DIR%"
set "WS_ORIG_CWD=%CD%"
set "WS_REPO_ROOT=%REPO_ROOT%"
set "WS_WORK_DIR=%WORK_DIR%"
set "WS_OUT_FILE=%TEMP%\winsheng_iso_%RANDOM%_%RANDOM%.txt"
if exist "%WS_OUT_FILE%" del /f /q "%WS_OUT_FILE%" >nul 2>&1
call :run_py_helper pick-iso
if errorlevel 1 (
    if exist "%WS_OUT_FILE%" del /f /q "%WS_OUT_FILE%" >nul 2>&1
    exit /b 1
)
if exist "%WS_OUT_FILE%" (
    set /p ISO_PATH=<"%WS_OUT_FILE%"
    del /f /q "%WS_OUT_FILE%" >nul 2>&1
)
exit /b 0

:download_official_iso
set "ISO_DST=%WORK_DIR%\%DEFAULT_WIN11_ISO_NAME%"
set "CUR_ISO_SZ=0"
if exist "%ISO_DST%" (
    for %%S in ("%ISO_DST%") do set "CUR_ISO_SZ=%%~zS"
)
if "%CUR_ISO_SZ%"=="%DEFAULT_WIN11_ISO_BYTES%" (
    echo [OK] Reusing verified official en-US ISO: "%ISO_DST%" ^(6.80 GiB^)
    set "ISO_PATH=%ISO_DST%"
    exit /b 0
)
if not "%CUR_ISO_SZ%"=="0" (
    echo [INFO] Resuming incomplete ISO download ^(%CUR_ISO_SZ% / %DEFAULT_WIN11_ISO_BYTES% bytes^)...
) else (
    echo [INFO] Downloading official en-US Windows 11 ARM64 ISO from Microsoft CDN ^(6.80 GiB^)...
    echo        URL: %DEFAULT_WIN11_ISO_URL%
)
curl.exe --version >nul 2>&1
if errorlevel 1 (
    echo [ERROR] curl.exe not found in PATH!
    exit /b 1
)
curl.exe -fL -C - --retry 5 --retry-delay 3 --progress-bar -o "%ISO_DST%" "%DEFAULT_WIN11_ISO_URL%"
if errorlevel 1 (
    echo [ERROR] curl.exe download failed! Re-run to resume.
    exit /b 1
)
set "CUR_ISO_SZ=0"
if exist "%ISO_DST%" (
    for %%S in ("%ISO_DST%") do set "CUR_ISO_SZ=%%~zS"
)
if not "%CUR_ISO_SZ%"=="%DEFAULT_WIN11_ISO_BYTES%" (
    echo [ERROR] Downloaded ISO size mismatch ^(got %CUR_ISO_SZ% bytes, expected %DEFAULT_WIN11_ISO_BYTES%^). Re-run to resume.
    exit /b 1
)
echo [OK] Official en-US Windows 11 ARM64 ISO downloaded ^& size-verified: "%ISO_DST%"
set "ISO_PATH=%ISO_DST%"
exit /b 0

:resolve_action_choice
if not defined ACTION_CHOICE set "ACTION_CHOICE=1"
if "%ACTION_CHOICE%"=="1" (
    set "ACTION=install"
    exit /b 0
)
if "%ACTION_CHOICE%"=="2" (
    set "ACTION=update-drivers"
    exit /b 0
)
if "%ACTION_CHOICE%"=="3" (
    set "ACTION=restore-android"
    exit /b 0
)
echo [ERROR] Invalid choice "%ACTION_CHOICE%". Enter 1 for Fresh Install, 2 for Update All Drivers + UEFI, or 3 for Restore Stock Android.
exit /b 1

:resolve_ram_choice
if not defined RAM_CHOICE set "RAM_CHOICE=1"
if "%RAM_CHOICE%"=="1" (
    set "RAM_GB=8"
    exit /b 0
)
if "%RAM_CHOICE%"=="2" (
    set "RAM_GB=12"
    exit /b 0
)
if "%RAM_CHOICE%"=="3" (
    set "RAM_GB=16"
    exit /b 0
)
echo [ERROR] Invalid choice "%RAM_CHOICE%". Enter 1 for 8GB, 2 for 12GB, or 3 for 16GB RAM.
exit /b 1

:resolve_mode_choice
if not defined MODE_CHOICE set "MODE_CHOICE=1"
if "%MODE_CHOICE%"=="1" (
    set "MODE=dual"
    exit /b 0
)
if "%MODE_CHOICE%"=="2" (
    set "MODE=single"
    exit /b 0
)
echo [ERROR] Invalid choice "%MODE_CHOICE%". Enter 1 for Dual-Boot or 2 for Single-Boot.
exit /b 1

:resolve_repart_choice
if not defined REPART_IN set "REPART_IN=Y"
if /i "%REPART_IN%"=="y" (
    set "REPARTITION=yes"
    exit /b 0
)
if /i "%REPART_IN%"=="yes" (
    set "REPARTITION=yes"
    exit /b 0
)
if /i "%REPART_IN%"=="n" (
    set "REPARTITION=no"
    exit /b 0
)
if /i "%REPART_IN%"=="no" (
    set "REPARTITION=no"
    exit /b 0
)
echo [ERROR] Invalid choice "%REPART_IN%". Enter Y or N.
exit /b 1

:resolve_wipe_choice
if not defined WIPE_IN set "WIPE_IN=N"
if /i "%WIPE_IN%"=="y" (
    set "WIPE_USERDATA=yes"
    exit /b 0
)
if /i "%WIPE_IN%"=="yes" (
    set "WIPE_USERDATA=yes"
    exit /b 0
)
if /i "%WIPE_IN%"=="n" (
    set "WIPE_USERDATA=no"
    exit /b 0
)
if /i "%WIPE_IN%"=="no" (
    set "WIPE_USERDATA=no"
    exit /b 0
)
echo [ERROR] Invalid choice "%WIPE_IN%". Enter Y or N.
exit /b 1

:resolve_flash_uefi_choice
if not defined FLASH_UEFI_CHOICE set "FLASH_UEFI_CHOICE=1"
if "%ACTION%"=="update-drivers" (
    if "%FLASH_UEFI_CHOICE%"=="1" (
        set "FLASH_UEFI=auto"
        exit /b 0
    )
    if "%FLASH_UEFI_CHOICE%"=="2" (
        set "FLASH_UEFI=dualboot"
        exit /b 0
    )
    if "%FLASH_UEFI_CHOICE%"=="3" (
        set "FLASH_UEFI=no"
        exit /b 0
    )
    echo [ERROR] Invalid choice "%FLASH_UEFI_CHOICE%". Enter 1, 2, or 3.
    exit /b 1
)
if "%FLASH_UEFI_CHOICE%"=="1" (
    set "FLASH_UEFI=dualboot"
    exit /b 0
)
if "%FLASH_UEFI_CHOICE%"=="2" (
    set "FLASH_UEFI=no"
    exit /b 0
)
if "%FLASH_UEFI_CHOICE%"=="3" (
    set "FLASH_UEFI=legacy-slot"
    exit /b 0
)
echo [ERROR] Invalid choice "%FLASH_UEFI_CHOICE%". Enter 1, 2, or 3.
exit /b 1

:validate_wim_index
call :validate_uint "%WIM_INDEX%"
if errorlevel 1 (
    echo [ERROR] Invalid WIM image index: "%WIM_INDEX%".
    exit /b 1
)
if "%WIM_INDEX%"=="0" (
    set "WIM_INDEX="
    exit /b 0
)
exit /b 0

:validate_uint
set "VAL=%~1"
if not defined VAL exit /b 1
for /f "delims=0123456789" %%X in ("%VAL%") do exit /b 1
exit /b 0

:check_udata_sz
if not defined UDATA_SZ (
    echo [ERROR] Could not read partition-size:userdata from fastboot!
    exit /b 1
)
echo [OK] Detected userdata size: %UDATA_SZ%
exit /b 0

:run_dual_gpt
"%PYTHON_EXE%" %PYTHON_ARG% "%INSTALLER_DIR%\gen_dual_gpt.py" --fastboot-hex --userdata-size %UDATA_SZ% --win-gb %WIN_GB% --out "%WORK_DIR%\gpt_both0_dual.bin"
if not "%ERRORLEVEL%"=="0" (
    echo [ERROR] Dual-Boot GPT generation failed!
    exit /b 1
)
exit /b 0

:confirm_single_boot_erase
if "%NON_INTERACTIVE%"=="1" (
    if "%CONFIRM_SINGLE_BOOT%"=="1" exit /b 0
    echo [ERROR] --mode single in --non-interactive mode requires --confirm-single-boot.
    exit /b 1
)
echo.
echo [WARNING] Single-Boot mode ^(action=%ACTION%^) will ERASE 'super' and 'rescue'!
echo           Stock Android and Single-Boot Windows share the exact same 29-partition GPT,
echo           so Fastboot CANNOT verify whether Windows is already installed on this tablet.
echo           If this tablet is running Stock Android, continuing WILL DESTROY HyperOS!
set "SB_CONFIRM="
set /p "SB_CONFIRM=Type ERASE-SUPER to confirm Single-Boot mode and erase 'super' + 'rescue': "
if not "%SB_CONFIRM%"=="ERASE-SUPER" (
    echo [ABORT] Single-Boot confirmation failed. Device was NOT modified.
    exit /b 1
)
exit /b 0

:preflight_legacy_slot
set "WS_SL_OUT=%TEMP%\winsheng_slot_%RANDOM%_%RANDOM%.txt"
"%PYTHON_EXE%" %PYTHON_ARG% "%INSTALLER_DIR%\restore_android.py" --helper get-slot --serial "%SERIAL%" > "%WS_SL_OUT%"
if not "%ERRORLEVEL%"=="0" (
    if exist "%WS_SL_OUT%" del /f /q "%WS_SL_OUT%" >nul 2>&1
    echo [ERROR] Could not reliably determine active A/B boot slot! Aborting.
    exit /b 1
)
set "LEGACY_CUR_SLOT="
if exist "%WS_SL_OUT%" (
    set /p LEGACY_CUR_SLOT=<"%WS_SL_OUT%"
    del /f /q "%WS_SL_OUT%" >nul 2>&1
)
set "LEGACY_OTHER_SLOT="
if /i "%LEGACY_CUR_SLOT%"=="a" set "LEGACY_OTHER_SLOT=b"
if /i "%LEGACY_CUR_SLOT%"=="b" set "LEGACY_OTHER_SLOT=a"
if not defined LEGACY_OTHER_SLOT (
    echo [ERROR] Invalid active A/B boot slot "%LEGACY_CUR_SLOT%". Aborting!
    exit /b 1
)
if "%NON_INTERACTIVE%"=="1" (
    if "%CONFIRM_LEGACY_SLOT%"=="1" exit /b 0
    echo [ERROR] --flash-uefi legacy-slot in --non-interactive mode requires --confirm-legacy-slot.
    exit /b 1
)
echo.
echo [WARNING] Legacy 2-slot mode ^(--flash-uefi legacy-slot^) will flash UEFI to inactive 'boot_%LEGACY_OTHER_SLOT%'
echo           and assume active 'boot_%LEGACY_CUR_SLOT%' currently contains Stock HyperOS.
echo           Fastboot CANNOT inspect boot_a/boot_b; if UEFI is already active on 'boot_%LEGACY_CUR_SLOT%',
echo           this WILL OVERWRITE HyperOS on 'boot_%LEGACY_OTHER_SLOT%'! ^(Prefer '--flash-uefi dualboot'.^)
set "LEG_CONFIRM="
set /p "LEG_CONFIRM=Type FLASH-INACTIVE to confirm active 'boot_%LEGACY_CUR_SLOT%' is Stock HyperOS and continue: "
if not "%LEG_CONFIRM%"=="FLASH-INACTIVE" (
    echo [ABORT] Legacy-slot confirmation failed. Device was NOT modified.
    exit /b 1
)
exit /b 0

:flash_inactive_uefi_slot
set "WS_SL_OUT=%TEMP%\winsheng_slot_%RANDOM%_%RANDOM%.txt"
"%PYTHON_EXE%" %PYTHON_ARG% "%INSTALLER_DIR%\restore_android.py" --helper get-slot --serial "%SERIAL%" > "%WS_SL_OUT%"
if not "%ERRORLEVEL%"=="0" (
    if exist "%WS_SL_OUT%" del /f /q "%WS_SL_OUT%" >nul 2>&1
    echo [ERROR] Could not reliably determine active A/B boot slot! Aborting to avoid overwriting the active slot.
    exit /b 1
)
set "CUR_SLOT="
if exist "%WS_SL_OUT%" (
    set /p CUR_SLOT=<"%WS_SL_OUT%"
    del /f /q "%WS_SL_OUT%" >nul 2>&1
)
if /i not "%CUR_SLOT%"=="%LEGACY_CUR_SLOT%" (
    echo [ERROR] Active A/B boot slot changed unexpectedly across reboot ^(pre=%LEGACY_CUR_SLOT%, post=%CUR_SLOT%^)! Aborting boot flash.
    exit /b 1
)
set "OTHER_SLOT=%LEGACY_OTHER_SLOT%"
if not defined OTHER_SLOT (
    echo [ERROR] Invalid target A/B boot slot. Aborting!
    exit /b 1
)
echo [5c-slot/5] Flashing %UEFI_BASENAME% to inactive slot 'boot_%OTHER_SLOT%' ^(preserving Android on 'boot_%CUR_SLOT%'^)...
"%FASTBOOT_EXE%" -s "%SERIAL%" flash "boot_%OTHER_SLOT%" "%UEFI_IMG%"
if not "%ERRORLEVEL%"=="0" (
    echo [ERROR] Failed to flash UEFI to boot_%OTHER_SLOT%!
    exit /b 1
)
"%FASTBOOT_EXE%" -s "%SERIAL%" set_active %OTHER_SLOT%
if not "%ERRORLEVEL%"=="0" (
    echo [ERROR] Failed to set active slot to %OTHER_SLOT%!
    exit /b 1
)
exit /b 0

:wait_fastboot
set "SERIAL="
set "FB_COUNT=0"
for /f "tokens=1,2" %%A in ('fastboot devices 2^>nul') do (
    if /i "%%B"=="fastboot" (
        set /a FB_COUNT+=1
        set "SERIAL=%%A"
    )
)
if "%FB_COUNT%"=="0" (
    ping -n 2 127.0.0.1 >nul
    goto :wait_fastboot
)
if not "%FB_COUNT%"=="1" (
    echo [ERROR] Detected %FB_COUNT% fastboot devices!
    echo         For safety, disconnect all other devices so ONLY Xiaomi Pad 6S Pro ^(sheng^) is attached.
    fastboot devices
    exit /b 1
)
exit /b 0

:verify_fastboot_device
set "FB_PROD="
for /f "tokens=2 delims=:" %%A in ('fastboot -s "%SERIAL%" getvar product 2^>^&1 ^| findstr /i /c:"product:"') do (
    for /f "tokens=1" %%B in ("%%A") do set "FB_PROD=%%B"
)
if /i not "%FB_PROD%"=="sheng" (
    echo [ERROR] Refusing to flash! Device "%SERIAL%" reported product="%FB_PROD%", expected "sheng" ^(Xiaomi Pad 6S Pro^).
    exit /b 1
)
set "FB_UNLOCKED="
for /f "tokens=2 delims=:" %%A in ('fastboot -s "%SERIAL%" getvar unlocked 2^>^&1 ^| findstr /i /c:"unlocked:"') do (
    for /f "tokens=1" %%B in ("%%A") do set "FB_UNLOCKED=%%B"
)
if /i not "%FB_UNLOCKED%"=="yes" (
    echo [ERROR] Refusing to flash! Bootloader unlocked="%FB_UNLOCKED%" ^(expected "yes"^).
    exit /b 1
)
echo [OK] Verified target device: serial=%SERIAL%, product=%FB_PROD%, unlocked=%FB_UNLOCKED%
exit /b 0

:offer_tablet_handoff
set "HANDOFF_DONE=0"
set "HANDOFF_RC=0"
echo [INFO] Detected that you are running directly ON the ARM64 Xiaomi Pad 6S Pro tablet!
echo        You do NOT need a PC, Python, USB cable, or Fastboot to update drivers/tools/UEFI.
echo.
set "TABLET_HANDOFF="
set /p "TABLET_HANDOFF=Run Direct On-Tablet Updater (Update-OnTablet.bat) now? [Y/n]: "
if /i "%TABLET_HANDOFF%"=="n" (
    echo.
    exit /b 0
)
if /i "%TABLET_HANDOFF%"=="no" (
    echo.
    exit /b 0
)
call "%SCRIPT_DIR%..\Update-OnTablet.bat"
set "HANDOFF_RC=%ERRORLEVEL%"
set "HANDOFF_DONE=1"
exit /b 0

:verify_not_dual_for_single
set "DUAL_HIT="
for %%P in (winesp winstage win11) do (
    for /f "tokens=3 delims=:" %%A in ('fastboot -s "%SERIAL%" getvar partition-size:%%P 2^>^&1 ^| findstr /i /c:"partition-size:%%P:"') do (
        for /f "tokens=1" %%B in ("%%A") do if not "%%B"=="0x0" set "DUAL_HIT=%%P"
    )
)
if defined DUAL_HIT (
    echo [ERROR] Refusing Single-Boot operation: Dual-Boot partition '%DUAL_HIT%' exists on this device!
    echo         Continuing in Single-Boot mode would erase Android 'super' and 'rescue'. Re-run in Dual-Boot mode instead.
    exit /b 1
)
exit /b 0

:verify_dual_partitions
for %%P in (winesp winstage win11) do (
    set "PSZ="
    for /f "tokens=3 delims=:" %%A in ('fastboot -s "%SERIAL%" getvar partition-size:%%P 2^>^&1 ^| findstr /i /c:"partition-size:%%P:"') do (
        for /f "tokens=1" %%B in ("%%A") do set "PSZ=%%B"
    )
    call :check_one_part "%%P"
    if errorlevel 1 exit /b 1
)
exit /b 0

:check_one_part
if not defined PSZ (
    echo [ERROR] Required Dual-Boot partition '%~1' not found on device!
    exit /b 1
)
if "%PSZ%"=="0x0" (
    echo [ERROR] Required Dual-Boot partition '%~1' reported zero size!
    exit /b 1
)
echo [OK] Verified partition %~1 ^(size=%PSZ%^)
exit /b 0

:wait_fastboot_ready
"%PYTHON_EXE%" %PYTHON_ARG% "%INSTALLER_DIR%\restore_android.py" --helper wait-reboot --serial "%SERIAL%"
if not "%ERRORLEVEL%"=="0" exit /b 1
exit /b 0

goto :eof
#===WINSHENG_HOST_HELPER_PY===
from __future__ import annotations

import os
import re
import shutil
import stat
import struct
import subprocess
import sys
import time
import xml.etree.ElementTree as ET
from pathlib import Path

_SFN_VALID = frozenset("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789$%'-_@~`!(){}^#&")


def _clear_readonly_tree(root: Path) -> None:
    if not root.exists():
        return
    for p in [root, *root.rglob("*")]:
        try:
            os.chmod(p, stat.S_IWRITE | stat.S_IREAD)
        except OSError:
            pass


def _rmtree_force(root: Path) -> None:
    if not root.exists():
        return
    _clear_readonly_tree(root)
    shutil.rmtree(root, ignore_errors=False)


def _console_encoding() -> str:
    if sys.platform == "win32":
        try:
            import ctypes
            cp = ctypes.windll.kernel32.GetConsoleCP()
            if cp:
                return f"cp{cp}"
        except Exception:
            pass
        return "mbcs"
    return "utf-8"


def _encode_cmd_lossless(text: str, enc: str) -> bytes | None:
    try:
        raw = text.encode(enc, errors="strict")
        if raw.decode(enc, errors="strict") != text:
            return None
        return raw + b"\r\n"
    except UnicodeError:
        return None


def _write_cmd_out(out_path: str, text: str) -> None:
    enc = _console_encoding()
    encoded = _encode_cmd_lossless(text, enc)
    if encoded is None:
        if sys.platform == "win32":
            import ctypes
            buf = ctypes.create_unicode_buffer(32768)
            n = ctypes.windll.kernel32.GetShortPathNameW(text, buf, len(buf))
            if n and n < len(buf):
                encoded = _encode_cmd_lossless(buf.value, enc)
        if encoded is None:
            raise RuntimeError(
                f"Path {text!r} cannot be losslessly represented in Windows console codepage {enc}"
            )
    Path(out_path).write_bytes(encoded)


def _is_valid_release_root(p: Path) -> bool:
    gpt_py = p / "installer" / "gen_dual_gpt.py"
    pdb_py = p / "installer" / "patch_dualboot.py"
    ra_py = p / "installer" / "restore_android.py"
    efb_py = p / "installer" / "ensure_fastboot.py"
    if not (
        (p / "installer" / "generate_payload.py").is_file()
        and ra_py.is_file()
        and gpt_py.is_file()
        and pdb_py.is_file()
        and efb_py.is_file()
        and (p / "dist" / "UEFI-sheng.img").is_file()
        and (p / "dist" / "drivers").is_dir()
    ):
        return False
    try:
        gpt_txt = gpt_py.read_text(encoding="utf-8", errors="ignore")
        pdb_txt = pdb_py.read_text(encoding="utf-8", errors="ignore")
        ra_txt = ra_py.read_text(encoding="utf-8", errors="ignore")
        efb_txt = efb_py.read_text(encoding="utf-8", errors="ignore")
        return (
            "--fastboot-hex" in gpt_txt
            and "validate_backup_stock_gpt" in gpt_txt
            and "validate_stock_boot_bytes" in pdb_txt
            and "preflight-fresh-repart" in ra_txt
            and "expected-total-userdata" in ra_txt
            and "check_getvar_all_no_foreign_parts" in ra_txt
            and "ensure_fastboot" in efb_txt
        )
    except OSError:
        return False


def _is_valid_restore_root(p: Path) -> bool:
    gpt_py = p / "installer" / "gen_dual_gpt.py"
    pdb_py = p / "installer" / "patch_dualboot.py"
    ra_py = p / "installer" / "restore_android.py"
    efb_py = p / "installer" / "ensure_fastboot.py"
    if not (
        ra_py.is_file()
        and gpt_py.is_file()
        and pdb_py.is_file()
        and efb_py.is_file()
    ):
        return False
    try:
        gpt_txt = gpt_py.read_text(encoding="utf-8", errors="ignore")
        pdb_txt = pdb_py.read_text(encoding="utf-8", errors="ignore")
        ra_txt = ra_py.read_text(encoding="utf-8", errors="ignore")
        efb_txt = efb_py.read_text(encoding="utf-8", errors="ignore")
        return (
            "--restore-stock" in gpt_txt
            and "validate_backup_stock_gpt" in gpt_txt
            and "validate_stock_boot_bytes" in pdb_txt
            and "def run_restore" in ra_txt
            and "preflight-fresh-repart" in ra_txt
            and "expected-total-userdata" in ra_txt
            and "check_getvar_all_no_foreign_parts" in ra_txt
            and "ensure_fastboot" in efb_txt
        )
    except OSError:
        return False


def _release_ver_key(name: str) -> tuple:
    m = re.search(r"v?(\d+(?:\.\d+)+)", name, re.I)
    if m:
        nums = tuple(int(x) for x in m.group(1).split("."))
        return (1, nums, name.lower())
    return (0, (), name.lower())


def _scan_release_base(base: Path, check_fn=_is_valid_release_root) -> Path | None:
    if not base.is_dir():
        return None
    for cand in (base, base.parent):
        if check_fn(cand):
            return cand.resolve()
    try:
        entries = [d for d in base.iterdir() if d.is_dir() and d.name.lower().startswith("sharkywoa-sheng")]
    except OSError:
        entries = []
    entries.sort(key=lambda d: _release_ver_key(d.name), reverse=True)
    for d in entries:
        for cand in (d, d / "SharkyWoA-sheng"):
            if check_fn(cand):
                return cand.resolve()
    return None


def cmd_find_release() -> int:
    rel_dir = os.environ.get("WS_RELEASE_DIR", "").strip().strip('"')
    script_dir = os.environ.get("WS_SCRIPT_DIR", "").strip().strip('"')
    orig_cwd = os.environ.get("WS_ORIG_CWD", "").strip().strip('"')
    action = os.environ.get("WS_ACTION", "").strip().lower()
    out_file = os.environ["WS_OUT_FILE"].strip().strip('"')

    check_fn = _is_valid_restore_root if action == "restore-android" else _is_valid_release_root

    found: Path | None = None
    if rel_dir:
        found = _scan_release_base(Path(rel_dir), check_fn)
    else:
        for raw in (script_dir, orig_cwd):
            if not raw:
                continue
            found = _scan_release_base(Path(raw), check_fn)
            if found:
                break
    if not found:
        return 1
    _write_cmd_out(out_file, str(found))
    return 0


def cmd_pick_iso() -> int:
    script_dir = os.environ.get("WS_SCRIPT_DIR", "").strip().strip('"')
    orig_cwd = os.environ.get("WS_ORIG_CWD", "").strip().strip('"')
    repo_root = os.environ.get("WS_REPO_ROOT", "").strip().strip('"')
    work_dir = os.environ.get("WS_WORK_DIR", "").strip().strip('"')
    out_file = os.environ["WS_OUT_FILE"].strip().strip('"')

    search_dirs: list[Path] = []
    for raw in (script_dir, orig_cwd, repo_root, work_dir):
        if raw:
            p = Path(raw)
            search_dirs.append(p)
            if raw == repo_root:
                search_dirs.append(p.parent)

    seen: set[str] = set()
    found: list[Path] = []
    for d in search_dirs:
        if not d.is_dir():
            continue
        try:
            for item in d.iterdir():
                if item.is_file() and item.suffix.lower() == ".iso":
                    rp = item.resolve()
                    key = str(rp).lower()
                    if key not in seen:
                        seen.add(key)
                        found.append(rp)
        except OSError:
            pass

    found.sort(key=lambda p: (p.name.lower(), str(p).lower()))
    if found:
        print("", flush=True)
        print("Found local ISO file(s):", flush=True)
        for idx, f in enumerate(found, 1):
            try:
                sz_gib = f.stat().st_size / (1024 ** 3)
                sz_txt = f"{sz_gib:.2f} GiB"
            except OSError:
                sz_txt = "?"
            print(f"  {idx}) {f.name} ({sz_txt}) [{f}]", flush=True)
        ans = input(f"Enter number [1-{len(found)}] or full ISO path (default 1): ").strip()
        if not ans:
            chosen = str(found[0])
        elif ans.isdigit() and 1 <= int(ans) <= len(found):
            chosen = str(found[int(ans) - 1])
        else:
            chosen = ans.strip().strip('"')
        print(f"[OK] Selected local ISO: {chosen}", flush=True)
    else:
        chosen = input("Enter full path to local Windows 11 ARM64 ISO: ").strip().strip('"')

    _write_cmd_out(out_file, chosen)
    return 0


def _select_edition(editions: list[dict], req_idx_str: str, non_interactive: bool) -> dict:
    if not editions:
        raise RuntimeError("No Windows images found inside install WIM/ESD!")
    print("[INFO] Available Windows editions in ISO:", flush=True)
    for ed in editions:
        sku = f" [SKU={ed['flags']}]" if ed.get("flags") else ""
        print(f"  Index {ed['index']}: {ed['name']}{sku}", flush=True)
    by_idx = {ed["index"]: ed for ed in editions}
    if req_idx_str:
        r = int(req_idx_str)
        if r not in by_idx:
            valid = ", ".join(str(k) for k in sorted(by_idx))
            raise RuntimeError(f"Requested --index {r} does not exist. Valid indices: {valid}")
        print(f"[OK] Using user-requested Index {r} ({by_idx[r]['name']}).", flush=True)
        return by_idx[r]
    if len(editions) == 1:
        ed = editions[0]
        print(f"[OK] Single-edition ISO detected; auto-selected Index {ed['index']} ({ed['name']}).", flush=True)
        return ed

    rec = next((e for e in editions if e.get("flags", "").lower() == "professional"), None)
    if not rec:
        for e in editions:
            nm = e["name"]
            if (
                re.search(r"Windows 11 Pro($|\s*\()|Pro$|\u4e13\u4e1a\u7248$", nm, re.I)
                and not re.search(r"Education|Workstation|Pro N|\u6559\u80b2|\u5de5\u4f5c\u7ad9", nm, re.I)
            ):
                rec = e
                break
    if not rec:
        rec = next((e for e in editions if e.get("flags", "").lower() == "iotenterprises"), None)
    if not rec:
        for e in editions:
            nm = e["name"]
            if re.search(r"IoT", nm, re.I) and re.search(r"LTSC", nm, re.I) and not re.search(r"LTSC\s+N\b|\bN\s+LTSC\b", nm, re.I):
                rec = e
                break
    if not rec:
        rec = next((e for e in editions if e.get("flags", "").lower() == "enterprises"), None)
    if not rec:
        for e in editions:
            nm = e["name"]
            if re.search(r"LTSC", nm, re.I) and not re.search(r"LTSC\s+N\b|\bN\s+LTSC\b", nm, re.I):
                rec = e
                break

    default_ed = rec or editions[0]
    if non_interactive:
        print(f"[OK] Auto-selected Index {default_ed['index']} ({default_ed['name']}).", flush=True)
        return default_ed

    ans = input(f"Select Windows edition index [default {default_ed['index']} = {default_ed['name']}]: ").strip()
    if not ans:
        return default_ed
    if ans.isdigit() and int(ans) in by_idx:
        return by_idx[int(ans)]
    valid = ", ".join(str(k) for k in sorted(by_idx))
    raise RuntimeError(f"Invalid edition index {ans!r}. Valid indices: {valid}")


def cmd_extract_iso() -> int:
    action = os.environ["WS_ACTION"].strip().lower()
    iso_path = Path(os.environ["WS_ISO_PATH"]).resolve()
    payload_dir = Path(os.environ["WS_PAYLOAD_DIR"]).resolve()
    work_dir = Path(os.environ["WS_WORK_DIR"]).resolve()
    req_idx = os.environ.get("WS_WIM_INDEX", "").strip()
    idx_file = Path(os.environ["WS_INDEX_FILE"]).resolve()
    loc_file = Path(os.environ["WS_LOCALE_FILE"]).resolve()
    non_int = os.environ.get("WS_NON_INTERACTIVE") == "1"
    use_wimlib = os.environ.get("WS_USE_WIMLIB") == "1"
    sz_exe = os.environ.get("WS_7Z_EXE", "")
    wl_exe = os.environ.get("WS_WIMLIB_EXE", "")
    split_mb = int(os.environ.get("WS_SWM_SPLIT_MB", "3500"))
    split_bytes = split_mb * 1024 * 1024

    if payload_dir.exists():
        _rmtree_force(payload_dir)
    for f in (idx_file, loc_file):
        if f.exists():
            f.unlink()
    src_dir = payload_dir / "sources"
    src_dir.mkdir(parents=True, exist_ok=True)

    if use_wimlib:
        iso_tmp = work_dir / "_iso_tmp"
        if iso_tmp.exists():
            _rmtree_force(iso_tmp)
        try:
            subprocess.run(
                [sz_exe, "x", str(iso_path), f"-o{payload_dir}", "boot", "efi", "bootmgr.efi", r"sources\boot.wim", "-y"],
                check=True,
                stdout=subprocess.DEVNULL,
            )
            if not (src_dir / "boot.wim").is_file():
                raise FileNotFoundError(f"Missing sources/boot.wim after extracting {iso_path}")
            _clear_readonly_tree(payload_dir)
            if action == "update-drivers":
                print("[OK] WinPE-only ISO extraction complete (skipped install.wim split for driver-only update).", flush=True)
                return 0

            iso_tmp.mkdir(parents=True, exist_ok=True)
            subprocess.run(
                [sz_exe, "x", str(iso_path), f"-o{iso_tmp}", r"sources\install.wim", r"sources\install.esd", "-y"],
                check=True,
                stdout=subprocess.DEVNULL,
            )
            wim = iso_tmp / "sources" / "install.wim"
            esd = iso_tmp / "sources" / "install.esd"
            inst_file = wim if wim.is_file() else (esd if esd.is_file() else None)
            if not inst_file:
                raise FileNotFoundError(f"Missing sources/install.wim or install.esd inside {iso_path}")

            xml_path = iso_tmp / "wim_info.xml"
            subprocess.run([wl_exe, "info", str(inst_file), "--extract-xml", str(xml_path)], check=True)
            raw_xml = xml_path.read_bytes()
            if raw_xml.startswith(b"\xff\xfe"):
                xml_txt = raw_xml.decode("utf-16")
            else:
                xml_txt = raw_xml.decode("utf-8-sig", errors="replace")
            xroot = ET.fromstring(xml_txt)
            editions = []
            for im in xroot.findall("IMAGE"):
                idx_num = int(im.attrib["INDEX"])
                name = (im.findtext("NAME") or im.findtext("DISPLAYNAME") or f"Image {idx_num}").strip()
                flags = (im.findtext("FLAGS") or "").strip()
                def_lang = (im.findtext("WINDOWS/LANGUAGES/DEFAULT") or "").strip()
                editions.append({"index": idx_num, "name": name, "flags": flags, "def_lang": def_lang})

            chosen = _select_edition(editions, req_idx, non_int)
            if re.match(r"^[a-z]{2}-[A-Z]{2}$", chosen["def_lang"]):
                loc_file.write_text(chosen["def_lang"], encoding="ascii")
                print(f"[INFO] Detected ISO default locale: {chosen['def_lang']}", flush=True)

            eff_idx = chosen["index"]
            if wim.is_file():
                if wim.stat().st_size > split_bytes:
                    print(f"[INFO] Splitting install.wim into FAT32-safe {split_mb} MiB .swm chunks...", flush=True)
                    subprocess.run([wl_exe, "split", str(wim), str(src_dir / "install.swm"), str(split_mb)], check=True)
                else:
                    shutil.move(str(wim), str(src_dir / "install.wim"))
            else:
                print(f"[INFO] ISO contains install.esd; exporting index {eff_idx} to WIM before FAT32 split...", flush=True)
                exp_wim = src_dir / "install.wim"
                subprocess.run([wl_exe, "export", str(esd), str(eff_idx), str(exp_wim), "--compress=LZX"], check=True)
                eff_idx = 1
                if exp_wim.stat().st_size > split_bytes:
                    subprocess.run([wl_exe, "split", str(exp_wim), str(src_dir / "install.swm"), str(split_mb)], check=True)
                    exp_wim.unlink(missing_ok=True)
            idx_file.write_text(str(eff_idx), encoding="ascii")
            return 0
        finally:
            if iso_tmp.exists():
                shutil.rmtree(iso_tmp, ignore_errors=True)

    # Admin Mount-DiskImage + DISM fallback when 7z/wimlib-imagex are not installed
    ps_mount = (
        "$img = Mount-DiskImage -ImagePath $env:WS_ISO_PATH -PassThru; "
        "for ($t=0; $t -lt 20; $t++) { "
        "  $v = Get-Volume -DiskImage $img -ErrorAction SilentlyContinue | Where-Object { $_.DriveLetter } | Select-Object -First 1; "
        "  if ($v) { Write-Output ($v.DriveLetter + ':'); exit 0 }; Start-Sleep -Milliseconds 500 "
        "}; exit 1"
    )
    mnt_proc = subprocess.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", ps_mount], capture_output=True, text=True)
    if mnt_proc.returncode != 0 or not mnt_proc.stdout.strip():
        raise RuntimeError(f"Failed to mount ISO via Mount-DiskImage: {mnt_proc.stderr.strip()}")
    drv = Path(mnt_proc.stdout.strip().splitlines()[-1].strip() + "\\")
    try:
        bw = drv / "sources" / "boot.wim"
        if not bw.is_file():
            raise FileNotFoundError(f"Missing sources\\boot.wim inside {iso_path}")
        for dname in ("boot", "efi"):
            s = drv / dname
            if s.is_dir():
                shutil.copytree(s, payload_dir / dname, dirs_exist_ok=True)
        bm = drv / "bootmgr.efi"
        if bm.is_file():
            shutil.copy2(bm, payload_dir / "bootmgr.efi")
        shutil.copy2(bw, src_dir / "boot.wim")
        _clear_readonly_tree(payload_dir)
        if action == "update-drivers":
            print("[OK] WinPE-only ISO extraction complete (skipped install.wim split for driver-only update).", flush=True)
            return 0

        wim = drv / "sources" / "install.wim"
        esd = drv / "sources" / "install.esd"
        inst_file = wim if wim.is_file() else (esd if esd.is_file() else None)
        if not inst_file:
            raise FileNotFoundError("Missing sources\\install.wim or sources\\install.esd inside ISO")

        info_out = subprocess.check_output(["dism", "/English", "/Get-WimInfo", f"/WimFile:{inst_file}"], text=True, errors="replace")
        editions = []
        cur_i = None
        for line in info_out.splitlines():
            m_idx = re.match(r"^\s*Index\s*:\s*(\d+)\s*$", line)
            m_nm = re.match(r"^\s*Name\s*:\s*(.+?)\s*$", line)
            if m_idx:
                cur_i = int(m_idx.group(1))
            elif cur_i is not None and m_nm:
                det = subprocess.check_output(["dism", "/English", "/Get-WimInfo", f"/WimFile:{inst_file}", f"/Index:{cur_i}"], text=True, errors="replace")
                ed_id = ""
                def_lang = ""
                for dl in det.splitlines():
                    m_ed = re.match(r"^\s*Edition\s*:\s*(.+?)\s*$", dl)
                    if m_ed:
                        ed_id = m_ed.group(1)
                    m_lg = re.search(r"^\s*([a-z]{2}-[A-Z]{2})\s*\(Default\)", dl)
                    if m_lg:
                        def_lang = m_lg.group(1)
                editions.append({"index": cur_i, "name": m_nm.group(1), "flags": ed_id, "def_lang": def_lang})
                cur_i = None

        chosen = _select_edition(editions, req_idx, non_int)
        if chosen["def_lang"]:
            loc_file.write_text(chosen["def_lang"], encoding="ascii")
            print(f"[INFO] Detected ISO default locale: {chosen['def_lang']}", flush=True)

        eff_idx = chosen["index"]
        if wim.is_file():
            if wim.stat().st_size > split_bytes:
                subprocess.run(["dism", "/English", "/Split-Image", f"/ImageFile:{wim}", f"/SWMFile:{src_dir / 'install.swm'}", f"/FileSize:{split_mb}"], check=True)
            else:
                shutil.copy2(wim, src_dir / "install.wim")
                _clear_readonly_tree(src_dir)
        else:
            exp_wim = src_dir / "install.wim"
            subprocess.run(["dism", "/English", "/Export-Image", f"/SourceImageFile:{esd}", f"/SourceIndex:{eff_idx}", f"/DestinationImageFile:{exp_wim}", "/Compress:max", "/CheckIntegrity"], check=True)
            eff_idx = 1
            if exp_wim.stat().st_size > split_bytes:
                subprocess.run(["dism", "/English", "/Split-Image", f"/ImageFile:{exp_wim}", f"/SWMFile:{src_dir / 'install.swm'}", f"/FileSize:{split_mb}"], check=True)
                exp_wim.unlink(missing_ok=True)
        idx_file.write_text(str(eff_idx), encoding="ascii")
        return 0
    finally:
        subprocess.run(
            ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", "Dismount-DiskImage -ImagePath $env:WS_ISO_PATH -ErrorAction SilentlyContinue | Out-Null"],
            check=False,
        )


def cmd_sync_locale() -> int:
    payload_dir = Path(os.environ["WS_PAYLOAD_DIR"]).resolve()
    loc = os.environ.get("WS_ISO_LOCALE", "").strip()
    unattend = payload_dir / "unattend.xml"
    if loc and unattend.is_file():
        txt = unattend.read_text(encoding="utf-8")
        txt2 = re.sub(
            r"<(InputLocale|SystemLocale|UILanguage|UserLocale)>[^<]+</\1>",
            lambda m: f"<{m.group(1)}>{loc}</{m.group(1)}>",
            txt,
        )
        unattend.write_text(txt2, encoding="utf-8")
        print(f"[OK] Synced unattend.xml locale -> {loc}", flush=True)
    return 0


def cmd_inject_pe() -> int:
    payload_dir = Path(os.environ["WS_PAYLOAD_DIR"]).resolve()
    mnt_dir = Path(os.environ["WS_WIM_MNT"]).resolve()
    repo_root = Path(os.environ["WS_REPO_ROOT"]).resolve()
    use_wimlib = os.environ.get("WS_USE_WIMLIB") == "1"
    wl_exe = os.environ.get("WS_WIMLIB_EXE", "")

    boot_wim = payload_dir / "sources" / "boot.wim"
    pe_cmd = payload_dir / "WinShengPeInstall.cmd"
    peshl = payload_dir / "winpeshl.ini"
    gptfix = repo_root / "dist" / "tools" / "WinShengGptFix.exe"
    uefiflash = repo_root / "dist" / "tools" / "WinShengUefiFlash.exe"
    flash_uefi = os.environ.get("WS_FLASH_UEFI", "").strip().lower()

    if not gptfix.is_file():
        print(f"[ERROR] Mandatory WinShengGptFix.exe missing for WinPE boot.wim injection: {gptfix}", file=sys.stderr)
        return 1
    gptfix_raw = gptfix.read_bytes()
    missing_gpt_toks = [
        t.decode("ascii")
        for t in (b"--verify-part", b"--verify-vol", b"--verify-single-boot", b"SINGLE_BOOT_OK=", b"VERIFY_VOL_OK=", b"--find-vol", b"--fix-disk", b"--install-filter")
        if t not in gptfix_raw
    ]
    if missing_gpt_toks:
        print(f"[ERROR] Outdated/incompatible WinShengGptFix.exe ({gptfix}): missing {', '.join(missing_gpt_toks)}", file=sys.stderr)
        return 1
    require_uefi_flash = flash_uefi in ("auto", "dualboot", "yes")
    if require_uefi_flash and not uefiflash.is_file():
        print(f"[ERROR] Mandatory WinShengUefiFlash.exe missing for flash_uefi={flash_uefi}: {uefiflash}", file=sys.stderr)
        return 1

    sys.path.insert(0, str(repo_root / "installer"))
    from pe_guard import boot_index, inject_mounted, inject_wimlib, prepare_pe_boot
    boot_idx = boot_index(boot_wim)
    prepare_pe_boot(payload_dir)
    if use_wimlib:
        cmds = (
            f'add "{pe_cmd}" /WinShengPeInstall.cmd\n'
            f'add "{peshl}" /Windows/System32/winpeshl.ini\n'
            f'add "{gptfix}" /Windows/System32/WinShengGptFix.exe\n'
        )
        injected = ["WinShengPeInstall.cmd", "winpeshl.ini", "WinShengGptFix.exe"]
        if require_uefi_flash or uefiflash.is_file():
            if not uefiflash.is_file():
                print(f"[ERROR] Mandatory WinShengUefiFlash.exe disappeared before WIMLIB update: {uefiflash}", file=sys.stderr)
                return 1
            cmds += f'add "{uefiflash}" /Windows/System32/WinShengUefiFlash.exe\n'
            injected.append("WinShengUefiFlash.exe")
        inject_wimlib(repo_root, wl_exe, boot_wim, boot_idx, cmds)
        injected.extend(["WinShengGptGuard.sys", "WinShengPeAudit.exe"])
        print(f"[OK] Injected {' + '.join(injected)} into boot.wim index {boot_idx}", flush=True)
        return 0

    if mnt_dir.exists():
        _rmtree_force(mnt_dir)
    mnt_dir.mkdir(parents=True, exist_ok=True)
    mounted = False
    committed = False
    try:
        subprocess.run(["dism", "/English", "/Mount-Wim", f"/WimFile:{boot_wim}", f"/Index:{boot_idx}", f"/MountDir:{mnt_dir}"], check=True)
        mounted = True
        shutil.copy2(pe_cmd, mnt_dir / "WinShengPeInstall.cmd")
        sys32 = mnt_dir / "Windows" / "System32"
        sys32.mkdir(parents=True, exist_ok=True)
        shutil.copy2(peshl, sys32 / "winpeshl.ini")
        shutil.copy2(gptfix, sys32 / "WinShengGptFix.exe")
        if require_uefi_flash or uefiflash.is_file():
            shutil.copy2(uefiflash, sys32 / "WinShengUefiFlash.exe")
        inject_mounted(repo_root, mnt_dir)
        subprocess.run(["dism", "/English", "/Unmount-Wim", f"/MountDir:{mnt_dir}", "/Commit"], check=True)
        committed = True
        return 0
    finally:
        if mounted and not committed:
            subprocess.run(["dism", "/English", "/Unmount-Wim", f"/MountDir:{mnt_dir}", "/Discard"], check=False)
        if mnt_dir.exists():
            shutil.rmtree(mnt_dir, ignore_errors=True)


def _dos_datetime(mtime: float) -> tuple[int, int]:
    lt = time.localtime(mtime)
    year = max(1980, min(2107, lt.tm_year))
    dos_date = ((year - 1980) << 9) | (lt.tm_mon << 5) | lt.tm_mday
    dos_time = (lt.tm_hour << 11) | (lt.tm_min << 5) | (lt.tm_sec // 2)
    return dos_time, dos_date


def _lfn_checksum(sfn11: bytes) -> int:
    s = 0
    for b in sfn11:
        s = (((s & 1) << 7) + (s >> 1) + b) & 0xFF
    return s


def _make_sfn(name: str, used_sfns: set[bytes]) -> tuple[bytes, bool]:
    is_ascii = all(ord(c) < 128 for c in name)
    if (
        is_ascii
        and not name.startswith(".")
        and not name.endswith(".")
        and name.count(".") <= 1
    ):
        parts = name.split(".", 1)
        b_up = parts[0].upper()
        e_up = (parts[1] if len(parts) == 2 else "").upper()
        if (
            1 <= len(b_up) <= 8
            and len(e_up) <= 3
            and all(c in _SFN_VALID for c in b_up)
            and all(c in _SFN_VALID for c in e_up)
        ):
            cand = (b_up.ljust(8) + e_up.ljust(3)).encode("ascii")
            if cand not in used_sfns:
                used_sfns.add(cand)
                return cand, (name != name.upper())

    stripped = name.lstrip(". ")
    dot_idx = stripped.rfind(".")
    if dot_idx > 0:
        raw_base, raw_ext = stripped[:dot_idx], stripped[dot_idx + 1 :]
    else:
        raw_base, raw_ext = stripped, ""

    base = "".join(c for c in raw_base.upper() if c in _SFN_VALID) or "FILE"
    ext = "".join(c for c in raw_ext.upper() if c in _SFN_VALID)[:3]
    for n in range(1, 999999):
        suffix = f"~{n}"
        cand = ((base[: 8 - len(suffix)] + suffix).ljust(8) + ext.ljust(3)).encode("ascii")
        if cand not in used_sfns:
            used_sfns.add(cand)
            return cand, True
    raise RuntimeError(f"Exhausted FAT32 short names for {name!r}")


def _lfn_entries(name: str, sfn11: bytes) -> bytes:
    chk = _lfn_checksum(sfn11)
    u16 = name.encode("utf-16-le")
    chars = [struct.unpack_from("<H", u16, i)[0] for i in range(0, len(u16), 2)]
    num = (len(chars) + 12) // 13
    out = bytearray()
    for seq in range(num, 0, -1):
        chunk = chars[(seq - 1) * 13 : seq * 13]
        if len(chunk) < 13:
            chunk = chunk + [0x0000] + [0xFFFF] * (12 - len(chunk))
        ord_byte = seq | (0x40 if seq == num else 0x00)
        entry = bytearray(32)
        entry[0] = ord_byte
        for i in range(5):
            struct.pack_into("<H", entry, 1 + i * 2, chunk[i])
        entry[11] = 0x0F
        entry[12] = 0x00
        entry[13] = chk
        for i in range(6):
            struct.pack_into("<H", entry, 14 + i * 2, chunk[5 + i])
        struct.pack_into("<H", entry, 26, 0)
        for i in range(2):
            struct.pack_into("<H", entry, 28 + i * 2, chunk[11 + i])
        out.extend(entry)
    return bytes(out)


def _sfn_entry(sfn11: bytes, attr: int, first_cluster: int, file_size: int, dos_time: int, dos_date: int) -> bytes:
    return struct.pack(
        "<11sBBBHHHHHHHL",
        sfn11,
        attr,
        0,
        0,
        dos_time,
        dos_date,
        dos_date,
        (first_cluster >> 16) & 0xFFFF,
        dos_time,
        dos_date,
        first_cluster & 0xFFFF,
        file_size,
    )


def build_fat32_4k_raw(payload_dir: Path, raw_img: Path, clean_src: bool, mode: str = "dual") -> dict[str, int]:
    SECTOR_SIZE = 4096
    RESERVED_SECTORS = 32
    NUM_FATS = 2
    ROOT_CLUSTER = 2
    FSINFO_SECTOR = 1
    BACKUP_BOOT_SECTOR = 6
    EOC = 0x0FFFFFFF
    VOL_LABEL = b"WINSTAGE   "

    expected_files: dict[str, int] = {}

    class _Node:
        __slots__ = ("name", "path", "is_dir", "size", "mtime", "children", "sfn11", "lfn_bytes", "cluster", "n_clusters")

        def __init__(self, name: str, path: Path, is_dir: bool, size: int, mtime: float) -> None:
            self.name = name
            self.path = path
            self.is_dir = is_dir
            self.size = size
            self.mtime = mtime
            self.children: list[_Node] = []
            self.sfn11 = b""
            self.lfn_bytes = b""
            self.cluster = 0
            self.n_clusters = 0

    def _scan(dir_path: Path, rel_prefix: str = "", is_root: bool = False) -> _Node:
        st = dir_path.stat()
        node = _Node("" if is_root else dir_path.name, dir_path, True, 0, st.st_mtime)
        used_sfns: set[bytes] = set()
        if is_root:
            used_sfns.add(VOL_LABEL)
        else:
            used_sfns.add(b".          ")
            used_sfns.add(b"..         ")
        for entry in sorted(dir_path.iterdir(), key=lambda p: p.name):
            if entry.name.startswith("._") or entry.name == ".DS_Store":
                continue
            rel = f"{rel_prefix}/{entry.name}" if rel_prefix else entry.name
            if entry.is_dir():
                child = _scan(entry, rel, is_root=False)
            elif entry.is_file():
                cst = entry.stat()
                if cst.st_size > 0xFFFFFFFF:
                    raise ValueError(f"File exceeds FAT32 4 GiB limit: {entry} ({cst.st_size} bytes)")
                child = _Node(entry.name, entry, False, cst.st_size, cst.st_mtime)
                expected_files[rel.lower()] = cst.st_size
            else:
                continue
            sfn11, need_lfn = _make_sfn(child.name, used_sfns)
            child.sfn11 = sfn11
            child.lfn_bytes = _lfn_entries(child.name, sfn11) if need_lfn else b""
            node.children.append(child)
        return node

    root = _scan(payload_dir, "", is_root=True)
    total_bytes = sum(expected_files.values())
    total_mb = total_bytes // (1024 * 1024)
    size_mb = max(320, total_mb + 512)
    if mode == "dual" and size_mb > 9184:
        if total_mb + 96 <= 9184:
            size_mb = 9184
        else:
            raise ValueError(f"Payload ({total_mb} MiB) exceeds 9 GiB winstage partition capacity (9216 MiB)!")

    def _dir_bytes_len(n: _Node, is_root: bool) -> int:
        total = 32 if is_root else 64
        for ch in n.children:
            total += len(ch.lfn_bytes) + 32
        return total

    def _count_clusters(n: _Node, clus_sz: int, is_root: bool = False) -> int:
        cnt = max(1, (_dir_bytes_len(n, is_root) + clus_sz - 1) // clus_sz)
        for ch in n.children:
            if ch.is_dir:
                cnt += _count_clusters(ch, clus_sz, is_root=False)
            elif ch.size > 0:
                cnt += (ch.size + clus_sz - 1) // clus_sz
        return cnt

    if size_mb >= 2200:
        spc = 8
    elif size_mb >= 1100:
        spc = 4
    elif size_mb >= 560:
        spc = 2
    else:
        spc = 1
        size_mb = max(size_mb, 272)

    cluster_size = SECTOR_SIZE * spc
    needed_clusters = _count_clusters(root, cluster_size, is_root=True)

    def _calc_layout(mb: int) -> tuple[int, int, int]:
        total_sec = (mb * 1024 * 1024) // SECTOR_SIZE
        fat_sec = 1
        for _ in range(8):
            data_sec = total_sec - RESERVED_SECTORS - NUM_FATS * fat_sec
            data_clus = data_sec // spc
            new_fat_sec = ((data_clus + 2) * 4 + SECTOR_SIZE - 1) // SECTOR_SIZE
            if new_fat_sec == fat_sec:
                break
            fat_sec = new_fat_sec
        data_sec = total_sec - RESERVED_SECTORS - NUM_FATS * fat_sec
        data_clus = data_sec // spc
        return total_sec, fat_sec, data_clus

    total_sectors, fat_sectors, data_clusters = _calc_layout(size_mb)
    min_clusters = max(65525, needed_clusters + 64)
    if data_clusters < min_clusters:
        extra_bytes = (min_clusters - data_clusters + 256) * cluster_size
        size_mb += (extra_bytes + (1024 * 1024) - 1) // (1024 * 1024)
        total_sectors, fat_sectors, data_clusters = _calc_layout(size_mb)
    if mode == "dual" and size_mb > 9216:
        raise RuntimeError(f"Generated FAT32 image ({size_mb} MiB) exceeds 9 GiB winstage partition (9216 MiB)!")
    if data_clusters < 65525 or data_clusters >= 0x0FFFFFF0:
        raise RuntimeError(f"Invalid FAT32 cluster count {data_clusters} for size_mb={size_mb}, spc={spc}")

    next_clus = ROOT_CLUSTER
    fat_entries: list[int] = [0x0FFFFFF8, 0x0FFFFFFF]

    def _alloc(n_clus: int) -> int:
        nonlocal next_clus
        if n_clus <= 0:
            return 0
        start = next_clus
        for c in range(start, start + n_clus - 1):
            fat_entries.append(c + 1)
        fat_entries.append(EOC)
        next_clus += n_clus
        return start

    def _assign(n: _Node, is_root: bool = False) -> None:
        n.n_clusters = max(1, (_dir_bytes_len(n, is_root) + cluster_size - 1) // cluster_size)
        n.cluster = _alloc(n.n_clusters)
        for ch in n.children:
            if ch.is_dir:
                _assign(ch, is_root=False)
            elif ch.size > 0:
                ch.n_clusters = (ch.size + cluster_size - 1) // cluster_size
                ch.cluster = _alloc(ch.n_clusters)
            else:
                ch.n_clusters = 0
                ch.cluster = 0

    _assign(root, is_root=True)
    used_clusters = next_clus - ROOT_CLUSTER
    free_clusters = data_clusters - used_clusters
    if free_clusters < 0:
        raise RuntimeError(f"FAT32 cluster overflow: used={used_clusters} > data={data_clusters}")

    boot = bytearray(SECTOR_SIZE)
    boot[0:3] = b"\xEB\x58\x90"
    boot[3:11] = b"MSWIN4.1"
    struct.pack_into(
        "<HBHBHHBHHHII", boot, 11,
        SECTOR_SIZE, spc, RESERVED_SECTORS, NUM_FATS, 0, 0, 0xF8, 0, 63, 255, 0, total_sectors,
    )
    struct.pack_into(
        "<IHHIHH", boot, 36,
        fat_sectors, 0, 0, ROOT_CLUSTER, FSINFO_SECTOR, BACKUP_BOOT_SECTOR,
    )
    boot[64] = 0x80
    boot[65] = 0x00
    boot[66] = 0x29
    struct.pack_into("<I", boot, 67, 0x57533236)
    boot[71:82] = VOL_LABEL
    boot[82:90] = b"FAT32   "
    boot[510:512] = b"\x55\xAA"

    fsinfo = bytearray(SECTOR_SIZE)
    struct.pack_into("<I", fsinfo, 0, 0x41615252)
    struct.pack_into("<I", fsinfo, 484, 0x61417272)
    struct.pack_into("<I", fsinfo, 488, free_clusters)
    struct.pack_into("<I", fsinfo, 492, next_clus if free_clusters > 0 else 0xFFFFFFFF)
    struct.pack_into("<I", fsinfo, 508, 0xAA550000)

    fat_bytes = bytearray(fat_sectors * SECTOR_SIZE)
    for idx, val in enumerate(fat_entries):
        struct.pack_into("<I", fat_bytes, idx * 4, val)

    data_start_byte = (RESERVED_SECTORS + NUM_FATS * fat_sectors) * SECTOR_SIZE
    print(
        f"[INFO] Pure-Python 4K FAT32: {size_mb} MiB (bps={SECTOR_SIZE}, spc={spc}, "
        f"clusters={used_clusters}/{data_clusters}, fat_sec={fat_sectors})",
        flush=True,
    )

    with open(raw_img, "wb") as fout:
        fout.truncate(total_sectors * SECTOR_SIZE)
        fout.seek(0)
        fout.write(boot)
        fout.seek(FSINFO_SECTOR * SECTOR_SIZE)
        fout.write(fsinfo)
        fout.seek(BACKUP_BOOT_SECTOR * SECTOR_SIZE)
        fout.write(boot)
        fout.seek((BACKUP_BOOT_SECTOR + 1) * SECTOR_SIZE)
        fout.write(fsinfo)
        fout.seek(RESERVED_SECTORS * SECTOR_SIZE)
        fout.write(fat_bytes)
        fout.seek((RESERVED_SECTORS + fat_sectors) * SECTOR_SIZE)
        fout.write(fat_bytes)

        def _write_node(n: _Node, parent_cluster: int, is_root: bool = False) -> None:
            dir_buf = bytearray()
            dt, dd = _dos_datetime(n.mtime)
            if is_root:
                dir_buf.extend(_sfn_entry(VOL_LABEL, 0x08, 0, 0, dt, dd))
            else:
                dir_buf.extend(_sfn_entry(b".          ", 0x10, n.cluster, 0, dt, dd))
                dotdot_clus = 0 if parent_cluster == ROOT_CLUSTER else parent_cluster
                dir_buf.extend(_sfn_entry(b"..         ", 0x10, dotdot_clus, 0, dt, dd))
            for ch in n.children:
                if ch.lfn_bytes:
                    dir_buf.extend(ch.lfn_bytes)
                cdt, cdd = _dos_datetime(ch.mtime)
                attr = 0x10 if ch.is_dir else 0x20
                dir_buf.extend(_sfn_entry(ch.sfn11, attr, ch.cluster, 0 if ch.is_dir else ch.size, cdt, cdd))
            fout.seek(data_start_byte + (n.cluster - ROOT_CLUSTER) * cluster_size)
            fout.write(dir_buf)
            for ch in n.children:
                if ch.is_dir:
                    _write_node(ch, n.cluster, is_root=False)
                elif ch.size > 0:
                    fout.seek(data_start_byte + (ch.cluster - ROOT_CLUSTER) * cluster_size)
                    with open(ch.path, "rb") as fin:
                        while True:
                            chunk = fin.read(4 * 1024 * 1024)
                            if not chunk:
                                break
                            fout.write(chunk)
                    if clean_src and ch.path.parent.name.lower() == "sources":
                        ch.path.unlink(missing_ok=True)

        _write_node(root, 0, is_root=True)
    if clean_src:
        shutil.rmtree(payload_dir, ignore_errors=True)
    return expected_files


def verify_raw_fat32(raw_path: Path, expected_files: dict[str, int], action: str = "install") -> None:
    file_sz = raw_path.stat().st_size
    if file_sz % 4096 != 0:
        raise RuntimeError(f"FAT32 image size {file_sz} is not a 4096-byte sector multiple")

    with open(raw_path, "rb") as f:
        def read_at(off: int, length: int) -> bytes:
            f.seek(off)
            return f.read(length)

        bpb = read_at(0, 4096)
        bps, spc, rsvd, nfats = struct.unpack_from("<HBHB", bpb, 11)
        tot_sec32 = struct.unpack_from("<I", bpb, 32)[0]
        fatsz32 = struct.unpack_from("<I", bpb, 36)[0]
        root_clus = struct.unpack_from("<I", bpb, 44)[0]
        data_sec = tot_sec32 - rsvd - nfats * fatsz32
        clus_cnt = data_sec // spc if spc else 0
        if bps != 4096 or bpb[82:90] != b"FAT32   " or bpb[510:512] != b"\x55\xAA":
            raise RuntimeError(f"FAT32 BPB verification failed: bps={bps} fs={bpb[82:90]!r}")
        if clus_cnt < 65525:
            raise RuntimeError(f"FAT32 cluster count too small for EDK2 FatDxe: {clus_cnt} < 65525 (spc={spc})")
        if read_at(6 * 4096, 512) != bpb[:512]:
            raise RuntimeError("FAT32 backup boot sector mismatch")

        fat_raw = read_at(rsvd * bps, fatsz32 * bps)
        fat2_raw = read_at((rsvd + fatsz32) * bps, fatsz32 * bps)
        if fat_raw != fat2_raw:
            raise RuntimeError("FAT1 and FAT2 mismatch in winstage.img")

        data_start = (rsvd + nfats * fatsz32) * bps
        clus_sz = bps * spc

        def read_chain(start_c: int) -> bytes:
            buf = bytearray()
            c = start_c
            seen = 0
            while 2 <= c < 0x0FFFFFF8:
                buf.extend(read_at(data_start + (c - 2) * clus_sz, clus_sz))
                c = struct.unpack_from("<I", fat_raw, c * 4)[0] & 0x0FFFFFFF
                seen += 1
                if seen > 262144:
                    raise RuntimeError("FAT32 cluster loop detected")
            return bytes(buf)

        found_files: dict[str, int] = {}

        def walk_dir(start_c: int, prefix: str = "") -> None:
            raw = read_chain(start_c)
            lfn_parts: list[tuple[int, str]] = []
            for off in range(0, len(raw), 32):
                ent = raw[off : off + 32]
                first = ent[0]
                if first == 0x00:
                    break
                if first == 0xE5:
                    lfn_parts.clear()
                    continue
                attr = ent[11]
                if attr == 0x0F:
                    seq = first & 0x1F
                    u = ent[1:11] + ent[14:26] + ent[28:32]
                    txt = u.decode("utf-16-le", errors="ignore").split("\x00", 1)[0]
                    lfn_parts.append((seq, txt))
                    continue
                if attr & 0x08:
                    lfn_parts.clear()
                    continue
                if lfn_parts:
                    lfn_parts.sort(key=lambda x: x[0])
                    name = "".join(p[1] for p in lfn_parts)
                    lfn_parts.clear()
                else:
                    b = ent[0:8].decode("ascii", errors="ignore").rstrip()
                    e = ent[8:11].decode("ascii", errors="ignore").rstrip()
                    name = f"{b}.{e}" if e else b
                if name in (".", ".."):
                    continue
                clus = (struct.unpack_from("<H", ent, 20)[0] << 16) | struct.unpack_from("<H", ent, 26)[0]
                fsize = struct.unpack_from("<I", ent, 28)[0]
                rel = f"{prefix}/{name}" if prefix else name
                if attr & 0x10:
                    walk_dir(clus, rel)
                else:
                    found_files[rel.lower()] = fsize

        walk_dir(root_clus)

        missing = [k for k, sz in expected_files.items() if found_files.get(k) != sz]
        if missing:
            raise RuntimeError(f"FAT32 readback mismatch for {len(missing)} file(s), first: {missing[:5]}")

        required = [
            "efi/boot/bootaa64.efi",
            "efi/microsoft/boot/bcd",
            "boot/boot.sdi",
            "sources/boot.wim",
            "winshengpeinstall.cmd",
            "winsheng/winshenginit.ps1",
        ]
        if action == "update-drivers":
            required.append("winshengpedrivers.id")
        else:
            required.append("unattend.xml")
        for r in required:
            if r not in found_files or found_files[r] <= 0:
                raise RuntimeError(f"Critical boot file missing from winstage.img: {r}")
        if action == "update-drivers":
            if not any(k.startswith("winsheng/drivers/") and k.endswith(".inf") for k in found_files):
                raise RuntimeError("Missing WinSheng/drivers/*.inf in driver-updater winstage.img")
        else:
            if "sources/install.wim" not in found_files and "sources/install.swm" not in found_files:
                raise RuntimeError("Missing sources/install.wim or sources/install.swm in winstage.img")

        print(
            f"[OK] Readback verified 4K raw FAT32 winstage.img ({action}, {file_sz // (1024 * 1024)} MiB): "
            f"fat32_bps=4096, FAT1==FAT2, files={len(found_files)}/{len(expected_files)}, critical boot files OK.",
            flush=True,
        )


def cmd_build_stage() -> int:
    payload_dir = Path(os.environ["WS_PAYLOAD_DIR"]).resolve()
    stage_img = Path(os.environ["WS_STAGE_IMG"]).resolve()
    clean_src = os.environ.get("WS_CLEAN_PAYLOAD") == "1"
    action = os.environ.get("WS_ACTION", "install").strip().lower()
    mode = os.environ.get("WS_MODE", "dual").strip().lower()
    if stage_img == payload_dir or payload_dir in stage_img.parents:
        raise ValueError(f"Refusing to write stage image inside payload dir: {stage_img}")
    tmp_img = stage_img.with_suffix(".building.img")
    try:
        for p in (stage_img, tmp_img):
            if p.exists():
                p.unlink()
        expected = build_fat32_4k_raw(payload_dir, tmp_img, clean_src, mode)
        verify_raw_fat32(tmp_img, expected, action)
        tmp_img.replace(stage_img)
    finally:
        tmp_img.unlink(missing_ok=True)
    return 0


def cmd_run_restore_android() -> int:
    inst_dir = Path(os.environ["WS_INSTALLER_DIR"]).resolve()
    restore_py = inst_dir / "restore_android.py"
    if not restore_py.is_file():
        print(f"[ERROR] Missing restore_android.py under {inst_dir}", flush=True)
        return 1
    cmd = [sys.executable, str(restore_py), "--work-dir", os.environ["WS_WORK_DIR"]]
    boot_restore = os.environ.get("WS_BOOT_RESTORE", "").strip()
    stock_boot = os.environ.get("WS_STOCK_BOOT", "").strip()
    backup_gpt = os.environ.get("WS_BACKUP_GPT", "").strip()
    wipe_userdata = os.environ.get("WS_WIPE_USERDATA", "").strip()
    if boot_restore:
        cmd += ["--boot-restore", boot_restore]
    if stock_boot:
        cmd += ["--stock-boot", stock_boot]
    if backup_gpt:
        cmd += ["--backup-gpt", backup_gpt]
    if wipe_userdata:
        cmd += ["--wipe-userdata", wipe_userdata]
    if os.environ.get("WS_NON_INTERACTIVE") == "1":
        cmd.append("--non-interactive")
    if os.environ.get("WS_DRY_RUN") == "1":
        cmd.append("--dry-run")
    return subprocess.run(cmd, check=False).returncode


def _main() -> int:
    subcmd = sys.argv[2].strip().lower() if len(sys.argv) > 2 else ""
    if subcmd == "find-release":
        return cmd_find_release()
    if subcmd == "pick-iso":
        return cmd_pick_iso()
    if subcmd == "extract-iso":
        return cmd_extract_iso()
    if subcmd == "sync-locale":
        return cmd_sync_locale()
    if subcmd == "inject-pe":
        return cmd_inject_pe()
    if subcmd == "build-stage":
        return cmd_build_stage()
    if subcmd == "run-restore-android":
        return cmd_run_restore_android()
    raise ValueError(f"Unknown helper subcommand: {subcmd!r}")


if __name__ == "__main__":
    raise SystemExit(_main())

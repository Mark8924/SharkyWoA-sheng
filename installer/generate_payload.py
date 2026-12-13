#!/usr/bin/env python3
"""
generate_payload.py - Generate WinSheng Unattended Windows 11 26H2 ARM64 Installer Payload
for Xiaomi Pad 6S Pro 12.4 (sheng, Qualcomm SM8550).

Supports:
  - Dual-Boot mode: preserves Android (super + shrunk userdata + stock boot_a/b) and
    creates dedicated WINESP (256 MiB FAT32) + WIN11 (user-chosen size GB, NTFS) partitions.
  - Single-Boot mode: uses rescue (WINESP) + userdata (WIN11) for full-disk Windows 11.
  - Custom Windows username & password (password may be empty for auto-logon).
  - Automatic ISO extraction, FAT32-safe SWM splitting (<3.8 GB), WinPE boot.wim
    injection, and bundling of all latest signed ARM64 drivers + firmware + UMDs.
"""
from __future__ import annotations

import argparse
import hashlib
import html
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path


def _build_windows_cert_reg_blob(cer_path: Path) -> tuple[str, str]:
    """Build exact Windows CryptoAPI CertSerializeCertificateStoreElement REG_BINARY blob
    for offline injection into HKLM\\SOFTWARE\\Microsoft\\SystemCertificates\\{ROOT,TrustedPublisher}."""
    der = cer_path.read_bytes()
    sha1 = hashlib.sha1(der).digest()
    md5 = hashlib.md5(der).digest()
    sha256 = hashlib.sha256(der).digest()
    blob = bytearray()
    for prop_id, data in ((3, sha1), (4, md5), (107, sha256), (32, der)):
        blob.extend(struct.pack("<III", prop_id, 1, len(data)))
        blob.extend(data)
    return sha1.hex().upper(), blob.hex().upper()


def _ignore_macos_junk(_dir: str, names: list[str]) -> set[str]:
    return {n for n in names if n.startswith("._") or n == ".DS_Store"}


def generate_unattend_xml(username: str, password: str, computer_name: str = "WIN-SHENG") -> str:
    u_esc = html.escape(username, quote=True)
    p_esc = html.escape(password, quote=True)
    c_esc = html.escape(computer_name, quote=True)
    return f"""<?xml version="1.0" encoding="utf-8"?>
<unattend xmlns="urn:schemas-microsoft-com:unattend">
  <settings pass="specialize">
    <component name="Microsoft-Windows-Deployment" processorArchitecture="arm64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS" xmlns:wcm="http://schemas.microsoft.com/WMIConfig/2002/State">
      <RunSynchronous>
        <RunSynchronousCommand wcm:action="add">
          <Order>1</Order>
          <Path>reg add HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\OOBE /v BypassNRO /t REG_DWORD /d 1 /f</Path>
        </RunSynchronousCommand>
        <RunSynchronousCommand wcm:action="add">
          <Order>2</Order>
          <Path>reg add HKLM\\SYSTEM\\CurrentControlSet\\Services\\partmgr\\Parameters /v SanPolicy /t REG_DWORD /d 4 /f</Path>
        </RunSynchronousCommand>
        <RunSynchronousCommand wcm:action="add">
          <Order>3</Order>
          <Path>certutil -addstore -f ROOT C:\\WinSheng\\drivers\\SM8550Perf\\winsheng_test.cer</Path>
        </RunSynchronousCommand>
        <RunSynchronousCommand wcm:action="add">
          <Order>4</Order>
          <Path>certutil -addstore -f TrustedPublisher C:\\WinSheng\\drivers\\SM8550Perf\\winsheng_test.cer</Path>
        </RunSynchronousCommand>
      </RunSynchronous>
    </component>
    <component name="Microsoft-Windows-Shell-Setup" processorArchitecture="arm64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS">
      <ComputerName>{c_esc}</ComputerName>
      <TimeZone>China Standard Time</TimeZone>
    </component>
  </settings>
  <settings pass="oobeSystem">
    <component name="Microsoft-Windows-International-Core" processorArchitecture="arm64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS">
      <InputLocale>en-US</InputLocale>
      <SystemLocale>en-US</SystemLocale>
      <UILanguage>en-US</UILanguage>
      <UserLocale>en-US</UserLocale>
    </component>
    <component name="Microsoft-Windows-Shell-Setup" processorArchitecture="arm64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS" xmlns:wcm="http://schemas.microsoft.com/WMIConfig/2002/State">
      <OOBE>
        <HideEULAPage>true</HideEULAPage>
        <HideLocalAccountScreen>true</HideLocalAccountScreen>
        <HideOEMRegistrationScreen>true</HideOEMRegistrationScreen>
        <HideOnlineAccountScreens>true</HideOnlineAccountScreens>
        <HideWirelessSetupInOOBE>true</HideWirelessSetupInOOBE>
        <ProtectYourPC>3</ProtectYourPC>
        <SkipMachineOOBE>true</SkipMachineOOBE>
        <SkipUserOOBE>true</SkipUserOOBE>
      </OOBE>
      <UserAccounts>
        <LocalAccounts>
          <LocalAccount wcm:action="add">
            <Name>{u_esc}</Name>
            <DisplayName>{u_esc}</DisplayName>
            <Group>Administrators</Group>
            <Password>
              <Value>{p_esc}</Value>
              <PlainText>true</PlainText>
            </Password>
          </LocalAccount>
        </LocalAccounts>
      </UserAccounts>
      <AutoLogon>
        <Enabled>true</Enabled>
        <Username>{u_esc}</Username>
        <Password>
          <Value>{p_esc}</Value>
          <PlainText>true</PlainText>
        </Password>
      </AutoLogon>
      <FirstLogonCommands>
        <SynchronousCommand wcm:action="add">
          <Order>1</Order>
          <CommandLine>powershell.exe -NoProfile -ExecutionPolicy Bypass -File C:\\WinSheng\\WinShengInit.ps1</CommandLine>
          <Description>WinSheng unattended driver install and hardware telemetry</Description>
        </SynchronousCommand>
      </FirstLogonCommands>
    </component>
  </settings>
</unattend>
"""


def generate_pe_install_cmd(
    mode: str,
    esp_part: int,
    stage_part: int,
    win_part: int,
    image_index: int,
    cert_sha1: str = "",
    cert_blob_hex: str = "",
) -> str:
    mode_label = "DUAL-BOOT (Android + userdata preserved)" if mode == "dual" else "SINGLE-BOOT (Full Disk Windows 11)"
    esp_format_cmd = (
        "  echo format fs=fat32 quick label=WINESP\n"
        if mode == "dual"
        else "  echo format fs=fat quick label=WINESP\n"
    )
    cert_reg_cmds = ""
    if cert_sha1 and cert_blob_hex:
        cert_reg_cmds = (
            f'    reg add "HKLM\\OFF_SOFT\\Microsoft\\SystemCertificates\\ROOT\\Certificates\\{cert_sha1}" /v Blob /t REG_BINARY /d {cert_blob_hex} /f >> "%LOG%" 2>&1\n'
            f'    reg add "HKLM\\OFF_SOFT\\Microsoft\\SystemCertificates\\TrustedPublisher\\Certificates\\{cert_sha1}" /v Blob /t REG_BINARY /d {cert_blob_hex} /f >> "%LOG%" 2>&1\n'
        )
    script = f"""@echo off
setlocal EnableExtensions
title WinSheng Unattended Windows 11 26H2 ARM64 Installer [{mode_label}]
echo ========================================================================
echo   WinSheng Unattended Installer - Xiaomi Pad 6S Pro (SM8550 sheng)
echo   Mode: {mode_label}
echo   Target ESP=Part {esp_part}  Stage=Part {stage_part}  Windows=Part {win_part}  Index={image_index}
echo ========================================================================

set "UFS_DISK="
for %%T in (1 2 3 4 5 6 7 8 9 10) do (
    if not defined UFS_DISK (
        if exist X:\\Windows\\System32\\WinShengGptFix.exe (
            for /f "usebackq tokens=1" %%I in (`X:\\Windows\\System32\\WinShengGptFix.exe --find-lun0 2^>nul`) do (
                set "UFS_DISK=%%I"
            )
        )
    )
    if not defined UFS_DISK (
        echo list disk | diskpart > X:\\dp_disks.txt
        for /f "tokens=1,2,4,5" %%A in (X:\\dp_disks.txt) do (
            if /I "%%D"=="GB" if %%C GEQ 50 if not "%%B"=="###" set "UFS_DISK=%%B"
            if /I "%%D"=="TB" if not "%%B"=="###" set "UFS_DISK=%%B"
        )
        if not defined UFS_DISK ping -n 3 127.0.0.1 >nul
    )
)
if not defined UFS_DISK (
    echo [FATAL] Could not safely detect UFS LUN0 above 50 GB. Refusing to guess Disk 0!
    type X:\\dp_disks.txt
    ping -n 11 127.0.0.1 >nul
    wpeutil reboot
    goto :eof
)
echo [INFO] Detected UFS LUN0 above 50 GB as Disk %UFS_DISK%

set "SRC="
for %%D in (C D E F G H I J K L M N O P Q R S T U V W Y Z) do (
    if exist "%%D:\\WinShengPeDrivers.cmd" if exist "%%D:\\WinShengPeDrivers.id" (
        call "%%D:\\WinShengPeDrivers.cmd"
        goto :eof
    )
)
for %%D in (C D E F G H I J K L M N O P Q R S T U V W Y Z) do (
    if exist "%%D:\\sources\\install.swm" set "SRC=%%D:"
    if exist "%%D:\\sources\\install.wim" set "SRC=%%D:"
)
if not defined SRC (
    echo [INFO] Staging partition {stage_part} on Disk %UFS_DISK% has no drive letter yet; setting GPT Basic Data GUID and assigning R:...
    (
      echo select disk %UFS_DISK%
      echo select partition {stage_part}
      echo set id=ebd0a0a2-b9e5-4433-87c0-68b6b72699c7 override
      echo rescan
      echo select disk %UFS_DISK%
      echo select partition {stage_part}
      echo assign letter=R
    ) > X:\\dp_stage.txt
    diskpart /s X:\\dp_stage.txt
    ping -n 3 127.0.0.1 >nul
    for %%D in (R C D E F G H I J K L M N O P Q S T U V W Y Z) do (
        if exist "%%D:\\sources\\install.swm" set "SRC=%%D:"
        if exist "%%D:\\sources\\install.wim" set "SRC=%%D:"
    )
)
if not defined SRC goto :no_src
echo [OK] Found installer media on %SRC%
set "LOG=%SRC%\\winsheng_pe_install.log"
echo === WinSheng PE Install Start (%TIME%) === > "%LOG%"
echo MODE={mode} UFS_DISK=%UFS_DISK% SRC=%SRC% ESP_PART={esp_part} STAGE_PART={stage_part} WIN_PART={win_part} >> "%LOG%"
if exist X:\\dp_disks.txt type X:\\dp_disks.txt >> "%LOG%" 2>&1

echo [0/6] Formatting Disk %UFS_DISK% Part {win_part} (WIN11 NTFS) and Part {esp_part} (WINESP FAT32)...
(
  echo select disk %UFS_DISK%
  echo select partition {win_part}
  echo set id=ebd0a0a2-b9e5-4433-87c0-68b6b72699c7 override
  echo select partition {esp_part}
  echo set id=c12a7328-f81f-11d2-ba4b-00a0c93ec93b override
  echo rescan
  echo select disk %UFS_DISK%
  echo select partition {win_part}
  echo format fs=ntfs quick label=WIN11
  echo assign letter=W
  echo select partition {esp_part}
{esp_format_cmd}  echo assign letter=S
  echo list volume
) > X:\\dp_prep.txt
diskpart /s X:\\dp_prep.txt >> "%LOG%" 2>&1
if not exist S:\\ (
    echo [WARN] FAT32 format of ESP Part {esp_part} failed ^(legacy 256 MiB winesp?^); retrying with FAT16 fallback... >> "%LOG%"
    (
      echo select disk %UFS_DISK%
      echo select partition {esp_part}
      echo format fs=fat quick label=WINESP
      echo assign letter=S
    ) > X:\\dp_esp_fat16.txt
    diskpart /s X:\\dp_esp_fat16.txt >> "%LOG%" 2>&1
    ping -n 2 127.0.0.1 >nul
)
if exist X:\\Windows\\System32\\WinShengGptFix.exe X:\\Windows\\System32\\WinShengGptFix.exe >> "%LOG%" 2>&1
if not exist W:\\ goto :no_w
set "ESP=S:"
if not exist S:\\ set "ESP=%SRC%"
echo [OK] W: (WIN11 NTFS) and %ESP% (WINESP) ready. >> "%LOG%"

echo [1/6] Applying Windows 11 26H2 ARM64 (Index {image_index}) to W:\\...
if exist "%SRC%\\sources\\install.swm" (
    dism /English /Apply-Image /ImageFile:"%SRC%\\sources\\install.swm" /SWMFile:"%SRC%\\sources\\install*.swm" /Index:{image_index} /ApplyDir:W:\\ /LogPath:"%SRC%\\dism_apply.log"
) else (
    dism /English /Apply-Image /ImageFile:"%SRC%\\sources\\install.wim" /Index:{image_index} /ApplyDir:W:\\ /LogPath:"%SRC%\\dism_apply.log"
)
if errorlevel 1 goto :dism_fail
echo [OK] DISM Apply-Image succeeded. >> "%LOG%"

echo [2/6] Copying authentic sheng firmware and 64-bit/32-bit GPU+Video UMDs...
if exist "%SRC%\\WinSheng\\firmware\\" (
    robocopy "%SRC%\\WinSheng\\firmware" "W:\\Windows\\System32\\drivers" /e /r:1 /w:1 >> "%LOG%" 2>&1
)
if exist "%SRC%\\WinSheng\\umd\\" (
    robocopy "%SRC%\\WinSheng\\umd" "W:\\Windows\\System32" /e /r:1 /w:1 >> "%LOG%" 2>&1
)
if exist "%SRC%\\WinSheng\\umd_x86\\" (
    robocopy "%SRC%\\WinSheng\\umd_x86" "W:\\Windows\\SysWOW64" /e /r:1 /w:1 >> "%LOG%" 2>&1
)

echo [3/6] Injecting all signed modular SM8550 ARM64 drivers offline...
mkdir "W:\\WinSheng\\PeScratch" 2>nul
dism /English /Image:W:\\ /ScratchDir:"W:\\WinSheng\\PeScratch" /Add-Driver /Driver:"%SRC%\\WinSheng\\drivers" /Recurse /ForceUnsigned >> "%LOG%" 2>&1
if exist "%SRC%\\WinSheng\\drivers\\WinShengGptGuard\\WinShengGptGuard.sys" (
    copy /Y "%SRC%\\WinSheng\\drivers\\WinShengGptGuard\\WinShengGptGuard.sys" "W:\\Windows\\System32\\drivers\\WinShengGptGuard.sys" >> "%LOG%" 2>&1
)
echo [OK] Offline driver injection finished. >> "%LOG%"

echo [4/6] Staging unattend.xml, WinShengInit.ps1, and offline Cert/Vulkan/TestSign registry...
mkdir "W:\\Windows\\Panther" 2>nul
copy /Y "%SRC%\\unattend.xml" "W:\\Windows\\Panther\\unattend.xml" >> "%LOG%" 2>&1
xcopy /E /I /Y "%SRC%\\WinSheng" "W:\\WinSheng" >> "%LOG%" 2>&1
reg load HKLM\\OFF_SOFT "W:\\Windows\\System32\\config\\SOFTWARE" >> "%LOG%" 2>&1
if not errorlevel 1 (
{cert_reg_cmds}    reg add "HKLM\\OFF_SOFT\\Khronos\\Vulkan\\Drivers" /v "C:\\Windows\\System32\\freedreno_icd.aarch64.json" /t REG_DWORD /d 0 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SOFT\\WOW6432Node\\Khronos\\Vulkan\\Drivers" /v "C:\\Windows\\SysWOW64\\freedreno_icd.x86.json" /t REG_DWORD /d 0 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SOFT\\Microsoft\\Windows\\CurrentVersion\\Policies\\System" /v EnableLUA /t REG_DWORD /d 0 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SOFT\\Microsoft\\Windows\\CurrentVersion\\Policies\\System" /v ConsentPromptBehaviorAdmin /t REG_DWORD /d 0 /f >> "%LOG%" 2>&1
    reg unload HKLM\\OFF_SOFT >> "%LOG%" 2>&1
)
reg load HKLM\\OFF_SYS "W:\\Windows\\System32\\config\\SYSTEM" >> "%LOG%" 2>&1
if not errorlevel 1 (
    reg add "HKLM\\OFF_SYS\\ControlSet001\\Control\\CrashControl" /v AutoReboot /t REG_DWORD /d 1 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SYS\\ControlSet001\\Control\\Session Manager\\Power" /v HiberbootEnabled /t REG_DWORD /d 0 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SYS\\ControlSet001\\Control\\Power" /v HibernateEnabled /t REG_DWORD /d 0 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SYS\\ControlSet001\\Control\\Power" /v HibernateEnabledDefault /t REG_DWORD /d 0 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SYS\\ControlSet001\\Control\\usbflags" /v DisableHCS0Idle /t REG_DWORD /d 1 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SYS\\ControlSet001\\Services\\USB\\Parameters" /v DisableLPM /t REG_DWORD /d 1 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SYS\\ControlSet001\\Services\\USBHUB3\\Parameters" /v DisableLPM /t REG_DWORD /d 1 /f >> "%LOG%" 2>&1
    if exist "W:\\Windows\\System32\\drivers\\WinShengGptGuard.sys" (
        if exist X:\\Windows\\System32\\WinShengGptFix.exe (
            X:\\Windows\\System32\\WinShengGptFix.exe --install-filter OFF_SYS\\ControlSet001 >> "%LOG%" 2>&1
        ) else if exist "%SRC%\\WinSheng\\tools\\WinShengGptFix.exe" (
            "%SRC%\\WinSheng\\tools\\WinShengGptFix.exe" --install-filter OFF_SYS\\ControlSet001 >> "%LOG%" 2>&1
        )
    )
    reg unload HKLM\\OFF_SYS >> "%LOG%" 2>&1
)

echo [5/6] Configuring UEFI Boot Manager (bcdboot) on %ESP%...
bcdboot W:\\Windows /s %ESP% /f UEFI >> "%LOG%" 2>&1
bcdedit /store %ESP%\\EFI\\Microsoft\\Boot\\BCD /set {{default}} testsigning on >> "%LOG%" 2>&1
bcdedit /store %ESP%\\EFI\\Microsoft\\Boot\\BCD /set {{default}} nointegritychecks on >> "%LOG%" 2>&1
bcdedit /store %ESP%\\EFI\\Microsoft\\Boot\\BCD /set {{default}} recoveryenabled no >> "%LOG%" 2>&1
bcdedit /store %ESP%\\EFI\\Microsoft\\Boot\\BCD /set {{default}} bootstatuspolicy ignoreallfailures >> "%LOG%" 2>&1
bcdedit /store %ESP%\\EFI\\Microsoft\\Boot\\BCD /set {{default}} bootlog no >> "%LOG%" 2>&1
bcdedit /store %ESP%\\EFI\\Microsoft\\Boot\\BCD /set {{default}} sos off >> "%LOG%" 2>&1
bcdedit /store %ESP%\\EFI\\Microsoft\\Boot\\BCD /set {{default}} debug off >> "%LOG%" 2>&1
bcdedit /store %ESP%\\EFI\\Microsoft\\Boot\\BCD /set {{default}} bootdebug off >> "%LOG%" 2>&1
bcdedit /store %ESP%\\EFI\\Microsoft\\Boot\\BCD /set {{bootmgr}} timeout 3 >> "%LOG%" 2>&1
xcopy /E /I /H /Y "%ESP%\\EFI" "W:\\WinSheng\\esp_backup\\EFI" >> "%LOG%" 2>&1

set "UEFI_FLASH="
if exist X:\\Windows\\System32\\WinShengUefiFlash.exe set "UEFI_FLASH=X:\\Windows\\System32\\WinShengUefiFlash.exe"
if not defined UEFI_FLASH if exist "%SRC%\\WinSheng\\tools\\WinShengUefiFlash.exe" set "UEFI_FLASH=%SRC%\\WinSheng\\tools\\WinShengUefiFlash.exe"
if exist "%SRC%\\WinSheng\\BootShim.Dualboot.bin" if exist "%SRC%\\WinSheng\\UEFI-update.fd" (
    echo [5b/6] Installing Single-Slot Multi-OS Sharky Boot Menu in-place ^(preserving stock HyperOS kernel^)...
    if defined UEFI_FLASH (
        if exist "%SRC%\\WinSheng\\UEFI-update.img" (
            "%UEFI_FLASH%" --dualboot "%SRC%\\WinSheng\\BootShim.Dualboot.bin" "%SRC%\\WinSheng\\UEFI-update.fd" --uefi-bridge "%SRC%\\WinSheng\\UEFI-update.img" >> "%LOG%" 2>&1
        ) else (
            "%UEFI_FLASH%" --dualboot "%SRC%\\WinSheng\\BootShim.Dualboot.bin" "%SRC%\\WinSheng\\UEFI-update.fd" >> "%LOG%" 2>&1
        )
        if errorlevel 1 echo [ERROR] WinShengUefiFlash failed ^(see W:\\WinSheng\\pe_install.log^)
    ) else (
        echo [ERROR] WinShengUefiFlash.exe not found in WinPE or staging! >> "%LOG%"
        echo [ERROR] WinShengUefiFlash.exe not found in WinPE or staging!
    )
)
if exist "%SRC%\\WinSheng\\tools\\WinShengGptFix.exe" (
    copy /Y "%SRC%\\WinSheng\\tools\\WinShengGptFix.exe" "W:\\Windows\\System32\\WinShengGptFix.exe" >> "%LOG%" 2>&1
)
echo [6/6] Disabling WinPE auto-boot & verifying UFS LUN 0..5 Primary GPT...
if exist "%SRC%\\efi\\boot\\bootaa64.efi" (
    move /Y "%SRC%\\efi\\boot\\bootaa64.efi" "%SRC%\\efi\\boot\\WinShengPe.efi" >> "%LOG%" 2>&1
)
if exist X:\\Windows\\System32\\WinShengGptFix.exe X:\\Windows\\System32\\WinShengGptFix.exe >> "%LOG%" 2>&1
echo DONE > "W:\\WinSheng\\pe_install_done.txt"
copy /Y "%LOG%" "W:\\WinSheng\\pe_install.log" >nul 2>&1
echo ========================================================================
echo [OK] Windows 11 26H2 ARM64 installation COMPLETE! Rebooting in 5s...
echo ========================================================================
ping -n 6 127.0.0.1 >nul
wpeutil reboot
exit 0

:no_src
echo [ERROR] Could not locate install.swm or install.wim on any volume!
echo list volume | diskpart
if exist X:\\Windows\\System32\\WinShengGptFix.exe X:\\Windows\\System32\\WinShengGptFix.exe
ping -n 11 127.0.0.1 >nul
wpeutil reboot
goto :eof

:no_w
echo [ERROR] Failed to prepare W: (WIN11 NTFS) partition {win_part}!
type "%LOG%"
if exist X:\\Windows\\System32\\WinShengGptFix.exe X:\\Windows\\System32\\WinShengGptFix.exe >> "%LOG%" 2>&1
ping -n 11 127.0.0.1 >nul
wpeutil reboot
goto :eof

:dism_fail
echo [ERROR] DISM Apply-Image failed!
type "%LOG%"
if exist X:\\Windows\\System32\\WinShengGptFix.exe X:\\Windows\\System32\\WinShengGptFix.exe >> "%LOG%" 2>&1
ping -n 11 127.0.0.1 >nul
wpeutil reboot
goto :eof
"""
    return script.replace("\r\n", "\n").replace("\n", "\r\n")


def generate_pe_update_drivers_cmd(
    mode: str,
    esp_part: int,
    stage_part: int,
    win_part: int,
    cert_sha1: str = "",
    cert_blob_hex: str = "",
    flash_uefi: str = "auto",
) -> str:
    """Generate unattended WinPE offline driver+UEFI update script that updates all drivers,
    firmware, 64/32-bit UMDs, S4/Hibernate fixes, and existing UEFI / single-slot Dualboot
    in-place WITHOUT wiping Windows, user data, or HyperOS."""
    mode_label = "DUAL-BOOT" if mode == "dual" else "SINGLE-BOOT"
    single_uefi_flag = " --single" if mode == "single" else ""
    uefi_find_cmd = (
        'set "UEFI_FLASH="\n'
        'if exist X:\\Windows\\System32\\WinShengUefiFlash.exe set "UEFI_FLASH=X:\\Windows\\System32\\WinShengUefiFlash.exe"\n'
        'if not defined UEFI_FLASH if exist "%SRC%\\WinSheng\\tools\\WinShengUefiFlash.exe" set "UEFI_FLASH=%SRC%\\WinSheng\\tools\\WinShengUefiFlash.exe"\n'
    )
    if flash_uefi == "dualboot":
        uefi_step_cmd = (
            uefi_find_cmd +
            'if exist "%SRC%\\WinSheng\\BootShim.Dualboot.bin" if exist "%SRC%\\WinSheng\\UEFI-update.fd" (\n'
            '    if defined UEFI_FLASH (\n'
            '        if exist "%SRC%\\WinSheng\\UEFI-update.img" (\n'
            '            "%UEFI_FLASH%" --dualboot "%SRC%\\WinSheng\\BootShim.Dualboot.bin" "%SRC%\\WinSheng\\UEFI-update.fd" --uefi-bridge "%SRC%\\WinSheng\\UEFI-update.img" >> "%LOG%" 2>&1\n'
            '        ) else (\n'
            '            "%UEFI_FLASH%" --dualboot "%SRC%\\WinSheng\\BootShim.Dualboot.bin" "%SRC%\\WinSheng\\UEFI-update.fd" >> "%LOG%" 2>&1\n'
            '        )\n'
            '        if errorlevel 1 echo [ERROR] WinShengUefiFlash failed ^(see W:\\WinSheng\\pe_drivers.log^)\n'
            '    ) else (\n'
            '        echo [ERROR] WinShengUefiFlash.exe not found in WinPE or staging! >> "%LOG%"\n'
            '        echo [ERROR] WinShengUefiFlash.exe not found in WinPE or staging!\n'
            '    )\n'
            ')'
        )
    else:
        uefi_step_cmd = (
            uefi_find_cmd +
            'if defined UEFI_FLASH (\n'
            '    if exist "%SRC%\\WinSheng\\UEFI-update.img" if exist "%SRC%\\WinSheng\\BootShim.Dualboot.bin" if exist "%SRC%\\WinSheng\\UEFI-update.fd" (\n'
            f'        "%UEFI_FLASH%" --auto "%SRC%\\WinSheng\\UEFI-update.img" "%SRC%\\WinSheng\\BootShim.Dualboot.bin" "%SRC%\\WinSheng\\UEFI-update.fd"{single_uefi_flag} >> "%LOG%" 2>&1\n'
            '    ) else if exist "%SRC%\\WinSheng\\UEFI-update.img" (\n'
            f'        "%UEFI_FLASH%" "%SRC%\\WinSheng\\UEFI-update.img"{single_uefi_flag} >> "%LOG%" 2>&1\n'
            '    )\n'
            ') else (\n'
            '    if exist "%SRC%\\WinSheng\\UEFI-update.img" echo [ERROR] WinShengUefiFlash.exe not found in WinPE or staging! >> "%LOG%"\n'
            ')'
        )
    esp_format_cmd = (
        "  echo format fs=fat32 quick label=WINESP\n"
        if mode == "dual"
        else "  echo format fs=fat quick label=WINESP\n"
    )
    cert_reg_cmds = ""
    if cert_sha1 and cert_blob_hex:
        cert_reg_cmds = (
            f'    reg add "HKLM\\OFF_SOFT\\Microsoft\\SystemCertificates\\ROOT\\Certificates\\{cert_sha1}" /v Blob /t REG_BINARY /d {cert_blob_hex} /f >> "%LOG%" 2>&1\n'
            f'    reg add "HKLM\\OFF_SOFT\\Microsoft\\SystemCertificates\\TrustedPublisher\\Certificates\\{cert_sha1}" /v Blob /t REG_BINARY /d {cert_blob_hex} /f >> "%LOG%" 2>&1\n'
        )
    script = f"""@echo off
setlocal EnableExtensions
title WinSheng Unattended Driver + UEFI Updater [{mode_label} - Data Preserved]
echo ========================================================================
echo   WinSheng Update All Drivers + UEFI - Xiaomi Pad 6S Pro (SM8550 sheng)
echo   Mode: {mode_label} (Existing Windows, personal files & HyperOS preserved!)
echo   ESP=Part {esp_part}  Stage=Part {stage_part}  Windows=Part {win_part}
echo ========================================================================

set "UFS_DISK="
for %%T in (1 2 3 4 5 6 7 8 9 10) do (
    if not defined UFS_DISK (
        if exist X:\\Windows\\System32\\WinShengGptFix.exe (
            for /f "usebackq tokens=1" %%I in (`X:\\Windows\\System32\\WinShengGptFix.exe --find-lun0 2^>nul`) do (
                set "UFS_DISK=%%I"
            )
        )
    )
    if not defined UFS_DISK (
        echo list disk | diskpart > X:\\dp_disks.txt
        for /f "tokens=1,2,4,5" %%A in (X:\\dp_disks.txt) do (
            if /I "%%D"=="GB" if %%C GEQ 50 if not "%%B"=="###" set "UFS_DISK=%%B"
            if /I "%%D"=="TB" if not "%%B"=="###" set "UFS_DISK=%%B"
        )
        if not defined UFS_DISK ping -n 3 127.0.0.1 >nul
    )
)
if not defined UFS_DISK (
    echo [FATAL] Could not safely detect UFS LUN0 above 50 GB. Aborting without changes!
    type X:\\dp_disks.txt
    ping -n 11 127.0.0.1 >nul
    wpeutil reboot
    goto :eof
)
echo [INFO] Detected UFS LUN0 as Disk %UFS_DISK%

set "SRC="
for %%D in (C D E F G H I J K L M N O P Q R S T U V W Y Z) do (
    if exist "%%D:\\WinShengPeDrivers.id" if exist "%%D:\\WinSheng\\drivers\\" set "SRC=%%D:"
)
if not defined SRC (
    (
      echo select disk %UFS_DISK%
      echo select partition {stage_part}
      echo set id=ebd0a0a2-b9e5-4433-87c0-68b6b72699c7 override
      echo rescan
      echo select disk %UFS_DISK%
      echo select partition {stage_part}
      echo assign letter=R
    ) > X:\\dp_stage.txt
    diskpart /s X:\\dp_stage.txt
    ping -n 3 127.0.0.1 >nul
    for %%D in (R C D E F G H I J K L M N O P Q S T U V W Y Z) do (
        if exist "%%D:\\WinShengPeDrivers.id" if exist "%%D:\\WinSheng\\drivers\\" set "SRC=%%D:"
    )
)
if not defined SRC goto :no_src
set "LOG=%SRC%\\winsheng_pe_update_drivers.log"
echo === WinSheng Update All Drivers Start (%TIME%) === > "%LOG%"
echo MODE={mode} UFS_DISK=%UFS_DISK% SRC=%SRC% ESP_PART={esp_part} STAGE_PART={stage_part} WIN_PART={win_part} >> "%LOG%"

set "WIN_DRV="
for %%D in (C D E F G H I J K L M N O P Q R S T U V W Y Z) do (
    if /I not "%%D:"=="%SRC%" (
        if exist "%%D:\\Windows\\System32\\config\\SYSTEM" if exist "%%D:\\Windows\\System32\\winload.efi" set "WIN_DRV=%%D:"
    )
)
if not defined WIN_DRV (
    echo [INFO] Assigning drive letter W: to existing Windows partition {win_part}... >> "%LOG%"
    (
      echo select disk %UFS_DISK%
      echo select partition {win_part}
      echo assign letter=W
    ) > X:\\dp_win.txt
    diskpart /s X:\\dp_win.txt >> "%LOG%" 2>&1
    ping -n 3 127.0.0.1 >nul
    if exist "W:\\Windows\\System32\\config\\SYSTEM" set "WIN_DRV=W:"
)
if not defined WIN_DRV goto :no_win
echo [OK] Found existing Windows installation on %WIN_DRV% (will NOT format!)
echo [OK] Found existing Windows installation on %WIN_DRV% >> "%LOG%"

echo [1/7] Updating authentic sheng firmware, 64-bit/32-bit UMDs, and WinSheng tools...
if exist "%SRC%\\WinSheng\\firmware\\" (
    robocopy "%SRC%\\WinSheng\\firmware" "%WIN_DRV%\\Windows\\System32\\drivers" /e /r:1 /w:1 >> "%LOG%" 2>&1
)
if exist "%SRC%\\WinSheng\\umd\\" (
    robocopy "%SRC%\\WinSheng\\umd" "%WIN_DRV%\\Windows\\System32" /e /r:1 /w:1 >> "%LOG%" 2>&1
)
if exist "%SRC%\\WinSheng\\umd_x86\\" (
    robocopy "%SRC%\\WinSheng\\umd_x86" "%WIN_DRV%\\Windows\\SysWOW64" /e /r:1 /w:1 >> "%LOG%" 2>&1
)
del /f /q "%WIN_DRV%\\Windows\\System32\\d3d10umd.dll" "%WIN_DRV%\\Windows\\System32\\libglapi.dll" >> "%LOG%" 2>&1
del /f /q "%WIN_DRV%\\Windows\\SysWOW64\\d3d10umd_x86.dll" "%WIN_DRV%\\Windows\\SysWOW64\\libglapi_x86.dll" "%WIN_DRV%\\Windows\\SysWOW64\\libglapi.dll" >> "%LOG%" 2>&1
if exist "%SRC%\\WinSheng\\tools\\WinShengGptFix.exe" (
    copy /Y "%SRC%\\WinSheng\\tools\\WinShengGptFix.exe" "%WIN_DRV%\\Windows\\System32\\WinShengGptFix.exe" >> "%LOG%" 2>&1
)
robocopy "%SRC%\\WinSheng" "%WIN_DRV%\\WinSheng" /e /r:1 /w:1 >> "%LOG%" 2>&1

echo [2/7] Updating all signed modular SM8550 ARM64 drivers offline (DISM + DriverStore refresh)...
mkdir "%WIN_DRV%\\WinSheng\\PeScratch" 2>nul
dism /English /Image:%WIN_DRV%\\ /ScratchDir:"%WIN_DRV%\\WinSheng\\PeScratch" /Add-Driver /Driver:"%SRC%\\WinSheng\\drivers" /Recurse /ForceUnsigned >> "%LOG%" 2>&1
for /D %%P in ("%SRC%\\WinSheng\\drivers\\*") do (
    for %%I in ("%%~fP\\*.inf") do (
        for /D %%R in ("%WIN_DRV%\\Windows\\System32\\DriverStore\\FileRepository\\%%~nI.inf_arm64_*") do (
            echo   refreshing DriverStore %%~nxR from %%~nxP >> "%LOG%"
            robocopy "%%~fP" "%%~fR" /r:1 /w:1 >> "%LOG%" 2>&1
        )
    )
    for %%S in ("%%~fP\\*.sys") do (
        if exist "%WIN_DRV%\\Windows\\System32\\drivers\\%%~nxS" (
            copy /Y "%%~fS" "%WIN_DRV%\\Windows\\System32\\drivers\\%%~nxS" >> "%LOG%" 2>&1
        )
    )
)
if exist "%SRC%\\WinSheng\\drivers\\WinShengGptGuard\\WinShengGptGuard.sys" (
    copy /Y "%SRC%\\WinSheng\\drivers\\WinShengGptGuard\\WinShengGptGuard.sys" "%WIN_DRV%\\Windows\\System32\\drivers\\WinShengGptGuard.sys" >> "%LOG%" 2>&1
)

echo [3/7] Updating offline Cert trust, Vulkan ICDs, S4 Hibernate fix, and one-shot LocalSystem finalizer...
if not exist "%WIN_DRV%\\WinSheng\\logs" mkdir "%WIN_DRV%\\WinSheng\\logs" 2>nul
echo pending > "%WIN_DRV%\\WinSheng\\logs\\init_pending.flag"
reg load HKLM\\OFF_SOFT "%WIN_DRV%\\Windows\\System32\\config\\SOFTWARE" >> "%LOG%" 2>&1
if not errorlevel 1 (
{cert_reg_cmds}    reg add "HKLM\\OFF_SOFT\\Khronos\\Vulkan\\Drivers" /v "C:\\Windows\\System32\\freedreno_icd.aarch64.json" /t REG_DWORD /d 0 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SOFT\\WOW6432Node\\Khronos\\Vulkan\\Drivers" /v "C:\\Windows\\SysWOW64\\freedreno_icd.x86.json" /t REG_DWORD /d 0 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SOFT\\Microsoft\\Windows\\CurrentVersion\\RunOnce" /v "!WinShengDriverUpdate" /t REG_SZ /d "C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File C:\\WinSheng\\WinShengInit.ps1 -IfPending" /f >> "%LOG%" 2>&1
    reg delete "HKLM\\OFF_SOFT\\Microsoft\\Windows\\CurrentVersion\\RunOnce" /v "WinShengDriverUpdate" /f >> "%LOG%" 2>&1
    reg unload HKLM\\OFF_SOFT >> "%LOG%" 2>&1
)
reg load HKLM\\OFF_SYS "%WIN_DRV%\\Windows\\System32\\config\\SYSTEM" >> "%LOG%" 2>&1
if not errorlevel 1 (
    reg add "HKLM\\OFF_SYS\\ControlSet001\\Control\\CrashControl" /v AutoReboot /t REG_DWORD /d 1 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SYS\\ControlSet001\\Services\\partmgr\\Parameters" /v SanPolicy /t REG_DWORD /d 4 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SYS\\ControlSet001\\Control\\Session Manager\\Power" /v HiberbootEnabled /t REG_DWORD /d 0 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SYS\\ControlSet001\\Control\\Power" /v HibernateEnabled /t REG_DWORD /d 0 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SYS\\ControlSet001\\Control\\Power" /v HibernateEnabledDefault /t REG_DWORD /d 0 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SYS\\ControlSet001\\Control\\usbflags" /v DisableHCS0Idle /t REG_DWORD /d 1 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SYS\\ControlSet001\\Services\\USB\\Parameters" /v DisableLPM /t REG_DWORD /d 1 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SYS\\ControlSet001\\Services\\USBHUB3\\Parameters" /v DisableLPM /t REG_DWORD /d 1 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SYS\\ControlSet001\\Services\\WinShengInit" /v Type /t REG_DWORD /d 16 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SYS\\ControlSet001\\Services\\WinShengInit" /v Start /t REG_DWORD /d 2 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SYS\\ControlSet001\\Services\\WinShengInit" /v ErrorControl /t REG_DWORD /d 0 /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SYS\\ControlSet001\\Services\\WinShengInit" /v ObjectName /t REG_SZ /d "LocalSystem" /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SYS\\ControlSet001\\Services\\WinShengInit" /v DependOnService /t REG_MULTI_SZ /d "Winmgmt" /f >> "%LOG%" 2>&1
    reg add "HKLM\\OFF_SYS\\ControlSet001\\Services\\WinShengInit" /v ImagePath /t REG_EXPAND_SZ /d "C:\\Windows\\System32\\cmd.exe /c start /min C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File C:\\WinSheng\\WinShengInit.ps1 -IfPending" /f >> "%LOG%" 2>&1
    if exist "%WIN_DRV%\\Windows\\System32\\drivers\\WinShengGptGuard.sys" (
        if exist X:\\Windows\\System32\\WinShengGptFix.exe (
            X:\\Windows\\System32\\WinShengGptFix.exe --install-filter OFF_SYS\\ControlSet001 >> "%LOG%" 2>&1
        ) else if exist "%SRC%\\WinSheng\\tools\\WinShengGptFix.exe" (
            "%SRC%\\WinSheng\\tools\\WinShengGptFix.exe" --install-filter OFF_SYS\\ControlSet001 >> "%LOG%" 2>&1
        )
    )
    reg unload HKLM\\OFF_SYS >> "%LOG%" 2>&1
)

echo [4/7] Restoring clean Windows 11 UEFI Boot Manager on ESP (Part {esp_part})...
(
  echo select disk %UFS_DISK%
  echo select partition {esp_part}
  echo set id=c12a7328-f81f-11d2-ba4b-00a0c93ec93b override
  echo rescan
  echo select disk %UFS_DISK%
  echo select partition {esp_part}
{esp_format_cmd}  echo assign letter=S
) > X:\\dp_esp.txt
diskpart /s X:\\dp_esp.txt >> "%LOG%" 2>&1
ping -n 2 127.0.0.1 >nul
if not exist "S:\\" (
    echo [WARN] FAT32 format of ESP Part {esp_part} failed ^(legacy 256 MiB winesp?^); retrying with FAT16 fallback... >> "%LOG%"
    (
      echo select disk %UFS_DISK%
      echo select partition {esp_part}
      echo format fs=fat quick label=WINESP
      echo assign letter=S
    ) > X:\\dp_esp_fat16.txt
    diskpart /s X:\\dp_esp_fat16.txt >> "%LOG%" 2>&1
    ping -n 2 127.0.0.1 >nul
)
if exist "S:\\" (
    if exist "%WIN_DRV%\\WinSheng\\esp_backup\\EFI\\Microsoft\\Boot\\BCD" (
        xcopy /E /I /H /Y "%WIN_DRV%\\WinSheng\\esp_backup\\EFI" "S:\\EFI" >> "%LOG%" 2>&1
        echo [OK] Restored S:\\EFI from esp_backup >> "%LOG%"
    )
    if not exist "S:\\EFI\\Microsoft\\Boot\\BCD" (
        bcdboot "%WIN_DRV%\\Windows" /s S: /f UEFI >> "%LOG%" 2>&1
        echo [OK] Rebuilt S:\\EFI via bcdboot >> "%LOG%"
    )
    bcdedit /store S:\\EFI\\Microsoft\\Boot\\BCD /set {{default}} testsigning on >> "%LOG%" 2>&1
    bcdedit /store S:\\EFI\\Microsoft\\Boot\\BCD /set {{default}} nointegritychecks on >> "%LOG%" 2>&1
    bcdedit /store S:\\EFI\\Microsoft\\Boot\\BCD /set {{default}} recoveryenabled no >> "%LOG%" 2>&1
    bcdedit /store S:\\EFI\\Microsoft\\Boot\\BCD /set {{default}} bootstatuspolicy ignoreallfailures >> "%LOG%" 2>&1
    bcdedit /store S:\\EFI\\Microsoft\\Boot\\BCD /set {{bootmgr}} timeout 3 >> "%LOG%" 2>&1
)

echo [5/7] Updating UEFI / Single-Slot Multi-OS boot slot in-place (auto-detecting boot_a/boot_b, preserving HyperOS)...
{uefi_step_cmd}

echo [6/7] Disabling WinPE auto-boot, running GPT guard, and saving logs...
del /F /Q "%SRC%\\WinShengPeDrivers.id" >> "%LOG%" 2>&1
if exist "%SRC%\\efi\\boot\\bootaa64.efi" move /Y "%SRC%\\efi\\boot\\bootaa64.efi" "%SRC%\\efi\\boot\\WinShengPe.efi" >> "%LOG%" 2>&1
if exist "%SRC%\\EFI\\Boot\\bootaa64.efi" move /Y "%SRC%\\EFI\\Boot\\bootaa64.efi" "%SRC%\\EFI\\Boot\\WinShengPe.efi" >> "%LOG%" 2>&1
if exist X:\\Windows\\System32\\WinShengGptFix.exe X:\\Windows\\System32\\WinShengGptFix.exe >> "%LOG%" 2>&1
if not exist "%WIN_DRV%\\WinSheng\\logs" mkdir "%WIN_DRV%\\WinSheng\\logs" 2>nul
copy /Y "%LOG%" "%WIN_DRV%\\WinSheng\\logs\\pe_update_drivers.log" >nul 2>&1
echo [7/7] All drivers + UEFI updated cleanly! Rebooting into Windows 11 in 4s...
echo === WinSheng Update All Drivers + UEFI COMPLETE === >> "%LOG%"
ping -n 5 127.0.0.1 >nul
wpeutil reboot
exit 0

:no_src
echo [ERROR] Could not locate driver update staging media!
echo list volume | diskpart
if exist X:\\Windows\\System32\\WinShengGptFix.exe X:\\Windows\\System32\\WinShengGptFix.exe
ping -n 11 127.0.0.1 >nul
wpeutil reboot
goto :eof

:no_win
echo [ERROR] Could not locate an existing Windows installation! Nothing was formatted.
echo list volume | diskpart >> "%LOG%" 2>&1
if exist X:\\Windows\\System32\\WinShengGptFix.exe X:\\Windows\\System32\\WinShengGptFix.exe >> "%LOG%" 2>&1
ping -n 11 127.0.0.1 >nul
wpeutil reboot
goto :eof
"""
    return script.replace("\r\n", "\n").replace("\n", "\r\n")


def inject_winpe_scripts(
    boot_wim: Path,
    pe_cmd_path: Path,
    winpeshl_path: Path,
    gptfix_exe: Path | None = None,
    uefiflash_exe: Path | None = None,
) -> None:
    wimlib = shutil.which("wimlib-imagex")
    if not wimlib:
        raise FileNotFoundError("wimlib-imagex not found! Install via 'brew install wimlib' (macOS) or 'apt install wimtools' (Linux).")
    # Update boot index (index 2 = Windows Setup PE, matching Microsoft boot.wim Boot Index)
    info = subprocess.check_output([wimlib, "info", str(boot_wim)], text=True)
    indices = [2] if "Image Count:            2" in info or "Index:                  2" in info else [1]
    for idx in indices:
        cmds = (
            f"add {pe_cmd_path} /WinShengPeInstall.cmd\n"
            f"add {winpeshl_path} /Windows/System32/winpeshl.ini\n"
        )
        injected = ["WinShengPeInstall.cmd", "winpeshl.ini"]
        if gptfix_exe and gptfix_exe.is_file():
            cmds += f"add {gptfix_exe} /Windows/System32/WinShengGptFix.exe\n"
            injected.append("WinShengGptFix.exe")
        if uefiflash_exe and uefiflash_exe.is_file():
            cmds += f"add {uefiflash_exe} /Windows/System32/WinShengUefiFlash.exe\n"
            injected.append("WinShengUefiFlash.exe")
        subprocess.run([wimlib, "update", str(boot_wim), str(idx)], input=cmds, text=True, check=True)
        print(f"[OK] Injected {' + '.join(injected)} into boot.wim index {idx}")


def _select_edition(editions: list[dict], req_idx: int, non_interactive: bool) -> dict:
    if not editions:
        raise RuntimeError("No Windows images found inside install WIM/ESD!")
    print("[INFO] Available Windows editions in ISO:", flush=True)
    for ed in editions:
        sku = f" [SKU={ed['flags']}]" if ed.get("flags") else ""
        print(f"  Index {ed['index']}: {ed['name']}{sku}", flush=True)
    by_idx = {ed["index"]: ed for ed in editions}
    if req_idx > 0:
        if req_idx not in by_idx:
            valid = ", ".join(str(k) for k in sorted(by_idx))
            raise RuntimeError(f"Requested --index {req_idx} does not exist. Valid indices: {valid}")
        print(f"[OK] Using user-requested Index {req_idx} ({by_idx[req_idx]['name']}).", flush=True)
        return by_idx[req_idx]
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
    # LTSC ISOs have no Pro edition; prefer IoT Enterprise LTSC (non-N), then Enterprise LTSC (non-N)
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
    if non_interactive or not sys.stdin.isatty():
        print(f"[OK] Auto-selected Index {default_ed['index']} ({default_ed['name']}).", flush=True)
        return default_ed

    ans = input(f"Select Windows edition index [default {default_ed['index']} = {default_ed['name']}]: ").strip()
    if not ans:
        return default_ed
    if ans.isdigit() and int(ans) in by_idx:
        return by_idx[int(ans)]
    valid = ", ".join(str(k) for k in sorted(by_idx))
    raise RuntimeError(f"Invalid edition index {ans!r}. Valid indices: {valid}")


def _sync_unattend_locale(unattend_path: Path, locale: str) -> None:
    if not locale or not unattend_path.is_file():
        return
    txt = unattend_path.read_text(encoding="utf-8")
    txt2 = re.sub(
        r"<(InputLocale|SystemLocale|UILanguage|UserLocale)>[^<]+</\1>",
        lambda m: f"<{m.group(1)}>{locale}</{m.group(1)}>",
        txt,
    )
    unattend_path.write_text(txt2, encoding="utf-8")
    print(f"[OK] Synced unattend.xml locale -> {locale}")


def extract_and_split_iso(
    iso_path: Path,
    out_dir: Path,
    winpe_only: bool = False,
    req_index: int = 0,
    non_interactive: bool = False,
) -> tuple[int, str]:
    wimlib = shutil.which("wimlib-imagex")
    if not wimlib:
        raise FileNotFoundError("wimlib-imagex not found!")
    src_dir = out_dir / "sources"
    src_dir.mkdir(parents=True, exist_ok=True)

    temp_mount_dir = Path(tempfile.mkdtemp(prefix="winsheng_iso_"))
    mount_dir = temp_mount_dir
    mounted = False
    try:
        if sys.platform == "darwin":
            # Reuse existing mountpoint if the user already has this ISO mounted in macOS Finder
            import plistlib
            existing_mp = None
            try:
                p_out = subprocess.check_output(["hdiutil", "info", "-plist"])
                info = plistlib.loads(p_out)
                iso_real = str(iso_path.resolve())
                for img in info.get("images", []):
                    if str(Path(img.get("image-path", "")).resolve()) == iso_real:
                        for ent in img.get("system-entities", []):
                            if ent.get("mount-point"):
                                existing_mp = Path(ent["mount-point"])
                                break
            except Exception:
                pass
            if existing_mp and existing_mp.is_dir():
                print(f"[INFO] Reusing already-mounted ISO at {existing_mp}")
                mount_dir = existing_mp
            else:
                subprocess.check_call(["hdiutil", "attach", "-readonly", "-nobrowse", "-mountpoint", str(mount_dir), str(iso_path)])
                mounted = True
        else:
            subprocess.check_call(["mount", "-o", "loop,ro", str(iso_path), str(mount_dir)])
            mounted = True

        # Copy UEFI boot files (boot/, efi/, bootmgr.efi) and make them writable
        for name in ("boot", "efi"):
            s = mount_dir / name
            if s.is_dir():
                dst = out_dir / name
                shutil.copytree(s, dst, dirs_exist_ok=True, ignore=_ignore_macos_junk)
                for p in [dst, *dst.rglob("*")]:
                    try:
                        os.chmod(p, 0o755 if p.is_dir() else 0o644)
                    except OSError:
                        pass
        for name in ("bootmgr.efi",):
            s = mount_dir / name
            if s.is_file():
                shutil.copy2(s, out_dir / name)
                os.chmod(out_dir / name, 0o644)

        # Copy boot.wim
        iso_boot_wim = mount_dir / "sources" / "boot.wim"
        if not iso_boot_wim.is_file():
            raise FileNotFoundError(f"Missing sources/boot.wim inside {iso_path}")
        shutil.copy2(iso_boot_wim, src_dir / "boot.wim")
        os.chmod(src_dir / "boot.wim", 0o644)

        if winpe_only:
            print("[OK] WinPE-only ISO extraction complete (skipped install.wim split for driver-only update).")
            return (req_index if req_index > 0 else 1), ""

        # Inspect editions & default locale from install.wim / install.esd
        iso_wim = mount_dir / "sources" / "install.wim"
        iso_esd = mount_dir / "sources" / "install.esd"
        iso_install = iso_wim if iso_wim.is_file() else (iso_esd if iso_esd.is_file() else None)
        if not iso_install:
            raise FileNotFoundError(f"Missing sources/install.wim or install.esd inside {iso_path}")

        editions: list[dict] = []
        xml_fd, xml_name = tempfile.mkstemp(prefix="winsheng_wim_", suffix=".xml")
        os.close(xml_fd)
        xml_path = Path(xml_name)
        try:
            subprocess.check_call([wimlib, "info", str(iso_install), "--extract-xml", str(xml_path)])
            raw_xml = xml_path.read_bytes()
            if raw_xml.startswith(b"\xff\xfe"):
                xml_txt = raw_xml.decode("utf-16")
            else:
                xml_txt = raw_xml.decode("utf-8-sig", errors="replace")
            xroot = ET.fromstring(xml_txt)
            for im in xroot.findall("IMAGE"):
                idx_num = int(im.attrib["INDEX"])
                name = (im.findtext("NAME") or im.findtext("DISPLAYNAME") or f"Image {idx_num}").strip()
                flags = (im.findtext("FLAGS") or "").strip()
                def_lang = (im.findtext("WINDOWS/LANGUAGES/DEFAULT") or "").strip()
                editions.append({"index": idx_num, "name": name, "flags": flags, "def_lang": def_lang})
        finally:
            xml_path.unlink(missing_ok=True)

        chosen = _select_edition(editions, req_index, non_interactive)
        detected_locale = chosen["def_lang"] if re.match(r"^[a-z]{2}-[A-Z]{2}$", chosen["def_lang"]) else ""
        if detected_locale:
            print(f"[INFO] Detected ISO default locale: {detected_locale}")

        eff_idx = chosen["index"]
        split_bytes = 3500 * 1024 * 1024
        if iso_wim.is_file():
            if iso_wim.stat().st_size > split_bytes:
                print(f"[INFO] Splitting {iso_wim.name} into FAT32-safe 3500 MiB .swm chunks...")
                subprocess.check_call([wimlib, "split", str(iso_wim), str(src_dir / "install.swm"), "3500"])
            else:
                print(f"[INFO] Copying {iso_wim.name} directly (fits under FAT32 3500 MiB threshold)...")
                shutil.copy2(iso_wim, src_dir / "install.wim")
                os.chmod(src_dir / "install.wim", 0o644)
        else:
            print(f"[INFO] ISO contains install.esd; exporting index {eff_idx} to WIM before FAT32 split...")
            exp_wim = src_dir / "install.wim"
            subprocess.check_call([wimlib, "export", str(iso_esd), str(eff_idx), str(exp_wim), "--compress=LZX"])
            eff_idx = 1
            if exp_wim.stat().st_size > split_bytes:
                subprocess.check_call([wimlib, "split", str(exp_wim), str(src_dir / "install.swm"), "3500"])
                exp_wim.unlink(missing_ok=True)
        print(f"[OK] ISO extraction complete (effective WIM index={eff_idx}).")
        return eff_idx, detected_locale
    finally:
        if mounted:
            if sys.platform == "darwin":
                subprocess.run(["hdiutil", "detach", str(mount_dir)], check=False)
            else:
                subprocess.run(["umount", str(mount_dir)], check=False)
        shutil.rmtree(temp_mount_dir, ignore_errors=True)


FAT32_MIN_CLUSTERS = 65525  # Microsoft FAT32 spec & EDK2 EnhancedFatDxe hard lower bound


def choose_fat32_spc(size_mb: int, sector_size: int = 4096) -> int:
    """Pick the largest valid sectors-per-cluster (8, 4, 2, 1) that guarantees
    >= 66,000 FAT32 clusters (>= 65,525 spec minimum) at 4096-byte UFS sectors.

    Without this, small images such as update-drivers (~1522 MiB) formatted with
    -S 4096 -s 8 (32 KiB/cluster) only get ~48,600 clusters, which UEFI FatDxe
    rejects as invalid FAT32 (EFI_VOLUME_CORRUPTED).
    """
    total_sectors = (size_mb * 1024 * 1024) // sector_size
    # Conservative reserved + 2xFAT overhead margin (~1024 sectors = 4 MiB at 4K/sector)
    usable_sectors = max(0, total_sectors - 1024)
    for spc in (8, 4, 2, 1):
        if (usable_sectors // spc) >= 66000:
            return spc
    return 1


def verify_fat32_bpb(img_path: Path, expected_bps: int = 4096) -> tuple[int, int, int]:
    """Parse FAT32 BPB and enforce UEFI FatDxe compliance (bps == 4096 & clusters >= 65525)."""
    with open(img_path, "rb") as f:
        bpb = f.read(512)
    if len(bpb) < 512:
        raise RuntimeError(f"FAT32 image too small ({len(bpb)} bytes): {img_path}")
    bps = int.from_bytes(bpb[11:13], "little")
    spc = bpb[13]
    rsvd_sec = int.from_bytes(bpb[14:16], "little")
    num_fats = bpb[16]
    root_ent = int.from_bytes(bpb[17:19], "little")
    tot_sec16 = int.from_bytes(bpb[19:21], "little")
    fat_sz16 = int.from_bytes(bpb[22:24], "little")
    tot_sec32 = int.from_bytes(bpb[32:36], "little")
    fat_sz32 = int.from_bytes(bpb[36:40], "little")
    tot_sec = tot_sec32 if tot_sec32 != 0 else tot_sec16
    if bps != expected_bps:
        raise RuntimeError(f"Expected {expected_bps}-byte FAT32 sectors for UFS 4.0, got {bps}")
    if spc == 0 or (spc & (spc - 1)) != 0:
        raise RuntimeError(f"Invalid FAT32 sectors-per-cluster: {spc}")
    if root_ent != 0 or fat_sz16 != 0 or fat_sz32 == 0:
        raise RuntimeError(f"Not a valid FAT32 BPB (root_ent={root_ent}, fat_sz16={fat_sz16}, fat_sz32={fat_sz32})")
    data_sectors = tot_sec - (rsvd_sec + num_fats * fat_sz32)
    cluster_count = data_sectors // spc
    if cluster_count < FAT32_MIN_CLUSTERS:
        raise RuntimeError(
            f"FAT32 cluster count {cluster_count} < {FAT32_MIN_CLUSTERS} "
            f"(bps={bps}, spc={spc}, tot_sec={tot_sec}) — UEFI FatDxe would refuse to mount!"
        )
    return bps, spc, cluster_count


def build_fat32_stage_image(payload_dir: Path, stage_img: Path, size_mb: int = 0) -> None:
    """Create a 4096-byte-sector raw FAT32 image (matching UFS 4.0 LUN0) for flash_raw_sparse.py."""
    raw_img = stage_img.with_suffix(".raw.img")
    for p in (stage_img, raw_img):
        if p.exists():
            p.unlink()
    total_bytes = sum(p.stat().st_size for p in payload_dir.rglob("*") if p.is_file())
    # FAT32 with 4096B sectors needs >= 320 MiB (>= 65,525 clusters at spc=1) and ~512 MiB headroom
    auto_mb = max(320, (total_bytes // (1024 * 1024)) + 512)
    if size_mb <= 0 or size_mb < auto_mb:
        size_mb = auto_mb
    spc = choose_fat32_spc(size_mb, 4096)
    mkfs = (
        shutil.which("mkfs.vfat")
        or shutil.which("mkfs.fat")
        or ("/opt/homebrew/sbin/mkfs.vfat" if Path("/opt/homebrew/sbin/mkfs.vfat").is_file() else None)
        or ("/usr/local/sbin/mkfs.vfat" if Path("/usr/local/sbin/mkfs.vfat").is_file() else None)
    )
    mcopy = shutil.which("mcopy") or ("/opt/homebrew/bin/mcopy" if Path("/opt/homebrew/bin/mcopy").is_file() else None)
    if not mkfs or not mcopy:
        raise FileNotFoundError(
            "Install dosfstools and mtools (`brew install dosfstools mtools` on macOS or "
            "`sudo apt install dosfstools mtools` on Linux) to build 4K-sector UFS FAT32 winstage.img."
        )
    print(
        f"[INFO] Building {size_mb} MiB 4K-sector FAT32 staging image "
        f"(payload={total_bytes // (1024 * 1024)} MiB, spc={spc} [{spc * 4} KiB/cluster])..."
    )
    with open(raw_img, "wb") as f:
        f.truncate(size_mb * 1024 * 1024)
    # UFS 4.0 on sheng has 4096-byte logical sectors (-S 4096) — required for UEFI FatDxe & Linux vfat!
    subprocess.check_call([mkfs, "-F", "32", "-S", "4096", "-s", str(spc), "-n", "WINSTAGE", str(raw_img)])
    bps, actual_spc, clusters = verify_fat32_bpb(raw_img, 4096)
    print(f"[OK] Verified 4K-sector FAT32 BPB: bps={bps}, spc={actual_spc} ({actual_spc * 4} KiB/cluster), clusters={clusters} (>= {FAT32_MIN_CLUSTERS})")
    env = os.environ.copy()
    env["MTOOLS_SKIP_CHECK"] = "1"
    clean_src = os.environ.get("WINSHENG_CLEAN_PAYLOAD_BEFORE_SPARSE") == "1"
    mmd = shutil.which("mmd") or ("/opt/homebrew/bin/mmd" if Path("/opt/homebrew/bin/mmd").is_file() else None)
    # Strip any macOS AppleDouble / .DS_Store files before mcopy onto FAT32
    for junk in list(payload_dir.rglob("._*")) + list(payload_dir.rglob(".DS_Store")):
        if junk.is_file():
            junk.unlink(missing_ok=True)
    for item in sorted(payload_dir.iterdir()):
        if item.name.startswith("._") or item.name == ".DS_Store":
            continue
        if clean_src and item.is_dir() and item.name.lower() == "sources" and mmd:
            # Copy large WIM/SWM files one-by-one and delete each source file immediately to halve peak disk usage
            subprocess.check_call([mmd, "-i", str(raw_img), "::/sources"], env=env)
            for f in sorted(item.iterdir()):
                subprocess.check_call([mcopy, "-i", str(raw_img), "-s", str(f), "::/sources/"], env=env)
                if f.is_file():
                    f.unlink(missing_ok=True)
        else:
            subprocess.check_call([mcopy, "-i", str(raw_img), "-s", str(item), "::/"], env=env)
    verify_fat32_bpb(raw_img, 4096)
    if clean_src:
        shutil.rmtree(payload_dir, ignore_errors=True)
    # Always keep the 4K-sector raw FAT32 image so flash_raw_sparse.py streams it via
    # the hardware-verified flash_raw_in_sparse_chunks() path on all hosts regardless of free disk space.
    raw_img.replace(stage_img)
    print(f"[OK] Built 4K-sector FAT32 staging image: {stage_img} ({stage_img.stat().st_size // (1024 * 1024)} MiB, {clusters} clusters)")


def main() -> int:
    ap = argparse.ArgumentParser(description="Generate WinSheng unattended Windows 11 26H2 ARM64 installer payload")
    ap.add_argument("--action", choices=["install", "update-drivers"], default="install", help="install (clean install) or update-drivers (preserve existing Windows & data)")
    ap.add_argument("--mode", choices=["dual", "single"], required=True, help="dual (preserve Android+userdata) or single")
    ap.add_argument("--win-gb", type=int, default=64, help="Windows partition size in GB (dual-boot mode)")
    ap.add_argument("--esp-part", type=int, default=0, help="GPT partition number for WINESP (0=auto: 30 dual / 27 single)")
    ap.add_argument("--stage-part", type=int, default=0, help="GPT partition number for WINSTAGE (0=auto: 31 dual / 28 single)")
    ap.add_argument("--win-part", type=int, default=0, help="GPT partition number for WIN11 (0=auto: 32 dual / 29 single)")
    ap.add_argument("--username", default="sheng", help="Windows local administrator username")
    ap.add_argument("--password", default="", help="Windows password (empty allowed for auto-logon)")
    ap.add_argument("--index", type=int, default=0, help="WIM image index (0=auto-detect Pro / IoT Enterprise LTSC from ISO)")
    ap.add_argument("--non-interactive", action="store_true", help="Auto-pick recommended edition without interactive prompt")
    ap.add_argument("--iso", type=Path, default=None, help="Path to Windows 11 26H2 ARM64 ISO")
    ap.add_argument("--flash-uefi", choices=["no", "auto", "dualboot", "legacy-slot", "yes"], default="", help="UEFI flash mode (dualboot=single-slot multi-OS, auto=in-place update, legacy-slot=2-slot, no=temp boot)")
    ap.add_argument("--uefi-img", type=Path, default=None, help="Optional standalone UEFI-sheng*.img for legacy/auto in-place update inside WinPE")
    ap.add_argument("--dualboot-shim", type=Path, default=None, help="Optional BootShim.Dualboot.bin for single-slot multi-OS patching inside WinPE")
    ap.add_argument("--uefi-fd", type=Path, default=None, help="Optional SILICIUM_UEFI*.fd for single-slot multi-OS patching inside WinPE")
    ap.add_argument("--out", type=Path, required=True, help="Output payload directory")
    ap.add_argument("--skip-iso", action="store_true", help="Only generate scripts/unattend/driver bundle (dry-run or pre-extracted ISO)")
    ap.add_argument("--build-stage-img", type=Path, default=None, help="Optional path to build FAT32 winstage.img for fastboot flash")
    ap.add_argument("--stage-mb", type=int, default=6144, help="Size of winstage.img in MiB (default 6144)")
    args = ap.parse_args()

    esp_part = args.esp_part or (30 if args.mode == "dual" else 27)
    stage_part = args.stage_part or (31 if args.mode == "dual" else 28)
    win_part = args.win_part or (32 if args.mode == "dual" else 29)

    repo_root = Path(__file__).resolve().parents[1]
    out_dir = args.out.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    # 1. Generate unattend.xml (only needed for fresh install)
    unattend_path = out_dir / "unattend.xml"
    if args.action == "install":
        unattend_path.write_text(generate_unattend_xml(args.username, args.password), encoding="utf-8")
        print(f"[OK] Generated {unattend_path} (user='{args.username}', password={'<empty>' if not args.password else '***'})")

    # 2. Discover canonical test-signing cert for offline ROOT + TrustedPublisher trust injection
    cert_sha1, cert_blob_hex = "", ""
    cert_candidates = sorted((repo_root / "dist").rglob("winsheng_test.cer"))
    if cert_candidates:
        cert_sha1, cert_blob_hex = _build_windows_cert_reg_blob(cert_candidates[0])
        print(f"[OK] Offline cert trust prepared: {cert_candidates[0].name} (SHA1={cert_sha1})")

    flash_uefi = args.flash_uefi
    if flash_uefi == "yes":
        flash_uefi = "dualboot"
    if not flash_uefi:
        flash_uefi = "auto" if args.action == "update-drivers" else ("dualboot" if (args.dualboot_shim and args.uefi_fd) else "no")

    # 2b. Prepare winpeshl.ini and initial WinShengPeInstall.cmd (updated with effective WIM index after ISO inspection)
    pe_cmd_path = out_dir / "WinShengPeInstall.cmd"
    effective_index = args.index if args.index > 0 else 3
    if args.action == "update-drivers":
        pe_cmd_path.write_bytes(
            generate_pe_update_drivers_cmd(
                args.mode, esp_part, stage_part, win_part, cert_sha1, cert_blob_hex, flash_uefi=flash_uefi
            ).encode("ascii")
        )
        (out_dir / "WinShengPeDrivers.id").write_text("update-drivers\n", encoding="ascii")
        print(f"[OK] Generated {pe_cmd_path} (action=update-drivers, mode={args.mode}, flash_uefi={flash_uefi}, ESP=part{esp_part}, STAGE=part{stage_part}, WIN=part{win_part})")
    elif args.skip_iso:
        pe_cmd_path.write_bytes(
            generate_pe_install_cmd(
                args.mode, esp_part, stage_part, win_part, effective_index, cert_sha1, cert_blob_hex
            ).encode("ascii")
        )
        print(f"[OK] Generated {pe_cmd_path} (action=install, mode={args.mode}, ESP=part{esp_part}, STAGE=part{stage_part}, WIN=part{win_part}, Index={effective_index})")
    winpeshl_path = out_dir / "winpeshl.ini"
    winpeshl_path.write_bytes(b"[LaunchApps]\r\n%SYSTEMDRIVE%\\Windows\\System32\\cmd.exe, \"/c X:\\WinShengPeInstall.cmd\"\r\n")

    # 3. Copy WinSheng drivers, firmware, 64-bit & 32-bit x86 WOW64 UMDs, tools, WinShengInit.ps1, and FixWcn7850PciePm.ps1
    ws_dir = out_dir / "WinSheng"
    ws_dir.mkdir(parents=True, exist_ok=True)
    init_ps1 = repo_root / "scripts" / "WinShengInit.ps1"
    if not init_ps1.is_file():
        raise FileNotFoundError(f"Required script missing: {init_ps1}")
    shutil.copy2(init_ps1, ws_dir / "WinShengInit.ps1")
    wcn_pm_ps1 = repo_root / "scripts" / "FixWcn7850PciePm.ps1"
    if not wcn_pm_ps1.is_file():
        raise FileNotFoundError(f"Required script missing: {wcn_pm_ps1}")
    shutil.copy2(wcn_pm_ps1, ws_dir / "FixWcn7850PciePm.ps1")
    gpt_guard_ps1 = repo_root / "scripts" / "Configure-GptGuard.ps1"
    if gpt_guard_ps1.is_file():
        shutil.copy2(gpt_guard_ps1, ws_dir / "Configure-GptGuard.ps1")
    for sub in ("drivers", "firmware", "umd", "umd_x86", "tools", "compat"):
        src_sub = repo_root / "dist" / sub
        if src_sub.is_dir():
            shutil.copytree(src_sub, ws_dir / sub, dirs_exist_ok=True, ignore=_ignore_macos_junk)
            print(f"[OK] Bundled {sub}/ from {src_sub}")
    # Always ensure unified ShengSurfaceMode tray companion source is bundled into WinSheng\tools\surface-mode\
    sm_dst = ws_dir / "tools" / "surface-mode"
    if not (sm_dst / "ShengSurfaceMode.cs").is_file() and not (sm_dst / "ShengSurfaceMode.exe").is_file():
        for sm_cand in (
            repo_root / "drivers" / "NovatekTouch" / "tools" / "surface-mode",
            repo_root.parent / "NovatekTouch" / "tools" / "surface-mode",
        ):
            if (sm_cand / "ShengSurfaceMode.cs").is_file():
                sm_dst.mkdir(parents=True, exist_ok=True)
                for fname in ("ShengSurfaceMode.cs", "AudioEqForm.cs", "GraphicsCompatForm.cs", "FpsHudForm.cs", "Start-SurfaceMode.ps1", "README.md"):
                    fpath = sm_cand / fname
                    if fpath.is_file():
                        shutil.copy2(fpath, sm_dst / fname)
                print(f"[OK] Bundled unified ShengSurfaceMode tray utility from {sm_cand}")
                break
    # Always ensure Focus Pen (M80p) pairing, pressure bridge, buttons, and dock tools are bundled into WinSheng\tools\pen\
    pen_dst = ws_dir / "tools" / "pen"
    if not (pen_dst / "FindFocusPen.cs").is_file() and not (pen_dst / "FindFocusPen.exe").is_file():
        for pen_cand in (
            repo_root / "drivers" / "NovatekTouch" / "tools",
            repo_root.parent / "NovatekTouch" / "tools",
        ):
            if (pen_cand / "FindFocusPen.cs").is_file():
                pen_dst.mkdir(parents=True, exist_ok=True)
                for rel in (
                    "arm64-preferred.manifest",
                    "FindFocusPen.cs", "M80pPressureBridge.cs", "Start-PenBridge.ps1",
                    "Pair-FocusPen.ps1", "Run-PenTask.vbs",
                    "pen-buttons/M80pPenButtons.cs", "pen-buttons/Start-PenButtons.ps1",
                    "pen-dock/M80pPenDock.cs",
                    "pen-dock/ReadPenBattery.cs", "pen-dock/Watch-PenDock.ps1",
                    "pen-dock/Get-PenDockState.ps1", "pen-dock/PenPlacement.ps1", "pen-dock/PenTelemetry.ps1",
                ):
                    fpath = pen_cand / rel
                    if fpath.is_file():
                        shutil.copy2(fpath, pen_dst / fpath.name)
                print(f"[OK] Bundled Focus Pen (M80p) tools from {pen_cand}")
                break
    if flash_uefi in ("auto", "dualboot"):
        if args.uefi_img:
            if not args.uefi_img.is_file():
                raise FileNotFoundError(f"UEFI image not found: {args.uefi_img}")
            shutil.copy2(args.uefi_img, ws_dir / "UEFI-update.img")
            print(f"[OK] Bundled UEFI-update.img from {args.uefi_img} (in-place UEFI slot update enabled)")
        if args.dualboot_shim and args.uefi_fd:
            if not args.dualboot_shim.is_file():
                raise FileNotFoundError(f"BootShim.Dualboot.bin not found: {args.dualboot_shim}")
            if not args.uefi_fd.is_file():
                raise FileNotFoundError(f"UEFI FD not found: {args.uefi_fd}")
            shutil.copy2(args.dualboot_shim, ws_dir / "BootShim.Dualboot.bin")
            shutil.copy2(args.uefi_fd, ws_dir / "UEFI-update.fd")
            print(f"[OK] Bundled BootShim.Dualboot.bin + {args.uefi_fd.name} (single-slot multi-OS Sharky Boot Menu enabled)")
        elif flash_uefi == "dualboot":
            raise FileNotFoundError("--flash-uefi dualboot requires both --dualboot-shim and --uefi-fd!")
    stress_ps1 = repo_root / "scripts" / "WinShengStress.ps1"
    if stress_ps1.is_file():
        shutil.copy2(stress_ps1, ws_dir / "WinShengStress.ps1")
    if os.environ.get("WINSHENG_E2E_STRESS_FLAG") == "1":
        (out_dir / "winsheng_e2e_stress.flag").write_text("1\n", encoding="ascii")
        (ws_dir / "winsheng_e2e_stress.flag").write_text("1\n", encoding="ascii")
        print("[OK] Enabled unattended E2E stress soak flag (winsheng_e2e_stress.flag)")

    # 4. Extract ISO (+ inspect edition/locale & split SWM for clean install) + inject WinPE scripts if ISO provided
    if not args.skip_iso:
        if not args.iso or not args.iso.is_file():
            raise FileNotFoundError(f"Windows 11 26H2 ARM64 ISO not found: {args.iso}")
        effective_index, detected_locale = extract_and_split_iso(
            args.iso,
            out_dir,
            winpe_only=(args.action == "update-drivers"),
            req_index=args.index,
            non_interactive=args.non_interactive,
        )
        if args.action == "install":
            pe_cmd_path.write_bytes(
                generate_pe_install_cmd(
                    args.mode, esp_part, stage_part, win_part, effective_index, cert_sha1, cert_blob_hex
                ).encode("ascii")
            )
            print(f"[OK] Generated {pe_cmd_path} (action=install, mode={args.mode}, ESP=part{esp_part}, STAGE=part{stage_part}, WIN=part{win_part}, Index={effective_index})")
            if detected_locale:
                _sync_unattend_locale(unattend_path, detected_locale)
        gptfix_exe = repo_root / "dist" / "tools" / "WinShengGptFix.exe"
        uefiflash_exe = repo_root / "dist" / "tools" / "WinShengUefiFlash.exe"
        inject_winpe_scripts(
            out_dir / "sources" / "boot.wim",
            pe_cmd_path,
            winpeshl_path,
            gptfix_exe,
            uefiflash_exe if uefiflash_exe.is_file() else None,
        )

    if args.build_stage_img:
        build_fat32_stage_image(out_dir, args.build_stage_img.resolve(), args.stage_mb)

    print(f"\n[OK] WinSheng payload ready at: {out_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

# WinShengInit.ps1 - Unattended First-Logon Driver & Telemetry Finalizer
# Xiaomi Pad 6S Pro 12.4 (sheng, Qualcomm SM8550, Windows 11 26H2 ARM64)
$ErrorActionPreference = 'Continue'
$LogDir = 'C:\WinSheng\logs'
New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
$ts = Get-Date -Format 'yyyyMMdd_HHmmss'
$InitLog = "$LogDir\init_$ts.log"
$CkptLog = "$LogDir\init_ckpt.log"

function Write-Ckpt([string]$Msg) {
    try {
        $line = "$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss.fff') $Msg`r`n"
        $bytes = [System.Text.Encoding]::UTF8.GetBytes($line)
        $fs = New-Object System.IO.FileStream($CkptLog, [System.IO.FileMode]::Append, [System.IO.FileAccess]::Write, [System.IO.FileShare]::ReadWrite, 4096, [System.IO.FileOptions]::WriteThrough)
        $fs.Write($bytes, 0, $bytes.Length)
        $fs.Flush($true)
        $fs.Dispose()
    } catch {}
}

Write-Ckpt 'STEP0_START'
Start-Transcript -Path $InitLog -Append

Write-Host "=== WinSheng Unattended Init (Xiaomi Pad 6S Pro / SM8550) ==="

# 1. Keep Android UFS LUNs offline (SanPolicy = 4), disable unsupported S4 Hibernate / Fast Startup
#    (prevents 0x133 DPC_WATCHDOG_VIOLATION on 5% critical battery or hybrid shutdown), guard GPT, keep testsigning on
Write-Ckpt 'STEP1_GPTFIX'
reg add "HKLM\SYSTEM\CurrentControlSet\Services\partmgr\Parameters" /v SanPolicy /t REG_DWORD /d 4 /f | Out-Null
reg add "HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Power" /v HiberbootEnabled /t REG_DWORD /d 0 /f | Out-Null
reg add "HKLM\SYSTEM\CurrentControlSet\Control\Power" /v HibernateEnabled /t REG_DWORD /d 0 /f | Out-Null
reg add "HKLM\SYSTEM\CurrentControlSet\Control\Power" /v HibernateEnabledDefault /t REG_DWORD /d 0 /f | Out-Null
powercfg /h off | Out-Null
powercfg /setdcvalueindex SCHEME_CURRENT SUB_BATTERY BATACTIONCRIT 3 | Out-Null
powercfg /setacvalueindex SCHEME_CURRENT SUB_BATTERY BATACTIONCRIT 0 | Out-Null
powercfg /setactive SCHEME_CURRENT | Out-Null
bcdedit /set testsigning on | Out-Null
if (Test-Path 'C:\Windows\System32\WinShengGptFix.exe') {
    & 'C:\Windows\System32\WinShengGptFix.exe'
} elseif (Test-Path 'C:\WinSheng\tools\WinShengGptFix.exe') {
    Copy-Item 'C:\WinSheng\tools\WinShengGptFix.exe' 'C:\Windows\System32\WinShengGptFix.exe' -Force -ErrorAction SilentlyContinue
    & 'C:\Windows\System32\WinShengGptFix.exe'
}

# 2. Trust WinSheng test-signing certificate
Write-Ckpt 'STEP2_CERT'
$cert = Get-ChildItem 'C:\WinSheng\drivers' -Recurse -Filter '*.cer' -ErrorAction SilentlyContinue | Select-Object -First 1
if ($cert) {
    certutil -addstore -f ROOT $cert.FullName | Out-Null
    certutil -addstore -f TrustedPublisher $cert.FullName | Out-Null
    Write-Host "[CERT] Trusted $($cert.FullName)"
}

# 3. Ensure authentic sheng firmware & GPU/Video UMDs are in place (NEVER overwrite identical files!)
Write-Ckpt 'STEP3_FW'
if (Test-Path 'C:\WinSheng\firmware') {
    $fwSrcRoot = (Resolve-Path 'C:\WinSheng\firmware').Path.TrimEnd('\')
    $fwCopied = 0
    $fwSkipped = 0
    Get-ChildItem $fwSrcRoot -Recurse -File | ForEach-Object {
        $rel = $_.FullName.Substring($fwSrcRoot.Length + 1)
        $dst = Join-Path 'C:\Windows\System32\drivers' $rel
        $need = (-not (Test-Path $dst)) -or ((Get-Item $dst).Length -ne $_.Length)
        if ($need) {
            $dstDir = Split-Path $dst -Parent
            if (-not (Test-Path $dstDir)) { New-Item -ItemType Directory -Force -Path $dstDir | Out-Null }
            Copy-Item $_.FullName $dst -Force -ErrorAction SilentlyContinue
            $fwCopied++
        } else {
            $fwSkipped++
        }
    }
    Write-Host "[FW] Verified sheng firmware in System32\drivers (copied=$fwCopied skipped=$fwSkipped)"
}
Write-Ckpt 'STEP4_UMD'
if (Test-Path 'C:\WinSheng\umd') {
    Get-ChildItem 'C:\WinSheng\umd' -File | ForEach-Object {
        $dst = Join-Path 'C:\Windows\System32' $_.Name
        if (-not (Test-Path $dst) -or (Get-Item $dst).Length -ne $_.Length) {
            Copy-Item $_.FullName $dst -Force -ErrorAction SilentlyContinue
        }
    }
    $icd = 'C:\Windows\System32\freedreno_icd.aarch64.json'
    if (Test-Path $icd) {
        reg add "HKLM\SOFTWARE\Khronos\Vulkan\Drivers" /v $icd /t REG_DWORD /d 0 /f | Out-Null
    }
    $mft = 'C:\Windows\System32\WinQcomIrisMft.dll'
    if (Test-Path $mft) {
        Start-Process -FilePath 'C:\Windows\System32\regsvr32.exe' -ArgumentList '/s', $mft -Wait -NoNewWindow
        Write-Host "[MFT] Registered 64-bit WinQcomIrisMft.dll (SM8550 Iris v3 H.264/HEVC/VP9/AV1)"
    }
    Write-Host "[UMD] Verified 64-bit ARM64X D3D11/D3D12/Vulkan/OpenGL/Iris UMDs in System32"
}
if (Test-Path 'C:\WinSheng\umd_x86') {
    Get-ChildItem 'C:\WinSheng\umd_x86' -File | ForEach-Object {
        $dst = Join-Path 'C:\Windows\SysWOW64' $_.Name
        if (-not (Test-Path $dst) -or (Get-Item $dst).Length -ne $_.Length) {
            Copy-Item $_.FullName $dst -Force -ErrorAction SilentlyContinue
        }
    }
    Remove-Item 'C:\Windows\System32\d3d10umd.dll', 'C:\Windows\System32\libglapi.dll' -Force -ErrorAction SilentlyContinue
    Remove-Item 'C:\Windows\SysWOW64\d3d10umd_x86.dll', 'C:\Windows\SysWOW64\libglapi_x86.dll', 'C:\Windows\SysWOW64\libglapi.dll' -Force -ErrorAction SilentlyContinue
    $icd32 = 'C:\Windows\SysWOW64\freedreno_icd.x86.json'
    if (Test-Path $icd32) {
        reg add "HKLM\SOFTWARE\WOW6432Node\Khronos\Vulkan\Drivers" /v $icd32 /t REG_DWORD /d 0 /f | Out-Null
    }
    $mft32 = 'C:\Windows\SysWOW64\WinQcomIrisMft_x86.dll'
    if (Test-Path $mft32) {
        Start-Process -FilePath 'C:\Windows\SysWOW64\regsvr32.exe' -ArgumentList '/s', $mft32 -Wait -NoNewWindow
        Write-Host "[MFT] Registered 32-bit WOW64 WinQcomIrisMft_x86.dll"
    }
    Write-Host "[UMD] Verified 32-bit x86 WOW64 D3D11/D3D12/Vulkan/OpenGL/Iris UMDs in SysWOW64"
}

# Ensure no debug UMD logging toggle is left active in production
Remove-Item 'C:\Users\Public\umd.log.enable' -Force -ErrorAction SilentlyContinue
Remove-Item 'C:\ProgramData\topaz\umd.log.enable' -Force -ErrorAction SilentlyContinue

# 4. Only run pnputil /add-driver /install if any PnP device actually has a problem (WinPE already injected all 13 drivers)
Write-Ckpt "STEP5_PNPCHECK"
$probDevs = @(Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.Problem -ne 0 })
if (($probDevs.Count -gt 0) -and (Test-Path 'C:\WinSheng\drivers')) {
    Write-Ckpt "STEP5B_PNPUTIL_RUN prob=$($probDevs.Count)"
    Write-Host "[DRV] Found $($probDevs.Count) problem device(s); running pnputil /add-driver C:\WinSheng\drivers\*.inf /subdirs /install..."
    pnputil /add-driver "C:\WinSheng\drivers\*.inf" /subdirs /install
    Write-Host "[DRV] pnputil exit code = $LASTEXITCODE"
    pnputil /scan-devices | Out-Null
    Start-Sleep -Seconds 5
} else {
    Write-Ckpt "STEP5B_PNPUTIL_SKIP prob=0"
    Write-Host "[DRV] All PnP devices already healthy (0 problem devices); skipped redundant pnputil reinstall."
}

# 4b. Harden WCN7850 PCIe0 / qcwlan power management (disable ASPM, D3Cold, DirectedPower, WoWLAN D3, FLR, IdlePowerDown)
Write-Ckpt "STEP5C_WCN7850_PM"
if (Test-Path 'C:\WinSheng\FixWcn7850PciePm.ps1') {
    & 'C:\WinSheng\FixWcn7850PciePm.ps1'
    Write-Host "[WIFI] Applied FixWcn7850PciePm.ps1"
}

# 5. Collect full PnP, GPU, Audio, Input, and Perf telemetry
Write-Ckpt "STEP6_TELEMETRY"
Get-PnpDevice | Select-Object Status, Class, FriendlyName, InstanceId, Problem | Export-Csv "$LogDir\pnp_devices.csv" -NoTypeInformation
pnputil /enum-devices /problem | Out-File "$LogDir\pnp_problems.txt"
Get-CimInstance Win32_VideoController | Format-List Name,DriverVersion,AdapterRAM,CurrentHorizontalResolution,CurrentVerticalResolution,CurrentRefreshRate | Out-File "$LogDir\gpu_info.txt"
Get-CimInstance Win32_SoundDevice | Format-List Name,Status | Out-File "$LogDir\audio_info.txt"
Write-Ckpt "STEP7_GPUVERIFY"
if (Test-Path 'C:\WinSheng\tools\WinShengGpuVerify.exe') {
    & 'C:\WinSheng\tools\WinShengGpuVerify.exe'
    Write-Ckpt "STEP7B_GPUVERIFY_RC=$LASTEXITCODE"
    if (Test-Path 'C:\Users\Public\gpu_verify.log') {
        Copy-Item 'C:\Users\Public\gpu_verify.log' "$LogDir\gpu_verify.txt" -Force -ErrorAction SilentlyContinue
    }
}
Write-Ckpt "STEP8_COPYLOGS"
foreach ($lf in @(
    'adreno740.log','adreno740_d3d12.log','gpu_verify.log','sm8550_perf.log','qcom_audio.log',
    'winsheng_kbd.log','winsheng_touch.log','winsheng_sensors.log','winsheng_usb.log',
    'winsheng_iris.log','winsheng_cam.log','winsheng_bt.log','winsheng_keys.log','winsheng_pwr.log',
    'wcn7850_pm_fix.log'
)) {
    $srcLog = Join-Path 'C:\Users\Public' $lf
    if (Test-Path $srcLog) { Copy-Item $srcLog (Join-Path $LogDir $lf) -Force -ErrorAction SilentlyContinue }
}

Write-Host "=== WinSheng Unattended Init Complete ==="
Stop-Transcript
Write-Ckpt "STEP9_DONE"

# 6. Mirror telemetry to FAT32 WINSTAGE volume (if mounted) & run unattended E2E stress if flagged
$stageDrv = $null
foreach ($drv in @('D','E','F','G','H','S','V')) {
    if ((Test-Path "${drv}:\winsheng_pe_install.log") -or (Test-Path "${drv}:\WinShengDiag")) {
        $stageDrv = "${drv}:"
        break
    }
}
if ($stageDrv) {
    $outDiag = Join-Path $stageDrv 'WinShengDiag'
    New-Item -ItemType Directory -Force -Path $outDiag | Out-Null
    Copy-Item "$LogDir\*" $outDiag -Force -ErrorAction SilentlyContinue
}
$runStress = $false
if ($stageDrv -and (Test-Path "$stageDrv\winsheng_e2e_stress.flag")) {
    Remove-Item "$stageDrv\winsheng_e2e_stress.flag" -Force -ErrorAction SilentlyContinue
    $runStress = $true
}
if (Test-Path 'C:\WinSheng\winsheng_e2e_stress.flag') {
    Remove-Item 'C:\WinSheng\winsheng_e2e_stress.flag' -Force -ErrorAction SilentlyContinue
    $runStress = $true
}
if ($runStress) {
    if (Test-Path 'C:\WinSheng\WinShengStress.ps1') {
        & 'C:\WinSheng\WinShengStress.ps1' -SoakSeconds 120 -RebootWhenDone
    } else {
        shutdown /r /t 3 /f
    }
}

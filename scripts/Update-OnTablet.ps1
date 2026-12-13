# Update-OnTablet.ps1 - Direct On-Tablet In-Windows Updater for Xiaomi Pad 6S Pro (sheng, SM8550)
# Updates all signed ARM64 drivers, 64/32-bit UMDs, firmware, WinShengGptGuard, WinSheng tools
# (including ShengSurfaceMode tray helper), WinShengInit settings (USB3/Wi-Fi/SanPolicy=1),
# and optionally UEFI / Dualboot directly on the tablet without a PC, USB cable, or Fastboot.
param(
    [string]$PackageRoot = '',
    [switch]$UpdateUefi,
    [switch]$SkipUefi,
    [ValidateSet('', '8', '12', '16')]
    [string]$Ram = '',
    [switch]$NoReboot,
    [switch]$NonInteractive
)

$ErrorActionPreference = 'Stop'

if ([string]::IsNullOrWhiteSpace($PackageRoot)) {
    $PackageRoot = Split-Path -Parent $PSScriptRoot
}
$PackageRoot = $PackageRoot.TrimEnd('\')

$LogDir = 'C:\WinSheng\logs'
New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
$UpdateLog = Join-Path $LogDir 'update_on_tablet.log'

function Write-Step([string]$Msg) {
    Write-Host ""
    Write-Host "==> $Msg" -ForegroundColor Cyan
}

function Pause-IfInteractive {
    if (-not $NonInteractive) {
        Write-Host ""
        Read-Host "Press Enter to exit" | Out-Null
    }
}

# Ensure Administrator privileges
$curPrincipal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $curPrincipal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Error "Update-OnTablet.ps1 must be run as Administrator (right-click Update-OnTablet.bat -> Run as administrator)."
    Pause-IfInteractive
    exit 1
}

# Pre-flight architecture & package verification
if ($env:PROCESSOR_ARCHITECTURE -ne 'ARM64') {
    Write-Error "Detected architecture '$env:PROCESSOR_ARCHITECTURE'. Update-OnTablet is ONLY for running directly on the ARM64 Xiaomi Pad 6S Pro tablet! On a PC, use installer\install.bat instead."
    Pause-IfInteractive
    exit 1
}

$distDir    = Join-Path $PackageRoot 'dist'
$srcDrivers = Join-Path $distDir 'drivers'
$srcFw      = Join-Path $distDir 'firmware'
$srcUmd     = Join-Path $distDir 'umd'
$srcUmd32   = Join-Path $distDir 'umd_x86'
$srcTools   = Join-Path $distDir 'tools'
$srcCompat  = Join-Path $distDir 'compat'
$srcScripts = Join-Path $PackageRoot 'scripts'

if (-not (Test-Path -LiteralPath $srcDrivers)) {
    Write-Error "Missing '$srcDrivers'. Please extract the full SharkyWoA-sheng release ZIP before running."
    Pause-IfInteractive
    exit 1
}

# Warn if running directly from an unextracted Temp/zip folder or verify hardware ID
$hasShengGpu = $false
try {
    $gpuDev = Get-PnpDevice -InstanceId 'ACPI\QCOM0740\0' -ErrorAction SilentlyContinue
    if ($gpuDev) { $hasShengGpu = $true }
} catch {}
if (-not $hasShengGpu -and -not (Test-Path 'C:\WinSheng')) {
    Write-Warning "ACPI\QCOM0740\0 and C:\WinSheng were not detected. Ensure you are running this on a Xiaomi Pad 6S Pro (sheng)."
    if (-not $NonInteractive) {
        $ans = Read-Host "Continue anyway? [y/N]"
        if ($ans -notmatch '^(y|yes)$') { exit 1 }
    }
}

try { Start-Transcript -Path $UpdateLog -Force | Out-Null } catch {}

$exitCode = 0
$needsReboot = $false
$drvInstalled = 0
$drvUpToDate = 0
$drvReboot = 0
$drvFailed = @()

try {
    Write-Host "========================================================================"
    Write-Host "  SharkyWoA-sheng Direct On-Tablet Updater (Xiaomi Pad 6S Pro / SM8550)"
    Write-Host "========================================================================"
    Write-Host "Package root : $PackageRoot"
    Write-Host "Log file     : $UpdateLog"

    # 1. Detect RAM variant for optional UEFI update
    $detectedRam = '12'
    try {
        $memBytes = (Get-CimInstance Win32_ComputerSystem -ErrorAction Stop).TotalPhysicalMemory
        $memGiB = [math]::Round($memBytes / 1GB, 2)
        if ($memGiB -lt 9.0) { $detectedRam = '8' }
        elseif ($memGiB -gt 13.5) { $detectedRam = '16' }
        else { $detectedRam = '12' }
        Write-Host "Detected RAM : ${memGiB} GiB -> ${detectedRam}GB profile"
    } catch {
        Write-Host "Detected RAM : unavailable (defaulting UEFI profile to ${detectedRam}GB)"
    }
    $ramVariant = if (-not [string]::IsNullOrWhiteSpace($Ram)) { $Ram } else { $detectedRam }

    $doUefi = $false
    if ($UpdateUefi) {
        $doUefi = $true
    } elseif ($SkipUefi -or $NonInteractive) {
        $doUefi = $false
    } else {
        $uefiFlashExe = Join-Path $srcTools 'WinShengUefiFlash.exe'
        if (Test-Path -LiteralPath $uefiFlashExe) {
            Write-Host ""
            $uefiAns = Read-Host "Also update UEFI / Dual-Boot menu for ${ramVariant}GB RAM? [y/N] (default N: drivers & tools only)"
            if ($uefiAns -match '^(y|yes)$') { $doUefi = $true }
        }
    }

    # 2. Trust signing certificates & ensure test signing is enabled BEFORE pnputil
    Write-Step "[1/6] Ensuring Test Signing and trusting WinSheng certificates..."
    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try { & bcdedit /set testsigning on 2>&1 | Out-Null } finally { $ErrorActionPreference = $prevEap }
    $certsTrusted = 0
    $trustedThumbs = @{}
    function Add-TrustedCert([Security.Cryptography.X509Certificates.X509Certificate2]$CertObj, [string]$CerPath, [string]$Label) {
        if ($CertObj -and $trustedThumbs.ContainsKey($CertObj.Thumbprint)) { return $false }
        $okRoot = $false
        $okPub  = $false
        if ($CerPath -and (Test-Path -LiteralPath $CerPath)) {
            $pEap = $ErrorActionPreference
            $ErrorActionPreference = 'Continue'
            try {
                & certutil -addstore -f ROOT $CerPath 2>&1 | Out-Null
                if ($LASTEXITCODE -eq 0) { $okRoot = $true }
                & certutil -addstore -f TrustedPublisher $CerPath 2>&1 | Out-Null
                if ($LASTEXITCODE -eq 0) { $okPub = $true }
            } finally {
                $ErrorActionPreference = $pEap
            }
        }
        if ($CertObj -and (-not $okRoot -or -not $okPub)) {
            foreach ($stName in @([Security.Cryptography.X509Certificates.StoreName]::Root, [Security.Cryptography.X509Certificates.StoreName]::TrustedPublisher)) {
                try {
                    $st = New-Object Security.Cryptography.X509Certificates.X509Store($stName, [Security.Cryptography.X509Certificates.StoreLocation]::LocalMachine)
                    $st.Open([Security.Cryptography.X509Certificates.OpenFlags]::ReadWrite)
                    $st.Add($CertObj)
                    $st.Close()
                } catch {}
            }
        }
        if ($CertObj) {
            $trustedThumbs[$CertObj.Thumbprint] = $true
            Write-Host "[OK] Trusted ${Label}: $($CertObj.Subject) ($($CertObj.Thumbprint))"
        } else {
            Write-Host "[OK] Trusted ${Label}"
        }
        return $true
    }
    $cerFiles = @(Get-ChildItem -LiteralPath $srcDrivers -Recurse -Filter '*.cer' -ErrorAction SilentlyContinue)
    foreach ($cf in $cerFiles) {
        try {
            $x509 = New-Object Security.Cryptography.X509Certificates.X509Certificate2($cf.FullName)
            if (Add-TrustedCert -CertObj $x509 -CerPath $cf.FullName -Label "certificate file $($cf.Name)") { $certsTrusted++ }
        } catch {
            $pEap = $ErrorActionPreference
            $ErrorActionPreference = 'Continue'
            try {
                & certutil -addstore -f ROOT $cf.FullName 2>&1 | Out-Null
                & certutil -addstore -f TrustedPublisher $cf.FullName 2>&1 | Out-Null
            } finally {
                $ErrorActionPreference = $pEap
            }
            Write-Host "[OK] Trusted certificate file: $($cf.Name)"
            $certsTrusted++
        }
    }
    $catFiles = @(Get-ChildItem -LiteralPath $srcDrivers -Recurse -Filter '*.cat' -ErrorAction SilentlyContinue)
    foreach ($catf in $catFiles) {
        try {
            $sig = Get-AuthenticodeSignature -LiteralPath $catf.FullName
            if ($sig -and $sig.SignerCertificate -and ($sig.SignerCertificate.Subject -notmatch 'Microsoft Corporation')) {
                $tp = $sig.SignerCertificate.Thumbprint
                if (-not $trustedThumbs.ContainsKey($tp)) {
                    $tmpCer = Join-Path $env:TEMP ("winsheng_cat_signer_{0}.cer" -f $tp)
                    [IO.File]::WriteAllBytes($tmpCer, $sig.SignerCertificate.Export([Security.Cryptography.X509Certificates.X509ContentType]::Cert))
                    if (Add-TrustedCert -CertObj $sig.SignerCertificate -CerPath $tmpCer -Label "catalog signer ($($catf.Name))") { $certsTrusted++ }
                    Remove-Item -LiteralPath $tmpCer -Force -ErrorAction SilentlyContinue
                }
            }
        } catch {
            Write-Warning "[WARN] Could not inspect catalog signer ($($catf.Name)): $($_.Exception.Message)"
        }
    }
    if ($certsTrusted -eq 0) {
        Write-Warning "[WARN] No certificate trusted from $srcDrivers"
    }

    # 3. Stop running WinSheng helper apps so tool binaries can be replaced cleanly
    Write-Step "[2/6] Staging drivers, firmware, UMDs, tools, and init scripts to C:\WinSheng..."
    foreach ($tName in @('Sheng M80p Surface Mode', 'Sheng M80p Pressure Bridge', 'Sheng M80p Pen Buttons', 'Sheng M80p Pen Dock Notifications')) {
        $tsk = Get-ScheduledTask -TaskName $tName -ErrorAction SilentlyContinue
        if ($tsk -and $tsk.State -eq 'Running') {
            Stop-ScheduledTask -TaskName $tName -ErrorAction SilentlyContinue
        }
    }
    foreach ($pName in @('ShengControlCenter', 'ShengSurfaceMode', 'PresentMon', 'M80pPressureBridge', 'M80pPenButtons', 'M80pPenDock', 'FindFocusPen', 'ReadPenBattery')) {
        Get-Process -Name $pName -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    }
    Get-CimInstance Win32_Process -ErrorAction SilentlyContinue |
        Where-Object {
            ($_.Name -eq 'powershell.exe' -or $_.Name -eq 'wscript.exe') -and
            ($_.CommandLine -match 'Watch-PenDock\.ps1|Start-PenBridge\.ps1|Start-PenButtons\.ps1|Run-PenTask\.vbs')
        } |
        ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
    if (Test-Path -LiteralPath (Join-Path $srcDrivers 'FpcFingerprint\WinShengFpc.inf')) {
        try {
            $wbio = Get-Service -Name 'WbioSrvc' -ErrorAction SilentlyContinue
            if ($wbio -and $wbio.Status -ne 'Stopped') {
                Stop-Service -Name 'WbioSrvc' -Force -ErrorAction SilentlyContinue
                Start-Sleep -Milliseconds 500
            }
            Get-CimInstance Win32_Service -Filter "Name='WbioSrvc'" -ErrorAction SilentlyContinue |
                Where-Object { $_.ProcessId -gt 0 } |
                ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
        } catch {}
    }
    Start-Sleep -Milliseconds 400

    New-Item -ItemType Directory -Force -Path 'C:\WinSheng' | Out-Null
    $stageMap = @(
        @{ Src = $srcDrivers; Dst = 'C:\WinSheng\drivers';  Label = 'drivers' },
        @{ Src = $srcFw;      Dst = 'C:\WinSheng\firmware'; Label = 'firmware' },
        @{ Src = $srcUmd;     Dst = 'C:\WinSheng\umd';      Label = 'umd (ARM64)' },
        @{ Src = $srcUmd32;   Dst = 'C:\WinSheng\umd_x86';  Label = 'umd_x86 (WOW64)' },
        @{ Src = $srcTools;   Dst = 'C:\WinSheng\tools';    Label = 'tools' },
        @{ Src = $srcCompat;  Dst = 'C:\WinSheng\compat';   Label = 'compat (per-game DX packs)' }
    )
    foreach ($m in $stageMap) {
        if (Test-Path -LiteralPath $m.Src) {
            New-Item -ItemType Directory -Force -Path $m.Dst | Out-Null
            & robocopy $m.Src $m.Dst /E /R:3 /W:1 /NFL /NDL /NJH /NJS /NP | Out-Null
            $rc = $LASTEXITCODE
            if ($rc -ge 8) {
                throw "robocopy failed for $($m.Label) (rc=$rc)"
            }
            Write-Host "[OK] Staged $($m.Label) -> $($m.Dst)"
        }
    }
    # Mirror ShengControlCenter publish dir cleanly so removed legacy x64 WebView2 files do not linger across upgrades
    $srcScc = Join-Path $srcTools 'surface-mode-winui3'
    if (Test-Path -LiteralPath $srcScc) {
        & robocopy $srcScc 'C:\WinSheng\tools\surface-mode-winui3' /MIR /R:3 /W:1 /NFL /NDL /NJH /NJS /NP | Out-Null
        if ($LASTEXITCODE -ge 8) {
            throw "robocopy /MIR failed for surface-mode-winui3 (rc=$LASTEXITCODE)"
        }
    }
    foreach ($sf in @('WinShengInit.ps1', 'FixWcn7850PciePm.ps1', 'Configure-GptGuard.ps1', 'WinShengStress.ps1')) {
        $sp = Join-Path $srcScripts $sf
        if (Test-Path -LiteralPath $sp) {
            Copy-Item -LiteralPath $sp -Destination (Join-Path 'C:\WinSheng' $sf) -Force
            Write-Host "[OK] Staged scripts\$sf -> C:\WinSheng\$sf"
        }
    }

    # 4. Install/upgrade all signed drivers via pnputil (Adreno740.inf LAST so a GPU restart never interrupts other drivers)
    Write-Step "[3/6] Installing/upgrading all signed ARM64 drivers via pnputil..."
    $allInfs = @(Get-ChildItem -LiteralPath 'C:\WinSheng\drivers' -Recurse -Filter '*.inf' -File | Sort-Object FullName)
    $gpuInfs = @($allInfs | Where-Object { $_.Name -ieq 'Adreno740.inf' })
    $otherInfs = @($allInfs | Where-Object { $_.Name -ine 'Adreno740.inf' })
    $orderedInfs = @($otherInfs + $gpuInfs)

    foreach ($inf in $orderedInfs) {
        $rel = $inf.FullName.Substring('C:\WinSheng\drivers\'.Length)
        $prevEap = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        try {
            $out = & pnputil /add-driver $inf.FullName /install 2>&1
            $rc = $LASTEXITCODE
        } finally {
            $ErrorActionPreference = $prevEap
        }
        switch ($rc) {
            0    { $drvInstalled++; Write-Host ("[OK]     {0} (installed/updated)" -f $rel) }
            259  { $drvUpToDate++;  Write-Host ("[OK]     {0} (already up to date)" -f $rel) }
            3010 { $drvReboot++; $needsReboot = $true; Write-Host ("[REBOOT] {0} (staged; takes effect after reboot)" -f $rel) -ForegroundColor Yellow }
            default {
                $drvFailed += "$rel (rc=$rc)"
                Write-Warning ("[WARN]   {0} failed rc={1}: {2}" -f $rel, $rc, (($out | Select-Object -First 4) -join ' | '))
            }
        }
    }
    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try { & pnputil /scan-devices 2>&1 | Out-Null } finally { $ErrorActionPreference = $prevEap }
    Write-Host ("[DRV] Summary: installed={0}, upToDate={1}, pendingReboot={2}, failed={3}" -f $drvInstalled, $drvUpToDate, $drvReboot, $drvFailed.Count)

    # 5. Run WinShengInit.ps1 -NoReboot synchronously (GptGuard, Firmware, UMDs, Wi-Fi PM, USB3 PM, SanPolicy=1, Tray Tool)
    Write-Step "[4/6] Running WinShengInit.ps1 (GptGuard, UMDs, Firmware, Wi-Fi/USB3 PM, SanPolicy=1, Tray Helper)..."
    $initPs1 = 'C:\WinSheng\WinShengInit.ps1'
    if (Test-Path -LiteralPath $initPs1) {
        & powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File $initPs1 -NoReboot
        $initRc = $LASTEXITCODE
        Write-Host "[OK] WinShengInit.ps1 finished (rc=$initRc)"
    } else {
        Write-Warning "C:\WinSheng\WinShengInit.ps1 not found; skipped."
    }

    # Check if WinShengInit flagged pending reboot for in-use UMDs/firmware
    $ckptFile = Join-Path $LogDir 'init_checkpoint.txt'
    if (Test-Path -LiteralPath $ckptFile) {
        $lastDone = Get-Content -LiteralPath $ckptFile -ErrorAction SilentlyContinue | Select-String -Pattern 'STEP9_DONE' | Select-Object -Last 1
        if ($lastDone -and ($lastDone.Line -match 'pendingReboot=True')) {
            $needsReboot = $true
        }
    }

    # 6. Optional safe UEFI / Dual-Boot update on tablet (dry-run verified, LUN 4 read-only restored in finally)
    if ($doUefi) {
        Write-Step "[5/6] Updating UEFI / Dual-Boot in-place (${ramVariant}GB profile)..."
        $flashExe = 'C:\WinSheng\tools\WinShengUefiFlash.exe'
        $shimBin  = Join-Path $distDir 'BootShim.Dualboot.bin'
        if ($ramVariant -eq '16') {
            $uefiImg = Join-Path $distDir 'UEFI-sheng-16gb.img'
            $uefiFd  = Join-Path $distDir 'SILICIUM_UEFI_16GB.fd'
        } elseif ($ramVariant -eq '12') {
            $uefiImg = Join-Path $distDir 'UEFI-sheng-12gb.img'
            $uefiFd  = Join-Path $distDir 'SILICIUM_UEFI_12GB.fd'
        } else {
            $uefiImg = Join-Path $distDir 'UEFI-sheng.img'
            $uefiFd  = Join-Path $distDir 'SILICIUM_UEFI.fd'
        }
        foreach ($req in @($flashExe, $shimBin, $uefiImg, $uefiFd)) {
            if (-not (Test-Path -LiteralPath $req)) {
                throw "Missing UEFI file required for ${ramVariant}GB update: $req"
            }
        }
        Write-Host "[UEFI] Running lossless dry-run verification first..."
        $prevEap = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        try {
            $dryOut = & $flashExe --auto $uefiImg $shimBin $uefiFd --dry-run 2>&1
            $dryRc = $LASTEXITCODE
        } finally {
            $ErrorActionPreference = $prevEap
        }
        $dryOut | ForEach-Object { Write-Host "  $_" }
        if ($dryRc -eq 2) {
            Write-Warning "[UEFI] Safely skipped by WinShengUefiFlash (rc=2, no existing UEFI/Dualboot slot found)."
        } elseif ($dryRc -ne 0) {
            throw "UEFI dry-run verification failed (rc=$dryRc); aborted without touching boot partition."
        } else {
            # Parse target PhysicalDriveN from dry-run output so we only unlock IsReadOnly on LUN 4
            $bootDiskNum = $null
            foreach ($line in $dryOut) {
                if ([string]$line -match 'PhysicalDrive(\d+)') {
                    $bootDiskNum = [int]$Matches[1]
                    break
                }
            }
            $wasReadOnly = $false
            if ($null -ne $bootDiskNum) {
                $bd = Get-Disk -Number $bootDiskNum -ErrorAction SilentlyContinue
                if ($bd -and $bd.IsReadOnly) {
                    $wasReadOnly = $true
                    Write-Host "[UEFI] Temporarily clearing IsReadOnly on Disk $bootDiskNum (keeping IsOffline=True)..."
                    Set-Disk -Number $bootDiskNum -IsReadOnly $false
                }
            }
            try {
                $prevEap = $ErrorActionPreference
                $ErrorActionPreference = 'Continue'
                try {
                    $flashOut = & $flashExe --auto $uefiImg $shimBin $uefiFd 2>&1
                    $flashRc = $LASTEXITCODE
                } finally {
                    $ErrorActionPreference = $prevEap
                }
                $flashOut | ForEach-Object { Write-Host "  $_" }
                if ($flashRc -ne 0) {
                    throw "WinShengUefiFlash failed (rc=$flashRc)"
                }
                Write-Host "[OK] UEFI updated and 100% readback-verified!" -ForegroundColor Green
                $needsReboot = $true
            } finally {
                if ($null -ne $bootDiskNum -and $wasReadOnly) {
                    Write-Host "[UEFI] Re-locking Disk $bootDiskNum (IsOffline=True, IsReadOnly=True)..."
                    Set-Disk -Number $bootDiskNum -IsReadOnly $true -ErrorAction SilentlyContinue
                    Set-Disk -Number $bootDiskNum -IsOffline $true -ErrorAction SilentlyContinue
                }
            }
        }
    } else {
        Write-Step "[5/6] Skipping UEFI update (drivers, UMDs, firmware, and tools updated)."
    }

    # 7. Post-update live verification summary
    Write-Step "[6/6] Post-Update Verification Summary..."
    $gpuInfo = Get-CimInstance Win32_VideoController -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($gpuInfo) {
        Write-Host ("  GPU Driver     : {0} v{1}" -f $gpuInfo.Name, $gpuInfo.DriverVersion)
    }
    $probNow = @(Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue | Where-Object {
        ($_.Status -eq 'Error') -or ($null -ne $_.Problem -and ([string]$_.Problem -ne 'CM_PROB_NONE') -and ([string]$_.Problem -ne '0'))
    })
    Write-Host ("  PnP Problems   : {0}" -f $probNow.Count)
    $sanVal = (Get-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Services\partmgr\Parameters' -Name SanPolicy -ErrorAction SilentlyContinue).SanPolicy
    Write-Host ("  USB SanPolicy  : {0} (1 = OnlineAll for Fixed USB3 drives)" -f $sanVal)
    $trayProc = Get-Process -Name ShengControlCenter,ShengSurfaceMode -ErrorAction SilentlyContinue | Select-Object -First 1
    Write-Host ("  Control Center : {0}" -f $(if ($trayProc) { "$($trayProc.ProcessName) Running (PID $($trayProc.Id))" } else { "Registered (starts at next logon)" }))
    $penTaskCnt = @(Get-ScheduledTask -TaskName 'Sheng M80p Pressure Bridge','Sheng M80p Pen Buttons','Sheng M80p Pen Dock Notifications' -ErrorAction SilentlyContinue).Count
    Write-Host ("  Focus Pen Tools: {0}/3 logon tasks registered (Pair via Tray menu or Start Menu)" -f $penTaskCnt)
    $fpcDev = Get-PnpDevice -Class Biometric -ErrorAction SilentlyContinue | Where-Object { $_.HardwareID -contains 'ROOT\SHENG_FPC' } | Select-Object -First 1
    if ($fpcDev) {
        Write-Host ("  Fingerprint    : {0} ({1})" -f $fpcDev.FriendlyName, $fpcDev.Status)
    }
    Write-Host ("  Driver Errors  : {0}" -f $drvFailed.Count)
    Write-Host ("  Reboot Needed  : {0}" -f $(if ($needsReboot) { 'Yes (recommended so updated UMDs/drivers reload cleanly)' } else { 'Optional' }))

    if ($drvFailed.Count -gt 0) {
        Write-Warning ("Some drivers returned non-zero status: " + ($drvFailed -join ', '))
        $exitCode = 2
    } else {
        Write-Host ""
        Write-Host "[SUCCESS] SharkyWoA-sheng on-tablet update completed cleanly!" -ForegroundColor Green
    }
} catch {
    Write-Error "Update failed: $($_.Exception.Message)"
    $exitCode = 1
} finally {
    try { Stop-Transcript | Out-Null } catch {}
}

if ($exitCode -eq 0 -and -not $NoReboot) {
    Write-Host ""
    Write-Host "[REBOOT] Update complete! Rebooting automatically in 5 seconds (Ctrl+C to cancel)..." -ForegroundColor Cyan
    for ($s = 5; $s -ge 1; $s--) {
        Write-Host ("  Rebooting in {0}s..." -f $s)
        Start-Sleep -Seconds 1
    }
    & shutdown.exe /r /t 0 /f /c "SharkyWoA-sheng on-tablet update complete" | Out-Null
    exit 0
}

Pause-IfInteractive
exit $exitCode

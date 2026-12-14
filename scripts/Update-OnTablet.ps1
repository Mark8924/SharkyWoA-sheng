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

# Ensure Administrator privileges (use Write-Host instead of terminating Write-Error so Pause-IfInteractive runs)
$curPrincipal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $curPrincipal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host "[ERROR] Update-OnTablet.ps1 must be run as Administrator (right-click Update-OnTablet.bat -> Run as administrator)." -ForegroundColor Red
    Pause-IfInteractive
    exit 1
}

# Pre-flight architecture & package verification BEFORE creating C:\WinSheng\logs
if ($env:PROCESSOR_ARCHITECTURE -ne 'ARM64') {
    Write-Host "[ERROR] Detected architecture '$env:PROCESSOR_ARCHITECTURE'. Update-OnTablet is ONLY for running directly on the ARM64 Xiaomi Pad 6S Pro tablet! On a PC, use installer\install.bat instead." -ForegroundColor Red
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
    Write-Host "[ERROR] Missing '$srcDrivers'. Please extract the full SharkyWoA-sheng release ZIP before running." -ForegroundColor Red
    Pause-IfInteractive
    exit 1
}

# Verify tablet hardware BEFORE creating C:\WinSheng\logs (otherwise Test-Path 'C:\WinSheng' would always be true!)
$hasShengGpu = $false
try {
    $gpuDev = Get-PnpDevice -InstanceId 'ACPI\QCOM0740\0' -ErrorAction SilentlyContinue
    if ($gpuDev) { $hasShengGpu = $true }
} catch {}
$hadWinShengDir = Test-Path -LiteralPath 'C:\WinSheng'
if (-not $hasShengGpu -and -not $hadWinShengDir) {
    Write-Warning "ACPI\QCOM0740\0 and C:\WinSheng were not detected. Ensure you are running this on a Xiaomi Pad 6S Pro (sheng)."
    if ($NonInteractive) {
        Write-Host "[ERROR] Refusing to run unattended on an unrecognized ARM64 device." -ForegroundColor Red
        exit 1
    }
    $ans = Read-Host "Continue anyway? [y/N]"
    if ($ans -notmatch '^(y|yes)$') { exit 1 }
}

# Machine-wide serialization lock so two updater instances cannot race staging/PnPUtil
$updateMutex = $null
$updateMutexOwned = $false
try {
    $createdNew = $false
    $updateMutex = New-Object System.Threading.Mutex($true, 'Global\WinShengUpdateMutex', [ref]$createdNew)
    $updateMutexOwned = $createdNew
    if (-not $createdNew) {
        if (-not $updateMutex.WaitOne(0)) {
            Write-Host "[ERROR] Another SharkyWoA-sheng updater instance is already running. Wait for it to finish before retrying." -ForegroundColor Red
            Pause-IfInteractive
            exit 1618
        }
        $updateMutexOwned = $true
    }
} catch {}

$LogDir = 'C:\WinSheng\logs'
New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
$UpdateLog = Join-Path $LogDir 'update_on_tablet.log'

try { Start-Transcript -Path $UpdateLog -Force | Out-Null } catch {}

$exitCode = 0
$needsReboot = $false
$drvInstalled = 0
$drvUpToDate = 0
$drvReboot = 0
$drvFailed = @()
$initRc = 0

try {
    Write-Host "========================================================================"
    Write-Host "  SharkyWoA-sheng Direct On-Tablet Updater (Xiaomi Pad 6S Pro / SM8550)"
    Write-Host "========================================================================"
    Write-Host "Package root : $PackageRoot"
    Write-Host "Log file     : $UpdateLog"

    # 1. Detect RAM variant for optional UEFI update
    $detectedRam = ''
    try {
        $memBytes = (Get-CimInstance Win32_ComputerSystem -ErrorAction Stop).TotalPhysicalMemory
        $memGiB = [math]::Round($memBytes / 1GB, 2)
        if ($memGiB -lt 9.0) { $detectedRam = '8' }
        elseif ($memGiB -gt 13.5) { $detectedRam = '16' }
        else { $detectedRam = '12' }
        Write-Host "Detected RAM : ${memGiB} GiB -> ${detectedRam}GB profile"
    } catch {
        Write-Host "Detected RAM : unavailable (must pass -Ram 8|12|16 if updating UEFI)"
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
    try {
        & bcdedit /set testsigning on 2>&1 | Out-Null
        if ($LASTEXITCODE -ne 0) {
            Write-Warning "[WARN] bcdedit /set testsigning on returned rc=$LASTEXITCODE"
        }
    } finally { $ErrorActionPreference = $prevEap }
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
                    if ($stName -eq [Security.Cryptography.X509Certificates.StoreName]::Root) { $okRoot = $true }
                    if ($stName -eq [Security.Cryptography.X509Certificates.StoreName]::TrustedPublisher) { $okPub = $true }
                } catch {}
            }
        }
        if (-not ($okRoot -and $okPub)) {
            Write-Warning "[WARN] Failed trusting ${Label} (ROOT=$okRoot, TrustedPublisher=$okPub)"
            return $false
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
    # Stop parent UI supervisors first so they cannot respawn PresentMon during staging
    foreach ($pName in @('ShengControlCenter', 'ShengSurfaceMode', 'M80pPressureBridge', 'M80pPenButtons', 'M80pPenDock', 'FindFocusPen', 'ReadPenBattery')) {
        Get-Process -Name $pName -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    }
    # Scope PresentMon termination strictly to WinSheng's installed copy (do not kill unrelated user installs)
    Get-CimInstance Win32_Process -Filter "Name='PresentMon.exe'" -ErrorAction SilentlyContinue |
        Where-Object { $_.ExecutablePath -like 'C:\WinSheng\*' } |
        ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
    Get-CimInstance Win32_Process -ErrorAction SilentlyContinue |
        Where-Object {
            ($_.Name -eq 'powershell.exe' -or $_.Name -eq 'wscript.exe') -and
            ($_.CommandLine -match 'Watch-PenDock\.ps1|Start-PenBridge\.ps1|Start-PenButtons\.ps1|Run-PenTask\.vbs')
        } |
        ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
    # Wait up to 3s for helper processes to exit cleanly before robocopy overwrites their directory
    for ($w = 0; $w -lt 15; $w++) {
        $alive = @(Get-Process -Name 'ShengControlCenter','ShengSurfaceMode','M80pPressureBridge','M80pPenButtons','M80pPenDock' -ErrorAction SilentlyContinue)
        if ($alive.Count -eq 0) { break }
        Start-Sleep -Milliseconds 200
    }
    if (Test-Path -LiteralPath (Join-Path $srcDrivers 'FpcFingerprint\WinShengFpc.inf')) {
        try {
            $wbio = Get-Service -Name 'WbioSrvc' -ErrorAction SilentlyContinue
            if ($wbio -and $wbio.Status -ne 'Stopped') {
                Stop-Service -Name 'WbioSrvc' -Force -ErrorAction SilentlyContinue
                for ($sw = 0; $sw -lt 10; $sw++) {
                    Start-Sleep -Milliseconds 200
                    $wbio = Get-Service -Name 'WbioSrvc' -ErrorAction SilentlyContinue
                    if (-not $wbio -or $wbio.Status -eq 'Stopped') { break }
                }
            }
        } catch {}
    }

    New-Item -ItemType Directory -Force -Path 'C:\WinSheng' | Out-Null
    $stageMap = @(
        @{ Src = $srcDrivers; Dst = 'C:\WinSheng\drivers';  Label = 'drivers';                    Mirror = $true  },
        @{ Src = $srcFw;      Dst = 'C:\WinSheng\firmware'; Label = 'firmware';                   Mirror = $false },
        @{ Src = $srcUmd;     Dst = 'C:\WinSheng\umd';      Label = 'umd (ARM64)';                Mirror = $true  },
        @{ Src = $srcUmd32;   Dst = 'C:\WinSheng\umd_x86';  Label = 'umd_x86 (WOW64)';            Mirror = $true  },
        @{ Src = $srcTools;   Dst = 'C:\WinSheng\tools';    Label = 'tools';                      Mirror = $false },
        @{ Src = $srcCompat;  Dst = 'C:\WinSheng\compat';   Label = 'compat (per-game DX packs)'; Mirror = $true  }
    )
    foreach ($m in $stageMap) {
        if (Test-Path -LiteralPath $m.Src) {
            New-Item -ItemType Directory -Force -Path $m.Dst | Out-Null
            $modeFlag = if ($m.Mirror) { '/MIR' } else { '/E' }
            & robocopy $m.Src $m.Dst $modeFlag /R:3 /W:1 /NFL /NDL /NJH /NJS /NP | Out-Null
            $rc = $LASTEXITCODE
            if ($rc -ge 8) {
                throw "robocopy ($modeFlag) failed for $($m.Label) (rc=$rc)"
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
    $initRunId = [Guid]::NewGuid().ToString('N')
    if (Test-Path -LiteralPath $initPs1) {
        $prevEap = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        try {
            & powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File $initPs1 -NoReboot -RunId $initRunId
            $initRc = $LASTEXITCODE
        } finally {
            $ErrorActionPreference = $prevEap
        }
        if ($initRc -eq 0) {
            Write-Host "[OK] WinShengInit.ps1 finished cleanly (rc=0)"
        } else {
            Write-Warning "[WARN] WinShengInit.ps1 exited with rc=$initRc (check C:\WinSheng\logs\init_*.log)"
        }
    } else {
        $initRc = 1
        Write-Warning "C:\WinSheng\WinShengInit.ps1 not found; cannot finalize update."
    }

    # Read structured result from WinShengInit (with fallback to init_ckpt.log)
    $resJsonFile = Join-Path $LogDir 'init_last_result.json'
    if (Test-Path -LiteralPath $resJsonFile) {
        try {
            $initRes = Get-Content -LiteralPath $resJsonFile -Raw -ErrorAction Stop | ConvertFrom-Json
            if ($initRes.RunId -eq $initRunId) {
                if ($initRes.PendingReboot) { $needsReboot = $true }
                if ($initRc -eq 0 -and [int]$initRes.ExitCode -ne 0) { $initRc = [int]$initRes.ExitCode }
            }
        } catch {}
    } else {
        $ckptFile = Join-Path $LogDir 'init_ckpt.log'
        if (Test-Path -LiteralPath $ckptFile) {
            $lastDone = Get-Content -LiteralPath $ckptFile -ErrorAction SilentlyContinue | Select-String -Pattern 'STEP9_DONE' | Select-Object -Last 1
            if ($lastDone -and ($lastDone.Line -match 'pendingReboot=True')) {
                $needsReboot = $true
            }
        }
    }

    # 6. Optional safe UEFI / Dual-Boot update on tablet (refuse if mandatory driver/init stages failed or RAM unknown)
    if ($doUefi) {
        if ($drvFailed.Count -gt 0 -or $initRc -ne 0) {
            Write-Warning "[UEFI] Skipping UEFI update because driver/init stages reported errors (drvFailed=$($drvFailed.Count), initRc=$initRc)."
        } elseif ([string]::IsNullOrWhiteSpace($ramVariant)) {
            throw "Cannot safely update UEFI: RAM size could not be detected. Re-run with -Ram 8, -Ram 12, or -Ram 16."
        } else {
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
            if ($null -eq $bootDiskNum) {
                throw "UEFI dry-run did not report a target PhysicalDrive number; aborted for safety."
            }
            $wasReadOnly = $false
            $wasOffline = $false
            try {
                $bd = Get-Disk -Number $bootDiskNum -ErrorAction Stop
                $wasReadOnly = [bool]$bd.IsReadOnly
                $wasOffline  = [bool]$bd.IsOffline
                if ($wasReadOnly) {
                    Write-Host "[UEFI] Temporarily clearing IsReadOnly on Disk $bootDiskNum (keeping IsOffline=$wasOffline)..."
                    Set-Disk -Number $bootDiskNum -IsReadOnly $false -ErrorAction Stop
                }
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
                if ($wasReadOnly) {
                    Write-Host "[UEFI] Re-locking Disk $bootDiskNum (IsOffline=True, IsReadOnly=True)..."
                    Set-Disk -Number $bootDiskNum -IsReadOnly $true -ErrorAction SilentlyContinue
                    if ($wasOffline) {
                        Set-Disk -Number $bootDiskNum -IsOffline $true -ErrorAction SilentlyContinue
                    }
                }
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
    $noAutoVal = (Get-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Services\mountmgr' -Name NoAutoMount -ErrorAction SilentlyContinue).NoAutoMount
    Write-Host ("  USB SanPolicy  : {0} (1 = OnlineAll for Fixed USB3 drives; NoAutoMount={1})" -f $sanVal, $(if ($null -eq $noAutoVal) { '0 (default)' } else { $noAutoVal }))
    $trayProc = Get-Process -Name ShengControlCenter,ShengSurfaceMode -ErrorAction SilentlyContinue | Select-Object -First 1
    Write-Host ("  Control Center : {0}" -f $(if ($trayProc) { "$($trayProc.ProcessName) Running (PID $($trayProc.Id))" } else { "Registered (starts at next logon)" }))
    $penTaskCnt = @(Get-ScheduledTask -TaskName 'Sheng M80p Pressure Bridge','Sheng M80p Pen Buttons','Sheng M80p Pen Dock Notifications' -ErrorAction SilentlyContinue).Count
    Write-Host ("  Focus Pen Tools: {0}/3 logon tasks registered (Pair via Tray menu or Start Menu)" -f $penTaskCnt)
    $fpcDev = Get-PnpDevice -Class Biometric -ErrorAction SilentlyContinue | Where-Object { $_.HardwareID -contains 'ROOT\SHENG_FPC' } | Select-Object -First 1
    if ($fpcDev) {
        Write-Host ("  Fingerprint    : {0} ({1})" -f $fpcDev.FriendlyName, $fpcDev.Status)
    }
    Write-Host ("  Driver Errors  : {0}" -f $drvFailed.Count)
    Write-Host ("  Init Status    : {0}" -f $(if ($initRc -eq 0) { 'OK (rc=0)' } else { "FAILED (rc=$initRc)" }))
    Write-Host ("  Reboot Needed  : {0}" -f $(if ($needsReboot) { 'Yes (recommended so updated UMDs/drivers reload cleanly)' } else { 'Optional' }))

    if ($drvFailed.Count -gt 0 -or $initRc -ne 0) {
        if ($drvFailed.Count -gt 0) {
            Write-Warning ("Some drivers returned non-zero status: " + ($drvFailed -join ', '))
        }
        if ($initRc -ne 0) {
            Write-Warning ("WinShengInit.ps1 reported rc=$initRc; automatic reboot suppressed so you can inspect C:\WinSheng\logs.")
        }
        $exitCode = 2
    } else {
        Write-Host ""
        Write-Host "[SUCCESS] SharkyWoA-sheng on-tablet update completed cleanly!" -ForegroundColor Green
    }
} catch {
    Write-Host "[ERROR] Update failed: $($_.Exception.Message)" -ForegroundColor Red
    $exitCode = 1
} finally {
    try { Stop-Transcript | Out-Null } catch {}
    if ($updateMutexOwned -and $updateMutex) {
        try { $updateMutex.ReleaseMutex() } catch {}
    }
    if ($updateMutex) {
        try { $updateMutex.Dispose() } catch {}
    }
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

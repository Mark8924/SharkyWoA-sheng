# Configure-GptGuard.ps1 - Install, verify, or rollback WinShengGptGuard Disk Class Upper Filter
# Xiaomi Pad 6S Pro 12.4 (sheng, Qualcomm SM8550, Windows 11 26H2 ARM64)
#
# Stack ordering requirement:
#   Windows loads DiskDrive UpperFilters bottom-up. WinShengGptGuard MUST appear
#   strictly BEFORE partmgr (e.g. ["WinShengGptGuard", "partmgr"]) so it sits
#   ABOVE disk.sys and BELOW partmgr.sys to intercept partmgr.sys's IRP_MJ_WRITE.
#
# WinPE / Offline Emergency Rollback (if ever needed for 0x7B):
#   reg load HKLM\OFF_SYS W:\Windows\System32\config\SYSTEM
#   X:\Windows\System32\WinShengGptFix.exe --uninstall-filter OFF_SYS\ControlSet001
#   (or: reg add "HKLM\OFF_SYS\ControlSet001\Control\Class\{4d36e967-e325-11ce-bfc1-08002be10318}" /v UpperFilters /t REG_MULTI_SZ /d "partmgr" /f)
#   reg unload HKLM\OFF_SYS

param(
    [switch]$Install,
    [switch]$Uninstall,
    [switch]$Status,
    [switch]$RemoveService,
    [string]$DriverSource = 'C:\WinSheng\drivers\WinShengGptGuard\WinShengGptGuard.sys',
    [string]$TargetWindowsDir = 'C:\Windows',
    [string]$OfflineSystemHive = ''
)

$ErrorActionPreference = 'Stop'

$DiskClassGuid = '{4d36e967-e325-11ce-bfc1-08002be10318}'
$FilterName    = 'WinShengGptGuard'

if ($Install -and $Uninstall) {
    throw "Cannot specify both -Install and -Uninstall in the same invocation."
}
if (-not ($Install -or $Uninstall -or $Status)) {
    $Status = $true
}

if (-not ('WinSheng.NativeFileOps' -as [type])) {
    Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
namespace WinSheng {
    public static class NativeFileOps {
        public const uint MOVEFILE_REPLACE_EXISTING   = 0x00000001u;
        public const uint MOVEFILE_DELAY_UNTIL_REBOOT = 0x00000004u;
        [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
        public static extern bool MoveFileExW(string lpExistingFileName, string lpNewFileName, uint dwFlags);
    }
}
"@
}

function Grant-AdminFileAccess([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return }
    # Use locale-independent well-known SIDs: *S-1-5-32-544 (Administrators), *S-1-5-18 (SYSTEM)
    & takeown.exe /f $Path /a 2>&1 | Out-Null
    & icacls.exe $Path /grant '*S-1-5-32-544:F' '*S-1-5-18:F' 2>&1 | Out-Null
}

function Install-ProtectedFile {
    param(
        [Parameter(Mandatory = $true)][string]$Source,
        [Parameter(Mandatory = $true)][string]$Destination
    )
    $srcHash = (Get-FileHash -LiteralPath $Source -Algorithm SHA256).Hash
    if (Test-Path -LiteralPath $Destination) {
        try {
            $dstHash = (Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash
            if ($dstHash -eq $srcHash) {
                return [pscustomobject]@{ Status = 'UpToDate'; Hash = $srcHash; Error = $null }
            }
        } catch {}
    } else {
        $dstDir = Split-Path -Path $Destination -Parent
        if ($dstDir -and -not (Test-Path -LiteralPath $dstDir)) {
            New-Item -ItemType Directory -Force -Path $dstDir | Out-Null
        }
    }

    # Attempt 1: direct copy
    try {
        Copy-Item -LiteralPath $Source -Destination $Destination -Force -ErrorAction Stop
        if ((Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash -eq $srcHash) {
            return [pscustomobject]@{ Status = 'Copied'; Hash = $srcHash; Error = $null }
        }
    } catch {}

    # Attempt 2: take ownership from TrustedInstaller + grant Administrators/SYSTEM Full Control, then retry copy
    Grant-AdminFileAccess $Destination
    try {
        Copy-Item -LiteralPath $Source -Destination $Destination -Force -ErrorAction Stop
        if ((Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash -eq $srcHash) {
            return [pscustomobject]@{ Status = 'CopiedAfterAcl'; Hash = $srcHash; Error = $null }
        }
    } catch {}

    # Attempt 3: atomic same-directory rename of in-use binary + copy new file + schedule old file delete on reboot
    $oldTmp = "${Destination}.winsheng_old.$PID"
    try {
        if (Test-Path -LiteralPath $oldTmp) {
            Grant-AdminFileAccess $oldTmp
            Remove-Item -LiteralPath $oldTmp -Force -ErrorAction SilentlyContinue
        }
        [System.IO.File]::Move($Destination, $oldTmp)
        try {
            Copy-Item -LiteralPath $Source -Destination $Destination -Force -ErrorAction Stop
        } catch {
            # Roll back rename if copy failed
            if (-not (Test-Path -LiteralPath $Destination) -and (Test-Path -LiteralPath $oldTmp)) {
                [System.IO.File]::Move($oldTmp, $Destination)
            }
            throw
        }
        [WinSheng.NativeFileOps]::MoveFileExW($oldTmp, $null, [WinSheng.NativeFileOps]::MOVEFILE_DELAY_UNTIL_REBOOT) | Out-Null
        if ((Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash -eq $srcHash) {
            return [pscustomobject]@{ Status = 'ReplacedViaRename'; Hash = $srcHash; Error = $null }
        }
    } catch {}

    # Attempt 4: stage sibling copy and schedule PendingFileRenameOperations replacement on next reboot
    $newTmp = "${Destination}.winsheng_new"
    try {
        Copy-Item -LiteralPath $Source -Destination $newTmp -Force -ErrorAction Stop
        $flags = [WinSheng.NativeFileOps]::MOVEFILE_REPLACE_EXISTING -bor [WinSheng.NativeFileOps]::MOVEFILE_DELAY_UNTIL_REBOOT
        if ([WinSheng.NativeFileOps]::MoveFileExW($newTmp, $Destination, $flags)) {
            return [pscustomobject]@{ Status = 'ScheduledOnReboot'; Hash = $srcHash; Error = $null }
        }
        $lastErr = [System.Runtime.InteropServices.Marshal]::GetLastWin32Error()
        return [pscustomobject]@{ Status = 'Failed'; Hash = $srcHash; Error = "MoveFileExW failed (win32=$lastErr)" }
    } catch {
        return [pscustomobject]@{ Status = 'Failed'; Hash = $srcHash; Error = $_.Exception.Message }
    }
}

function Update-UpperFiltersList {
    param(
        [string[]]$Existing,
        [bool]$RemoveOnly
    )
    $clean = [System.Collections.Generic.List[string]]::new()
    $hasPartmgr = $false
    foreach ($item in $Existing) {
        if ([string]::IsNullOrWhiteSpace($item)) { continue }
        if ($item -ieq $FilterName) { continue }
        if ($item -ieq 'partmgr') { $hasPartmgr = $true }
        $clean.Add($item)
    }

    $result = [System.Collections.Generic.List[string]]::new()
    if (-not $RemoveOnly -and -not $hasPartmgr) {
        $result.Add($FilterName)
        $result.Add('partmgr')
    }
    $inserted = (-not $RemoveOnly -and -not $hasPartmgr)
    foreach ($item in $clean) {
        if (-not $RemoveOnly -and -not $inserted -and ($item -ieq 'partmgr')) {
            $result.Add($FilterName)
            $inserted = $true
        }
        $result.Add($item)
    }
    return ,([string[]]$result.ToArray())
}

function Read-UpperFiltersList {
    param([string]$ClassKeyPath)
    $keyItem = Get-Item -LiteralPath $ClassKeyPath -ErrorAction Stop
    $val = $keyItem.GetValue('UpperFilters', $null)
    if ($null -eq $val) {
        return ,@()
    }
    return ,([string[]]@($val))
}

$hiveLoaded = $false
$regRoot = 'HKLM:\SYSTEM\CurrentControlSet'
if (-not [string]::IsNullOrWhiteSpace($OfflineSystemHive)) {
    if (-not (Test-Path $OfflineSystemHive)) {
        throw "Offline SYSTEM hive not found: $OfflineSystemHive"
    }
    & reg.exe load HKLM\OFF_GPTG $OfflineSystemHive | Out-Null
    if ($LASTEXITCODE -ne 0) {
        throw "reg load HKLM\OFF_GPTG failed (exit=$LASTEXITCODE)"
    }
    $hiveLoaded = $true
    $defaultCs = 1
    try {
        $sel = Get-ItemProperty -Path 'HKLM:\OFF_GPTG\Select' -Name 'Default' -ErrorAction SilentlyContinue
        if ($sel -and $sel.Default -ge 1) { $defaultCs = [int]$sel.Default }
    } catch {}
    $regRoot = ('HKLM:\OFF_GPTG\ControlSet{0:D3}' -f $defaultCs)
}

try {
    $svcKey = "$regRoot\Services\$FilterName"
    $clsKey = "$regRoot\Control\Class\$DiskClassGuid"

    if ($Install) {
        if (-not (Test-Path $DriverSource)) {
            throw "WinShengGptGuard.sys not found at $DriverSource"
        }
        $dstSys = Join-Path $TargetWindowsDir "System32\drivers\$FilterName.sys"
        $hadExistingSys = Test-Path -LiteralPath $dstSys
        $copyRes = Install-ProtectedFile -Source $DriverSource -Destination $dstSys
        switch ($copyRes.Status) {
            'UpToDate'          { Write-Host "[OK] $dstSys already up to date (SHA256=$($copyRes.Hash)); skipped copy" }
            'Copied'            { Write-Host "[OK] Copied $DriverSource -> $dstSys" }
            'CopiedAfterAcl'    { Write-Host "[OK] Copied $DriverSource -> $dstSys (after granting Admin ACL)" }
            'ReplacedViaRename' { Write-Host "[OK] Replaced in-use $dstSys via atomic rename (reboot recommended)" }
            'ScheduledOnReboot' {
                if (-not $hadExistingSys) {
                    throw "Refusing to activate boot-start filter ${FilterName}: $dstSys does not yet exist on disk (only PendingFileRenameOperations was scheduled)."
                }
                Write-Host "[OK] Preserved existing boot-start $dstSys and scheduled upgrade on next reboot (PendingFileRenameOperations)"
            }
            default             { throw "Failed installing $dstSys from ${DriverSource}: $($copyRes.Error)" }
        }

        if (-not (Test-Path -LiteralPath $svcKey)) {
            New-Item -Path $svcKey -ErrorAction Stop | Out-Null
        }
        Set-ItemProperty -Path $svcKey -Name 'Type'         -Type DWord        -Value 1
        Set-ItemProperty -Path $svcKey -Name 'Start'        -Type DWord        -Value 0
        Set-ItemProperty -Path $svcKey -Name 'ErrorControl' -Type DWord        -Value 1
        Set-ItemProperty -Path $svcKey -Name 'Group'        -Type String       -Value 'Filter'
        Set-ItemProperty -Path $svcKey -Name 'ImagePath'    -Type ExpandString -Value "System32\drivers\$FilterName.sys"
        Set-ItemProperty -Path $svcKey -Name 'DisplayName'  -Type String       -Value 'WinSheng UFS GPT Guard Disk Class Upper Filter'
        Write-Host "[OK] Configured boot-start service $svcKey (Start=0, Type=1, ErrorControl=1)"

        $existing = Read-UpperFiltersList -ClassKeyPath $clsKey
        $updated = Update-UpperFiltersList -Existing $existing -RemoveOnly $false
        Set-ItemProperty -Path $clsKey -Name 'UpperFilters' -Type MultiString -Value ([string[]]$updated)
        Write-Host "[OK] UpperFilters updated: [$($existing -join ', ')] -> [$($updated -join ', ')]"
    }

    if ($Uninstall) {
        $existing = Read-UpperFiltersList -ClassKeyPath $clsKey
        $updated = Update-UpperFiltersList -Existing $existing -RemoveOnly $true
        Set-ItemProperty -Path $clsKey -Name 'UpperFilters' -Type MultiString -Value ([string[]]$updated)
        Write-Host "[OK] Removed $FilterName from UpperFilters: [$($existing -join ', ')] -> [$($updated -join ', ')]"

        if ($RemoveService -and (Test-Path $svcKey)) {
            Remove-Item -Path $svcKey -Recurse -Force
            Write-Host "[OK] Removed service key $svcKey"
        }
    }

    if ($Status) {
        $cur = Read-UpperFiltersList -ClassKeyPath $clsKey
        Write-Host "DiskDrive UpperFilters: [$($cur -join ', ')]"
        $idxG = [Array]::FindIndex($cur, [Predicate[string]]{ param($x) $x -ieq $FilterName })
        $idxP = [Array]::FindIndex($cur, [Predicate[string]]{ param($x) $x -ieq 'partmgr' })
        if ($idxG -ge 0 -and $idxP -ge 0 -and $idxG -lt $idxP) {
            Write-Host "[OK] Stack order valid: $FilterName (index $idxG) is strictly BEFORE partmgr (index $idxP) -> sits below partmgr.sys and above disk.sys"
        } elseif ($idxG -ge 0 -and $idxP -lt 0) {
            Write-Warning "[WARN] partmgr is missing from DiskDrive UpperFilters: [$($cur -join ', ')]!"
        } elseif ($idxG -ge 0) {
            Write-Warning "[WARN] INVALID stack order: $FilterName (index $idxG) is AFTER partmgr (index $idxP)!"
        } else {
            Write-Host "[INFO] $FilterName is NOT currently in UpperFilters."
        }

        if (Test-Path $svcKey) {
            $svc = Get-ItemProperty -Path $svcKey
            Write-Host "Service: Start=$($svc.Start) Type=$($svc.Type) ErrorControl=$($svc.ErrorControl) ImagePath=$($svc.ImagePath)"
        } else {
            Write-Host "Service: not registered"
        }

        if ([string]::IsNullOrWhiteSpace($OfflineSystemHive)) {
            $gptFix = if (Test-Path 'C:\Windows\System32\WinShengGptFix.exe') { 'C:\Windows\System32\WinShengGptFix.exe' } else { 'C:\WinSheng\tools\WinShengGptFix.exe' }
            if (Test-Path $gptFix) {
                & $gptFix --guard-status
            }
        }
    }
} finally {
    if ($hiveLoaded) {
        [GC]::Collect()
        [GC]::WaitForPendingFinalizers()
        & reg.exe unload HKLM\OFF_GPTG | Out-Null
    }
}

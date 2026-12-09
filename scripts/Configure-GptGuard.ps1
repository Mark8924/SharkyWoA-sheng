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

if (-not ($Install -or $Uninstall -or $Status)) {
    $Status = $true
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
    }
    $inserted = (-not $RemoveOnly -and -not $hasPartmgr)
    foreach ($item in $clean) {
        if (-not $RemoveOnly -and -not $inserted -and ($item -ieq 'partmgr')) {
            $result.Add($FilterName)
            $inserted = $true
        }
        $result.Add($item)
    }
    return [string[]]$result.ToArray()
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
    $regRoot = 'HKLM:\OFF_GPTG\ControlSet001'
}

try {
    $svcKey = "$regRoot\Services\$FilterName"
    $clsKey = "$regRoot\Control\Class\$DiskClassGuid"

    if ($Install) {
        if (-not (Test-Path $DriverSource)) {
            throw "WinShengGptGuard.sys not found at $DriverSource"
        }
        $dstSys = Join-Path $TargetWindowsDir "System32\drivers\$FilterName.sys"
        Copy-Item -Path $DriverSource -Destination $dstSys -Force
        Write-Host "[OK] Copied $DriverSource -> $dstSys"

        New-Item -Path $svcKey -Force | Out-Null
        Set-ItemProperty -Path $svcKey -Name 'Type'         -Type DWord        -Value 1
        Set-ItemProperty -Path $svcKey -Name 'Start'        -Type DWord        -Value 0
        Set-ItemProperty -Path $svcKey -Name 'ErrorControl' -Type DWord        -Value 1
        Set-ItemProperty -Path $svcKey -Name 'Group'        -Type String       -Value 'Filter'
        Set-ItemProperty -Path $svcKey -Name 'ImagePath'    -Type ExpandString -Value "System32\drivers\$FilterName.sys"
        Set-ItemProperty -Path $svcKey -Name 'DisplayName'  -Type String       -Value 'WinSheng UFS GPT Guard Disk Class Upper Filter'
        Write-Host "[OK] Configured boot-start service $svcKey (Start=0, Type=1, ErrorControl=1)"

        $existing = @()
        try {
            $val = (Get-ItemProperty -Path $clsKey -Name 'UpperFilters' -ErrorAction Stop).UpperFilters
            if ($null -ne $val) { $existing = @($val) }
        } catch {}

        $updated = Update-UpperFiltersList -Existing $existing -RemoveOnly $false
        Set-ItemProperty -Path $clsKey -Name 'UpperFilters' -Type MultiString -Value $updated
        Write-Host "[OK] UpperFilters updated: [$($existing -join ', ')] -> [$($updated -join ', ')]"
    }

    if ($Uninstall) {
        $existing = @()
        try {
            $val = (Get-ItemProperty -Path $clsKey -Name 'UpperFilters' -ErrorAction Stop).UpperFilters
            if ($null -ne $val) { $existing = @($val) }
        } catch {}

        $updated = Update-UpperFiltersList -Existing $existing -RemoveOnly $true
        Set-ItemProperty -Path $clsKey -Name 'UpperFilters' -Type MultiString -Value $updated
        Write-Host "[OK] Removed $FilterName from UpperFilters: [$($existing -join ', ')] -> [$($updated -join ', ')]"

        if ($RemoveService -and (Test-Path $svcKey)) {
            Remove-Item -Path $svcKey -Recurse -Force
            Write-Host "[OK] Removed service key $svcKey"
        }
    }

    if ($Status) {
        $cur = @()
        try {
            $val = (Get-ItemProperty -Path $clsKey -Name 'UpperFilters' -ErrorAction Stop).UpperFilters
            if ($null -ne $val) { $cur = @($val) }
        } catch {}
        Write-Host "DiskDrive UpperFilters: [$($cur -join ', ')]"
        $idxG = [Array]::FindIndex($cur, [Predicate[string]]{ param($x) $x -ieq $FilterName })
        $idxP = [Array]::FindIndex($cur, [Predicate[string]]{ param($x) $x -ieq 'partmgr' })
        if ($idxG -ge 0 -and ($idxP -lt 0 -or $idxG -lt $idxP)) {
            Write-Host "[OK] Stack order valid: $FilterName (index $idxG) is strictly BEFORE partmgr (index $idxP) -> sits below partmgr.sys and above disk.sys"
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

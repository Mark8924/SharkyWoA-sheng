# FixWcn7850PciePm.ps1 - Hard-disable WCN7850 PCIe ASPM, D3Cold, Directed Power Transition,
# NDIS Idle Power Down, WoWLAN D3, and PCIe FLR Recovery on Xiaomi Pad 6S Pro (SM8550 sheng).
# Windows has no qcom_pcie RC driver to coordinate SM8550 PARF/QMP PHY L1SS/D3Cold/FLR exit,
# so any D3/ASPM/FLR transition on WCN7850 (01:00.0) stalls BAR0 MMIO on the AXI/NoC bus and
# triggers an instant hard freeze + black screen with zero BSOD/Minidump (e.g. during Steam downloads).
param([switch]$AsSystem)

$ErrorActionPreference = 'Continue'
$logPath = 'C:\Users\Public\wcn7850_pm_fix.log'

function Log([string]$msg) {
    Write-Output $msg
    Add-Content -Path $logPath -Value $msg -ErrorAction SilentlyContinue
}

if (-not $AsSystem) {
    Set-Content -Path $logPath -Value "=== FixWcn7850PciePm ($(Get-Date -Format 's')) ===" -ErrorAction SilentlyContinue
    # Disable Windows PCIe Link State Power Management (ASPM) on AC + DC
    & powercfg /setacvalueindex SCHEME_CURRENT SUB_PCIEXPRESS EE12F906-D277-404B-B6DA-E5FA1A576DF5 0 | Out-Null
    & powercfg /setdcvalueindex SCHEME_CURRENT SUB_PCIEXPRESS EE12F906-D277-404B-B6DA-E5FA1A576DF5 0 | Out-Null
    & powercfg /setactive SCHEME_CURRENT | Out-Null
    Log '[OK] powercfg SUB_PCIEXPRESS ASPM = 0 (AC+DC)'

    # Self-elevate to NT AUTHORITY\SYSTEM via Scheduled Task so HKLM\SYSTEM\...\Enum\PCI is writable.
    # Avoid `schtasks /SC ONCE /ST 00:00` which fails when current time > 00:00 and skips on battery.
    $who = [Security.Principal.WindowsIdentity]::GetCurrent().Name
    if ($who -notlike '*SYSTEM*') {
        $self = $MyInvocation.MyCommand.Path
        $argList = "-NoProfile -ExecutionPolicy Bypass -File `"$self`" -AsSystem"
        $taskName = 'WinShengFixWcnPm'
        $delegated = $false
        try {
            $act  = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument $argList
            $prin = New-ScheduledTaskPrincipal -UserId 'NT AUTHORITY\SYSTEM' -LogonType ServiceAccount -RunLevel Highest
            $set  = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries
            Register-ScheduledTask -TaskName $taskName -Action $act -Principal $prin -Settings $set -Force | Out-Null
            Start-ScheduledTask -TaskName $taskName
            for ($w = 0; $w -lt 20; $w++) {
                Start-Sleep -Milliseconds 500
                $ti = Get-ScheduledTask -TaskName $taskName -ErrorAction SilentlyContinue
                if (-not $ti -or $ti.State -ne 'Running') { break }
            }
            $info = Get-ScheduledTaskInfo -TaskName $taskName -ErrorAction SilentlyContinue
            Unregister-ScheduledTask -TaskName $taskName -Confirm:$false -ErrorAction SilentlyContinue
            if ($info -and $info.LastTaskResult -eq 0) {
                $delegated = $true
                Log '[OK] Delegated PCI Enum + NIC Class registry hardening to SYSTEM task'
            } else {
                $rc = if ($info) { $info.LastTaskResult } else { -1 }
                Log "[WARN] SYSTEM task finished with rc=$rc; attempting direct registry writes"
            }
        } catch {
            Unregister-ScheduledTask -TaskName $taskName -Confirm:$false -ErrorAction SilentlyContinue
            Log "[WARN] ScheduledTask elevation failed ($($_.Exception.Message)); attempting direct registry writes"
        }
        if ($delegated) { exit 0 }
    }
}

# 1. Disable PCIe ASPM, D3Cold, and WDF Directed Power Transition on all WCN7850 PCI instances
$pciBase = 'HKLM:\SYSTEM\CurrentControlSet\Enum\PCI'
$wcnDevs = Get-ChildItem $pciBase -ErrorAction SilentlyContinue | Where-Object { $_.PSChildName -like 'VEN_17CB&DEV_1107*' }
foreach ($dev in $wcnDevs) {
    foreach ($inst in (Get-ChildItem $dev.PSPath -ErrorAction SilentlyContinue)) {
        $dp = Join-Path $inst.PSPath 'Device Parameters'
        if (-not (Test-Path $dp)) { New-Item -Path $dp -Force | Out-Null }
        New-ItemProperty -Path $dp -Name 'D3ColdSupported' -PropertyType DWord -Value 0 -Force | Out-Null

        $dpPci = Join-Path $dp 'PCI'
        if (-not (Test-Path $dpPci)) { New-Item -Path $dpPci -Force | Out-Null }
        New-ItemProperty -Path $dpPci -Name 'ASPMOptIn' -PropertyType DWord -Value 0 -Force | Out-Null

        $dpWdf = Join-Path $dp 'WDF'
        if (-not (Test-Path $dpWdf)) { New-Item -Path $dpWdf -Force | Out-Null }
        New-ItemProperty -Path $dpWdf -Name 'WdfDirectedPowerTransitionEnable' -PropertyType DWord -Value 0 -Force | Out-Null

        Log ("[OK] PCI Enum hardened: {0}\{1} (D3Cold=0 ASPMOptIn=0 DirectedPwr=0)" -f $dev.PSChildName, $inst.PSChildName)
    }
}

# 2. Disable NDIS Idle Power Down, WoWLAN D3, SelectiveSuspend, and PCIe FLR Recovery on qcwlan NIC class keys
$netClass = 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e972-e325-11ce-bfc1-08002be10318}'
foreach ($sub in (Get-ChildItem $netClass -ErrorAction SilentlyContinue)) {
    if ($sub.PSChildName -notmatch '^\d{4}$') { continue }
    $props = Get-ItemProperty $sub.PSPath -ErrorAction SilentlyContinue
    $isQc = ($props.MatchingDeviceId -like '*ven_17cb*dev_1107*') -or ($props.DriverDesc -like '*FastConnect*7800*') -or ($props.ComponentId -like '*ven_17cb*dev_1107*')
    if (-not $isQc) {
        $ndi = Get-ItemProperty (Join-Path $sub.PSPath 'Ndi') -ErrorAction SilentlyContinue
        if ($ndi -and $ndi.Service -eq 'qcwlan') { $isQc = $true }
    }
    if ($isQc) {
        New-ItemProperty -Path $sub.PSPath -Name '*IdleRestriction' -PropertyType String -Value '1' -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'PnPCapabilities'  -PropertyType DWord  -Value 24  -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'wowEnable'        -PropertyType DWord  -Value 0   -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'RecoveryPolicy'   -PropertyType DWord  -Value 1   -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'roamPolicy'       -PropertyType String -Value '1' -Force | Out-Null
        Log ("[OK] NIC Class hardened: {0} ({1}: IdleRestriction=1 PnPCap=0x18 wowEnable=0 RecoveryPolicy=1 roamPolicy=1)" -f $sub.PSChildName, $props.DriverDesc)
    }
}

# 3. Disable NDIS SelectiveSuspend on live FastConnect 7800 adapters without forcing an immediate disconnect
Get-NetAdapter -ErrorAction SilentlyContinue | Where-Object {
    $_.InterfaceDescription -like '*FastConnect*7800*' -or $_.DriverFileName -like '*qcwlan*'
} | ForEach-Object {
    Set-NetAdapterPowerManagement -Name $_.Name -SelectiveSuspend Disabled -NoRestart -ErrorAction SilentlyContinue
    Log ("[OK] NetAdapterPowerManagement hardened: {0} (SelectiveSuspend=Disabled)" -f $_.Name)
}

Log '=== FixWcn7850PciePm DONE ==='

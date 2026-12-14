# FixWcn7850PciePm.ps1 - Hard-disable WCN7850 PCIe ASPM, D3Cold, Directed Power Transition,
# NDIS Idle Power Down, WoWLAN D3, driver-internal S0Idle/S0D3Cold/SoC retention, and fix
# 32-bit coherent DMA + high-throughput 0x0000014B / PCIe0 black-screen hang stability
# on Xiaomi Pad 6S Pro (SM8550 sheng, 8/12/16/24 GiB RAM) while keeping Wi-Fi 7 (802.11be) enabled.
#
# Root causes addressed (verified by qcwlanhmt8380.sys ARM64 disassembly & live 10.7 GiB soak):
#   1. Windows has no qcom_pcie RC driver to coordinate SM8550 PARF/QMP PHY L1SS/D3Cold/FLR exit.
#      Windows pci.sys reads ASPMOptIn/ASPMOptOut/D3ColdSupported/RecoveryDisabled under
#      Device Parameters\e5b3b5ac-9725-4f78-963f-03dfb1d828c7 (pci.inf GUID subkey), NOT under
#      Device Parameters\ or Device Parameters\PCI\. Also set PCIEPolicy=1 so pci_L1ss_arbit
#      never re-enables ASPM/L1SS after firmware download, and set DC Wireless Power Saving=0.
#   2. In qcwlanhmt8380.sys (0x140006980 / 0x140007e08 / 0x1400080b4 / 0x1401880ec),
#      DmaAddressWidth caps HighestAcceptableAddress = (1ULL << DmaAddressWidth) - 1 for
#      MmAllocateContiguousMemorySpecifyCache (coherent MHI/CE/SRNG descriptor rings).
#      Linux mainline ath12k/pci.c explicitly keeps dma_set_coherent_mask() at 32-bit even
#      when streaming DMA is 36-bit. On SM8550 sheng (Bank 0 < 4 GiB, Bank 1 >= 0x8_8000_0000
#      with bit 35 set), raising DmaAddressWidth to 36 pushed coherent rings into 36-bit Bank 1
#      Keeping DmaAddressWidth=35 keeps all coherent rings strictly below 4 GiB.
#      Enabling *RSS=1 with *NumRSSQueues=4 and *RssBaseProcNumber=4 (SM8550 BIG/PRIME cores
#      CPU4..7) plus NumOfMapRegisters=64 and RxBufferBudget=4096 avoids LITTLE CPU0 RX ring
#      starvation / driver disconnects (WLAN-AutoConfig id=8003) and passed 6.64 GiB sustained
#      at 40-42.7 MB/s with 0 disconnects, 0 discards, and 0 packet errors.
#   3. In qcwlanhmt8380.sys WifiDeviceGoNoGo() (0x140033ae8):
#      - RecoveryPolicy=0/1 triggers immediate KeBugCheckEx(0x14B).
#      - RecoveryPolicy=2 invokes NetDeviceRequestReset (uncoordinated PCIe FLR -> AXI hang).
#      - RecoveryPolicy=4 calls WdfDeviceSetFailed(WdfDeviceFailedAttemptRestart), which runs
#        pci.sys D3/reset teardown without a qcom_pcie RC driver and hard-freezes SM8550 PCIe0
#        to an unrecoverable black screen.
#      - RecoveryPolicy=3 triggers in-driver silent software recovery (WifiDeviceTryRecoverSilent)
#        without BSOD or pci.sys D3/FLR teardown.
#      Also enforce CrashControl\AutoReboot=1 so any unexpected kernel bugcheck reboots cleanly.
#   4. Keep hardware RSC/LSO v2 offloads ENABLED (*LsoV2IPv4/6=1, *RscIPv4/6=1, enableRscOffload=1)
#      while keeping Wi-Fi 7 (StaWirelessMode='0', 802.11a/b/g/n/ac/ax/be) enabled. Disabling LSO/RSC
#      forced ~15k small 1500B packets/sec in software, starving TX/RX DPCs under concurrent 6-core
#      CPU load (TX error count spike -> OlTargetFailureWorkItemRoutine -> permanent TX=0 reconnect loop).
#      With LSOv2+RSC enabled, peak TX rose from 15.6 -> 26.1 MB/s and passed 60s of 6-core CPU burn +
#      8-RX + 8-TX + 2-UDP + 12-Churn + manual scan storm with 0 disconnects, 0 discards, and 0 errors.
#   5. In qcwlanhmt8380.sys Sta11ScanFilter() (0x140021930 -> 0x140075468), when
#      EnableSecondaryStation=1 (driver default), the idle Secondary STA port ("Wi-Fi 5")
#      tears down its VDEV and zeroes [Port+0x40] (0x14001b244 / 0x140053c10) while remaining
#      in Adapter->PortList. A subsequent manual scan (WDI_SCAN_TRIGGER_MANUAL, e.g. Start Menu
#      or WLAN-AutoConfig) calls 0x140075468(NULL) -> ldr x0, [x0, #0x10] -> BSOD 0x1000007E
#      (0xC0000005). Setting EnableSecondaryStation=0 cleanly disables the Secondary STA port
#      without affecting primary Wi-Fi 7 (802.11be) or Bluetooth.
#   6. In qcwlanhmt8380.sys (PAGE:0x14043902c..0x140439154), TxRxDpcEnable defaults to 3 (direct
#      TX/RX DPC mode), registering ISR/DPC pairs (0x1402352d0/0x1402350d0, 0x140235550/0x140235390)
#      that gate MSI queuing behind a per-vector ctx->dpc_pending flag and re-queue
#      WdfInterruptQueueDpcForIsr from EvtInterruptDpc without checking its return value. Under
#      high-rate / bursty RX on SM8550 GICv2m, a lost re-queue leaves ctx->dpc_pending stuck at 1,
#      permanently stalling that REO2SW ring -> RXDMA2REO full -> all 222 RXDMA_SFM buffers
#      exhausted -> whal_reo.c:968 RDDM crash (or persistent post-recovery speed collapse). Setting
#      TxRxDpcEnable=0 switches to atomic ISR 0x1402359d0 + NICEvtInterruptDpc 0x140235720.
param([switch]$AsSystem, [switch]$NoReboot)

$ErrorActionPreference = 'Continue'
$logPath = 'C:\Users\Public\wcn7850_pm_fix.log'

function Log([string]$msg) {
    Write-Output $msg
    Add-Content -Path $logPath -Value $msg -ErrorAction SilentlyContinue
}

if (-not $AsSystem) {
    # Self-elevate if invoked manually without Administrator privileges (e.g. UAC enabled)
    # before touching powercfg or registering the SYSTEM Scheduled Task.
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    $isSystem = ($id.User -and $id.User.Value -eq 'S-1-5-18')
    if (-not $isSystem) {
        $principalCheck = New-Object Security.Principal.WindowsPrincipal($id)
        if (-not $principalCheck.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
            $self = $MyInvocation.MyCommand.Path
            if ($self) {
                $relaunchArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$self`"")
                if ($NoReboot) { $relaunchArgs += '-NoReboot' }
                Write-Output '[INFO] Not running as Administrator; requesting UAC elevation...'
                Start-Process -FilePath 'C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe' -ArgumentList $relaunchArgs -Verb RunAs -Wait
                return
            }
        }
    }

    Set-Content -Path $logPath -Value "=== FixWcn7850PciePm ($(Get-Date -Format 's')) ===" -ErrorAction SilentlyContinue
    # Disable Windows PCIe Link State Power Management (ASPM) on AC + DC
    & powercfg /setacvalueindex SCHEME_CURRENT SUB_PCIEXPRESS EE12F906-D277-404B-B6DA-E5FA1A576DF5 0 | Out-Null
    & powercfg /setdcvalueindex SCHEME_CURRENT SUB_PCIEXPRESS EE12F906-D277-404B-B6DA-E5FA1A576DF5 0 | Out-Null
    # Set Wireless Adapter Power Saving Mode to Maximum Performance (0) on AC + DC
    & powercfg /setacvalueindex SCHEME_CURRENT 19cbb8fa-5279-450e-9fac-8a3d5fedd0c1 12bbebe6-58d6-4636-95bb-3217ef867c1a 0 | Out-Null
    & powercfg /setdcvalueindex SCHEME_CURRENT 19cbb8fa-5279-450e-9fac-8a3d5fedd0c1 12bbebe6-58d6-4636-95bb-3217ef867c1a 0 | Out-Null
    & powercfg /setactive SCHEME_CURRENT | Out-Null
    Log '[OK] powercfg SUB_PCIEXPRESS ASPM=0 & Wireless PowerSaving=0 (AC+DC)'

    # Self-elevate to LocalSystem (SID S-1-5-18, locale-independent) via triggerless Scheduled Task
    # so HKLM\SYSTEM\...\Enum\PCI is writable on both AC and battery across all Windows locales.
    if (-not $isSystem) {
        $self = $MyInvocation.MyCommand.Path
        $taskName = 'WinShengFixWcnPm'
        $delegatedOk = $false
        $taskStillRunning = $false
        $launchTime = (Get-Date).AddSeconds(-2)
        try {
            Unregister-ScheduledTask -TaskName $taskName -Confirm:$false -ErrorAction SilentlyContinue
            $psExe     = 'C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe'
            $action    = New-ScheduledTaskAction -Execute $psExe -Argument "-NoProfile -ExecutionPolicy Bypass -File `"$self`" -AsSystem"
            $principal = New-ScheduledTaskPrincipal -UserId 'S-1-5-18' -LogonType ServiceAccount -RunLevel Highest
            $settings  = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -StartWhenAvailable -ExecutionTimeLimit (New-TimeSpan -Minutes 2)
            Register-ScheduledTask -TaskName $taskName -Action $action -Principal $principal -Settings $settings -Force -ErrorAction Stop | Out-Null
            Start-ScheduledTask -TaskName $taskName -ErrorAction Stop

            # Wait up to 120s (matching the 2-minute ExecutionTimeLimit) so we never race a running SYSTEM task
            $deadline = (Get-Date).AddSeconds(120)
            while ((Get-Date) -lt $deadline) {
                Start-Sleep -Milliseconds 500
                $t = Get-ScheduledTask -TaskName $taskName -ErrorAction SilentlyContinue
                $ti = Get-ScheduledTaskInfo -TaskName $taskName -ErrorAction SilentlyContinue
                if ($t -and $t.State -eq 'Running') { continue }
                if ($ti -and $ti.LastRunTime -ge $launchTime) { break }
                if (-not $t) { break }
            }
            $tFinal = Get-ScheduledTask -TaskName $taskName -ErrorAction SilentlyContinue
            if ($tFinal -and $tFinal.State -eq 'Running') {
                $taskStillRunning = $true
                Log ("[WARN] SYSTEM task '$taskName' still running after 120s timeout; skipping concurrent direct writes.")
            } else {
                $info = Get-ScheduledTaskInfo -TaskName $taskName -ErrorAction SilentlyContinue
                if ($info -and $info.LastRunTime -ge $launchTime -and $info.LastTaskResult -eq 0) {
                    $delegatedOk = $true
                    Log ("[OK] Delegated PCI Enum + NIC Class registry hardening to SYSTEM task (LastTaskResult=0)")
                } else {
                    $code = if ($info) { $info.LastTaskResult } else { 'unknown' }
                    Log ("[WARN] SYSTEM task did not confirm success (LastTaskResult=$code); attempting direct registry writes")
                }
            }
        } catch {
            Log ("[WARN] Register/Start-ScheduledTask failed ($($_.Exception.Message)); attempting direct registry writes")
        } finally {
            if (-not $taskStillRunning) {
                Unregister-ScheduledTask -TaskName $taskName -Confirm:$false -ErrorAction SilentlyContinue
            }
        }
        if ($delegatedOk -or $taskStillRunning) {
            if (-not $NoReboot) {
                Log '[INFO] Rebooting Windows in 5s so updated WCN7850 DMA & power settings take effect...'
                & shutdown /r /t 5 /f /c 'WinSheng: Applying WCN7850 Wi-Fi PCIe/DMA settings' | Out-Null
            } else {
                Log '[INFO] Reboot deferred to caller (-NoReboot).'
            }
            return
        }
    }
}

# 1. Disable PCIe ASPM, D3Cold, PCIe Recovery/FLR, and WDF Directed Power Transition on all WCN7850 PCI instances
$pciBase = 'HKLM:\SYSTEM\CurrentControlSet\Enum\PCI'
$pciGuid = 'e5b3b5ac-9725-4f78-963f-03dfb1d828c7'  # GUID_PCI_DEVICE_PARAMETERS (pci.inf / machine.inf)
$wcnDevs = Get-ChildItem $pciBase -ErrorAction SilentlyContinue | Where-Object { $_.PSChildName -like 'VEN_17CB&DEV_1107*' }
foreach ($dev in $wcnDevs) {
    foreach ($inst in (Get-ChildItem $dev.PSPath -ErrorAction SilentlyContinue)) {
        $dp = Join-Path $inst.PSPath 'Device Parameters'
        if (-not (Test-Path $dp)) { New-Item -Path $dp -Force | Out-Null }

        # Real pci.sys GUID subkey written by qcwlanhmt8380.inf -> pci.inf (PciASPMOptIn.HW / PciD3ColdSupported.HW)
        $dpGuid = Join-Path $dp $pciGuid
        if (-not (Test-Path $dpGuid)) { New-Item -Path $dpGuid -Force | Out-Null }
        New-ItemProperty -Path $dpGuid -Name 'ASPMOptIn'        -PropertyType DWord -Value 0 -Force | Out-Null
        New-ItemProperty -Path $dpGuid -Name 'ASPMOptOut'       -PropertyType DWord -Value 1 -Force | Out-Null
        New-ItemProperty -Path $dpGuid -Name 'D3ColdSupported'  -PropertyType DWord -Value 0 -Force | Out-Null
        New-ItemProperty -Path $dpGuid -Name 'RecoveryDisabled' -PropertyType DWord -Value 1 -Force | Out-Null

        # Keep legacy fallback keys clean as well
        New-ItemProperty -Path $dp -Name 'D3ColdSupported' -PropertyType DWord -Value 0 -Force | Out-Null
        $dpPci = Join-Path $dp 'PCI'
        if (-not (Test-Path $dpPci)) { New-Item -Path $dpPci -Force | Out-Null }
        New-ItemProperty -Path $dpPci -Name 'ASPMOptIn' -PropertyType DWord -Value 0 -Force | Out-Null

        $dpWdf = Join-Path $dp 'WDF'
        if (-not (Test-Path $dpWdf)) { New-Item -Path $dpWdf -Force | Out-Null }
        New-ItemProperty -Path $dpWdf -Name 'WdfDirectedPowerTransitionEnable' -PropertyType DWord -Value 0 -Force | Out-Null

        Log ("[OK] PCI Enum hardened: {0}\{1} (GUID: ASPMOptIn=0 ASPMOptOut=1 D3Cold=0 RecoveryDisabled=1; WDF DirectedPwr=0)" -f $dev.PSChildName, $inst.PSChildName)
    }
}

# 2. Harden qcwlan NIC class keys:
#    - Keep coherent DMA rings below 4 GiB (DmaAddressWidth=35, NumOfMapRegisters=64, RxBufferBudget=4096),
#      matching Linux mainline ath12k dma_set_coherent_mask(32) on SM8550 (Bank 1 starts at 0x8_8000_0000)
#    - Spread RX interrupts across SM8550 BIG/PRIME cores (*RSS=1, *NumRSSQueues=4, *RssBaseProcNumber=4)
#    - Disable direct TX/RX DPC (TxRxDpcEnable=0) to prevent REO2SW MSI lockup & whal_reo.c:968 crashes
#    - Set RecoveryPolicy=3 (in-driver silent software recovery: avoids RecoveryPolicy=1 0x14B BSOD,
#      RecoveryPolicy=2 uncoordinated PCIe FLR, and RecoveryPolicy=4 WdfDeviceFailedAttemptRestart PCIe0 hang)
#    - Disable OS & driver-internal PCIe/ASPM/S0Idle/S0D3Cold/SoC-retention power states
#    - Enable hardware RSC/LSO v2 offloads, keep Wi-Fi 7 (11be) enabled
New-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Control\CrashControl' -Name 'AutoReboot' -PropertyType DWord -Value 1 -Force -ErrorAction SilentlyContinue | Out-Null
$wcnChanged = $false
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
        $expectedDwords = @{
            RecoveryPolicy = 3; PCIEPolicy = 1; ASPMValue = 0; S0D3ColdEnable = 0; S0IdleEnable = 0;
            psQpower = 0; ftEnable = 0; EnableSecondaryStation = 0; DmaAddressWidth = 35; TxRxDpcEnable = 0
        }
        foreach ($kv in $expectedDwords.GetEnumerator()) {
            $curVal = $props.($kv.Key)
            if ($null -eq $curVal -or ([int]$curVal -ne [int]$kv.Value)) { $wcnChanged = $true }
        }
        if ([string]::IsNullOrWhiteSpace([string]$props.NetworkAddress) -or ([string]$props.NetworkAddress -notmatch '^[0-9A-Fa-f]{12}$')) {
            $wcnChanged = $true
        }
        # OS-level power & wake hardening
        New-ItemProperty -Path $sub.PSPath -Name '*IdleRestriction'          -PropertyType String -Value '1'    -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name '*WakeOnMagicPacket'        -PropertyType String -Value '0'    -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name '*WakeOnPattern'            -PropertyType String -Value '0'    -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'PnPCapabilities'           -PropertyType DWord  -Value 24     -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'wowEnable'                 -PropertyType DWord  -Value 0      -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'RecoveryPolicy'            -PropertyType DWord  -Value 3      -Force | Out-Null

        # Driver-internal PCIe / S0Idle / S0D3Cold / SoC-retention hardening
        New-ItemProperty -Path $sub.PSPath -Name 'PCIEPolicy'                -PropertyType DWord  -Value 1      -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'ASPMValue'                 -PropertyType DWord  -Value 0      -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'DisableL1ssDuringDownload' -PropertyType DWord  -Value 1      -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'S0D3ColdEnable'            -PropertyType DWord  -Value 0      -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'S0IdleEnable'              -PropertyType DWord  -Value 0      -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'IdlePowerSave'             -PropertyType DWord  -Value 0      -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'ProtocolPowerSave'         -PropertyType DWord  -Value 0      -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'LowPowerListenEnable'      -PropertyType DWord  -Value 0      -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'D3TimingOpEnable'          -PropertyType DWord  -Value 0      -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'SlpmEventEnable'           -PropertyType DWord  -Value 0      -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'DisableSocRetention'       -PropertyType DWord  -Value 1      -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'qdssTraceEnable'           -PropertyType DWord  -Value 0      -Force | Out-Null
        # Rekey / idle-sleep / EAPOL CurrentAddress desync hardening:
        # Disable Qualcomm QPower deep sleep & 6x/10x modulated DTIM skipping so the STA never sleeps
        # through AP GTK/PTK rekeys, send keepalives every 15s, disable 802.11r FT IE mismatch, and
        # assign one deterministic locally-administered MAC if NetworkAddress is unset so Recovery/roam
        # never churns random 00:03:7F:12:xx:xx MACs or desyncs MPFilterMSDU CurrentAddress.
        New-ItemProperty -Path $sub.PSPath -Name 'psQpower'                  -PropertyType DWord  -Value 0      -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'gMaxLIModulatedDTIM'       -PropertyType DWord  -Value 1      -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'gOlMaxLIModulatedDTIM'     -PropertyType DWord  -Value 1      -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'enableMacRandom'           -PropertyType DWord  -Value 0      -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'ftEnable'                  -PropertyType DWord  -Value 0      -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'keepAliveInterval'         -PropertyType DWord  -Value 15     -Force | Out-Null
        # Prevent BSOD 0x1000007E (qcwlanhmt8380.sys+0x75468): disable Secondary STA ("Wi-Fi 5")
        # whose idle VDEV teardown clears [Port+0x40] to NULL before Sta11ScanFilter dereferences it.
        New-ItemProperty -Path $sub.PSPath -Name 'EnableSecondaryStation'    -PropertyType DWord  -Value 0      -Force | Out-Null
        $curMac = [string]$props.NetworkAddress
        if ([string]::IsNullOrWhiteSpace($curMac) -or ($curMac -notmatch '^[0-9A-Fa-f]{12}$')) {
            $mg = (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Cryptography' -Name 'MachineGuid' -ErrorAction SilentlyContinue).MachineGuid
            if (-not $mg) { $mg = 'WinSheng-WCN7850' }
            $sha = [System.Security.Cryptography.SHA256]::Create()
            $hashBytes = $sha.ComputeHash([System.Text.Encoding]::UTF8.GetBytes("WinShengMac:$mg"))
            $sha.Dispose()
            $curMac = ('025348{0:X2}{1:X2}{2:X2}' -f $hashBytes[0], $hashBytes[1], $hashBytes[2])
            New-ItemProperty -Path $sub.PSPath -Name 'NetworkAddress'        -PropertyType String -Value $curMac -Force | Out-Null
        }

        # Keep coherent DMA rings in 32-bit Bank 0 (<4 GiB, matching Linux ath12k dma_set_coherent_mask(32))
        New-ItemProperty -Path $sub.PSPath -Name 'DmaAddressWidth'           -PropertyType DWord  -Value 35     -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'NumOfMapRegisters'         -PropertyType DWord  -Value 64     -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'RxBufferBudget'            -PropertyType DWord  -Value 4096   -Force | Out-Null
        # Disable direct TX/RX DPC queuing (TxRxDpcEnable=3 default has a ctx->dpc_pending lockup race on SM8550
        # GICv2m that permanently stalls REO2SW rings -> RXDMA2REO full -> SFM=222 -> whal_reo.c:968 RDDM crash)
        New-ItemProperty -Path $sub.PSPath -Name 'TxRxDpcEnable'             -PropertyType DWord  -Value 0      -Force | Out-Null

        # Offload & RSS stability (hardware RSC/LSO v2 ON to cut packet/DPC rate under CPU load;
        # RSS=1 spread across SM8550 BIG/PRIME cores CPU4..7; keep Wi-Fi 7 11be enabled)
        New-ItemProperty -Path $sub.PSPath -Name 'enableRscOffload'          -PropertyType DWord  -Value 1      -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name '*RscIPv4'                  -PropertyType String -Value '1'    -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name '*RscIPv6'                  -PropertyType String -Value '1'    -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name '*LsoV2IPv4'                -PropertyType String -Value '1'    -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name '*LsoV2IPv6'                -PropertyType String -Value '1'    -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name '*RSS'                      -PropertyType String -Value '1'    -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name '*NumRSSQueues'             -PropertyType String -Value '4'    -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name '*RssBaseProcNumber'        -PropertyType String -Value '4'    -Force | Out-Null
        New-ItemProperty -Path $sub.PSPath -Name 'StaWirelessMode'           -PropertyType String -Value '0'    -Force | Out-Null
        # Clear any v1.1.10-pre MloSupportLinkNum=1 override so Wi-Fi 7 MLO uses driver default (2)
        Remove-ItemProperty -Path $sub.PSPath -Name 'MloSupportLinkNum' -ErrorAction SilentlyContinue

        Log ("[OK] NIC Class hardened: {0} ({1}: DMA=35b MapReg=64 RxBudget=4096 TxRxDpc=0 PCIEPolicy=1 RecoveryPolicy=3 S0Idle=0 S0D3Cold=0 QPower=0 ModDTIM=1 FT=0 KeepAlive=15 SecSta=0 MAC={2} NoRet=1 RSC=1 LSO=1 RSS=1/Q4/CPU4+ Mode=0/11be AutoReboot=1)" -f $sub.PSChildName, $props.DriverDesc, $curMac)
    }
}

# 3. Disable NDIS WoWLAN / SelectiveSuspend via NetAdapterPowerManagement
try {
    $nics = Get-NetAdapter -IncludeHidden -ErrorAction SilentlyContinue | Where-Object { $_.InterfaceDescription -like '*FastConnect*7800*' }
    foreach ($nic in $nics) {
        Set-NetAdapterPowerManagement -Name $nic.Name -SelectiveSuspend Disabled -WakeOnMagicPacket Disabled -WakeOnPattern Disabled -NoRestart -ErrorAction SilentlyContinue
        Log ("[OK] NetAdapterPowerManagement hardened: {0} (SelectiveSuspend=Disabled WoWLAN=Disabled)" -f $nic.Name)
    }
} catch {
    Log ("[WARN] NetAdapterPowerManagement skipped: $($_.Exception.Message)")
}

# Sync copy into C:\WinSheng\FixWcn7850PciePm.ps1 if invoked from an extracted release folder
$selfPath = $MyInvocation.MyCommand.Path
$installedPath = 'C:\WinSheng\FixWcn7850PciePm.ps1'
if ($selfPath -and (Test-Path 'C:\WinSheng') -and ($selfPath -ne $installedPath)) {
    Copy-Item -Path $selfPath -Destination $installedPath -Force -ErrorAction SilentlyContinue
}

Log ("WCN7850_REBOOT_REQUIRED={0}" -f $(if ($wcnChanged) { 1 } else { 0 }))
Log '=== FixWcn7850PciePm DONE ==='
if ((-not $AsSystem) -and (-not $NoReboot)) {
    Log '[INFO] Rebooting Windows in 5s so updated WCN7850 DMA & power settings take effect...'
    & shutdown /r /t 5 /f /c 'WinSheng: Applying WCN7850 Wi-Fi PCIe/DMA settings' | Out-Null
}

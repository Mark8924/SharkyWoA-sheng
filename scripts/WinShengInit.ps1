# WinShengInit.ps1 - Unattended First-Logon Driver & Telemetry Finalizer
# Xiaomi Pad 6S Pro 12.4 (sheng, Qualcomm SM8550, Windows 11 26H2 ARM64)
param(
    [switch]$NoReboot,
    [switch]$RunAsSystemInternal,
    [switch]$IfPending,
    [string]$RunId = ''
)
$ErrorActionPreference = 'Continue'
$LogDir = 'C:\WinSheng\logs'
New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
$PendingFlag = "$LogDir\init_pending.flag"
$ts = Get-Date -Format 'yyyyMMdd_HHmmss'
$InitLog = "$LogDir\init_$ts.log"
$CkptLog = "$LogDir\init_ckpt.log"
$ResultJson = "$LogDir\init_last_result.json"
if ([string]::IsNullOrWhiteSpace($RunId)) {
    $RunId = [Guid]::NewGuid().ToString('N')
}
$RunResultFile = "$LogDir\init_run_$RunId.json"

if ($IfPending -and (-not (Test-Path -LiteralPath $PendingFlag))) {
    exit 0
}

# Serialize concurrent boot-service vs RunOnce fallback invocations with a global mutex
$script:InitMutex = $null
$script:InitMutexOwned = $false
if (-not $RunAsSystemInternal) {
    try {
        $createdNew = $false
        $script:InitMutex = New-Object System.Threading.Mutex($true, 'Global\WinShengInitMutex', [ref]$createdNew)
        $script:InitMutexOwned = $createdNew
        if (-not $createdNew) {
            if (-not $script:InitMutex.WaitOne(0)) {
                exit 0
            }
            $script:InitMutexOwned = $true
        }
    } catch {}
    if ($IfPending -and (-not (Test-Path -LiteralPath $PendingFlag))) {
        if ($script:InitMutexOwned -and $script:InitMutex) { try { $script:InitMutex.ReleaseMutex() } catch {} }
        exit 0
    }
}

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

$curIdentity = [Security.Principal.WindowsIdentity]::GetCurrent()
$curSid      = $curIdentity.User.Value
$isSystem    = ($curSid -eq 'S-1-5-18')
$isAdmin     = ([Security.Principal.WindowsPrincipal]$curIdentity).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)

# FirstLogonCommands (fresh install) runs under the new local user account, not LocalSystem.
# Re-launch once as NT AUTHORITY\SYSTEM so Enum\* USB3/PCIe keys, Services\USB, and TrustedInstaller
# files all have full privileges. Propagates the SYSTEM child exit code and falls back inline ONLY
# if Task Scheduler could not launch the child at all.
if (-not $isSystem -and -not $RunAsSystemInternal -and $isAdmin) {
    $taskName = 'WinShengInitSystem'
    $launchTime = (Get-Date).AddSeconds(-2)
    $delegatedStarted = $false
    $delegatedDone = $false
    $delegatedRc = 1
    try {
        $scriptPath = $MyInvocation.MyCommand.Path
        if (-not $scriptPath) { $scriptPath = 'C:\WinSheng\WinShengInit.ps1' }
        $argList = "-NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File `"$scriptPath`" -RunAsSystemInternal -RunId `"$RunId`""
        if ($NoReboot) { $argList += ' -NoReboot' }
        $action    = New-ScheduledTaskAction -Execute 'C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe' -Argument $argList
        $principal = New-ScheduledTaskPrincipal -UserId 'NT AUTHORITY\SYSTEM' -LogonType ServiceAccount -RunLevel Highest
        $settings  = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit (New-TimeSpan -Minutes 15)
        Unregister-ScheduledTask -TaskName $taskName -Confirm:$false -ErrorAction SilentlyContinue
        Register-ScheduledTask -TaskName $taskName -Action $action -Principal $principal -Settings $settings -Force -ErrorAction Stop | Out-Null
        Write-Ckpt "STEP0_RELAUNCH_SYSTEM from=$($curIdentity.Name) sid=$curSid runId=$RunId"
        Start-ScheduledTask -TaskName $taskName -ErrorAction Stop

        # Wait up to 900s (matching the 15-minute ExecutionTimeLimit) for start + terminal completion
        $deadline = (Get-Date).AddSeconds(900)
        $startDeadline = (Get-Date).AddSeconds(30)
        while ((Get-Date) -lt $deadline) {
            Start-Sleep -Seconds 2
            if (Test-Path -LiteralPath $RunResultFile) {
                $delegatedStarted = $true
            }
            $t = Get-ScheduledTask -TaskName $taskName -ErrorAction SilentlyContinue
            $ti = Get-ScheduledTaskInfo -TaskName $taskName -ErrorAction SilentlyContinue
            if ($t -and $t.State -eq 'Running') {
                $delegatedStarted = $true
                continue
            }
            if ($ti -and $ti.LastRunTime -ge $launchTime) {
                $delegatedStarted = $true
                $delegatedDone = $true
                $delegatedRc = [int]$ti.LastTaskResult
                break
            }
            if (Test-Path -LiteralPath $RunResultFile) {
                $delegatedDone = $true
                break
            }
            if (-not $delegatedStarted -and (Get-Date) -ge $startDeadline) {
                break
            }
            if (-not $t) {
                break
            }
        }

        $stillRunning = $false
        $tFinal = Get-ScheduledTask -TaskName $taskName -ErrorAction SilentlyContinue
        if ($tFinal -and $tFinal.State -eq 'Running') {
            $stillRunning = $true
        } else {
            Unregister-ScheduledTask -TaskName $taskName -Confirm:$false -ErrorAction SilentlyContinue
        }

        if (Test-Path -LiteralPath $RunResultFile) {
            try {
                $resObj = Get-Content -LiteralPath $RunResultFile -Raw -ErrorAction Stop | ConvertFrom-Json
                if ($null -ne $resObj.ExitCode) { $delegatedRc = [int]$resObj.ExitCode }
                $delegatedDone = $true
            } catch {}
            Remove-Item -LiteralPath $RunResultFile -Force -ErrorAction SilentlyContinue
        }

        if ($delegatedDone) {
            Write-Ckpt "STEP0_RELAUNCH_SYSTEM_DONE runId=$RunId rc=$delegatedRc"
            if ($script:InitMutexOwned -and $script:InitMutex) { try { $script:InitMutex.ReleaseMutex() } catch {} }
            exit $delegatedRc
        }
        if ($stillRunning) {
            Write-Ckpt "STEP0_RELAUNCH_SYSTEM_TIMEOUT runId=$RunId"
            Write-Warning "[WARN] SYSTEM task '$taskName' is still running after timeout; NOT launching duplicate inline run."
            if ($script:InitMutexOwned -and $script:InitMutex) { try { $script:InitMutex.ReleaseMutex() } catch {} }
            exit 1460
        }
        Write-Ckpt "STEP0_RELAUNCH_SYSTEM_NOSTART runId=$RunId"
        Write-Warning "[WARN] SYSTEM task did not start within 30s; falling back to inline Administrator execution."
    } catch {
        Write-Ckpt "STEP0_RELAUNCH_SYSTEM_FALLBACK err=$($_.Exception.Message)"
        Write-Warning "[WARN] Could not re-launch as SYSTEM ($($_.Exception.Message)); continuing as $($curIdentity.Name)"
    }
}

if (-not ('WinSheng.InitNativeOps' -as [type])) {
    Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
namespace WinSheng {
    public static class InitNativeOps {
        public const uint MOVEFILE_REPLACE_EXISTING      = 0x00000001u;
        public const uint MOVEFILE_DELAY_UNTIL_REBOOT    = 0x00000004u;
        private const uint GENERIC_READ_WRITE            = 0xC0000000u;
        private const uint FILE_SHARE_READ_WRITE         = 0x00000003u;
        private const uint OPEN_EXISTING                 = 3u;
        private const uint IOCTL_DISK_GET_DISK_ATTRIBUTES = 0x000700F0u;
        private const uint IOCTL_DISK_SET_DISK_ATTRIBUTES = 0x0007C0F4u;

        [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
        public static extern bool MoveFileExW(string lpExistingFileName, string lpNewFileName, uint dwFlags);

        [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
        private static extern IntPtr CreateFileW(string lpFileName, uint dwDesiredAccess, uint dwShareMode, IntPtr lpSecurityAttributes, uint dwCreationDisposition, uint dwFlagsAndAttributes, IntPtr hTemplateFile);

        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern bool DeviceIoControl(IntPtr hDevice, uint dwIoControlCode, byte[] lpInBuffer, uint nInBufferSize, byte[] lpOutBuffer, uint nOutBufferSize, out uint lpBytesReturned, IntPtr lpOverlapped);

        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern bool CloseHandle(IntPtr hObject);

        public static int GetDiskAttributes(int diskNumber, out long attributes) {
            attributes = 0L;
            IntPtr h = CreateFileW(@"\\.\PhysicalDrive" + diskNumber, 0x80000000u, FILE_SHARE_READ_WRITE, IntPtr.Zero, OPEN_EXISTING, 0u, IntPtr.Zero);
            if (h == IntPtr.Zero || h == new IntPtr(-1)) {
                return Marshal.GetLastWin32Error();
            }
            try {
                byte[] outBuf = new byte[16]; // sizeof(GET_DISK_ATTRIBUTES) = 16
                uint returned;
                if (!DeviceIoControl(h, IOCTL_DISK_GET_DISK_ATTRIBUTES, null, 0u, outBuf, 16u, out returned, IntPtr.Zero)) {
                    return Marshal.GetLastWin32Error();
                }
                attributes = BitConverter.ToInt64(outBuf, 8);
                return 0;
            } finally {
                CloseHandle(h);
            }
        }

        public static int SetDiskOfflineReadOnlyPersist(int diskNumber) {
            IntPtr h = CreateFileW(@"\\.\PhysicalDrive" + diskNumber, GENERIC_READ_WRITE, FILE_SHARE_READ_WRITE, IntPtr.Zero, OPEN_EXISTING, 0u, IntPtr.Zero);
            if (h == IntPtr.Zero || h == new IntPtr(-1)) {
                return Marshal.GetLastWin32Error();
            }
            try {
                byte[] buf = new byte[40]; // sizeof(SET_DISK_ATTRIBUTES) = 40
                buf[0]  = 40; // Version
                buf[4]  = 1;  // Persist = TRUE (persists Offline+ReadOnly across reboots and SanPolicy=1)
                buf[8]  = 3;  // Attributes = DISK_ATTRIBUTE_OFFLINE (1) | DISK_ATTRIBUTE_READ_ONLY (2)
                buf[16] = 3;  // AttributesMask = 3
                uint returned;
                if (!DeviceIoControl(h, IOCTL_DISK_SET_DISK_ATTRIBUTES, buf, 40u, null, 0u, out returned, IntPtr.Zero)) {
                    return Marshal.GetLastWin32Error();
                }
                return 0;
            } finally {
                CloseHandle(h);
            }
        }
    }
}
"@
}

function Grant-AdminFileAccess([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return }
    # Locale-independent well-known SIDs: *S-1-5-32-544 (Administrators), *S-1-5-18 (SYSTEM)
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

    # Attempt 3: atomic same-directory rename of in-use DLL/SYS (e.g. loaded by dwm.exe/explorer.exe)
    # + copy new file in place + schedule old file deletion on next reboot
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
            if (-not (Test-Path -LiteralPath $Destination) -and (Test-Path -LiteralPath $oldTmp)) {
                [System.IO.File]::Move($oldTmp, $Destination)
            }
            throw
        }
        [WinSheng.InitNativeOps]::MoveFileExW($oldTmp, $null, [WinSheng.InitNativeOps]::MOVEFILE_DELAY_UNTIL_REBOOT) | Out-Null
        if ((Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash -eq $srcHash) {
            return [pscustomobject]@{ Status = 'ReplacedViaRename'; Hash = $srcHash; Error = $null }
        }
    } catch {}

    # Attempt 4: stage sibling copy and schedule PendingFileRenameOperations replacement on next reboot
    $newTmp = "${Destination}.winsheng_new"
    try {
        Copy-Item -LiteralPath $Source -Destination $newTmp -Force -ErrorAction Stop
        $flags = [WinSheng.InitNativeOps]::MOVEFILE_REPLACE_EXISTING -bor [WinSheng.InitNativeOps]::MOVEFILE_DELAY_UNTIL_REBOOT
        if ([WinSheng.InitNativeOps]::MoveFileExW($newTmp, $Destination, $flags)) {
            return [pscustomobject]@{ Status = 'ScheduledOnReboot'; Hash = $srcHash; Error = $null }
        }
        $lastErr = [System.Runtime.InteropServices.Marshal]::GetLastWin32Error()
        return [pscustomobject]@{ Status = 'Failed'; Hash = $srcHash; Error = "MoveFileExW failed (win32=$lastErr)" }
    } catch {
        return [pscustomobject]@{ Status = 'Failed'; Hash = $srcHash; Error = $_.Exception.Message }
    }
}

$script:PendingFileReboot = $false
$script:FileUpdateErrors  = 0
$script:CriticalErrors    = 0
$script:ActiveSanPolicy   = $null
$script:UfsPinnedSummary  = ''

Write-Ckpt "STEP0_START user=$($curIdentity.Name) sid=$curSid runId=$RunId"
# Immediately disarm the one-shot LocalSystem boot service, pending flag, & RunOnce so init can never loop
Remove-Item -LiteralPath $PendingFlag -Force -ErrorAction SilentlyContinue
reg delete "HKLM\SYSTEM\CurrentControlSet\Services\WinShengInit" /f 2>$null | Out-Null
Remove-ItemProperty -Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\RunOnce' -Name '!WinShengDriverUpdate','WinShengDriverUpdate','!WinShengTelemetry' -ErrorAction SilentlyContinue
Start-Transcript -Path $InitLog -Append

Write-Host "=== WinSheng Unattended Init (Xiaomi Pad 6S Pro / SM8550) ==="

# 1. Preserve existing SanPolicy=1 on upgrades (never clobber working USB mount policy before STEP5E verifies UFS);
#    on fresh installs or uninitialized policy, default safely to SanPolicy=4 until STEP5E pins all non-boot UFS LUNs.
#    Also disable unsupported S4 Hibernate / Fast Startup (prevents 0x133 DPC_WATCHDOG_VIOLATION), guard GPT, keep testsigning on.
Write-Ckpt 'STEP1_GPTFIX'
$prevSanPolicy = $null
try {
    $prevSanPolicy = (Get-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Services\partmgr\Parameters' -Name SanPolicy -ErrorAction SilentlyContinue).SanPolicy
} catch {}
if ($prevSanPolicy -ne 1) {
    reg add "HKLM\SYSTEM\CurrentControlSet\Services\partmgr\Parameters" /v SanPolicy /t REG_DWORD /d 4 /f | Out-Null
    $script:ActiveSanPolicy = 4
} else {
    $script:ActiveSanPolicy = 1
    Write-Host "[SAN] Preserving existing SanPolicy=1 during upgrade (UFS LUN protection will be re-verified in STEP5E)."
}
reg add "HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Power" /v HiberbootEnabled /t REG_DWORD /d 0 /f | Out-Null
reg add "HKLM\SYSTEM\CurrentControlSet\Control\Power" /v HibernateEnabled /t REG_DWORD /d 0 /f | Out-Null
reg add "HKLM\SYSTEM\CurrentControlSet\Control\Power" /v HibernateEnabledDefault /t REG_DWORD /d 0 /f | Out-Null
powercfg /h off | Out-Null
powercfg /setdcvalueindex SCHEME_CURRENT SUB_BATTERY BATACTIONCRIT 3 | Out-Null
powercfg /setacvalueindex SCHEME_CURRENT SUB_BATTERY BATACTIONCRIT 0 | Out-Null
powercfg /setactive SCHEME_CURRENT | Out-Null
bcdedit /set testsigning on | Out-Null
if (Test-Path 'C:\WinSheng\tools\WinShengGptFix.exe') {
    $gfRes = Install-ProtectedFile -Source 'C:\WinSheng\tools\WinShengGptFix.exe' -Destination 'C:\Windows\System32\WinShengGptFix.exe'
    if ($gfRes.Status -eq 'Failed') {
        Write-Warning "[WARN] Failed updating WinShengGptFix.exe: $($gfRes.Error)"
    }
}
if (Test-Path 'C:\Windows\System32\WinShengGptFix.exe') {
    & 'C:\Windows\System32\WinShengGptFix.exe'
} elseif (Test-Path 'C:\WinSheng\tools\WinShengGptFix.exe') {
    & 'C:\WinSheng\tools\WinShengGptFix.exe'
}
$gptGuardPs1 = 'C:\WinSheng\Configure-GptGuard.ps1'
if ((Test-Path $gptGuardPs1) -and (Test-Path 'C:\WinSheng\drivers\WinShengGptGuard\WinShengGptGuard.sys')) {
    try {
        & $gptGuardPs1 -Install -Status
    } catch {
        Write-Ckpt "STEP1_GPTGUARD_ERR $($_.Exception.Message)"
        Write-Warning "[WARN] Configure-GptGuard.ps1 failed (continuing init): $($_.Exception.Message)"
        $script:FileUpdateErrors++
    }
}

# 2. Trust all unique WinSheng test-signing certificates (.cer + non-Microsoft .cat signers)
Write-Ckpt 'STEP2_CERT'
$trustedThumbs = @{}
$cerList = @(Get-ChildItem 'C:\WinSheng\drivers' -Recurse -Filter '*.cer' -ErrorAction SilentlyContinue)
foreach ($cf in $cerList) {
    try {
        $x509 = New-Object Security.Cryptography.X509Certificates.X509Certificate2($cf.FullName)
        if ($trustedThumbs.ContainsKey($x509.Thumbprint)) { continue }
        certutil -addstore -f ROOT $cf.FullName | Out-Null
        certutil -addstore -f TrustedPublisher $cf.FullName | Out-Null
        $trustedThumbs[$x509.Thumbprint] = $true
        Write-Host "[CERT] Trusted $($cf.Name) ($($x509.Subject), $($x509.Thumbprint))"
    } catch {
        certutil -addstore -f ROOT $cf.FullName | Out-Null
        certutil -addstore -f TrustedPublisher $cf.FullName | Out-Null
        Write-Host "[CERT] Trusted $($cf.FullName)"
    }
}
$catList = @(Get-ChildItem 'C:\WinSheng\drivers' -Recurse -Filter '*.cat' -ErrorAction SilentlyContinue)
foreach ($catf in $catList) {
    try {
        $sig = Get-AuthenticodeSignature -LiteralPath $catf.FullName -ErrorAction SilentlyContinue
        if ($sig -and $sig.SignerCertificate -and ($sig.SignerCertificate.Subject -notmatch 'Microsoft Corporation')) {
            $tp = $sig.SignerCertificate.Thumbprint
            if (-not $trustedThumbs.ContainsKey($tp)) {
                $tmpCer = Join-Path $env:TEMP ("winsheng_init_signer_{0}.cer" -f $tp)
                [IO.File]::WriteAllBytes($tmpCer, $sig.SignerCertificate.Export([Security.Cryptography.X509Certificates.X509ContentType]::Cert))
                certutil -addstore -f ROOT $tmpCer | Out-Null
                certutil -addstore -f TrustedPublisher $tmpCer | Out-Null
                Remove-Item -LiteralPath $tmpCer -Force -ErrorAction SilentlyContinue
                $trustedThumbs[$tp] = $true
                Write-Host "[CERT] Trusted catalog signer $($sig.SignerCertificate.Subject) ($tp)"
            }
        }
    } catch {}
}

# 3. Ensure authentic sheng firmware & GPU/Video UMDs are in place (SHA256-checked, TrustedInstaller & in-use safe)
Write-Ckpt 'STEP3_FW'
if (Test-Path 'C:\WinSheng\firmware') {
    $fwSrcRoot = (Resolve-Path 'C:\WinSheng\firmware').Path.TrimEnd('\')
    $fwCopied = 0; $fwReplaced = 0; $fwScheduled = 0; $fwSkipped = 0; $fwFailed = 0
    Get-ChildItem $fwSrcRoot -Recurse -File | ForEach-Object {
        $rel = $_.FullName.Substring($fwSrcRoot.Length + 1)
        $dst = Join-Path 'C:\Windows\System32\drivers' $rel
        $res = Install-ProtectedFile -Source $_.FullName -Destination $dst
        switch ($res.Status) {
            'UpToDate'          { $fwSkipped++ }
            'Copied'            { $fwCopied++ }
            'CopiedAfterAcl'    { $fwCopied++; Write-Host "[FW] Updated $rel (after Admin ACL)" }
            'ReplacedViaRename' { $fwReplaced++; $script:PendingFileReboot = $true; Write-Host "[FW] Replaced in-use $rel via atomic rename" }
            'ScheduledOnReboot' { $fwScheduled++; $script:PendingFileReboot = $true; Write-Host "[FW] Scheduled $rel for reboot replacement" }
            default             { $fwFailed++; $script:FileUpdateErrors++; Write-Warning "[ERROR][FW] Failed updating ${dst}: $($res.Error)" }
        }
    }
    Write-Host "[FW] Verified sheng firmware in System32\drivers (copied=$fwCopied replaced=$fwReplaced scheduled=$fwScheduled skipped=$fwSkipped failed=$fwFailed)"
}
Write-Ckpt 'STEP4_UMD'
if (Test-Path 'C:\WinSheng\umd') {
    $u64Copied = 0; $u64Replaced = 0; $u64Scheduled = 0; $u64Skipped = 0; $u64Failed = 0
    Get-ChildItem 'C:\WinSheng\umd' -File | ForEach-Object {
        $dst = Join-Path 'C:\Windows\System32' $_.Name
        $res = Install-ProtectedFile -Source $_.FullName -Destination $dst
        switch ($res.Status) {
            'UpToDate'          { $u64Skipped++ }
            'Copied'            { $u64Copied++; Write-Host "[UMD] Copied $($_.Name) -> System32" }
            'CopiedAfterAcl'    { $u64Copied++; Write-Host "[UMD] Copied $($_.Name) -> System32 (after Admin ACL)" }
            'ReplacedViaRename' { $u64Replaced++; $script:PendingFileReboot = $true; Write-Host "[UMD] Replaced in-use $($_.Name) in System32 via atomic rename (reboot recommended)" }
            'ScheduledOnReboot' { $u64Scheduled++; $script:PendingFileReboot = $true; Write-Host "[UMD] Scheduled $($_.Name) in System32 for reboot replacement" }
            default             { $u64Failed++; $script:FileUpdateErrors++; Write-Warning "[ERROR][UMD] Failed updating ${dst}: $($res.Error)" }
        }
    }
    if ($u64Failed -gt 0) { Write-Ckpt "STEP4_UMD64_FAIL count=$u64Failed" }
    $icd = 'C:\Windows\System32\freedreno_icd.aarch64.json'
    if (Test-Path $icd) {
        reg add "HKLM\SOFTWARE\Khronos\Vulkan\Drivers" /v $icd /t REG_DWORD /d 0 /f | Out-Null
    }
    $mft = 'C:\Windows\System32\WinQcomIrisMft.dll'
    if (Test-Path $mft) {
        Start-Process -FilePath 'C:\Windows\System32\regsvr32.exe' -ArgumentList '/s', $mft -Wait -NoNewWindow
        Write-Host "[MFT] Registered 64-bit WinQcomIrisMft.dll (SM8550 Iris v3 H.264/HEVC/VP9/AV1)"
    }
    Write-Host "[UMD] Verified 64-bit ARM64X D3D11/D3D12/Vulkan/OpenGL/Iris UMDs in System32 (copied=$u64Copied replaced=$u64Replaced scheduled=$u64Scheduled skipped=$u64Skipped failed=$u64Failed)"
}
if (Test-Path 'C:\WinSheng\umd_x86') {
    $u32Copied = 0; $u32Replaced = 0; $u32Scheduled = 0; $u32Skipped = 0; $u32Failed = 0
    Get-ChildItem 'C:\WinSheng\umd_x86' -File | ForEach-Object {
        $dst = Join-Path 'C:\Windows\SysWOW64' $_.Name
        $res = Install-ProtectedFile -Source $_.FullName -Destination $dst
        switch ($res.Status) {
            'UpToDate'          { $u32Skipped++ }
            'Copied'            { $u32Copied++; Write-Host "[UMD32] Copied $($_.Name) -> SysWOW64" }
            'CopiedAfterAcl'    { $u32Copied++; Write-Host "[UMD32] Copied $($_.Name) -> SysWOW64 (after Admin ACL)" }
            'ReplacedViaRename' { $u32Replaced++; $script:PendingFileReboot = $true; Write-Host "[UMD32] Replaced in-use $($_.Name) in SysWOW64 via atomic rename (reboot recommended)" }
            'ScheduledOnReboot' { $u32Scheduled++; $script:PendingFileReboot = $true; Write-Host "[UMD32] Scheduled $($_.Name) in SysWOW64 for reboot replacement" }
            default             { $u32Failed++; $script:FileUpdateErrors++; Write-Warning "[ERROR][UMD32] Failed updating ${dst}: $($res.Error)" }
        }
    }
    if ($u32Failed -gt 0) { Write-Ckpt "STEP4_UMD32_FAIL count=$u32Failed" }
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
    Write-Host "[UMD] Verified 32-bit x86 WOW64 D3D11/D3D12/Vulkan/OpenGL/Iris UMDs in SysWOW64 (copied=$u32Copied replaced=$u32Replaced scheduled=$u32Scheduled skipped=$u32Skipped failed=$u32Failed)"
}

# Ensure no debug UMD logging toggle is left active in production
Remove-Item 'C:\Users\Public\umd.log.enable' -Force -ErrorAction SilentlyContinue
Remove-Item 'C:\ProgramData\topaz\umd.log.enable' -Force -ErrorAction SilentlyContinue

# 4. Only run pnputil /add-driver /install if any present PnP device actually has a problem (WinPE already injected all 13 drivers)
Write-Ckpt "STEP5_PNPCHECK"
$probDevs = @(Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue | Where-Object {
    ($_.Status -eq 'Error') -or ($null -ne $_.Problem -and ([string]$_.Problem -ne 'CM_PROB_NONE') -and ([string]$_.Problem -ne '0'))
})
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

# 4b. Hard-disable WCN7850 PCIe ASPM, D3Cold, Directed Power Transition, NDIS Idle Power Down,
#     WoWLAN D3, and PCIe FLR Recovery (prevents Wi-Fi disconnects / hangs requiring reboot)
Write-Ckpt "STEP5C_WCN7850_PM"
$wcnPmScript = 'C:\WinSheng\FixWcn7850PciePm.ps1'
if (Test-Path $wcnPmScript) {
    Write-Host "[WIFI] Hardening WCN7850 PCIe/NDIS power management ($wcnPmScript)..."
    try {
        & $wcnPmScript -NoReboot
        Write-Host "[WIFI] WCN7850 PCIe/NDIS power management hardened (exit=$LASTEXITCODE)."
        if ((Test-Path -LiteralPath 'C:\Users\Public\wcn7850_pm_fix.log') -and
            (Select-String -Path 'C:\Users\Public\wcn7850_pm_fix.log' -Pattern 'WCN7850_REBOOT_REQUIRED=1' -Quiet -ErrorAction SilentlyContinue)) {
            $script:PendingFileReboot = $true
            Write-Host "[WIFI] WCN7850 registry settings were updated; one reboot is required for Wi-Fi hardening to take effect."
        }
    } catch {
        Write-Ckpt "STEP5C_WCN7850_ERR $($_.Exception.Message)"
        Write-Warning "[WARN] FixWcn7850PciePm.ps1 failed (continuing init): $($_.Exception.Message)"
    }
} else {
    Write-Host "[WARN] FixWcn7850PciePm.ps1 not found at $wcnPmScript"
}

# 4b2. Disable aggressive D3 idle power-off on BLE GATT HID peripherals (mice/keyboards,
#      UUID 00001812) and WCN7850 BT radio so BLE mice never freeze/stutter after brief idle
Write-Ckpt "STEP5C2_BT_BLE_HID_PM"
try {
    $btPmUpdated = 0
    $wmiPmList = @(Get-CimInstance -Namespace root\wmi -ClassName MSPower_DeviceEnable -ErrorAction SilentlyContinue |
        Where-Object {
            $_.Enable -eq $true -and (
                $_.InstanceName -like 'BTHLEDevice\{00001812-*' -or
                $_.InstanceName -like 'ACPI\QCOM85B0*'
            )
        })
    foreach ($wmiPm in $wmiPmList) {
        try {
            $wmiPm.Enable = $false
            Set-CimInstance -InputObject $wmiPm -ErrorAction Stop | Out-Null
            $btPmUpdated++
        } catch {}
    }
    $bleHidRoot = 'HKLM:\SYSTEM\CurrentControlSet\Enum\BTHLEDevice'
    if (Test-Path -LiteralPath $bleHidRoot) {
        Get-ChildItem -LiteralPath $bleHidRoot -ErrorAction SilentlyContinue |
            Where-Object { $_.PSChildName -like '{00001812-*' } |
            ForEach-Object {
                Get-ChildItem -LiteralPath $_.PSPath -ErrorAction SilentlyContinue | ForEach-Object {
                    $dpKey = Join-Path $_.PSPath 'Device Parameters'
                    try {
                        if (-not (Test-Path -LiteralPath $dpKey)) {
                            New-Item -Path $dpKey -Force | Out-Null
                        }
                        New-ItemProperty -Path $dpKey -Name 'EnhancedPowerManagementEnabled' -Value 0 -PropertyType DWord -Force | Out-Null
                        New-ItemProperty -Path $dpKey -Name 'AllowIdleIrpInD3' -Value 0 -PropertyType DWord -Force | Out-Null
                        $btPmUpdated++
                    } catch {}
                }
            }
    }
    Write-Host "[BT] Disabled D3 idle suspend on BLE HID peripherals and WCN7850 BT radio (updates=$btPmUpdated)."
} catch {
    Write-Warning "[WARN] BLE HID power-management hardening skipped: $($_.Exception.Message)"
}

# 4c. Enable Windows Adaptive Brightness on first-time init (preserve user toggle on upgrades)
#     and sync active power plan VIDEONORMALLEVEL to current monitor brightness so powercfg /setactive
#     never causes a brightness mismatch/oscillation.
$prevInitDone = $false
try {
    if (Test-Path -LiteralPath $CkptLog) {
        $prevInitDone = [bool](Select-String -Path $CkptLog -Pattern 'STEP9_DONE' -Quiet -ErrorAction SilentlyContinue)
    }
} catch {}
try {
    $curBri = (Get-CimInstance -Namespace root/wmi -ClassName WmiMonitorBrightness -ErrorAction SilentlyContinue | Select-Object -First 1).CurrentBrightness
    if ($null -ne $curBri -and [int]$curBri -ge 0 -and [int]$curBri -le 100) {
        & powercfg /setacvalueindex SCHEME_CURRENT SUB_VIDEO VIDEONORMALLEVEL ([int]$curBri) | Out-Null
        & powercfg /setdcvalueindex SCHEME_CURRENT SUB_VIDEO VIDEONORMALLEVEL ([int]$curBri) | Out-Null
    }
} catch {}
if (-not $prevInitDone) {
    & powercfg /setacvalueindex SCHEME_CURRENT SUB_VIDEO ADAPTBRIGHT 1 | Out-Null
    & powercfg /setdcvalueindex SCHEME_CURRENT SUB_VIDEO ADAPTBRIGHT 1 | Out-Null
    Write-Host "[ALS] Enabled Windows Adaptive Brightness (ADAPTBRIGHT=1 on AC & DC)."
} else {
    Write-Host "[ALS] Preserved existing user Adaptive Brightness setting on upgrade."
}
& powercfg /setactive SCHEME_CURRENT | Out-Null

# 4d. Keep SM8550 USB3 DWC3 xHCI Host Controller out of broken S0 D3/D2 idle and disable U1/U2 LPM
#     (matches sm8550.dtsi dis-u1-entry-quirk/dis-u2-entry-quirk; without a Qualcomm PDC wake driver,
#     dropping URS0/xHCI/RootHub into runtime D3 stalls hotplug and post-boot GPIO 11 orientation flips)
Write-Ckpt "STEP5D_USB3_PM"
& powercfg /setacvalueindex SCHEME_CURRENT 2a737441-1930-4402-8d77-b2bebba308a3 48e6b7a6-50f5-4782-a5d4-53bb8f07e226 0 | Out-Null
& powercfg /setdcvalueindex SCHEME_CURRENT 2a737441-1930-4402-8d77-b2bebba308a3 48e6b7a6-50f5-4782-a5d4-53bb8f07e226 0 | Out-Null
& powercfg /setactive SCHEME_CURRENT | Out-Null
reg add "HKLM\SYSTEM\CurrentControlSet\Control\usbflags" /v DisableHCS0Idle /t REG_DWORD /d 1 /f | Out-Null
reg add "HKLM\SYSTEM\CurrentControlSet\Services\USB\Parameters" /v DisableLPM /t REG_DWORD /d 1 /f | Out-Null
reg add "HKLM\SYSTEM\CurrentControlSet\Services\USBHUB3\Parameters" /v DisableLPM /t REG_DWORD /d 1 /f | Out-Null
$usbWdfTotal = 0; $usbWdfOk = 0
$usbD3Total  = 0; $usbD3Ok  = 0
foreach ($usbNode in @(
    'HKLM:\SYSTEM\CurrentControlSet\Enum\ACPI\QCOM0C8B\*',
    'HKLM:\SYSTEM\CurrentControlSet\Enum\URS\VEN_QCOM&DEV_0C8B*\*',
    'HKLM:\SYSTEM\CurrentControlSet\Enum\USB\ROOT_HUB30\*'
)) {
    Get-Item -Path $usbNode -ErrorAction SilentlyContinue | ForEach-Object {
        $usbWdfTotal++
        $dp  = Join-Path $_.PSPath 'Device Parameters'
        $wdf = Join-Path $dp 'WDF'
        if (-not (Test-Path -LiteralPath $wdf)) { New-Item -Path $wdf -Force -ErrorAction SilentlyContinue | Out-Null }
        New-ItemProperty -LiteralPath $wdf -Name IdleInWorkingState -PropertyType DWord -Value 0 -Force -ErrorAction SilentlyContinue | Out-Null
        New-ItemProperty -LiteralPath $wdf -Name WdfDirectedPowerTransitionEnable -PropertyType DWord -Value 0 -Force -ErrorAction SilentlyContinue | Out-Null
        $vWdf = (Get-ItemProperty -LiteralPath $wdf -Name IdleInWorkingState -ErrorAction SilentlyContinue).IdleInWorkingState
        if ($vWdf -eq 0) { $usbWdfOk++ } else { Write-Warning "[WARN][USB3] Failed setting IdleInWorkingState=0 at $wdf" }

        # Unconditionally disable D3Cold on both Device Parameters and GUID_PCI_DEVICE_PARAMETERS
        New-ItemProperty -LiteralPath $dp -Name D3ColdSupported -PropertyType DWord -Value 0 -Force -ErrorAction SilentlyContinue | Out-Null
        $d3 = Join-Path $dp 'e5b3b5ac-9725-4f78-963f-03dfb1d828c7'
        if (-not (Test-Path -LiteralPath $d3)) { New-Item -Path $d3 -Force -ErrorAction SilentlyContinue | Out-Null }
        $usbD3Total++
        New-ItemProperty -LiteralPath $d3 -Name D3ColdSupported -PropertyType DWord -Value 0 -Force -ErrorAction SilentlyContinue | Out-Null
        $vD3 = (Get-ItemProperty -LiteralPath $d3 -Name D3ColdSupported -ErrorAction SilentlyContinue).D3ColdSupported
        if ($vD3 -eq 0) { $usbD3Ok++ } else { Write-Warning "[WARN][USB3] Failed setting D3ColdSupported=0 at $d3" }
    }
}
$vHcIdle  = (Get-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Control\usbflags' -Name DisableHCS0Idle -ErrorAction SilentlyContinue).DisableHCS0Idle
$vUsbLpm  = (Get-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Services\USB\Parameters' -Name DisableLPM -ErrorAction SilentlyContinue).DisableLPM
$vHub3Lpm = (Get-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Services\USBHUB3\Parameters' -Name DisableLPM -ErrorAction SilentlyContinue).DisableLPM
Write-Ckpt "STEP5D_USB3_VERIFY hcIdle=$vHcIdle usbLpm=$vUsbLpm hub3Lpm=$vHub3Lpm wdf=$usbWdfOk/$usbWdfTotal d3=$usbD3Ok/$usbD3Total"
Write-Host "[USB3] Verified USB3 PM hardening: DisableHCS0Idle=$vHcIdle USB\DisableLPM=$vUsbLpm USBHUB3\DisableLPM=$vHub3Lpm WDF=$usbWdfOk/$usbWdfTotal D3Cold=$usbD3Ok/$usbD3Total"
if (($vHcIdle -ne 1) -or ($vHub3Lpm -ne 1) -or ($usbWdfTotal -gt 0 -and $usbWdfOk -lt $usbWdfTotal)) {
    Write-Warning "[WARN][USB3] One or more USB3 PM registry keys failed verification; check permissions."
}

# 4e. Pin ALL non-boot Android UFS LUNs (LUN 1..5) persistently Offline+ReadOnly via
#     IOCTL_DISK_SET_DISK_ATTRIBUTES (Persist=TRUE), then switch SanPolicy to OnlineAll (1)
#     and ensure MountMgr automount is enabled so fixed-media USB drives/SSDs auto-mount
#     online+writable without exposing Android UFS firmware partitions.
#     NOTE: Wait for complete UFS LUN enumeration (all 5 non-boot LUNs on SM8550 sheng, or
#     stable multi-LUN count) so an early-boot partial snapshot can NEVER prematurely unlock OnlineAll.
Write-Ckpt "STEP5E_SAN_USB"
try {
    $expectedNonBootLuns = 5
    $ufsAll = @()
    $ufsNonBoot = @()
    $prevCount = -1
    $stableTicks = 0
    for ($waitTry = 0; $waitTry -lt 20; $waitTry++) {
        if ($waitTry -eq 3 -or $waitTry -eq 10) {
            Update-HostStorageCache -ErrorAction SilentlyContinue
        }
        $allDisks = @(Get-Disk -ErrorAction SilentlyContinue)
        $ufsAll = @($allDisks | Where-Object { ($_.BusType -eq 'UFS') -or ($_.BusType -eq 19) })
        $ufsNonBoot = @($ufsAll | Where-Object { (-not $_.IsBoot) -and (-not $_.IsSystem) })
        if ($ufsNonBoot.Count -ge $expectedNonBootLuns) {
            if ($ufsNonBoot.Count -eq $prevCount) {
                $stableTicks++
                if ($stableTicks -ge 1) { break }
            } else {
                $prevCount = $ufsNonBoot.Count
                $stableTicks = 0
            }
        }
        Start-Sleep -Seconds 1
    }

    $ufsPinned = 0
    foreach ($d in $ufsNonBoot) {
        $diskNum = [int]$d.Number
        $persistOk = $false
        $rc = [WinSheng.InitNativeOps]::SetDiskOfflineReadOnlyPersist($diskNum)
        if ($rc -eq 0) {
            $persistOk = $true
        } else {
            Write-Warning "[WARN][SAN] SetDiskOfflineReadOnlyPersist(Disk $diskNum) win32=$rc; trying diskpart fallback"
            try {
                $dpOut = @("select disk $diskNum", "offline disk", "attributes disk set readonly") | diskpart 2>&1
                if ($LASTEXITCODE -eq 0) { $persistOk = $true }
                else { Write-Warning "[WARN][SAN] diskpart fallback failed for Disk $diskNum (rc=$LASTEXITCODE)" }
            } catch {}
        }
        [int64]$attrs = 0
        $grc = [WinSheng.InitNativeOps]::GetDiskAttributes($diskNum, [ref]$attrs)
        $bothSet = ($grc -eq 0) -and (($attrs -band 3) -eq 3)
        if ($persistOk -and $bothSet) {
            $ufsPinned++
        } else {
            Write-Warning "[WARN][SAN] Disk $diskNum pin verification failed: persistOk=$persistOk setRc=$rc getRc=$grc attrs=0x$($attrs.ToString('X'))"
        }
    }

    if ($ufsNonBoot.Count -gt 0) {
        Update-HostStorageCache -ErrorAction SilentlyContinue
        Start-Sleep -Milliseconds 300
    }

    # Re-enumerate after cache refresh to confirm no extra unpinned non-boot UFS LUN appeared
    $ufsNonBootAfter = @(Get-Disk -ErrorAction SilentlyContinue | Where-Object { (($_.BusType -eq 'UFS') -or ($_.BusType -eq 19)) -and (-not $_.IsBoot) -and (-not $_.IsSystem) })
    $allNonBootCount = [math]::Max($ufsNonBoot.Count, $ufsNonBootAfter.Count)
    $completeUfsInventory = ($allNonBootCount -ge $expectedNonBootLuns) -and ($ufsPinned -eq $allNonBootCount)
    $preserveExistingUpgrade = ($prevSanPolicy -eq 1) -and ($allNonBootCount -gt 0) -and ($ufsPinned -eq $allNonBootCount)

    $activeSanPolicy = if ($prevSanPolicy -eq 1) { 1 } else { 4 }
    if ($completeUfsInventory -or $preserveExistingUpgrade) {
        $regOk = $false
        & reg.exe add "HKLM\SYSTEM\CurrentControlSet\Services\partmgr\Parameters" /v SanPolicy /t REG_DWORD /d 1 /f 2>&1 | Out-Null
        if ($LASTEXITCODE -eq 0) { $regOk = $true }
        $liveOk = $false
        try {
            Set-StorageSetting -NewDiskPolicy OnlineAll -ErrorAction Stop
            $liveOk = $true
        } catch {
            "san policy=OnlineAll" | diskpart 2>&1 | Out-Null
            if ($LASTEXITCODE -eq 0) { $liveOk = $true }
        }
        $curSanReg = (Get-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Services\partmgr\Parameters' -Name SanPolicy -ErrorAction SilentlyContinue).SanPolicy
        if ($regOk -and $curSanReg -eq 1) {
            $activeSanPolicy = 1
            Write-Host "[SAN] Pinned $ufsPinned/$allNonBootCount non-boot UFS LUNs persistently Offline+ReadOnly (IOCTL verified); SanPolicy=1 (OnlineAll, live=$liveOk) active for USB fixed disks."
        } else {
            $activeSanPolicy = [int]$curSanReg
            $script:CriticalErrors++
            Write-Warning "[WARN][SAN] Failed verifying SanPolicy=1 write (regOk=$regOk curSanReg=$curSanReg liveOk=$liveOk)."
        }
    } else {
        # Ensure restrictive fallback if UFS LUNs could not be fully verified
        & reg.exe add "HKLM\SYSTEM\CurrentControlSet\Services\partmgr\Parameters" /v SanPolicy /t REG_DWORD /d 4 /f 2>&1 | Out-Null
        $activeSanPolicy = 4
        $script:CriticalErrors++
        Write-Warning "[WARN][SAN] Kept SanPolicy=4 (OfflineInternal) because non-boot UFS pin count was $ufsPinned/$allNonBootCount (expected >= $expectedNonBootLuns)."
    }
    $script:ActiveSanPolicy = $activeSanPolicy
    $script:UfsPinnedSummary = "$ufsPinned/$allNonBootCount"

    # Ensure MountMgr automount is enabled (never run automount scrub which forgets existing mount points)
    $noAutoMount = (Get-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Services\mountmgr' -Name NoAutoMount -ErrorAction SilentlyContinue).NoAutoMount
    if ($null -ne $noAutoMount -and [int]$noAutoMount -ne 0) {
        Write-Host "[SAN] MountMgr NoAutoMount=$noAutoMount detected; enabling automount so external USB drives receive drive letters..."
        & reg.exe add "HKLM\SYSTEM\CurrentControlSet\Services\mountmgr" /v NoAutoMount /t REG_DWORD /d 0 /f 2>&1 | Out-Null
        "automount enable" | diskpart 2>&1 | Out-Null
    }

    # Safely bring policy-offline attached USB drives online (skipping signature collisions / hardware errors / boot disks)
    $usbOnlined = 0
    $usbDisks = @(Get-Disk -ErrorAction SilentlyContinue | Where-Object { (($_.BusType -eq 'USB') -or ($_.BusType -eq 7)) -and (-not $_.IsBoot) -and (-not $_.IsSystem) })
    foreach ($u in $usbDisks) {
        try {
            $reason = [string]$u.OfflineReason
            if ($u.IsOffline) {
                if ($reason -match 'Signature|Collision|Redundant|Error|Boot') {
                    Write-Warning "[WARN][SAN] Skipping USB Disk $($u.Number) (OfflineReason=$reason) to avoid destructive repair."
                    continue
                }
                if ($u.IsReadOnly) {
                    Set-Disk -Number $u.Number -IsReadOnly $false -ErrorAction Stop
                }
                Set-Disk -Number $u.Number -IsOffline $false -ErrorAction Stop
                $uCheck = Get-Disk -Number $u.Number -ErrorAction Stop
                if (-not $uCheck.IsOffline) {
                    $usbOnlined++
                    Write-Host "[SAN] Brought USB Disk $($u.Number) ($($u.FriendlyName)) online."
                    # Assign drive letter to basic data partitions that lack any access path and do not have NoDefaultDriveLetter
                    $parts = @(Get-Partition -DiskNumber $u.Number -ErrorAction SilentlyContinue | Where-Object {
                        ($_.Type -in @('Basic', 'IFS')) -and
                        (-not $_.NoDefaultDriveLetter) -and
                        (-not $_.DriveLetter) -and
                        ((-not $_.AccessPaths) -or ($_.AccessPaths.Count -le 1))
                    })
                    foreach ($pt in $parts) {
                        try {
                            Add-PartitionAccessPath -DiskNumber $u.Number -PartitionNumber $pt.PartitionNumber -AssignDriveLetter -ErrorAction Stop
                        } catch {}
                    }
                }
            }
        } catch {
            Write-Warning "[WARN][SAN] Could not bring USB Disk $($u.Number) online: $($_.Exception.Message)"
        }
    }
    Write-Ckpt "STEP5E_SAN_USB_DONE ufsPinned=$ufsPinned/$allNonBootCount sanPolicy=$activeSanPolicy usbOnlined=$usbOnlined noAutoMount=$noAutoMount"
} catch {
    $script:CriticalErrors++
    Write-Ckpt "STEP5E_SAN_USB_ERR $($_.Exception.Message)"
    Write-Warning "[WARN][SAN] USB/SAN setup encountered an error (continuing): $($_.Exception.Message)"
}

# 4f. Register unified bottom-right ShengControlCenter (WinUI 3) or fallback ShengSurfaceMode tray utility
#     (Display/scaling, Pro EQ/DSP, Per-game DXVK & zero-reboot OpenGL switcher, FPS HUD, Pen & Keyboard)
Write-Ckpt "STEP5F_SURFACE_MODE"
try {
    $ccDir = 'C:\WinSheng\tools\surface-mode-winui3'
    $ccExe = Join-Path $ccDir 'ShengControlCenter.exe'
    $smDir = 'C:\WinSheng\tools\surface-mode'
    $smSrc = Join-Path $smDir 'ShengSurfaceMode.cs'
    $smExe = Join-Path $smDir 'ShengSurfaceMode.exe'
    $smSha = Join-Path $smDir 'ShengSurfaceMode.cs.sha256'
    $smVbs = Join-Path $smDir 'Run-SurfaceMode.vbs'
    $smTask = 'Sheng M80p Surface Mode'

    if (Test-Path -LiteralPath $ccExe) {
        $existingTask = Get-ScheduledTask -TaskName $smTask -ErrorAction SilentlyContinue
        if ($existingTask -and $existingTask.State -eq 'Running') {
            Stop-ScheduledTask -TaskName $smTask -ErrorAction SilentlyContinue
        }
        Get-Process ShengSurfaceMode,ShengControlCenter,PresentMon -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
        Start-Sleep -Milliseconds 300

        # Locale-independent BUILTIN\Users (S-1-5-32-545) with Highest RunLevel (zero-UAC)
        $usersGroup  = (New-Object System.Security.Principal.SecurityIdentifier('S-1-5-32-545')).Translate([System.Security.Principal.NTAccount]).Value
        $smTrigger   = New-ScheduledTaskTrigger -AtLogOn
        $smPrincipal = New-ScheduledTaskPrincipal -GroupId $usersGroup -RunLevel Highest
        $smAction    = New-ScheduledTaskAction -Execute $ccExe -WorkingDirectory $ccDir
        $smSettings  = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit ([timespan]::Zero) -MultipleInstances IgnoreNew -RestartInterval (New-TimeSpan -Minutes 1) -RestartCount 5
        Register-ScheduledTask -TaskName $smTask -Trigger $smTrigger -Action $smAction -Principal $smPrincipal -Settings $smSettings -Force -ErrorAction Stop | Out-Null
        Write-Host "[TRAY] Registered WinUI 3 Control Center logon task '$smTask' for $usersGroup -> $ccExe"
        Write-Ckpt "STEP5F_SURFACE_MODE_OK mode=winui3"
        if ($NoReboot -and (Get-Process explorer -ErrorAction SilentlyContinue)) {
            Start-ScheduledTask -TaskName $smTask -ErrorAction SilentlyContinue
        }
    } elseif ((Test-Path -LiteralPath $smSrc) -or (Test-Path -LiteralPath $smExe)) {
        $needBuild = $false
        $srcHash = $null
        if (Test-Path -LiteralPath $smSrc) {
            $csListForHash = @(Get-ChildItem -LiteralPath $smDir -Filter '*.cs' | Sort-Object Name)
            $hashParts = @()
            foreach ($cf in $csListForHash) {
                $hashParts += ($cf.Name + ':' + (Get-FileHash -LiteralPath $cf.FullName -Algorithm SHA256).Hash)
            }
            $srcHash = ($hashParts -join ';') + ';arm64manifest_v1'
            $prevHash = if (Test-Path -LiteralPath $smSha) { (Get-Content -LiteralPath $smSha -Raw -ErrorAction SilentlyContinue).Trim() } else { '' }
            if ((-not (Test-Path -LiteralPath $smExe)) -or ($prevHash -ne $srcHash)) {
                $needBuild = $true
            }
        }

        if ($needBuild) {
            $csc = 'C:\Windows\Microsoft.NET\FrameworkArm64\v4.0.30319\csc.exe'
            if (-not (Test-Path -LiteralPath $csc)) {
                $csc = 'C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe'
            }
            if (Test-Path -LiteralPath $csc) {
                $existingTask = Get-ScheduledTask -TaskName $smTask -ErrorAction SilentlyContinue
                if ($existingTask -and $existingTask.State -eq 'Running') {
                    Stop-ScheduledTask -TaskName $smTask -ErrorAction SilentlyContinue
                }
                Get-Process ShengSurfaceMode -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
                Start-Sleep -Milliseconds 300
                $tmpExe = Join-Path $smDir 'ShengSurfaceMode.new.exe'
                Remove-Item -LiteralPath $tmpExe -Force -ErrorAction SilentlyContinue
                $smManifest = Join-Path $smDir 'arm64-preferred.manifest'
                $smManifestXml = @(
                    '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>',
                    '<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0" xmlns:asmv3="urn:schemas-microsoft-com:asm.v3">',
                    '  <assemblyIdentity version="1.0.0.0" name="Sheng.SurfaceMode.App"/>',
                    '  <trustInfo xmlns="urn:schemas-microsoft-com:asm.v2">',
                    '    <security><requestedPrivileges xmlns="urn:schemas-microsoft-com:asm.v3">',
                    '      <requestedExecutionLevel level="asInvoker" uiAccess="false"/>',
                    '    </requestedPrivileges></security>',
                    '  </trustInfo>',
                    '  <asmv3:application><asmv3:windowsSettings xmlns="http://schemas.microsoft.com/SMI/2024/WindowsSettings">',
                    '    <supportedArchitectures>arm64 amd64</supportedArchitectures>',
                    '  </asmv3:windowsSettings></asmv3:application>',
                    '</assembly>'
                ) -join "`r`n"
                Set-Content -LiteralPath $smManifest -Value $smManifestXml -Encoding UTF8
                $csFiles = @(Get-ChildItem -LiteralPath $smDir -Filter '*.cs' | Sort-Object Name | ForEach-Object { $_.FullName })
                if ($csFiles.Count -eq 0) { $csFiles = @($smSrc) }
                $cscOut = & $csc /nologo /platform:anycpu "/win32manifest:$smManifest" /target:winexe /codepage:65001 /reference:System.Windows.Forms.dll /reference:System.Drawing.dll "/out:$tmpExe" @csFiles 2>&1
                if ($LASTEXITCODE -eq 0 -and (Test-Path -LiteralPath $tmpExe)) {
                    try {
                        Move-Item -LiteralPath $tmpExe -Destination $smExe -Force -ErrorAction Stop
                        Set-Content -LiteralPath $smSha -Value $srcHash -Encoding Ascii -NoNewline
                        Write-Host "[TRAY] Built unified ShengSurfaceMode.exe from source."
                    } catch {
                        Remove-Item -LiteralPath $tmpExe -Force -ErrorAction SilentlyContinue
                        Write-Warning "[WARN][TRAY] Failed replacing ShengSurfaceMode.exe (file locked?): $($_.Exception.Message)"
                    }
                } else {
                    Remove-Item -LiteralPath $tmpExe -Force -ErrorAction SilentlyContinue
                    Write-Warning "[WARN][TRAY] csc.exe build failed (rc=$LASTEXITCODE): $($cscOut -join ' ')"
                }
            } else {
                Write-Warning "[WARN][TRAY] .NET csc.exe not found; cannot compile ShengSurfaceMode.cs"
            }
        }

        if (Test-Path -LiteralPath $smExe) {
            $vbsBody = @(
                'Option Explicit',
                'Dim shell, fso, exePath',
                'Set shell = CreateObject("WScript.Shell")',
                'Set fso = CreateObject("Scripting.FileSystemObject")',
                'exePath = fso.GetParentFolderName(WScript.ScriptFullName) & "\ShengSurfaceMode.exe"',
                'WScript.Quit shell.Run("""" & exePath & """", 0, True)'
            ) -join "`r`n"
            Set-Content -LiteralPath $smVbs -Value $vbsBody -Encoding Ascii

            # Locale-independent BUILTIN\Users (S-1-5-32-545) with Highest RunLevel (zero-UAC)
            # so posture switching (PNP0C60 + HKLM SlatePolicy) works directly from the tray menu.
            $usersGroup = (New-Object System.Security.Principal.SecurityIdentifier('S-1-5-32-545')).Translate([System.Security.Principal.NTAccount]).Value
            $smTrigger   = New-ScheduledTaskTrigger -AtLogOn
            $smPrincipal = New-ScheduledTaskPrincipal -GroupId $usersGroup -RunLevel Highest
            $smAction    = New-ScheduledTaskAction -Execute "$env:SystemRoot\System32\wscript.exe" -Argument "//B //Nologo `"$smVbs`""
            $smSettings  = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit ([timespan]::Zero) -MultipleInstances IgnoreNew -RestartInterval (New-TimeSpan -Minutes 1) -RestartCount 5
            Register-ScheduledTask -TaskName $smTask -Trigger $smTrigger -Action $smAction -Principal $smPrincipal -Settings $smSettings -Force -ErrorAction Stop | Out-Null
            Write-Host "[TRAY] Registered auto-start logon task '$smTask' for $usersGroup -> $smExe"
            Write-Ckpt "STEP5F_SURFACE_MODE_OK built=$needBuild"
            if ($NoReboot -and (Get-Process explorer -ErrorAction SilentlyContinue)) {
                Start-ScheduledTask -TaskName $smTask -ErrorAction SilentlyContinue
            }
        }
    } else {
        Write-Ckpt "STEP5F_SURFACE_MODE_SKIP"
    }
} catch {
    Write-Ckpt "STEP5F_SURFACE_MODE_ERR $($_.Exception.Message)"
    Write-Warning "[WARN][TRAY] ShengSurfaceMode setup failed (continuing): $($_.Exception.Message)"
}

# 4f2. Build & auto-register Xiaomi Focus Pen (M80p) pairing, pressure bridge, side buttons, and dock tools
Write-Ckpt "STEP5F2_PEN_TOOLS"
try {
    $penDir = 'C:\WinSheng\tools\pen'
    if (Test-Path -LiteralPath $penDir) {
        $fwDir = 'C:\Windows\Microsoft.NET\FrameworkArm64\v4.0.30319'
        if (-not (Test-Path -LiteralPath (Join-Path $fwDir 'csc.exe'))) {
            $fwDir = 'C:\Windows\Microsoft.NET\Framework64\v4.0.30319'
        }
        $cscPen = Join-Path $fwDir 'csc.exe'
        $winMeta = 'C:\Windows\System32\WinMetadata'
        $penManifest = Join-Path $penDir 'arm64-preferred.manifest'
        $penManifestXml = @(
            '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>',
            '<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0" xmlns:asmv3="urn:schemas-microsoft-com:asm.v3">',
            '  <assemblyIdentity version="1.0.0.0" name="Sheng.M80p.App"/>',
            '  <trustInfo xmlns="urn:schemas-microsoft-com:asm.v2">',
            '    <security><requestedPrivileges xmlns="urn:schemas-microsoft-com:asm.v3">',
            '      <requestedExecutionLevel level="asInvoker" uiAccess="false"/>',
            '    </requestedPrivileges></security>',
            '  </trustInfo>',
            '  <asmv3:application><asmv3:windowsSettings xmlns="http://schemas.microsoft.com/SMI/2024/WindowsSettings">',
            '    <supportedArchitectures>arm64 amd64</supportedArchitectures>',
            '  </asmv3:windowsSettings></asmv3:application>',
            '</assembly>'
        ) -join "`r`n"
        Set-Content -LiteralPath $penManifest -Value $penManifestXml -Encoding UTF8

        $penBuildSpecs = @(
            @{
                Src = 'M80pPressureBridge.cs'
                Exe = 'M80pPressureBridge.exe'
                Args = @('/nologo', '/platform:anycpu', "/win32manifest:$penManifest", '/target:winexe')
            },
            @{
                Src = 'M80pPenButtons.cs'
                Exe = 'M80pPenButtons.exe'
                Args = @('/nologo', '/platform:anycpu', "/win32manifest:$penManifest", '/target:winexe', '/reference:System.Windows.Forms.dll')
            },
            @{
                Src = 'M80pPenDock.cs'
                Exe = 'M80pPenDock.exe'
                Args = @(
                    '/nologo', '/platform:anycpu', "/win32manifest:$penManifest", '/target:winexe', '/codepage:65001',
                    "/r:$fwDir\System.Runtime.dll",
                    "/r:$fwDir\System.Runtime.InteropServices.WindowsRuntime.dll",
                    "/r:$fwDir\System.Runtime.WindowsRuntime.dll",
                    "/r:$winMeta\Windows.Foundation.winmd",
                    "/r:$winMeta\Windows.Data.winmd",
                    "/r:$winMeta\Windows.UI.winmd",
                    "/r:$winMeta\Windows.Devices.winmd",
                    "/r:$winMeta\Windows.Storage.winmd"
                )
            },
            @{
                Src = 'FindFocusPen.cs'
                Exe = 'FindFocusPen.exe'
                Args = @(
                    '/nologo', '/platform:anycpu', "/win32manifest:$penManifest", '/codepage:65001', '/reference:System.Windows.Forms.dll',
                    "/r:$fwDir\System.Runtime.dll",
                    "/r:$fwDir\System.Runtime.InteropServices.WindowsRuntime.dll",
                    "/r:$fwDir\System.Runtime.WindowsRuntime.dll",
                    "/r:$winMeta\Windows.Foundation.winmd",
                    "/r:$winMeta\Windows.Devices.winmd"
                )
            },
            @{
                Src = 'ReadPenBattery.cs'
                Exe = 'ReadPenBattery.exe'
                Args = @(
                    '/nologo', '/platform:anycpu', "/win32manifest:$penManifest",
                    "/r:$fwDir\System.Runtime.dll",
                    "/r:$fwDir\System.Runtime.InteropServices.WindowsRuntime.dll",
                    "/r:$fwDir\System.Runtime.WindowsRuntime.dll",
                    "/r:$winMeta\Windows.Foundation.winmd",
                    "/r:$winMeta\Windows.Devices.winmd",
                    "/r:$winMeta\Windows.Storage.winmd"
                )
            }
        )

        $penBuilt = 0
        foreach ($spec in $penBuildSpecs) {
            $srcPath = Join-Path $penDir $spec.Src
            $exePath = Join-Path $penDir $spec.Exe
            $shaPath = "$srcPath.sha256"
            $needPenBuild = $false
            $srcHash = $null
            if (Test-Path -LiteralPath $srcPath) {
                $srcHash = (Get-FileHash -LiteralPath $srcPath -Algorithm SHA256).Hash + ':arm64manifest_v1'
                $prevHash = if (Test-Path -LiteralPath $shaPath) { (Get-Content -LiteralPath $shaPath -Raw -ErrorAction SilentlyContinue).Trim() } else { '' }
                if ((-not (Test-Path -LiteralPath $exePath)) -or ($prevHash -ne $srcHash)) {
                    $needPenBuild = $true
                }
            }
            if ($needPenBuild -and (Test-Path -LiteralPath $cscPen)) {
                $procBase = [System.IO.Path]::GetFileNameWithoutExtension($spec.Exe)
                Get-Process -Name $procBase -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
                Start-Sleep -Milliseconds 150
                $tmpOut = "$exePath.new"
                Remove-Item -LiteralPath $tmpOut -Force -ErrorAction SilentlyContinue
                $cArgs = @($spec.Args) + @("/out:$tmpOut", $srcPath)
                $cOut = & $cscPen @cArgs 2>&1
                if ($LASTEXITCODE -eq 0 -and (Test-Path -LiteralPath $tmpOut)) {
                    try {
                        Move-Item -LiteralPath $tmpOut -Destination $exePath -Force -ErrorAction Stop
                        Set-Content -LiteralPath $shaPath -Value $srcHash -Encoding Ascii -NoNewline
                        $penBuilt++
                        Write-Host "[PEN] Built $($spec.Exe) from source."
                    } catch {
                        Remove-Item -LiteralPath $tmpOut -Force -ErrorAction SilentlyContinue
                        Write-Warning "[WARN][PEN] Failed replacing $($spec.Exe) (file locked?): $($_.Exception.Message)"
                    }
                } else {
                    Remove-Item -LiteralPath $tmpOut -Force -ErrorAction SilentlyContinue
                    Write-Warning "[WARN][PEN] Failed to compile $($spec.Src) (rc=$LASTEXITCODE): $($cOut -join ' ')"
                }
            }
        }

        # Ensure silent VBS launcher exists
        $penVbs = Join-Path $penDir 'Run-PenTask.vbs'
        if (-not (Test-Path -LiteralPath $penVbs)) {
            $penVbsBody = @(
                'Set shell = CreateObject("WScript.Shell")',
                'command = "powershell.exe -NoLogo -NoProfile -NonInteractive -WindowStyle Hidden -ExecutionPolicy Bypass -File """ & WScript.Arguments(0) & """"',
                'For i = 1 To WScript.Arguments.Count - 1',
                '    command = command & " " & WScript.Arguments(i)',
                'Next',
                'shell.Run command, 0, False'
            ) -join "`r`n"
            Set-Content -LiteralPath $penVbs -Value $penVbsBody -Encoding Ascii
        }

        # Ensure clickable Pair-FocusPen.bat + Start Menu shortcut so users always have a clear entry point
        $pairBat = Join-Path $penDir 'Pair-FocusPen.bat'
        $pairBatBody = @(
            '@echo off',
            'setlocal',
            'chcp 65001 >nul',
            'title Xiaomi Focus Pen Pairing (Sheng)',
            'echo ============================================================',
            'echo   Xiaomi Focus Pen (M80p) Bluetooth LE Pairing Utility',
            'echo ============================================================',
            'echo.',
            'if exist "%~dp0FindFocusPen.exe" (',
            '    "%~dp0FindFocusPen.exe" --select',
            ') else (',
            '    powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0Pair-FocusPen.ps1"',
            ')',
            'echo.',
            'pause'
        ) -join "`r`n"
        Set-Content -LiteralPath $pairBat -Value $pairBatBody -Encoding Ascii

        try {
            $smPrograms = 'C:\ProgramData\Microsoft\Windows\Start Menu\Programs'
            if (Test-Path -LiteralPath $smPrograms) {
                $wsh = New-Object -ComObject WScript.Shell
                $lnk = $wsh.CreateShortcut((Join-Path $smPrograms 'Xiaomi Focus Pen Pairing.lnk'))
                $lnk.TargetPath = $pairBat
                $lnk.WorkingDirectory = $penDir
                $lnk.Description = 'Pair or reconnect Xiaomi Focus Pen (M80p) over Bluetooth LE'
                $lnk.Save()
            }
        } catch {
            Write-Warning "[WARN][PEN] Could not create Start Menu shortcut: $($_.Exception.Message)"
        }

        # Stop any legacy PowerShell/wscript polling pen watchers before registering direct WinExe tasks
        Get-CimInstance Win32_Process -ErrorAction SilentlyContinue |
            Where-Object {
                ($_.Name -eq 'powershell.exe' -or $_.Name -eq 'wscript.exe') -and
                ($_.CommandLine -match 'Watch-PenDock\.ps1|Start-PenBridge\.ps1|Start-PenButtons\.ps1|Run-PenTask\.vbs')
            } | ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }

        # Register Focus Pen logon tasks for BUILTIN\Users (locale-independent S-1-5-32-545)
        # Launch zero-polling event-driven native ARM64 WinExes directly (no wscript/powershell hosts).
        $penUsersGroup = (New-Object System.Security.Principal.SecurityIdentifier('S-1-5-32-545')).Translate([System.Security.Principal.NTAccount]).Value
        $penTrigger    = New-ScheduledTaskTrigger -AtLogOn
        $penPrincipal  = New-ScheduledTaskPrincipal -GroupId $penUsersGroup -RunLevel Limited
        $penSettings   = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit ([timespan]::Zero) -MultipleInstances IgnoreNew -RestartInterval (New-TimeSpan -Minutes 1) -RestartCount 5

        $penTasks = @(
            @{ Name = 'Sheng M80p Pressure Bridge';       Exe = 'M80pPressureBridge.exe'; Args = '--watch' },
            @{ Name = 'Sheng M80p Pen Buttons';           Exe = 'M80pPenButtons.exe';     Args = '--watch' },
            @{ Name = 'Sheng M80p Pen Dock Notifications'; Exe = 'M80pPenDock.exe';        Args = '' }
        )
        $penRegistered = 0
        foreach ($pt in $penTasks) {
            $exeFull = Join-Path $penDir $pt.Exe
            if (Test-Path -LiteralPath $exeFull) {
                $act = if ([string]::IsNullOrWhiteSpace($pt.Args)) {
                    New-ScheduledTaskAction -Execute $exeFull
                } else {
                    New-ScheduledTaskAction -Execute $exeFull -Argument $pt.Args
                }
                Register-ScheduledTask -TaskName $pt.Name -Trigger $penTrigger -Action $act -Principal $penPrincipal -Settings $penSettings -Force -ErrorAction Stop | Out-Null
                $penRegistered++
                Write-Host "[PEN] Registered zero-polling auto-start task '$($pt.Name)' -> $exeFull $($pt.Args)"
                if ($NoReboot -and (Get-Process explorer -ErrorAction SilentlyContinue)) {
                    Start-ScheduledTask -TaskName $pt.Name -ErrorAction SilentlyContinue
                }
            }
        }
        Write-Ckpt "STEP5F2_PEN_TOOLS_OK built=$penBuilt tasks=$penRegistered"
    } else {
        Write-Ckpt "STEP5F2_PEN_TOOLS_SKIP"
    }
} catch {
    Write-Ckpt "STEP5F2_PEN_TOOLS_ERR $($_.Exception.Message)"
    Write-Warning "[WARN][PEN] Focus Pen tools setup failed (continuing): $($_.Exception.Message)"
}

# 5F3. Enable Windows 11 "Optimizations for windowed games" (SwapEffectUpgradeEnable=1) by default.
#      Respects existing explicit user preference (SwapEffectUpgradeEnable=0 or =1) if already set.
#      Applies to loaded interactive user hives and C:\Users\Default\NTUSER.DAT (for fresh installs).
Write-Ckpt "STEP5F3_WINDOWED_GAME_OPT"
try {
    function Set-WindowedGameOptDefault {
        param([Parameter(Mandatory)][string]$RegKeyPath)
        if (-not (Test-Path -LiteralPath $RegKeyPath)) {
            New-Item -Path $RegKeyPath -Force -ErrorAction Stop | Out-Null
        }
        $cur = (Get-ItemProperty -LiteralPath $RegKeyPath -Name 'DirectXUserGlobalSettings' -ErrorAction SilentlyContinue).DirectXUserGlobalSettings
        if ($null -eq $cur) { $cur = '' } else { $cur = [string]$cur }
        $parts = New-Object System.Collections.Generic.List[string]
        foreach ($raw in ($cur -split ';')) {
            $t = $raw.Trim()
            if ($t.Length -gt 0) {
                if ($t -match '^SwapEffectUpgradeEnable=') {
                    return $false
                }
                $parts.Add($t)
            }
        }
        $parts.Add('SwapEffectUpgradeEnable=1')
        $newVal = ($parts -join ';') + ';'
        New-ItemProperty -LiteralPath $RegKeyPath -Name 'DirectXUserGlobalSettings' -Value $newVal -PropertyType String -Force -ErrorAction Stop | Out-Null
        return $true
    }

    $wgoSubKey = 'Software\Microsoft\DirectX\UserGpuPreferences'
    $wgoApplied = 0

    # Current user hive (when running interactively / elevated via Update-OnTablet, not LocalSystem)
    try {
        $curSid = [System.Security.Principal.WindowsIdentity]::GetCurrent().User.Value
        if ($curSid -like 'S-1-5-21-*') {
            if (Set-WindowedGameOptDefault -RegKeyPath "HKCU:\$wgoSubKey") { $wgoApplied++ }
        }
    } catch {}

    # All loaded normal user hives under HKEY_USERS
    foreach ($uKey in (Get-ChildItem -Path 'Registry::HKEY_USERS' -ErrorAction SilentlyContinue)) {
        if ($uKey.PSChildName -like 'S-1-5-21-*' -and $uKey.PSChildName -notlike '*_Classes') {
            try {
                if (Set-WindowedGameOptDefault -RegKeyPath "Registry::HKEY_USERS\$($uKey.PSChildName)\$wgoSubKey") {
                    $wgoApplied++
                }
            } catch {}
        }
    }

    # Default user profile hive so newly created Windows accounts inherit SwapEffectUpgradeEnable=1
    $defNtUser = 'C:\Users\Default\NTUSER.DAT'
    if (Test-Path -LiteralPath $defNtUser) {
        $mountKey = 'HKU\WinShengDefaultHive'
        $prevEap = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        $loaded = $false
        try {
            & reg.exe load $mountKey $defNtUser 2>&1 | Out-Null
            if ($LASTEXITCODE -eq 0) {
                $loaded = $true
                if (Set-WindowedGameOptDefault -RegKeyPath "Registry::HKEY_USERS\WinShengDefaultHive\$wgoSubKey") {
                    $wgoApplied++
                }
            }
        } finally {
            if ($loaded) {
                [GC]::Collect()
                [GC]::WaitForPendingFinalizers()
                & reg.exe unload $mountKey 2>&1 | Out-Null
                if ($LASTEXITCODE -ne 0) {
                    Start-Sleep -Milliseconds 300
                    [GC]::Collect()
                    [GC]::WaitForPendingFinalizers()
                    & reg.exe unload $mountKey 2>&1 | Out-Null
                }
            }
            $ErrorActionPreference = $prevEap
        }
    }

    Write-Host "[GFX] Windowed Game Optimization default enabled (hives updated: $wgoApplied)"
    Write-Ckpt "STEP5F3_WINDOWED_GAME_OPT_OK applied=$wgoApplied"
} catch {
    Write-Ckpt "STEP5F3_WINDOWED_GAME_OPT_ERR $($_.Exception.Message)"
    Write-Warning "[WARN][GFX] Windowed Game Optimization default failed (continuing): $($_.Exception.Message)"
}

# 5G. Optional FPC1553 fingerprint driver (WBDI) - install only when the package ships
Write-Ckpt "STEP5G_FPC"
try {
    $fpcDir = 'C:\WinSheng\drivers\FpcFingerprint'
    $fpcInf = Join-Path $fpcDir 'WinShengFpc.inf'
    if (Test-Path $fpcInf) {
        $fpcLog = Join-Path $LogDir 'winsheng_fpc.txt'
        foreach ($fpcCer in @(Get-ChildItem $fpcDir -Filter '*.cer' -ErrorAction SilentlyContinue)) {
            $prevEap = $ErrorActionPreference
            $ErrorActionPreference = 'Continue'
            try {
                & certutil -addstore -f ROOT $fpcCer.FullName *>> $fpcLog
                & certutil -addstore -f TrustedPublisher $fpcCer.FullName *>> $fpcLog
            } finally {
                $ErrorActionPreference = $prevEap
            }
        }
        # Parse staged package DriverVer (e.g. 12/12/2026,1.0.49.0 -> [version]'1.0.49.0')
        $pkgFpcVer = $null
        try {
            $dvLine = Get-Content -LiteralPath $fpcInf -ErrorAction SilentlyContinue |
                Where-Object { $_ -match '^\s*DriverVer\s*=\s*[^,]+,\s*(\d+\.\d+\.\d+\.\d+)' } |
                Select-Object -First 1
            if ($dvLine -and ($dvLine -match ',\s*(\d+\.\d+\.\d+\.\d+)')) {
                $pkgFpcVer = [version]$Matches[1]
            }
        } catch {}

        # Stop WbioSrvc cleanly (no-op if not running) before pnputil / Engine DLL sync
        try {
            $wbio = Get-Service -Name 'WbioSrvc' -ErrorAction SilentlyContinue
            if ($wbio -and $wbio.Status -ne 'Stopped') {
                Stop-Service -Name 'WbioSrvc' -Force -ErrorAction SilentlyContinue
                Start-Sleep -Milliseconds 600
            }
            Get-CimInstance Win32_Service -Filter "Name='WbioSrvc'" -ErrorAction SilentlyContinue |
                Where-Object { $_.ProcessId -gt 0 } |
                ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
        } catch {}

        $fpcFw = Join-Path $fpcDir 'fpcsheng.elf'
        if (-not (Test-Path $fpcFw)) { $fpcFw = 'C:\WinSheng\firmware\fpcsheng.elf' }
        if (Test-Path $fpcFw) {
            Copy-Item $fpcFw 'C:\Windows\System32\drivers\fpcsheng.elf' -Force -ErrorAction SilentlyContinue
        }

        # Install/upgrade kernel driver via pnputil FIRST so PnP decides the active DriverVer
        $prevEap = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        try {
            & pnputil /add-driver $fpcInf /install *>> $fpcLog
            $fpcMk = Join-Path $fpcDir 'create_root_dev.ps1'
            if (Test-Path $fpcMk) {
                & powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File $fpcMk *>> $fpcLog
                & pnputil /add-driver $fpcInf /install *>> $fpcLog
            }
        } finally {
            $ErrorActionPreference = $prevEap
        }

        # Guard Engine DLL copy against downgrading below the active installed kernel driver version
        # (prevents IOCTL struct size mismatch 0x8007007A when an older package runs on a newer driver).
        $instFpcVer = $null
        try {
            $fpcDev = Get-PnpDevice -ErrorAction SilentlyContinue |
                Where-Object { $_.HardwareID -contains 'ROOT\SHENG_FPC' } |
                Select-Object -First 1
            if ($fpcDev) {
                $verProp = (Get-PnpDeviceProperty -InstanceId $fpcDev.InstanceId -KeyName 'DEVPKEY_Device_DriverVersion' -ErrorAction SilentlyContinue).Data
                if ($verProp -and ($verProp -match '^\d+\.\d+\.\d+\.\d+$')) {
                    $instFpcVer = [version]$verProp
                }
            }
        } catch {}

        $engSrc = Join-Path $fpcDir 'WinShengFpcEngine.dll'
        $engDstDir = 'C:\Windows\System32\WinBioPlugins'
        $engDst = Join-Path $engDstDir 'WinShengFpcEngine.dll'
        $skipEngineOverwrite = ($null -ne $instFpcVer) -and ($null -ne $pkgFpcVer) -and ($instFpcVer -gt $pkgFpcVer) -and (Test-Path -LiteralPath $engDst)
        if ($skipEngineOverwrite) {
            Add-Content -Path $fpcLog -Value ("[FPC] Installed driver v$instFpcVer > staged package v$pkgFpcVer; preserving existing WinShengFpcEngine.dll to avoid IOCTL ABI mismatch.") -ErrorAction SilentlyContinue
        } elseif (Test-Path $engSrc) {
            New-Item -ItemType Directory -Force -Path $engDstDir | Out-Null
            try {
                Copy-Item $engSrc $engDst -Force -ErrorAction Stop
            } catch {
                # Handle TrustedInstaller ACL or in-use file lock on System32\WinBioPlugins\WinShengFpcEngine.dll
                $prevEap = $ErrorActionPreference
                $ErrorActionPreference = 'Continue'
                try {
                    if (Test-Path -LiteralPath $engDst) {
                        & takeown /f $engDst /a *>> $fpcLog
                        & icacls $engDst /grant '*S-1-5-32-544:F' *>> $fpcLog
                    }
                } finally {
                    $ErrorActionPreference = $prevEap
                }
                try {
                    Copy-Item $engSrc $engDst -Force -ErrorAction Stop
                } catch {
                    $oldEng = "$engDst.old"
                    Remove-Item $oldEng -Force -ErrorAction SilentlyContinue
                    Move-Item $engDst $oldEng -Force -ErrorAction SilentlyContinue
                    Copy-Item $engSrc $engDst -Force -ErrorAction SilentlyContinue
                }
            }
        }
        try {
            Start-Service -Name 'WbioSrvc' -ErrorAction SilentlyContinue
            $wbioAfter = Get-Service -Name 'WbioSrvc' -ErrorAction SilentlyContinue
            Add-Content -Path $fpcLog -Value ("WbioSrvc status: " + $(if ($wbioAfter) { $wbioAfter.Status } else { 'missing' })) -ErrorAction SilentlyContinue
        } catch {}
        Write-Ckpt "STEP5G_FPC_OK"
    } else {
        Write-Ckpt "STEP5G_FPC_SKIP"
    }
} catch {
    Write-Ckpt "STEP5G_FPC_ERR $($_.Exception.Message)"
    Write-Warning "[WARN][FPC] fingerprint driver install failed (continuing): $($_.Exception.Message)"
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
    'winsheng_fpc.log','winsheng_eng.log','wcn7850_pm_fix.log'
)) {
    $srcLog = Join-Path 'C:\Users\Public' $lf
    if (Test-Path $srcLog) { Copy-Item $srcLog (Join-Path $LogDir $lf) -Force -ErrorAction SilentlyContinue }
}

if ($script:PendingFileReboot) {
    Write-Host "[INFO] One or more in-use system binaries were replaced/scheduled; reboot is required for running processes (dwm.exe/explorer.exe) to load the updated binaries."
}
if ($script:FileUpdateErrors -gt 0) {
    Write-Warning "[WARN] WinShengInit completed with $($script:FileUpdateErrors) file update error(s); check $InitLog."
}
$initExitCode = if ($script:CriticalErrors -gt 0 -or $script:FileUpdateErrors -gt 0) { 1 } else { 0 }
Write-Host "=== WinSheng Unattended Init Complete (rc=$initExitCode, fileErrs=$($script:FileUpdateErrors), critErrs=$($script:CriticalErrors)) ==="
Stop-Transcript
Write-Ckpt "STEP9_DONE rc=$initExitCode errs=$($script:FileUpdateErrors) critErrs=$($script:CriticalErrors) pendingReboot=$($script:PendingFileReboot) sanPolicy=$($script:ActiveSanPolicy)"

# Persist structured result for both Update-OnTablet.ps1 and SYSTEM parent verification
try {
    $resPayload = [ordered]@{
        RunId          = $RunId
        Timestamp      = (Get-Date -Format 's')
        ExitCode       = $initExitCode
        FileErrors     = $script:FileUpdateErrors
        CriticalErrors = $script:CriticalErrors
        PendingReboot  = [bool]$script:PendingFileReboot
        SanPolicy      = $script:ActiveSanPolicy
        UfsPinned      = $script:UfsPinnedSummary
    } | ConvertTo-Json -Depth 3
    Set-Content -LiteralPath $ResultJson -Value $resPayload -Encoding UTF8 -ErrorAction SilentlyContinue
    if ($RunAsSystemInternal) {
        Set-Content -LiteralPath $RunResultFile -Value $resPayload -Encoding UTF8 -ErrorAction SilentlyContinue
    }
} catch {}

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
if (-not $NoReboot) {
    if ($stageDrv -and (Test-Path "$stageDrv\winsheng_e2e_stress.flag")) {
        Remove-Item "$stageDrv\winsheng_e2e_stress.flag" -Force -ErrorAction SilentlyContinue
        $runStress = $true
    }
    if (Test-Path 'C:\WinSheng\winsheng_e2e_stress.flag') {
        Remove-Item 'C:\WinSheng\winsheng_e2e_stress.flag' -Force -ErrorAction SilentlyContinue
        $runStress = $true
    }
}
# Clear any RunOnce / one-shot entries so update-drivers/init can never loop
Remove-Item -LiteralPath $PendingFlag -Force -ErrorAction SilentlyContinue
Remove-ItemProperty -Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\RunOnce' -Name '!WinShengDriverUpdate','WinShengDriverUpdate','!WinShengTelemetry' -ErrorAction SilentlyContinue
if (-not $RunAsSystemInternal) {
    Unregister-ScheduledTask -TaskName 'WinShengInitSystem' -Confirm:$false -ErrorAction SilentlyContinue
}
if ($script:InitMutexOwned -and $script:InitMutex) {
    try { $script:InitMutex.ReleaseMutex() } catch {}
}

if ($NoReboot) {
    exit $initExitCode
} elseif ($runStress) {
    if (Test-Path 'C:\WinSheng\WinShengStress.ps1') {
        & 'C:\WinSheng\WinShengStress.ps1' -SoakSeconds 120 -RebootWhenDone
    } else {
        Write-Ckpt "STEP10_REBOOT_STRESS"
        & shutdown /r /t 3 /f | Out-Null
    }
} else {
    Write-Ckpt "STEP10_REBOOT"
    Write-Host "[REBOOT] Rebooting device in 5s so WCN7850 Wi-Fi PCIe/DMA, USB3, and driver settings take effect..."
    & shutdown /r /t 5 /f /c 'WinSheng: Applying Wi-Fi PCIe/DMA, USB3, and driver settings' | Out-Null
}
exit $initExitCode

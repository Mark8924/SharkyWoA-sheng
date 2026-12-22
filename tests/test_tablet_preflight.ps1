# Extract preflight helpers only. Do not execute any installation or hardware commands.
$ErrorActionPreference = 'Stop'
$path = (Resolve-Path (Join-Path $PSScriptRoot '../scripts/Update-OnTablet.ps1')).Path
$tokens = $null
$errors = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile($path, [ref]$tokens, [ref]$errors)
if ($errors.Count) { throw ($errors | Out-String) }

# Exercise only the return-code check. No driver install or reboot runs in this test.
$gate = $ast.Find({param($node)
    $node -is [System.Management.Automation.Language.StringConstantExpressionAst] -and
    $node.Value.StartsWith(' & set "rc=!errorlevel!"')
}, $true).Value
if (-not $gate -or $gate -match 'pnputil|shutdown') { throw 'Missing detached GPU result check' }
foreach ($rc in 0, 259, 3010, 1, 5, 87) {
    $cmd = "cmd.exe /d /c exit $rc" + $gate + ' & echo OK'
    # Keep expected nonzero cmd exit codes out of the Actions PowerShell wrapper.
    $start = [System.Diagnostics.ProcessStartInfo]::new($env:ComSpec, "/d /v:on /c $cmd")
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $proc = [System.Diagnostics.Process]::Start($start)
    try {
        $out = $proc.StandardOutput.ReadToEnd().Trim()
        $proc.WaitForExit()
        $success = $rc -in 0, 259, 3010
        if (($out -eq 'OK') -xor $success) { throw "Unexpected GPU reboot decision for rc=$rc" }
        if ($proc.ExitCode -ne [int](-not $success)) { throw "Unexpected GPU gate exit for rc=$rc" }
    } finally { $proc.Dispose() }
}
Write-Host 'PASS deferred GPU install result handling'

foreach ($name in 'Get-ShengRamProfile', 'Assert-ShengUpdateSource') {
    $fn = $ast.Find({param($node) $node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq $name}, $true)
    . ([scriptblock]::Create($fn.Extent.Text))
}

foreach ($size in 0, 1, 5, 9.5, 24) {
    if (Get-ShengRamProfile ($size * 1GB)) { throw "Unexpected RAM profile for $size GiB" }
}
foreach ($size in 8, 12, 16) {
    if ((Get-ShengRamProfile ($size * 1GB - 1GB)) -ne [string]$size) { throw "Wrong RAM profile for $size GiB" }
}
function Confirm-PreflightFailure([string]$Reason) {
    try { Assert-ShengUpdateSource $dist $scripts }
    catch {
        if ($_.Exception.Message -notlike "*$Reason*") { throw }
        return
    }
    throw "Expected failure for $Reason"
}
$temp = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$root = Join-Path $temp ('sheng-test-' + [guid]::NewGuid().ToString('N'))
$dist = Join-Path $root 'dist'
$scripts = Join-Path $root 'scripts'
try {
    $null = New-Item -ItemType Directory -Path $scripts, "$dist/drivers", "$dist/umd"
    Confirm-PreflightFailure 'Missing WinShengInit'
    Set-Content -LiteralPath "$scripts/WinShengInit.ps1" -Value '# test fixture'
    Confirm-PreflightFailure 'No driver INFs'
    $inf = "$dist/drivers/driver.inf"
    $dll = "$dist/umd/test [a].dll"
    $manifest = "$dist/SHA256SUMS.txt"
    Set-Content -LiteralPath $inf -Value 'sample'
    Set-Content -LiteralPath $dll -Value 'original'
    $lines = @("$((Get-FileHash -LiteralPath $inf).Hash)  drivers/driver.inf", "$((Get-FileHash -LiteralPath $dll).Hash)  umd/test [a].dll")
    Set-Content -LiteralPath $manifest -Value $lines -Encoding UTF8
    Assert-ShengUpdateSource $dist $scripts
    Set-Content -LiteralPath $dll -Value 'modified'
    Confirm-PreflightFailure 'checksum mismatch'
    Remove-Item -LiteralPath $dll
    Confirm-PreflightFailure 'Incomplete release'
    Set-Content -LiteralPath "$dist/drivers/old.inf" -Value 'previous'
    Confirm-PreflightFailure 'Unexpected release file'
    Add-Content -LiteralPath $manifest -Value $lines[0] -Encoding UTF8
    Confirm-PreflightFailure 'Duplicate checksum'
    Set-Content -LiteralPath $manifest -Value 'invalid'
    Confirm-PreflightFailure 'Malformed'
} finally {
    if ((Split-Path -Parent ([IO.Path]::GetFullPath($root))).TrimEnd('\') -ne $temp.TrimEnd('\')) { throw 'Invalid test directory' }
    Remove-Item -LiteralPath $root -Recurse -Force
}
Write-Host 'PASS tablet package checks and RAM selection'

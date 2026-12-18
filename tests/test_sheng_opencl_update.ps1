# Extract only the registration function. No registry access or installation.
$ErrorActionPreference='Stop'
$tokens=$null
$errors=$null
$scriptPath=(Resolve-Path (Join-Path $PSScriptRoot '../scripts/WinShengInit.ps1')).Path
$ast=[System.Management.Automation.Language.Parser]::ParseFile($scriptPath,[ref]$tokens,[ref]$errors)
if($errors.Count){throw ($errors | Out-String)}
$fn=$ast.Find({param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq 'Set-ShengOpenClVendor'},$true)
. ([scriptblock]::Create($fn.Extent.Text))
function Get-FileHash([string]$LiteralPath,[string]$Algorithm){if($LiteralPath -eq 'missing'){throw 'file missing'}; if($LiteralPath -eq 'mismatch'){return @{Hash='123'}}; return @{Hash='456'}}
function New-FakeKey {
 $obj=[pscustomobject]@{data=@{}; calls=@(); types=@{}}
 $obj | Add-Member -MemberType ScriptMethod -Name GetValueNames -Value {return $this.data.Keys}
 $obj | Add-Member -MemberType ScriptMethod -Name GetValue -Value {param($n) return $this.data[$n]}
 $obj | Add-Member -MemberType ScriptMethod -Name GetValueKind -Value {param($n) if($this.types.ContainsKey($n)){return $this.types[$n]}; return [Microsoft.Win32.RegistryValueKind]::DWord}
 $obj | Add-Member -MemberType ScriptMethod -Name SetValue -Value {param($n,$v,$k) $this.calls+=$n; $this.data[$n]=$v; $this.types[$n]=$k}
 return $obj
}
$count=0
foreach($dest in 'C:\Windows\System32\adreno740_opencl.dll','C:\Windows\SysWOW64\adreno740_opencl_x86.dll') {
 $file=[IO.Path]::GetFileName($dest)
 $test="C:\Program Files\Sheng-OpenCL\1.0.8-test\$file"
 $prev="C:\Program Files\Sheng-OpenCL\1.0.7-test\$file"
 $unrelated="C:\Program Files\other\1.0.8-test\$file"
 foreach($case in 'fresh','active','boot','mismatch','missing','unsupported','disabled','multi','other-kind','wrong-path','case') {
  $mock=New-FakeKey
  $mock.data[$unrelated]=0
  $mock.data[$dest]=1
  $src='ok'
  $update=$true
  if($case -ne 'fresh'){ $mock.data[$test]=0 }
  switch($case){
   'boot' { $update=$false }
   'mismatch' { $src='mismatch' }
   'missing' { $src='missing' }
   'unsupported' { $mock.data["C:\Program Files\Sheng-OpenCL\1.0.9-test\$file"]=0 }
   'disabled' { $mock.data[$test]=1 }
   'multi' { $mock.data[$prev]=0 }
   'other-kind' { $mock.types[$test]=[Microsoft.Win32.RegistryValueKind]::String }
   'wrong-path' { $mock.data["C:\Program Files\Sheng-OpenCL\abc\1.0.8-test\$file"]=0 }
   'case' { $mock.data.Remove($test); $mock.data[$test.ToLower()]=0 }
  }
  try {Set-ShengOpenClVendor $mock $src $dest $update} catch {if($case -ne 'missing' -or $_.Exception.Message -ne 'file missing'){throw}}
  if($mock.data[$unrelated] -ne 0){throw 'other changed'}
  if($case -in 'boot','mismatch','unsupported','missing','wrong-path') { if($mock.calls.Count){throw "unexpected changes $case"} }
  elseif($case -in 'fresh','disabled','other-kind'){ if($mock.calls.Count -ne 1 -or $mock.data[$dest] -ne 0){throw "wrong fresh $case"} }
  else { if($mock.calls[0] -ne $dest -or $mock.data[$dest] -ne 0 -or $mock.data[$test] -ne 1){throw "wrong migration $case"}; if($case -eq 'multi' -and $mock.data[$prev] -ne 1){throw 'other version kept'} }
  $count++
 }
}
Write-Host "PASS: $count offline OpenCL updater conditions + PowerShell parser"

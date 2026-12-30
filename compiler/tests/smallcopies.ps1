# A debug build copies and zeroes a struct of up to 32 bytes in place (docs/compile-speed.md, "Copies and zeroes in a
# debug build"), as spec classes/small_struct_copied_and_zeroed_inline's functions do, whose output the spec checks. This
# checks their assembly: no call of memcpy or memset for up to 32 bytes, and one for more, in a debug build and in a
# release build that is not optimized. run_tests.cmd runs it.
param([string]$KppExe = "$PSScriptRoot\..\build\kpp.exe")
$ErrorActionPreference = 'Stop'
$work = Join-Path $PSScriptRoot '..\build\tests\smallcopies'
New-Item -ItemType Directory -Force $work | Out-Null
$work = (Resolve-Path $work).Path
$KppExe = (Resolve-Path $KppExe).Path
$source = (Resolve-Path "$PSScriptRoot\spec\classes\small_struct_copied_and_zeroed_inline.kpp").Path

$failed = @()
function Check([string]$function, [bool]$calls)
{
  $code = [regex]::Match($text, '(?ms)^"' + [regex]::Escape($function) + '[^"\n]*":.*?^\s*\.seh_endproc')
  if (-not $code.Success) { $script:failed += "$build build: $function is not in the assembly"; return }
  $found = $code.Value -match 'call\w*\s+(memcpy|memset)\b'
  if ($found -and -not $calls) { $script:failed += "$build build: $function calls $($Matches[1])" }
  if (-not $found -and $calls) { $script:failed += "$build build: $function calls neither memcpy nor memset" }
}
# (--no-fold: a release build makes one function of copyPosition and copyBytes<8>, whose code is the same)
$builds = [ordered]@{ 'debug' = @(); 'unoptimized release' = @('--release', '--no-optimize', '--no-fold') }
foreach ($build in $builds.Keys)
{
  $options = $builds[$build]
  $assembly = "$work\copies.s"
  if (Test-Path $assembly) { Remove-Item $assembly }
  $ErrorActionPreference = 'Continue'
  & $KppExe --quiet --target windows @options --emit-asm $assembly --exe "$work\copies.exe" $source 2>&1 | Out-Null
  $ErrorActionPreference = 'Stop'
  if ($LASTEXITCODE -ne 0 -or -not (Test-Path $assembly)) { "FAIL small copies: the snippet does not build ($build, exit $LASTEXITCODE)"; exit 1 }
  $text = Get-Content -Raw $assembly
  foreach ($function in 'copyPosition(', 'makePosition(', 'copyPadded(') { Check $function $false }
  foreach ($size in 1, 2, 3, 7, 8, 12, 16, 31, 32, 33, 40)
  {
    foreach ($function in 'copyBytes', 'zeroBytes') { Check "$function<(uint64)$size>(" ($size -gt 32) }
  }
}
if ($failed.Count) { $failed | ForEach-Object { "FAIL small copies: $_" }; exit 1 }
"ok   small copies: an unoptimized build copies and zeroes up to 32 bytes with no call of memcpy or memset"
exit 0

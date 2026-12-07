# A trivial function that converts a scalar by a functional cast (`return u32(this.value);`) is inlined as one with
# static_cast is (spec language/trivial_function_of_a_functional_cast_is_inlined, whose output the spec checks). This
# checks the IR: main calls none of the snippet's getters. run_tests.cmd runs it.
param([string]$KppExe = "$PSScriptRoot\..\build\kpp.exe")
$ErrorActionPreference = 'Stop'
$work = Join-Path $PSScriptRoot '..\build\tests\trivialcasts'
New-Item -ItemType Directory -Force $work | Out-Null
$work = (Resolve-Path $work).Path
$KppExe = (Resolve-Path $KppExe).Path
$source = (Resolve-Path "$PSScriptRoot\spec\language\trivial_function_of_a_functional_cast_is_inlined.kpp").Path

& $KppExe --quiet --emit-llvm "$work\casts.ll" --exe "$work\casts.exe" $source 2>&1 | Out-Null
if ($LASTEXITCODE -ne 0 -or -not (Test-Path "$work\casts.ll")) { "FAIL trivial casts: the snippet does not build (exit $LASTEXITCODE)"; exit 1 }
$ir = Get-Content -Raw "$work\casts.ll"
$main = [regex]::Match($ir, '(?ms)^define [^\n]*@kpp\.main\(.*?^\}')
if (-not $main.Success) { "FAIL trivial casts: main is not in the IR"; exit 1 }
$failed = @()
foreach ($getter in @('viaStaticCast', 'viaFunctionalCast', 'lowByte', 'masked'))
{
  if ($main.Value.Contains('@"Tick::' + $getter + '(')) { $failed += "main still calls Tick::$getter" }
}
if ($failed.Count) { $failed | ForEach-Object { "FAIL trivial casts: $_" }; exit 1 }
"ok   trivial casts: a getter of a functional cast is inlined as one of a static_cast"
exit 0

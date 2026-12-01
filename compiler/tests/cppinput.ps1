# C++ input the converter reads (kpp --convert), one case per file in tests\cppinput\: NAME.cpp is converted
# alone, with no parse error; its kpp is NAME.expected.kpp, and it builds and runs, returning 0. The C++
# forms are the ones code bases beside Factorio's use (Unreal Engine's, 2026-11-20), written here by hand.
# NAME.c is C, converted as the game's C libraries are (--c-sources): its kpp is NAME.expected.kpp, and the
# program is the converted directory, the C headers' imports (c-imports.kpp) beside it. A directory NAME\ is a C
# library of several files (a .c file and the headers it includes, each a file of its own in kpp): the files the
# conversion writes are those of NAME.expected\, each as it is there, and they build and run. A directory with a
# .cpp file is C++ of several files (the .cpp file and its headers), converted and checked the same way and built as
# a .cpp case is. A case's NAME.overrides\ is its conversion's --overrides (a scoped library's interface.txt, as
# c-libraries\NAME's; the game's in-place-includes.txt, as programs\factorio\overrides\ has it). A C case with a
# NAME.platforms file is converted for Windows and for Linux (programs\factorio\linux-predefines.txt) with
# marks, and the two made one as convert.cmd makes the C libraries' (--convert-merge-platform, --convert-merge):
# NAME.expected\ has the merged files, which build and run on the platform the test runs on; with a NAME.arm64 file,
# it is converted for Linux arm64 too (linux-arm64-predefines.txt), and that conversion made one with Linux's by
# config::arch before the platforms' merge, as convert.cmd does for a C library with an arm64.txt. A case with
# NAME.uses\LIB\ directories uses the scoped libraries LIB, each one's kpp files as a converted C library's are
# (its interface files begin with the interface's line): it is converted with --convert-library LIB, and built
# with --library-root LIB. A C++ case with a NAME.sources file is given its directory and then the files that file
# names (paths below the directory, one to a line), with --convert-base the directory's parent, as harness.cmd
# converts a C++ library: its directory for the headers, then the .cc files its sources.txt names; a C case with one
# is given those files alone, as convert.cmd converts a C library whose sources.txt names files (SDL3's). A case with a
# NAME.expected-errors.txt is one the converter refuses: its conversion fails, and its output has each line of that
# file (a part of an error message; `#` starts a comment line). A case's NAME.cinclude names directories below its own
# files (one to a line) that the run's C imports search (--cinclude), as the game's build.kpp gives cInclude: a C
# library's interface headers (c-headers.txt), kept as C, which its converted files import.
# run_tests.cmd runs it.
param([string]$KppExe = "$PSScriptRoot\..\build\kpp.exe")
$ErrorActionPreference = 'Stop'
$work = Join-Path $PSScriptRoot '..\build\tests\cppinput'
if (Test-Path $work) { cmd /c rd /s /q "$work" }
New-Item -ItemType Directory -Force $work | Out-Null
$work = (Resolve-Path $work).Path
$KppExe = (Resolve-Path $KppExe).Path
$failed = @()
$cases = @(Get-ChildItem "$PSScriptRoot\cppinput" | Where-Object {
    ($_.PSIsContainer -and -not $_.Name.EndsWith('.expected') -and -not $_.Name.EndsWith('.overrides') -and -not $_.Name.EndsWith('.uses')) -or (-not $_.PSIsContainer -and ($_.Extension -eq '.cpp' -or $_.Extension -eq '.c')) } |
  Sort-Object Name)
foreach ($case in $cases)
{
  $library = $case.PSIsContainer
  $name = if ($library) { $case.Name } else { $case.BaseName }
  # (a directory with a .cpp file is C++, one without one C)
  $cxxLibrary = $library -and @(Get-ChildItem $case.FullName -Recurse -File -Filter *.cpp).Count -gt 0
  $c = ($library -and -not $cxxLibrary) -or (-not $library -and $case.Extension -eq '.c')
  $in = Join-Path $work "$name\in"
  New-Item -ItemType Directory -Force $in | Out-Null
  if ($library) { Copy-Item "$($case.FullName)\*" $in -Recurse }
  else { Copy-Item $case.FullName $in }
  $out = Join-Path $work "$name\out"
  $overrides = Join-Path $PSScriptRoot "cppinput\$name.overrides"
  $overridesOption = @()
  if (Test-Path $overrides) { $overridesOption = @('--overrides', $overrides) }
  # (the scoped libraries it uses: converted with each one's names, built with each one's files)
  $usesOption = @()
  $rootsOption = @()
  $uses = Join-Path $PSScriptRoot "cppinput\$name.uses"
  if (Test-Path $uses)
  {
    foreach ($used in @(Get-ChildItem $uses -Directory | Sort-Object Name))
    {
      $usesOption += @('--convert-library', $used.Name, $used.FullName)
      $rootsOption += @('--library-root', $used.Name, $used.FullName)
    }
  }
  # (the files given after the directory, NAME.sources, written at their paths below the directory's parent)
  $baseOption = @()
  $sourceFiles = @()
  $sources = Join-Path $PSScriptRoot "cppinput\$name.sources"
  if (Test-Path $sources)
  {
    $baseOption = @('--convert-base', (Join-Path $work $name))
    $sourceFiles = @(Get-Content $sources | Where-Object { $_ -and -not $_.StartsWith('#') } | ForEach-Object { Join-Path $in $_ })
  }
  $ErrorActionPreference = 'Continue' # (kpp writes its errors to stderr)
  if ($c -and (Test-Path (Join-Path $PSScriptRoot "cppinput\$name.platforms")))
  {
    # (each platform's conversion, then the merges, each step only after the one before it succeeded)
    $linux = @('--convert-platform', 'linux', '--convert-predefines', (Join-Path $PSScriptRoot '..\..\programs\factorio\linux-predefines.txt'))
    $log = & $KppExe --no-std --quiet --c-sources --convert-marks @overridesOption @usesOption --convert "$out-windows" --ext .c,.h $in 2>&1 | Out-String
    if ($LASTEXITCODE -eq 0) { $log += & $KppExe --no-std --quiet --c-sources --convert-marks @linux @overridesOption @usesOption --convert "$out-linux" --ext .c,.h $in 2>&1 | Out-String }
    # (Linux arm64's too, made one with Linux x86-64's by config::arch: the Linux side of the platforms' merge)
    $linuxOut = "$out-linux"
    if ($LASTEXITCODE -eq 0 -and (Test-Path (Join-Path $PSScriptRoot "cppinput\$name.arm64")))
    {
      $arm64 = @('--convert-platform', 'linux', '--convert-predefines', (Join-Path $PSScriptRoot '..\..\programs\factorio\linux-arm64-predefines.txt'))
      $log += & $KppExe --no-std --quiet --c-sources --convert-marks @arm64 @overridesOption @usesOption --convert "$out-linux-arm64" --ext .c,.h $in 2>&1 | Out-String
      if ($LASTEXITCODE -eq 0) { $log += & $KppExe --convert-merge-platform "$out-linux" "$out-linux-arm64" "$out-linux-both" 'config::arch == Arch::X86_64' 'config::arch == Arch::Arm64' 2>&1 | Out-String }
      $linuxOut = "$out-linux-both"
    }
    if ($LASTEXITCODE -eq 0) { $log += & $KppExe --convert-merge-platform "$out-windows" $linuxOut "$out-both" Windows Linux 2>&1 | Out-String }
    if ($LASTEXITCODE -eq 0) { $log += & $KppExe --convert-merge "$out-both" "$out-both" $out 2>&1 | Out-String }
  }
  elseif ($c -and $sourceFiles.Count) { $log = & $KppExe --no-std --quiet --c-sources @overridesOption @usesOption @baseOption --convert $out --ext .c,.h @sourceFiles 2>&1 | Out-String }
  elseif ($c) { $log = & $KppExe --no-std --quiet --c-sources @overridesOption @usesOption --convert $out --ext .c,.h $in 2>&1 | Out-String }
  else { $log = & $KppExe --no-std --quiet @overridesOption @usesOption @baseOption --convert $out --ext .cpp,.hpp,.h $in @sourceFiles 2>&1 | Out-String }
  $ErrorActionPreference = 'Stop'
  $expectedErrors = Join-Path $PSScriptRoot "cppinput\$name.expected-errors.txt"
  if (Test-Path $expectedErrors)
  {
    if ($LASTEXITCODE -eq 0) { $failed += "${name}: the conversion succeeded, where $name.expected-errors.txt expects it to fail"; continue }
    $missing = @(Get-Content $expectedErrors | Where-Object { $_ -and -not $_.StartsWith('#') -and -not $log.Contains($_) })
    if ($missing.Count) { $failed += "${name}: the conversion's errors lack: $($missing -join ' | ') (it wrote: $($log.Trim()))" }
    continue
  }
  if ($LASTEXITCODE -ne 0 -or $log -match 'error:') { $failed += "${name}: the conversion failed (exit $LASTEXITCODE): $($log.Trim())"; continue }
  if ($library)
  {
    $converted = Join-Path $out 'in'
    $expected = Join-Path $PSScriptRoot "cppinput\$name.expected"
    if (-not (Test-Path $expected)) { $failed += "${name}: no cppinput\$name.expected\ (the conversion wrote $converted)"; continue }
    $wrote = @(Get-ChildItem $converted -Recurse -File -Filter *.kpp | ForEach-Object { $_.FullName.Substring($converted.Length + 1) } | Sort-Object)
    $want = @(Get-ChildItem $expected -Recurse -File | ForEach-Object { $_.FullName.Substring($expected.Length + 1) } | Sort-Object)
    if (($wrote -join ', ') -ne ($want -join ', ')) { $failed += "${name}: the conversion wrote $($wrote -join ', '), where $name.expected\ has $($want -join ', ')"; continue }
    $differs = @($want | Where-Object { ((Get-Content -Raw (Join-Path $converted $_)) -replace "`r`n", "`n") -ne ((Get-Content -Raw (Join-Path $expected $_)) -replace "`r`n", "`n") })
    if ($differs.Count) { $failed += "${name}: the conversion differs from $name.expected\ in $($differs -join ', ') (written to $converted)"; continue }
  }
  else
  {
    $converted = Join-Path $out "in\$name.kpp"
    if (-not (Test-Path $converted)) { $failed += "${name}: no $name.kpp written"; continue }
    $expected = Join-Path $PSScriptRoot "cppinput\$name.expected.kpp"
    $got = (Get-Content -Raw $converted) -replace "`r`n", "`n"
    if (-not (Test-Path $expected)) { $failed += "${name}: no cppinput\$name.expected.kpp (the conversion wrote $converted)"; continue }
    if ($got -ne ((Get-Content -Raw $expected) -replace "`r`n", "`n")) { $failed += "${name}: the conversion differs from $name.expected.kpp (written to $converted)"; continue }
  }
  # (the directories below the case's files that the program's C imports search, NAME.cinclude)
  $cincludeOption = @()
  $cinclude = Join-Path $PSScriptRoot "cppinput\$name.cinclude"
  if (Test-Path $cinclude)
  {
    foreach ($directory in @(Get-Content $cinclude | Where-Object { $_ -and -not $_.StartsWith('#') }))
    {
      $cincludeOption += @('--cinclude', (Join-Path $in $directory))
    }
  }
  $ErrorActionPreference = 'Continue'
  # (--no-server: a compile server per case stayed idle for an hour after each gate, 41 of them, 2026-11-23)
  if ($c) { $run = & $KppExe --quiet --no-server @rootsOption @cincludeOption --run (Join-Path $out 'in') 2>&1 | Out-String }
  else { $run = & $KppExe --this-pointer --quiet --no-server @rootsOption --run $converted 2>&1 | Out-String }
  $ErrorActionPreference = 'Stop'
  if ($LASTEXITCODE -ne 0) { $failed += "${name}: the converted program returned $LASTEXITCODE`: $($run.Trim())" }
}
if ($failed.Count) { $failed | ForEach-Object { "FAIL cppinput: $_" }; "cppinput: FAILED ($($failed.Count) of $($cases.Count))"; exit 1 }
"cppinput: ALL PASSED ($($cases.Count) cases)"

# C++ input the converter reads (kpp --convert), one case per file in tests\cppinput\: NAME.cpp is converted
# alone, with no parse error; its kpp is NAME.expected.kpp, and it builds and runs, returning 0 (one whose kpp has
# tests, Catch2's converted, runs them: `kpp --test`, each passing). The C++
# forms are the ones code bases beside Factorio's use (Unreal Engine's, 2026-11-20), written here by hand.
# A case of several files has the others in NAME.files\ (its headers too, a .h converted as well), which convert
# beside it and run with it. A case's NAME.options holds options of its conversion (`--convert-define UNICODE`: a wide
# build's Windows names), a file or directory of cppinput\ given by its name (`--convert-predefines NAME.predefines`,
# a second root NAME.roots\in). A case the conversion refuses has NAME.errors instead of NAME.expected.kpp: the
# conversion returns 1, and each line of NAME.errors ends a line it wrote (an error, after its file's directory).
# NAME.c is C, converted as the game's C libraries are (--c-sources): its kpp is NAME.expected.kpp, and the
# program is the converted directory, the C headers' imports (c-imports.kpp) beside it. A directory NAME\ is a C
# library of several files (a .c file and the headers it includes, each a file of its own in kpp): the files the
# conversion writes are those of NAME.expected\, each as it is there, and they build and run. A directory with a
# .cpp file is C++ of several files (the .cpp file and its headers), converted and checked the same way and built as
# a .cpp case is. A case's NAME.overrides\ is its conversion's --overrides (a scoped library's interface.txt, as
# c-libraries\NAME's; the game's in-place-includes.txt, as programs\factorio\overrides\ has it). A C case with a
# NAME.platforms file is converted for Windows and for Linux (tools\ports\linux-predefines.txt and the game's defines,
# --convert-game-defines, as the game's C libraries' build) with
# marks, and the two made one as convert.cmd makes the C libraries' (--convert-merge-platform, --convert-merge):
# NAME.expected\ has the merged files, which build and run on the platform the test runs on; with a NAME.arm64 file,
# it is converted for Linux arm64 too (tools\ports\linux-arm64-predefines.txt), and that conversion made one with Linux's by
# config::arch before the platforms' merge, as convert.cmd does for a C library with an arm64.txt; with a NAME.freebsd
# file, for FreeBSD too (tools\ports\freebsd-predefines.txt), and that conversion made one with Linux's by
# config::platform before Windows' merge (Windows against Linux,FreeBSD), as convert.cmd and tools\ports\convert.py
# merge three platforms. The merged files must be, on each of the platforms, its own conversion
# (tools\ports\check-merge.py). A C++ case with a NAME.configurations file is converted for debug and for release,
# whose macros the file defines, with marks, and the two made one (--convert-merge), as the game is. A case with
# NAME.uses\LIB\ directories uses the scoped libraries LIB, each one's kpp files as a converted C library's are
# (its interface files begin with the interface's line): it is converted with --convert-library LIB, and built
# with --library-root LIB. A case with a NAME.libraries file uses those of kpp's own libraries (libraries\) that it names,
# one to a line, and is built with them alike. A C++ case with a NAME.sources file is given its directory and then the files that file
# names (paths below the directory, one to a line), with --convert-base the directory's parent, as harness.cmd
# converts a C++ library: its directory for the headers, then the .cc files its sources.txt names; a C case with one
# is given those files alone, as convert.cmd converts a C library whose sources.txt names files (SDL3's). A case with a
# NAME.expected-errors.txt is one the converter refuses: its conversion fails, and its output has each line of that
# file (a part of an error message; `#` starts a comment line). A case with a NAME.expected-warnings.txt converts,
# and its warnings are those of the file, each line a part of one (`#` starts a comment line). A case's NAME.cinclude
# names directories below its own files (one to a line) that the run's C imports search (--cinclude), as the game's
# build.kpp gives cInclude: a C library's interface headers (c-headers.txt), kept as C, which its converted files import.
# run_tests.cmd runs it. -Jobs: how many cases at once.
param([string]$KppExe = "$PSScriptRoot\..\build\kpp.exe", [int]$Jobs = 8)
$ErrorActionPreference = 'Stop'
$work = Join-Path $PSScriptRoot '..\build\tests\cppinput'
if (Test-Path $work) { cmd /c rd /s /q "$work" }
New-Item -ItemType Directory -Force $work | Out-Null
$work = (Resolve-Path $work).Path
$KppExe = (Resolve-Path $KppExe).Path
$cases = @(Get-ChildItem "$PSScriptRoot\cppinput" | Where-Object {
    ($_.PSIsContainer -and $_.Name -notmatch '\.(expected|overrides|uses|files|roots)$') -or (-not $_.PSIsContainer -and ($_.Extension -eq '.cpp' -or $_.Extension -eq '.c')) } |
  Sort-Object Name)
# One case: its failure's text, nothing when it passed. The cases run side by side, -Jobs at once, each in a runspace
# and directories of its own, and their failures are reported in the cases' order.
$runCase =
{
  param($case, $root, $work, $KppExe)
  $ErrorActionPreference = 'Stop'
  $library = $case.PSIsContainer
  $name = if ($library) { $case.Name } else { $case.BaseName }
  # (a directory with a .cpp file is C++, one without one C)
  $cxxLibrary = $library -and @(Get-ChildItem $case.FullName -Recurse -File -Filter *.cpp).Count -gt 0
  $c = ($library -and -not $cxxLibrary) -or (-not $library -and $case.Extension -eq '.c')
  # The case's directory: a name of more than 40 characters cut to 32 and its SHA-256's first 8 hex digits, as the spec
  # runner's. Its converted file, out\in\NAME.kpp, names it again: a long name twice under a worktree's build\ passed
  # MAX_PATH, which kpp's writes do not pass.
  $dir = $name
  if ($name.Length -gt 40)
  {
    $sha = [Security.Cryptography.SHA256]::Create()
    $dir = $name.Substring(0, 32) + '-' + (-join ($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($name))[0..3] | ForEach-Object { $_.ToString('x2') }))
  }
  $dir = Join-Path $work $dir
  $in = Join-Path $dir 'in'
  New-Item -ItemType Directory -Force $in | Out-Null
  if ($library) { Copy-Item "$($case.FullName)\*" $in -Recurse }
  else { Copy-Item $case.FullName $in }
  $out = Join-Path $dir 'out'
  $others = Join-Path $root "cppinput\$name.files"
  $extensions = '.cpp'
  if (Test-Path $others) { Copy-Item -Recurse "$others\*" $in; $extensions = '.cpp,.h' }
  $options = @()
  $optionsFile = Join-Path $root "cppinput\$name.options"
  if (Test-Path $optionsFile) { $options = @((Get-Content -Raw $optionsFile).Trim() -split '\s+') }
  $options = @($options | ForEach-Object {
    $file = Join-Path "$root\cppinput" $_
    if ($_ -notmatch '^-' -and (Test-Path -LiteralPath $file)) { $file } else { $_ }
  })
  $errors = Join-Path $root "cppinput\$name.errors"
  if (Test-Path $errors)
  {
    # (through cmd: PowerShell's own redirection of a native command's stderr wraps long lines; an option's backslashes at its
    # end doubled in its quotes, which the C runtime reads as one each, where one before the quote would be the quote itself:
    # a directory given with its separator, a_root_without_a_name_below_the_base_is_an_error's `NAME.roots\in\`)
    $ErrorActionPreference = 'Continue'
    $quoted = @($options | ForEach-Object { "`"$($_ -replace '(\\+)$', '$1$1')`"" }) -join ' '
    cmd /c "`"$KppExe`" --no-std --quiet --convert `"$out`" --ext $extensions $quoted `"$in`" > `"$dir\log.txt`" 2>&1"
    $code = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    $lines = @([IO.File]::ReadAllText("$dir\log.txt") -split "`r?`n")
    $missing = @(Get-Content $errors | Where-Object { $_ -ne '' } | Where-Object { $want = $_; -not @($lines | Where-Object { $_.EndsWith($want, [StringComparison]::Ordinal) }).Count })
    if ($code -ne 1 -or $missing.Count) { return "${name}: the conversion returned $code (1 expected), no line it wrote ends with: $($missing -join ' | ') (it wrote: $($lines -join ' | '))" }
    return
  }
  if ($cxxLibrary) { $extensions = '.cpp,.hpp,.h' }
  $overrides = Join-Path $root "cppinput\$name.overrides"
  $overridesOption = @()
  if (Test-Path $overrides) { $overridesOption = @('--overrides', $overrides) }
  # (the scoped libraries it uses: converted with each one's names, built with each one's files)
  $usesOption = @()
  $rootsOption = @()
  $uses = Join-Path $root "cppinput\$name.uses"
  if (Test-Path $uses)
  {
    foreach ($used in @(Get-ChildItem $uses -Directory | Sort-Object Name))
    {
      $usesOption += @('--convert-library', $used.Name, $used.FullName)
      $rootsOption += @('--library-root', $used.Name, $used.FullName)
    }
  }
  $ownLibraries = Join-Path $root "cppinput\$name.libraries"
  if (Test-Path $ownLibraries)
  {
    foreach ($used in @(Get-Content $ownLibraries | Where-Object { $_ })) { $rootsOption += @('--this-reference-library', $used, '--library-root', $used, (Join-Path $root "..\..\libraries\$used\src")) }
  }
  # (the files given after the directory, NAME.sources, written at their paths below the directory's parent)
  $baseOption = @()
  $sourceFiles = @()
  $sources = Join-Path $root "cppinput\$name.sources"
  if (Test-Path $sources)
  {
    $baseOption = @('--convert-base', $dir)
    $sourceFiles = @(Get-Content $sources | Where-Object { $_ -and -not $_.StartsWith('#') } | ForEach-Object { Join-Path $in $_ })
  }
  # (kpp writes its errors to stderr; each line is taken as its text, "$_": Windows PowerShell makes a native command's
  # stderr line an error record, which Out-String writes with the command's place and wrapped at the console's width,
  # so NAME.expected-errors.txt's lines were not found in it)
  $ErrorActionPreference = 'Continue'
  if ($c -and (Test-Path (Join-Path $root "cppinput\$name.platforms")))
  {
    # (each platform's conversion, then the merges, each step only after the one before it succeeded)
    $linux = @('--convert-platform', 'linux', '--convert-predefines', (Join-Path $root '..\..\tools\ports\linux-predefines.txt'), '--convert-game-defines')
    $log = & $KppExe --no-std --quiet --c-sources --convert-marks @overridesOption @usesOption --convert "$out-windows" --ext .c,.h @options $in 2>&1 | ForEach-Object { "$_" } | Out-String
    if ($LASTEXITCODE -eq 0) { $log += & $KppExe --no-std --quiet --c-sources --convert-marks @linux @overridesOption @usesOption --convert "$out-linux" --ext .c,.h @options $in 2>&1 | ForEach-Object { "$_" } | Out-String }
    # (Linux arm64's too, made one with Linux x86-64's by config::arch: the Linux side of the platforms' merge)
    $linuxOut = "$out-linux"
    if ($LASTEXITCODE -eq 0 -and (Test-Path (Join-Path $root "cppinput\$name.arm64")))
    {
      $arm64 = @('--convert-platform', 'linux', '--convert-predefines', (Join-Path $root '..\..\tools\ports\linux-arm64-predefines.txt'), '--convert-game-defines')
      $log += & $KppExe --no-std --quiet --c-sources --convert-marks @arm64 @overridesOption @usesOption --convert "$out-linux-arm64" --ext .c,.h @options $in 2>&1 | ForEach-Object { "$_" } | Out-String
      if ($LASTEXITCODE -eq 0) { $log += & $KppExe --convert-merge-platform "$out-linux" "$out-linux-arm64" "$out-linux-both" 'config::arch == Arch::X86_64' 'config::arch == Arch::Arm64' 2>&1 | ForEach-Object { "$_" } | Out-String }
      $linuxOut = "$out-linux-both"
    }
    # (FreeBSD's too, made one with Linux's by config::platform: the second side of Windows' merge, Linux,FreeBSD)
    $posixNames = 'Linux'
    if ($LASTEXITCODE -eq 0 -and (Test-Path (Join-Path $root "cppinput\$name.freebsd")))
    {
      $freebsd = @('--convert-platform', 'freebsd', '--convert-predefines', (Join-Path $root '..\..\tools\ports\freebsd-predefines.txt'), '--convert-game-defines')
      $log += & $KppExe --no-std --quiet --c-sources --convert-marks @freebsd @overridesOption @usesOption --convert "$out-freebsd" --ext .c,.h @options $in 2>&1 | ForEach-Object { "$_" } | Out-String
      if ($LASTEXITCODE -eq 0) { $log += & $KppExe --convert-merge-platform $linuxOut "$out-freebsd" "$out-posix" Linux FreeBSD 2>&1 | ForEach-Object { "$_" } | Out-String }
      $linuxOut = "$out-posix"
      $posixNames = 'Linux,FreeBSD'
    }
    if ($LASTEXITCODE -eq 0) { $log += & $KppExe --convert-merge-platform "$out-windows" $linuxOut "$out-both" Windows $posixNames 2>&1 | ForEach-Object { "$_" } | Out-String }
    if ($LASTEXITCODE -eq 0) { $log += & $KppExe --convert-merge "$out-both" "$out-both" $out 2>&1 | ForEach-Object { "$_" } | Out-String }
    foreach ($own in @('windows', 'Windows'), @('linux', 'Linux'), @('linux-arm64', 'Linux', 'Arm64'), @('freebsd', 'FreeBSD'))
    {
      if ($LASTEXITCODE -ne 0 -or -not (Test-Path "$out-$($own[0])")) { continue }
      $names = @($own | Select-Object -Skip 1)
      $log += & python -I (Join-Path $root '..\..\tools\ports\check-merge.py') $out "$out-$($own[0])" @names 2>&1 | ForEach-Object { "$_" } | Out-String
    }
  }
  elseif (Test-Path (Join-Path $root "cppinput\$name.configurations"))
  {
    $release = @('--convert-predefines', (Join-Path $root "cppinput\$name.configurations"))
    $log = & $KppExe --no-std --quiet --convert-marks @overridesOption @usesOption --convert "$out-debug" --ext $extensions @options $in 2>&1 | ForEach-Object { "$_" } | Out-String
    if ($LASTEXITCODE -eq 0) { $log += & $KppExe --no-std --quiet --convert-marks @release @overridesOption @usesOption --convert "$out-release" --ext $extensions @options $in 2>&1 | ForEach-Object { "$_" } | Out-String }
    if ($LASTEXITCODE -eq 0) { $log += & $KppExe --convert-merge "$out-debug" "$out-release" $out 2>&1 | ForEach-Object { "$_" } | Out-String }
  }
  elseif ($c -and $sourceFiles.Count) { $log = & $KppExe --no-std --quiet --c-sources @overridesOption @usesOption @baseOption --convert $out --ext .c,.h @options @sourceFiles 2>&1 | ForEach-Object { "$_" } | Out-String }
  elseif ($c) { $log = & $KppExe --no-std --quiet --c-sources @overridesOption @usesOption --convert $out --ext .c,.h @options $in 2>&1 | ForEach-Object { "$_" } | Out-String }
  else { $log = & $KppExe --no-std --quiet @overridesOption @usesOption @baseOption --convert $out --ext $extensions @options $in @sourceFiles 2>&1 | ForEach-Object { "$_" } | Out-String }
  $ErrorActionPreference = 'Stop'
  $expectedErrors = Join-Path $root "cppinput\$name.expected-errors.txt"
  if (Test-Path $expectedErrors)
  {
    if ($LASTEXITCODE -eq 0) { return "${name}: the conversion succeeded, where $name.expected-errors.txt expects it to fail" }
    $missing = @(Get-Content $expectedErrors | Where-Object { $_ -and -not $_.StartsWith('#') -and -not $log.Contains($_) })
    if ($missing.Count) { return "${name}: the conversion's errors lack: $($missing -join ' | ') (it wrote: $($log.Trim()))" }
    return
  }
  if ($LASTEXITCODE -ne 0 -or $log -match 'error:') { return "${name}: the conversion failed (exit $LASTEXITCODE): $($log.Trim())" }
  # (NAME.expected-warnings.txt: the conversion's warnings, each a line that holds one of its lines, and no other)
  $expectedWarnings = Join-Path $root "cppinput\$name.expected-warnings.txt"
  if (Test-Path $expectedWarnings)
  {
    $wantWarnings = @(Get-Content $expectedWarnings | Where-Object { $_ -and -not $_.StartsWith('#') })
    $gotWarnings = @($log -split "`r?`n" | Where-Object { $_ -match ': warning: ' })
    $missing = @($wantWarnings | Where-Object { $w = $_; -not @($gotWarnings | Where-Object { $_.Contains($w) }).Count })
    if ($missing.Count -or $gotWarnings.Count -ne $wantWarnings.Count)
    {
      return "${name}: the conversion's warnings are not those of $name.expected-warnings.txt (it wrote: $($gotWarnings -join ' | '))"
    }
  }
  if ($library)
  {
    $converted = Join-Path $out 'in'
    $expected = Join-Path $root "cppinput\$name.expected"
    if (-not (Test-Path $expected)) { return "${name}: no cppinput\$name.expected\ (the conversion wrote $converted)" }
    $wrote = @(Get-ChildItem $converted -Recurse -File -Filter *.kpp | ForEach-Object { $_.FullName.Substring($converted.Length + 1) } | Sort-Object)
    $want = @(Get-ChildItem $expected -Recurse -File | ForEach-Object { $_.FullName.Substring($expected.Length + 1) } | Sort-Object)
    if (($wrote -join ', ') -ne ($want -join ', ')) { return "${name}: the conversion wrote $($wrote -join ', '), where $name.expected\ has $($want -join ', ')" }
    $differs = @($want | Where-Object { ((Get-Content -Raw (Join-Path $converted $_)) -replace "`r`n", "`n") -ne ((Get-Content -Raw (Join-Path $expected $_)) -replace "`r`n", "`n") })
    if ($differs.Count) { return "${name}: the conversion differs from $name.expected\ in $($differs -join ', ') (written to $converted)" }
    $got = @($want | ForEach-Object { Get-Content -Raw (Join-Path $converted $_) }) -join "`n"
  }
  else
  {
    $converted = Join-Path $out "in\$name.kpp"
    if (-not (Test-Path $converted)) { return "${name}: no $name.kpp written" }
    $expected = Join-Path $root "cppinput\$name.expected.kpp"
    $got = (Get-Content -Raw $converted) -replace "`r`n", "`n"
    if (-not (Test-Path $expected)) { return "${name}: no cppinput\$name.expected.kpp (the conversion wrote $converted)" }
    if ($got -ne ((Get-Content -Raw $expected) -replace "`r`n", "`n")) { return "${name}: the conversion differs from $name.expected.kpp (written to $converted)" }
  }
  # (the directories below the case's files that the program's C imports search, NAME.cinclude)
  $cincludeOption = @()
  $cinclude = Join-Path $root "cppinput\$name.cinclude"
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
  else
  {
    $program = $converted
    if (Test-Path $others) { $program = Join-Path $out 'in' } # (the case's files together)
    $mode = '--run'
    if ($got -match '(?m)^test ') { $mode = '--test' }
    $run = & $KppExe --this-pointer --quiet --no-server @rootsOption @cincludeOption $mode $program 2>&1 | Out-String
  }
  $ErrorActionPreference = 'Stop'
  if ($LASTEXITCODE -ne 0) { return "${name}: the converted program returned $LASTEXITCODE`: $($run.Trim())" }
}
$pool = [RunspaceFactory]::CreateRunspacePool(1, $Jobs)
$pool.Open()
$runs = @(foreach ($case in $cases)
{
  $shell = [PowerShell]::Create()
  $shell.RunspacePool = $pool
  [void]$shell.AddScript($runCase.ToString()).AddArgument($case).AddArgument($PSScriptRoot).AddArgument($work).AddArgument($KppExe)
  [pscustomobject]@{ Name = $case.Name; Shell = $shell; Handle = $shell.BeginInvoke() }
})
$failed = @(foreach ($r in $runs)
{
  # (a case's output is only its failure; one that stopped on an error fails with that error)
  try { @($r.Shell.EndInvoke($r.Handle)) | ForEach-Object { "$_" } }
  catch { $e = $_.Exception; if ($e.InnerException) { $e = $e.InnerException }; "$($r.Name): $($e.Message)" }
  $r.Shell.Dispose()
})
$pool.Close()
if ($failed.Count) { $failed | ForEach-Object { "FAIL cppinput: $_" }; "cppinput: FAILED ($($failed.Count) of $($cases.Count))"; exit 1 }
"cppinput: ALL PASSED ($($cases.Count) cases)"

# A project with a build.kpp (docs/build.md, "build.kpp"; src/Project/, projectlib/Project.kpp).
# `kpp new` makes one and `kpp --run` prints its greeting. Then a build.kpp with two executables from
# one src\ (the second leaves out the first's main and has its own in tests\), a --set setting
# reaching a program through a C include directory, and the release build. A build.kpp that does not
# compile, and one whose build() calls C, fail with an error. The executables are built through
# the compile server once (stopped with kpp --stop-server) and otherwise with --no-server.
# run_tests.cmd runs it. Its sections run at once, each in a process of its own (-Section NAME runs
# one): their projects are directories of their own under $work, so the test takes its longest
# section's time, not their sum (kovarex, 2026-11-04: the gate must be fast).
param([string]$KppExe = "$PSScriptRoot\..\build\kpp.exe", [string]$Section = '')
$ErrorActionPreference = 'Stop'
$work = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\build\tests\project'))
# The compile servers of this test's projects, stopped at its start and its end (testservers.ps1).
. "$PSScriptRoot\testservers.ps1"
function StopTestServers() { Stop-TestServers $work }
if (-not $Section)
{
  StopTestServers
  if (Test-Path $work) { Remove-Item -Recurse -Force $work }
  New-Item -ItemType Directory -Force $work | Out-Null
}
$KppExe = (Resolve-Path $KppExe).Path
$failed = 0
function Fail([string]$what) { Write-Output "FAIL project: $what"; $script:failed++ }
function Kpp([string[]]$arguments)
{
  $ErrorActionPreference = 'Continue'
  $output = & $KppExe @arguments 2>&1 | ForEach-Object { "$_" }
  $script:code = $LASTEXITCODE
  $ErrorActionPreference = 'Stop'
  return $output
}
# kpp with lines piped to its stdin, which no one answers on a terminal then: what it asks for is read from them.
function KppInput([string[]]$lines, [string[]]$arguments)
{
  $ErrorActionPreference = 'Continue'
  $output = $lines | & $KppExe @arguments 2>&1 | ForEach-Object { "$_" }
  $script:code = $LASTEXITCODE
  $ErrorActionPreference = 'Stop'
  return $output
}

# The sections, each started as `project.ps1 -Section NAME`, its output kept and shown in this order,
# its exit code its failures; one that stops on an error of its own (not a Fail) is a failure too.
$sections = 'basic', 'clibs', 'libraries', 'syslibs', 'matrix', 'sanitize', 'serveridle', 'emitasm', 'outside', 'runfile', 'measure', 'paths', 'readonly', 'linkinputs', 'pch', 'buildinfo', 'commands', 'usersettings', 'publish', 'registry', 'https', 'copies', 'update', 'cinclude', 'licenses', 'ports', 'longline'
function Run([string]$name) { return $Section -eq $name }
if (-not $Section)
{
  $running = foreach ($name in $sections)
  {
    $out = Join-Path $work "section-$name.out.txt"
    $err = Join-Path $work "section-$name.err.txt"
    $p = Start-Process powershell -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"", '-KppExe', "`"$KppExe`"", '-Section', $name `
           -RedirectStandardOutput $out -RedirectStandardError $err -PassThru -NoNewWindow
    $null = $p.Handle # (so that ExitCode is kept)
    [pscustomobject]@{ name = $name; process = $p; out = $out; err = $err }
  }
  $started = Get-Date
  $times = @()
  foreach ($r in $running)
  {
    $r.process.WaitForExit()
    $times += "$($r.name) $([int]($r.process.ExitTime - $started).TotalSeconds) s"
    $printed = @(Get-Content $r.out -ErrorAction SilentlyContinue)
    $printed
    $code = $r.process.ExitCode
    if ($code -ne 0 -and -not ($printed -match '^FAIL project: ')) { Fail "section $($r.name) stopped (exit $code):`n$((Get-Content $r.err -ErrorAction SilentlyContinue) -join "`n")" }
    else { $failed += $code }
  }
  StopTestServers
  Write-Output "project: sections at once, each done after $($times -join ', ')"
  if ($failed -eq 0) { Write-Output 'ok   project' }
  exit $failed
}

if (Run 'basic')
{
  Push-Location $work
  try
  {
    Kpp @('new') | Out-Null
    $output = Kpp @('--run')
    if ($code -ne 0 -or ($output -join "`n") -notmatch 'Hello from kpp') { Fail "kpp new, then kpp --run: $output" }
    # Outputs deleted under the live compile server (kovarex, 2026-11-02): the unchanged program's
    # build makes them again, never "built" for an executable that is not there. The output directory,
    # then one module's object, the executable, the .pdb.
    $program = (Get-ChildItem 'build\debug\*.exe').FullName
    $pdb = [IO.Path]::ChangeExtension($program, '.pdb')
    foreach ($removed in @(@('the output directory', 'build\debug'), @("one module's object", "$program.0.o"), @('the executable', $program), @('the .pdb', $pdb)))
    {
      if ($removed[1] -eq 'build\debug') { cmd /c rd /s /q build\debug } else { Remove-Item -LiteralPath $removed[1] }
      $savedLink = $env:LINK
      if ($removed[1] -eq $pdb) { $env:LINK = '/time+' } # (link.exe's phases in the link's output, kpp's)
      $output = Kpp @('--run')
      $env:LINK = $savedLink
      $missing = @($program, "$program.0.o", $pdb) | Where-Object { -not (Test-Path -LiteralPath $_) }
      if ($code -ne 0 -or ($output -join "`n") -notmatch 'Hello from kpp' -or $missing)
      { Fail "$($removed[0]) deleted under the compile server, then kpp --run: exit $code, missing [$($missing -join ', ')]`n$($output -join "`n")"; break }
      # Without its .pdb the link starts from nothing (Project/Build.cpp: the .ilk and the executable go too).
      # Given the rest of its incremental state, link.exe said "program database ... missing; performing
      # full link" and linked over it, and that link crashed now and then (LNK1000 in
      # IMAGE::BuildImage.FinalPhase, CI runs 41825684415 and 41927566409).
      if ($removed[1] -eq $pdb)
      {
        $linkSaid = @($output | Where-Object { $_ -match 'Linker: (Pass 1|IncrPass)|performing full link' })
        if (-not ($linkSaid -match 'Pass 1') -or ($linkSaid -match 'IncrPass|performing full link'))
        { Fail "the .pdb deleted, the relink was not one from nothing (link.exe: $($linkSaid -join '; '))" }
      }
    }
    # Visual Studio's builds and a terminal's (2026-11-04): VS's pass --msvc-diagnostics, and both
    # write build\debug. Each build's program prints what its source says, whichever built last: when
    # they had a server each, one linked the other's objects as its own (source "one", the program
    # "two"). They share one server now (server.cpp, serverKey), which the loop below checks too.
    $main = Get-Content -Raw 'src\main.kpp'
    foreach ($step in @(@('one', '--msvc-diagnostics'), @('one', ''), @('two', '--msvc-diagnostics'), @('one', ''), @('three', ''), @('two', '--msvc-diagnostics')))
    {
      [IO.File]::WriteAllText((Join-Path (Get-Location) 'src\main.kpp'), ($main -replace 'Hello from kpp', "Hello $($step[0])"))
      $output = Kpp (@($step[1] | Where-Object { $_ }) + @('--run'))
      if ($code -ne 0 -or ($output -join "`n") -notmatch "(?m)^Hello $($step[0])$")
      { Fail "two servers (the source says `"Hello $($step[0])`", built $(if ($step[1]) { 'with' } else { 'without' }) --msvc-diagnostics): exit $code`n$($output -join "`n")"; break }
    }
    # One server for both: its diagnostics are in each client's form, `main.kpp(N)` for VS and
    # `main.kpp:N` for a terminal, the same error kept by the server (the second and third builds
    # are its replays: no input changed).
    [IO.File]::WriteAllText((Join-Path (Get-Location) 'src\main.kpp'), $main + "`nint broken = noSuchName;`n")
    foreach ($step in @('--msvc-diagnostics', '', '--msvc-diagnostics'))
    {
      $output = (Kpp (@('--debug') + @($step | Where-Object { $_ }))) -join "`n"
      $place = if ($step) { '\(\d+\)' } else { ':\d+' }
      if ($code -eq 0 -or $output -notmatch "main\.kpp$place`: error: .*noSuchName" -or $output -match "[\x01\x02\x03]")
      { Fail "one server's error in the client's form (kpp $step): exit $code`n$output"; break }
    }
    [IO.File]::WriteAllText((Join-Path (Get-Location) 'src\main.kpp'), $main)
    Kpp @('--stop-server') | Out-Null
    # A cell's kpp that crashes under --no-server (KPP_CRASH_TEST=1: a write through a null pointer):
    # the build says so with the crash's code and exits with it. A crash's code is negative as an int
    # on Windows, which the build took for "no project here" and ran the arguments as a compiler's,
    # which said only "error: unknown option --no-server" (D, 2026-11-12).
    $env:KPP_CRASH_TEST = '1'
    $output = (Kpp @('--no-server')) -join "`n"
    Remove-Item Env:KPP_CRASH_TEST
    if ($code -ne -1073741819 -or $output -notmatch 'crashed \(exit code 0xC0000005\)' -or $output -match 'unknown option')
    { Fail "a cell's kpp that crashed under --no-server: exit $code`n$output" }
    # `kpp` alone (2026-11-04). Input from a pipe asks nothing and says so, listing the commands
    # (exit 2). The pipe a Cygwin or MSYS terminal gives its programs (Git Bash's mintty:
    # \msys-<hash>-pty0-from-master) is a terminal: the menu asks, and 0 quits.
    $ErrorActionPreference = 'Continue'
    $output = ('' | & $KppExe 2>&1 | ForEach-Object { "$_" }) -join "`n"
    $code = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    if ($code -ne 2 -or $output -notmatch 'kpp debug' -or $output -notmatch 'nothing was asked') { Fail "kpp alone, input from a pipe: exit $code`n$output" }
    $pipeName = 'msys-{0:x16}-pty0-from-master' -f $PID # (one per run: two worktrees' gates at once found one name's instances busy)
    $pipe = New-Object IO.Pipes.NamedPipeServerStream($pipeName, [IO.Pipes.PipeDirection]::Out)
    $connected = $pipe.WaitForConnectionAsync()
    $info = New-Object Diagnostics.ProcessStartInfo
    $info.FileName = "$env:SystemRoot\System32\cmd.exe"
    $info.Arguments = "/d /s /c `"`"$KppExe`" < \\.\pipe\$pipeName`""
    $info.WorkingDirectory = (Get-Location).Path
    $info.UseShellExecute = $false
    $info.RedirectStandardOutput = $true
    $menu = [Diagnostics.Process]::Start($info)
    $read = $menu.StandardOutput.ReadToEndAsync()
    if ($connected.Wait(30000))
    {
      $answer = [Text.Encoding]::ASCII.GetBytes("0`r`n")
      $pipe.Write($answer, 0, $answer.Length)
      $pipe.Flush()
    }
    $pipe.Dispose()
    if (-not $menu.WaitForExit(60000)) { $menu.Kill() }
    if ($menu.ExitCode -ne 0 -or $read.Result -notmatch '1  build, debug' -or $read.Result -match 'nothing was asked') { Fail "kpp alone, input from a mintty-like pipe: exit $($menu.ExitCode)`n$($read.Result)" }
    # A build with an option of its own has a server of its own: kpp --stop-server stops it with the
    # others and says which (2026-11-02).
    Kpp @('--verbose', '--run') | Out-Null
    $output = Kpp @('--stop-server')
    if ($code -ne 0 -or ($output -join "`n") -notmatch 'kpp: stopped the compile server of .*\(started with --verbose\)') { Fail "kpp --stop-server after kpp --verbose --run: exit $code`n$($output -join "`n")" }
    $output = Kpp @('--stop-server')
    if ($code -ne 0 -or ($output -join "`n") -notmatch 'kpp: no compile server of .* runs') { Fail "kpp --stop-server again: exit $code`n$($output -join "`n")" }
    # A project inside this one's directory (as the other sections' projects are under this one's,
    # running at once: one of their servers was stopped here, 2026-11-05) keeps its server: its files
    # are under this directory but not under this project's build\.
    New-Item -ItemType Directory -Force 'inner' | Out-Null
    Push-Location 'inner'
    Kpp @('new') | Out-Null
    Kpp @('--run') | Out-Null
    Pop-Location
    $output = Kpp @('--stop-server')
    if ($code -ne 0 -or ($output -join "`n") -notmatch 'kpp: no compile server of .* runs') { Fail "kpp --stop-server with a project inside this one, whose server runs: exit $code`n$($output -join "`n")" }
    Push-Location 'inner'
    $output = Kpp @('--stop-server')
    Pop-Location
    if ($code -ne 0 -or ($output -join "`n") -notmatch 'kpp: stopped the compile server of .*inner\.exe') { Fail "the inner project's kpp --stop-server: exit $code`n$($output -join "`n")" }
  }
  finally { Pop-Location }
}

# C libraries of a project (its own directory, so that it runs beside basic).
if (Run 'clibs')
{
  $clibs = Join-Path $work 'clibs'
  if (Test-Path $clibs) { cmd /c rd /s /q $clibs } # (an earlier run's objects, .res and data\second.bin, which its checks would take as this run's)
  New-Item -ItemType Directory -Force "$clibs\src" | Out-Null
  Push-Location $clibs
  try
  {

    New-Item -ItemType Directory -Force 'tests', 'include' | Out-Null
    Set-Content 'src\main.kpp' "int main()`n{`n  std::println(`"game `", answer());`n  return 0;`n}"
    Set-Content 'src\answer.kpp' "int answer() { return GREETING_NUMBER; }"
    Set-Content 'tests\tests.kpp' "int main()`n{`n  std::println(`"tests `", plus_one(answer()));`n  return 0;`n}"
    Set-Content 'include\greeting.h' "#define GREETING_NUMBER 41`nint plus_one(int value);"
    # A C library built from its sources: plus.c, and broken.c left out by exclude.
    New-Item -ItemType Directory -Force 'libs\plus' | Out-Null
    Set-Content 'libs\plus\plus.c' "#include `"greeting.h`"`nint plus_one(int value) { return value + PLUS; }"
    Set-Content 'libs\plus\broken.c' "this is no C"
    Set-Content 'build.kpp' @'
void build(Project& project)
{
  project.cInclude(project.setting("INCLUDE_ROOT", "missing") + "/include");
  CLibrary& plus = project.cLibrary("plus");
  plus.source("libs/plus");
  plus.exclude("libs/plus/broken.c");
  plus.include("include");
  plus.define("PLUS=1");
  project.executable("game", {"src"});
  Executable& tests = project.executable("game-tests", {"src", "tests"});
  tests.exclude("src/main.kpp");
  tests.link("plus");
  tests.systemLibrary("user32"); // a link file before the C include directories in the description
  tests.cInclude("include");
}
'@
    Set-Content 'src\greeting.kpp' 'extern "C" import "greeting.h";'
    $root = (Get-Location).Path
    foreach ($configuration in '--debug', '--release')
    {
      $output = Kpp @($configuration, '--no-server', '--set', "INCLUDE_ROOT=$root")
      if ($code -ne 0) { Fail "kpp $configuration`n$($output -join "`n")"; continue }
      $directory = $configuration.Substring(2)
      $game = & ".\build\$directory\game.exe"
      $tests = & ".\build\$directory\game-tests.exe"
      if ("$game" -ne 'game 41' -or "$tests" -ne 'tests 42') { Fail "$configuration printed '$game' and '$tests'" }
    }
    # kpp --test builds the C libraries its program links, in its configuration's directory, where no build
    # made them (it linked build\clib\flags-HASH\plus.lib, which a debug build had left, or failed without one).
    cmd /c rd /s /q 'build\clib'
    Set-Content 'tests\plus.kpp' "test PlusOne`n{`n  check(plus_one(1) == 2);`n}"
    $output = (Kpp @('--test', 'game-tests', '--no-server', '--set', "INCLUDE_ROOT=$root")) -join "`n"
    if ($code -ne 0 -or $output -notmatch '\b1 test\b') { Fail "kpp --test with no C library built: exit $code`n$output" }
    Remove-Item 'tests\plus.kpp'
    $output = Kpp @('--release', '--no-server', '--set', "INCLUDE_ROOT=$root")
    if ($code -ne 0) { Fail "kpp --release after kpp --test`n$($output -join "`n")" }

    $good = Get-Content 'build.kpp' -Raw
    # A configuration with C flags of its own and whole-program optimization, as factorio-in-kpp's final
    # (build.kpp's cFlag, kpp --lto full): its C library is compiled with them (-DPLUS=2 after the
    # library's PLUS=1: tests 43) into a directory of those flags', as bitcode (-flto) that the link
    # optimizes with the program's modules as one; the release build's objects stay where they are,
    # untouched. Every C library is compiled without stack cookies (/GS-, as Factorio's C++ builds).
    $releaseLib = (Get-Item 'build\clib\plus.lib').LastWriteTimeUtc
    $flags = Get-Content 'build\clib\plus\flags.txt' -Raw
    if ($flags -notmatch '/GS-|-fno-stack-protector') { Fail "the C library is compiled with stack cookies: $flags" }
    # A debug build's C libraries are unoptimized (/Od after kpp's /O2, kovarex 2026-11-07: "debug
    # builds means everything debug"), in a directory of their flags' own; release's are optimized.
    $debugDirectories = @(Get-ChildItem 'build\clib\flags-*\plus\flags.txt' -ErrorAction SilentlyContinue | Where-Object { (Get-Content $_.FullName -Raw) -match ' /Od' })
    if ($debugDirectories.Count -ne 1) { Fail "the debug build's C library is not compiled with /Od in a directory of its own: $($debugDirectories.Count) such" }
    if ($flags -match '/Od') { Fail "the release build's C library is compiled unoptimized: $flags" }
    Set-Content 'build.kpp' ($good -replace '\}\s*$', "  Configuration& whole = project.configuration(`"whole`", `"release`");`n  whole.argument(`"--lto`");`n  whole.argument(`"full`");`n  whole.cFlag(`"-flto`");`n  whole.cFlag(`"-DPLUS=2`");`n}`n")
    $output = Kpp @('game-tests', 'whole', '--no-server', '--set', "INCLUDE_ROOT=$root")
    $tests = if ($code -eq 0) { & '.\build\whole\game-tests.exe' } else { '' }
    $objects = @(Get-ChildItem 'build\clib\flags-*\plus\flags.txt' -ErrorAction SilentlyContinue | Where-Object { (Get-Content $_.FullName -Raw) -match '-flto' } |
                 ForEach-Object { Get-ChildItem (Join-Path $_.DirectoryName '*.obj') })
    $notBitcode = @($objects | Where-Object { $b = [IO.File]::ReadAllBytes($_.FullName); -not ($b[0] -eq 0x42 -and $b[1] -eq 0x43 -and $b[2] -eq 0xC0 -and $b[3] -eq 0xDE) })
    $link = if (Test-Path 'build\whole\game-tests.exe.link.rsp') { @(Get-Content 'build\whole\game-tests.exe.link.rsp') } else { @() }
    if ($code -ne 0 -or "$tests" -ne 'tests 43') { Fail "kpp game-tests whole (--lto full, cFlag -DPLUS=2): exit $code, printed '$tests'`n$($output -join "`n")" }
    elseif ($objects.Count -eq 0 -or $notBitcode.Count -gt 0) { Fail "the whole configuration's C library objects are not all bitcode (-flto): $($objects.Name -join ', ')" }
    elseif ($link -notcontains '-flto') { Fail "the whole configuration's link is no full LTO: $($link -join ' ')" }
    elseif ((Get-Item 'build\clib\plus.lib').LastWriteTimeUtc -ne $releaseLib) { Fail "the whole configuration's build rebuilt the release build's C library" }
    Set-Content 'build.kpp' $good
    # A C library whose build failed part way under other flags (another toolchain's, here two defines)
    # is compiled again whole under its old ones: plus.c compiled under PLUS=5 and other.c did not, and
    # the old flags' stamp (flags.txt) took plus.c's object as theirs, linked (tests 46).
    Set-Content 'libs\plus\other.c' "#ifdef FAIL_OTHER`n#error other.c fails under FAIL_OTHER`n#endif`nint other_value(void) { return 1; }"
    $output = Kpp @('--release', '--no-server', '--set', "INCLUDE_ROOT=$root")
    if ($code -ne 0) { Fail "kpp --release with other.c: exit $code`n$($output -join "`n")" }
    Set-Content 'build.kpp' ($good -replace 'plus\.define\("PLUS=1"\);', 'plus.define("PLUS=5"); plus.define("FAIL_OTHER");')
    $output = Kpp @('--release', '--no-server', '--set', "INCLUDE_ROOT=$root")
    if ($code -eq 0) { Fail "kpp --release built with other.c failing under FAIL_OTHER`n$($output -join "`n")" }
    Set-Content 'build.kpp' $good
    $output = Kpp @('--release', '--no-server', '--set', "INCLUDE_ROOT=$root")
    $tests = if ($code -eq 0) { & '.\build\release\game-tests.exe' } else { '' }
    if ($code -ne 0 -or "$tests" -ne 'tests 42') { Fail "kpp --release after a build failed under other flags: exit $code, printed '$tests' (46: the failed build's plus.c object linked)`n$($output -join "`n")" }
    Remove-Item 'libs\plus\other.c'
    # A source left out with nothing else to compile leaves the archive (2026-11-08: the archive was
    # made again only when something compiled, so extra.c's object stayed in plus.lib, and the link
    # could still take it): its symbol is in plus.lib, then excluded, not.
    Set-Content 'libs\plus\extra.c' 'int extra_value_in_the_archive(void) { return 7; }'
    $inArchive = { [IO.File]::ReadAllText((Resolve-Path 'build\clib\plus.lib').Path, [Text.Encoding]::ASCII).Contains('extra_value_in_the_archive') }
    $output = Kpp @('--release', '--no-server', '--set', "INCLUDE_ROOT=$root")
    if ($code -ne 0 -or -not (& $inArchive)) { Fail "kpp --release with extra.c: exit $code, its symbol in plus.lib: $(& $inArchive)`n$($output -join "`n")" }
    Set-Content 'build.kpp' ($good -replace 'plus\.define\("PLUS=1"\);', "plus.define(`"PLUS=1`");`n  plus.exclude(`"libs/plus/extra.c`");")
    $output = Kpp @('--release', '--no-server', '--set', "INCLUDE_ROOT=$root")
    if ($code -ne 0 -or (& $inArchive)) { Fail "kpp --release with extra.c excluded: exit $code, its symbol still in plus.lib: $(& $inArchive)`n$($output -join "`n")" }
    Set-Content 'build.kpp' $good
    Remove-Item 'libs\plus\extra.c'
    # exclude takes a directory as source does (its files were compiled, without a word), and one that names nothing
    # is an error.
    New-Item -ItemType Directory -Force 'libs\plus\demo' | Out-Null
    Set-Content 'libs\plus\demo\demo.c' 'this is no C'
    Set-Content 'build.kpp' ($good -replace 'plus\.define\("PLUS=1"\);', "plus.define(`"PLUS=1`");`n  plus.exclude(`"libs/plus/demo`");")
    $output = Kpp @('--release', '--no-server', '--set', "INCLUDE_ROOT=$root")
    if ($code -ne 0) { Fail "kpp --release with the directory demo excluded: exit $code`n$($output -join "`n")" }
    cmd /c rd /s /q 'libs\plus\demo'
    $output = Kpp @('--release', '--no-server', '--set', "INCLUDE_ROOT=$root")
    if ($code -eq 0 -or ($output -join "`n") -notmatch "the C library plus: exclude's libs/plus/demo does not exist") { Fail "an exclude of a directory that is not there: exit $code`n$($output -join "`n")" }
    Set-Content 'build.kpp' $good
    # A C library's resource script (llvm-rc) naming a file next to it and one outside its directory, as
    # factorio-in-kpp's names its icon in ..\..\data. With the outside one missing the build fails, and
    # what llvm-rc wrote before it failed is no .res that the next build takes as made (it was linked,
    # and lld-link failed on it: "Stream Error"). Then there: the next build compiles the script again,
    # and its .res has that file's bytes; then changed: again.
    Set-Content 'libs\plus\plus.rc' "1 RCDATA `"first.bin`"`n2 RCDATA `"../../data/second.bin`""
    Set-Content -LiteralPath 'libs\plus\first.bin' -Value 'KPP-FIRST' -NoNewline # (named: -NoNewline first swaps path and value)
    Set-Content 'build.kpp' ($good -replace 'plus\.define\("PLUS=1"\);', "plus.define(`"PLUS=1`");`n  plus.resource(`"libs/plus/plus.rc`");")
    $res = 'build\clib\plus\plus.res' # (release's: a debug build's libraries are in a directory of their flags')
    $output = Kpp @('--release', '--no-server', '--set', "INCLUDE_ROOT=$root")
    if ($code -eq 0 -or ($output -join "`n") -notmatch 'plus\.rc: error: llvm-rc could not compile it') { Fail "a resource script naming a missing file: exit $code`n$($output -join "`n")" }
    elseif (Test-Path $res) { Fail "a resource script naming a missing file left $res ($((Get-Item $res).Length) bytes) for the next build" }
    New-Item -ItemType Directory -Force 'data' | Out-Null
    foreach ($marker in 'KPP-SECOND-ONE', 'KPP-SECOND-TWO')
    {
      Set-Content -LiteralPath 'data\second.bin' -Value $marker -NoNewline
      $output = Kpp @('--release', '--no-server', '--set', "INCLUDE_ROOT=$root")
      $bytes = if (Test-Path $res) { [IO.File]::ReadAllText((Resolve-Path $res).Path, [Text.Encoding]::ASCII) } else { '' }
      if ($code -ne 0 -or -not $bytes.Contains($marker)) { Fail "the resource script's file outside its directory, now ${marker}: exit $code, in ${res}: $($bytes.Contains($marker))`n$($output -join "`n")" }
    }
    Set-Content 'build.kpp' $good
    Set-Content 'build.kpp' "void build(Project& project)`n{`n  project.executable(`"x`", {undefinedName});`n}"
    $output = Kpp @('--no-server')
    if ($code -eq 0 -or ($output -join "`n") -notmatch "build\.kpp:3: error: ") { Fail "a build.kpp with an error: exit $code`n$($output -join "`n")" }
    Set-Content 'build.kpp' "extern `"C`" int puts(const char*);`nvoid build([[maybe_unused]] Project& project)`n{`n  puts(`"io`");`n}"
    $output = Kpp @('--no-server')
    if ($code -eq 0 -or ($output -join "`n") -notmatch 'puts, a C function, which has no body to run at compile time') { Fail "a build() calling C: exit $code`n$($output -join "`n")" }
    Set-Content 'build.kpp' $good
  }
  finally { Pop-Location }
}

# kpp libraries (docs/build.md, "kpp libraries"): app uses greet from its libraries\, greet uses text
# next to it there; kpp --test in greet runs its tests and its test roots' with the runner's
# arguments, and kpp there builds nothing and says so; a minimum version above greet's, a missing
# library and a minimum kpp above this one are errors. greet's option suffix (config::greet::suffix):
# its default, a configuration's value, the command line's, `kpp options` (with greet scoped and text
# unscoped, design.md 16), and three errors: a required option unset, an unknown option, a value not
# of its type; a library name that is no identifier is an error.
if (Run 'libraries')
{
  $app = Join-Path $work 'app'
  New-Item -ItemType Directory -Force "$app\src", "$app\libraries\greet\src", "$app\libraries\greet\tests", "$app\libraries\text\src" | Out-Null
  Push-Location $app
  try
  {
    $appBuild = "void build(Project& project)`n{`n  project.executable(`"app`", {`"src`"});`n  project.use(`"greet`", `"0.2`");`n  project.configuration(`"release`").config(`"greet::suffix`", `".`");`n}"
    Set-Content 'build.kpp' $appBuild
    Set-Content 'src\main.kpp' "int main()`n{`n  std::println(greet::greeting(`"app`"));`n  return 0;`n}"
    $greet = @'
void build(Project& project)
{
  Library& greet = project.library("greet");
  greet.version = "0.2.1";
  greet.license = "MIT";
  greet.minimumKpp = "0.1.0";
  greet.test("tests");
  greet.use("text");
  greet.option("suffix", "", "what follows the name");
}
'@
    Set-Content 'libraries\greet\build.kpp' $greet
    Set-Content 'libraries\greet\src\greet.kpp' "std::String greeting(std::StringView name) { return shout(`"hello`") + name + config::greet::suffix; }`ntest greeting`n{`n  check(greeting(`"a`") == `"hello! a`");`n}"
    Set-Content 'libraries\greet\tests\more.kpp' "test greetingTwice`n{`n  check(greeting(`"b`") == `"hello! b`");`n  check(greeting(`"c`") == `"wrong`");`n}"
    $text = "void build(Project& project)`n{`n  Library& text = project.library(`"text`");`n  text.version = `"1.0.0`";`n  text.unscoped = true;`n}"
    Set-Content 'libraries\text\build.kpp' $text
    Set-Content 'libraries\text\src\text.kpp' "std::String shout(std::StringView s) { std::String r = s; r << `"! `"; return r; }"
    $output = Kpp @('--no-server')
    $printed = if ($code -eq 0) { & '.\build\debug\app.exe' } else { '' }
    if ($code -ne 0 -or "$printed" -ne 'hello! app') { Fail "an executable using a library: exit $code, printed '$printed'`n$($output -join "`n")" }
    # A library's and a project's own build\ hold what kpp wrote, never sources: a stale
    # build\kpp\settings.kpp an older kpp wrote into a library rooted at its own directory
    # (factorio-in-kpp's libraries\zlib, `zlib.root(".")`, on 0.2.1287: "'StringView' is not declared",
    # kovarex 2026-11-10) is not compiled, nor one in a project rooted at its own directory.
    foreach ($case in @(
        # (an executable rooted at src using a library rooted at its own directory, as zlib)
        @('flat', 'libraries\flat\build\kpp\settings.kpp',
          "void build(Project& project)`n{`n  project.executable(`"app`", {`"src`"});`n  project.use(`"flat`");`n}"),
        # (a project rooted at its own directory, its build.kpp left out by hand)
        @('own', 'build\kpp\stale.kpp',
          "void build(Project& project)`n{`n  Executable& app = project.executable(`"app`", {`".`"});`n  app.exclude(`"build.kpp`");`n}")))
    {
      $dir = Join-Path $work "stale-$($case[0])"
      New-Item -ItemType Directory -Force "$dir\src", "$dir\libraries\flat", (Join-Path $dir (Split-Path $case[1])) | Out-Null
      Push-Location $dir
      try
      {
        Set-Content 'build.kpp' $case[2]
        Set-Content 'libraries\flat\build.kpp' "void build(Project& project)`n{`n  Library& flat = project.library(`"flat`");`n  flat.version = `"1.0.0`";`n  flat.root(`".`");`n}"
        Set-Content 'libraries\flat\flat.kpp' "int value() { return 42; }"
        if ($case[0] -eq 'flat') { Set-Content 'src\main.kpp' "int main()`n{`n  std::println(std::toString(flat::value()));`n  return 0;`n}" }
        else { Remove-Item -Recurse -Force 'libraries', 'src'; Set-Content 'main.kpp' "int main()`n{`n  std::println(std::toString(42));`n  return 0;`n}" }
        Set-Content $case[1] "const StringView configurationName = `"debug`"; this does not compile"
        $output = Kpp @('--no-server')
        $printed = if ($code -eq 0) { & '.\build\debug\app.exe' } else { '' }
        if ($code -ne 0 -or "$printed" -ne '42') { Fail "a stale $($case[1]) compiled as a source: exit $code, printed '$printed'`n$($output -join "`n")" }
        # Through a compile server too: its kept listing, which a file written under build\ does not enter.
        $output = Kpp @('debug')
        Set-Content $case[1] "still does not compile"
        $output += Kpp @('debug')
        $printed = if ($code -eq 0) { & '.\build\debug\app.exe' } else { '' }
        if ($code -ne 0 -or "$printed" -ne '42') { Fail "a stale $($case[1]), through the compile server: exit $code, printed '$printed'`n$($output -join "`n")" }
        $null = Kpp @('--stop-server')
      }
      finally { Pop-Location }
    }
    # Visual Studio's tree: each used library's files under Libraries\NAME (G, 2026-11-05: gorating's
    # src and every library's src were one folder "src"), the program's own under src.
    $output = (Kpp @('--no-server', '--generate-visual-studio-files')) -join "`n"
    $filters = Get-Content 'build\visual-studio\app.vcxproj.filters' -Raw -ErrorAction SilentlyContinue
    foreach ($pair in @(@('src\main.kpp', 'src'), @('libraries\greet\src\greet.kpp', 'Libraries\greet'), @('libraries\text\src\text.kpp', 'Libraries\text')))
    {
      if ($code -ne 0 -or $filters -notmatch ([regex]::Escape("$app\$($pair[0])") + '"><Filter>' + [regex]::Escape($pair[1]) + '</Filter>')) { Fail "Visual Studio's folder of $($pair[0]): not $($pair[1]): exit $code`n$output`n$filters" }
    }
    if ($filters -notmatch 'Filter Include="Libraries"') { Fail "Visual Studio's folder Libraries is missing:`n$filters" }
    # greet is scoped: a bare greeting() from the program is an error; text is unscoped (shout bare in greet).
    Set-Content 'src\main.kpp' "int main()`n{`n  std::println(greeting(`"app`"));`n  return 0;`n}"
    $output = (Kpp @('--no-server')) -join "`n"
    if ($code -eq 0 -or $output -notmatch 'did you mean greet::greeting') { Fail "a scoped library's name used bare: exit $code`n$output" }
    Set-Content 'src\main.kpp' "int main()`n{`n  std::println(greet::greeting(`"app`"));`n  return 0;`n}"
    foreach ($case in @(@(@('release'), 'hello! app.'), @(@('--config', 'greet::suffix=?'), 'hello! app?')))
    {
      $output = Kpp ($case[0] + @('--no-server', '--run'))
      if ($code -ne 0 -or $output[-1] -ne $case[1]) { Fail "the option greet::suffix, kpp $($case[0] -join ' '): '$($output[-1])', not '$($case[1])'`n$($output -join "`n")" }
    }
    $output = (Kpp @('options', 'release')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'greet::suffix = \.  string, default ; set by the configuration release') { Fail "kpp options: exit $code`n$output" }
    if ($output -notmatch 'library greet, scoped: greet::NAME' -or $output -notmatch 'library text, unscoped: its names are bare') { Fail "kpp options, the libraries' scopes:`n$output" }
    Set-Content 'libraries\text\build.kpp' "void build(Project& project)`n{`n  Library& text = project.library(`"te-xt`");`n  text.version = `"1.0.0`";`n}"
    $output = (Kpp @('--no-server')) -join "`n"
    if ($code -eq 0 -or $output -notmatch 'the library "te-xt" needs a name that is an identifier') { Fail "a library named te-xt: exit $code`n$output" }
    Set-Content 'libraries\text\build.kpp' $text
    # What a used library's build.kpp may point kpp at (docs/design.md, "What a library's build.kpp can
    # do"): its roots and test roots inside its directory, system libraries that are names, use() paths
    # inside the directory holding it. Each other one is an error before anything of it is read.
    $outside = (Split-Path $app)
    foreach ($case in @(
        @('text.root("../../src");', "the library text's root \.\./\.\./src is outside its directory"),
        @('text.test("../greet");', "the library text's root \.\./greet is outside its directory"),
        @("text.root(`"$($outside -replace '\\', '/')`");", "the library text's root .* is outside its directory"),
        @('text.systemLibrary("-lother");', 'the system library "-lother" is not a library''s name'),
        @('text.systemLibrary("../lib/other");', 'the system library "\.\./lib/other" is not a library''s name'),
        @('text.systemLibrary("other lib", Platform::Windows);', 'the system library "other lib" is not a library''s name')))
    {
      Set-Content 'libraries\text\build.kpp' ($text -replace '\}$', "  $($case[0])`n}")
      $output = (Kpp @('--no-server')) -join "`n"
      if ($code -eq 0 -or $output -notmatch $case[1]) { Fail "a used library's build.kpp, $($case[0]): exit $code`n$output" }
    }
    Set-Content 'libraries\text\build.kpp' $text
    Set-Content 'libraries\greet\build.kpp' ($greet -replace 'greet.use\("text"\);', 'greet.use("text", local("../../../elsewhere/text"));')
    $output = (Kpp @('--no-server')) -join "`n"
    if ($code -eq 0 -or $output -notmatch 'the library text is used from .*elsewhere\\text, outside .*libraries: a used library''s use\(\) paths stay') { Fail "a used library's use() path outside its directory's: exit $code`n$output" }
    # (a sibling, as factorio-in-kpp's minizip uses "../zlib")
    Set-Content 'libraries\greet\build.kpp' ($greet -replace 'greet.use\("text"\);', 'greet.use("text", local("../text"));')
    $output = (Kpp @('--no-server')) -join "`n"
    if ($code -ne 0) { Fail "a used library's use() path to its sibling: exit $code`n$output" }
    Set-Content 'libraries\greet\build.kpp' $greet
    foreach ($case in @(
        @('greet.requiredOption("volume", "int", "how loud");', '', 'the library greet needs its option volume \(int: how loud\), which nothing sets for app debug'),
        @('', '  project.config("greet::colour", "red");', 'greet::colour is set by the project \(project.config\), and the library greet has no option colour \(its options: suffix\)'),
        @('greet.option("times", 1, "how often");', '  project.config("greet::times", "often");', 'greet::times is often \(set by the project \(project.config\)\), which is not an int')))
    {
      Set-Content 'libraries\greet\build.kpp' ($greet -replace 'greet.use\("text"\);', "greet.use(`"text`");`n  $($case[0])")
      Set-Content 'build.kpp' ($appBuild -replace '\}$', "$($case[1])`n}")
      $output = (Kpp @('--no-server')) -join "`n"
      if ($code -eq 0 -or $output -notmatch $case[2]) { Fail "a library option's error, '$($case[2])': exit $code`n$output" }
    }
    Set-Content 'libraries\greet\build.kpp' $greet
    Set-Content 'build.kpp' $appBuild
    Push-Location 'libraries\greet'
    $output = (Kpp @('--test', '--no-server')) -join "`n"
    if ($code -ne 1 -or $output -notmatch '2 tests, 1 failed' -or $output -notmatch 'more\.kpp:4:3: check failed') { Fail "kpp --test in a library: exit $code`n$output" }
    $output = (Kpp @('--test', '--no-server', '--', '--filter', 'greet.kpp > greeting')) -join "`n"
    if ($code -ne 0 -or $output -notmatch '\b1 test\b') { Fail "kpp --test -- --filter: exit $code`n$output" }
    # Without --test, a library project's build has no executable to build, and says so (it read the
    # first of no cells, for --run's check of the platform: a crash, 2026-11-30).
    $output = (Kpp @('--no-server')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'build\.kpp describes no executable; kpp --test builds and runs its library''s tests') { Fail "kpp in a library's directory: exit $code`n$output" }
    Set-Content 'build.kpp' ($greet -replace '0\.1\.0', '99.0.0')
    Pop-Location
    $output = (Kpp @('--no-server')) -join "`n"
    if ($code -eq 0 -or $output -notmatch 'the library greet needs kpp 99\.0\.0 or later') { Fail "a minimum kpp above this one: exit $code`n$output" }
    # Against this kpp's own version (kpp --version; 0.2.N+dirty counts as 0.2.N): exactly it builds,
    # its next patch is refused. (The version compared was a constant, 0.1.0, until 2026-11-03.)
    if ((& $KppExe --version | Select-Object -First 1) -match '^kpp (\d+)\.(\d+)\.(\d+)')
    {
      $own = "$($Matches[1]).$($Matches[2]).$($Matches[3])"
      $next = "$($Matches[1]).$($Matches[2]).$([int]$Matches[3] + 1)"
      Set-Content 'libraries\greet\build.kpp' ($greet -replace '0\.1\.0', $own)
      $output = (Kpp @('--no-server')) -join "`n"
      if ($code -ne 0) { Fail "a minimum kpp equal to this one ($own): exit $code`n$output" }
      Set-Content 'libraries\greet\build.kpp' ($greet -replace '0\.1\.0', $next)
      $output = (Kpp @('--no-server')) -join "`n"
      if ($code -eq 0 -or $output -notmatch "the library greet needs kpp $([regex]::Escape($next)) or later, and this is kpp $([regex]::Escape($own))") { Fail "a minimum kpp one patch above this one ($next): exit $code`n$output" }
      # The project's own (project.minimumKpp, docs/build.md, "The lowest kpp a project builds with"): its next patch
      # is refused with that one error before anything is compiled, build.kpp included (the setting of a later kpp
      # in it, which this kpp's projectlib lacks, is not reported), and this kpp's own version builds.
      Set-Content 'libraries\greet\build.kpp' $greet
      $later = "void build(Project& project)`n{`n  project.minimumKpp = `"$next`";`n  project.executable(`"app`", {`"src`"});`n  project.use(`"greet`");`n  project.settingOfALaterKpp = true;`n}"
      Set-Content 'build.kpp' $later
      $output = @(Kpp @('--no-server'))
      if ($code -eq 0 -or $output.Count -ne 1 -or $output[0] -notmatch "build\.kpp: error: this project needs kpp $([regex]::Escape($next)) or later, and this is kpp $([regex]::Escape($own))") { Fail "a project's minimum kpp one patch above this one ($next): exit $code`n$($output -join "`n")" }
      Set-Content 'build.kpp' "void build(Project& project)`n{`n  project.minimumKpp = `"$own`";`n  project.executable(`"app`", {`"src`"});`n  project.use(`"greet`");`n}"
      $output = (Kpp @('--no-server')) -join "`n"
      if ($code -ne 0) { Fail "a project's minimum kpp equal to this one ($own): exit $code`n$output" }
      Set-Content 'build.kpp' $appBuild
    }
    else { Fail "kpp --version names no version: $(& $KppExe --version | Select-Object -First 1)" }
    Set-Content 'libraries\greet\build.kpp' $greet
    Set-Content 'build.kpp' "void build(Project& project)`n{`n  project.executable(`"app`", {`"src`"});`n  project.use(`"greet`", `"0.3`");`n}"
    $output = (Kpp @('--no-server')) -join "`n"
    if ($code -eq 0 -or $output -notmatch 'it uses the library greet 0\.3 or later, and .* has 0\.2\.1') { Fail "a minimum version above the library's: exit $code`n$output" }
    Set-Content 'build.kpp' "void build(Project& project)`n{`n  project.executable(`"app`", {`"src`"});`n  project.use(`"jsno`");`n}"
    $output = (Kpp @('--no-server')) -join "`n"
    if ($code -eq 0 -or $output -notmatch 'the library jsno is neither in .*libraries\\jsno nor among kpp''s own libraries') { Fail "a missing library: exit $code`n$output" }
    # kpp's own libraries (2026-11-04: a release brings them): base64, of which the project has no
    # copy, comes from the libraries\ beside stdlib\ (the checkout's, for this kpp); a copy in the
    # project's libraries\ comes first.
    Set-Content 'build.kpp' "void build(Project& project)`n{`n  project.executable(`"app`", {`"src`"});`n  project.use(`"base64`");`n}"
    Set-Content 'src\main.kpp' "int main()`n{`n  std::println(base64::base64Encode(`"kpp`"));`n  return 0;`n}"
    $output = (Kpp @('--no-server', '--run')) -join "`n"
    if ($code -ne 0 -or $output -notmatch '(?m)^a3Bw$') { Fail "base64 from kpp's own libraries: exit $code`n$output" }
    New-Item -ItemType Directory -Force 'libraries\base64\src' | Out-Null
    Set-Content 'libraries\base64\build.kpp' "void build(Project& project)`n{`n  Library& base64 = project.library(`"base64`");`n  base64.version = `"9.0.0`";`n  base64.root(`"src`");`n}"
    Set-Content 'libraries\base64\src\Base64.kpp' "std::String base64Encode([[maybe_unused]] std::StringView data) { return `"the project's own base64`"; }"
    $output = (Kpp @('--no-server', '--run')) -join "`n"
    if ($code -ne 0 -or $output -notmatch "(?m)^the project's own base64$") { Fail "a project's own base64 before kpp's: exit $code`n$output" }
    cmd /c rd /s /q 'libraries\base64'
  }
  finally { Pop-Location }
}
# A library's system libraries and config declarations, a converted library's shape (a project of
# its own, so that it runs beside the other libraries part).
if (Run 'syslibs')
{
  $sys = Join-Path $work 'syslibs'
  New-Item -ItemType Directory -Force (Join-Path $sys 'src') | Out-Null
  Push-Location $sys
  try
  {
    # A library's system libraries (Library::systemLibrary, 2026-11-04: httpclient's OpenSSL on
    # FreeBSD): sys calls version.dll's GetFileVersionInfoSizeA, which kpp does not link by itself.
    # systemLibrary("version", Platform::Windows) reaches the link of app, which uses sys, and of sys's
    # own tests; one for FreeBSD is left out (no such library here); without them, or with that one
    # for every platform, the link fails.
    New-Item -ItemType Directory -Force 'libraries\sys\src' | Out-Null
    $sysBuild = "void build(Project& project)`n{`n  Library& sys = project.library(`"sys`");`n  sys.version = `"1.0.0`";`n  LINKS`n}"
    Set-Content 'libraries\sys\src\sys.kpp' "extern `"C`" unsigned long GetFileVersionInfoSizeA(const char* name, unsigned long* handle);`nbool versioned() { unsigned long h = 0; return GetFileVersionInfoSizeA(`"kernel32.dll`", &h) > 0; }`ntest kernel32HasAVersion`n{`n  check(versioned());`n}"
    Set-Content 'src\main.kpp' "int main()`n{`n  if (sys::versioned())`n    std::println(`"versioned`");`n  else`n    std::println(`"none`");`n  return 0;`n}"
    Set-Content 'build.kpp' "void build(Project& project)`n{`n  Executable& app = project.executable(`"app`", {`"src`"});`n  app.use(`"sys`");`n}"
    Set-Content 'libraries\sys\build.kpp' ($sysBuild -replace 'LINKS', "sys.systemLibrary(`"version`", Platform::Windows);`n  sys.systemLibrary(`"nosuchlibrary`", Platform::FreeBSD);")
    $output = Kpp @('--no-server', '--run')
    if ($code -ne 0 -or $output[-1] -ne 'versioned') { Fail "a library's system library, kpp --run: exit $code`n$($output -join "`n")" }
    Push-Location 'libraries\sys'
    $output = (Kpp @('--test', '--no-server')) -join "`n"
    Pop-Location
    if ($code -ne 0 -or $output -notmatch '\b1 test, 0 failed') { Fail "a library's system library in its own tests: exit $code`n$output" }
    foreach ($case in @(@('', 'GetFileVersionInfoSizeA'), @("sys.systemLibrary(`"version`");`n  sys.systemLibrary(`"nosuchlibrary`");", 'nosuchlibrary')))
    {
      Set-Content 'libraries\sys\build.kpp' ($sysBuild -replace 'LINKS', $case[0])
      $output = (Kpp @('--no-server')) -join "`n"
      if ($code -eq 0 -or $output -notmatch $case[1]) { Fail "a library's system libraries '$($case[0])': the link did not fail on $($case[1]): exit $code`n$output" }
    }
    # An executable's own, with a platform too (Executable::systemLibrary(NAME, PLATFORM), 2026-11-05):
    # sys names none now; app's version.dll for Windows links, its nosuchlibrary for FreeBSD is left
    # out; for every platform, the link fails on it.
    Set-Content 'libraries\sys\build.kpp' ($sysBuild -replace 'LINKS', '')
    foreach ($case in @(@("app.systemLibrary(`"version`", Platform::Windows);`n  app.systemLibrary(`"nosuchlibrary`", Platform::FreeBSD);", 0),
                        @("app.systemLibrary(`"version`");`n  app.systemLibrary(`"nosuchlibrary`");", 1)))
    {
      Set-Content 'build.kpp' "void build(Project& project)`n{`n  Executable& app = project.executable(`"app`", {`"src`"});`n  app.use(`"sys`");`n  $($case[0])`n}"
      $output = @(Kpp @('--no-server', '--run'))
      if ($case[1] -eq 0 -and ($code -ne 0 -or $output[-1] -ne 'versioned')) { Fail "an executable's system libraries for a platform, kpp --run: exit $code`n$($output -join "`n")" }
      if ($case[1] -eq 1 -and ($code -eq 0 -or ($output -join "`n") -notmatch 'nosuchlibrary')) { Fail "an executable's system library for every platform: the link did not fail on nosuchlibrary: exit $code`n$($output -join "`n")" }
    }
    Set-Content 'build.kpp' "void build(Project& project)`n{`n  Executable& app = project.executable(`"app`", {`"src`"});`n  app.use(`"sys`");`n}"
    # `kpp --run` of a program for another platform: an error before the build (kpp --run's too), never a
    # build that then fails to start an ELF. No sysroot needed: nothing is built.
    if (Test-Path 'build\debug\app') { Remove-Item 'build\debug\app' }
    $output = (Kpp @('--no-server', '--target', 'freebsd', '--run')) -join "`n"
    if ($code -ne 2 -or $output -notmatch 'app debug is built for freebsd, which does not run on this machine' -or (Test-Path 'build\debug\app')) { Fail "kpp --target freebsd --run: exit $code`n$output" }
    # Cell::platform (2026-11-05, the game's Linux build, whose configure(cell) gives Windows its cmd
    # steps): the platform the cell is built for, the command line's --target over build.kpp's (a
    # target's argument), which configure(cell) sees and describe.txt keeps. A --target configure(cell)
    # adds itself comes too late for it: an error before the build, never Windows' steps in another's.
    $cellBuild = "void build(Project& project)`n{`n  Executable& app = project.executable(`"app`", {`"src`"});`n  app.use(`"sys`");`n  app.systemLibrary(`"version`");`n  TARGET`n}`n" +
                 "void configure(Cell& cell)`n{`n  std::String c = std::StringView(config::platformName(cell.platform));`n  cell.target.writeAfterBuildIfMissing(`"platform.txt`", c);`n  CONFIGURE`n}"
    foreach ($case in @(@('', '', @(), 'windows'), @('', '', @('--target', 'freebsd', '--run'), 'freebsd'),
                        @('app.argument("--target");  app.argument("linux");', '', @('--run'), 'linux'),
                        @('app.argument("--target");  app.argument("linux");', '', @('--target', 'windows'), 'windows'),
                        @('', 'cell.target.argument("--target");  cell.target.argument("freebsd");', @(), 'error'),
                        # (projectlib's names as kpp's: AArch64 Linux and macOS by name and by triple)
                        @('', '', @('--target', 'linux-arm64', '--run'), 'linux'), @('', '', @('--target', 'aarch64-linux-gnu', '--run'), 'linux'),
                        @('', '', @('--target', 'macos', '--run'), 'mac'), @('', '', @('--target', 'macos-x64', '--run'), 'mac'),
                        @('', '', @('--target', 'x86_64-apple-darwin20', '--run'), 'mac'), @('', '', @('--target', 'arm64-apple-macosx12.0', '--run'), 'mac')))
    {
      Set-Content 'build.kpp' $cellBuild.Replace('TARGET', $case[0]).Replace('CONFIGURE', $case[1])
      if (Test-Path 'platform.txt') { Remove-Item 'platform.txt' }
      $output = (Kpp (@('--no-server') + $case[2])) -join "`n"
      $described = @(Select-String '^platform ' 'build\kpp\describe.txt' | ForEach-Object { $_.Line }) -join ','
      $what = "cell.platform, build.kpp '$($case[0])$($case[1])', kpp $($case[2] -join ' '): exit $code, describe.txt $described`n$output"
      if ($case[3] -eq 'error')
      {
        if ($code -ne 1 -or $output -notmatch 'app \(debug\) is built for freebsd, but build.kpp''s configure\(cell\) saw cell.platform windows' -or (Test-Path 'platform.txt')) { Fail $what }
      }
      elseif ($described -ne "platform $($case[3]),platform $($case[3]),platform $($case[3])") { Fail $what } # (debug, release, coverage)
      elseif ($case[3] -eq 'windows' -and ($code -ne 0 -or (Get-Content 'platform.txt') -ne 'windows')) { Fail "$what`nplatform.txt: $(Get-Content 'platform.txt' -ErrorAction SilentlyContinue)" }
    }
    Remove-Item 'platform.txt' -ErrorAction SilentlyContinue
    Set-Content 'build.kpp' "void build(Project& project)`n{`n  Executable& app = project.executable(`"app`", {`"src`"});`n  app.use(`"sys`");`n}"
    # The other side of the platform: `kpp --target freebsd` links what a library keeps for FreeBSD and
    # leaves out what it keeps for Linux. bsd calls nothing of Windows; with
    # systemLibrary("nosuchlibrary", Platform::FreeBSD) the link fails on it, with Platform::Linux it
    # links. Needs FreeBSD's sysroot beside kpp (tools\sysroot\freebsd.ps1), skipped without it.
    if (-not (Test-Path (Join-Path (Split-Path $KppExe) 'sysroots\freebsd-x86_64\usr\lib\libc.a'))) { "skip project: a library's system library for freebsd (no sysroot beside kpp: tools\sysroot\freebsd.ps1)" }
    else
    {
      New-Item -ItemType Directory -Force 'libraries\bsd\src' | Out-Null
      Set-Content 'libraries\bsd\src\bsd.kpp' "int answer() { return 42; }"
      Set-Content 'src\main.kpp' "int main()`n{`n  std::println(bsd::answer());`n  return 0;`n}"
      Set-Content 'build.kpp' "void build(Project& project)`n{`n  Executable& app = project.executable(`"app`", {`"src`"});`n  app.use(`"bsd`");`n}"
      foreach ($platform in @('FreeBSD', 'Linux'))
      {
        Set-Content 'libraries\bsd\build.kpp' "void build(Project& project)`n{`n  Library& bsd = project.library(`"bsd`");`n  bsd.version = `"1.0.0`";`n  bsd.systemLibrary(`"nosuchlibrary`", Platform::$platform);`n}"
        if (Test-Path 'build\debug\app') { Remove-Item 'build\debug\app' }
        $output = (Kpp @('--no-server', '--target', 'freebsd')) -join "`n"
        if ($platform -eq 'FreeBSD' -and ($code -eq 0 -or $output -notmatch 'nosuchlibrary')) { Fail "a library's system library for FreeBSD, kpp --target freebsd: the link did not fail on nosuchlibrary: exit $code`n$output" }
        if ($platform -eq 'Linux' -and ($code -ne 0 -or $output -match 'nosuchlibrary' -or -not (Test-Path 'build\debug\app'))) { Fail "a library's system library for Linux, kpp --target freebsd: not left out: exit $code`n$output" }
      }
    }
    # A library's config:: constants declared in its source (design.md, "config:: defaults in source",
    # 2026-11-04) are its options: the default where nothing sets it, use().config's value, kpp
    # --config's; `kpp options` lists them with the declaration's file and line; a required one nothing
    # sets and a name option() declares too are errors.
    New-Item -ItemType Directory -Force 'libraries\deflate\src' | Out-Null
    Set-Content 'libraries\deflate\build.kpp' "void build(Project& project)`n{`n  Library& deflate = project.library(`"deflate`");`n  deflate.version = `"1.0.0`";`n}"
    Set-Content 'libraries\deflate\src\deflate.kpp' "// How hard it tries.`nconfig i32 level = 6;`nconfig bool checked;`nint levelOf() { return config::deflate::level; }"
    Set-Content 'src\main.kpp' "int main()`n{`n  std::println(deflate::levelOf(), `" `", config::deflate::checked);`n  return 0;`n}"
    $deflateApp = "void build(Project& project)`n{`n  Executable& app = project.executable(`"app`", {`"src`"});`n  USE`n}"
    Set-Content 'build.kpp' ($deflateApp -replace 'USE', 'app.use("deflate");')
    $output = (Kpp @('--no-server')) -join "`n"
    if ($code -eq 0 -or $output -notmatch 'needs its option checked \(bool') { Fail "a library's required config declaration nothing sets: exit $code`n$output" }
    Set-Content 'build.kpp' ($deflateApp -replace 'USE', 'app.use("deflate").config("checked", true);')
    $output = Kpp @('--no-server', '--run')
    if ($code -ne 0 -or $output[-1] -ne '6 true') { Fail "a library's config declarations, its default and use().config's value: exit $code`n$($output -join "`n")" }
    $output = Kpp @('--no-server', '--config', 'deflate::level=9', '--run')
    if ($code -ne 0 -or $output[-1] -ne '9 true') { Fail "a library's config declaration, kpp --config deflate::level=9: exit $code`n$($output -join "`n")" }
    # Its default edited (one byte, the file's size the same): kpp reads it again, not its cache of the
    # declarations (build\kpp\uses\deflate\config-deflate.txt, kept by each file's time and size).
    Set-Content 'libraries\deflate\src\deflate.kpp' "// How hard it tries.`nconfig i32 level = 7;`nconfig bool checked;`nint levelOf() { return config::deflate::level; }"
    $output = Kpp @('--no-server', '--run')
    if ($code -ne 0 -or $output[-1] -ne '7 true') { Fail "a library's config default edited, kpp --run: exit $code`n$($output -join "`n")" }
    Set-Content 'libraries\deflate\src\deflate.kpp' "// How hard it tries.`nconfig i32 level = 6;`nconfig bool checked;`nint levelOf() { return config::deflate::level; }"
    $output = (Kpp @('options')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'deflate::level = 6  i32, default 6; set by the default' -or $output -notmatch 'How hard it tries\. \(.*deflate\.kpp:2\)') { Fail "kpp options, a library's config declaration: exit $code`n$output" }
    Set-Content 'libraries\deflate\build.kpp' "void build(Project& project)`n{`n  Library& deflate = project.library(`"deflate`");`n  deflate.version = `"1.0.0`";`n  deflate.option(`"level`", 3, `"Its level`");`n}"
    $output = (Kpp @('--no-server')) -join "`n"
    if ($code -eq 0 -or $output -notmatch 'deflate\.kpp:2: error: config::deflate::level is declared here and by build\.kpp''s option') { Fail "a library's config declared in source and by option(): exit $code`n$output" }
    # A converted library's shape: root(".") (its own build.kpp is not one of its sources) and C
    # headers beside its kpp, which the cell's --ext .kpp leaves out of the library's roots too.
    New-Item -ItemType Directory -Force 'libraries\conv' | Out-Null
    Set-Content 'libraries\conv\build.kpp' "void build(Project& project)`n{`n  Library& conv = project.library(`"conv`");`n  conv.version = `"1.0.0`";`n  conv.root(`".`");`n}"
    Set-Content 'libraries\conv\conv.kpp' "int twice(int x) { return 2 * x; }"
    Set-Content 'libraries\conv\conv.h' "this is a C header, not kpp"
    Set-Content 'src\main.kpp' "int main()`n{`n  std::println(conv::twice(21));`n  return 0;`n}"
    $convApp = "void build(Project& project)`n{`n  Executable& app = project.executable(`"app`", {`"src`"});`n  app.use(`"conv`");`n  app.argument(`"--ext`");`n  app.argument(`".kpp`");`n}"
    Set-Content 'build.kpp' $convApp
    $output = Kpp @('--no-server', '--run')
    if ($code -ne 0 -or $output[-1] -ne '42') { Fail "a library rooted at its directory with C headers, --ext .kpp: exit $code`n$($output -join "`n")" }
    Set-Content 'build.kpp' ($convApp -replace '(?m)^  app\.argument.*\r?\n', '')
    $output = (Kpp @('--no-server')) -join "`n"
    if ($code -eq 0 -or $output -notmatch 'conv\.h') { Fail "without --ext .kpp, the library's C header is a source (an error in conv.h): exit $code`n$output" }
  }
  finally { Pop-Location }
}
# A configuration with a sanitizer (docs/build.md, "Sanitizers"): build.kpp's sanitize("address")
# on a configuration based on debug reaches kpp as --sanitize address. Its program reads
# config::sanitizeAddress (true there, false in debug), and a read after delete stops it with
# AddressSanitizer's report and exit code 1, where the debug build reads the freed value.
if (Run 'sanitize')
{
  $sanitize = Join-Path $work 'sanitize'
  New-Item -ItemType Directory -Force "$sanitize\src" | Out-Null
  Push-Location $sanitize
  try
  {
    Set-Content 'src\main.kpp' "int main(int argc, char** argv)`n{`n  std::println(`"asan `", config::sanitizeAddress);`n  int* block = new int[4];`n  block[1] = 7;`n  delete[] block;`n  return argc > 1 ? block[argc - 1] - 7 : 0;`n}"
    Set-Content 'build.kpp' "void build(Project& project)`n{`n  project.executable(`"app`", {`"src`"});`n  project.configuration(`"asan`", `"debug`").sanitize(`"address`");`n}"
    foreach ($case in @(@('debug', 'asan false'), @('asan', 'asan true')))
    {
      $output = Kpp @($case[0], '--no-server', '--run')
      if ($code -ne 0 -or $output[-1] -ne $case[1]) { Fail "kpp $($case[0]) --run printed '$($output[-1])', not '$($case[1])'`n$($output -join "`n")" }
    }
    $ErrorActionPreference = 'Continue'
    $report = & 'build\asan\app.exe' 'freed' 2>&1 | ForEach-Object { "$_" }
    $asanCode = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    if ($asanCode -ne 1 -or ($report -join "`n") -notmatch 'AddressSanitizer: heap-use-after-free') { Fail "build\asan\app.exe freed: exit $asanCode, no heap-use-after-free report`n$($report -join "`n")" }
    # The runtime's dynamic libraries (docs/build.md, "Sanitizers"): the ones the toolchain has as DLLs alone are beside
    # the executable (the bundled toolchain's three; Visual Studio's clang's one where it has no static runtime), and
    # beside the executable an after-build step links elsewhere, where it would not start without them. A build that
    # changes nothing copies none again: the next one goes through while each is open and denies writing.
    $toolchain = "$(& $KppExe --version | Where-Object { $_ -match '^toolchain: ' })"
    $expected = @()
    if ($toolchain -match '\(bundled') { $expected = 'libclang_rt.asan_dynamic-x86_64.dll', 'libc++.dll', 'libunwind.dll' }
    elseif ($toolchain -match '^toolchain: (.+)\\bin\\clang\.exe \(')
    {
      $runtimes = @(Get-ChildItem "$($Matches[1])\lib\clang\*\lib\windows" -Filter 'clang_rt.asan*' -ErrorAction SilentlyContinue | ForEach-Object { $_.Name })
      if ($runtimes -contains 'clang_rt.asan_dynamic-x86_64.dll' -and $runtimes -notcontains 'clang_rt.asan-x86_64.lib') { $expected = @('clang_rt.asan_dynamic-x86_64.dll') }
    }
    $missing = @($expected | Where-Object { -not (Test-Path "build\asan\$_") })
    if ($missing) { Fail "build\asan has no $($missing -join ', '), which app.exe imports (toolchain: $toolchain)" }
    $stray = @(Get-ChildItem 'build\debug' -Filter '*.dll' | ForEach-Object { $_.Name })
    if ($stray) { Fail "build\debug, a build without a sanitizer, has $($stray -join ', ')" }
    Set-Content 'build.kpp' "void build(Project& project)`n{`n  Executable& app = project.executable(`"app`", {`"src`"});`n  app.linkAfterBuild(`"{exe}`", `"bin/{configuration}/app.exe`");`n  project.configuration(`"asan`", `"debug`").sanitize(`"address`");`n}"
    $output = (Kpp @('debug', 'asan', '--no-server')) -join "`n"
    $missing = @($expected | Where-Object { -not (Test-Path "bin\asan\$_") })
    $stray = @(Get-ChildItem 'bin\debug' -Filter '*.dll' -ErrorAction SilentlyContinue | ForEach-Object { $_.Name })
    if ($code -ne 0 -or -not (Test-Path 'bin\asan\app.exe') -or $missing -or $stray)
    { Fail "the executable linked into bin\asan: exit $code, missing there [$($missing -join ', ')], in bin\debug [$($stray -join ', ')]`n$output" }
    $held = @(foreach ($name in $expected) { foreach ($directory in 'build\asan', 'bin\asan') { if (Test-Path "$directory\$name") { [IO.File]::Open((Resolve-Path "$directory\$name").Path, 'Open', 'Read', 'Read') } } })
    try
    {
      Add-Content 'src\main.kpp' '// built again'
      $output = (Kpp @('asan', '--no-server')) -join "`n"
      if ($code -ne 0) { Fail "a second asan build, the runtime's files in place and open: exit $code (it wrote one again?)`n$output" }
    }
    finally { foreach ($file in $held) { $file.Dispose() } }
  }
  finally { Pop-Location }
  # A program that brings its own checker (docs/build.md, "Sanitizers"): build.kpp's sanitizeCallbacks("__probe_") reaches
  # kpp as --sanitize-callbacks __probe_, and the program's loads and stores call its C library's functions in place of
  # AddressSanitizer's checks. A configuration based on that one which says sanitizeCallbacks("") has AddressSanitizer's
  # own checks again and calls none of them. Without sanitize("address"), and with a prefix that is no identifier, the
  # build is an error, never one whose checker is called by nothing.
  $callbacks = Join-Path $work 'sanitize-callbacks'
  New-Item -ItemType Directory -Force "$callbacks\src" | Out-Null
  Push-Location $callbacks
  try
  {
    Set-Content 'hooks.c' @'
#include <stddef.h>
#include <string.h>
static unsigned long long loads, stores;
unsigned long long probe_loads(void) { return loads; }
unsigned long long probe_stores(void) { return stores; }
void __probe_load1(void* p) { (void)p; ++loads; }
void __probe_load2(void* p) { (void)p; ++loads; }
void __probe_load4(void* p) { (void)p; ++loads; }
void __probe_load8(void* p) { (void)p; ++loads; }
void __probe_load16(void* p) { (void)p; ++loads; }
void __probe_store1(void* p) { (void)p; ++stores; }
void __probe_store2(void* p) { (void)p; ++stores; }
void __probe_store4(void* p) { (void)p; ++stores; }
void __probe_store8(void* p) { (void)p; ++stores; }
void __probe_store16(void* p) { (void)p; ++stores; }
void __probe_loadN(void* p, size_t n) { (void)p; (void)n; ++loads; }
void __probe_storeN(void* p, size_t n) { (void)p; (void)n; ++stores; }
void* __probe_memcpy(void* to, const void* from, size_t n) { ++loads; ++stores; return memcpy(to, from, n); }
void* __probe_memmove(void* to, const void* from, size_t n) { ++loads; ++stores; return memmove(to, from, n); }
void* __probe_memset(void* to, int value, size_t n) { ++stores; return memset(to, value, n); }
'@
    Set-Content 'src\main.kpp' @'
extern "C" u64 probe_loads();
extern "C" u64 probe_stores();

i32 main()
{
  std::Vector<i32> values;
  for (i32 i = 0; i < 100; ++i)
    values.push_back(i);
  i32 sum = 0;
  for (i32 value : values)
    sum += value;
  std::println("sum ", sum, ", loads ", probe_loads() > 0, ", stores ", probe_stores() > 0);
  return 0;
}
'@
    $describe = { param([string]$lines) "void build(Project& project)`n{`n  CLibrary& hooks = project.cLibrary(`"hooks`");`n  hooks.source(`"hooks.c`");`n  Executable& probe = project.executable(`"probe`", {`"src`"});`n  probe.link(`"hooks`");`n$lines}" }
    Set-Content 'build.kpp' (& $describe "  Configuration& callbacks = project.configuration(`"callbacks`", `"debug`");`n  callbacks.sanitize(`"address`");`n  callbacks.sanitizeCallbacks(`"__probe_`");`n  project.configuration(`"callbacks-release`", `"callbacks`").optimize = true;`n  project.configuration(`"checked`", `"callbacks`").sanitizeCallbacks(`"`");`n")
    foreach ($case in @(@('callbacks', 'sum 4950, loads true, stores true'), @('callbacks-release', 'sum 4950, loads true, stores true'), @('checked', 'sum 4950, loads false, stores false')))
    {
      $output = Kpp @($case[0], '--no-server', '--run')
      if ($code -ne 0 -or $output[-1] -ne $case[1]) { Fail "sanitizeCallbacks: kpp $($case[0]) --run printed '$($output[-1])', not '$($case[1])'`n$($output -join "`n")" }
    }
    Set-Content 'build.kpp' (& $describe "  project.configuration(`"callbacks`", `"debug`").sanitizeCallbacks(`"__probe_`");`n")
    $output = (Kpp @('callbacks', '--no-server')) -join "`n"
    if ($code -eq 0 -or $output -notmatch '--sanitize-callbacks __probe_: .* without --sanitize address') { Fail "sanitizeCallbacks without sanitize(`"address`"): exit $code`n$output" }
    Set-Content 'build.kpp' (& $describe "  Configuration& callbacks = project.configuration(`"callbacks`", `"debug`");`n  callbacks.sanitize(`"address`");`n  callbacks.sanitizeCallbacks(`"-fplugin=x`");`n")
    $output = (Kpp @('callbacks', '--no-server')) -join "`n"
    if ($code -eq 0 -or $output -notmatch 'callbacks: sanitizeCallbacks\("-fplugin=x"\): the prefix of the functions'' names is an identifier') { Fail "sanitizeCallbacks(`"-fplugin=x`"): exit $code`n$output" }
  }
  finally { Pop-Location }
}

# How long a compile server stays (docs/build.md, "How long a compile server stays"): a project's build leaves its
# cell's server running; the next, with --server-idle 0, is that server's (the option is no part of its key), which
# then exits, its log saying why; --no-server starts none. --server-idle's value is checked, and so is build.kpp.user's
# serverIdleMinutes; the IDE files made with --server-idle build with it.
if (Run 'serveridle')
{
  $idle = Join-Path $work 'serveridle'
  New-Item -ItemType Directory -Force "$idle\src" | Out-Null
  Push-Location $idle
  try
  {
    Set-Content 'build.kpp' "void build(Project& project)`n{`n  project.executable(`"app`", {`"src`"});`n}"
    Set-Content 'src\main.kpp' "int main() { std::println(`"idle`"); return 0; }"
    $serverDirectory = Join-Path ([IO.Path]::GetTempPath()) 'kpp-server'
    # The keys of the project's cells' servers that run (as usersettings' Cells).
    function IdleServers()
    {
      $running = @{}
      foreach ($process in @(Get-Process))
      {
        $path = $process.Path
        if ($path -and (Split-Path -Leaf $path) -match '^kpp-server-([0-9a-f]{16})\.exe$') { $running[$Matches[1]] = $true }
      }
      $keys = @()
      foreach ($record in @(Get-ChildItem (Join-Path $serverDirectory '*.args') -ErrorAction SilentlyContinue))
      {
        if (-not $running.ContainsKey($record.BaseName)) { continue }
        try { $parts = [IO.File]::ReadAllText($record.FullName) -split "`0" } catch { continue }
        $at = [array]::IndexOf($parts, '--exe')
        if ($at -ge 0 -and $parts[$at + 1].StartsWith("$idle\build\", [StringComparison]::OrdinalIgnoreCase)) { $keys += $record.BaseName }
      }
      return $keys
    }
    $output = (Kpp @('debug')) -join "`n"
    $first = @(IdleServers)
    if ($code -ne 0 -or $first.Count -ne 1) { Fail "kpp debug: exit $code, $($first.Count) servers of its cell running, 1 expected`n$output" }
    if ((Get-Content 'build.kpp.user' -Raw) -notmatch '(?m)^serverIdleMinutes = 60\r?$') { Fail "build.kpp.user, as kpp wrote it, has no serverIdleMinutes = 60:`n$(Get-Content 'build.kpp.user' -Raw)" }
    Start-Sleep -Seconds 3 # (a check of the server's: an hour's idle keeps it)
    if (@(IdleServers).Count -ne 1) { Fail 'the server of kpp debug went within 3 s, with an hour to stay' }
    $output = (Kpp @('debug', '--server-idle', '0')) -join "`n"
    if ($code -ne 0) { Fail "kpp debug --server-idle 0: exit $code`n$output" }
    $deadline = (Get-Date).AddSeconds(30)
    while (@(IdleServers).Count -ne 0 -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 500 }
    $log = @(Get-Content (Join-Path $serverDirectory "$($first[0]).log") -ErrorAction SilentlyContinue)
    if (@(IdleServers).Count -ne 0 -or "$($log[-1])" -notmatch 'idle for 0 minutes: exiting$' -or -not ($log -match 'build 2: '))
    { Fail "kpp debug --server-idle 0: the first build's server did not build it and exit ($(@(IdleServers).Count) running); its log's end:`n$(($log | Select-Object -Last 4) -join "`n")" }
    $output = (Kpp @('debug', '--no-server')) -join "`n"
    if ($code -ne 0 -or @(IdleServers).Count -ne 0) { Fail "kpp debug --no-server: exit $code, $(@(IdleServers).Count) servers running afterwards`n$output" }
    $output = (Kpp @('debug', '--no-server', '--server-idle', 'soon')) -join "`n"
    if ($code -eq 0 -or $output -notmatch [regex]::Escape('--server-idle soon: the minutes a compile server stays without a build, a whole number from 0 to 10080')) { Fail "--server-idle soon: exit $code`n$output" }
    $output = (Kpp @('--no-server', '--generate-visual-studio-files', '--server-idle', '5')) -join "`n"
    $project = Get-Content 'build\visual-studio\app.vcxproj' -Raw -ErrorAction SilentlyContinue
    if ($code -ne 0 -or $project -notmatch '<NMakeBuildCommandLine>[^<]*app debug --msvc-diagnostics --server-idle 5</NMakeBuildCommandLine>' -or
        $project -notmatch '<NMakeReBuildCommandLine>[^<]*app release --msvc-diagnostics --server-idle 5 --rebuild</NMakeReBuildCommandLine>')
    { Fail "kpp --generate-visual-studio-files --server-idle 5: exit $code, its builds do not pass it on`n$output" }
    Set-Content 'build.kpp.user' 'serverIdleMinutes = 0'
    $output = (Kpp @('debug', '--no-server')) -join "`n"
    if ($code -ne 1 -or $output -notmatch [regex]::Escape("$idle\build.kpp.user:1: error: serverIdleMinutes is a whole number from 1 to 10080, not ``0``")) { Fail "serverIdleMinutes = 0: exit $code`n$output" }
    Remove-Item 'build.kpp.user'
    Kpp @('--stop-server') | Out-Null
  }
  finally { Pop-Location }
}

# --emit-asm (docs/build.md, "The assembly of a build"): a cell's assembly in one file beside its build, the debug
# build's from its modules, the release build's from its link's optimization across them; the path as the command
# line means it, no piece left beside the executable, and none of it in a build without the option. Errors: more
# cells than one, a build that writes no executable.
if (Run 'emitasm')
{
  $asm = Join-Path $work 'emitasm'
  New-Item -ItemType Directory -Force "$asm\src" | Out-Null
  Push-Location $asm
  try
  {
    Set-Content 'build.kpp' "void build(Project& project)`n{`n  project.executable(`"app`", {`"src`"});`n}"
    Set-Content 'src\main.kpp' "int emitAsmMarker(int count)`n{`n  int sum = 0;`n  for (int i = 0; i < count; ++i)`n    sum += i * count;`n  return sum;`n}`n`nint main(int argc, char** argv)`n{`n  std::println(emitAsmMarker(argc));`n  return 0;`n}"
    $output = (Kpp @('debug')) -join "`n"
    $pieces = @(Get-ChildItem 'build\debug' | Where-Object { $_.Name -match 'emit-asm' })
    if ($code -ne 0 -or $pieces) { Fail "kpp debug, without --emit-asm: exit $code, [$($pieces -join ', ')] beside the executable`n$output" }
    Kpp @('--stop-server') | Out-Null
    foreach ($configuration in 'debug', 'release')
    {
      $file = "out\$configuration.s"
      $output = (Kpp @('app', $configuration, '--emit-asm', $file)) -join "`n"
      $text = if (Test-Path $file) { Get-Content $file -Raw } else { '' }
      $pieces = @(Get-ChildItem "build\$configuration" | Where-Object { $_.Name -match 'emit-asm' })
      # (the debug build has the function as written; the release build's link may have put it into main)
      $names = if ($configuration -eq 'debug') { 'emitAsmMarker', '(?m)^w?main:' } else { , '(?m)^w?main:' }
      $lacking = @($names | Where-Object { $text -notmatch $_ })
      if ($code -ne 0 -or $lacking -or $text -notmatch '(?m)^\s+ret' -or $text -notmatch '(?m)^# app\.exe\.emit-asm\.s' -or $pieces -or
          -not (Test-Path "build\$configuration\app.exe") -or $output -notmatch [regex]::Escape("kpp: wrote $asm\$file, the assembly of"))
      { Fail "kpp app $configuration --emit-asm ${file}: exit $code, $($text.Length) characters, without [$($lacking -join ', ')], left beside the executable [$($pieces -join ', ')]`n$output" }
      $ErrorActionPreference = 'Continue'
      $printed = "$(& "build\$configuration\app.exe")"
      $ErrorActionPreference = 'Stop'
      if ($printed -ne '0') { Fail "build\$configuration\app.exe, built with --emit-asm, printed '$printed', not 0" }
    }
    $output = (Kpp @('debug', 'release', '--emit-asm', 'out\both.s')) -join "`n"
    if ($code -ne 2 -or $output -notmatch 'error: --emit-asm writes one program''s assembly: name one target and one configuration; this names 2 cells' -or (Test-Path 'out\both.s'))
    { Fail "kpp debug release --emit-asm: exit $code`n$output" }
    $output = (Kpp @('--emit-asm', 'out\none.s', 'src\main.kpp')) -join "`n"
    if ($code -ne 2 -or $output -notmatch [regex]::Escape("--emit-asm writes the assembly of an executable's code: it goes with --exe") -or (Test-Path 'out\none.s'))
    { Fail "kpp --emit-asm FILE src\main.kpp, a build without --exe: exit $code`n$output" }
  }
  finally { Pop-Location }
}
# Targets x configurations (docs/build.md, its section on them): two targets in debug, release
# and fastdebug (debug's constants, optimized: no incremental link's .ilk), config constants set for
# the project, a configuration, a target and one cell (configure), the command line's --config over
# them all, `kpp TARGET CONFIGURATION` in either order, the Visual Studio solution's configurations,
# a cell that does not exist (Cell::unavailable: named, an error with its reason; in a build of every
# target, left out with a notice; no such configuration in its Visual Studio project), and three
# errors: a base that is not declared, a target named as a configuration, an unknown name.
if (Run 'matrix')
{
  $matrix = Join-Path $work 'matrix'
  New-Item -ItemType Directory -Force "$matrix\src", "$matrix\tests", "$matrix\notes" | Out-Null
  Push-Location $matrix
  try
  {
    Set-Content 'src\main.kpp' "int main()`n{`n  std::println(`"main `", config::debug, `" `", config::level, `" `", config::steam);`n  return 0;`n}"
    Set-Content 'tests\tests.kpp' "int main()`n{`n  std::println(`"tests `", config::level, `" `", config::unit);`n  return 0;`n}"
    $matrixBuild = @'
void build(Project& project)
{
  project.config("level", 1);
  project.config("steam", false);
  project.solutionFile("notes/changelog.txt");
  project.solutionFile("notes/*/locale/core.cfg"); // patterns: * and ? in a name, ** any directories
  project.solutionFile("notes/**/*.lua");
  Configuration& release = project.configuration("release");
  release.config("level", 2);
  Configuration& fast = project.configuration("fastdebug", "debug");
  fast.optimize = true;
  fast.config("level", 3);
  project.executable("main", {"src"});
  Executable& tests = project.executable("checks", {"src", "tests"});
  tests.exclude("src/main.kpp");
  tests.config("unit", true);
  tests.config("level", 4); // the target's, over the configuration's
  // Run and the debugger start a copy in a directory per configuration: {configuration} in debug().
  tests.linkAfterBuild("{exe}", "copies/{configuration}/checks.exe");
  tests.debug("copies/{configuration}/checks.exe", "", "copies/{configuration}");
}
void configure(Cell& cell)
{
  if (cell.configuration.name == "release" && cell.target.name == "main")
    cell.config("steam", true);
  // (as Factorio's tests in final: a cell that does not exist)
  if (cell.configuration.name == "fastdebug" && cell.target.name == "checks")
    cell.unavailable("checks is built in debug and release only");
  // Factorio's layout, a name per configuration that is not the configuration's own (bin\Releasex64):
  // made here, for the build step and the debugger alike.
  if (cell.target.name == "main")
  {
    std::String name = std::String(cell.configuration.name == "debug" ? "Debug" : cell.configuration.name == "release" ? "Release" : "FastDebug") + "x64";
    cell.target.linkAfterBuild("{exe}", "bin/" + name + "/main.exe");
    cell.target.debug("bin/" + name + "/main.exe");
  }
}
'@
    Set-Content 'build.kpp' $matrixBuild
    Set-Content 'notes\changelog.txt' 'Version: 0.1.0'
    New-Item -ItemType Directory -Force 'notes\base\locale', 'notes\base\prototypes\entity', 'notes\core\locale' | Out-Null
    foreach ($file in 'notes\base\locale\core.cfg', 'notes\base\locale\other.cfg', 'notes\core\locale\core.cfg', 'notes\base\data.lua',
        'notes\base\prototypes\entity\entities.lua', 'notes\core\data.lua', 'notes\data.lua', 'notes\base\data.txt') { Set-Content $file 'x' }
    foreach ($case in @(
        @(@('main'), 'main true 1 false'),
        @(@('main', 'release'), 'main false 2 true'),
        @(@('fastdebug', 'main'), 'main true 3 false'),
        @(@('checks', 'release'), 'tests 4 true'),
        @(@('main', 'release', '--config', 'level=9'), 'main false 9 true')))
    {
      $output = Kpp ($case[0] + @('--no-server', '--run'))
      if ($code -ne 0 -or $output[-1] -ne $case[1]) { Fail "kpp $($case[0] -join ' ') --run printed '$($output[-1])', not '$($case[1])'`n$($output -join "`n")" }
    }
    if (-not (Test-Path 'build\debug\main.ilk') -or (Test-Path 'build\fastdebug\main.ilk')) { Fail 'fastdebug is not optimized: debug has main.ilk, fastdebug must not' }
    $output = (Kpp @('checks', 'fastdebug', '--no-server')) -join "`n"
    if ($code -ne 2 -or $output -notmatch 'error: checks has no fastdebug configuration: checks is built in debug and release only') { Fail "kpp checks fastdebug, a cell that does not exist: exit $code`n$output" }
    $output = (Kpp @('fastdebug', '--no-server')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'kpp: checks \(fastdebug\) left out: checks is built in debug and release only' -or (Test-Path 'build\fastdebug\checks.exe')) { Fail "kpp fastdebug, every target: exit $code`n$output" }
    $output = Kpp @('--no-server', '--generate-visual-studio-files')
    $solution = Get-Content 'build\visual-studio\matrix.sln' -Raw
    $project = Get-Content 'build\visual-studio\main.vcxproj' -Raw
    if ($code -ne 0 -or $solution -notmatch 'Fastdebug\|x64 = Fastdebug\|x64' -or $project -notmatch 'main fastdebug --msvc-diagnostics') { Fail "the solution's configurations`n$($output -join "`n")" }
    if ((Get-Content 'build\visual-studio\checks.vcxproj' -Raw) -match 'checks fastdebug') { Fail 'checks.vcxproj has a fastdebug configuration, which build.kpp says does not exist' }
    # build.kpp's solutionFile(): the solution's folder Solution Items lists it by its absolute path; one
    # that is not there is an error.
    $matrixRoot = (Resolve-Path $matrix).Path
    # Solution Items lists build.kpp itself, and holds a folder per directory below the project's (notes, its
    # base, ...), nested by NestedProjects, each listing its files by their absolute paths: a pattern's sorted,
    # every file once.
    $folders = @{}
    function SolutionFolder([string]$key, [string]$name, [string[]]$files)
    {
      $items = ($files | ForEach-Object { $path = [regex]::Escape((Join-Path $matrixRoot $_)); "\s*$path = $path" }) -join ''
      $match = [regex]::Match($solution, "= `"$name`", `"$name`", `"\{([0-9A-F-]+)\}`"\s*ProjectSection\(SolutionItems\) = preProject$items\s*EndProjectSection")
      if ($match.Success) { $folders[$key] = $match.Groups[1].Value }
      else { Fail "the solution has no folder $name with $($files -join ', ')`n$solution" }
    }
    SolutionFolder 'root' 'Solution Items' @('build.kpp')
    SolutionFolder 'notes' 'notes' @('notes\changelog.txt', 'notes\data.lua')
    SolutionFolder 'base' 'base' @('notes\base\data.lua')
    SolutionFolder 'baseLocale' 'locale' @('notes\base\locale\core.cfg')
    SolutionFolder 'entity' 'entity' @('notes\base\prototypes\entity\entities.lua')
    SolutionFolder 'core' 'core' @('notes\core\data.lua')
    if ($solution -match "= `"prototypes`", `"prototypes`", `"\{([0-9A-F-]+)\}`"\s*EndProject") { $folders['prototypes'] = $Matches[1] }
    else { Fail "the solution has no empty folder prototypes`n$solution" }
    foreach ($pair in @(@('notes', 'root'), @('base', 'notes'), @('baseLocale', 'base'), @('prototypes', 'base'), @('entity', 'prototypes'), @('core', 'notes')))
    {
      $child = $folders[$pair[0]]
      $parent = $folders[$pair[1]]
      if ($child -and $parent -and $solution -notmatch "(?s)GlobalSection\(NestedProjects\) = preSolution.*\{$child\} = \{$parent\}") { Fail "the solution does not nest $($pair[0]) in $($pair[1])`n$solution" }
    }
    if ($solution -match 'other\.cfg|data\.txt') { Fail "the solution lists a file no pattern names`n$solution" }
    Set-Content 'build.kpp' ($matrixBuild -replace 'notes/changelog\.txt', 'notes/missing.txt')
    $output = (Kpp @('--no-server', '--generate-visual-studio-files')) -join "`n"
    if ($code -eq 0 -or $output -notmatch 'error: build\.kpp''s solutionFile\("notes/missing\.txt"\): .*missing\.txt is no file') { Fail "a solutionFile() that is not there: exit $code`n$output" }
    Set-Content 'build.kpp' ($matrixBuild -replace 'notes/\*\*/\*\.lua', 'notes/**/*.none')
    $output = (Kpp @('--no-server', '--generate-visual-studio-files')) -join "`n"
    if ($code -eq 0 -or $output -notmatch 'error: build\.kpp''s solutionFile\("notes/\*\*/\*\.none"\): no file matches ') { Fail "a solutionFile() pattern no file matches: exit $code`n$output" }
    Set-Content 'build.kpp' $matrixBuild
    # Each configuration's debugger starts its own copy: configure(Cell&)'s name, debug()'s {configuration}.
    foreach ($copy in 'bin\Debugx64\main.exe', 'bin\Releasex64\main.exe', 'bin\FastDebugx64\main.exe', 'copies\release\checks.exe')
    {
      if (-not (Test-Path $copy)) { Fail "no ${copy}: the after-build step did not copy it" }
    }
    $matrixPath = (Resolve-Path $matrix).Path
    # Visual Studio's Rebuild and Clean of each configuration: kpp's --rebuild and --clean of the cell
    # (a Rebuild that only built kept every object and the compile server's build, kovarex 2026-11-08).
    foreach ($configuration in 'Debug', 'Release', 'Fastdebug')
    {
      $group = [regex]::Match($project, "(?s)<PropertyGroup Condition=`"'\`$\(Configuration\)' == '$configuration'`">.*?</PropertyGroup>").Value
      $cell = "main $($configuration.ToLower()) --msvc-diagnostics"
      foreach ($line in @("<NMakeBuildCommandLine>[^<]*$cell</NMakeBuildCommandLine>", "<NMakeReBuildCommandLine>[^<]*$cell --rebuild</NMakeReBuildCommandLine>",
                          "<NMakeCleanCommandLine>[^<]*$cell --clean</NMakeCleanCommandLine>"))
      {
        if ($group -notmatch $line) { Fail "main.vcxproj $configuration has no $line`n$group" }
      }
    }
    # --rebuild compiles every module again (a build after a build compiled none), --clean leaves the
    # cell's kpp state gone and the other cells' as they were.
    $unchanged = { param($text) $m = [regex]::Match($text, '(\d+) modules on \d+ threads?, (\d+) unchanged'); if ($m.Success) { @([int]$m.Groups[1].Value, [int]$m.Groups[2].Value) } else { $null } }
    $output = (Kpp @('main', '--no-server', '--verbose')) -join "`n"
    $counts = & $unchanged $output
    if ($code -ne 0 -or -not $counts -or $counts[1] -ne $counts[0]) { Fail "a build after a build compiled modules: exit $code`n$output" }
    $output = (Kpp @('main', '--no-server', '--verbose', '--rebuild')) -join "`n"
    $counts = & $unchanged $output
    if ($code -ne 0 -or $output -notmatch 'kpp: cleaned main \(debug\): [1-9]\d* files removed' -or -not $counts -or $counts[1] -ne 0) { Fail "kpp main --rebuild did not compile every module: exit $code`n$output" }
    $output = (Kpp @('main', '--no-server', '--clean')) -join "`n"
    $left = @(Get-ChildItem 'build\debug' -File | Where-Object { $_.Name -like 'main.*' })
    if ($code -ne 0 -or $output -notmatch 'kpp: cleaned main \(debug\): [1-9]\d* files removed' -or $left.Count -ne 0) { Fail "kpp main --clean left $($left.Name -join ', '): exit $code`n$output" }
    if (-not (Test-Path 'build\release\main.exe') -or -not (Test-Path 'build\release\checks.exe')) { Fail 'kpp main --clean removed another cell''s executable' }
    # --check: kpp's check alone, a success that writes no executable (`kpp factorio --check` failed after
    # 0 errors with "factorio.exe was not written", 2026-11-08); with the compile server, as a plain build.
    $output = (Kpp @('main', '--check')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'kpp: checked main \(debug, ' -or (Test-Path 'build\debug\main.exe')) { Fail "kpp main --check: exit $code`n$output" }
    foreach ($expected in @(
        @('main.vcxproj', 'Release', "<LocalDebuggerCommand>$([regex]::Escape("$matrixPath\bin\Releasex64\main.exe"))</LocalDebuggerCommand>"),
        @('main.vcxproj', 'Fastdebug', "<LocalDebuggerCommand>$([regex]::Escape("$matrixPath\bin\FastDebugx64\main.exe"))</LocalDebuggerCommand>"),
        @('checks.vcxproj', 'Release', "<LocalDebuggerCommand>$([regex]::Escape("$matrixPath\copies\release\checks.exe"))</LocalDebuggerCommand>\s*<LocalDebuggerCommandArguments></LocalDebuggerCommandArguments>\s*<LocalDebuggerWorkingDirectory>$([regex]::Escape("$matrixPath\copies\release"))</LocalDebuggerWorkingDirectory>")))
    {
      $text = Get-Content "build\visual-studio\$($expected[0])" -Raw
      $group = [regex]::Match($text, "(?s)<PropertyGroup Condition=`"'\`$\(Configuration\)' == '$($expected[1])'`">.*?</PropertyGroup>").Value
      if ($group -notmatch $expected[2]) { Fail "$($expected[0]) $($expected[1]) does not debug $($expected[2])`n$group" }
    }
    foreach ($case in @(
        @("void build(Project& project)`n{`n  project.configuration(`"asan`", `"nosuch`");`n}", 'the configuration asan is based on nosuch, which build\.kpp does not declare'),
        @("void build(Project& project)`n{`n  project.executable(`"release`", {`"src`"});`n}", 'release is a target and a configuration')))
    {
      Set-Content 'build.kpp' $case[0]
      $output = (Kpp @('--no-server')) -join "`n"
      if ($code -eq 0 -or $output -notmatch $case[1]) { Fail "a build.kpp error, '$($case[1])': exit $code`n$output" }
    }
    Set-Content 'build.kpp' $matrixBuild
    $output = (Kpp @('nosuch', '--no-server')) -join "`n"
    if ($code -eq 0 -or $output -notmatch 'describes no target or configuration nosuch \(its configurations: debug coverage release fastdebug\)') { Fail "an unknown name: exit $code`n$output" }

    # In a project's directory, --version and --help print and build nothing, and an option kpp does
    # not have is an error, never passed on or ignored (kovarex's `kpp --version` built the project).
    cmd /c rd /s /q build
    $output = (Kpp @('--version')) -join "`n"
    if ($code -ne 0 -or $output -notmatch '^kpp \d+\.\d+\.\d+(\+dirty)?, commit [0-9a-f]{40}\r?\n' -or $output -notmatch "(?m)^compiler: $([regex]::Escape($KppExe))$" -or
        $output -notmatch '(?m)^toolchain: ' -or $output -notmatch '(?m)^stdlib: .*stdlib$' -or $output -notmatch '(?m)^allocator: rpmalloc \d') { Fail "kpp --version in a project: exit $code`n$output" }
    $output = (Kpp @('--help')) -join "`n"
    if ($code -ne 0 -or $output -notmatch '^usage: kpp' -or $output -notmatch '--version') { Fail "kpp --help in a project: exit $code`n$output" }
    foreach ($case in @(
        @(@('--frobnicate'), 'error: unknown option --frobnicate'),
        @(@('main', '--no-server', '--versoin'), 'error: unknown option --versoin'),
        @(@('--release', '--version'), 'error: --version takes no other arguments'),
        @(@('main', '--exe'), 'error: --exe needs a value'),
        @(@('--library-root', 'x'), 'error: --library-root needs two values'),
        @(@('--set'), 'error: --set needs NAME=VALUE')))
    {
      $output = (Kpp $case[0]) -join "`n"
      if ($code -ne 2 -or $output -notmatch [regex]::Escape($case[1])) { Fail "kpp $($case[0] -join ' '): exit $code, not 2 with '$($case[1])'`n$output" }
    }
    if (Test-Path 'build') { Fail 'kpp --version, --help or an option error built the project' }
    # kpp's options with their values go on to the cells' builds: --toolchain's value is no target name.
    $output = (Kpp @('main', '--no-server', '--toolchain', 'nosuch')) -join "`n"
    if ($code -eq 0 -or $output -notmatch [regex]::Escape("--toolchain takes bundled, msvc, xcode or a list of them in the order preferred (msvc,bundled), not 'nosuch'")) { Fail "kpp main --toolchain nosuch: exit $code`n$output" }
  }
  finally { Pop-Location }
}

# Outside a project: an unknown option of kpp is the same error. A copy of kpp elsewhere (an
# installation) prints the version and commit it was built from.
if (Run 'outside')
{
  $output = (Kpp @('--frobnicate', $work)) -join "`n"
  if ($code -ne 2 -or $output -notmatch 'error: unknown option --frobnicate') { Fail "kpp --frobnicate: exit $code`n$output" }
  $installation = Join-Path $work 'installation'
  New-Item -ItemType Directory -Force $installation | Out-Null
  Copy-Item $KppExe "$installation\kpp.exe"
  $built = (& $KppExe --version | Select-Object -First 1)
  # No toolchain of its own and no Visual Studio (KPP_VSWHERE naming a vswhere that is not there):
  # --version still prints, and says what is missing.
  $saved = $env:KPP_CLANG, $env:KPP_VSWHERE
  $env:KPP_CLANG = $null
  $env:KPP_VSWHERE = Join-Path $installation 'no-vswhere.exe'
  $ErrorActionPreference = 'Continue'
  $output = (& "$installation\kpp.exe" --version 2>&1 | ForEach-Object { "$_" }) -join "`n"
  $ErrorActionPreference = 'Stop'
  $env:KPP_CLANG, $env:KPP_VSWHERE = $saved
  if (-not $output.StartsWith("$built`n") -or $output -notmatch '(?m)^stdlib: .*\(missing\)$' -or
      $output -notmatch '(?m)^toolchain: none: this kpp has no toolchain of its own' -or $output -notmatch '(?m)^libraries: .*\(none\)$') { Fail "an installation's kpp --version:`n$output" }
  # kpp new's arguments: --help prints its usage, any other option and a second directory are errors, and none of
  # them makes a project (`kpp new --help` made one named --help).
  $new = Join-Path $work 'new-arguments'
  New-Item -ItemType Directory -Force $new | Out-Null
  Push-Location $new
  try
  {
    $output = (Kpp @('new', '--help')) -join "`n"
    if ($code -ne 0 -or -not $output.StartsWith('usage: kpp new [DIRECTORY]')) { Fail "kpp new --help: exit $code`n$output" }
    $output = (Kpp @('new', '--frobnicate')) -join "`n"
    if ($code -ne 2 -or $output -notmatch 'error: kpp new has no option --frobnicate') { Fail "kpp new --frobnicate: exit $code`n$output" }
    $output = (Kpp @('new', 'one', 'two')) -join "`n"
    if ($code -ne 2 -or $output -notmatch 'error: kpp new takes one directory, and two is a second') { Fail "kpp new one two: exit $code`n$output" }
    $made = @(Get-ChildItem -Force | ForEach-Object { $_.Name })
    if ($made) { Fail "kpp new --help, --frobnicate and one two wrote [$($made -join ', ')]" }
    Kpp @('new', 'made') | Out-Null
    if ($code -ne 0 -or -not (Test-Path 'made\build.kpp') -or -not (Test-Path 'made\src\main.kpp')) { Fail "kpp new made: exit $code, no project in made\" }
  }
  finally { Pop-Location }
  # kpp docs (docs/build.md, "Installing"): the documentation beside the compiler (the repository's, for a build of kpp):
  # its pages, one page, a heading's section with its subsections, a paragraph's that begins in bold, and the errors.
  $output = (Kpp @('docs')) -join "`n"
  if ($code -ne 0 -or $output -notmatch '(?m)^build\s+Building kpp programs$' -or $output -notmatch '(?m)^stdlib/vector\s+Vector') { Fail "kpp docs: exit $code`n$output" }
  $output = (Kpp @('docs', 'stdlib/vector')) -join "`n"
  if ($code -ne 0 -or $output -ne ((Get-Content "$PSScriptRoot\..\..\docs\stdlib\vector.md") -join "`n")) { Fail "kpp docs stdlib/vector did not print docs\stdlib\vector.md: exit $code" }
  $output = (Kpp @('docs', 'build', 'Installing')) -join "`n"
  if ($code -ne 0 -or -not $output.StartsWith('## Installing') -or $output -notmatch '(?m)^### The toolchain' -or $output -match '(?m)^## Versions$') { Fail "kpp docs build Installing: exit $code`n$($output.Substring(0, [Math]::Min(400, $output.Length)))" }
  $output = (Kpp @('docs', 'build', 'compile', 'server', 'stays')) -join "`n"
  if ($code -ne 0 -or -not $output.StartsWith('**How long a compile server stays.**') -or $output -match 'The assembly of a build\.\*\*') { Fail "kpp docs build compile server stays: exit $code`n$output" }
  $output = (Kpp @('docs', 'nosuchpage')) -join "`n"
  if ($code -ne 2 -or $output -notmatch "error: kpp's documentation has no page nosuchpage; its pages: build ") { Fail "kpp docs nosuchpage: exit $code`n$output" }
  $output = (Kpp @('docs', 'build', 'nosuchsection')) -join "`n"
  if ($code -ne 1 -or $output -notmatch 'error: no section of build is headed with nosuchsection; its headings:' -or $output -notmatch '(?m)^  ## Installing$') { Fail "kpp docs build nosuchsection: exit $code`n$output" }
}

# `kpp --run` in a project: a path ending in .kpp right after --run, with no target or configuration
# named before it, is a one-file program, run as outside a project (it ran the project with the file
# as an argument: the same command, another program, 2026-11-06), and one that is not there is an
# error. Every other argument goes to the project's program: a file or directory of another kind, a
# .kpp after the first argument, and any .kpp once a name has chosen the cell. `kpp release` is the project's
# release build where a directory release stands there too (it built that directory, 2026-12-24), and .\release the directory.
if (Run 'runfile')
{
  $project = Join-Path $work 'runfile'
  New-Item -ItemType Directory -Force "$project\src", "$project\sub", "$project\data", "$project\release" | Out-Null
  Push-Location $project
  try
  {
    $body = '(int argc, char** argv) { std::print("NAME"); for (int i = 1; i < argc; ++i) std::print(" ", std::StringView(argv[i])); std::println(); return CODE; }'
    Set-Content 'build.kpp' "void build(Project& project)`n{`n  project.executable(`"app`", {`"src`"});`n}"
    Set-Content 'src\main.kpp' ('int main' + $body.Replace('NAME', 'project').Replace('CODE', '0'))
    Set-Content 'hello.kpp' ('int main' + $body.Replace('NAME', 'file').Replace('CODE', '7'))
    Set-Content 'release\other.kpp' ('int main' + $body.Replace('NAME', 'directory').Replace('CODE', '5'))
    Set-Content 'input.txt' 'data'
    foreach ($case in @(@('.', @('--run', 'hello.kpp', 'a', 'b'), 'file a b', 7),
                        @('.', @('--release', '--run', 'hello.kpp', 'a'), 'file a', 7),
                        @('sub', @('--run', '..\hello.kpp', 'a', 'b'), 'file a b', 7),
                        @('.', @('--run', 'input.txt', 'x'), 'project input.txt x', 0),
                        @('.', @('--run', 'data', 'x'), 'project data x', 0),
                        @('.', @('--run', 'nothing.txt'), 'project nothing.txt', 0),
                        @('.', @('--run', 'a', 'hello.kpp'), 'project a hello.kpp', 0),
                        @('.', @('app', '--run', 'hello.kpp', 'a'), 'project hello.kpp a', 0),
                        @('.', @('debug', '--run', 'hello.kpp'), 'project hello.kpp', 0),
                        @('.', @('release', '--run', 'a'), 'project a', 0),
                        @('.', @('--run'), 'project', 0)))
    {
      Push-Location $case[0]
      $output = @(Kpp (@('--no-server') + $case[1]))
      Pop-Location
      if ($code -ne $case[3] -or $output[-1] -ne $case[2]) { Fail "kpp $($case[1] -join ' ') in $($case[0]) of a project: exit $code, not $($case[3]), and not '$($case[2])' last`n$($output -join "`n")" }
    }
    # (through a compile server, as a command line without --no-server builds; StopTestServers ends it)
    $output = @(Kpp @('--run', 'hello.kpp', 'a', 'b'))
    if ($code -ne 7 -or $output[-1] -ne 'file a b') { Fail "kpp --run hello.kpp a b through a compile server: exit $code`n$($output -join "`n")" }
    $output = @(Kpp @('.\release', '--exe', 'other.exe'))
    if ($code -eq 0) { $output += @(& '.\other.exe' 'a'); $code = $LASTEXITCODE }
    if ($code -ne 5 -or $output[-1] -ne 'directory a') { Fail "kpp .\release, a directory of sources: exit $code`n$($output -join "`n")" }
    $output = (Kpp @('--no-server', '--run', 'missing.kpp', 'a')) -join "`n"
    if ($code -ne 2 -or $output -notmatch 'missing\.kpp not found') { Fail "kpp --run missing.kpp in a project: exit $code`n$output" }
  }
  finally { Pop-Location }
}

# A library in a directory this user cannot write (2026-11-05: an installed kpp's libraries, under
# C:\Program Files\kpp, where describe() wrote the library's description cache, failed and said
# nothing; gorating's `kpp --generate-visual-studio-files` exited 1 silently): its description is kept
# in the using project's build\kpp\uses\NAME, and the program builds and runs. A project whose own
# build directory cannot be written is an error that names it. The directories are denied this user's
# writes by an ACL entry (writing data, adding files and directories, attributes), reset in finally.
if (Run 'readonly')
{
  $readonly = Join-Path $work 'readonly'
  if (Test-Path $readonly) { icacls $readonly /reset /T /Q | Out-Null; cmd /c rd /s /q $readonly }
  New-Item -ItemType Directory -Force "$readonly\app\src", "$readonly\lib\src" | Out-Null
  Push-Location "$readonly\app"
  try
  {
    Set-Content '..\lib\build.kpp' "void build(Project& project)`n{`n  Library& lib = project.library(`"lib`");`n  lib.version = `"1.0.0`";`n}"
    Set-Content '..\lib\src\lib.kpp' "config i32 answer = 42;`nint answer() { return config::lib::answer; }"
    Set-Content 'build.kpp' "void build(Project& project)`n{`n  Executable& app = project.executable(`"app`", {`"src`"});`n  app.use(`"lib`", local(`"../lib`"));`n}"
    Set-Content 'src\main.kpp' "int main() { std::println(lib::answer()); return 0; }"
    $me = "$env:USERDOMAIN\$env:USERNAME"
    icacls "$readonly\lib" /deny "${me}:(OI)(CI)(WD,AD,WEA,WA)" /Q | Out-Null
    $writable = try { Set-Content '..\lib\probe.txt' 'x' -ErrorAction Stop; $true } catch { $false }
    if ($writable) { Fail "a write-denied library directory: this user can still write it (icacls)" }
    $output = @(Kpp @('--no-server', '--run'))
    if ($code -ne 0 -or $output[-1] -ne '42' -or -not (Test-Path 'build\kpp\uses\lib\describe.txt') -or (Test-Path '..\lib\build')) { Fail "a library in a read-only directory, kpp --run: exit $code`n$($output -join "`n")" }
    cmd /c rd /s /q build
    New-Item -ItemType Directory 'build' | Out-Null
    icacls "$readonly\app\build" /deny "${me}:(OI)(CI)(WD,AD,WEA,WA)" /Q | Out-Null
    $output = (Kpp @('--no-server')) -join "`n"
    if ($code -ne 1 -or $output -notmatch [regex]::Escape("error: kpp cannot make $readonly\app\build\kpp for the description of $readonly\app\build.kpp")) { Fail "a project whose build directory cannot be written: exit $code`n$output" }
  }
  finally
  {
    Pop-Location
    icacls $readonly /reset /T /Q | Out-Null
  }
}

# A file the link takes besides kpp's objects, changed alone (2026-11-05, Executable::natvis): kpp
# links again, the compile server having replayed the unchanged build. The .natvis edited between
# two builds through the server: the PDB holds the new rule, never the old one only.
if (Run 'linkinputs')
{
  $inputs = Join-Path $work 'linkinputs'
  New-Item -ItemType Directory -Force "$inputs\src" | Out-Null
  Push-Location $inputs
  try
  {
    Set-Content 'src\main.kpp' "struct Point`n{`n  i32 x = 1;`n};`nint main()`n{`n  Point p;`n  std::println(p.x);`n  return 0;`n}"
    Set-Content 'build.kpp' "void build(Project& project)`n{`n  Executable& app = project.executable(`"app`", {`"src`"});`n  app.natvis(`"point.natvis`");`n  app.argument(`"--debug-info`");`n}"
    $natvis = '<?xml version="1.0" encoding="utf-8"?><AutoVisualizer xmlns="http://schemas.microsoft.com/vstudio/debugger/natvis/2010"><Type Name="Point"><DisplayString>RULE {x}</DisplayString></Type></AutoVisualizer>'
    foreach ($rule in 'firstrule', 'secondrule')
    {
      Set-Content 'point.natvis' $natvis.Replace('RULE', $rule)
      $output = (Kpp @('debug')) -join "`n"
      $inPdb = (Test-Path 'build\debug\app.pdb') -and (Select-String -Path 'build\debug\app.pdb' -Pattern $rule -SimpleMatch -Quiet)
      if ($code -ne 0 -or -not $inPdb) { Fail "a .natvis edited alone, through the compile server: the PDB has no $rule`: exit $code`n$output" }
      Kpp @('debug') | Out-Null # (nothing changed: the server keeps the build, which the next one replays)
    }
    # A failed link shows the linker's own words, which --keep-going sends to app.exe.link.txt (kovarex, 2026-11-11:
    # "the link failed (exit 1104)" alone, link.exe's LNK1104 unseen): a library that is not there.
    Set-Content 'build.kpp' "void build(Project& project)`n{`n  Executable& app = project.executable(`"app`", {`"src`"});`n  app.argument(`"--keep-going`");`n  app.linkFile(`"nowhere-to-be-found.lib`");`n}"
    $output = (Kpp @('release')) -join "`n"
    if ($code -eq 0 -or $output -notmatch 'nowhere-to-be-found' -or $output -notmatch 'the link failed') { Fail "a failed link without the linker's message: exit $code`n$output" }
    # An empty argument of build.kpp stays an argument (2026-11-13, the Factorio CI thread: with `--set toolchain=`,
    # describe.txt dropped `project.setting("toolchain", ...)`'s empty value, and `--toolchain` took the next option for
    # its own): describe.txt keeps `argument ` with nothing after it, and the build goes on with the option after it.
    Set-Content 'build.kpp' "void build(Project& project)`n{`n  Executable& app = project.executable(`"app`", {`"src`"});`n  app.argument(`"--toolchain`");`n  app.argument(project.setting(`"toolchain`", `"msvc`"));`n  app.argument(`"--keep-going`");`n}"
    $output = (Kpp @('debug', '--no-server', '--set', 'toolchain=')) -join "`n"
    $described = @(Select-String '^argument' 'build\kpp\describe.txt' | ForEach-Object { $_.Line }) -join '|'
    if ($code -ne 0 -or $described -notmatch 'argument --toolchain\|argument \|argument --keep-going') { Fail "an empty argument of build.kpp: exit $code, describe.txt's arguments $described`n$output" }
    Kpp @('--stop-server') | Out-Null
  }
  finally { Pop-Location }
}

# kpp measure (docs/build.md, "kpp measure"): build.kpp's edit made, built, put back and built, the
# clean build and each executable's whole build, in two rounds; the table's rows, each the average
# of its rounds; the file as committed afterwards. Then a file with changes of its own: refused, nothing built or changed.
if (Run 'measure')
{
  $measure = Join-Path $work 'measure'
  New-Item -ItemType Directory -Force $measure | Out-Null
  Push-Location $measure
  try
  {
    Kpp @('new') | Out-Null
    Set-Content 'build.kpp' @'
void build(Project& project)
{
  project.executable("hello", {"src"});
  project.executable("again", {"src"});
  project.measure("hello").edit("Edit of one function", "src/main.kpp", "Hello from kpp", "Hello again from kpp");
}
'@
    # git's warnings on stderr (CI's core.autocrlf=true: "LF will be replaced by CRLF") are no errors:
    # under ErrorActionPreference Stop, Windows PowerShell made them terminating (CI red, 2026-11-03).
    # Its exit codes are checked instead, and the test's repository keeps its files' line ends.
    $ErrorActionPreference = 'Continue'
    $gitOutput = @(git init -q 2>&1; git config core.autocrlf false 2>&1; git add -A 2>&1;
                   git -c user.name=test -c user.email=test@test commit -q -m measure 2>&1) | ForEach-Object { "$_" }
    $gitCode = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    if ($gitCode -ne 0) { Fail "git for kpp measure's repository: exit $gitCode`n$($gitOutput -join "`n")" }
    # Two rounds: each row of the table is the average of its rounds' times (the lines before it, two
    # decimals: within 0.1 s), one decimal, and the heading says so.
    $output = (Kpp @('measure', '--rounds', '2')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'average of 2 rounds') { Fail "kpp measure: exit $code, no `"average of 2 rounds`"`n$output" }
    # (and how busy other work kept the machine during each build, H 2026-11-12: a round's line ends
    # with it, the heading has the most of them, a row above 10% is marked *)
    if ($output -notmatch 'other work during the builds at most \d+% of the machine') { Fail "kpp measure: no `"other work during the builds at most N% of the machine`"`n$output" }
    # (the whole build deletes the C libraries of its platform's directory, build\clib on Windows: build\clib-linux on Linux)
    if ($output -notmatch 'whole build: build\\debug and build\\clib deleted too') { Fail "kpp measure: no `"whole build: build\debug and build\clib deleted too`"`n$output" }
    foreach ($row in 'Edit of one function', 'Edit of one function, undone', 'Clean build of hello, libraries already built',
                     'Whole build of hello.exe, every library included', 'Whole build of again.exe, every library included')
    {
      $name = [regex]::Escape($row)
      $rounds = @([regex]::Matches($output, "(?m)^  $name +([\d.]+) s  \(other work: \d+% of the machine\)$") | ForEach-Object { [double]$_.Groups[1].Value })
      $table = [regex]::Match($output, "(?m)^\| $name(?: \*)? \| (\d+\.\d) s \|$")
      if ($rounds.Count -ne 2 -or -not $table.Success -or [math]::Abs([double]$table.Groups[1].Value - ($rounds[0] + $rounds[1]) / 2) -gt 0.1)
      { Fail "kpp measure: the row `"$row`": rounds [$($rounds -join ', ')], table [$($table.Value)]`n$output"; break }
    }
    $ErrorActionPreference = 'Continue'
    $status = git status --porcelain --untracked-files=no 2>$null
    $ErrorActionPreference = 'Stop'
    if ($status) { Fail "kpp measure left changes: $status" }
    Add-Content 'src\main.kpp' '// a change of its own'
    $before = Get-Content -Raw 'src\main.kpp'
    $output = (Kpp @('measure', '--rounds', '1')) -join "`n"
    if ($code -eq 0 -or $output -notmatch 'main\.kpp has changes of its own' -or (Get-Content -Raw 'src\main.kpp') -ne $before) { Fail "kpp measure with a changed file: exit $code`n$output" }
    # --check: the checks alone, nothing built; then an edit whose text the file no longer holds,
    # named by its row with the count (the game's `this->x` after `this` became a reference, 2026-11-10).
    $ErrorActionPreference = 'Continue'
    git checkout -q -- src/main.kpp 2>$null
    $ErrorActionPreference = 'Stop'
    $output = (Kpp @('measure', '--check')) -join "`n"
    if ($code -ne 0 -or $output -notmatch '1 edit, each text once' -or $output -notmatch 'Edit of one function: ') { Fail "kpp measure --check: exit $code`n$output" }
    (Get-Content -Raw 'build.kpp').Replace('"Hello from kpp"', '"Goodbye from kpp"') | Set-Content -NoNewline 'build.kpp'
    $output = (Kpp @('measure', '--check')) -join "`n"
    if ($code -eq 0 -or $output -notmatch 'the edit "Edit of one function": .*main\.kpp holds its text 0 times, not once') { Fail "kpp measure with a text the file does not hold: exit $code`n$output" }
    Kpp @('--stop-server') | Out-Null
  }
  finally { Pop-Location }
}
# The paths a program's text holds (an assertion's message, a CallerLocation's file): a release build
# writes the project's relative to its directory and the standard library's under stdlib/
# (--file-prefix-map), so that its binary holds no path of this machine; a debug build keeps them
# whole, as its IDE and debugger open them. A C library's __FILE__ is relative to the project in every
# configuration (clang's -ffile-prefix-map; the configurations share the library's objects).
if (Run 'paths')
{
  $paths = Join-Path $work 'paths'
  New-Item -ItemType Directory -Force "$paths\src" | Out-Null
  Push-Location $paths
  try
  {
    New-Item -ItemType Directory -Force "$paths\libs\where", "$paths\include" | Out-Null
    Set-Content 'include\where.h' 'const char* c_file(void);'
    Set-Content 'libs\where\where.c' "#include `"where.h`"`nconst char* c_file(void) { return __FILE__; }"
    Set-Content 'build.kpp' "void build(Project& project)`n{`n  CLibrary& where = project.cLibrary(`"where`");`n  where.source(`"libs/where`");`n  where.include(`"include`");`n  Executable& paths = project.executable(`"paths`", {`"src`"});`n  paths.link(`"where`");`n  paths.cInclude(`"include`");`n}"
    Set-Content 'src\main.kpp' "extern `"C`" import `"where.h`";`nvoid where(std::CallerLocation here = caller) { std::println(std::StringView(here.file_name())); }`nint main()`n{`n  std::println(std::format(`"{}`", 1)); // (Format.kpp's release_assert in the program)`n  std::println(std::StringView(c_file()));`n  where();`n  return 0;`n}"
    $root = (Get-Location).Path
    $stdlib = [IO.Path]::GetFullPath((Join-Path (Split-Path $KppExe) '..\..\stdlib'))
    $output = @(Kpp @('--release', '--no-server', '--run'))
    $printed = if ($output.Count) { $output[-1] } else { '' }
    if ($code -ne 0 -or $printed -ne 'src/main.kpp') { Fail "a release build's CallerLocation file is '$printed', not src/main.kpp`n$($output -join "`n")" }
    $cFile = if ($output.Count -ge 2) { $output[-2] } else { '' }
    if ($cFile -ne 'libs\where\where.c') { Fail "a C library's __FILE__ is '$cFile', not libs\where\where.c" }
    $text = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes((Join-Path $paths 'build\release\paths.exe')))
    foreach ($held in $root, $stdlib)
    {
      if ($text.IndexOf($held, [StringComparison]::OrdinalIgnoreCase) -ge 0) { Fail "the release build's executable holds the path $held" }
    }
    # A release build has debug information by default, in a file of its own beside the executable,
    # for crash reports (docs/build.md, "Named configurations"): the PDB, which the executable
    # names without its directory (/PDBALTPATH:%_PDB%), so that the check above holds with it.
    if (-not (Test-Path 'build\release\paths.pdb')) { Fail "the release build left no build\release\paths.pdb" }
    elseif ($text.IndexOf('paths.pdb', [StringComparison]::OrdinalIgnoreCase) -lt 0) { Fail "the release build's executable does not name paths.pdb" }
    $output = @(Kpp @('--debug', '--no-server', '--run'))
    $printed = if ($output.Count) { $output[-1] } else { '' }
    if ($code -ne 0 -or $printed -ne (Join-Path $root 'src\main.kpp')) { Fail "a debug build's CallerLocation file is '$printed', not $(Join-Path $root 'src\main.kpp')`n$($output -join "`n")" }
    # describe.txt's keys are one table (Project/DescribeFile.cpp, 2026-11-05): a line kpp does not know
    # (projectlib and kpp of different releases) is an error naming it, never a setting dropped.
    Add-Content 'build\kpp\describe.txt' 'frobnicate 1'
    $output = (Kpp @('--debug', '--no-server')) -join "`n"
    if ($code -eq 0 -or $output -notmatch 'describe\.txt line \d+: `frobnicate` is no key kpp knows') { Fail "an unknown key in describe.txt: exit $code`n$output" }
    Remove-Item 'build\kpp\describe.key'
  }
  finally { Pop-Location }
}
# A C library's precompiled header (CLibrary::precompiledHeader, docs/build.md): built once per language
# and used by each source whose first directive includes it as written (a.c, and c.cpp after comments);
# b.c defines a macro first and own\d.c has a pre.h of its own beside it, so both compile as they are.
# The objects are those of the build without it (the COFF header's time stamp aside); an edit of the
# header builds it again and recompiles what uses it; a header in no include directory is an error.
# And its prefix header (CLibrary::prefixHeader), which a.c and c.cpp are compiled after without naming it; b.c, which
# defines a macro first, and own\, which withoutPrefixHeader names, are not.
if (Run 'pch')
{
  $pch = Join-Path $work 'pch'
  if (Test-Path $pch) { cmd /c rd /s /q $pch }
  New-Item -ItemType Directory -Force "$pch\src", "$pch\pre\own", "$pch\inc" | Out-Null
  Push-Location $pch
  try
  {
    Set-Content 'inc\pre.h' "#ifndef PRE_H`n#define PRE_H`n#include <stdio.h>`n#define VALUE 7`n#endif"
    Set-Content 'pre\own\pre.h' "#define VALUE 100"
    Set-Content 'inc\api.h' "#ifdef __cplusplus`nextern `"C`" {`n#endif`nint a_value(void);`nint b_value(void);`nint c_value(void);`nint d_value(void);`n#ifdef __cplusplus`n}`n#endif"
    Set-Content 'pre\a.c' "#include `"pre.h`"`nint a_value(void) { char text[8]; snprintf(text, 8, `"%d`", VALUE); return text[0] - '0'; }"
    Set-Content 'pre\b.c' "#define B_FIRST 1`n#include `"pre.h`"`nint b_value(void) { return VALUE * B_FIRST; }"
    Set-Content 'pre\c.cpp' "// a comment`n/* and another */`n#include `"pre.h`"`n#include `"api.h`"`nint c_value(void) { return VALUE; }"
    Set-Content 'pre\own\d.c' "#include `"pre.h`"`nint d_value(void) { return VALUE; }"
    Set-Content 'src\main.kpp' "extern `"C`" import `"api.h`";`nint main()`n{`n  std::println(a_value(), `" `", b_value(), `" `", c_value(), `" `", d_value());`n  return 0;`n}"
    $describe = { param([string]$header) "void build(Project& project)`n{`n  CLibrary& pre = project.cLibrary(`"pre`");`n  pre.source(`"pre`");`n  pre.include(`"inc`");`n$header  Executable& app = project.executable(`"app`", {`"src`"});`n  app.link(`"pre`");`n  app.cInclude(`"inc`");`n}" }
    Set-Content 'build.kpp' (& $describe '')
    $output = @(Kpp @('release', '--no-server', '--run'))
    if ($code -ne 0 -or $output[-1] -ne '7 7 7 100') { Fail "without a precompiled header: exit $code, '$($output[-1])'`n$($output -join "`n")" }
    New-Item -ItemType Directory 'plain' | Out-Null
    Copy-Item 'build\clib\pre\*.obj' 'plain\'
    Set-Content 'build.kpp' (& $describe "  pre.precompiledHeader(`"pre.h`");`n")
    $output = @(Kpp @('release', '--no-server', '--run'))
    if ($code -ne 0 -or $output[-1] -ne '7 7 7 100') { Fail "with a precompiled header: exit $code, '$($output[-1])'`n$($output -join "`n")" }
    foreach ($made in 'pch-c.pch', 'pch-cpp.pch')
    {
      if (-not (Test-Path "build\clib\pre\$made")) { Fail "the precompiled header made no build\clib\pre\$made" }
    }
    foreach ($plain in Get-ChildItem 'plain' -Filter *.obj)
    {
      $a = [IO.File]::ReadAllBytes($plain.FullName)
      $b = [IO.File]::ReadAllBytes((Join-Path $pch "build\clib\pre\$($plain.Name)"))
      foreach ($x in $a, $b) { for ($i = 4; $i -lt 8; $i++) { $x[$i] = 0 } } # (the time stamp)
      if ([Convert]::ToBase64String($a) -ne [Convert]::ToBase64String($b)) { Fail "$($plain.Name) differs from its build without the precompiled header" }
    }
    $output = @(Kpp @('release', '--no-server'))
    if ($output -match 'pre: compiling') { Fail "nothing changed, and pre compiled again:`n$($output -join "`n")" }
    Set-Content 'inc\pre.h' "#ifndef PRE_H`n#define PRE_H`n#include <stdio.h>`n#define VALUE 8`n#endif"
    $output = @(Kpp @('release', '--no-server', '--run'))
    if ($code -ne 0 -or $output[-1] -ne '8 8 8 100') { Fail "the header edited: exit $code, '$($output[-1])', not 8 8 8 100`n$($output -join "`n")" }
    Set-Content 'build.kpp' (& $describe "  pre.precompiledHeader(`"missing.h`");`n")
    $output = (Kpp @('release', '--no-server')) -join "`n"
    if ($code -eq 0 -or $output -notmatch 'the C library pre: its precompiled header missing\.h is in none of its include directories') { Fail "a header in no include directory: exit $code`n$output" }
    Set-Content 'inc\fix.h' "#include `"pre.h`"`n#define FIXED 5"
    Set-Content 'pre\a.c' "#include <string.h>`nint a_value(void) { return FIXED; }"
    Set-Content 'pre\b.c' "#define FIXED 1`n#include `"pre.h`"`nint b_value(void) { return VALUE * FIXED; }"
    Set-Content 'pre\own\d.c' "#include `"pre.h`"`n#ifdef FIXED`n#error the prefix header`n#endif`nint d_value(void) { return VALUE; }"
    $prefix = "  pre.prefixHeader(`"fix.h`");`n  pre.withoutPrefixHeader(`"pre/own`");`n"
    Set-Content 'build.kpp' (& $describe $prefix)
    $output = @(Kpp @('release', '--no-server', '--run'))
    if ($code -ne 0 -or $output[-1] -ne '5 8 8 100') { Fail "with a prefix header: exit $code, '$($output[-1])'`n$($output -join "`n")" }
    Set-Content 'inc\fix.h' "#include `"pre.h`"`n#define FIXED 6"
    $output = @(Kpp @('release', '--no-server', '--run'))
    if ($code -ne 0 -or $output[-1] -ne '6 8 8 100') { Fail "the prefix header edited: exit $code, '$($output[-1])', not 6 8 8 100`n$($output -join "`n")" }
    if (($output -join "`n") -notmatch 'pre: compiling 2 of 4 ') { Fail "the prefix header edited, and not the two files that use it compiled:`n$($output -join "`n")" }
    Set-Content 'build.kpp' (& $describe ($prefix + "  pre.precompiledHeader(`"pre.h`");`n"))
    $output = (Kpp @('release', '--no-server')) -join "`n"
    if ($code -eq 0 -or $output -notmatch 'the C library pre has the precompiled header pre\.h and the prefix header fix\.h') { Fail "both headers: exit $code`n$output" }
    Set-Content 'build.kpp' (& $describe "  pre.prefixHeader(`"fix.h`");`n  pre.withoutPrefixHeader(`"pre/none.c`");`n")
    $output = (Kpp @('release', '--no-server')) -join "`n"
    if ($code -eq 0 -or $output -notmatch "the C library pre: withoutPrefixHeader's pre/none\.c does not exist") { Fail "a file that is not there: exit $code`n$output" }
  }
  finally { Pop-Location }
}
# What kpp does itself around a build, so that build.kpp starts no process (docs/build.md, "Build information" and
# "Steps after the build"): buildInfo()'s constants from git and a project file (the count of HEAD's commits, a
# count after a commit plus a base, a given number, the revision, version.txt's text), written again only when
# HEAD moves, and by --check too; the after-build steps: the executable hard-linked into bin\, the PDB when there,
# a config file written when missing and kept when there. Errors: a given number that is no number, a text file
# and a step's file outside the project, a shallow clone, a clang flag or a kpp option off the allowlist (-fplugin=,
# -Xclang, --clang-flags, --sysroot), where -O1 -DX=1 -fno-strict-aliasing and --keep-going build.
if (Run 'buildinfo')
{
  $project = Join-Path $work 'buildinfo'
  if (Test-Path $project) { Remove-Item -Recurse -Force $project } # (a run of this section alone: its last run's repository)
  New-Item -ItemType Directory -Force "$project\src" | Out-Null
  Push-Location $project
  try
  {
    function RunGit([string[]]$arguments)
    {
      $ErrorActionPreference = 'Continue'
      $output = & git.exe -c user.name=kpp -c user.email=kpp@localhost @arguments 2>&1 | ForEach-Object { "$_" }
      $ErrorActionPreference = 'Stop'
      return $output
    }
    $describe = { param([string]$info, [string]$steps)
      "void build(Project& project)`n{`n  Executable& app = project.executable(`"app`", {`"src`"});`n  app.buildInfo()$info;`n$steps}" }
    $steps = "  app.linkAfterBuild(`"{exe}`", `"bin/{configuration}/app.exe`");`n" +
             "  app.linkAfterBuildIfThere(`"build/{configuration}/app.pdb`", `"bin/{configuration}/app.pdb`");`n" +
             "  app.linkAfterBuildIfThere(`"build/{configuration}/none.pdb`", `"bin/{configuration}/none.pdb`");`n" +
             "  app.linkDirectoryAfterBuild(`"assets`", `"bin/{configuration}/assets`");`n" +
             "  app.writeAfterBuildIfMissing(`"config/config.ini`", `"[path]\nread-data=data\n`");`n"
    Set-Content 'build.kpp' (& $describe '.text("version", "version.txt")' $steps)
    Set-Content 'version.txt' "1.2.3`r`n"
    New-Item -ItemType Directory -Force 'assets\sub' | Out-Null
    Set-Content 'assets\a.txt' 'a'
    Set-Content 'assets\sub\b.txt' 'b'
    Set-Content 'src\main.kpp' 'int main() { std::println(buildInfo::number, " ", std::StringView(buildInfo::version), " ", std::StringView(buildInfo::revision).size()); return 0; }'
    RunGit @('init', '-q') | Out-Null
    RunGit @('add', '-A') | Out-Null
    RunGit @('commit', '-q', '-m', 'one') | Out-Null
    $first = (RunGit @('rev-parse', 'HEAD')) -join ''
    RunGit @('commit', '-q', '--allow-empty', '-m', 'two') | Out-Null
    RunGit @('commit', '-q', '--allow-empty', '-m', 'three') | Out-Null
    $output = @(Kpp @('--no-server', '--run'))
    if ($code -ne 0 -or $output[-1] -ne '3 1.2.3 40') { Fail "buildInfo(): exit $code, '$($output[-1])', not '3 1.2.3 40'`n$($output -join "`n")" }
    if ($output -match '^3$') { Fail "git's output reached kpp's:`n$($output -join "`n")" }
    foreach ($made in 'bin\debug\app.exe', 'bin\debug\app.pdb')
    {
      if (-not (Test-Path $made)) { Fail "the after-build steps made no $made" }
    }
    if (Test-Path 'bin\debug\none.pdb') { Fail "linkAfterBuildIfThere of a missing file made bin\debug\none.pdb" }
    # linkDirectoryAfterBuild: every file of the directory at its path under the other one
    if ((Get-Content -Raw 'bin\debug\assets\a.txt' -ErrorAction SilentlyContinue) -notmatch '^a' -or (Get-Content -Raw 'bin\debug\assets\sub\b.txt' -ErrorAction SilentlyContinue) -notmatch '^b') { Fail "linkDirectoryAfterBuild did not make bin\debug\assets\a.txt and sub\b.txt" }
    $built = (& '.\bin\debug\app.exe') -join ''
    if ($built -ne '3 1.2.3 40') { Fail "bin\debug\app.exe printed '$built'" }
    if ((Get-Content -Raw 'config\config.ini') -ne "[path]`nread-data=data`n") { Fail "config\config.ini is '$(Get-Content -Raw 'config\config.ini')'" }
    Set-Content 'config\config.ini' 'edited'
    Remove-Item 'bin\debug\assets\sub\b.txt'
    Set-Content 'assets\c.txt' 'c'
    $info = 'build\kpp\buildinfo\app\BuildInfo.kpp'
    $written = (Get-Item $info).LastWriteTimeUtc
    $output = @(Kpp @('--no-server', '--run'))
    if ($code -ne 0 -or $output[-1] -ne '3 1.2.3 40') { Fail "built again: exit $code, '$($output[-1])'`n$($output -join "`n")" }
    if ((Get-Item $info).LastWriteTimeUtc -ne $written) { Fail "HEAD unchanged, and $info was written again" }
    if ((Get-Content -Raw 'config\config.ini').Trim() -ne 'edited') { Fail "writeAfterBuildIfMissing replaced a config.ini that was there" }
    if (-not (Test-Path 'bin\debug\assets\sub\b.txt') -or -not (Test-Path 'bin\debug\assets\c.txt')) { Fail "linkDirectoryAfterBuild did not put back a file removed from the copy, or add a new one" }
    RunGit @('commit', '-q', '--allow-empty', '-m', 'four') | Out-Null
    $output = @(Kpp @('--no-server', '--run'))
    if ($code -ne 0 -or $output[-1] -ne '4 1.2.3 40') { Fail "after a commit: exit $code, '$($output[-1])', not '4 1.2.3 40'`n$($output -join "`n")" }
    Set-Content 'build.kpp' (& $describe ".countSince(`"$first`", 100).text(`"version`", `"version.txt`")" '')
    $output = @(Kpp @('--no-server', '--run'))
    if ($code -ne 0 -or $output[-1] -ne '103 1.2.3 40') { Fail "countSince(first, 100): exit $code, '$($output[-1])', not '103 1.2.3 40'`n$($output -join "`n")" }
    Set-Content 'build.kpp' (& $describe '.given("77").text("version", "version.txt")' '')
    $output = @(Kpp @('--no-server', '--run'))
    if ($code -ne 0 -or $output[-1] -ne '77 1.2.3 0') { Fail "given(77): exit $code, '$($output[-1])', not '77 1.2.3 0'`n$($output -join "`n")" }
    # --check writes it too (the editor's check does: Project.cpp's projectCheckArguments)
    Set-Content 'build.kpp' (& $describe '.text("version", "version.txt")' '')
    Remove-Item -Recurse -Force 'build\kpp\buildinfo'
    $output = (Kpp @('app', '--check', '--no-server')) -join "`n"
    if ($code -ne 0 -or -not (Test-Path $info)) { Fail "kpp app --check with buildInfo(): exit $code, $info $(if (Test-Path $info) { 'written' } else { 'not written' })`n$output" }
    foreach ($case in @(@('.given("7x")', '', 'the given number 7x is not a number of digits'),
                        @('.text("version", "../version.txt")', '', 'the file must be in the project''s directory'),
                        @('.text("version", "missing.txt")', '', 'no such file in the project'),
                        @('.text("version", "version.txt")', "  app.linkAfterBuild(`"{exe}`", `"../app.exe`");`n", 'its files must be in the project''s directory'),
                        @('.text("version", "version.txt")', "  app.linkDirectoryAfterBuild(`"nodir`", `"bin/x`");`n", 'nodir is no directory'),
                        @('.text("version", "version.txt")', "  project.configuration(`"debug`").clangFlag(`"-O1 -fplugin=x.dll`");`n", 'the clang flag "-fplugin=x.dll" is not one build.kpp may give'),
                        @('.text("version", "version.txt")', "  project.configuration(`"debug`").cFlag(`"-Xclang`");`n", 'the clang flag "-Xclang" is not one build.kpp may give'),
                        @('.text("version", "version.txt")', "  app.argument(`"--clang-flags`");`n  app.argument(`"-O1`");`n", '"--clang-flags" is not one'),
                        @('.text("version", "version.txt")', "  app.argument(`"--sysroot`");`n  app.argument(`"sys`");`n", '"--sysroot" is not one'),
                        @('.text("version", "version.txt")', "  app.afterBuild(`"echo x`");`n", 'app: build.kpp runs no command (beforeBuild, afterBuild)')))
    {
      Set-Content 'build.kpp' (& $describe $case[0] $case[1])
      $output = (Kpp @('--no-server')) -join "`n"
      if ($code -eq 0 -or -not $output.Contains($case[2])) { Fail "buildInfo()$($case[0]) $($case[1]): exit $code, not '$($case[2])'`n$output" }
    }
    # clang flags of the allowlist build
    Set-Content 'build.kpp' (& $describe '.text("version", "version.txt")' "  project.configuration(`"debug`").clangFlag(`"-O1 -DX=1 -fno-strict-aliasing`");`n  app.argument(`"--keep-going`");`n")
    $output = @(Kpp @('--no-server', '--run'))
    if ($code -ne 0) { Fail "clang flags of the allowlist: exit $code`n$($output -join "`n")" }
    Set-Content 'build.kpp' (& $describe '' '')
    Set-Content '.git\shallow' $first
    RunGit @('commit', '-q', '--allow-empty', '-m', 'five') | Out-Null
    $output = (Kpp @('--no-server')) -join "`n"
    if ($code -eq 0 -or $output -notmatch 'is a shallow clone') { Fail "a shallow clone: exit $code`n$output" }
  }
  finally { Pop-Location }
}
# Command steps (docs/build.md, "Command steps"; design.md, "What build.kpp can run", 2026-11-24): commands of the
# project's own, each run when it is out of date. A step that names no {exe} runs before the compile (it writes a
# source file here), one that does after the link, one declared in configure(cell) after the step it names. Nothing
# changed: none runs. An input edited, an output deleted, a command changed, --rebuild: the steps concerned run
# again, and no other (built through the compile server: without it every build links again, and the steps after
# the link run with it). --check runs none. Errors: a step after one that is not there, a circle, an output outside
# the project or of two steps, no program, a program not on PATH, a command that fails or does not write its output,
# an input that is not there, and a kpp library that declares one.
if (Run 'commands')
{
  $project = Join-Path $work 'commands'
  if (Test-Path $project) { cmd /c rd /s /q $project }
  New-Item -ItemType Directory -Force "$project\src", "$project\gen" | Out-Null
  Push-Location $project
  try
  {
    $describe = { param([string]$steps, [string]$counted = 'ran', [string]$before = '')
      "void build(Project& project)`n{`n$before  Executable& app = project.executable(`"app`", {`"src`"});`n$steps}`n`n" +
      "void configure(Cell& cell)`n{`n  if (cell.platform != Platform::Windows || cell.target.name != `"app`")`n    return;`n" +
      $(if ($counted) { "  cell.target.step(`"count`").run(`"cmd`", {`"/c`", `"echo $counted>>out\\runs.txt`"}).after(`"copy`");`n" }) + "}" }
    $steps = "  app.step(`"gen`").run(`"cmd`", {`"/c`", `"copy`", `"/y`", `"gen\\value.in`", `"src\\Value.kpp`"}).input(`"gen/value.in`").output(`"src/Value.kpp`");`n" +
             "  Step& copy = app.step(`"copy`");`n" +
             "  copy.run(`"cmd.exe`", {`"/c`", `"copy`", `"/y`", `"{exe}`", `"out\\{configuration}-app.exe`"});`n" +
             "  copy.input(`"{exe}`").output(`"out/{configuration}-app.exe`");`n"
    Set-Content 'build.kpp' (& $describe $steps)
    Set-Content 'gen\value.in' 'int value() { return 7; }'
    Set-Content 'src\main.kpp' "int main()`n{`n  std::println(value());`n  return 0;`n}"
    $runs = { @(Get-Content 'out\runs.txt' -ErrorAction SilentlyContinue).Count }
    $ran = { param($output) @($output | Where-Object { $_ -match '^kpp: step (\S+) ' } | ForEach-Object { $_ -replace '^kpp: step (\S+) .*$', '$1' }) -join ' ' }
    $output = @(Kpp @('--run'))
    if ($code -ne 0 -or $output[-1] -ne '7') { Fail "commands: the first build: exit $code, '$($output[-1])', not 7`n$($output -join "`n")" }
    if ((& $ran $output) -ne 'gen copy count') { Fail "commands: the first build ran '$(& $ran $output)', not gen copy count`n$($output -join "`n")" }
    if (-not ($output -match '^kpp: step gen \(its first run\): cmd\.exe /c copy /y ')) { Fail "commands: no line of the step gen and its command:`n$($output -join "`n")" }
    if (-not (Test-Path 'out\debug-app.exe') -or (& $runs) -ne 1) { Fail "commands: out\debug-app.exe $(if (Test-Path 'out\debug-app.exe') { 'there' } else { 'missing' }), $(& $runs) lines in out\runs.txt, not 1" }
    $output = @(Kpp @('--run'))
    if ($code -ne 0 -or $output[-1] -ne '7' -or (& $ran $output) -ne '' -or (& $runs) -ne 1) { Fail "commands: nothing changed: exit $code, ran '$(& $ran $output)', $(& $runs) lines`n$($output -join "`n")" }
    # an input edited: --check runs nothing; a build runs its step, and through the new executable the two after the link
    Set-Content 'gen\value.in' 'int value() { return 8; }'
    $output = @(Kpp @('app', '--check'))
    if ($code -ne 0 -or (& $ran $output) -ne '' -or (Get-Content -Raw 'src\Value.kpp') -notmatch 'return 7') { Fail "commands: --check ran '$(& $ran $output)' (exit $code); it runs no command`n$($output -join "`n")" }
    $output = @(Kpp @('--run'))
    if ($code -ne 0 -or $output[-1] -ne '8' -or (& $ran $output) -ne 'gen copy count' -or (& $runs) -ne 2) { Fail "commands: gen\value.in edited: exit $code, '$($output[-1])', ran '$(& $ran $output)', $(& $runs) lines`n$($output -join "`n")" }
    if (-not ($output -match '^kpp: step gen \(.*value\.in changed\)')) { Fail "commands: the step gen does not say that value.in changed:`n$($output -join "`n")" }
    # an output deleted: its step and the one after it, not gen
    Remove-Item 'out\debug-app.exe'
    $output = @(Kpp @('debug'))
    if ($code -ne 0 -or (& $ran $output) -ne 'copy count' -or -not ($output -match 'debug-app\.exe is missing') -or -not (Test-Path 'out\debug-app.exe')) { Fail "commands: out\debug-app.exe deleted: exit $code, ran '$(& $ran $output)'`n$($output -join "`n")" }
    # a command changed: that step alone
    Set-Content 'build.kpp' (& $describe $steps 'again')
    $output = @(Kpp @('debug'))
    if ($code -ne 0 -or (& $ran $output) -ne 'count' -or -not ($output -match 'step count \(its command changed\)') -or (Get-Content 'out\runs.txt')[-1].Trim() -ne 'again') { Fail "commands: count's command changed: exit $code, ran '$(& $ran $output)'`n$($output -join "`n")" }
    # --rebuild: all of them again
    $output = @(Kpp @('debug', '--rebuild'))
    if ($code -ne 0 -or (& $ran $output) -ne 'gen copy count') { Fail "commands: --rebuild ran '$(& $ran $output)' (exit $code), not gen copy count`n$($output -join "`n")" }
    Kpp @('--stop-server') | Out-Null
    foreach ($case in @(@("  app.step(`"a`").run(`"cmd`").after(`"nothing`");`n", 'it comes after nothing, which is no step of app'),
                        @("  app.step(`"a`").run(`"cmd`").after(`"b`");`n  app.step(`"b`").run(`"cmd`").after(`"a`");`n", 'app''s steps a, b wait for each other in a circle'),
                        @("  app.step(`"a`").run(`"cmd`").output(`"../x.txt`");`n", 'its output ../x.txt must be in the project''s directory'),
                        @("  app.step(`"a`").run(`"cmd`").output(`"out/x.txt`");`n  app.step(`"b`").run(`"cmd`").output(`"out/../out/x.txt`");`n", 'is also the output of the step a'),
                        @("  app.step(`"a`").input(`"gen/value.in`");`n", 'app''s step a: no program to run'),
                        @("  app.step(`"a b`").run(`"cmd`");`n", 'a step''s name is letters, digits'),
                        @("  app.step(`"a`").run(`"no-such-program-of-kpp`");`n", 'no program no-such-program-of-kpp on PATH'),
                        @("  app.step(`"a`").run(`"tools/none`");`n", 'tools\none does not exist'),
                        @("  app.step(`"a`").run(`"cmd`", {`"/c`", `"exit`", `"3`"});`n", 'app''s step a failed (exit 3)'),
                        @("  app.step(`"a`").run(`"cmd`", {`"/c`", `"rem`"}).output(`"out/never.txt`");`n", 'app''s step a ran and did not write its output'),
                        @("  app.step(`"a`").run(`"cmd`", {`"/c`", `"rem`"}).input(`"gen/none.in`");`n", 'none.in does not exist'),
                        @("  app.afterBuild(`"echo x`");`n", 'step(NAME).run(PROGRAM, {ARGUMENTS}) runs a program'),
                        # (a framework's name goes on the link's command line: letters, digits and _)
                        @("  app.framework(`"Metal,-lother`");`n", 'app: framework(Metal,-lother): a framework''s name is letters, digits and _')))
    {
      Set-Content 'build.kpp' (& $describe $case[0] '')
      $output = (Kpp @('--no-server')) -join "`n"
      if ($code -eq 0 -or -not $output.Contains($case[1])) { Fail "commands: $($case[0].Trim()): exit $code, not '$($case[1])'`n$output" }
    }
    # a kpp library's build.kpp declares none, also for a program of its own
    Set-Content 'build.kpp' (& $describe "  app.step(`"a`").run(`"cmd`", {`"/c`", `"rem`"});`n" '' "  project.library(`"things`");`n")
    $output = (Kpp @('--no-server')) -join "`n"
    if ($code -eq 0 -or -not $output.Contains('things: a kpp library''s build.kpp declares no command step (a, of app)')) { Fail "commands: a library with a step: exit $code`n$output" }
    if (Test-Path 'out\never.txt') { Fail 'commands: out\never.txt is there' }
  }
  finally { Pop-Location }
}
# build.kpp.user (docs/build.md, "build.kpp.user"; Project/UserSettings.hpp): a project's first command writes it with
# each setting's default, maxConfigurationsInMemory = 2, and says so. Its compile servers keep the project within it, each
# checking every 2 s (server.cpp, beyondProjectLimit): two targets built in debug, release and third, and debug's two
# servers exit, each log's last line saying why; app built in debug again makes release the configuration built least
# recently, and both its servers exit; the limit lowered to 1 leaves debug's alone; an error in the file builds nothing.
# (CI's Linux step "a project's configurations within build.kpp.user's limit" checks the same.)
if (Run 'usersettings')
{
  $settings = Join-Path $work 'usersettings'
  New-Item -ItemType Directory -Force "$settings\src\app", "$settings\src\tool" | Out-Null
  Push-Location $settings
  try
  {
    Set-Content 'build.kpp' "void build(Project& project)`n{`n  project.executable(`"app`", {`"src/app`"});`n  project.executable(`"tool`", {`"src/tool`"});`n  project.configuration(`"third`", `"debug`");`n}"
    foreach ($target in 'app', 'tool') { Set-Content "src\$target\main.kpp" "int main() { std::println(`"$target`"); return 0; }" }
    $serverDirectory = Join-Path ([IO.Path]::GetTempPath()) 'kpp-server'
    # The project's servers that run, CONFIGURATION\TARGET.exe to its key: each record (KEY.args, server.cpp: its
    # directory, then its arguments, each ended by a zero) whose --exe is under build\, its copy kpp-server-KEY.exe running.
    function Cells()
    {
      $running = @{}
      foreach ($process in @(Get-Process))
      {
        $path = $process.Path
        if ($path -and (Split-Path -Leaf $path) -match '^kpp-server-([0-9a-f]{16})\.exe$') { $running[$Matches[1]] = $true }
      }
      $cells = @{}
      foreach ($record in @(Get-ChildItem (Join-Path $serverDirectory '*.args') -ErrorAction SilentlyContinue))
      {
        if (-not $running.ContainsKey($record.BaseName)) { continue }
        try { $parts = [IO.File]::ReadAllText($record.FullName) -split "`0" } catch { continue }
        $at = [array]::IndexOf($parts, '--exe')
        if ($at -ge 0 -and $parts[$at + 1].StartsWith("$settings\build\", [StringComparison]::OrdinalIgnoreCase)) { $cells[$parts[$at + 1].Substring($settings.Length + 7)] = $record.BaseName }
      }
      return $cells
    }
    function Running() { return (@((Cells).Keys) | Sort-Object) -join ' ' }
    # A wait of up to 30 s for the servers that run to be these.
    function WaitFor([string]$expected, [string]$after)
    {
      $deadline = (Get-Date).AddSeconds(30)
      while (($running = Running) -ne $expected -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 500 }
      if ($running -ne $expected) { Fail "build.kpp.user's limit, after $after`: the servers that run are [$running], not [$expected]" }
    }
    $output = (Kpp @('debug')) -join "`n"
    $written = Get-Content 'build.kpp.user' -Raw -ErrorAction SilentlyContinue
    if ($code -ne 0 -or $output -notmatch [regex]::Escape("kpp: wrote $settings\build.kpp.user, your settings for building this project, each at its default") -or
        $written -notmatch '(?m)^maxConfigurationsInMemory = 2\r?$' -or $written -notmatch '(?m)^serverIdleMinutes = 60\r?$')
    { Fail "the first build did not write build.kpp.user with maxConfigurationsInMemory = 2 and serverIdleMinutes = 60: exit $code`n$output`n$written" }
    $output = (Kpp @('release')) -join "`n"
    if ($code -ne 0) { Fail "kpp release: exit $code`n$output" }
    Start-Sleep -Seconds 3 # (a check of each server's, which keeps both configurations)
    WaitFor 'debug\app.exe debug\tool.exe release\app.exe release\tool.exe' 'debug and release'
    $debug = @((Cells).GetEnumerator() | Where-Object { $_.Key -like 'debug\*' } | ForEach-Object { $_.Value })
    $output = (Kpp @('third')) -join "`n"
    if ($code -ne 0) { Fail "kpp third: exit $code`n$output" }
    WaitFor 'release\app.exe release\tool.exe third\app.exe third\tool.exe' 'debug, release and third'
    # (read before app's debug build, whose server, of the same key, writes the same log)
    $why = "the project's configuration debug was used before 2 of its others (release, third), and its build.kpp.user keeps 2 (maxConfigurationsInMemory): exiting"
    if ($debug.Count -ne 2) { Fail "build.kpp.user's limit: debug's servers were $($debug.Count), not 2" }
    foreach ($key in $debug)
    {
      $last = "$(Get-Content (Join-Path $serverDirectory "$key.log") -Tail 1 -ErrorAction SilentlyContinue)"
      if (-not $last.EndsWith($why)) { Fail "build.kpp.user's limit: debug's server $key ended, its log's last line '$last', not '$why'" }
    }
    $output = (Kpp @('app', 'debug')) -join "`n"
    if ($code -ne 0) { Fail "kpp app debug: exit $code`n$output" }
    WaitFor 'debug\app.exe third\app.exe third\tool.exe' 'app built in debug again'
    (Get-Content 'build.kpp.user' -Raw).Replace('maxConfigurationsInMemory = 2', 'maxConfigurationsInMemory = 1') | Set-Content -NoNewline 'build.kpp.user'
    WaitFor 'debug\app.exe' 'the limit lowered to 1'
    Set-Content 'build.kpp.user' 'maxConfigurationsInMemory = 0'
    $output = (Kpp @('debug')) -join "`n"
    if ($code -ne 1 -or $output -notmatch [regex]::Escape("$settings\build.kpp.user:1: error: maxConfigurationsInMemory is a whole number from 1 to 1000, not ``0``") -or
        $output -match 'kpp: built')
    { Fail "an error in build.kpp.user: exit $code`n$output" }
    Kpp @('--stop-server') | Out-Null
  }
  finally { Pop-Location }
}
# kpp publish (docs/build.md, "Publishing a library"): a library's release written into a store in a directory
# (kppnet/registry/layout.md), its tree hash what tree_hash.py gives for the files the archive unpacks to, its
# signature OpenSSH's, and what a release refuses. Then targets(): a program built for a platform its library
# does not support. Written to run on Linux too (pwsh project.ps1 -KppExe compiler/build/kpp -Section publish).
if (Run 'publish')
{
  $onWindows = $env:OS -eq 'Windows_NT'
  $python = if ($onWindows) { 'python' } else { 'python3' }
  $treeHash = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot (Join-Path '..' (Join-Path '..' (Join-Path 'kppnet' (Join-Path 'registry' 'tree_hash.py'))))))
  $root = Join-Path $work 'publish'
  $store = Join-Path $root 'store'
  $library = Join-Path $root 'greet'
  foreach ($d in 'src', 'tests', 'notes', '.hidden', 'libraries')
  { New-Item -ItemType Directory -Force (Join-Path $library $d) | Out-Null }
  # The maintainer's key, readable by its owner alone (OpenSSH refuses a private key others can read).
  $key = Join-Path $root 'key'
  if ($onWindows)
  {
    cmd /c "ssh-keygen -q -t ed25519 -N `"`" -C tester -f `"$key`"" | Out-Null
    icacls $key /inheritance:r /grant:r "$($env:USERNAME):F" | Out-Null
  }
  else { ssh-keygen -q -t ed25519 -N '' -C tester -f $key | Out-Null }
  function GreetBuild([string]$name = 'greet', [string]$version = '1.2.0', [string]$more = '')
  {
    return "void build(Project& project)`n{`n  Library& greet = project.library(`"$name`");`n  greet.version = `"$version`";`n  greet.license = `"MIT`";`n" +
           "  greet.summary = `"Greets by name`";`n  greet.author(`"Tester`");`n  greet.test(`"tests`");`n$more}"
  }
  function Publish([string[]]$more = @()) { return (Kpp (@('publish', '--store', $store, '--key', $key, '--no-server') + $more)) -join "`n" }
  function Releases() { return @((Get-Content (Join-Path (Join-Path $store 'index') 'greet.json') -Raw | ConvertFrom-Json).releases) }
  Push-Location $library
  try
  {
    Set-Content 'build.kpp' (GreetBuild -more "  greet.option(`"loud`", false, `"Shouts`");`n")
    Set-Content (Join-Path 'src' 'greet.kpp') "std::String greeting(std::StringView name) { return std::toString(`"hello `", name, config::greet::loud ? `"!`" : `"`"); }"
    Set-Content (Join-Path 'tests' 'greetTest.kpp') "test greetsByName`n{`n  check(greeting(`"kpp`") == `"hello kpp`");`n}"
    Set-Content 'LICENSE' 'MIT License, the test library'
    Set-Content 'README.md' '# greet'
    Set-Content (Join-Path 'notes' 'n.txt') 'not in the release'
    Set-Content (Join-Path '.hidden' 'h.txt') 'not in the release'
    Set-Content (Join-Path 'libraries' 'l.txt') 'not in the release'

    $output = Kpp @('publish')
    if ($code -ne 1 -or ($output -join "`n") -notmatch 'it sends the release to a registry over HTTPS, --registry https://\.\.\. \(its index/config\.json names where\), or writes it into a store in a directory, --store DIR') { Fail "kpp publish without --store: exit $code`n$($output -join "`n")" }

    $output = Publish
    $tree = if ($output -match 'kpp: published greet 1\.2\.0#0 \((sha256-tree:[0-9a-f]{64})\) into') { $Matches[1] } else { '' }
    if ($code -ne 0 -or -not $tree) { Fail "kpp publish of greet 1.2.0: exit $code`n$output" }
    else
    {
      $release = @(Releases)
      $r = $release[0]
      if ($release.Count -ne 1 -or $r.version -ne '1.2.0' -or $r.revision -ne 0 -or $r.tree -ne $tree -or $r.license -ne 'MIT' -or $r.summary -ne 'Greets by name' -or
          "$($r.authors)" -ne 'Tester' -or $r.options[0].name -ne 'loud' -or $r.options[0].default -ne $false -or $r.publisher -notmatch '^SHA256:' -or
          $r.archive -ne "archives/$($tree.Substring(12, 2))/$($tree.Substring(12)).zip" -or $r.yanked -ne $null)
      { Fail "greet 1.2.0's index entry:`n$(Get-Content (Join-Path (Join-Path $store 'index') 'greet.json') -Raw)" }
      # tree_hash.py, the reference: the store's archives hash to their names, and the files greet's unpacks to
      # are the release's (no tests\, notes\, .hidden\, libraries\, build\ or build.kpp.user) and hash to its tree.
      $verified = (& $python -I $treeHash verify $store) -join "`n"
      if ($verified -notmatch '1 archives, 0 mismatches') { Fail "tree_hash.py verify of the store: $verified" }
      $unpacked = Join-Path $root 'unpacked'
      & $python -I -c "import sys, zipfile; zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])" (Join-Path $store $r.archive) $unpacked
      $listed = @(Get-ChildItem -Recurse -File -Force $unpacked | ForEach-Object { $_.FullName.Substring($unpacked.Length + 1).Replace('\', '/') } | Sort-Object) -join ' '
      if ($listed -ne 'build.kpp LICENSE README.md src/greet.kpp') { Fail "greet 1.2.0's archive holds: $listed" }
      $hashed = @(& $python -I $treeHash hash $unpacked)[-1]
      if ($hashed -ne $tree) { Fail "tree_hash.py hashes greet 1.2.0's files to $hashed, and kpp to $tree" }
      # The signature: OpenSSH's, over the release's name, version, revision and tree hash, by the tester's key.
      $message = Join-Path $root 'message.txt'
      [IO.File]::WriteAllText($message, "kpp release 1`nname greet`nversion 1.2.0`nrevision 0`ntree $tree`n")
      $allowed = Join-Path $root 'allowed_signers'
      [IO.File]::WriteAllText($allowed, "tester $((Get-Content "$key.pub" -Raw).Trim())`n")
      $signature = Join-Path $store $r.signature
      $checked = if ($onWindows) { cmd /c "ssh-keygen -Y verify -f `"$allowed`" -I tester -n kpp-release -s `"$signature`" < `"$message`" 2>&1" }
                 else { sh -c "ssh-keygen -Y verify -f '$allowed' -I tester -n kpp-release -s '$signature' < '$message' 2>&1" }
      if ("$checked" -notmatch 'Good "kpp-release" signature for tester') { Fail "greet 1.2.0's signature: $checked" }
    }

    # The same signed with Git for Windows' ssh-keygen, which a Git Bash finds first on PATH: a MSYS program, which writes
    # nothing to a file opened for appending alone, so kpp read no key type from it.
    if ($onWindows)
    {
      $gitTools = Join-Path (Split-Path (Split-Path (Split-Path (& git --exec-path)))) 'usr\bin'
      if (Test-Path (Join-Path $gitTools 'ssh-keygen.exe'))
      {
        $savedPath = $env:PATH
        $env:PATH = "$gitTools;$savedPath"
        try { $output = (Kpp @('publish', '--store', (Join-Path $root 'store-git'), '--key', $key, '--no-server')) -join "`n" }
        finally { $env:PATH = $savedPath }
        if ($code -ne 0 -or $output -notmatch 'kpp: published greet 1\.2\.0#0 ') { Fail "kpp publish with Git's ssh-keygen: exit $code`n$output" }
      }
      else { "skip project: kpp publish with Git's ssh-keygen: none in $gitTools" }
    }

    # A release comes after the last one, and a revision takes nothing away unless --breaking says a kpp change forced it.
    $output = Publish
    if ($code -ne 1 -or $output -notmatch 'has greet 1\.2\.0#0, and a release comes after the last one: 1\.2\.0#0 is published') { Fail "greet 1.2.0 again: exit $code`n$output" }
    Set-Content 'build.kpp' (GreetBuild -version '1.1.0')
    $output = Publish
    if ($code -ne 1 -or $output -notmatch '1\.1\.0#0 is older') { Fail "greet 1.1.0 after 1.2.0: exit $code`n$output" }
    Set-Content 'build.kpp' (GreetBuild -more "  greet.revision = 1;`n")
    Set-Content (Join-Path 'src' 'greet.kpp') "std::String greeting(std::StringView name) { return std::toString(`"hello `", name); }"
    $output = Publish
    if ($code -ne 1 -or $output -notmatch 'greet 1\.2\.0#1 takes away what its revision 0 has: the option loud is gone') { Fail "greet 1.2.0#1 without loud: exit $code`n$output" }
    $output = Publish @('--breaking')
    if ($code -ne 0 -or $output -notmatch 'kpp: published greet 1\.2\.0#1' -or (Releases)[1].breaking -ne $true) { Fail "greet 1.2.0#1 --breaking: exit $code`n$output" }

    # Refused before anything is built: a name that is no registry name, a use() by a path, no licence, a key not Ed25519.
    Set-Content 'build.kpp' (GreetBuild -name 'Greet2' -version '1.3.0')
    $output = Publish
    if ($code -ne 1 -or $output -notmatch 'cannot be published under its name: a registry name is lowercase letters') { Fail "a library named Greet2: exit $code`n$output" }
    Set-Content 'build.kpp' (GreetBuild -version '1.3.0' -more "  greet.use(`"other`", local(`"../other`"));`n")
    New-Item -ItemType Directory -Force (Join-Path $root (Join-Path 'other' 'src')) | Out-Null
    Set-Content (Join-Path $root (Join-Path 'other' 'build.kpp')) "void build(Project& project)`n{`n  Library& other = project.library(`"other`");`n  other.version = `"1.0.0`";`n}"
    Set-Content (Join-Path $root (Join-Path 'other' (Join-Path 'src' 'other.kpp'))) 'i32 otherValue() { return 1; }'
    $output = Publish
    if ($code -ne 1 -or $output -notmatch 'uses other by local\("\.\./other"\), which its users do not have') { Fail "a library using another by its path: exit $code`n$output" }
    Set-Content 'build.kpp' (GreetBuild -version '1.3.0')
    Move-Item 'LICENSE' (Join-Path $root 'moved.txt')
    $output = Publish
    if ($code -ne 1 -or $output -notmatch 'has no LICENSE, LICENCE or COPYING file at its top') { Fail "a library without a licence: exit $code`n$output" }
    Move-Item (Join-Path $root 'moved.txt') 'LICENSE'
    Set-Content (Join-Path 'src' 'helper.dll') 'MZ'
    $output = Publish
    if ($code -ne 1 -or $output -notmatch 'src/helper\.dll is a prebuilt binary') { Fail "a library with a .dll: exit $code`n$output" }
    Remove-Item (Join-Path 'src' 'helper.dll')
    $rsa = Join-Path $root 'rsa'
    if ($onWindows)
    {
      cmd /c "ssh-keygen -q -t rsa -b 2048 -N `"`" -f `"$rsa`"" | Out-Null
      icacls $rsa /inheritance:r /grant:r "$($env:USERNAME):F" | Out-Null
    }
    else { ssh-keygen -q -t rsa -b 2048 -N '' -f $rsa | Out-Null }
    $output = (Kpp @('publish', '--store', $store, '--key', $rsa, '--no-server')) -join "`n"
    if ($code -ne 1 -or $output -notmatch 'is a \(RSA\) key, and kpp.net takes Ed25519 keys') { Fail "a release signed with an RSA key: exit $code`n$output" }
    # Refused after the tests: one that fails. The store keeps its two releases.
    Set-Content (Join-Path 'tests' 'greetTest.kpp') "test greetsByName`n{`n  check(greeting(`"kpp`") == `"hi kpp`");`n}"
    $output = Publish
    if ($code -ne 1 -or $output -notmatch 'the tests of greet failed' -or @(Releases).Count -ne 2) { Fail "greet 1.3.0 with a failing test: exit $code`n$output" }
  }
  finally { Pop-Location }

  # targets(): a library for a Mac alone, used by a program built for this platform.
  $app = Join-Path $root 'app'
  New-Item -ItemType Directory -Force (Join-Path $app 'src'), (Join-Path $app (Join-Path 'libraries' (Join-Path 'maconly' 'src'))) | Out-Null
  Push-Location $app
  try
  {
    Set-Content 'build.kpp' "void build(Project& project)`n{`n  project.executable(`"app`", {`"src`"});`n  project.use(`"maconly`");`n}"
    Set-Content (Join-Path 'src' 'main.kpp') "i32 main()`n{`n  return maconly::value();`n}"
    Set-Content (Join-Path 'libraries' (Join-Path 'maconly' 'build.kpp')) "void build(Project& project)`n{`n  Library& l = project.library(`"maconly`");`n  l.version = `"1.0.0`";`n  l.targets({Platform::Mac});`n}"
    Set-Content (Join-Path 'libraries' (Join-Path 'maconly' (Join-Path 'src' 'value.kpp'))) 'i32 value() { return 0; }'
    $output = (Kpp @('--no-server')) -join "`n"
    $platform = if ($onWindows) { 'windows' } elseif ($IsMacOS) { 'mac' } else { 'linux' }
    if ($platform -ne 'mac' -and ($code -ne 1 -or $output -notmatch "app \(debug\) is built for $platform, and the library maconly it uses supports mac \(targets\(\) in its build.kpp\)"))
    { Fail "a library for a Mac in a program for $platform`: exit $code`n$output" }
    # use(NAME, Platform): maconly in a Mac's builds alone, with macdep, which it uses (a Mac's alone too), and here in
    # this platform's. A build for this platform leaves maconly and macdep out, their sources (which do not compile)
    # and maconly's system library (which no platform has), and has here.
    if ($platform -ne 'mac')
    {
      $name = if ($onWindows) { 'Windows' } else { 'Linux' }
      foreach ($library in 'macdep', 'here') { New-Item -ItemType Directory -Force (Join-Path 'libraries' (Join-Path $library 'src')) | Out-Null }
      Set-Content 'build.kpp' ("void build(Project& project)`n{`n  project.executable(`"app`", {`"src`"});`n  project.use(`"maconly`", Platform::Mac);`n" +
                               "  project.use(`"here`", Platform::$name);`n}")
      Set-Content (Join-Path 'src' 'main.kpp') "i32 main()`n{`n  return here::value();`n}"
      Set-Content (Join-Path 'libraries' (Join-Path 'maconly' 'build.kpp')) ("void build(Project& project)`n{`n  Library& l = project.library(`"maconly`");`n" +
                                                                            "  l.version = `"1.0.0`";`n  l.targets({Platform::Mac});`n  l.use(`"macdep`");`n" +
                                                                            "  l.systemLibrary(`"nosuchlibrary`");`n}")
      Set-Content (Join-Path 'libraries' (Join-Path 'maconly' (Join-Path 'src' 'value.kpp'))) 'i32 value() { return macdep::value() + notDeclared; }'
      Set-Content (Join-Path 'libraries' (Join-Path 'macdep' 'build.kpp')) ("void build(Project& project)`n{`n  Library& l = project.library(`"macdep`");`n" +
                                                                           "  l.version = `"1.0.0`";`n  l.targets({Platform::Mac});`n}")
      Set-Content (Join-Path 'libraries' (Join-Path 'macdep' (Join-Path 'src' 'value.kpp'))) 'i32 value() { return notDeclaredEither; }'
      Set-Content (Join-Path 'libraries' (Join-Path 'here' 'build.kpp')) "void build(Project& project)`n{`n  Library& l = project.library(`"here`");`n  l.version = `"1.0.0`";`n}"
      Set-Content (Join-Path 'libraries' (Join-Path 'here' (Join-Path 'src' 'value.kpp'))) 'i32 value() { return 0; }'
      $output = (Kpp @('--no-server', 'app', '--run')) -join "`n"
      if ($code -ne 0) { Fail "use(NAME, Platform): maconly for a Mac and here for $platform, in a build for $platform`: exit $code`n$output" }
    }
  }
  finally { Pop-Location }
}
# For the registry's and the copies' sections: a maintainer's key (NewTestKey), libraries' releases published into a
# store (PublishLibrary: a library's directory $root/lib-NAME with its build.kpp and more of it, a source file, a test
# and a licence, its release published into $store, signed with $key), a project using them (SetApp), its build.lock
# (LockOf).
function NewTestKey([string]$root)
{
  $key = Join-Path $root 'key'
  if ($env:OS -eq 'Windows_NT')
  {
    cmd /c "ssh-keygen -q -t ed25519 -N `"`" -C tester -f `"$key`"" | Out-Null
    icacls $key /inheritance:r /grant:r "$($env:USERNAME):F" | Out-Null
  }
  else { ssh-keygen -q -t ed25519 -N '' -C tester -f $key | Out-Null }
  return $key
}
function PublishLibrary([string]$name, [string]$version, [string]$more, [string]$source, [string[]]$options = @())
{
  $directory = Join-Path $root "lib-$name"
  New-Item -ItemType Directory -Force (Join-Path $directory 'src'), (Join-Path $directory 'tests') | Out-Null
  Set-Content (Join-Path $directory 'build.kpp') ("void build(Project& project)`n{`n  Library& l = project.library(`"$name`");`n  l.version = `"$version`";`n" +
                                                   "  l.license = `"MIT`";`n  l.test(`"tests`");`n$more}")
  Set-Content (Join-Path $directory (Join-Path 'src' "$name.kpp")) $source
  Set-Content (Join-Path $directory (Join-Path 'tests' 'runs.kpp')) "test runs`n{`n  check(true);`n}"
  Set-Content (Join-Path $directory 'LICENSE') 'MIT License, a test library'
  Push-Location $directory
  try { $output = (Kpp (@('publish', '--store', $store, '--key', $key, '--no-server') + $options)) -join "`n" }
  finally { Pop-Location }
  if ($code -ne 0) { Fail "kpp publish of $name $version`: exit $code`n$output" }
}
function SetApp([string]$app, [string]$uses, [string]$main)
{
  New-Item -ItemType Directory -Force (Join-Path $app 'src') | Out-Null
  Set-Content (Join-Path $app 'build.kpp') "void build(Project& project)`n{`n  project.executable(`"app`", {`"src`"});`n$uses}"
  Set-Content (Join-Path $app (Join-Path 'src' 'main.kpp')) "i32 main()`n{`n  std::println($main);`n  return 0;`n}"
}
function LockOf([string]$app)
{
  $file = Join-Path $app 'build.lock'
  if (Test-Path $file) { return [IO.File]::ReadAllText($file) }
  return ''
}

# The registry's libraries in a build (docs/build.md, "build.lock and the copies"): a project using libraries of a
# store in a directory (--registry DIR; kpp publish --store writes it), build.lock written with each release, the
# releases taken from kpp's cache (KPP_LIBRARY_CACHE here) with no store after that, minimal version selection,
# --locked, a copy in libraries/, a store whose archives are deflated (as tree_hash.py packs them), a yanked release,
# a damaged store and a damaged build.lock. Written to run on Linux too (pwsh project.ps1 -KppExe compiler/build/kpp
# -Section registry).
if (Run 'registry')
{
  $onWindows = $env:OS -eq 'Windows_NT'
  $python = if ($onWindows) { 'python' } else { 'python3' }
  $root = Join-Path $work 'registry'
  $store = Join-Path $root 'store'
  $env:KPP_LIBRARY_CACHE = Join-Path $root 'cache'
  New-Item -ItemType Directory -Force $root | Out-Null
  $key = NewTestKey $root
  foreach ($version in '1.0.0', '1.1.0', '1.2.0')
  { PublishLibrary 'greet' $version '' "std::String greeting(std::StringView name) { return std::toString(`"hello `", name, `" ($version)`"); }" }
  PublishLibrary 'shout' '1.0.0' "  l.use(`"greet`", `"1.1`");`n" 'std::String shouted(std::StringView name) { return std::toString(greet::greeting(name), "!"); }' @('--registry', $store)
  $python1 = Join-Path $root 'deflate.py'
  # A copy of a store whose archives are deflated (the files, and so the tree hashes, the same) and whose greet 1.2.0 is yanked.
  Set-Content $python1 @'
import hashlib, io, json, os, sys, zipfile
store = sys.argv[1]
for name in ('greet', 'shout'):
    path = os.path.join(store, 'index', name + '.json')
    with open(path, encoding='utf-8') as f:
        index = json.load(f)
    for r in index['releases']:
        archive = os.path.join(store, *r['archive'].split('/'))
        with zipfile.ZipFile(archive) as z:
            files = [(i, z.read(i)) for i in z.infolist()]
        out = io.BytesIO()
        with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
            for info, data in files:
                info.compress_type = zipfile.ZIP_DEFLATED
                z.writestr(info, data)
        with open(archive, 'wb') as f:
            f.write(out.getvalue())
        r['archive_sha256'] = hashlib.sha256(out.getvalue()).hexdigest()
        r['size'] = len(out.getvalue())
        if name == 'greet' and r['version'] == '1.2.0':
            r['yanked'] = 'a bug'
    with open(path, 'w', encoding='utf-8') as f:
        json.dump(index, f, indent=2)
'@
  $app = Join-Path $root 'app'
  $lock = Join-Path $app 'build.lock'
  SetApp $app "  project.use(`"greet`", `"1.0`");`n  project.use(`"shout`");`n" 'shout::shouted("kpp")'
  Push-Location $app
  try
  {
    $output = (Kpp @('--no-server', '--registry')) -join "`n"
    if ($code -ne 2 -or $output -notmatch '--registry needs a registry: an https:// URL, or the directory of a store') { Fail "--registry without a directory: exit $code`n$output" }
    $output = (Kpp @('--no-server', 'app', '--run')) -join "`n"
    if ($code -ne 1 -or $output -notmatch 'the library greet is neither in .* nor among kpp''s own libraries .*, and no registry is given: --registry URL names one over HTTPS, --registry DIR a store in a directory')
    { Fail "a registry library and no registry: exit $code`n$output" }
    # The first build: greet 1.1.0, the lowest release at or after the highest minimum (shout's 1.1, the project's 1.0).
    $output = (Kpp @('--no-server', '--registry', $store, 'app', '--run')) -join "`n"
    $text = LockOf $app
    if ($code -ne 0 -or $output -notmatch 'kpp: build\.lock: added greet 1\.1\.0#0 \(sha256-tree:[0-9a-f]{12}' -or $output -notmatch 'kpp: build\.lock: added shout 1\.0\.0#0' -or
        $output -notmatch 'hello kpp \(1\.1\.0\)!' -or $output -match 'greet 1\.0\.0' -or $output -notmatch 'kpp: unpacked shout 1\.0\.0#0 from ' -or
        $text -notmatch '(?m)^greet  1\.1\.0#0  sha256-tree:[0-9a-f]{64}  file:///\S*/store/$' -or $text -notmatch '(?m)^shout  1\.0\.0#0  sha256-tree:[0-9a-f]{64}  file:///\S*/store/$')
    { Fail "the first build with --registry: exit $code`n$output`n$text" }
    # Then from the cache alone, with no store, and --locked: nothing changes.
    Rename-Item $store 'store-moved'
    $output = (Kpp @('--no-server', '--locked', 'app', '--run')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'hello kpp \(1\.1\.0\)!' -or $output -match 'build\.lock:|unpacked' -or (LockOf $app) -ne $text) { Fail "a build from kpp's cache: exit $code`n$output" }
    Rename-Item (Join-Path $root 'store-moved') 'store'
    # A higher minimum moves the lock, but not under --locked; build.lock names the store.
    SetApp $app "  project.use(`"greet`", `"1.2`");`n  project.use(`"shout`");`n" 'shout::shouted("kpp")'
    $output = (Kpp @('--no-server', '--locked')) -join "`n"
    if ($code -ne 1 -or $output -notmatch "the build's registry libraries are not build\.lock's, and --locked keeps it as it is" -or
        $output -notmatch 'moved greet from 1\.1\.0#0 to 1\.2\.0#0' -or (LockOf $app) -ne $text) { Fail "a higher minimum under --locked: exit $code`n$output" }
    $output = (Kpp @('--no-server', 'app', '--run')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'kpp: build\.lock: moved greet from 1\.1\.0#0 to 1\.2\.0#0' -or $output -notmatch 'hello kpp \(1\.2\.0\)!')
    { Fail "a higher minimum: exit $code`n$output" }
    # A copy in libraries/ that build.lock records is built as it is, changed; gone, the release is used again; without
    # its line in build.lock, it is the project's own library, and the line goes.
    $copy = Join-Path $app (Join-Path 'libraries' 'greet')
    New-Item -ItemType Directory -Force (Join-Path $copy 'src') | Out-Null
    Copy-Item (Join-Path $root (Join-Path 'lib-greet' 'build.kpp')) $copy
    Set-Content (Join-Path $copy (Join-Path 'src' 'greet.kpp')) 'std::String greeting(std::StringView name) { return std::toString("hello ", name, " (1.2.0, changed)"); }'
    [IO.File]::WriteAllText($lock, ((LockOf $app) -replace '(?m)^(greet .*)$', '$1  libraries/greet'))
    $text = LockOf $app
    $output = (Kpp @('--no-server', '--locked', 'app', '--run')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'hello kpp \(1\.2\.0, changed\)!' -or (LockOf $app) -ne $text) { Fail "the copy in libraries/greet: exit $code`n$output" }
    Move-Item $copy (Join-Path $root 'greet-moved')
    $output = (Kpp @('--no-server', 'app', '--run')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'kpp: build\.lock: greet 1\.2\.0#0 is taken from the registry again: its copy libraries/greet is gone' -or
        $output -notmatch 'hello kpp \(1\.2\.0\)!') { Fail "the copy gone: exit $code`n$output" }
    Move-Item (Join-Path $root 'greet-moved') $copy
    $output = (Kpp @('--no-server', 'app', '--run')) -join "`n"
    if ($code -ne 0 -or $output -notmatch "kpp: build\.lock: removed greet 1\.2\.0#0 \(the project's libraries/greet is used\)" -or
        $output -notmatch 'changed\)!' -or (LockOf $app) -match '(?m)^greet ') { Fail "libraries/greet without its line: exit $code`n$output" }
    Remove-Item -Recurse -Force (Join-Path $app 'libraries')
    # A line that is not build.lock's form; a line no build uses goes.
    $text = LockOf $app
    [IO.File]::WriteAllText($lock, ($text -replace '1\.0\.0#0', '1.0.0'))
    $output = (Kpp @('--no-server', '--registry', $store)) -join "`n"
    if ($code -ne 1 -or $output -notmatch 'build\.lock:3: error: 1\.0\.0 is not a release''s VERSION#REVISION') { Fail "a damaged build.lock: exit $code`n$output" }
    [IO.File]::WriteAllText($lock, $text)
    SetApp $app "  project.use(`"greet`", `"1.2`");`n" 'greet::greeting("kpp")'
    $output = (Kpp @('--no-server', '--registry', $store, 'app', '--run')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'kpp: build\.lock: added greet 1\.2\.0#0' -or $output -notmatch 'kpp: build\.lock: removed shout 1\.0\.0#0 \(no longer taken from the registry\)' -or
        $output -notmatch 'hello kpp \(1\.2\.0\)' -or (LockOf $app) -match '(?m)^shout ') { Fail "a line no build uses: exit $code`n$output" }
    # A use for another platform's builds alone (use(NAME, Platform)): this platform's build leaves the library out, and
    # build.lock pins its release all the same.
    $other = if ($IsMacOS) { 'FreeBSD' } else { 'Mac' }
    SetApp $app "  project.use(`"greet`", `"1.2`");`n  project.use(`"shout`", Platform::$other);`n" 'greet::greeting("kpp")'
    $output = (Kpp @('--no-server', '--registry', $store, 'app', '--run')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'kpp: build\.lock: added shout 1\.0\.0#0' -or $output -notmatch 'hello kpp \(1\.2\.0\)' -or
        (LockOf $app) -notmatch '(?m)^shout  1\.0\.0#0 ') { Fail "use(`"shout`", Platform::$other): exit $code`n$output" }
  }
  finally { Pop-Location }

  # A store whose archives are deflated, its greet 1.2.0 yanked: a use() with no minimum takes the newest release
  # that is not yanked; build.lock's yanked release is still built, with a word.
  $deflated = Join-Path $root 'deflated'
  Copy-Item -Recurse $store $deflated
  & $python -I $python1 $deflated
  $env:KPP_LIBRARY_CACHE = Join-Path $root 'cache2'
  $app2 = Join-Path $root 'app2'
  SetApp $app2 "  project.use(`"greet`");`n" 'greet::greeting("kpp")'
  Push-Location $app2
  try
  {
    $output = (Kpp @('--no-server', '--registry', $deflated, 'app', '--run')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'kpp: build\.lock: added greet 1\.1\.0#0' -or $output -notmatch 'kpp: unpacked greet 1\.1\.0#0 from ' -or $output -notmatch 'hello kpp \(1\.1\.0\)')
    { Fail "a deflated store with greet 1.2.0 yanked: exit $code`n$output" }
    $index = Get-Content (Join-Path $deflated (Join-Path 'index' 'greet.json')) -Raw | ConvertFrom-Json
    $yanked = @($index.releases | Where-Object { $_.version -eq '1.2.0' })[0].tree
    [IO.File]::WriteAllText((Join-Path $app2 'build.lock'), ((LockOf $app2) -replace '1\.1\.0#0  sha256-tree:[0-9a-f]{64}', "1.2.0#0  $yanked"))
    $env:KPP_LIBRARY_CACHE = Join-Path $root 'cache3'
    $output = (Kpp @('--no-server', '--locked', 'app', '--run')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'kpp: greet 1\.2\.0#0, which build\.lock names, is yanked: a bug' -or $output -notmatch 'hello kpp \(1\.2\.0\)')
    { Fail "build.lock's yanked release: exit $code`n$output" }
    # The store build.lock names is gone, and the release is not in the cache.
    Rename-Item $deflated 'deflated-moved'
    $env:KPP_LIBRARY_CACHE = Join-Path $root 'cache4'
    $output = (Kpp @('--no-server')) -join "`n"
    if ($code -ne 1 -or $output -notmatch 'deflated is no store: it has no index/') { Fail "build.lock's store gone: exit $code`n$output" }
    Rename-Item (Join-Path $root 'deflated-moved') 'deflated'
  }
  finally { Pop-Location }

  # A damaged store: an archive replaced by another (its SHA-256 is not the index's), then the index changed to match
  # it (the files are not the release's tree).
  $damaged = Join-Path $root 'damaged'
  Copy-Item -Recurse $store $damaged
  $index = Join-Path $damaged (Join-Path 'index' 'greet.json')
  $releases = @((Get-Content $index -Raw | ConvertFrom-Json).releases)
  Copy-Item -Force (Join-Path $damaged $releases[1].archive) (Join-Path $damaged $releases[0].archive)
  $env:KPP_LIBRARY_CACHE = Join-Path $root 'cache5'
  $app3 = Join-Path $root 'app3'
  SetApp $app3 "  project.use(`"greet`", `"1.0`");`n" 'greet::greeting("kpp")'
  Push-Location $app3
  try
  {
    $output = (Kpp @('--no-server', '--registry', $damaged)) -join "`n"
    if ($code -ne 1 -or $output -notmatch 'is not the archive the store''s index names for greet 1\.0\.0#0 \(its SHA-256 differs\): the store is damaged')
    { Fail "an archive that is not the index's: exit $code`n$output" }
    $sha = (Get-FileHash -Algorithm SHA256 (Join-Path $damaged $releases[0].archive)).Hash.ToLower()
    $text = [IO.File]::ReadAllText($index)
    [IO.File]::WriteAllText($index, ([regex]'"archive_sha256": "[0-9a-f]{64}"').Replace($text, "`"archive_sha256`": `"$sha`"", 1))
    $output = (Kpp @('--no-server', '--registry', $damaged)) -join "`n"
    if ($code -ne 1 -or $output -notmatch 'unpacks to the tree sha256-tree:[0-9a-f]{64}, and greet 1\.0\.0#0 is sha256-tree:[0-9a-f]{64}: the store is damaged' -or (Test-Path 'build.lock'))
    { Fail "an archive that is not the release: exit $code`n$output" }
  }
  finally { Pop-Location }
}
# A registry over HTTPS (docs/build.md, "A registry over HTTPS"): tests/registry_https.py serves a store as kpp.net's
# Apache does and stands in for registry.cgi's publish. A build downloads its libraries from it (build.lock names its
# URL), kpp's cache serves the next build with no request, an empty cache is filled again, kpp update reads the index
# again; kpp publish sends a release (its fields, archive and signature as received) and shows the registry's answer or
# its refusal. Then what kpp refuses or reports: http://, a site that is no registry, a redirect, a registry that takes
# no releases, a certificate curl does not trust, a server that is gone. On Windows it runs Windows' own curl, which
# ignores CURL_CA_BUNDLE (kpp passes it as --cacert). Written to run on Linux too (pwsh project.ps1 -KppExe
# compiler/build/kpp -Section https).
if (Run 'https')
{
  $onWindows = $env:OS -eq 'Windows_NT'
  $python = if ($onWindows) { 'python' } else { 'python3' }
  $treeHash = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot (Join-Path '..' (Join-Path '..' (Join-Path 'kppnet' (Join-Path 'registry' 'tree_hash.py'))))))
  $root = Join-Path $work 'https'
  $site = Join-Path $root 'site'
  $store = Join-Path $site 'registry'
  $env:KPP_LIBRARY_CACHE = Join-Path $root 'cache'
  New-Item -ItemType Directory -Force $site | Out-Null
  $key = NewTestKey $root
  # The server's certificate, and another one, which curl trusts through CURL_CA_BUNDLE.
  $openssl = (Get-Command openssl -ErrorAction SilentlyContinue).Source
  if (-not $openssl -and $onWindows) { $openssl = Join-Path $env:ProgramFiles (Join-Path 'Git' (Join-Path 'usr' (Join-Path 'bin' 'openssl.exe'))) }
  $env:MSYS_NO_PATHCONV = '1' # (Git's openssl: -subj /CN=... as it is)
  $ErrorActionPreference = 'Continue'
  foreach ($name in 'server', 'other')
  {
    & $openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 2 -subj /CN=localhost -addext subjectAltName=DNS:localhost `
      -keyout (Join-Path $root "$name-key.pem") -out (Join-Path $root "$name.pem") 2>&1 | Out-Null
  }
  $ErrorActionPreference = 'Stop'
  $log = Join-Path $root 'requests.txt'
  $answer = Join-Path $root 'answer.txt'
  $portFile = Join-Path $root 'port.txt'
  $server = Start-Process $python -ArgumentList '-I', "`"$(Join-Path $PSScriptRoot 'registry_https.py')`"", "`"$site`"", "`"$(Join-Path $root 'server.pem')`"",
                                                 "`"$(Join-Path $root 'server-key.pem')`"", "`"$log`"", "`"$answer`"", "`"$portFile`"" `
              -RedirectStandardError (Join-Path $root 'server-errors.txt') -PassThru -NoNewWindow
  for ($i = 0; $i -lt 200 -and -not (Test-Path $portFile); $i++) { Start-Sleep -Milliseconds 50 }
  $port = if (Test-Path $portFile) { (Get-Content $portFile -Raw).Trim() } else { '' }
  $env:CURL_CA_BUNDLE = Join-Path $root 'server.pem'
  $env:NO_PROXY = if ($env:NO_PROXY) { "localhost,$env:NO_PROXY" } else { 'localhost' }
  if (-not $onWindows) { $env:no_proxy = if ($env:no_proxy) { "localhost,$env:no_proxy" } else { 'localhost' } }
  # (Windows' own curl checks revocation only where a certificate names a list, as kpp asks it to with CURL_CA_BUNDLE:
  # the test's names none.)
  if ($onWindows) { $env:PATH = "$(Join-Path $env:SystemRoot 'System32');$env:PATH" }
  $url = "https://localhost:$port/registry/"
  $quoted = [regex]::Escape($url)
  function Requests() { if (Test-Path $log) { return @(Get-Content $log) } return @() }
  function RequestsSince([int]$count) { return @(Requests | Select-Object -Skip $count) -join "`n" }
  $app = Join-Path $root 'app'
  try
  {
    if (-not $port) { throw "registry_https.py did not start: $(Get-Content (Join-Path $root 'server-errors.txt') -Raw)" }
    PublishLibrary 'greet' '1.0.0' '' 'std::String greeting(std::StringView name) { return std::toString("hello ", name, " (1.0.0)"); }'
    SetApp $app "  project.use(`"greet`", `"1.0`");`n" 'greet::greeting("kpp")'
    Push-Location $app
    try
    {
      # The first build downloads the registry's config.json, greet's index and the release's archive, once each.
      $before = (Requests).Count
      $output = (Kpp @('--no-server', '--registry', $url, 'app', '--run')) -join "`n"
      $asked = RequestsSince $before
      if ($code -ne 0 -or $output -notmatch 'hello kpp \(1\.0\.0\)' -or $output -notmatch 'kpp: build\.lock: added greet 1\.0\.0#0' -or
          (LockOf $app) -notmatch "greet  1\.0\.0#0  sha256-tree:[0-9a-f]{64}  $quoted`n" -or
          $asked -notmatch '^GET /registry/index/config\.json 200\nGET /registry/index/greet\.json 200\nGET /registry/archives/[0-9a-f]{2}/[0-9a-f]{64}\.zip 200$')
      { Fail "a build from a registry over HTTPS: exit $code`n$output`n$(LockOf $app)`nrequests:`n$asked" }
      # The next build takes the release from kpp's cache, and asks nothing.
      $before = (Requests).Count
      $output = (Kpp @('--no-server', 'app', '--run')) -join "`n"
      if ($code -ne 0 -or $output -notmatch 'hello kpp \(1\.0\.0\)' -or (Requests).Count -ne $before)
      { Fail "the build after: exit $code`n$output`nrequests:`n$(RequestsSince $before)" }
      # An empty cache: build.lock's URL, downloaded again.
      $env:KPP_LIBRARY_CACHE = Join-Path $root 'cache2'
      $before = (Requests).Count
      $output = (Kpp @('--no-server', '--locked', 'app', '--run')) -join "`n"
      if ($code -ne 0 -or $output -notmatch 'hello kpp \(1\.0\.0\)' -or (RequestsSince $before) -notmatch 'GET /registry/archives/')
      { Fail "build.lock's release into an empty cache: exit $code`n$output`nrequests:`n$(RequestsSince $before)" }
      # kpp update reads the index again.
      PublishLibrary 'greet' '1.1.0' '' 'std::String greeting(std::StringView name) { return std::toString("hello ", name, " (1.1.0)"); }'
      $output = (Kpp @('update')) -join "`n"
      $built = (Kpp @('--no-server', 'app', '--run')) -join "`n"
      if ($code -ne 0 -or $built -notmatch 'hello kpp \(1\.1\.0\)' -or (LockOf $app) -notmatch "greet  1\.1\.0#0  sha256-tree:[0-9a-f]{64}  $quoted`n")
      { Fail "kpp update from a registry over HTTPS: exit $code`n$output`n$built`n$(LockOf $app)" }
    }
    finally { Pop-Location }

    # kpp publish to the registry: config.json's publish URL gets the release, its archive and its signature.
    [IO.File]::WriteAllText((Join-Path $store (Join-Path 'index' 'config.json')),
                            "{`"format`": 1, `"hash`": `"sha256-tree`", `"archives`": `"archives/`", `"publish`": `"https://localhost:$port/registry.cgi/publish`"}`n")
    $library = Join-Path $root 'lib-greet'
    Push-Location $library
    try
    {
      Set-Content 'build.kpp' ((Get-Content 'build.kpp' -Raw) -replace '1\.1\.0', '1.2.0').TrimEnd()
      [IO.File]::WriteAllText($answer, "200`npublished greet 1.2.0#0 by tester`n")
      $before = (Requests).Count
      $output = (Kpp @('publish', '--registry', $url, '--key', $key, '--no-server')) -join "`n"
      $tree = if ($output -match "kpp: sending greet 1\.2\.0#0 \((sha256-tree:[0-9a-f]{64})\) to https://localhost:$port/registry\.cgi/publish") { $Matches[1] } else { '' }
      if ($code -ne 0 -or -not $tree -or $output -notmatch "kpp: $quoted`: published greet 1\.2\.0#0 by tester" -or
          (RequestsSince $before) -notmatch 'POST /registry\.cgi/publish 200')
      { Fail "kpp publish to a registry over HTTPS: exit $code`n$output`nrequests:`n$(RequestsSince $before)" }
      else
      {
        $posted = Join-Path $site (Join-Path 'posted' '1')
        $release = Get-Content (Join-Path $posted 'release') -Raw | ConvertFrom-Json
        if ($release.name -ne 'greet' -or $release.version -ne '1.2.0' -or $release.revision -ne 0 -or $release.tree -ne $tree -or $release.license -ne 'MIT' -or
            $release.archive -or $release.publisher -or $release.published)
        { Fail "the release kpp publish sent:`n$(Get-Content (Join-Path $posted 'release') -Raw)" }
        $unpacked = Join-Path $root 'unpacked'
        & $python -I -c "import sys, zipfile; zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])" (Join-Path $posted 'archive') $unpacked
        $hashed = @(& $python -I $treeHash hash $unpacked)[-1]
        if ($hashed -ne $tree) { Fail "tree_hash.py hashes the archive kpp publish sent to $hashed, and kpp to $tree" }
        $message = Join-Path $root 'message.txt'
        [IO.File]::WriteAllText($message, "kpp release 1`nname greet`nversion 1.2.0`nrevision 0`ntree $tree`n")
        $allowed = Join-Path $root 'allowed_signers'
        [IO.File]::WriteAllText($allowed, "tester $((Get-Content "$key.pub" -Raw).Trim())`n")
        $signature = Join-Path $posted 'signature'
        $checked = if ($onWindows) { cmd /c "ssh-keygen -Y verify -f `"$allowed`" -I tester -n kpp-release -s `"$signature`" < `"$message`" 2>&1" }
                   else { sh -c "ssh-keygen -Y verify -f '$allowed' -I tester -n kpp-release -s '$signature' < '$message' 2>&1" }
        if ("$checked" -notmatch 'Good "kpp-release" signature for tester') { Fail "the signature kpp publish sent: $checked" }
      }
      # The registry's refusal, its "error: " left out; and one kpp sees itself in the index, before it sends anything.
      [IO.File]::WriteAllText($answer, "403`nerror: the key SHA256:x is no maintainer's on kpp.net`n")
      $output = (Kpp @('publish', '--registry', $url, '--key', $key, '--no-server')) -join "`n"
      if ($code -ne 1 -or $output -notmatch "https://localhost:$port/registry\.cgi/publish refused greet 1\.2\.0#0 \(HTTP 403\): the key SHA256:x is no maintainer's on kpp\.net")
      { Fail "a release the registry refuses: exit $code`n$output" }
      # A registry that keeps the release back until the code it mailed its publisher confirms it (kpp-publish:
      # pending): kpp prints its answer, and with input from a pipe it asks for no code. kpp publish --confirm sends the
      # code, a line of stdin, to the publish URL's /confirm with the library's name; a refusal ends it, as no code does.
      function LastPosted() { return Join-Path $site (Join-Path 'posted' "$((Get-ChildItem (Join-Path $site 'posted') | ForEach-Object { [int]$_.Name } | Measure-Object -Maximum).Maximum)") }
      # A field as it was sent: its bytes as UTF-8, a byte order mark kept (ReadAllText would drop one). NotSent compares
      # it ordinally, as -ne, culture-aware, takes "\uFEFF123456" for "123456".
      function PostedField([string]$name) { $f = Join-Path (LastPosted) $name; if (Test-Path $f) { return [Text.Encoding]::UTF8.GetString([IO.File]::ReadAllBytes($f)) } return $null }
      function NotSent([string]$name, [string]$value) { return -not [string]::Equals((PostedField $name), $value, [StringComparison]::Ordinal) }
      [IO.File]::WriteAllText($answer, "200 kpp-publish: pending`nkpp.net keeps greet 1.2.0#0 back until tester confirms it with the code kpp.net mailed`n")
      $before = (Requests).Count
      $output = (KppInput @('') @('publish', '--registry', $url, '--key', $key, '--no-server')) -join "`n"
      if ($code -ne 0 -or $output -notmatch "kpp: $quoted`: kpp\.net keeps greet 1\.2\.0#0 back until tester confirms it" -or
          (RequestsSince $before) -notmatch 'POST /registry\.cgi/publish 200' -or (RequestsSince $before) -match 'confirm')
      { Fail "a release the registry keeps back: exit $code`n$output`nrequests:`n$(RequestsSince $before)" }
      [IO.File]::WriteAllText("$answer-confirm", "200`npublished greet 1.2.0#0 by tester`n")
      $before = (Requests).Count
      $output = (KppInput @('123456') @('publish', '--confirm', '--registry', $url, '--no-server')) -join "`n"
      if ($code -ne 0 -or $output -notmatch "kpp: $quoted`: published greet 1\.2\.0#0 by tester" -or
          (RequestsSince $before) -notmatch 'POST /registry\.cgi/publish/confirm 200' -or (NotSent 'name' 'greet') -or (NotSent 'code' '123456'))
      { Fail "kpp publish --confirm: exit $code`n$output`nrequests:`n$(RequestsSince $before)`nname $(PostedField 'name'), code $(PostedField 'code')" }
      # A byte order mark before the code is no part of it: Windows PowerShell 5.1 pipes one when the console's code page
      # is 65001 (the tests here meet it on such a console); elsewhere it comes from a file, byte for byte, through sh.
      if (-not $onWindows)
      {
        $marked = Join-Path $root 'marked-code.txt'
        [IO.File]::WriteAllBytes($marked, [byte[]](@(0xEF, 0xBB, 0xBF) + [Text.Encoding]::ASCII.GetBytes("123457`n")))
        $output = sh -c "'$KppExe' publish greet --confirm --registry '$url' < '$marked' 2>&1"
        if ($LASTEXITCODE -ne 0 -or (NotSent 'code' '123457'))
        { Fail "kpp publish --confirm, a byte order mark before the code: exit $LASTEXITCODE`n$($output -join "`n")`ncode $(PostedField 'code')" }
      }
      [IO.File]::WriteAllText("$answer-confirm", "403`nerror: that is not the code kpp.net mailed for greet 1.2.0#0 (4 tries left)`n")
      $output = (KppInput @('111111') @('publish', 'greet', '--confirm', '--registry', $url)) -join "`n"
      if ($code -ne 1 -or $output -notmatch "registry\.cgi/publish/confirm refused the code for greet \(HTTP 403\): that is not the code kpp\.net mailed for greet 1\.2\.0#0 \(4 tries left\)")
      { Fail "kpp publish --confirm with a wrong code: exit $code`n$output" }
      $output = (KppInput @('') @('publish', 'greet', '--confirm', '--registry', $url)) -join "`n"
      if ($code -ne 1 -or $output -notmatch 'kpp publish --confirm reads the code from the mail on stdin, and there is none') { Fail "kpp publish --confirm with no code: exit $code`n$output" }
      $output = (KppInput @('123456') @('publish', 'greet', '--confirm', '--store', $store)) -join "`n"
      if ($code -ne 1 -or $output -notmatch 'it takes no --store, --key or --breaking') { Fail "kpp publish --confirm --store: exit $code`n$output" }

      # kpp login: the code the registry mails to the address, then this computer's key with it, beside the publish URL;
      # an address no account has asks for the new account's name. With input from a pipe, each answer is a line of it.
      [IO.File]::WriteAllText("$answer-code", "200`nkpp.net sent a code to tester@example.com: it works once, for 15 minutes`n")
      [IO.File]::WriteAllText("$answer-key", "404`nerror: no account has tester@example.com yet: kpp login asks for a name and makes one`n===`n" +
                                             "200`nthe key SHA256:x signs as tester, a new account`n")
      $before = (Requests).Count
      $output = (KppInput @('tester@example.com', '654321', 'tester') @('login', '--registry', $url, '--key', $key)) -join "`n"
      $asked = RequestsSince $before
      $publicKey = ((Get-Content "$key.pub" -Raw).Trim() -split ' ')[0..1] -join ' '
      if ($code -ne 0 -or $output -notmatch 'kpp: kpp\.net sent a code to tester@example\.com: it works once' -or
          $output -notmatch 'kpp: no account has tester@example\.com yet' -or $output -notmatch "kpp: $quoted`: the key SHA256:x signs as tester, a new account" -or
          $asked -notmatch 'POST /registry\.cgi/login/code 200\nPOST /registry\.cgi/login/key 404\nPOST /registry\.cgi/login/key 200' -or
          (NotSent 'email' 'tester@example.com') -or (NotSent 'code' '654321') -or (NotSent 'key' $publicKey) -or
          (NotSent 'name' 'tester') -or -not (PostedField 'computer'))
      { Fail "kpp login: exit $code`n$output`nrequests:`n$asked`nsent: $(PostedField 'email') $(PostedField 'code') $(PostedField 'key') $(PostedField 'name') $(PostedField 'computer')" }
      [IO.File]::WriteAllText("$answer-key", "403`nerror: that is not the code kpp.net sent to tester@example.com (4 tries left)`n")
      $output = (KppInput @('654320') @('login', '--registry', $url, '--key', $key, '--email', 'tester@example.com')) -join "`n"
      if ($code -ne 1 -or $output -notmatch "registry\.cgi/login/key refused .*\.pub \(HTTP 403\): that is not the code kpp\.net sent to tester@example\.com")
      { Fail "kpp login with a wrong code: exit $code`n$output" }
      $output = (KppInput @('') @('login', '--registry', $url, '--key', (Join-Path $root 'no-key'))) -join "`n"
      if ($code -ne 1 -or $output -notmatch 'no-key is not there: make it with ssh-keygen -t ed25519 -f ') { Fail "kpp login without a key: exit $code`n$output" }
      $output = (KppInput @('') @('login')) -join "`n"
      if ($code -ne 1 -or $output -notmatch "it adds this computer's key to your account on a registry over HTTPS: --registry https://") { Fail "kpp login without a registry: exit $code`n$output" }

      Set-Content 'build.kpp' ((Get-Content 'build.kpp' -Raw) -replace '1\.2\.0', '1.1.0').TrimEnd()
      $before = (Requests).Count
      $output = (Kpp @('publish', '--registry', $url, '--key', $key, '--no-server')) -join "`n"
      if ($code -ne 1 -or $output -notmatch "$quoted has greet 1\.1\.0#0, and a release comes after the last one: 1\.1\.0#0 is published" -or
          (RequestsSince $before) -match 'POST')
      { Fail "a release the registry has: exit $code`n$output`nrequests:`n$(RequestsSince $before)" }
      # A registry whose config.json names no publish URL takes no releases.
      [IO.File]::WriteAllText((Join-Path $store (Join-Path 'index' 'config.json')), "{`"format`": 1, `"hash`": `"sha256-tree`", `"archives`": `"archives/`"}`n")
      Set-Content 'build.kpp' ((Get-Content 'build.kpp' -Raw) -replace '1\.1\.0', '1.2.0').TrimEnd()
      $output = (Kpp @('publish', '--registry', $url, '--key', $key, '--no-server')) -join "`n"
      if ($code -ne 1 -or $output -notmatch "$quoted takes no releases: its index/config\.json names no publish URL") { Fail "a registry that takes no releases: exit $code`n$output" }
      $output = (Kpp @('publish', '--registry', "http://localhost:$port/registry/", '--key', $key, '--no-server')) -join "`n"
      if ($code -ne 2 -or $output -notmatch "--registry http://localhost:$port/registry/: a registry is a store's directory or an https:// URL") { Fail "kpp publish to http://: exit $code`n$output" }
    }
    finally { Pop-Location }

    # What a build reports, from an empty cache: a site that is no registry, a redirect (kpp follows none), a
    # certificate curl does not trust, http://; then the server gone, and kpp's cache, which needs none.
    Push-Location $app
    try
    {
      $env:KPP_LIBRARY_CACHE = Join-Path $root 'cache3'
      Remove-Item 'build.lock'
      $output = (Kpp @('--no-server', '--registry', "https://localhost:$port/nothing/")) -join "`n"
      if ($code -ne 1 -or $output -notmatch "https://localhost:$port/nothing/index/config\.json: HTTP 404 \(it is no registry: it has no index/config\.json\)")
      { Fail "a site that is no registry: exit $code`n$output" }
      $output = (Kpp @('--no-server', '--registry', "https://localhost:$port/moved/")) -join "`n"
      if ($code -ne 1 -or $output -notmatch "https://localhost:$port/moved/index/config\.json: HTTP 301") { Fail "a registry that redirects: exit $code`n$output" }
      $env:CURL_CA_BUNDLE = Join-Path $root 'other.pem'
      $output = (Kpp @('--no-server', '--registry', $url)) -join "`n"
      if ($code -ne 1 -or $output -notmatch "$($quoted)index/config\.json: curl 60: ") { Fail "a certificate curl does not trust: exit $code`n$output" }
      $env:CURL_CA_BUNDLE = Join-Path $root 'server.pem'
      $output = (Kpp @('--no-server', '--registry', "http://localhost:$port/registry/")) -join "`n"
      if ($code -ne 2 -or $output -notmatch "--registry http://localhost:$port/registry/: a registry is a store's directory or an https:// URL") { Fail "a build from http://: exit $code`n$output" }
      $output = (Kpp @('--no-server', '--registry', $url, 'app', '--run')) -join "`n"
      if ($code -ne 0 -or $output -notmatch 'hello kpp \(1\.0\.0\)') { Fail "a build from the registry again: exit $code`n$output" }
      Stop-Process -Id $server.Id
      $server.WaitForExit()
      $env:KPP_LIBRARY_CACHE = Join-Path $root 'cache4'
      $output = (Kpp @('--no-server', 'app', '--run')) -join "`n"
      if ($code -ne 1 -or $output -notmatch "$($quoted)index/config\.json: curl 7: ") { Fail "a registry that is gone: exit $code`n$output" }
      $env:KPP_LIBRARY_CACHE = Join-Path $root 'cache'
      $output = (Kpp @('--no-server', 'app', '--run')) -join "`n"
      if ($code -ne 0 -or $output -notmatch 'hello kpp \(1\.0\.0\)') { Fail "a build from kpp's cache, the registry gone: exit $code`n$output" }
    }
    finally { Pop-Location }
  }
  catch { Fail "section https stopped: $_" }
  finally { if (-not $server.HasExited) { Stop-Process -Id $server.Id } }
}
# kpp vendor and kpp diff (docs/build.md, "build.lock and the copies"): a release copied into the project's
# libraries/NAME and recorded in build.lock, then built as the project changes it; the changes as a patch that git
# apply applies to the release (a CR before LF, build/ and a dot name are no change of the library's); a binary file;
# a copy's release unpacked again for kpp diff; and what each refuses. Written to run on Linux too (pwsh project.ps1
# -KppExe compiler/build/kpp -Section copies).
if (Run 'copies')
{
  $onWindows = $env:OS -eq 'Windows_NT'
  $root = Join-Path $work 'copies'
  $store = Join-Path $root 'store'
  $env:KPP_LIBRARY_CACHE = Join-Path $root 'cache'
  New-Item -ItemType Directory -Force $root | Out-Null
  $key = NewTestKey $root
  PublishLibrary 'greet' '1.0.0' '' "std::String greeting(std::StringView name)`n{`n  return std::toString(`"hello `", name);`n}"
  PublishLibrary 'shout' '1.0.0' "  l.use(`"greet`");`n" 'std::String shouted(std::StringView name) { return std::toString(greet::greeting(name), "!"); }' @('--registry', $store)
  $app = Join-Path $root 'app'
  SetApp $app "  project.use(`"shout`");`n" 'shout::shouted("kpp")'
  $copy = Join-Path $app (Join-Path 'libraries' 'greet')
  function Normalized([string]$file) { return [IO.File]::ReadAllText($file).Replace("`r`n", "`n") }
  Push-Location $app
  try
  {
    # kpp vendor brings build.lock up to date as a build does, then copies the release and records the copy.
    $output = (Kpp @('vendor', 'greet', '--registry', $store)) -join "`n"
    $text = LockOf $app
    if ($code -ne 0 -or $output -notmatch 'kpp: build\.lock: added greet 1\.0\.0#0' -or
        $output -notmatch 'kpp: copied greet 1\.0\.0#0 into libraries/greet \(3 files\), and build\.lock records the copy' -or
        $text -notmatch '(?m)^greet  1\.0\.0#0  sha256-tree:[0-9a-f]{64}  file:///\S*/store/  libraries/greet$' -or
        $text -notmatch '(?m)^shout  1\.0\.0#0  sha256-tree:[0-9a-f]{64}  file:///\S*/store/$')
    { Fail "kpp vendor greet: exit $code`n$output`n$text" }
    foreach ($file in 'build.kpp', 'LICENSE', (Join-Path 'src' 'greet.kpp'))
    {
      if ([IO.File]::ReadAllText((Join-Path $copy $file)) -ne [IO.File]::ReadAllText((Join-Path $root (Join-Path 'lib-greet' $file))))
      { Fail "the copy's $file is not the release's" }
    }
    if (Test-Path (Join-Path $copy 'tests')) { Fail "the copy has the library's tests, which its release leaves out" }
    $output = (Kpp @('vendor', 'greet')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'kpp: the project keeps greet 1\.0\.0#0 in libraries/greet already') { Fail "kpp vendor greet again: exit $code`n$output" }
    $output = (Kpp @('diff', 'greet')) -join "`n"
    if ($code -ne 0 -or $output -ne 'kpp: libraries/greet is greet 1.0.0#0 as released') { Fail "kpp diff of a copy as released: exit $code`n$output" }
    $output = (Kpp @('diff', 'shout')) -join "`n"
    if ($code -ne 1 -or $output -notmatch 'the project takes shout 1\.0\.0#0 from the registry as it is, and keeps no copy of it \(kpp vendor shout makes one\)')
    { Fail "kpp diff of a library without a copy: exit $code`n$output" }
    # The project changes its copy: a line, a new file, a file gone; build/ and .git/ are no part of the library, and
    # build.kpp with the other line ends is no change. The build takes the copy as it is.
    $source = Join-Path $copy (Join-Path 'src' 'greet.kpp')
    [IO.File]::WriteAllText($source, ([IO.File]::ReadAllText($source) -replace '"hello "', '"hi "'))
    Set-Content (Join-Path $copy (Join-Path 'src' 'extra.kpp')) 'i32 extra() { return 1; }'
    Remove-Item (Join-Path $copy 'LICENSE')
    New-Item -ItemType Directory -Force (Join-Path $copy 'build'), (Join-Path $copy '.git') | Out-Null
    Set-Content (Join-Path $copy (Join-Path 'build' 'out.txt')) 'built'
    Set-Content (Join-Path $copy (Join-Path '.git' 'HEAD')) 'ref'
    $buildFile = Join-Path $copy 'build.kpp'
    $original = [IO.File]::ReadAllText($buildFile)
    if ($original.Contains("`r`n")) { [IO.File]::WriteAllText($buildFile, $original.Replace("`r`n", "`n")) }
    else { [IO.File]::WriteAllText($buildFile, $original.Replace("`n", "`r`n")) }
    $output = (Kpp @('--no-server', '--locked', 'app', '--run')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'hi kpp!' -or (LockOf $app) -ne $text) { Fail "a build with the changed copy: exit $code`n$output" }
    # Its patch, as a file (kpp writes it byte for byte), names those changes alone, and applies to the release.
    $patch = Join-Path $root 'greet.patch'
    if ($onWindows) { cmd /c "`"$KppExe`" diff greet > `"$patch`"" } else { sh -c "'$KppExe' diff greet > '$patch'" }
    $diff = [IO.File]::ReadAllText($patch)
    if ($LASTEXITCODE -ne 0 -or $diff -notmatch '(?m)^diff --git a/src/greet\.kpp b/src/greet\.kpp' -or $diff -notmatch '(?m)^-  return std::toString\("hello ", name\);' -or
        $diff -notmatch '(?m)^\+  return std::toString\("hi ", name\);' -or $diff -notmatch '(?m)^diff --git a/src/extra\.kpp b/src/extra\.kpp\r?\nnew file mode 100644' -or
        $diff -notmatch '(?m)^diff --git a/LICENSE b/LICENSE\r?\ndeleted file mode 100644' -or $diff -match 'build\.kpp|out\.txt|HEAD')
    { Fail "kpp diff greet: exit $LASTEXITCODE`n$diff" }
    $applied = Join-Path $root 'applied'
    New-Item -ItemType Directory -Force (Join-Path $applied 'src') | Out-Null
    foreach ($file in 'build.kpp', 'LICENSE', (Join-Path 'src' 'greet.kpp'))
    { Copy-Item (Join-Path $root (Join-Path 'lib-greet' $file)) (Join-Path $applied $file) }
    Push-Location $applied
    try
    {
      # (a repository of its own, its files as they are: git apply in the kpp checkout's would take the paths from its top)
      $ErrorActionPreference = 'Continue'
      $output = (& { git init -q; git config core.autocrlf false; git apply $patch } 2>&1 | ForEach-Object { "$_" }) -join "`n"
      $applyCode = $LASTEXITCODE
      $ErrorActionPreference = 'Stop'
    }
    finally { Pop-Location }
    if ($applyCode -ne 0) { Fail "git apply of kpp diff's patch to the release: exit $applyCode`n$output`n$diff" }
    foreach ($file in 'build.kpp', (Join-Path 'src' 'greet.kpp'), (Join-Path 'src' 'extra.kpp'))
    {
      if (-not (Test-Path (Join-Path $applied $file)) -or (Normalized (Join-Path $applied $file)) -ne (Normalized (Join-Path $copy $file)))
      { Fail "kpp diff's patch applied to the release does not give the copy's $file" }
    }
    if (Test-Path (Join-Path $applied 'LICENSE')) { Fail "kpp diff's patch applied to the release keeps LICENSE, which the copy has not" }
    # kpp vendor with no names copies every registry library build.lock takes from the registry; then there is none.
    $output = (Kpp @('vendor')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'kpp: copied shout 1\.0\.0#0 into libraries/shout \(3 files\)' -or $output -match 'greet' -or
        (LockOf $app) -notmatch '(?m)^shout  1\.0\.0#0  sha256-tree:[0-9a-f]{64}  file:///\S*/store/  libraries/shout$')
    { Fail "kpp vendor: exit $code`n$output" }
    $output = (Kpp @('vendor')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'kpp: the project keeps a copy of every registry library it uses already') { Fail "kpp vendor with every library copied: exit $code`n$output" }
    $output = (Kpp @('--no-server', '--locked', 'app', '--run')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'hi kpp!') { Fail "a build from the copies: exit $code`n$output" }
    # A release missing from kpp's cache is unpacked again from the store build.lock names; a binary file.
    $env:KPP_LIBRARY_CACHE = Join-Path $root 'cache2'
    $output = (Kpp @('diff', 'shout')) -join "`n"
    if ($code -ne 0 -or $output -ne 'kpp: libraries/shout is shout 1.0.0#0 as released' -or -not (Test-Path (Join-Path $root 'cache2')))
    { Fail "kpp diff with the release unpacked again: exit $code`n$output" }
    [IO.File]::WriteAllBytes((Join-Path $app (Join-Path 'libraries' (Join-Path 'shout' 'data.bin'))), [byte[]](0, 1, 2))
    $output = (Kpp @('diff', 'shout')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'Binary files /dev/null and b/data\.bin differ') { Fail "kpp diff of a binary file: exit $code`n$output" }
    # What they refuse.
    $output = (Kpp @('diff')) -join "`n"
    if ($code -ne 2 -or $output -notmatch 'kpp diff NAME shows the changes of the project''s copy libraries/NAME') { Fail "kpp diff without a name: exit $code`n$output" }
    $output = (Kpp @('diff', 'greet', '--context')) -join "`n"
    if ($code -ne 2 -or $output -notmatch 'kpp diff takes the names of registry libraries and --registry URL\|DIR, not --context') { Fail "kpp diff --context: exit $code`n$output" }
    $output = (Kpp @('vendor', 'nothing')) -join "`n"
    if ($code -ne 1 -or $output -notmatch 'the project uses no registry library nothing \(build\.lock has no line for it\)') { Fail "kpp vendor of no library: exit $code`n$output" }
    $output = (Kpp @('diff', 'nothing')) -join "`n"
    if ($code -ne 1 -or $output -notmatch 'build\.lock has no line for nothing') { Fail "kpp diff of no library: exit $code`n$output" }
    New-Item -ItemType Directory -Force (Join-Path $app (Join-Path 'libraries' 'own')) | Out-Null
    Set-Content (Join-Path $app (Join-Path 'libraries' (Join-Path 'own' 'build.kpp'))) "void build(Project& project)`n{`n  project.library(`"own`");`n}"
    $output = (Kpp @('vendor', 'own')) -join "`n"
    if ($code -ne 1 -or $output -notmatch "libraries/own is the project's own library, not a copy of a release") { Fail "kpp vendor of the project's own library: exit $code`n$output" }
    Move-Item (Join-Path $app (Join-Path 'libraries' 'shout')) (Join-Path $root 'shout-moved')
    $output = (Kpp @('diff', 'shout')) -join "`n"
    if ($code -ne 1 -or $output -notmatch 'shout, the copy of shout 1\.0\.0#0 that build\.lock records, is not there') { Fail "kpp diff of a copy that is gone: exit $code`n$output" }
  }
  finally { Pop-Location }
}
# kpp update (docs/build.md, "build.lock and the copies"): --check; a copy's changes carried over to a newer release by
# a three-way merge, with the release's licence and options changes said; a move a copy cannot follow refused, nothing
# changed; two libraries moved at once, a conflict marked in the copy as git marks one; a new major said and not taken;
# --overwrite. Written to run on Linux too (pwsh project.ps1 -KppExe compiler/build/kpp -Section update).
if (Run 'update')
{
  $root = Join-Path $work 'update'
  $store = Join-Path $root 'store'
  $env:KPP_LIBRARY_CACHE = Join-Path $root 'cache'
  New-Item -ItemType Directory -Force $root | Out-Null
  $key = NewTestKey $root
  $greet = "std::String greeting(std::StringView name)`n{`n  std::String text = `"hello `";`n  text << name;`n  return text;`n}"
  $more = "  l.license = `"MIT OR Apache-2.0`";`n  l.option(`"loud`", false, `"louder greetings`");`n"
  PublishLibrary 'greet' '1.0.0' '' $greet
  PublishLibrary 'shout' '1.0.0' "  l.use(`"greet`");`n" 'std::String shouted(std::StringView name) { return std::toString(greet::greeting(name), "!"); }' @('--registry', $store)
  $app = Join-Path $root 'app'
  SetApp $app "  project.use(`"shout`");`n" 'shout::shouted("kpp")'
  $copy = Join-Path $app (Join-Path 'libraries' 'greet')
  $source = Join-Path $copy (Join-Path 'src' 'greet.kpp')
  Push-Location $app
  try
  {
    $output = (Kpp @('vendor', 'greet', '--registry', $store)) -join "`n"
    if ($code -ne 0) { Fail "kpp vendor greet: exit $code`n$output" }
    [IO.File]::WriteAllText($source, ([IO.File]::ReadAllText($source) -replace '"hello "', '"hi "'))
    $output = (Kpp @('update', '--check')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'every registry library the project uses is at its newest release within its major version')
    { Fail "kpp update --check with nothing newer: exit $code`n$output" }
    # greet 1.1.0: a line far from the project's change, a licence and an option.
    PublishLibrary 'greet' '1.1.0' $more ("// greetings`n" + $greet)
    $text = LockOf $app
    $output = (Kpp @('update', '--check')) -join "`n"
    if ($code -ne 1 -or $output -notmatch 'kpp: greet 1\.1\.0#0 is out, and build\.lock has 1\.0\.0#0' -or (LockOf $app) -ne $text) { Fail "kpp update --check: exit $code`n$output" }
    $output = (Kpp @('update')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'kpp: build\.lock: moved greet from 1\.0\.0#0 to 1\.1\.0#0' -or
        $output -notmatch 'kpp: libraries/greet is greet 1\.1\.0#0 now, with the project''s changes to 1 file' -or
        $output -notmatch 'kpp: greet 1\.1\.0#0: its licence is MIT OR Apache-2\.0, not MIT' -or
        $output -notmatch 'kpp: greet 1\.1\.0#0: the option loud is new \(bool, default false\)' -or
        (LockOf $app) -notmatch '(?m)^greet  1\.1\.0#0  sha256-tree:[0-9a-f]{64}  file:///\S*/store/  libraries/greet$')
    { Fail "kpp update: exit $code`n$output" }
    $merged = [IO.File]::ReadAllText($source)
    if ($merged -notmatch '^// greetings' -or $merged -notmatch '"hi "' -or [IO.File]::ReadAllText((Join-Path $copy 'build.kpp')) -notmatch 'l\.version = "1\.1\.0"')
    { Fail "kpp update's merge: $merged" }
    $output = (Kpp @('--no-server', '--locked', 'app', '--run')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'hi kpp!') { Fail "a build after kpp update: exit $code`n$output" }
    # greet 1.2.0 changes the line after the project's (a conflict: changes next to each other, as git's are), and shout
    # 1.1.0 needs it: kpp update shout alone is refused, nothing changed; both move, the conflict marked; resolved, it builds.
    PublishLibrary 'greet' '1.2.0' $more ("// greetings`n" + $greet.Replace('text << name;', 'text << name << " (1.2)";'))
    PublishLibrary 'shout' '1.1.0' "  l.use(`"greet`", `"1.2`");`n" 'std::String shouted(std::StringView name) { return std::toString(greet::greeting(name), "!!"); }' @('--registry', $store)
    $text = LockOf $app
    $output = (Kpp @('update', 'shout')) -join "`n"
    if ($code -ne 1 -or $output -notmatch 'shout 1\.1\.0#0 uses greet 1\.2 or later, and the project''s copy libraries/greet is greet 1\.1\.0#0: kpp update shout greet moves both, and nothing was changed' -or
        (LockOf $app) -ne $text -or [IO.File]::ReadAllText($source) -ne $merged)
    { Fail "kpp update of a library a copy cannot follow: exit $code`n$output" }
    $output = (Kpp @('update', 'shout', 'greet')) -join "`n"
    $merged = [IO.File]::ReadAllText($source)
    if ($code -ne 1 -or $output -notmatch 'kpp: build\.lock: moved shout from 1\.0\.0#0 to 1\.1\.0#0' -or $output -notmatch 'kpp: build\.lock: moved greet from 1\.1\.0#0 to 1\.2\.0#0' -or
        $output -notmatch 'kpp: libraries/greet/src/greet\.kpp: 1 conflict, marked in the file as git marks one' -or
        $merged -notmatch '(?s)<<<<<<< libraries/greet\r?\n  std::String text = "hi ";\r?\n  text << name;\r?\n\|\|\|\|\|\|\| greet 1\.1\.0#0\r?\n.*=======\r?\n  std::String text = "hello ";\r?\n  text << name << " \(1\.2\)";\r?\n>>>>>>> greet 1\.2\.0#0')
    { Fail "kpp update with a conflict: exit $code`n$output`n$merged" }
    [IO.File]::WriteAllText($source, "// greetings`nstd::String greeting(std::StringView name)`n{`n  std::String text = `"hi `";`n  text << name << `" (1.2)`";`n  return text;`n}`n")
    $output = (Kpp @('--no-server', '--locked', 'app', '--run')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'hi kpp \(1\.2\)!!') { Fail "a build after the conflict is resolved: exit $code`n$output" }
    # A new major is said and not taken; --overwrite drops a copy's changes.
    PublishLibrary 'greet' '2.0.0' '' 'std::String greeting(std::StringView name) { return std::toString("hello ", name); }'
    $output = (Kpp @('update', '--check')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'kpp: greet 2\.0\.0 is out, a new major version: use\("greet", "2\.0\.0"\) in build\.kpp moves to it')
    { Fail "kpp update --check with a new major: exit $code`n$output" }
    $output = (Kpp @('vendor', 'shout')) -join "`n"
    if ($code -ne 0) { Fail "kpp vendor shout: exit $code`n$output" }
    Add-Content (Join-Path $app (Join-Path 'libraries' (Join-Path 'shout' (Join-Path 'src' 'shout.kpp')))) '// a change'
    PublishLibrary 'shout' '1.2.0' "  l.use(`"greet`", `"1.2`");`n" 'std::String shouted(std::StringView name) { return std::toString(greet::greeting(name), "!!!"); }' @('--registry', $store)
    $output = (Kpp @('update', 'shout', '--overwrite')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'kpp: libraries/shout is shout 1\.2\.0#0 now, the project''s changes to 1 file dropped \(--overwrite\)')
    { Fail "kpp update --overwrite: exit $code`n$output" }
    $output = (Kpp @('diff', 'shout')) -join "`n"
    if ($code -ne 0 -or $output -ne 'kpp: libraries/shout is shout 1.2.0#0 as released') { Fail "kpp diff after kpp update --overwrite: exit $code`n$output" }
    $output = (Kpp @('--no-server', '--locked', 'app', '--run')) -join "`n"
    if ($code -ne 0 -or $output -notmatch 'hi kpp \(1\.2\)!!!') { Fail "a build after kpp update --overwrite: exit $code`n$output" }
    # What it refuses.
    $output = (Kpp @('update', '--check', '--overwrite')) -join "`n"
    if ($code -ne 2 -or $output -notmatch 'kpp update --check reports and writes nothing') { Fail "kpp update --check --overwrite: exit $code`n$output" }
    $output = (Kpp @('update', 'nothing')) -join "`n"
    if ($code -ne 1 -or $output -notmatch 'the project uses no registry library nothing') { Fail "kpp update of no library: exit $code`n$output" }
  }
  finally { Pop-Location }
}
# A library's C include directories (Library::cInclude, docs/build.md "kpp libraries"): inside its directory, in its
# releases, searched by its imports and by those of the program using it, another platform's left out, and one outside
# its directory an error. Written to run on Linux too (pwsh project.ps1 -KppExe compiler/build/kpp -Section cinclude).
if (Run 'cinclude')
{
  $onWindows = $env:OS -eq 'Windows_NT'
  $here = if ($onWindows) { 'Windows' } elseif ($IsMacOS) { 'Mac' } elseif ((uname) -eq 'FreeBSD') { 'FreeBSD' } else { 'Linux' }
  $other = if ($onWindows) { 'Linux' } else { 'Windows' }
  $root = Join-Path $work 'cinclude'
  $store = Join-Path $root 'store'
  $env:KPP_LIBRARY_CACHE = Join-Path $root 'cache'
  New-Item -ItemType Directory -Force $root | Out-Null
  $key = NewTestKey $root
  # stars: its headers in include/, a header of this platform's in include/here and another platform's of the same
  # name in include/elsewhere, which would stop the import with its #error; the directory is no root of the library.
  $include = Join-Path (Join-Path $root 'lib-stars') 'include'
  New-Item -ItemType Directory -Force (Join-Path $include 'here'), (Join-Path $include 'elsewhere') | Out-Null
  Set-Content (Join-Path $include 'stars.h') '#define STARS_COUNT 3'
  Set-Content (Join-Path (Join-Path $include 'here') 'stars_extra.h') '#define STARS_EXTRA 1'
  Set-Content (Join-Path (Join-Path $include 'elsewhere') 'stars_extra.h') "#error another platform's header"
  $more = "  l.cInclude(`"include/elsewhere`", Platform::$other);`n  l.cInclude(`"include`");`n  l.cInclude(`"include/here`", Platform::$here);`n"
  $source = "extern `"C`" import `"stars.h`";`nextern `"C`" import `"stars_extra.h`";`n`nstd::String stars()`n{`n  std::String text;`n" +
            "  for (i32 i = 0; i < STARS_COUNT + STARS_EXTRA; ++i)`n    text << `"*`";`n  return text;`n}"
  PublishLibrary 'stars' '1.0.0' $more $source
  $app = Join-Path $root 'app'
  SetApp $app "  project.use(`"stars`");`n" 'stars::stars(), " ", STARS_COUNT'
  Set-Content (Join-Path $app (Join-Path 'src' 'imports.kpp')) 'extern "C" import "stars.h";'
  Push-Location $app
  try
  {
    $output = (Kpp @('--no-server', '--registry', $store, 'app', '--run')) -join "`n"
    if ($code -ne 0 -or $output -notmatch '(?m)^\*\*\*\* 3$') { Fail "a program using a library with C include directories: exit $code`n$output" }
    $release = @(Get-ChildItem -Directory (Join-Path $env:KPP_LIBRARY_CACHE 'stars-1.0.0-*') -ErrorAction SilentlyContinue)
    $headers = if ($release.Count -eq 1) { @(Get-ChildItem -Recurse -File (Join-Path $release[0].FullName 'include') | ForEach-Object { $_.Name }) } else { @() }
    if ($headers.Count -ne 3) { Fail "the release of stars holds $($headers.Count) of its 3 headers: $($headers -join ', ')" }
    # The project's copy: its include directories are the copy's.
    $output = (Kpp @('vendor', 'stars')) -join "`n"
    if ($code -ne 0) { Fail "kpp vendor stars: exit $code`n$output" }
    Set-Content (Join-Path $app (Join-Path 'libraries' (Join-Path 'stars' (Join-Path 'include' 'stars.h')))) '#define STARS_COUNT 4'
    $output = (Kpp @('--no-server', '--locked', 'app', '--run')) -join "`n"
    if ($code -ne 0 -or $output -notmatch '(?m)^\*\*\*\*\* 4$') { Fail "a program using a copy of a library with C include directories: exit $code`n$output" }
  }
  finally { Pop-Location }
  # A C include directory outside the library's directory.
  $outside = Join-Path $root 'lib-outside'
  New-Item -ItemType Directory -Force (Join-Path $outside 'src') | Out-Null
  Set-Content (Join-Path $outside 'build.kpp') "void build(Project& project)`n{`n  Library& l = project.library(`"outside`");`n  l.version = `"1.0.0`";`n  l.license = `"MIT`";`n  l.cInclude(`"../lib-stars/include`");`n}"
  Set-Content (Join-Path $outside (Join-Path 'src' 'outside.kpp')) 'i32 answer() { return 42; }'
  Set-Content (Join-Path $outside 'LICENSE') 'MIT License, a test library'
  Push-Location $outside
  try { $output = (Kpp @('publish', '--store', $store, '--key', $key, '--no-server')) -join "`n" }
  finally { Pop-Location }
  if ($code -eq 0 -or $output -notmatch "the library outside's C include directory \.\./lib-stars/include is outside its directory")
  { Fail "a library's C include directory outside its directory: exit $code`n$output" }
}
# licenses.txt (docs/build.md, "licenses.txt"): beside a configuration's programs, the licence files of the kpp
# libraries they use whose licences ask a program built from them to carry their notices (LICENSE, NOTICE, REUSE's
# LICENSES directory), a library without a licence or its file said, those that ask nothing named, the file left as it
# is by a build that changes nothing and gone when no library is used. Written to run on Linux too (pwsh project.ps1
# -KppExe compiler/build/kpp -Section licenses).
if (Run 'licenses')
{
  $app = Join-Path $work 'licenses'
  if (Test-Path $app) { Remove-Item -Recurse -Force $app }
  $libraries = @{ tools = 'MIT'; deflate = 'Zlib'; pd = 'MIT OR Unlicense'; mine = ''; reuse = 'BSD-3-Clause' }
  foreach ($name in $libraries.Keys)
  {
    $directory = Join-Path (Join-Path $app 'libraries') $name
    New-Item -ItemType Directory -Force (Join-Path $directory 'src') | Out-Null
    $license = if ($libraries[$name]) { "  l.license = `"$($libraries[$name])`";`n" } else { '' }
    Set-Content (Join-Path $directory 'build.kpp') "void build(Project& project)`n{`n  Library& l = project.library(`"$name`");`n  l.version = `"1.0.0`";`n$license}"
    Set-Content (Join-Path $directory (Join-Path 'src' "$name.kpp")) "i32 answer() { return 1; }"
  }
  $tools = Join-Path (Join-Path $app 'libraries') 'tools'
  Set-Content (Join-Path $tools 'LICENSE') 'the licence of tools'
  Set-Content (Join-Path $tools 'NOTICE') 'the notice of tools'
  Set-Content (Join-Path (Join-Path (Join-Path $app 'libraries') 'deflate') 'LICENSE') 'the licence of deflate'
  $reuse = Join-Path (Join-Path (Join-Path $app 'libraries') 'reuse') 'LICENSES'
  New-Item -ItemType Directory -Force $reuse | Out-Null
  Set-Content (Join-Path $reuse 'BSD-3-Clause.txt') 'the licence of reuse'
  $uses = ''
  foreach ($name in 'tools', 'deflate', 'pd', 'mine', 'reuse') { $uses += "  project.use(`"$name`");`n" }
  SetApp $app $uses '"sum ", tools::answer() + deflate::answer() + pd::answer() + mine::answer() + reuse::answer()'
  $file = Join-Path $app (Join-Path 'build' (Join-Path 'debug' 'licenses.txt'))
  Push-Location $app
  try
  {
    $output = (Kpp @('--no-server', 'app')) -join "`n"
    $text = if (Test-Path $file) { [IO.File]::ReadAllText($file) } else { '' }
    if ($code -ne 0 -or $text -notmatch '^The licence texts the programs in build/debug carry:' -or
        $text -notmatch '(?s)\nmine 1\.0\.0 \(its build\.kpp declares no licence\)\n=+\n\nNo licence file in its directory' -or
        $text -notmatch '(?s)\nreuse 1\.0\.0 \(BSD-3-Clause\)\n=+\n\nLICENSES/BSD-3-Clause\.txt:\n\nthe licence of reuse\r?\n' -or
        $text -notmatch '(?s)\ntools 1\.0\.0 \(MIT\)\n=+\n\nLICENSE:\n\nthe licence of tools\r?\n\nNOTICE:\n\nthe notice of tools\r?\n' -or
        $text -notmatch 'These ask nothing of a program built from them, so their texts are not here: deflate 1\.0\.0 \(Zlib\), pd 1\.0\.0 \(MIT OR Unlicense\)\.' -or
        $text -match 'the licence of deflate')
    { Fail "licenses.txt: exit $code`n$output`n$text" }
    $written = (Get-Item $file).LastWriteTimeUtc
    Start-Sleep -Milliseconds 50
    $output = (Kpp @('--no-server', 'app')) -join "`n"
    if ($code -ne 0 -or (Get-Item $file).LastWriteTimeUtc -ne $written) { Fail "licenses.txt rewritten by a build that changes nothing: exit $code`n$output" }
    SetApp $app '' '"none"'
    $output = (Kpp @('--no-server', 'app')) -join "`n"
    if ($code -ne 0 -or (Test-Path $file)) { Fail "licenses.txt kept when no library is used: exit $code`n$output" }
  }
  finally { Pop-Location }
}
# A port of a C library (tools/ports/README.md): tools/ports/convert.py makes its src/ from upstream's files and its
# recipe, as convert.cmd converts the game's C libraries: tally, converted for the three platforms and made one text
# (its _WIN32 group by config::platform), a literal 0 for a pointer written nullptr and two unused parameters kept by
# the passes, build.kpp's converter set to this kpp's version; tally's C test, upstream's test/tally_test.c, converted
# with it into tests/converted/ (convert/tests/), a 0 written nullptr and a parameter kept there too, and the port's
# tests passing, one of them calling the converted test and one a function that calls the port's own kpp code (own/, a
# further root(), which the passes and the checks build with src/); --check finding src/ and tests/converted/ the
# recipe's output byte for byte, and not after an edit of either; a port whose tests are converted refused without the
# library's sources.txt; an upstream file changed refused; score, which uses tally, written with tally's names
# qualified, its port, own/ too, found beside it or given with --use, and refused without it; check-merge.py, which
# convert.py runs for each platform, finding a merged text that is Linux's own conversion there and not Windows'.
# The passes build for this host's own target. Written to run on Linux too (pwsh project.ps1 -KppExe
# compiler/build/kpp -Section ports).
if (Run 'ports')
{
  $onWindows = $env:OS -eq 'Windows_NT'
  $python = if ($onWindows) { 'python' } else { 'python3' }
  $target = if ($onWindows) { 'windows' } else { 'linux' }
  $convert = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot (Join-Path '..' (Join-Path '..' (Join-Path 'tools' (Join-Path 'ports' 'convert.py'))))))
  $root = Join-Path $work 'ports'
  if (Test-Path $root) { Remove-Item -Recurse -Force $root }
  function WriteText([string]$path, [string]$text)
  {
    New-Item -ItemType Directory -Force (Split-Path $path) | Out-Null
    [IO.File]::WriteAllText($path, $text.Replace("`r`n", "`n"))
  }
  # A port: build.kpp, upstream's files below upstream/NAME-1.0 with upstream.json's SHA-256s, and the recipe.
  function WritePort([string]$name, [hashtable]$upstream, [hashtable]$recipe, [string]$more = '')
  {
    $port = Join-Path $root "kpp-$name"
    WriteText (Join-Path $port 'build.kpp') "void build(Project& project)`n{`n  Library& l = project.library(`"$name`");`n  l.version = `"1.0.0`";`n  l.license = `"MIT`";`n  l.converter = `"0.0.1`";`n  l.root(`"src`");`n$more}`n"
    $files = @()
    foreach ($file in $upstream.Keys | Sort-Object)
    {
      $path = Join-Path (Join-Path (Join-Path $port 'upstream') "$name-1.0") $file
      WriteText $path $upstream[$file]
      $files += "    `"$file`": `"$((Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash.ToLowerInvariant())`""
    }
    WriteText (Join-Path (Join-Path $port 'upstream') 'upstream.json') "{`n  `"name`": `"$name`",`n  `"version`": `"1.0`",`n  `"directory`": `"$name-1.0`",`n  `"files`": {`n$($files -join ",`n")`n  }`n}`n"
    foreach ($file in $recipe.Keys) { WriteText (Join-Path (Join-Path $port 'convert') $file) $recipe[$file] }
    return $port
  }
  function Convert([string[]]$arguments)
  {
    $ErrorActionPreference = 'Continue'
    $output = & $python -I $convert --kpp $KppExe --target $target @arguments 2>&1 | ForEach-Object { "$_" }
    $script:code = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    return $output -join "`n"
  }
  $tallyH = "#ifndef TALLY_H`n#define TALLY_H`ntypedef struct tally`n{`n  int count;`n  int sum;`n} tally;`nvoid tally_reset(tally* t);`nint tally_add(tally* t, int value, int weight);`nint tally_mean(const tally* t);`nint tally_platform(void);`n#endif`n"
  $tallyC = @'
#include <stddef.h>
#include "tally.h"

static int tally_valid(const tally* t, const char* where)
{
  return t != NULL;
}

void tally_reset(tally* t)
{
  if (!tally_valid(t, 0))
    return;
  t->count = 0;
  t->sum = 0;
}

int tally_add(tally* t, int value, int weight)
{
  t->count += 1;
  t->sum += value;
  return t->sum;
}

int tally_mean(const tally* t)
{
  return t->count == 0 ? 0 : t->sum / t->count;
}

int tally_platform(void)
{
#ifdef _WIN32
  return 1;
#else
  return 2;
#endif
}
'@
  $tallyTestC = @'
#include <stddef.h>
#include "tally.h"

static const char* tally_test_name(const tally* t, int verbose)
{
  return t != NULL ? "tally" : NULL;
}

int tally_test_mean(int a, int b)
{
  tally t;
  if (tally_test_name(&t, 0) == 0)
    return -1;
  tally_reset(&t);
  tally_add(&t, a, 1);
  tally_add(&t, b, 1);
  return tally_mean(&t);
}
'@
  $tallyEdits = @'
@ libraries/tally/tally.c: the mean is rounded by the port's own kpp code, own/Rounding.kpp
- int tally_mean(const tally* t)
- {
-   return t->count == 0 ? 0 : t->sum / t->count;
+ int tally_rounded(int sum, int count);
+ int tally_mean(const tally* t)
+ {
+   return t->count == 0 ? 0 : tally_rounded(t->sum, t->count);
'@
  $tally = WritePort 'tally' @{ 'tally.h' = $tallyH; 'tally.c' = $tallyC; 'test/tally_test.c' = $tallyTestC } `
    @{ 'interface.txt' = "tally.h`n"; 'includes.txt' = ".`n"; 'sources.txt' = "tally.c`ntally.h`n"; 'tests/sources.txt' = "test/tally_test.c`n"; 'source-edits.txt' = $tallyEdits } `
    "  l.root(`"own`");`n  l.test(`"tests`");`n"
  WriteText (Join-Path (Join-Path $tally 'include') 'tally.h') $tallyH
  WriteText (Join-Path (Join-Path $tally 'own') 'Rounding.kpp') "i32 tally_rounded(i32 sum, i32 count) { return (sum + count / 2) / count; }`n"
  WriteText (Join-Path (Join-Path $tally 'tests') 'TallyTests.kpp') @'
test tallyCounts
{
  tally t;
  tally_reset(&t);
  tally_add(&t, 4, 1);
  tally_add(&t, 6, 1);
  check(tally_mean(&t) == 5);
  check(tally_platform() == (config::platform == Platform::Windows ? 1 : 2));
}

test tallysCTest
{
  check(tally_test_mean(4, 6) == 5);
}

test tallysMeanIsRounded
{
  check(tally_test_mean(4, 5) == 5);
}
'@
  $version = ((Kpp @('--version')) -join "`n") -replace '(?s)^kpp (\S+?),.*$', '$1'
  $output = Convert @($tally)
  $src = Join-Path (Join-Path $tally 'src') 'tally.kpp'
  $text = if (Test-Path $src) { [IO.File]::ReadAllText($src) } else { '' }
  $converted = Join-Path (Join-Path (Join-Path (Join-Path $tally 'tests') 'converted') 'test') 'tally_test.kpp'
  $testText = if (Test-Path $converted) { [IO.File]::ReadAllText($converted) } else { '' }
  if ($code -ne 0 -or $output -notmatch "tally: 2 files, converted for Windows, Linux, FreeBSD by kpp $([regex]::Escape($version)); fix-null: 1 literal 0s written nullptr in 1 files; unused: 2 applied, 0 left, 0 mismatched; checked for $target, debug and release" -or
      $text -notmatch 'tally_valid\(t, nullptr\)' -or $text -notmatch '\[\[maybe_unused\]\] const char\* where' -or $text -notmatch '\[\[maybe_unused\]\] int weight' -or
      $text -notmatch 'if constexpr \(config::platform == Platform::Windows\)' -or
      [IO.File]::ReadAllText((Join-Path $tally 'build.kpp')) -notmatch "l\.converter = `"$([regex]::Escape($version))`";")
  { Fail "convert.py made no src/ as the recipe asks: exit $code`n$output`n$text" }
  if ($output -notmatch "tally: its tests, 2 files, converted for Windows, Linux, FreeBSD with the library's sources; fix-null: 1 literal 0s written nullptr in 1 files; unused: 1 applied, 0 left, 0 mismatched; checked with src/ for $target, debug and release" -or
      $testText -notmatch 'tally_test_name\(&t, 0\) == nullptr' -or $testText -notmatch '\[\[maybe_unused\]\] int verbose' -or $testText -notmatch 'tally_add\(&t, a, 1\);')
  { Fail "convert.py made no tests/converted/ as the recipe asks: exit $code`n$output`n$testText" }
  Push-Location $tally
  try
  {
    $tested = (Kpp @('--test', '--no-server')) -join "`n"
    if ($code -ne 0 -or $tested -notmatch '3 tests, 0 failed') { Fail "the converted tally's tests: exit $code`n$tested" }
  }
  finally { Pop-Location }
  $output = Convert @($tally, '--check')
  if ($code -ne 0 -or $output -notmatch 'tally: src/ and tests/converted/ are the conversion of its recipe, byte for byte') { Fail "convert.py --check on the src/ it wrote: exit $code`n$output" }
  [IO.File]::WriteAllText($src, $text.Replace('return 2;', 'return 3;'))
  $output = Convert @($tally, '--check')
  if ($code -ne 1 -or $output -notmatch 'tally: src/ and tests/converted/ are not the conversion of its recipe:\s+src/tally\.kpp differs from the conversion from its line \d+') { Fail "convert.py --check on an edited src/: exit $code`n$output" }
  [IO.File]::WriteAllText($src, $text)
  [IO.File]::WriteAllText($converted, $testText.Replace('return -1;', 'return -2;'))
  $output = Convert @($tally, '--check')
  if ($code -ne 1 -or $output -notmatch 'tally: src/ and tests/converted/ are not the conversion of its recipe:\s+tests/converted/test/tally_test\.kpp differs from the conversion from its line \d+') { Fail "convert.py --check on an edited tests/converted/: exit $code`n$output" }
  [IO.File]::WriteAllText($converted, $testText)
  $sources = Join-Path (Join-Path $tally 'convert') 'sources.txt'
  Remove-Item $sources
  $output = Convert @($tally, '--check')
  if ($code -ne 1 -or $output -notmatch "tally: its tests' conversion \(convert/tests/\) needs convert/sources\.txt, the library's sources") { Fail "convert.py on a port whose tests are converted, without the library's sources.txt: exit $code`n$output" }
  WriteText $sources "tally.c`ntally.h`n"
  $upstreamC = Join-Path (Join-Path (Join-Path $tally 'upstream') 'tally-1.0') 'tally.c'
  WriteText $upstreamC ($tallyC + "int tally_more(void) { return 0; }`n")
  $output = Convert @($tally, '--check')
  if ($code -ne 1 -or $output -notmatch "tally\.c is not upstream's file \(its SHA-256 is not upstream\.json's\)") { Fail "convert.py with an upstream file changed: exit $code`n$output" }
  WriteText $upstreamC $tallyC
  $scoreC = "#include `"tally.h`"`n#include `"score.h`"`n`nint score_of(int a, int b)`n{`n  tally t;`n  tally_reset(&t);`n  tally_add(&t, a, 1);`n  tally_add(&t, b, 1);`n  return tally_mean(&t);`n}`n"
  $score = WritePort 'score' @{ 'score.h' = "#ifndef SCORE_H`n#define SCORE_H`nint score_of(int a, int b);`n#endif`n"; 'score.c' = $scoreC } `
    @{ 'interface.txt' = "score.h`n"; 'includes.txt' = ".`n../tally`n"; 'uses.txt' = "tally`n"; 'inputs.txt' = "tally/tally.h`n" }
  $output = Convert @($score)
  $text = [IO.File]::ReadAllText((Join-Path (Join-Path $score 'src') 'score.kpp'))
  if ($code -ne 0 -or $text -notmatch 'tally::tally_add\(&t, a, 1\);' -or $text -notmatch 'tally::tally t;') { Fail "convert.py on a port that uses another: exit $code`n$output`n$text" }
  $elsewhere = Join-Path $work 'ports-tally'
  if (Test-Path $elsewhere) { Remove-Item -Recurse -Force $elsewhere }
  Move-Item $tally $elsewhere
  $output = Convert @($score, '--check')
  if ($code -ne 1 -or $output -notmatch 'uses tally, whose port is not at .*: give it with --use tally=DIR') { Fail "convert.py without the port a recipe uses: exit $code`n$output" }
  $output = Convert @($score, '--check', '--use', "tally=$elsewhere")
  if ($code -ne 0 -or $output -notmatch 'score: src/ is the conversion of its recipe, byte for byte') { Fail "convert.py --use: exit $code`n$output" }
  $merged = Join-Path $root 'merged'
  $alone = Join-Path $root 'alone'
  WriteText (Join-Path $merged 'which.kpp') "when (config::platform == Platform::Linux) private int two = 2;`nint which(int a)`n{`n  if constexpr (config::platform == Platform::Windows)`n    if (a)`n      return 1;`n    else`n      return 0;`n  if constexpr (config::platform == Platform::Linux)`n  {`n    return two + a;`n  }`n}`n"
  WriteText (Join-Path $alone 'which.kpp') "private int two = 2;`nint which(int a)`n{`n  /*kpp:if which.c:3*/return two + a;/*kpp:endif which.c:3*/`n}`n"
  foreach ($platform in 'Linux', 'Windows')
  {
    $output = (& $python -I (Join-Path (Split-Path $convert) 'check-merge.py') $merged $alone $platform 2>&1 | ForEach-Object { "$_" }) -join "`n"
    if ($LASTEXITCODE -ne [int]($platform -eq 'Windows') -or ($platform -eq 'Windows' -and $output -notmatch "^error: which\.kpp: line 2 ``int which .*, where Windows's own conversion has line 1 ``private int two"))
    { Fail "check-merge.py of Linux's own conversion as $platform's: exit $LASTEXITCODE`n$output" }
  }
}

# A --no-server build's own compile reads its arguments from a file: as a command line they were refused by cmd over
# 8191 characters (a Release build passes the project's root some 70 times). A config string of 9000 bytes, each piece
# with a space, quotes and a non-ASCII letter, reaches the program unchanged, and the build leaves no arguments file.
if (Run 'longline')
{
  $dir = Join-Path $work 'longline'
  New-Item -ItemType Directory -Force "$dir\src" | Out-Null
  Push-Location $dir
  try
  {
    $piece = 'a \"b\" ' + [char]0x17E + ' '
    $utf8 = New-Object Text.UTF8Encoding $false
    [IO.File]::WriteAllText("$dir\build.kpp", @"
void build(Project& project)
{
  std::String text;
  for (i32 i = 0; i < 1000; ++i)
    text << "$piece";
  project.config("text", std::StringView(text));
  project.executable("longline", {"src"});
}
"@, $utf8)
    [IO.File]::WriteAllText("$dir\src\main.kpp", @"
config StringView text = "";

int main()
{
  std::String expected;
  for (i32 i = 0; i < 1000; ++i)
    expected << "$piece";
  std::println(std::StringView(expected) == config::text ? "same " : "different ", config::text.size());
  return 0;
}
"@, $utf8)
    # (a temp folder of its own: the other sections' builds write theirs at the same time)
    $temp = Join-Path $dir 'temp'
    New-Item -ItemType Directory -Force $temp | Out-Null
    $savedTemp = $env:TEMP, $env:TMP
    $env:TEMP = $temp
    $env:TMP = $temp
    $output = Kpp @('--release', '--no-server')
    $env:TEMP, $env:TMP = $savedTemp
    if ($code -ne 0) { Fail "a --no-server build of a 9000-byte config string: exit $code`n$($output -join "`n")" }
    else
    {
      $printed = & '.\build\release\longline.exe'
      if ("$printed" -ne 'same 9000') { Fail "a 9000-byte config string through the arguments file printed '$printed'" }
    }
    $left = @(Get-ChildItem (Join-Path $temp 'kpp-arguments') -ErrorAction SilentlyContinue | ForEach-Object { $_.Name })
    if (-not (Test-Path (Join-Path $temp 'kpp-arguments'))) { Fail "a --no-server build made no arguments file in its temp folder" }
    elseif ($left.Count -gt 0) { Fail "a --no-server build left its arguments files: $($left -join ', ')" }
  }
  finally { Pop-Location }
}
exit $failed

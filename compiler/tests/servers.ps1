# Compile servers' lifetime (docs/compile-speed.md, "The compile server"): a server exits once the kpp
# it was started from changes (a rebuild, an install: it never serves a new client, whose key differs,
# and should not hold its memory either), and `kpp --stop-all-servers` stops every server of this
# user. The servers here run from a copy of kpp with a TEMP of the test's own: --stop-all-servers
# stops those alone (it finds the servers by their files in %TEMP%\kpp-server). run_tests.cmd runs it.
param([string]$KppExe = "$PSScriptRoot\..\build\kpp.exe")
$ErrorActionPreference = 'Stop'
$work = Join-Path $PSScriptRoot '..\build\tests\servers'
# The servers an earlier run left (a failed check): processes running from this test's own folder.
function StopLeftovers()
{
  $root = [IO.Path]::GetFullPath($work)
  # (a process's Path read once, here and below: one that exits between two reads has none the second time,
  # and `$_.Path -and $_.Path.StartsWith(...)` then called a method on null and failed the whole check: master's
  # CI run 1592 of 2026-11-25, in Servers)
  Get-Process | Where-Object { $path = $_.Path; $path -and $path.StartsWith($root, [StringComparison]::OrdinalIgnoreCase) } | ForEach-Object { Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue }
}
if (Test-Path $work) { StopLeftovers; cmd /c rd /s /q "$work" }
New-Item -ItemType Directory -Force "$work\bin", "$work\tmp" | Out-Null
$failed = 0
function Fail([string]$what) { "FAIL servers: $what"; $script:failed++ }
$env:TMP = "$work\tmp"
$env:TEMP = "$work\tmp"
$env:KPP_WATCH_CHECK = '1' # (each build's watched listing compared with a listing: thread A's review)
$std = (Resolve-Path "$PSScriptRoot\..\..\stdlib").Path
$copy = "$work\bin\kpp.exe"
Copy-Item $KppExe $copy
Set-Content -Encoding ascii "$work\one.kpp" "int main() { std::println(1); return 0; }"
Set-Content -Encoding ascii "$work\two.kpp" "int main() { std::println(2); return 0; }"

# The servers running in the test's TEMP, each by its process: the copy of kpp it runs from,
# kpp-server-KEY.exe in the server directory (server.cpp, copyPath), its log KEY.log beside it (Key: the
# log's path; Value: the process id). By their processes, not by their logs' `started` lines: a server
# writes each line by opening its log anew and drops a line it cannot open, and the polls below read the
# logs as it starts, so a `started` line went missing under load and a running server went uncounted ("0
# servers running, 1 expected", its process listed in ServerState: four gates of 2026-11-22). (Earlier the
# logs' lines misled twice as well: a client's steps before the server's `started`, 2026-11-10, and an
# ended server's id that Windows reused, 2026-11-04.)
function Servers()
{
  $dir = [IO.Path]::GetFullPath("$work\tmp\kpp-server")
  $out = @()
  foreach ($process in @(Get-Process))
  {
    $path = $process.Path
    if ($path -and $path.StartsWith($dir, [StringComparison]::OrdinalIgnoreCase) -and (Split-Path -Leaf $path) -match '^kpp-server-([0-9a-f]{16})\.exe$')
    {
      $out += [pscustomobject]@{ Key = (Join-Path $dir "$($Matches[1]).log"); Value = $process.Id }
    }
  }
  return $out
}
# What the servers' logs end with, and the processes running from the test's folder: a failure's
# explanation (a server that crashed, exited or never started), not only its count.
function ServerState()
{
  $text = ''
  foreach ($log in @(Get-ChildItem "$work\tmp\kpp-server\*.log" -ErrorAction SilentlyContinue))
  {
    $text += "`n  $($log.Name): " + ((@(Get-Content -LiteralPath $log.FullName -Tail 4 -ErrorAction SilentlyContinue)) -join "`n    ")
  }
  $root = [IO.Path]::GetFullPath($work)
  $processes = @(Get-Process | ForEach-Object { $path = $_.Path; if ($path -and $path.StartsWith($root, [StringComparison]::OrdinalIgnoreCase)) { "$($_.Id) $(Split-Path -Leaf $path)" } })
  return "$text`n  processes from the test's folder: $(if ($processes) { $processes -join ', ' } else { 'none' })"
}
# (Alive only while the process runs from this test's folder: a server that ended may have its id reused
# by another process, and with other threads' builds running, one was, giving "3 servers running", 2026-11-04.)
function Alive([int]$id)
{
  $process = Get-Process -Id $id -ErrorAction SilentlyContinue
  $path = $null
  if ($null -ne $process) { $path = $process.Path }
  return $path -and $path.StartsWith([IO.Path]::GetFullPath($work), [StringComparison]::OrdinalIgnoreCase)
}
$script:lastReport = ''
function Build([string]$name)
{
  $ErrorActionPreference = 'Continue'
  $report = & $copy --server --std $std --exe "$work\$name.exe" "$work\$name.kpp" 2>&1 | Out-String
  $code = $LASTEXITCODE
  $ErrorActionPreference = 'Stop'
  $script:lastReport = $report
  if ($code -ne 0) { Fail "$name did not build through a server: $report" }
}
# The servers running, once count of them are (or after $seconds): a client waits for the server it
# starts (up to 120 s, 5. below) and then builds in its own process ("no compile server could be
# reached"), and on a loaded machine the server it started comes up after that, so the servers are
# counted when they are there, not right after the build (F's gate, 2026-11-12: "0 servers after one
# build", "1 servers running after two builds", servers.ps1 passing alone). Each running process once,
# whichever logs name it; as long a wait as the client's costs nothing when they are there, and a
# failure says what each server's log ends with (ServerState).
function RunningServers([int]$count, [int]$seconds = 120)
{
  $deadline = (Get-Date).AddSeconds($seconds)
  while ($true)
  {
    $running = @(Servers | Where-Object { Alive $_.Value } | Sort-Object { $_.Value } -Unique)
    if ($running.Count -ge $count -or (Get-Date) -ge $deadline) { return $running }
    Start-Sleep -Milliseconds 250
  }
}
# Waits up to $seconds for a server to end: on its process (WaitForExit returns when it ends), so the
# limits are generous for a loaded machine (other threads' gates) and cost nothing when it ends at once.
function Ended([int]$id, [int]$seconds)
{
  if (-not (Alive $id)) { return $true }
  $process = Get-Process -Id $id -ErrorAction SilentlyContinue
  if (-not $process) { return $true }
  return $process.WaitForExit($seconds * 1000)
}

# 1. A server exits once its kpp changes (here: written again, with a later time).
Build 'one'
$servers = @(RunningServers 1)
if ($servers.Count -ne 1) { Fail "$($servers.Count) servers after one build, 1 expected: $script:lastReport$(ServerState)" }
else
{
  $log = $servers[0].Key
  $id = $servers[0].Value
  Copy-Item $KppExe $copy -Force
  (Get-Item $copy).LastWriteTime = (Get-Date).AddMinutes(1)
  if (-not (Ended $id 60)) { Fail "the server ($id) still runs 60 s after its kpp changed" }
  elseif (-not (Select-String -Path $log -SimpleMatch 'changed: exiting' -Quiet)) { Fail "the server's log does not say why it ended: $(Get-Content $log -Tail 2)" }
}

# 2. --stop-all-servers stops every server (two of the new kpp's, for two programs).
Build 'one'
Build 'two'
$running = @(RunningServers 2 | ForEach-Object { $_.Value } | Sort-Object -Unique)
if ($running.Count -ne 2) { Fail "$($running.Count) servers running after two builds, 2 expected: $script:lastReport$(ServerState)" }
$ErrorActionPreference = 'Continue'
$said = & $copy --stop-all-servers 2>&1 | Out-String
$ErrorActionPreference = 'Stop'
if ($said -notmatch '2 compile servers stopped') { Fail "--stop-all-servers said: $said" }
foreach ($id in $running) { if (-not (Ended $id 30)) { Fail "the server $id still runs after --stop-all-servers" } }

# 3. The server directory stays bounded: a server's start removes what is more than ten minutes old and
# in no one's use (a copy of kpp whose server ended, the files of a key without a copy, a verify's
# outputs, a copy's part), and leaves a running server's copy and its files, a copy a client holds
# open (one it is starting) and what is younger.
$dir = "$work\tmp\kpp-server"
function Plant([string]$name, [bool]$old)
{
  $path = "$dir\$name"
  Set-Content -Encoding ascii $path 'planted'
  if ($old) { $t = (Get-Date).AddHours(-2); (Get-Item $path).CreationTime = $t; (Get-Item $path).LastWriteTime = $t }
}
# What the servers above left (their copies and logs, none running now) is made two hours old: the
# copy of the replaced kpp's server goes, the one 'one' runs from again (below) stays.
$earlier = @(Get-ChildItem $dir -File)
foreach ($f in $earlier) { $t = (Get-Date).AddHours(-2); $f.CreationTime = $t; $f.LastWriteTime = $t }
# The server of 1., which ended when its kpp was replaced: its copy and log, old and unused.
$replaced = @(Select-String -Path "$dir\*.log" -SimpleMatch 'changed: exiting' | ForEach-Object Path)
if ($replaced.Count -ne 1) { Fail "$($replaced.Count) logs of a server whose kpp changed, 1 expected" }
$replaced += $replaced | ForEach-Object { Join-Path $dir ('kpp-server-' + [IO.Path]::GetFileNameWithoutExtension($_) + '.exe') }
# The copies of this kpp keep its write time, as CopyFile leaves it (a copy whose size and time are not its kpp's is
# another kpp's, deleted and made again: 7.): old by their creation time alone.
$replacedNames = @($replaced | ForEach-Object { Split-Path -Leaf $_ })
foreach ($f in $earlier) { if ($f.Name -like 'kpp-server-*.exe' -and $replacedNames -notcontains $f.Name) { $f.LastWriteTimeUtc = (Get-Item $copy).LastWriteTimeUtc } }
# (ffffffffffffffff.exe: an older kpp's copy, named by its key alone)
$gone = 'kpp-server-aaaaaaaaaaaaaaaa.exe', 'aaaaaaaaaaaaaaaa.log', 'aaaaaaaaaaaaaaaa.args', 'dddddddddddddddd.log', 'verify.4242.out', 'verify.4242.err', 'kpp-server-eeeeeeeeeeeeeeee.exe.999', 'ffffffffffffffff.exe', 'ffffffffffffffff.log'
$stay = 'kpp-server-bbbbbbbbbbbbbbbb.exe', 'bbbbbbbbbbbbbbbb.log', 'kpp-server-cccccccccccccccc.exe', 'cccccccccccccccc.log'
foreach ($name in $gone + 'kpp-server-bbbbbbbbbbbbbbbb.exe', 'bbbbbbbbbbbbbbbb.log') { Plant $name $true }
foreach ($name in 'kpp-server-cccccccccccccccc.exe', 'cccccccccccccccc.log') { Plant $name $false }
$held = [IO.File]::Open("$dir\kpp-server-bbbbbbbbbbbbbbbb.exe", 'Open', 'Read', 'Read') # (as startServer holds the copy it starts)
# A running server whose copy and log are old ('one' runs again from its aged copy): its copy is its
# image, which is not deleted.
Build 'one'
# (A key's log is appended to: its latest server is its last "started" line, not Servers' first.)
$runningServer = @(Get-ChildItem "$dir\*.log" | ForEach-Object {
  $last = @(Select-String -Path $_.FullName -Pattern '\[(\d+)\] started') | Select-Object -Last 1
  if ($last) { [pscustomobject]@{ Key = $_.FullName; Value = [int]$last.Matches[0].Groups[1].Value } }
} | Where-Object { Alive $_.Value }) | Select-Object -First 1
if (-not $runningServer) { Fail "no server runs after building one" }
$runningCopy = Join-Path $dir ('kpp-server-' + [IO.Path]::GetFileNameWithoutExtension($runningServer.Key) + '.exe')
if ((Get-Item $runningCopy).CreationTime -gt (Get-Date).AddHours(-1)) { Fail "'one' did not run from its aged copy: the check proves nothing" }
Build 'two' # (another key: its server's start prunes)
$held.Close()
foreach ($name in $gone) { if (Test-Path "$dir\$name") { Fail "$name is still in the server directory: stale and in no one's use" } }
foreach ($name in $stay) { if (-not (Test-Path "$dir\$name")) { Fail "$name was deleted: held open, or younger than ten minutes" } }
foreach ($path in $runningCopy, $runningServer.Key) { if (-not (Test-Path $path)) { Fail "a running server's $(Split-Path -Leaf $path) was deleted" } }
foreach ($path in $replaced) { if (Test-Path $path) { Fail "$(Split-Path -Leaf $path), of the server whose kpp was replaced, is still there" } }
$ErrorActionPreference = 'Continue'
& $copy --stop-all-servers 2>&1 | Out-Null
$ErrorActionPreference = 'Stop'

# 4. One server for Visual Studio's builds and a terminal's: --msvc-diagnostics is not in the key
# (server.cpp, serverKey). The server marks each diagnostic's place and the client writes it in its
# own form (source.hpp, renderDiagnostics): `path(line)` with --msvc-diagnostics, `path:line`
# without, with the column under --diagnostic-columns (which is in the key: another server). The
# errors come in the order and the words of a build without a server; a replay (no input changed)
# is in the asking client's form, not the first's.
Set-Content -Encoding ascii "$work\bad.kpp" "int main()`n{`n  int a = noSuchName;`n  return a + otherMissing;`n}"
function Errors([string[]]$options)
{
  $ErrorActionPreference = 'Continue'
  $out = & $copy @options --std $std --exe "$work\bad.exe" "$work\bad.kpp" 2>&1 | ForEach-Object { "$_" }
  $ErrorActionPreference = 'Stop'
  return @($out | Where-Object { $_ -match ': error: ' })
}
foreach ($columns in @($false, $true))
{
  $c = @(if ($columns) { '--diagnostic-columns' })
  $alone = Errors $c
  foreach ($msvc in @($true, $false, $true))
  {
    $m = @(if ($msvc) { '--msvc-diagnostics' })
    $place = if ($msvc) { if ($columns) { '\(3,\d+\)' } else { '\(3\)' } } else { if ($columns) { ':3:\d+' } else { ':3' } }
    $got = Errors (@('--server') + $m + $c)
    $want = Errors ($m + $c)
    $what = "kpp --server $($m + $c -join ' ')"
    if ($got.Count -ne 2 -or $got[0] -notmatch "bad\.kpp$place`: error: .*noSuchName") { Fail "${what}: the errors are not in its form:`n$($got -join "`n")" }
    elseif (($got -join "`n") -match "[\x01\x02\x03]") { Fail "${what}: a marked place was written as it is" }
    elseif (-not $msvc -and ($got -join "`n") -ne ($alone -join "`n")) { Fail "${what}: not what a build without a server writes:`n$($got -join "`n")`nwithout a server:`n$($alone -join "`n")" }
    elseif ($msvc -and ((@($got) | Sort-Object) -join "`n") -ne ((@($want) | Sort-Object) -join "`n")) { Fail "${what}: other errors than without a server:`n$($got -join "`n")`nwithout a server:`n$($want -join "`n")" }
  }
  # (each process once: a stopped server's id may be the next one's, its old log naming it too, CI 2026-11-05)
  $running = @(RunningServers 1 | ForEach-Object { $_.Value } | Sort-Object -Unique)
  if ($running.Count -ne 1) { Fail "kpp --server $($c -join ' '), with and without --msvc-diagnostics: $($running.Count) servers running, 1 expected$(ServerState)" }
  $ErrorActionPreference = 'Continue'
  & $copy --stop-all-servers 2>&1 | Out-Null
  $ErrorActionPreference = 'Stop'
  foreach ($id in $running) { Ended $id 30 | Out-Null }
}

# A build with nothing changed is a replay (the server's log: "no input changed") whatever Visual
# Studio's own variables say (VSTEL_CurrentSolutionBuildID changes with each of its builds; thread K,
# 2026-11-05), and not one when a variable a build may read changed (any other: here KPP_FINGERPRINT_TEST).
function Replays() { @(Get-ChildItem "$work\tmp\kpp-server\*.log" -ErrorAction SilentlyContinue | ForEach-Object { Get-Content $_.FullName } | Where-Object { $_ -match 'no input changed' }).Count }
Build 'one'
$before = Replays
foreach ($step in @(@('VSTEL_CurrentSolutionBuildID', 1), @('ServiceHubLogSessionKey', 1), @("VsPerMonitorDpiAwarenessEnabled.$PID", 1), @('KPP_FINGERPRINT_TEST', 0)))
{
  Set-Item "env:$($step[0])" ([guid]::NewGuid().ToString())
  Build 'one'
  $after = Replays
  if ($after - $before -ne $step[1]) { Fail "a build with nothing changed but $($step[0]): $(if ($step[1]) { 'not a replay' } else { 'a replay, though a variable a build may read changed' })" }
  $before = $after
  Remove-Item "env:$($step[0])"
  Build 'one' # (the variable gone: a build of its own, then the next step's starts from it)
  $before = Replays
}
$ErrorActionPreference = 'Continue'
& $copy --stop-all-servers 2>&1 | Out-Null
$ErrorActionPreference = 'Stop'

# 5. A client waits for the server it started while that process runs, up to 120 s: the pipe, a server's first work, came
# 21 s late here (KPP_SERVER_START_DELAY_MS), past the 20 s after which a client built in its own process until 2026-11-12
# (H: beside other work a server came up after that, and the client made the same full build itself). A line after 10 s
# says what the client waits for, and the server's log has how long the connect took.
$env:KPP_SERVER_START_DELAY_MS = '21000'
$ErrorActionPreference = 'Continue'
$report = & $copy --server --std $std --exe "$work\two.exe" "$work\two.kpp" 2>&1 | Out-String
$code = $LASTEXITCODE
$ErrorActionPreference = 'Stop'
Remove-Item env:KPP_SERVER_START_DELAY_MS
$reached = @(Select-String -Path "$work\tmp\kpp-server\*.log" -Pattern 'client: connect: reached, ([\d.]+) s after starting the server' |
  ForEach-Object { [double]::Parse($_.Matches[0].Groups[1].Value, [Globalization.CultureInfo]::InvariantCulture) })
if ($code -ne 0 -or $report -match 'no compile server could be reached') { Fail "a server whose pipe came 21 s late: the client did not wait for it (exit $code): $report" }
elseif ($report -notmatch 'waiting for the compile server this build started \(process \d+\), 10 s so far') { Fail "a server whose pipe came 21 s late: no line says what the client waits for: $report" }
elseif (-not ($reached | Where-Object { $_ -ge 21 })) { Fail "a server whose pipe came 21 s late: its log does not say the connect took that long ($($reached -join ', ') s)" }
$ErrorActionPreference = 'Continue'
& $copy --stop-all-servers 2>&1 | Out-Null
$ErrorActionPreference = 'Stop'

# 6. A client never reaches a server of another kpp, whatever the two files' stamps are (kovarex, 2026-11-21: Visual Studio's
# builds of a newly installed kpp kept reaching the old one's server until he ended it by hand): kpp's version and commit are
# in the key. KPP_SERVER_VERSION_TEST stands in for another version of the same file: a server of its own, two running.
Build 'one'
$env:KPP_SERVER_VERSION_TEST = '0.0.0-another'
Build 'one'
Remove-Item env:KPP_SERVER_VERSION_TEST
$running = @(RunningServers 2 | ForEach-Object { $_.Value } | Sort-Object -Unique)
if ($running.Count -ne 2) { Fail "$($running.Count) servers running after the same build by two versions of kpp, 2 expected (one served both): $script:lastReport$(ServerState)" }
$ErrorActionPreference = 'Continue'
& $copy --stop-all-servers 2>&1 | Out-Null
$ErrorActionPreference = 'Stop'

# A client that reaches no server builds in its own process and says why (kovarex's obyvak, 2026-11-10: the
# message alone said nothing of the reason). A TEMP that cannot be written; a KEY.exe that is no program; a
# pipe of the key that this client may not open (a server run elevated).
$unreachable = "$work\unreachable"
New-Item -ItemType Directory -Force $unreachable | Out-Null
function Unreachable([string]$what, [string]$pattern)
{
  $ErrorActionPreference = 'Continue'
  $output = (& $copy --server --quiet --std $std --exe "$unreachable\one.exe" "$work\one.kpp" 2>&1 | ForEach-Object { "$_" }) -join "`n"
  $code = $LASTEXITCODE
  $ErrorActionPreference = 'Stop'
  if ($code -ne 0) { Fail "$what`: the build in the client's process failed (exit $code): $output" }
  if ($output -notmatch 'no compile server could be reached \(' -or $output -notmatch $pattern) { Fail "$what`: the message does not say why: $output" }
  if ($output -notmatch 'step by step' -or $output -notmatch 'folder: ' -or $output -notmatch 'log: ') { Fail "$what`: no steps: $output" }
}
& $copy --stop-all-servers 2>&1 | Out-Null
$env:TMP = "$work\no\such\folder"
$env:TEMP = $env:TMP
Unreachable 'a temporary folder that does not exist' 'could not be copied'
$env:TMP = "$work\tmp"
$env:TEMP = $env:TMP
$ErrorActionPreference = 'Continue'
& $copy --server --quiet --std $std --exe "$unreachable\one.exe" "$work\one.kpp" 2>&1 | Out-Null
$ErrorActionPreference = 'Stop'
$key = (Get-ChildItem "$work\tmp\kpp-server\*.args" | Where-Object { [IO.File]::ReadAllText($_.FullName).Contains('unreachable') } | Select-Object -First 1).BaseName
if (-not $key) { Fail 'no key found for the unreachable checks' }
else
{
  & $copy --stop-all-servers 2>&1 | Out-Null
  $image = "$work\tmp\kpp-server\kpp-server-$key.exe"
  for ($try = 0; $try -lt 100 -and (Test-Path $image); $try++) { try { Remove-Item -Force $image } catch { Start-Sleep -Milliseconds 100 } }
  # 7. A copy of another kpp left under the key (its size and time not this kpp's) is never run: the client deletes it, copies
  # itself and reaches the server it starts.
  Set-Content -Encoding ascii $image 'another kpp'
  $ErrorActionPreference = 'Continue'
  $output = (& $copy --server --quiet --std $std --exe "$unreachable\one.exe" "$work\one.kpp" 2>&1 | ForEach-Object { "$_" }) -join "`n"
  $code = $LASTEXITCODE
  $ErrorActionPreference = 'Stop'
  if ($code -ne 0 -or $output -match 'no compile server could be reached') { Fail "a copy of another kpp under the key: the client ran it, no server reached (exit $code): $output" }
  elseif (-not (Select-String -Path "$work\tmp\kpp-server\$key.log" -SimpleMatch "was another kpp's, deleted" -Quiet)) { Fail "a copy of another kpp under the key: the server's log does not say it was deleted: $(Get-Content "$work\tmp\kpp-server\$key.log" -Tail 6)" }
  $ErrorActionPreference = 'Continue'
  & $copy --stop-all-servers 2>&1 | Out-Null
  $ErrorActionPreference = 'Stop'
  for ($try = 0; $try -lt 100 -and (Test-Path $image); $try++) { try { Remove-Item -Force $image } catch { Start-Sleep -Milliseconds 100 } }
  # A server image that is no program, of kpp's size and time (so taken for its copy).
  [IO.File]::WriteAllBytes($image, (New-Object byte[] (Get-Item $copy).Length))
  (Get-Item $image).LastWriteTimeUtc = (Get-Item $copy).LastWriteTimeUtc
  Unreachable 'a server image that is no program' 'could not be started'
  Remove-Item -Force $image
  $security = New-Object IO.Pipes.PipeSecurity
  $security.AddAccessRule((New-Object IO.Pipes.PipeAccessRule ([Security.Principal.WindowsIdentity]::GetCurrent().User), 'ReadWrite', 'Deny'))
  $security.AddAccessRule((New-Object IO.Pipes.PipeAccessRule ([Security.Principal.WindowsIdentity]::GetCurrent().User), 'CreateNewInstance', 'Allow'))
  $held = New-Object IO.Pipes.NamedPipeServerStream ("kpp-server-$key"), 'InOut', 1, 'Byte', 'None', 0, 0, $security
  Unreachable 'a pipe this client may not open' 'denied'
  $held.Dispose()
  $ErrorActionPreference = 'Continue'
  & $copy --stop-all-servers 2>&1 | Out-Null
  $ErrorActionPreference = 'Stop'
}

# A server that waits gives the allocator's free memory back (allocator.hpp, trim), on its idle check's thread,
# while a client may come: the trim run again and again beside threads that allocate, free each other's blocks
# and end must leave every block as it was, and give memory back once all are free.
$ErrorActionPreference = 'Continue'
$env:KPP_ALLOCATOR_TRIM_TEST = '1'
$said = (& $copy --version 2>&1) -join "`n"
$trimExit = $LASTEXITCODE
$env:KPP_ALLOCATOR_TRIM_TEST = $null
$ErrorActionPreference = 'Stop'
if ($trimExit -ne 0 -or $said -notmatch '(?m)^allocator trim: checked\r?$') { Fail "the allocator's trim beside allocating threads (exit $trimExit): $(($said -split "`n") | Select-Object -Last 2)" }

StopLeftovers
if ($failed -eq 0) { "ok   servers: one exits when its kpp changes, --stop-all-servers stops them all, stale server files go, one server writes each client's diagnostic form, Visual Studio's own variables leave a replay a replay, a client waits for a server that starts slowly, no client reaches another kpp's server or runs another kpp's copy" }
exit $failed

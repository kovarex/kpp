# The natvis of a --debug-info build (docs/debugging.md, "Values in Visual Studio"): builds
# natvis\values.kpp, runs it, and checks that kpp warned of no rule a library change broke, that
# the .natvis is valid by Visual Studio's natvis.xsd, that the link put it into the PDB (a named
# stream /src/files/PATH, PATH the .natvis's, lower case; llvm-pdbutil) and that its rules are the ones natvis\values.expected
# lists. run_tests.cmd runs it, and again with -Backend tpde: the same builds with KPP_BACKEND=tpde, whose functions'
# CodeView kpp writes itself (src/Kir/KirCodeView.cpp), linked with the same rules. -Update writes values.expected from
# this run.
param([string]$KppExe = "$PSScriptRoot\..\build\kpp.exe", [switch]$Update, [string]$Backend = '')
$ErrorActionPreference = 'Stop'
$KppExe = (Resolve-Path $KppExe).Path # (the project's build runs in its own directory)
$work = Join-Path $PSScriptRoot '..\build\tests\natvis'
if ($Backend)
{
  $env:KPP_BACKEND = $Backend
  $work += "-$Backend"
}
if ($Backend -eq 'tpde' -and -not ((& $KppExe --version) -match '^back end: .*TPDE')) { "skipped: this kpp has no TPDE"; exit 3 }
New-Item -ItemType Directory -Force $work | Out-Null
$work = (Resolve-Path $work).Path
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath
$pdbutil = Join-Path $vs 'VC\Tools\Llvm\x64\bin\llvm-pdbutil.exe'
$xsd = Join-Path $vs 'Xml\Schemas\1033\natvis.xsd'
$exe = Join-Path $work 'values.exe'
$natvis = Join-Path $work 'values.natvis'
Remove-Item $natvis -ErrorAction SilentlyContinue

$ErrorActionPreference = 'Continue'
$log = & $KppExe --quiet --debug-info --exe $exe (Join-Path $PSScriptRoot 'natvis\values.kpp') 2>&1 | ForEach-Object { "$_" }
$code = $LASTEXITCODE
$ErrorActionPreference = 'Stop'
if ($code -ne 0) { "FAIL natvis$(if ($Backend) { " ($Backend)" }): compile (exit $code)"; $log | Select-Object -Last 5 | ForEach-Object { "  $_" }; exit 1 }
$warnings = @($log | Where-Object { $_ -match 'warning: natvis' })
if ($warnings) { "FAIL natvis$(if ($Backend) { " ($Backend)" }): kpp left rules out"; $warnings | ForEach-Object { "  $_" }; exit 1 }
$out = & $exe
if ("$out" -ne '2 kpp 51 2 1 5 false 4 12 gear 40 -20 2 9 3 1 3 2 false 6 96') { "FAIL natvis$(if ($Backend) { " ($Backend)" }): the program printed $out"; exit 1 }
if (-not (Test-Path $natvis)) { "FAIL natvis$(if ($Backend) { " ($Backend)" }): no $natvis"; exit 1 }

# Visual Studio's schema.
$settings = New-Object System.Xml.XmlReaderSettings
$settings.Schemas.Add('http://schemas.microsoft.com/vstudio/debugger/natvis/2010', $xsd) | Out-Null
$settings.ValidationType = 'Schema'
$script:invalid = @()
$settings.add_ValidationEventHandler({ param($sender, $e) $script:invalid += "line $($e.Exception.LineNumber): $($e.Message)" })
try
{
  $reader = [System.Xml.XmlReader]::Create($natvis, $settings)
  while ($reader.Read()) { }
  $reader.Close()
}
catch { $script:invalid += $_.Exception.Message }
if ($script:invalid) { "FAIL natvis$(if ($Backend) { " ($Backend)" }): not valid by natvis.xsd"; $script:invalid | Select-Object -First 5 | ForEach-Object { "  $_" }; exit 1 }

# In the PDB, at the file's size.
$size = (Get-Item $natvis).Length
$streams = (& $pdbutil dump --named-streams (Join-Path $work 'values.pdb')) -join "`n"
if ($streams -notmatch "/src/files/\S*values\.natvis\s+Index: \d+\s+Size in bytes: $size\b") { "FAIL natvis$(if ($Backend) { " ($Backend)" }): the PDB has no /src/files/...values.natvis of $size bytes"; exit 1 }

# Its rules.
$names = @(([xml](Get-Content $natvis -Raw)).AutoVisualizer.Type | ForEach-Object { $_.Name })
$expectedPath = Join-Path $PSScriptRoot 'natvis\values.expected'
if ($Update) { [IO.File]::WriteAllLines($expectedPath, [string[]]$names); "natvis.ps1: wrote $expectedPath"; exit 0 }
$d = Compare-Object @(Get-Content $expectedPath) $names -SyncWindow 0
if ($d) { "FAIL natvis$(if ($Backend) { " ($Backend)" }): its rules differ from natvis\values.expected"; $names | ForEach-Object { "  $_" }; exit 1 }

# debugValue() (docs/debugging.md, "debugValue"): Fixed<8>'s rule computes its value with its own
# scale, Item's shows its name (a text view), Force's and Stack's are text views, Angle's inlines its toTurns(); a body the debugger cannot compute (a free function's call, a
# non-const debugValue) is the build's error, naming the file and line, with or without debug information.
$types = @(([xml](Get-Content $natvis -Raw -Encoding UTF8)).AutoVisualizer.Type)
$fixed = @($types | Where-Object { $_.Name -eq 'Fixed<8>' })[0]
$item = @($types | Where-Object { $_.Name -eq 'Item' })[0]
if (-not $fixed -or $fixed.DisplayString -ne '{(double)value * 0.00390625,g}') { "FAIL natvis$(if ($Backend) { " ($Backend)" }): Fixed<8>'s debugValue rule is '$($fixed.DisplayString)'"; exit 1 }
if (-not $item -or $item.DisplayString -ne '{name,sb}') { "FAIL natvis$(if ($Backend) { " ($Backend)" }): Item's debugValue rule is '$($item.DisplayString)'"; exit 1 } # (a String: a text view)
$load = @($types | Where-Object { $_.Name -eq 'Load' })[0]
$shown = @($load.ChildNodes | Where-Object { $_.LocalName -eq 'DisplayString' } | ForEach-Object { "$($_.GetAttribute('Condition'))|$($_.InnerText)" }) -join ' '
if ($shown -ne 'empty|{0,g} |{((double)weight.value * 0.000244140625) * 2,g}') { "FAIL natvis$(if ($Backend) { " ($Backend)" }): Load's debugValue rule is '$shown'"; exit 1 }
$angle = @($types | Where-Object { $_.Name -eq 'Angle' })[0]
if (-not $angle -or $angle.DisplayString -ne '{((double)value * 2.3283064365386963e-10),g}') { "FAIL natvis$(if ($Backend) { " ($Backend)" }): Angle's debugValue rule is '$($angle.DisplayString)'"; exit 1 }
$force = @($types | Where-Object { $_.Name -eq 'Force' })[0]
$shown = @($force.ChildNodes | Where-Object { $_.LocalName -eq 'DisplayString' } | ForEach-Object { "$($_.GetAttribute('Condition'))|$($_.InnerText)" }) -join ' '
if ($shown -ne 'index == 1|player |{{index={(int)(index)}}}') { "FAIL natvis$(if ($Backend) { " ($Backend)" }): Force's text view is '$shown'"; exit 1 }
$stack = @($types | Where-Object { $_.Name -eq 'Stack' })[0]
if (-not $stack -or $stack.DisplayString -ne '{count} x {name,sb} ({weight,g})') { "FAIL natvis$(if ($Backend) { " ($Backend)" }): Stack's text view is '$($stack.DisplayString)'"; exit 1 }
function Displays([string]$name) { @(@($types | Where-Object { $_.Name -eq $name })[0].ChildNodes | Where-Object { $_.LocalName -eq 'DisplayString' } | ForEach-Object { "$($_.GetAttribute('Condition'))|$($_.InnerText)" }) -join ' ' }
foreach ($case in @(@('Heading', '|{(Heading::Enum)value}'), @('Shape', '|side {(*(Square*)this).side}'), @('Pointing<Square>', '|{(Square*)target}'),
                    @('Short', 'onHeap == 0|{inPlace,s8b} onHeap == 2|(shared) |{heap,[length]s8b}'),
                    # the types' own names and conversions: a switch's signs (an end in abort(): ?), a comparison with a
                    # named constant, std::Text pieces and a choice between texts, a member's conversion to String
                    @('Sign', "value == 0|> value == 1|< value == 2|$([char]0x2265) |?"), @('Team', 'index == 1|red |{{index={(int)(index)}}}'),
                    @('Release', 'branch.version != 0|{(unsigned int)major}.{(unsigned int)minor} (branch) |{(unsigned int)major}.{(unsigned int)minor}'),
                    @('Station', '|{name.value,sb}'),
                    # another object's debugValue in a text: that object by its own rule
                    @('Match', '|{left} vs {right}'),
                    # the game's ID<T> through its real getName: a static data member by its debugger name, a Vector's
                    # element, `if constexpr`'s branch, a static function called with the object, its assert a case first
                    # where the code reaches it (getName calls getPrototype only for an index other than 0)
                    @('Handle<Part>', '!(index == 0) && !(index < Registry<Part>::all.length)|assert failed: handle.index < Registry<T>::all.size() index == 0|{{0}} |{{{index}, {Registry<Part>::all.items[index]->name,sb}}}'),
                    # a set of flags: the names of the flags set, A | B | C, a chain of views a flag (OVERRIDE, a second
                    # name, left out), the bits no flag names last, {} when none; Visual Studio showed it (tools\vs\vsix\debugger-check.ps1)
                    @('Usage', '(__kpp_bits & 0x1) != 0 && (__kpp_bits & 0xfffffffffffffffe) != 0|UPGRADED | {*this,view(kpp1)} (__kpp_bits & 0x1) != 0|UPGRADED |{*this,view(kpp1)} (__kpp_bits & 0x4) != 0 && (__kpp_bits & 0xfffffffffffffffa) != 0|OWNED | {*this,view(kpp2)} (__kpp_bits & 0x4) != 0|OWNED |{*this,view(kpp2)} (__kpp_bits & 0x8) != 0 && (__kpp_bits & 0xfffffffffffffff2) != 0|LOOTED | {*this,view(kpp3)} (__kpp_bits & 0x8) != 0|LOOTED |{*this,view(kpp3)} |{(unsigned long long)(__kpp_bits & 0xfffffffffffffff2)} __kpp_bits == 0|{{}} |{*this,view(kpp0)}')))
{
  $shown = Displays $case[0]
  if ($shown -ne $case[1]) { "FAIL natvis$(if ($Backend) { " ($Backend)" }): $($case[0])'s debugValue rule is '$shown', not '$($case[1])'"; exit 1 }
}
# The game's SignalIDBase: its view through its typeToStr and getName, getName's getPrototype through applyOrAbort's
# generic lambda per type, which makes the type's Handle (getRaw<T>: T::fromIndex, a constructed value) and asks it
# for its prototype; apply's abort() after its switch is shown where the code reaches it, like an assert. In each
# type's case only that type's list: getName is translated knowing typeToStr's case, so apply's switch takes its one
# case; an assert's condition has no `!(type == 0)` beside `type == 1` (design.md 26).
$shown = Displays 'Signal'
$want = '(Signal::Type)((unsigned char)(value >> 16)) == 0 && !(value == 0) && !(((unsigned short)((unsigned short)value)) < Registry<Part>::all.length)|assert failed: handle.index < Registry<T>::all.size() (Signal::Type)((unsigned char)(value >> 16)) == 1 && !(value == 0) && !(((unsigned short)((unsigned short)value)) < Registry<Fluid>::all.length)|assert failed: handle.index < Registry<T>::all.size() !((Signal::Type)((unsigned char)(value >> 16)) == 0) && !((Signal::Type)((unsigned char)(value >> 16)) == 1) && !(value == 0)|reaches abort() (Signal::Type)((unsigned char)(value >> 16)) == 0 && value == 0|{{part }} (Signal::Type)((unsigned char)(value >> 16)) == 0|{{part {((Prototype*)(Registry<Part>::all.items[((unsigned short)((unsigned short)value))]))->name,sb}}} (Signal::Type)((unsigned char)(value >> 16)) == 1 && value == 0|{{fluid }} (Signal::Type)((unsigned char)(value >> 16)) == 1|{{fluid {((Prototype*)(Registry<Fluid>::all.items[((unsigned short)((unsigned short)value))]))->name,sb}}} value == 0|{{? }} |{{? {((Prototype*)0)->name,sb}}}'
if ($shown -ne $want) { "FAIL natvis$(if ($Backend) { " ($Backend)" }): Signal's debugValue rule is '$shown', not '$want'"; exit 1 }
# Containers' elements (kovarex, 2026-11-13, option C): their own begin() and end() and their iterator's ==, * and ++
# as natvis's loop: Ring (the game's CompactDeque: an iterator template of an index, operator[] with its wrap
# reassigning its parameter, asserts on the way as breaks), Shelf (Inventory: a pointer iterator) and Chain
# (IntrusiveList: a sentinel link). Visual Studio showed their elements (tools\vs\vsix\debugger-check.ps1).
function Loop([string]$name)
{
  $list = @($types | Where-Object { $_.Name -eq $name })[0].Expand.CustomListItems
  $parts = @(@($list.Variable) | ForEach-Object { "var $($_.Name)=$($_.InitialValue)" })
  $parts += @($list.Loop.ChildNodes | Where-Object { $_.NodeType -eq 'Element' } | ForEach-Object { if ($_.LocalName -eq 'Break') { "break $($_.Condition)" } else { "$($_.LocalName.ToLower()) $($_.InnerText)" } })
  $parts -join ' | '
}
foreach ($case in @(@('Ring<int32>', 'var __kpp_index=0 | break __kpp_index == count | break !(__kpp_index < count) | break !((head + __kpp_index) < capacity * 2) | item (items[((head + __kpp_index) >= capacity ? (head + __kpp_index) - capacity : (head + __kpp_index))]) | exec __kpp_index = __kpp_index + 1'),
                    @('Shelf', 'var __kpp_it=data | break __kpp_it == data + size | item *__kpp_it | exec __kpp_it = __kpp_it + 1'),
                    @('Chain', 'var __kpp_at=head.next | break __kpp_at == &head | item (*__kpp_at) | exec __kpp_at = __kpp_at->next')))
{
  $shown = Loop $case[0]
  if ($shown -ne $case[1]) { "FAIL natvis$(if ($Backend) { " ($Backend)" }): $($case[0])'s elements are '$shown', not '$($case[1])'"; exit 1 }
}
# A class's own listing of its children (debugItems, kovarex 2026-11-13: "We need custom debugItems"), over its
# begin() and end(): Tree (the game's PropertyTree) lists its children's Span where it is a list, none for a leaf;
# its rows leave its anonymous union out.
$tree = @($types | Where-Object { $_.Name -eq 'Tree' })[0]
$shown = "$((@($tree.Expand.Item) | ForEach-Object { $_.Name }) -join ' ') | $($tree.Expand.ArrayItems.Condition) $($tree.Expand.ArrayItems.Size) $($tree.Expand.ArrayItems.ValuePointer) | $(Displays 'Tree')"
if ($shown -ne 'name kind children used | kind == 1 children.length children.items | kind == 1|{{ {name,sb}, {kind,en} }} |{{ {name,sb}, {number}, {kind,en} }}' -or $tree.Expand.CustomListItems)
{ "FAIL natvis$(if ($Backend) { " ($Backend)" }): Tree's rule is '$shown'"; exit 1 }
# Their data members first (kovarex, 2026-11-13: "Yes", Inventory's handPosition beside its stacks).
foreach ($case in @(@('Ring<int32>', 'items capacity head count'), @('Shelf', 'data size'), @('Chain', 'head')))
{
  $rows = @(@($types | Where-Object { $_.Name -eq $case[0] })[0].Expand.Item | ForEach-Object { $_.Name }) -join ' '
  if ($rows -ne $case[1]) { "FAIL natvis$(if ($Backend) { " ($Backend)" }): $($case[0])'s rows are '$rows', not '$($case[1])'"; exit 1 }
}
$rows = @(@(@($types | Where-Object { $_.Name -eq 'Usage' })[0].Expand.Item) | ForEach-Object { "$($_.Name)=$($_.InnerText)" }) -join ' '
if ($rows -ne 'UPGRADED=(__kpp_bits & 0x1) != 0 OWNED=(__kpp_bits & 0x4) != 0 LOOTED=(__kpp_bits & 0x8) != 0 OVERRIDE=(__kpp_bits & 0x8) != 0 [bits]=__kpp_bits,x')
{ "FAIL natvis$(if ($Backend) { " ($Backend)" }): Usage's rows are '$rows'"; exit 1 }
$buffer = @($types | Where-Object { $_.Name -eq 'Buffer' })[0]
if ($buffer.DisplayString -ne '{{length={size}}}' -or $buffer.Expand.ArrayItems.Size -ne 'size' -or $buffer.Expand.ArrayItems.ValuePointer -ne 'data')
{ "FAIL natvis$(if ($Backend) { " ($Backend)" }): Buffer's debugValue rule is '$($buffer.DisplayString)'"; exit 1 }
$bad = Join-Path $work 'debugvalue-errors.kpp'
[IO.File]::WriteAllText($bad, "i32 twice(i32 x) { i32 doubled = 2 * x; return doubled; }`nstruct Counted`n{`n  i32 debugValue() const { return twice(this.n); }`n  i32 n = 0;`n};`n`n" +
  "struct Moving`n{`n  i32 debugValue() { return this.speed; }`n  i32 speed = 0;`n};`n`n" +
  "struct Listed`n{`n  i32 debugItems() const { return this.n; }`n  i32 n = 0;`n};`n`nint main()`n{`n  Counted c;`n  Moving m;`n  Listed l;`n  return c.n + m.speed + l.n;`n}`n")
$ErrorActionPreference = 'Continue'
$log = & $KppExe --quiet --debug-info --exe (Join-Path $work 'debugvalue-errors.exe') $bad 2>&1 | ForEach-Object { "$_" }
$code = $LASTEXITCODE
$ErrorActionPreference = 'Stop'
$log = $log -join "`n"
if ($code -eq 0 -or $log -notmatch 'debugvalue-errors\.kpp:1:\d+: error: debugValue of Counted cannot be shown by the debugger: the function it calls, twice: a statement other than' -or
    $log -notmatch 'debugvalue-errors\.kpp:10:\d+: error: debugValue, which the debugger shows Moving as, is a const member function without parameters' -or
    $log -notmatch 'debugvalue-errors\.kpp:16:\d+: error: debugItems of Listed cannot be shown by the debugger: a value other than a Span or a member that is a class')
{ "FAIL natvis$(if ($Backend) { " ($Backend)" }): debugValue bodies the debugger cannot compute: exit $code`n$log"; exit 1 }
# The same errors in a build without debug information, and in a check (the language server's).
foreach ($mode in @('--exe', (Join-Path $work 'debugvalue-plain.exe')), @('--check'))
{
  $ErrorActionPreference = 'Continue'
  $log = (& $KppExe --quiet @mode $bad 2>&1 | ForEach-Object { "$_" }) -join "`n"
  $code = $LASTEXITCODE
  $ErrorActionPreference = 'Stop'
  if ($code -eq 0 -or $log -notmatch 'debugvalue-errors\.kpp:1:\d+: error: debugValue of Counted cannot be shown by the debugger: the function it calls, twice: a statement other than')
  { "FAIL natvis$(if ($Backend) { " ($Backend)" }): debugValue's errors in a build with $($mode[0]) alone: exit $code`n$log"; exit 1 }
}

# A build with config::debug false (a release build): an assert is nothing there, its expression discarded code
# the checker leaves unresolved, so debugValue's translation leaves it out and the build has no error (the
# game's release build failed on PrototypeList::getPointer's assert, Handle's getPointer here, 2026-11-13).
foreach ($mode in @(@('--config', 'debug=false', '--debug-info', '--exe', (Join-Path $work 'values-nodebug.exe')), @('--release', '--check')))
{
  $ErrorActionPreference = 'Continue'
  $log = (& $KppExe --quiet @mode (Join-Path $PSScriptRoot 'natvis\values.kpp') 2>&1 | ForEach-Object { "$_" }) -join "`n"
  $code = $LASTEXITCODE
  $ErrorActionPreference = 'Stop'
  if ($code -ne 0) { "FAIL natvis$(if ($Backend) { " ($Backend)" }): a build with $($mode -join ' '): exit $code`n$log"; exit 1 }
}

# A program's own .natvis (build.kpp's Executable::natvis, kpp's --natvis): natvis\project builds
# values.kpp with point.natvis; its debug build's PDB holds both that file and the one kpp writes.
$project = Join-Path $work 'project'
if (Test-Path $project) { cmd /c rd /s /q "$project" }
New-Item -ItemType Directory -Force $project | Out-Null
Copy-Item (Join-Path $PSScriptRoot 'natvis\project\*') $project -Force
Copy-Item (Join-Path $PSScriptRoot 'natvis\values.kpp') $work
Push-Location $project
$ErrorActionPreference = 'Continue'
$log = & $KppExe values debug --debug-info --no-server 2>&1 # (no compile server left holding the directory) | ForEach-Object { "$_" }
$code = $LASTEXITCODE
$ErrorActionPreference = 'Stop'
Pop-Location
if ($code -ne 0) { "FAIL natvis$(if ($Backend) { " ($Backend)" }): the project with its own .natvis does not build (exit $code)"; $log | Select-Object -Last 5 | ForEach-Object { "  $_" }; exit 1 }
$pdb = Get-ChildItem $project -Recurse -Filter 'values.pdb' | Select-Object -First 1
$streams = if ($pdb) { (& $pdbutil dump --named-streams $pdb.FullName) -join "`n" } else { '' }
if ($streams -notmatch '/src/files/\S*point\.natvis' -or $streams -notmatch '/src/files/\S*values\.natvis')
{ "FAIL natvis$(if ($Backend) { " ($Backend)" }): the project's PDB lacks point.natvis or values.natvis"; exit 1 }
# Through a compile server: an edit of that .natvis alone is a new build, not the last one replayed
# (its size and time are in the replay's fingerprint, Driver/Compile.cpp): the PDB takes the new rules.
$served = Join-Path $work 'served'
New-Item -ItemType Directory -Force $served | Out-Null
$own = Join-Path $served 'point.natvis'
Copy-Item (Join-Path $PSScriptRoot 'natvis\project\point.natvis') $own -Force
$serverArgs = @('--quiet', '--debug-info', '--natvis', $own, '--exe', (Join-Path $served 'values.exe'), (Join-Path $PSScriptRoot 'natvis\values.kpp'))
$sizes = @()
foreach ($round in 1, 2)
{
  if ($round -eq 2) { Add-Content $own '<!-- edited: the rule file grows, nothing else changes -->' }
  $ErrorActionPreference = 'Continue'
  & $KppExe --server @serverArgs 2>&1 | Out-Null
  $code = $LASTEXITCODE
  $ErrorActionPreference = 'Stop'
  if ($code -ne 0) { & $KppExe --stop-server @serverArgs 2>&1 | Out-Null; "FAIL natvis$(if ($Backend) { " ($Backend)" }): the build through a compile server failed (exit $code)"; exit 1 }
  $streams = (& $pdbutil dump --named-streams (Join-Path $served 'values.pdb')) -join "`n"
  $sizes += if ($streams -match '/src/files/\S*point\.natvis\s+Index: \d+\s+Size in bytes: (\d+)') { [int]$Matches[1] } else { 0 }
}
& $KppExe --stop-server @serverArgs 2>&1 | Out-Null
if ($sizes[0] -le 0 -or $sizes[1] -ne (Get-Item $own).Length)
{ "FAIL natvis$(if ($Backend) { " ($Backend)" }): through a compile server the PDB's point.natvis is $($sizes -join ' then ') bytes, not the edited file's $((Get-Item $own).Length)"; exit 1 }
"ok   natvis$(if ($Backend) { " ($Backend)" }) ($($names.Count) rules, $size bytes, in the PDB; a project's own .natvis beside it, taken again when edited through a compile server)"
exit 0

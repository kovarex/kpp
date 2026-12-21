# --debug-info (docs/debugging.md): builds debuginfo\lines.kpp with line tables, runs it, and compares
# the lines of each of its functions in the PDB (llvm-pdbutil from Visual Studio's LLVM, in address
# order) with debuginfo\lines.expected, one function per row, the rows sorted; the compiler its
# objects name, kpp and its version; and debuginfo\values.kpp's variables and types (below)
# with debuginfo\values.expected. run_tests.cmd runs it, and again with -Backend tpde: the same build with
# KPP_BACKEND=tpde, whose functions' CodeView kpp writes itself (src/Kir/KirCodeView.cpp; docs/compile-speed.md, "The
# back end"), and which must give the same PDB. A build of one module is clang's (no back end in kpp), so that run builds
# values.kpp and names.kpp as 2 modules and 64.
param([string]$KppExe = "$PSScriptRoot\..\build\kpp.exe", [string]$Backend = '')
$ErrorActionPreference = 'Stop'
$work = Join-Path $PSScriptRoot '..\build\tests\debuginfo'
$moduleCounts = @('1', '64')
if ($Backend)
{
  $env:KPP_BACKEND = $Backend
  $work += "-$Backend"
  $moduleCounts = @('2', '64')
}
if ($Backend -eq 'tpde' -and -not ((& $KppExe --version) -match '^back end: .*TPDE')) { "skipped: this kpp has no TPDE"; exit 3 }
New-Item -ItemType Directory -Force $work | Out-Null
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath
$pdbutil = Join-Path $vs 'VC\Tools\Llvm\x64\bin\llvm-pdbutil.exe'
$exe = Join-Path $work 'lines.exe'
& $KppExe --quiet --debug-info --exe $exe (Join-Path $PSScriptRoot 'debuginfo\lines.kpp')
if ($LASTEXITCODE -ne 0) { "FAIL debug info$(if ($Backend) { " ($Backend)" }): compile"; exit 1 }
$out = & $exe
if ("$out" -ne '26') { "FAIL debug info$(if ($Backend) { " ($Backend)" }): the program printed $out"; exit 1 }
$rows = @()
$inFile = $false
foreach ($line in (& $pdbutil dump -l (Join-Path $work 'lines.pdb')))
{
  if ($line -match '^\S') { $inFile = $line -match 'debuginfo\\lines\.kpp' }
  elseif ($inFile -and $line -match '^  \S.*line/addr entries') { $rows += ,@() }
  elseif ($inFile -and $line -match '^\s+\d+ [0-9A-F]{8}') { $rows[-1] += @([regex]::Matches($line, '(\d+) [0-9A-F]{8}') | ForEach-Object { $_.Groups[1].Value }) }
}
$actual = @($rows | ForEach-Object { $_ -join ' ' } | Sort-Object)
# (TPDE's lines: its blocks of a loop in another order, and no line for a `do`, whose branch to the next block TPDE
# writes no code for: debuginfo\lines.tpde.expected.)
$expected = @(Get-Content (Join-Path $PSScriptRoot "debuginfo\lines$(if ($Backend -eq 'tpde') { '.tpde' }).expected"))
$d = Compare-Object $expected $actual -SyncWindow 0
if ($d)
{
  "FAIL debug info$(if ($Backend) { " ($Backend)" }): the line tables differ from tests\debuginfo\lines$(if ($Backend -eq 'tpde') { '.tpde' }).expected"
  $actual | ForEach-Object { "  $_" }
  exit 1
}
# Each of the program's objects names its compiler (S_COMPILE3): kpp and the version `kpp --version`
# gives, without "+dirty" (docs/build.md, "Versions").
$version = if ((& $KppExe --version | Select-Object -First 1) -match '^kpp ([^,+]+)') { $Matches[1] } else { 'unknown' }
$compilers = @()
$inProgram = $false
foreach ($line in (& $pdbutil dump -symbols (Join-Path $work 'lines.pdb')))
{
  if ($line -match '^\s*Mod \d+ \| `(.*)`') { $inProgram = $Matches[1] -match 'lines\.exe\.\d+\.o$' }
  elseif ($inProgram -and $line -match 'Ver = ([^,]*), language') { $compilers += $Matches[1] }
}
$others = @($compilers | Where-Object { $_ -ne "kpp $version" })
if ($compilers.Count -eq 0 -or $others.Count -gt 0) { "FAIL debug info$(if ($Backend) { " ($Backend)" }): the objects name their compiler '$(@($compilers | Sort-Object -Unique) -join "', '")', not 'kpp $version'"; exit 1 }

# Variables and types (docs/debugging.md, "Variables and types"): debuginfo\values.kpp built with
# --debug-info as one module and as 64 (its classes then defined in their home modules alone, every
# other module declaring them), run, and its PDB as llvm-pdbutil dumps it, summed up: inspect's
# parameters, locals and nested block with their types; each class's size, vtable pointer, bases and
# members (type, offset); the enum's underlying type and enumerators; kpp's integer typedefs (S_UDT
# int32, which a natvis rule's $T1 parses); the vtables' symbols. Both builds must give debuginfo\values.expected.
$script:records = @{}
# A type as a record names it: llvm-pdbutil's name for it, or the record's (a class's, a pointer's to
# its referent's, a bit field's type and bits).
function TypeName([string]$text)
{
  if ($text -match '^(0x[0-9A-F]+) \((.+)\)$') { return $Matches[2] }
  if ($text -match '^(0x[0-9A-F]+)( \(\))?$') { $index = $Matches[1] } else { return $text }
  $lines = $script:records[$index]
  if (-not $lines) { return $text }
  $body = ($lines | Select-Object -Skip 1) -join ' '
  if ($lines[0] -match 'LF_(CLASS|STRUCTURE|UNION|ENUM) \[size = \d+\] `(.+)`') { return $Matches[2] }
  if ($lines[0] -match 'LF_POINTER' -and $body -match 'referent = (0x[0-9A-F]+(?: \([^)]*\))?), mode = (pointer|ref|rvalue ref)')
  {
    $referent = $Matches[1]
    $suffix = @{ 'pointer' = '*'; 'ref' = '&'; 'rvalue ref' = '&&' }[$Matches[2]]
    return (TypeName $referent) + $suffix
  }
  if ($lines[0] -match 'LF_MODIFIER' -and $body -match 'referent = (0x[0-9A-F]+(?: \([^)]*\))?), modifiers = (\w+(?: \| \w+)*)')
  {
    $modifier = $Matches[2] -replace ' \| ', ' '
    return "$modifier $(TypeName $Matches[1])"
  }
  if ($lines[0] -match 'LF_BITFIELD' -and $body -match 'type = (0x[0-9A-F]+(?: \([^)]*\))?), bit offset = (\d+), # bits = (\d+)')
  {
    $at = $Matches[2]; $bits = $Matches[3]
    return "$(TypeName $Matches[1]) bits $bits at $at"
  }
  if ($lines[0] -match 'LF_ARRAY' -and $body -match 'size: (\d+), index type: .*, element type: (0x[0-9A-F]+(?: \([^)]*\))?)')
  {
    $bytes = $Matches[1]
    return "$(TypeName $Matches[2]) array of $bytes bytes"
  }
  return $text
}
# A pointer to a member function's `this`, which llvm-pdbutil's name for the type leaves out, with the
# function's `&` or `&&`: two bits of that pointer's record, seen in its bytes alone.
function MemberFunctionThis([string]$text)
{
  if ($text -notmatch '^(0x[0-9A-F]+)') { return '' }
  $body = $script:records[$Matches[1]] -join ' '
  if ($body -notmatch 'referent = (0x[0-9A-F]+)(?: \([^)]*\))?, mode = member fn pointer') { return '' }
  if (($script:records[$Matches[1]] -join ' ') -notmatch 'this type = (0x[0-9A-F]+)') { return '' }
  $self = $Matches[1]
  $ref = if (($script:records[$self] -join ' ') -match '0000: \w{8} \w{8} \w{4}([12])') { @{ '1' = ' &'; '2' = ' &&' }[$Matches[1]] } else { '' }
  return ", this $(TypeName $self)$ref"
}
function Summary([string]$pdb)
{
  $script:records = @{}
  $current = $null
  foreach ($line in (& $pdbutil dump -types -type-data $pdb))
  {
    if ($line -match '^\s*(0x[0-9A-F]+) \| LF_') { $current = $Matches[1]; $script:records[$current] = New-Object System.Collections.Generic.List[string] }
    if ($current) { $script:records[$current].Add($line) }
  }
  $out = New-Object System.Collections.Generic.List[string]
  # inspect's and its lambda's variables, each function's lines in the order the PDB has them, the
  # functions in their names' order (where a module puts them depends on the module count).
  $symbols = @(& $pdbutil dump -symbols $pdb)
  $functions = @{}
  $depth = 0
  $lines = $null
  for ($i = 0; $i -lt $symbols.Count; ++$i)
  {
    $line = $symbols[$i]
    if ($depth -eq 0)
    {
      if ($line -match 'S_GPROC32 \[size = \d+\] `(inspect(\(.*\)|::__lambda_\w+::operator\(\)\(.*\))|game::Square::(area|sideBy)|game::Square::sideBy::__lambda_\w+::operator\(\)\(.*\)|Qualified::bothOne|Qualified::leftOne|scoped\(int32\)|functionTypes\(int32\)|Cell<Cell<int32> >::bump)`')
      {
        $function = $Matches[1]
        $lines = New-Object System.Collections.Generic.List[string]
        $functions[$function] = $lines
        $lines.Add("function $function")
        # A member function is its class's (LF_MFUNCTION, whose type llvm-pdbutil names `R Class::(...)`):
        # the debugger evaluates `this` in it.
        if ($function -match '^(.*)::[^:(]+(\(.*\)( const)?)?$' -and $symbols[$i + 2].Contains($Matches[1] + '::(')) { $lines.Add("  member of $($Matches[1])") }
        $depth = 1
      }
      continue
    }
    if ($line -match '\| S_LOCAL \[size = \d+\] `(.*)`')
    {
      $name = $Matches[1]
      if ($symbols[$i + 1] -match 'type=(0x[0-9A-F]+(?: \(.*\))?), flags = (\w+)')
      {
        $kind = if ($Matches[2] -eq 'param') { 'parameter' } else { 'local' }
        $type = $Matches[1]
        $lines.Add(('  ' * $depth) + "$kind $name $(TypeName $type)$(MemberFunctionThis $type)")
      }
    }
    elseif ($line -match '\| S_BLOCK32') { $lines.Add(('  ' * $depth) + 'block'); ++$depth }
    elseif ($line -match '\| S_END') { --$depth }
  }
  foreach ($name in ($functions.Keys | Sort-Object)) { $out.AddRange($functions[$name]) }
  foreach ($name in 'game::Point', 'game::Shape', 'game::Square', 'Flags', 'Value', 'std::Vector<int32>', 'game::Mode', 'game::Mask')
  {
    $pattern = 'LF_(CLASS|STRUCTURE|UNION|ENUM) \[size = \d+\] `' + [regex]::Escape($name) + '`'
    $record = @($script:records.Keys | Where-Object { $l = $script:records[$_]; $l[0] -match $pattern -and ($l -join ' ') -notmatch 'forward ref' } | Sort-Object) | Select-Object -First 1
    if (-not $record) { $out.Add("$name has no definition"); continue }
    $body = $script:records[$record] -join ' '
    if ($body -match 'underlying type: (0x[0-9A-F]+(?: \([^)]*\))?)') { $out.Add("enum $name, $(TypeName $Matches[1])") }
    elseif ($body -match 'sizeof (\d+)') { $out.Add("class $name, $($Matches[1]) bytes") }
    if ($body -notmatch 'field list: (0x[0-9A-F]+)') { continue }
    $fields = @($script:records[$Matches[1]])
    for ($k = 0; $k -lt $fields.Count; ++$k)
    {
      $f = $fields[$k]
      if ($f -match '- LF_VFUNCTAB') { $out.Add('  vtable pointer') }
      elseif ($f -match '- LF_BCLASS' -and $fields[$k + 1] -match 'type = (0x[0-9A-F]+), offset = (\d+), attrs = (\w+)') { $offset = $Matches[2]; $access = $Matches[3]; $out.Add("  base $(TypeName $Matches[1]) at $offset, $access") }
      elseif ($f -match '- LF_MEMBER \[name = `(.*)`, Type = (0x[0-9A-F]+(?: \([^)]*\))?), offset = (\d+), attrs = (\w+)') { $member = $Matches[1]; $offset = $Matches[3]; $access = $Matches[4]; $out.Add("  member $member $(TypeName $Matches[2]) at $offset, $access") }
      elseif ($f -match '- LF_STMEMBER \[name = `(.*)`, type = (0x[0-9A-F]+(?: \([^)]*\))?), attrs = (\w+)') { $member = $Matches[1]; $access = $Matches[3]; $out.Add("  static member $member $(TypeName $Matches[2]), $access") }
      elseif ($f -match '- LF_ENUMERATE \[(.*) = (-?\d+)\]') { $out.Add("  $($Matches[1]) = $($Matches[2])") }
    }
  }
  $globals = @(& $pdbutil dump -globals $pdb)
  $variables = @()
  for ($i = 0; $i -lt $globals.Count; ++$i)
  {
    if ($globals[$i] -match 'S_CONSTANT \[size = \d+\] `(game::Shape::SIDES|game::Shape::CORNERS)`' -and $globals[$i + 1] -match 'type = (0x[0-9A-F]+(?: \([^)]*\))?), value = (-?\d+)')
    {
      $variables += "constant $($globals[$i] -replace '.*`(.*)`.*', '$1') $(TypeName $Matches[1]) = $($Matches[2])"
      continue
    }
    if ($globals[$i] -notmatch 'S_GDATA32 \[size = \d+\] `(game::counter|game::Shape::made)`') { continue }
    $name = $Matches[1]
    if ($globals[$i + 1] -match 'type = (0x[0-9A-F]+(?: \([^)]*\))?)') { $variables += "global $name $(TypeName $Matches[1])" }
  }
  foreach ($variable in ($variables | Sort-Object)) { $out.Add($variable) }
  $udts = @($globals | ForEach-Object { if ($_ -cmatch 'S_UDT \[size = \d+\] `(u?int(8|16|32|64))`') { $Matches[1] } } | Sort-Object -CaseSensitive -Unique)
  $out.Add("typedefs $($udts -join ' ')")
  # The vtables' MSVC symbols at their address points (Layout.cpp), by which Visual Studio shows an
  # object's dynamic type (a Shape& as [Square]); one per class, whichever modules have its table.
  $tables = @(& $pdbutil dump -publics $pdb | ForEach-Object { if ($_ -cmatch 'S_PUB32 \[size = \d+\] `(\?\?_7\w+@game@@6B\w*@)`') { $Matches[1] } } | Sort-Object -CaseSensitive)
  $out.Add("vftables $($tables -join ' ')")
  return $out
}
# The member functions the definition of class $name lists (LF_ONEMETHOD, or LF_METHOD for overloads), by the
# records of the last Summary.
function Methods([string]$name)
{
  $pattern = 'LF_(CLASS|STRUCTURE) \[size = \d+\] `' + [regex]::Escape($name) + '`'
  $record = @($script:records.Keys | Where-Object { $l = $script:records[$_]; $l[0] -match $pattern -and ($l -join ' ') -notmatch 'forward ref' } | Sort-Object) | Select-Object -First 1
  if (-not $record -or ($script:records[$record] -join ' ') -notmatch 'field list: (0x[0-9A-F]+)') { return @() }
  return @($script:records[$Matches[1]] | ForEach-Object { if ($_ -match '- LF_(?:ONE)?METHOD \[name = `([^`]*)`') { $Matches[1] } })
}
# The unique names of the records of class or enumeration $name, its forward references and its definition alike, by
# the records of the last Summary: each one once.
function UniqueNames([string]$name)
{
  $pattern = 'LF_(CLASS|STRUCTURE|UNION|ENUM) \[size = \d+\] `' + [regex]::Escape($name) + '`'
  return @($script:records.Keys | Where-Object { $script:records[$_][0] -match $pattern } |
           ForEach-Object { if (($script:records[$_] -join ' ') -match 'unique name: `([^`]*)`') { $Matches[1] } else { '(none)' } } | Sort-Object -Unique)
}
# (TPDE's: a lambda's captures and a variable at an address no frame slot holds are read through a slot holding
# their address, so their type is a reference to the declared one, and its module's globals and constants have no
# CodeView yet: debuginfo\values.tpde.expected.)
$valuesExpected = "values$(if ($Backend -eq 'tpde') { '.tpde' }).expected"
$expectedValues = @(Get-Content (Join-Path $PSScriptRoot "debuginfo\$valuesExpected"))
foreach ($modules in $moduleCounts)
{
  $exe = Join-Path $work "values$modules.exe"
  # (No PDB of an earlier run: link.exe would add to it, and its records would answer for this build's.)
  Remove-Item "$work\values$modules.*" -ErrorAction SilentlyContinue
  & $KppExe --quiet --debug-info --modules $modules --exe $exe (Join-Path $PSScriptRoot 'debuginfo\values.kpp')
  if ($LASTEXITCODE -ne 0) { "FAIL debug info$(if ($Backend) { " ($Backend)" }): values.kpp at $modules module(s): compile"; exit 1 }
  $printed = & $exe
  if ("$printed" -ne '27') { "FAIL debug info$(if ($Backend) { " ($Backend)" }): values.kpp at $modules module(s) printed $printed"; exit 1 }
  $summary = @(Summary ([IO.Path]::ChangeExtension($exe, '.pdb')))
  if (Compare-Object $expectedValues $summary -SyncWindow 0)
  {
    "FAIL debug info$(if ($Backend) { " ($Backend)" }): values.kpp's variables and types at $modules module(s) differ from tests\debuginfo\$valuesExpected"
    $summary | ForEach-Object { "  $_" }
    exit 1
  }
  # A class lists the member functions a watch can call: those that have code (Vector<int32>::push_back, which
  # inspect calls; not pop_back or shrink_to_fit, which nothing calls: an instance's member function without a
  # caller is never emitted) and the virtual ones (Shape::area, called through the object's vtable pointer).
  $vector = @(Methods 'std::Vector<int32>')
  $shape = @(Methods 'game::Shape')
  if ($vector -notcontains 'push_back' -or $vector -contains 'pop_back' -or $vector -contains 'shrink_to_fit' -or $shape -notcontains 'area')
  {
    "FAIL debug info$(if ($Backend) { " ($Backend)" }): values.kpp at $modules module(s): the member functions listed are Vector<int32>'s [$($vector -join ' ')] and Shape's [$($shape -join ' ')]"
    exit 1
  }
  # A type's identifier (CodeView's unique name, by which a module's forward reference finds the definition) is
  # 16 hex digits, its key's, one for all of the type's records: not the type's name a second time in every
  # declaration (Emitter::debugTypeIdentifier).
  foreach ($name in 'game::Shape', 'game::Square', 'std::Vector<int32>', 'game::Mode')
  {
    $unique = @(UniqueNames $name)
    if ($unique.Count -ne 1 -or $unique[0] -notmatch '^[0-9a-f]{16}$')
    {
      "FAIL debug info$(if ($Backend) { " ($Backend)" }): values.kpp at $modules module(s): the unique name(s) of ${name}'s records are [$($unique -join ' ')], not one of 16 hex digits"
      exit 1
    }
  }
}
# A static constant's debug value is the same through a compile server and in a build of its own process: a cached answer's
# function runs are heard by each later asker in both, the code generator's hooks among them, which leave out a value whose
# evaluation ran one (until 2026-11-10 a build in its own process gave Cyclic<u16>'s ValuesPerOne its value, which a server's
# left out: MaxValue's answer, which the member function's walk had computed, ran std::Limits<u16>::max(); the game's module 130).
$constants = Join-Path $PSScriptRoot 'debuginfo\constants.kpp'
$cexe = Join-Path $work 'constants.exe'
$fresh = Join-Path $work 'constants-fresh.ll'
$served = Join-Path $work 'constants-server.ll'
& $KppExe --quiet --debug-info --emit-llvm $fresh --exe $cexe $constants
if ($LASTEXITCODE -ne 0) { "FAIL debug info$(if ($Backend) { " ($Backend)" }): constants.kpp: compile"; exit 1 }
$printed = & $cexe
if ("$printed" -ne 'true 4467 16') { "FAIL debug info$(if ($Backend) { " ($Backend)" }): constants.kpp printed $printed"; exit 1 }
& $KppExe --server --quiet --debug-info --emit-llvm $served --exe $cexe $constants
$code = $LASTEXITCODE
& $KppExe --stop-server --quiet --debug-info --emit-llvm $served --exe $cexe $constants | Out-Null
if ($code -ne 0) { "FAIL debug info$(if ($Backend) { " ($Backend)" }): constants.kpp through a compile server: compile"; exit 1 }
if ((Get-FileHash $fresh).Hash -ne (Get-FileHash $served).Hash) { "FAIL debug info$(if ($Backend) { " ($Backend)" }): constants.kpp's IR through a compile server is not its IR in a build of its own process"; exit 1 }
# A --tests build (debuginfo\tests.kpp): its tests, fixtures and generators are named as written in the PDB, which a
# stack trace and the debugger show (`Machines::CircuitWireMigration()`, not
# `__kpp_suite_Machines::__kpp_test_CircuitWireMigration__<hash>_0()`), and the runner's functions are in
# kpp-generated\tests\tests.kpp, a file that exists, not `<tests>.kpp` (kovarex, 2026-11-22).
$texe = Join-Path $work 'tests.exe'
& $KppExe --quiet --tests --debug-info --exe $texe (Join-Path $PSScriptRoot 'debuginfo\tests.kpp')
if ($LASTEXITCODE -ne 0) { "FAIL debug info$(if ($Backend) { " ($Backend)" }): tests.kpp: compile"; exit 1 }
& $texe --jobs 0 | Out-Null
if ($LASTEXITCODE -ne 0) { "FAIL debug info$(if ($Backend) { " ($Backend)" }): tests.kpp's tests failed"; exit 1 }
$tpdb = Join-Path $work 'tests.pdb'
$procs = @(& $pdbutil dump -symbols $tpdb | ForEach-Object { if ($_ -match 'S_[GL]PROC32 \[size = \d+\] `(.*)`') { $Matches[1] } })
foreach ($want in @('Machines::CircuitWireMigration()', 'Machines::WithFixture()', 'Machines::WithFixture::body', 'Machines::EachSave::generate', 'Outside()'))
{
  if ($procs -notcontains $want) { "FAIL debug info$(if ($Backend) { " ($Backend)" }): tests.kpp's PDB has no function $want"; $procs | Where-Object { $_ -match 'Machines|Outside|__kpp_' } | ForEach-Object { "  $_" }; exit 1 }
}
$generated = @($procs | Where-Object { $_ -match '__kpp_(test|fixture|generator|generate|suite)_' })
if ($generated.Count -gt 0) { "FAIL debug info$(if ($Backend) { " ($Backend)" }): tests.kpp's PDB names $($generated[0])"; exit 1 }
$files = @(& $pdbutil dump -files $tpdb)
if (@($files | Where-Object { $_ -match '<tests' }).Count -gt 0) { "FAIL debug info$(if ($Backend) { " ($Backend)" }): tests.kpp's PDB names <tests>.kpp"; exit 1 }
$runner = [IO.Path]::GetFullPath((Join-Path $work 'kpp-generated\tests\tests.kpp'))
if (-not (Test-Path $runner) -or @($files | Where-Object { $_.Contains($runner) }).Count -eq 0) { "FAIL debug info$(if ($Backend) { " ($Backend)" }): tests.kpp's PDB does not name $runner"; exit 1 }
# The names a profiler and a stack read (debuginfo\names.kpp; docs/debugging.md, "Function names"). A debug build's PDB, as
# one module and as 64: a function of no class with its parameters (an overload pair, a template's two instances), a member
# function as its class's (the name a watch calls it by, an overload pair one name twice), and the destructor generated for
# a class that declares none as that class's, not `kpp.dtor.<hash>`. An optimized build's line tables (its IR, before the
# optimizer inlines a program this small): every one of them with its qualified name and its parameters, and the generated
# destructor at its class's line.
$names = Join-Path $PSScriptRoot 'debuginfo\names.kpp'
foreach ($modules in $moduleCounts)
{
  $nexe = Join-Path $work "names$modules.exe"
  Remove-Item "$work\names$modules.*" -ErrorAction SilentlyContinue
  & $KppExe --quiet --debug-info --no-inline --modules $modules --exe $nexe $names
  if ($LASTEXITCODE -ne 0) { "FAIL debug info$(if ($Backend) { " ($Backend)" }): names.kpp at $modules module(s): compile"; exit 1 }
  $printed = & $nexe
  if ("$printed" -ne '37') { "FAIL debug info$(if ($Backend) { " ($Backend)" }): names.kpp at $modules module(s) printed $printed"; exit 1 }
  $procs = @(& $pdbutil dump -symbols ([IO.Path]::ChangeExtension($nexe, '.pdb')) | ForEach-Object { if ($_ -match 'S_[GL]PROC32 \[size = \d+\] `(.*)`') { $Matches[1] } })
  $mine = @($procs | Where-Object { $_ -match '^game::' } | Sort-Object -CaseSensitive)
  $want = @('game::Crate::add', 'game::Crate::add', 'game::Crate::weight', 'game::Label::~Label()', 'game::Shape::area', 'game::Shape::~Shape()',
            'game::Stack<int32>::push', 'game::scale(double)', 'game::scale(int32)', 'game::twice<double>(double)', 'game::twice<int32>(int32)') | Sort-Object -CaseSensitive
  if (Compare-Object $want $mine -SyncWindow 0 -CaseSensitive)
  {
    "FAIL debug info$(if ($Backend) { " ($Backend)" }): names.kpp at $modules module(s): the PDB's functions of game are"
    $mine | ForEach-Object { "  $_" }
    exit 1
  }
  $helpers = @($procs | Where-Object { $_ -match 'kpp\.dtor\.' })
  if ($helpers.Count -gt 0) { "FAIL debug info$(if ($Backend) { " ($Backend)" }): names.kpp at $modules module(s): the PDB names $($helpers[0])"; exit 1 }
}
$nll = Join-Path $work 'names-release.ll'
& $KppExe --quiet --release --debug-info --no-inline --modules 1 --emit-llvm $nll --exe (Join-Path $work 'names-release.exe') $names
if ($LASTEXITCODE -ne 0) { "FAIL debug info$(if ($Backend) { " ($Backend)" }): names.kpp, optimized: compile"; exit 1 }
$subprograms = @(Get-Content $nll | ForEach-Object { if ($_ -match 'distinct !DISubprogram\(name: "(game::[^"]*)".*, line: (\d+), type: ') { "$($Matches[1]) $($Matches[2])" } } | Sort-Object -CaseSensitive)
$want = @('game::Crate::add(int32) 18', 'game::Crate::add(int32, int32) 19', 'game::Crate::weight() const 17', 'game::Label::~Label() 8', 'game::Shape::area() const 28',
          'game::Shape::~Shape() 25', 'game::Stack<int32>::push(int32) 37', 'game::scale(double) 44', 'game::scale(int32) 43', 'game::twice<double>(double) 46',
          'game::twice<int32>(int32) 46') | Sort-Object -CaseSensitive
if (Compare-Object $want $subprograms -SyncWindow 0 -CaseSensitive)
{
  "FAIL debug info$(if ($Backend) { " ($Backend)" }): names.kpp, optimized: the functions of game in its debug information are"
  $subprograms | ForEach-Object { "  $_" }
  exit 1
}
"ok   debug info$(if ($Backend) { " ($Backend)" })"

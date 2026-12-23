# kpp-visualstudio.vsix in a real Visual Studio (tools/vs/vsix/README.md): installs it into the experimental
# instance (/rootsuffix Exp, a profile of its own), opens a copy of a project as a folder, and drives
# Visual Studio through DTE: Edit.GoToDefinition and Edit.GoToDeclaration (where the caret lands), an
# error typed into a file (the Error List), and a screenshot of the window. Prints one line per check.
#   test.ps1 -Name cells -Project compiler\tests\lsp\cells -File src\game\main.kpp -Line 8 -Column 16 -Definition src\common\shared.kpp:1
# -Definition and -Declaration are FILE:LINE, relative to the project; -Declaration defaults to -Definition,
# -DeclarationFrom (FILE:LINE:COLUMN) to -File, -Line and -Column.
# -HoverAt FILE:LINE:COLUMN with -HoverText TEXT: Edit.QuickInfo there must show TEXT (the Quick Info
# popup read through UI Automation). -CompleteAt FILE:LINE with -CompleteText TEXT and -CompleteExpect
# NAME: TEXT typed in as a line of its own there, Edit.ListMembers at its end must list NAME.
# -InactiveFile FILE with -InactiveDebug LINES: the extension's log must give FILE's inactive regions
# (docs/editors.md, "Inactive code") as LINES ("8-10 25-26"); with -Solution and -InactiveRelease, in
# Release too. Each is shot (NAME-inactive-*.png), where the faded code shows.
# The extension's semantic tokens of -File (its colors) must be in the log, at least one token.
# -ImplementationFrom FILE:LINE:COLUMN with -Implementation FILE:LINE: Edit.GoToImplementation there must
# land at FILE:LINE (one implementation: an override, a derived class).
# -ReferencesAt FILE:LINE:COLUMN with -ReferencesCount N: Edit.FindAllReferences there; the server must
# answer N references (its log) and Visual Studio's Find All References window must show them (its
# visible rows: between 1 and N).
# -SearchFor NAME with -SearchExpect FILE:LINE: NAME typed letter by letter into the search window (Edit.GoToAll, Ctrl+T)
# must be its first line, and Enter there must land at FILE:LINE. NAME may start with a filter (t:Shape: types only).
#   test.ps1 -Name search -Project compiler\tests\lsp\program -File shapes.kpp -Line 13 -Column 15 -Definition shapes.kpp:6 -SearchFor totalArea -SearchExpect shapes.kpp:9
# -CoverageAt FILE:LINE:COLUMN with -CoverageText TEXT (docs/editors.md, "Coverage in Visual Studio"): once
# Visual Studio is up, the project's tests run with kpp --coverage (--coverage-file: the project's
# kpp-coverage.json, as the coverage configuration's run writes it), which must show by itself (the
# extension's log), Quick Info there must show TEXT ("never false"), at -CoverageTestsAt FILE:LINE:COLUMN
# -CoverageTestsText TEXT (which tests ran it: "run by 1 test"), and Tools.kppShowCoverage must hide it and
# show it again.
#   test.ps1 -Name coverage -Project compiler\tests\lsp\coverage -File src\main.kpp -Line 10 -Column 7 -Definition src\main.kpp:3 -CoverageAt src\main.kpp:10:9 -CoverageText 'never false' -CoverageTestsAt src\main.kpp:11:7 -CoverageTestsText 'run by 1 test'
# -RenameAt FILE:LINE:COLUMN with -RenameTo NAME: Refactor.Rename there must rename it (the server's log, the
# file's text); with -RenameRefused TEXT the server must refuse it with TEXT and Visual Studio must show TEXT.
#   test.ps1 -Name rename -Project compiler\tests\lsp\program -File shapes.kpp -Line 13 -Column 15 -Definition shapes.kpp:6 -RenameAt shapes.kpp:6:7 -RenameTo width -RenameRefused 'already a member'
# -NavigateBack: View.NavigateBackward after Edit.GoToDefinition must land at -File:-Line again (the
# navigation history Alt+Left uses).
# -Solution opens the solution kpp --generate-visual-studio-files writes instead of the folder; with
# -CellError TEXT it then checks the cells (docs/editors.md, "Cells"): -CellConfiguration as the active
# configuration must show an error containing TEXT, -OtherTarget as the startup project must not.
#   test.ps1 -Name cells-solution -Project compiler\tests\lsp\cells -File src\game\main.kpp -Line 8 -Column 16 -Definition src\common\shared.kpp:1 -Solution -CellError 'debug only' -OtherTarget tool
param(
  [Parameter(Mandatory)][string]$Name,
  [Parameter(Mandatory)][string]$Project,
  [Parameter(Mandatory)][string]$File,
  [Parameter(Mandatory)][int]$Line,
  [Parameter(Mandatory)][int]$Column,
  [Parameter(Mandatory)][string]$Definition,
  [string]$Declaration,
  [string]$KppExe, # default: the checkout's compiler\build\kpp.exe
  [string]$Vsix, # default: tools\vs\kpp-visualstudio.vsix (build.cmd)
  [string]$Work, # default: compiler\build\vs: the project's copy, the log, the screenshot
  [int]$Timeout = 120,
  [switch]$Solution,
  [string]$CellError,
  [string]$CellConfiguration = 'Release',
  [string]$OtherTarget,
  [string]$DeclarationFrom,
  [string]$HoverAt,
  [string]$HoverText,
  [string]$CompleteAt,
  [string]$CompleteText,
  [string]$CompleteExpect,
  [string]$InactiveFile,
  [string]$InactiveDebug,
  [string]$InactiveRelease,
  [string]$ImplementationFrom,
  [string]$Implementation,
  [string]$ReferencesAt,
  [int]$ReferencesCount = -1,
  [string]$SearchFor,
  [string]$SearchExpect,
  [switch]$NavigateBack,
  [string]$CoverageAt,
  [string]$CoverageText,
  [string]$CoverageTestsAt,
  [string]$CoverageTestsText,
  [switch]$RestartServer,
  [string]$RenameAt,
  [string]$RenameTo,
  [string]$RenameRefused
)
$ErrorActionPreference = 'Stop'

# The server's log: the newest, as a Visual Studio finding the usual one held writes visual-studio-lsp-PID.log.
function ServerLog
{
  $newest = Get-ChildItem "$env:LOCALAPPDATA\kpp\visual-studio-lsp*.log" -ErrorAction SilentlyContinue | Sort-Object LastWriteTime | Select-Object -Last 1
  if ($newest) { $newest.FullName } else { "$env:LOCALAPPDATA\kpp\visual-studio-lsp.log" }
}
$checkout = (Resolve-Path "$PSScriptRoot\..\..\..").Path
if (-not $KppExe) { $KppExe = "$checkout\compiler\build\kpp.exe" }
if (-not $Vsix) { $Vsix = "$checkout\tools\vs\kpp-visualstudio.vsix" }
if (-not $Work) { $Work = "$checkout\compiler\build\vs" }
if (-not $Declaration) { $Declaration = $Definition }
if (-not $DeclarationFrom) { $DeclarationFrom = "${File}:${Line}:${Column}" }
New-Item -ItemType Directory -Force $Work | Out-Null
$KppExe = (Resolve-Path $KppExe).Path
$ide = "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE"
$failures = 0
function Check($what, $ok, $detail)
{
  "{0} {1}: {2}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $what, $detail
  if (-not $ok) { $script:failures++; if ($devenv) { Snap 'failed' } }
}

# Into the experimental instance only: the user's own Visual Studio is not touched. The build before is
# uninstalled first: the manifest's version stays 0.1.0, and an install over the same version is refused
# (exit 1001, AlreadyInstalled), which left the instance on the old build.
$id = ([xml](Get-Content "$PSScriptRoot\source.extension.vsixmanifest")).PackageManifest.Metadata.Identity.Id
Start-Process "$ide\VSIXInstaller.exe" -ArgumentList '/quiet', '/rootSuffix:Exp', "/uninstall:$id" -Wait
$p = Start-Process "$ide\VSIXInstaller.exe" -ArgumentList '/quiet', '/rootSuffix:Exp', "`"$((Resolve-Path $Vsix).Path)`"" -PassThru -Wait
Check 'VSIXInstaller /rootSuffix:Exp' ($p.ExitCode -eq 0) "exit $($p.ExitCode)"
# The experimental instance's pkgdefs and MEF cache brought up to date, so the new build's parts load.
$p = Start-Process "$ide\devenv.exe" -ArgumentList '/rootsuffix', 'Exp', '/updateconfiguration' -PassThru -Wait
Check 'devenv /rootsuffix Exp /updateconfiguration' ($p.ExitCode -eq 0) "exit $($p.ExitCode)"

# A test's Visual Studio still open on the copy would get the files opened below.
$open = Get-CimInstance Win32_Process -Filter "Name='devenv.exe'" | Where-Object { $_.CommandLine -like "*/rootsuffix Exp*$Work*" }
if ($open) { throw "test.ps1: an experimental Visual Studio is still open on $Work (process $($open.ProcessId -join ', ')): close it first" }

# A copy: the checks write build\ into the project.
$copy = "$Work\$Name"
if (Test-Path $copy) { cmd /c "rd /s /q `"$copy`"" }
robocopy $Project $copy /E /XD .git build bin .vs /XJ /NFL /NDL /NJH /NJS /NP /MT:16 | Out-Null
$open = $copy
if ($Solution)
{
  Push-Location $copy
  $generated = & $KppExe --generate-visual-studio-files 2>&1
  Pop-Location
  $open = (Get-ChildItem "$copy\build\visual-studio" -Filter *.sln | Select-Object -First 1).FullName
  Check 'kpp --generate-visual-studio-files' ([bool]$open) "$generated"
}

Add-Type @"
using System;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;
[ComImport, Guid("00000016-0000-0000-C000-000000000046"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IOleMessageFilter
{
  [PreserveSig] int HandleInComingCall(int callType, IntPtr caller, int tickCount, IntPtr info);
  [PreserveSig] int RetryRejectedCall(IntPtr callee, int tickCount, int rejectType);
  [PreserveSig] int MessagePending(IntPtr callee, int tickCount, int pendingType);
}
public class KppVsMessageFilter : IOleMessageFilter
{
  [DllImport("ole32.dll")] static extern int CoRegisterMessageFilter(IOleMessageFilter filter, out IOleMessageFilter old);
  public static void Register() { IOleMessageFilter old; CoRegisterMessageFilter(new KppVsMessageFilter(), out old); }
  public int HandleInComingCall(int callType, IntPtr caller, int tickCount, IntPtr info) { return 0; }
  public int RetryRejectedCall(IntPtr callee, int tickCount, int rejectType) { return rejectType == 2 && tickCount < 30000 ? 100 : -1; }
  public int MessagePending(IntPtr callee, int tickCount, int pendingType) { return 2; }
}
public static class KppVsRot
{
  [DllImport("ole32.dll")] static extern int GetRunningObjectTable(int reserved, out IRunningObjectTable rot);
  [DllImport("ole32.dll")] static extern int CreateBindCtx(int reserved, out IBindCtx ctx);
  public static object Dte(int pid)
  {
    IRunningObjectTable rot; IEnumMoniker monikers; IBindCtx ctx;
    GetRunningObjectTable(0, out rot); rot.EnumRunning(out monikers); CreateBindCtx(0, out ctx);
    var one = new IMoniker[1];
    while (monikers.Next(1, one, IntPtr.Zero) == 0)
    {
      string name; one[0].GetDisplayName(ctx, null, out name);
      if (name == "!VisualStudio.DTE.17.0:" + pid) { object o; rot.GetObject(one[0], out o); return o; }
    }
    return null;
  }
}
"@
[KppVsMessageFilter]::Register()
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
# Visual Studio's windows (a prompt too), rendered by themselves: never the screen, which other
# windows may cover.
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System; using System.Collections.Generic; using System.Drawing; using System.Runtime.InteropServices; using System.Text;
public static class SnapAll {
  delegate bool EnumProc(IntPtr h, IntPtr p);
  [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc f, IntPtr p);
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
  struct RECT { public int L, T, R, B; }
  public static List<string> Save(uint pid, string prefix) {
    var result = new List<string>(); int i = 0;
    EnumWindows((h, p) => {
      uint owner; GetWindowThreadProcessId(h, out owner);
      if (owner != pid || !IsWindowVisible(h)) return true;
      RECT r; GetWindowRect(h, out r); int w = r.R - r.L, hh = r.B - r.T;
      if (w < 20 || hh < 20) return true;
      var t = new StringBuilder(256); GetWindowText(h, t, 256);
      string path = prefix + "-" + (i++) + ".png";
      using (var b = new Bitmap(w, hh)) using (var g = Graphics.FromImage(b)) { IntPtr dc = g.GetHdc(); PrintWindow(h, dc, 2); g.ReleaseHdc(dc); b.Save(path); }
      result.Add(path + " '" + t + "' " + w + "x" + hh);
      return true; }, IntPtr.Zero);
    return result;
  }
  // The visible windows of the process, untitled ones (popups) first: what UI Automation reads a popup through.
  public static List<IntPtr> Popups(uint pid) {
    var result = new List<IntPtr>();
    EnumWindows((h, p) => {
      uint owner; GetWindowThreadProcessId(h, out owner);
      if (owner != pid || !IsWindowVisible(h)) return true;
      var t = new StringBuilder(256); GetWindowText(h, t, 256);
      if (t.Length == 0) result.Add(h);
      return true; }, IntPtr.Zero);
    return result;
  }
}
'@
$shots = 0
function Snap($why) { if ($script:shots++ -lt 8) { [SnapAll]::Save([uint32]$devenv.Id, "$Work\$Name-$why") | % { "screenshot: $_" } } }

# The server the extension starts: this checkout's kpp (KPP_LSP_SERVER, read by the extension).
$env:KPP_LSP_SERVER = $KppExe
$watch = [Diagnostics.Stopwatch]::StartNew()
$devenv = Start-Process "$ide\devenv.exe" -ArgumentList '/rootsuffix', 'Exp', "`"$open`"" -PassThru
$dte = $null
while (-not $dte -and $watch.Elapsed.TotalSeconds -lt $Timeout) { Start-Sleep -Milliseconds 250; $dte = [KppVsRot]::Dte($devenv.Id) }
if (-not $dte) { throw "test.ps1: no DTE for devenv $($devenv.Id)" }
"Visual Studio up: {0:N1} s" -f $watch.Elapsed.TotalSeconds
# The experimental instance's account dialog ("Sign in to Visual Studio", which a start after an instance
# was killed shows) holds every DTE call: closed, as its Close button would (2026-11-16).
$account = $null
$t = [Diagnostics.Stopwatch]::StartNew()
$ofDevenv = New-Object Windows.Automation.PropertyCondition([Windows.Automation.AutomationElement]::ProcessIdProperty, [int]$devenv.Id)
$named = New-Object Windows.Automation.PropertyCondition([Windows.Automation.AutomationElement]::NameProperty, 'Microsoft Visual Studio Account Settings')
while (-not $account -and $t.Elapsed.TotalSeconds -lt 20)
{
  Start-Sleep -Milliseconds 500
  # (a window of the main window's, not a top-level one)
  foreach ($main in [Windows.Automation.AutomationElement]::RootElement.FindAll([Windows.Automation.TreeScope]::Children, $ofDevenv))
  {
    if (-not $account) { $account = $main.FindFirst([Windows.Automation.TreeScope]::Children, $named) }
  }
}
if ($account)
{
  $account.GetCurrentPattern([Windows.Automation.WindowPattern]::Pattern).Close()
  "closed Visual Studio's account dialog"
}

function Open($relative, $line, $column)
{
  # (A file outside the project, a library's beside kpp, by its full path.)
  $path = if ([IO.Path]::IsPathRooted($relative)) { $relative } else { Join-Path $copy $relative }
  $dte.ItemOperations.OpenFile($path) | Out-Null
  $dte.ActiveDocument.Selection.MoveToLineAndOffset($line, $column)
}
function Here
{
  $d = $dte.ActiveDocument
  if (-not $d) { return '(no document)' }
  $name = if ($d.FullName.StartsWith($copy, [StringComparison]::OrdinalIgnoreCase)) { $d.FullName.Substring($copy.Length + 1) } else { $d.FullName }
  "{0}:{1}" -f $name, $d.Selection.CurrentLine
}
# FILE:LINE:COLUMN as its three parts (a drive's colon is the file's).
function Position($text)
{
  $parts = $text -split ':'
  [pscustomobject]@{ File = ($parts[0..($parts.Count - 3)] -join ':') -replace '/', '\'; Line = [int]$parts[-2]; Column = [int]$parts[-1] }
}
# A command at FROM until the caret leaves its line (the first answers wait for the server's first check).
function Go($command, $expected, $from)
{
  $p = Position $from
  $t = [Diagnostics.Stopwatch]::StartNew()
  $start = "{0}:{1}" -f $p.File, $p.Line
  $at = $start
  while ($t.Elapsed.TotalSeconds -lt $Timeout)
  {
    Open $p.File $p.Line $p.Column
    try { $dte.ExecuteCommand($command) } catch { }
    Start-Sleep -Milliseconds 500
    $at = Here
    if ($at -ne $start)
    {
      # A large file opens before its caret is placed: the place once it stays for a second.
      do { $was = $at; Start-Sleep -Milliseconds 1000; $at = Here } while ($at -ne $was)
      break
    }
    Start-Sleep -Seconds 1
  }
  Check $command ($at -ieq ($expected -replace '/', '\')) ("{0} from {1}, expected {2}; {3:N1} s" -f $at, $from, $expected, $t.Elapsed.TotalSeconds)
}
# The text of Visual Studio's popups (Quick Info, the completion list): the names of what UI
# Automation sees in its top-level windows of class Popup. With -Items the completion list's
# items instead (IntellisenseMenuItem, its label the AutomationId) and $script:listed, the count the
# list gives ("shared. 1 of 13"). The list makes items only for its visible rows: it is scrolled
# through (its ScrollPattern) to see them all.
function PopupText([switch]$Items)
{
  $root = [Windows.Automation.AutomationElement]::RootElement
  $mine = New-Object Windows.Automation.PropertyCondition([Windows.Automation.AutomationElement]::ProcessIdProperty, $devenv.Id)
  $names = @()
  # The popups by their window handles (Visual Studio 17.14's are not among UI Automation's top-level
  # elements of class Popup any more), and those that still are.
  $windows = @([SnapAll]::Popups([uint32]$devenv.Id) | ForEach-Object { try { [Windows.Automation.AutomationElement]::FromHandle($_) } catch { } })
  $windows += @($root.FindAll([Windows.Automation.TreeScope]::Children, $mine) | Where-Object { $_.Current.ClassName -eq 'Popup' })
  foreach ($w in $windows)
  {
    if (-not $w) { continue }
    $scroll = $null
    if ($Items)
    {
      $list = $w.FindFirst([Windows.Automation.TreeScope]::Descendants,
        (New-Object Windows.Automation.PropertyCondition([Windows.Automation.AutomationElement]::AutomationIdProperty, 'CompletionList')))
      if ($list) { try { $scroll = $list.GetCurrentPattern([Windows.Automation.ScrollPattern]::Pattern) } catch { } }
    }
    $pages = if ($scroll -and $scroll.Current.VerticallyScrollable) { [Math]::Ceiling(100 / [Math]::Max(1, $scroll.Current.VerticalViewSize)) } else { 0 }
    for ($page = 0; $page -le $pages; $page++)
    {
    if ($scroll -and $scroll.Current.VerticallyScrollable) { $scroll.SetScrollPercent(-1, [Math]::Min(100, $page * $scroll.Current.VerticalViewSize)); Start-Sleep -Milliseconds 100 }
    foreach ($e in $w.FindAll([Windows.Automation.TreeScope]::Descendants, [Windows.Automation.Condition]::TrueCondition))
    {
      if ($Items)
      {
        if ($e.Current.ClassName -ne 'IntellisenseMenuItem') { continue }
        $names += $e.Current.AutomationId
        if ($e.Current.Name -match ' of (\d+)$') { $script:listed = [int]$Matches[1] }
        continue
      }
      if ($e.Current.Name) { $names += $e.Current.Name.Trim() }
      else
      {
        # (Visual Studio 17.14's Quick Info text blocks have no name: their text through TextPattern.)
        $pattern = $null
        if ($e.TryGetCurrentPattern([Windows.Automation.TextPattern]::Pattern, [ref]$pattern) -and $pattern)
        {
          $text = $pattern.DocumentRange.GetText(-1)
          if ($text) { $names += $text.Trim() }
        }
      }
    }
    }
  }
  $names | Select-Object -Unique
}

try
{
  Go 'Edit.GoToDefinition' $Definition "${File}:${Line}:${Column}"
  Go 'Edit.GoToDeclaration' $Declaration $DeclarationFrom
  if ($ImplementationFrom) { Go 'Edit.GoToImplementation' $Implementation $ImplementationFrom }

  # Navigate Backward after go to definition: back where it was asked (Visual Studio's navigation history).
  if ($NavigateBack)
  {
    Go 'Edit.GoToDefinition' $Definition "${File}:${Line}:${Column}"
    try { $dte.ExecuteCommand('View.NavigateBackward') } catch { }
    Start-Sleep -Milliseconds 1000
    $back = Here
    Check 'View.NavigateBackward after Edit.GoToDefinition' ($back -ieq ("${File}:${Line}" -replace '/', '')) "$back, expected ${File}:${Line}"
  }

  # Find All References: the server's answer (its log line) and the rows of the window Visual Studio shows.
  if ($ReferencesAt)
  {
    $log = ServerLog
    $before = @(Get-Content $log -ErrorAction SilentlyContinue | Where-Object { $_ -match 'references: ' }).Count
    $p = Position $ReferencesAt
    $t = [Diagnostics.Stopwatch]::StartNew()
    $answered = $null
    # (Visual Studio sends no request for a file it opened a moment ago: asked again every 10 s.)
    while (-not $answered -and $t.Elapsed.TotalSeconds -lt $Timeout)
    {
      Open $p.File $p.Line $p.Column
      Start-Sleep -Seconds 2
      try { $dte.ExecuteCommand('Edit.FindAllReferences') } catch { "Edit.FindAllReferences: $_" }
      $asked = [Diagnostics.Stopwatch]::StartNew()
      while (-not $answered -and $asked.Elapsed.TotalSeconds -lt 10)
      {
        Start-Sleep -Milliseconds 500
        $answered = @(Get-Content $log -ErrorAction SilentlyContinue | Where-Object { $_ -match 'references: ' }) | Select-Object -Skip $before -First 1
      }
    }
    Check "the server's references at $ReferencesAt" ($answered -match "references: $ReferencesCount,") $(if ($answered) { $answered } else { 'no textDocument/references in the log' })
    Start-Sleep -Seconds 3
    # The window's rows as UI Automation sees them: its items under the element named "'NAME' references"
    # (the visible ones: the list makes elements for those only; all of them when it shows all).
    $window = [Windows.Automation.AutomationElement]::FromHandle($devenv.MainWindowHandle)
    $all = $window.FindAll([Windows.Automation.TreeScope]::Descendants, [Windows.Automation.Condition]::TrueCondition)
    $pane = $null
    foreach ($e in $all) { if ($e.Current.Name -match "^'.*' references") { $pane = $e; break } }
    $rows = @()
    if ($pane)
    {
      foreach ($e in $pane.FindAll([Windows.Automation.TreeScope]::Descendants, [Windows.Automation.Condition]::TrueCondition))
      {
        if ($e.Current.ControlType -eq [Windows.Automation.ControlType]::DataItem) { $rows += $e.Current.Name }
      }
    }
    Check "Find All References' rows at $ReferencesAt" ($rows.Count -ge [Math]::Min(1, $ReferencesCount) -and $rows.Count -le $ReferencesCount) ("{0} rows in '{1}': {2}" -f $rows.Count, $(if ($pane) { $pane.Current.Name } else { 'no window' }), (($rows | Select-Object -First 4) -join ' | '))
    Snap 'references'
  }

  # The search window: the name typed as a user types it (each letter is a search that ends the one before), its
  # lines read through UI Automation, then Enter, posted to the window as the rename's below.
  if ($SearchFor)
  {
    Add-Type -Namespace KppVs -Name SearchKeys -MemberDefinition '[DllImport("user32.dll")] public static extern bool PostMessage(IntPtr window, uint message, IntPtr wParam, IntPtr lParam);'
    function SearchElements($type)
    {
      $is = New-Object Windows.Automation.PropertyCondition([Windows.Automation.AutomationElement]::ControlTypeProperty, $type)
      foreach ($h in @($devenv.MainWindowHandle) + @([SnapAll]::Popups([uint32]$devenv.Id)))
      {
        try { foreach ($e in [Windows.Automation.AutomationElement]::FromHandle($h).FindAll([Windows.Automation.TreeScope]::Descendants, $is)) { [pscustomobject]@{ Window = $h; Element = $e } } } catch { }
      }
    }
    $searched = $SearchFor -replace '^\w:' # (a filter's prefix)
    $dte.ExecuteCommand('Edit.GoToAll')
    $t = [Diagnostics.Stopwatch]::StartNew()
    $box = $null
    while (-not $box -and $t.Elapsed.TotalSeconds -lt 20)
    {
      Start-Sleep -Milliseconds 500
      $box = SearchElements ([Windows.Automation.ControlType]::Edit) | Where-Object { $_.Element.Current.AutomationId -eq 'SearchBoxControl' } | Select-Object -First 1
    }
    Check 'Edit.GoToAll opens the search window' ([bool]$box) $(if ($box) { "'$($box.Element.Current.AutomationId)' '$($box.Element.Current.Name)'" } else { 'no search box' })
    if ($box)
    {
      $value = $box.Element.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
      for ($i = 1; $i -le $SearchFor.Length; $i++) { $value.SetValue($SearchFor.Substring(0, $i)); Start-Sleep -Milliseconds 80 }
      $lines = @()
      $t.Restart()
      while (-not ($lines -match "\b$searched\b") -and $t.Elapsed.TotalSeconds -lt 30)
      {
        Start-Sleep -Milliseconds 500
        $lines = @(SearchElements ([Windows.Automation.ControlType]::ListItem) | ForEach-Object { $_.Element.Current.Name } | Where-Object { $_ })
      }
      Start-Sleep -Seconds 1
      $lines = @(SearchElements ([Windows.Automation.ControlType]::ListItem) | ForEach-Object { $_.Element.Current.Name } | Where-Object { $_ })
      Check "$SearchFor in the search window" ("$($lines | Select-Object -First 1)" -match "\b$searched\b") ("{0} lines: {1}" -f $lines.Count, (($lines | Select-Object -First 8) -join ' | '))
      Snap 'search'
      $box.Element.SetFocus()
      [KppVs.SearchKeys]::PostMessage($box.Window, 0x100, [IntPtr]0x0D, [IntPtr]0x1C0001) | Out-Null
      [KppVs.SearchKeys]::PostMessage($box.Window, 0x101, [IntPtr]0x0D, [IntPtr]0xC01C0001) | Out-Null
      $t.Restart()
      while ((Here) -ine $SearchExpect -and $t.Elapsed.TotalSeconds -lt 15) { Start-Sleep -Milliseconds 300 }
      Check "Enter on $SearchFor" ((Here) -ieq $SearchExpect) "$(Here), expected $SearchExpect"
      Get-Content (ServerLog) | Where-Object { $_ -match 'kpp: search ' } | Select-Object -Last 4
    }
  }

  # Rename: Refactor.Rename (Ctrl+R, Ctrl+R) there, the new name put in its box and Enter; the server's answer (its log
  # line) and the name in the file afterwards. -RenameRefused TEXT: the server must refuse it with TEXT instead, and
  # Visual Studio must show why (the extension's message box). No key goes through the keyboard: Visual Studio
  # need not be in front, and another program's window never gets one.
  if ($RenameAt)
  {
    $log = ServerLog
    $before = @(Get-Content $log -ErrorAction SilentlyContinue | Where-Object { $_ -match 'rename to |rename refused' }).Count
    $p = Position $RenameAt
    Add-Type -Namespace KppVs -Name Keys -MemberDefinition @'
[DllImport("user32.dll")] public static extern bool PostMessage(IntPtr window, uint message, IntPtr wParam, IntPtr lParam);
'@
    # The rename box's text field: an edit element whose value is the old name.
    function RenameBox($old)
    {
      $window = [Windows.Automation.AutomationElement]::FromHandle($devenv.MainWindowHandle)
      $edits = $window.FindAll([Windows.Automation.TreeScope]::Descendants,
        (New-Object Windows.Automation.PropertyCondition([Windows.Automation.AutomationElement]::ControlTypeProperty, [Windows.Automation.ControlType]::Edit)))
      foreach ($e in $edits)
      {
        try { if ($e.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).Current.Value -eq $old) { return $e } } catch { }
      }
      $null
    }
    $t = [Diagnostics.Stopwatch]::StartNew()
    $answered = $null
    while (-not $answered -and $t.Elapsed.TotalSeconds -lt $Timeout)
    {
      Open $p.File $p.Line $p.Column
      Start-Sleep -Seconds 2
      try { $dte.ExecuteCommand('Refactor.Rename') } catch { "Refactor.Rename: $_" }
      Start-Sleep -Seconds 3
      Snap 'rename-started'
      $text = @(Get-Content (Join-Path $copy $p.File))[$p.Line - 1]
      $old = if ($text.Substring($p.Column - 1) -match '^\w+') { $Matches[0] } else { '' }
      $box = RenameBox $old
      if (-not $box) { "no rename box with '$old'"; continue }
      $box.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).SetValue($RenameTo)
      $box.SetFocus()
      # Enter, posted to Visual Studio's window (WPF takes it to the focused box without Visual Studio in front).
      [KppVs.Keys]::PostMessage($devenv.MainWindowHandle, 0x100, [IntPtr]0x0D, [IntPtr]0x1C0001) | Out-Null
      [KppVs.Keys]::PostMessage($devenv.MainWindowHandle, 0x101, [IntPtr]0x0D, [IntPtr]0xC01C0001) | Out-Null
      $asked = [Diagnostics.Stopwatch]::StartNew()
      while (-not $answered -and $asked.Elapsed.TotalSeconds -lt 15)
      {
        Start-Sleep -Milliseconds 500
        $answered = @(Get-Content $log -ErrorAction SilentlyContinue | Where-Object { $_ -match 'rename to |rename refused' }) | Select-Object -Skip $before -First 1
      }
    }
    Start-Sleep -Seconds 3
    Snap 'renamed'
    if ($RenameRefused)
    {
      Check "the server refuses the rename at $RenameAt" ($answered -match [regex]::Escape($RenameRefused)) $(if ($answered) { $answered } else { 'no rename in the log' })
      # The extension's message box (RequestLayer.cs): a window inside Visual Studio's whose text has the reason; closed.
      $shown = $null
      $window = [Windows.Automation.AutomationElement]::FromHandle($devenv.MainWindowHandle)
      $boxes = $window.FindAll([Windows.Automation.TreeScope]::Children,
        (New-Object Windows.Automation.PropertyCondition([Windows.Automation.AutomationElement]::ControlTypeProperty, [Windows.Automation.ControlType]::Window)))
      foreach ($w in $boxes)
      {
        foreach ($e in $w.FindAll([Windows.Automation.TreeScope]::Descendants, [Windows.Automation.Condition]::TrueCondition))
        {
          if ($e.Current.Name -like "kpp: rename*$RenameRefused*") { $shown = $e.Current.Name -replace '\s+', ' ' }
        }
        if ($shown)
        {
          Snap 'rename-refused'
          $w.GetCurrentPattern([Windows.Automation.WindowPattern]::Pattern).Close()
        }
      }
      Check "Visual Studio shows why the rename was refused" ($null -ne $shown) $(if ($shown) { $shown } else { "no 'kpp: rename' window with that text" })
    }
    else
    {
      Check "the server's rename at $RenameAt" ($answered -match 'rename to ') $(if ($answered) { $answered } else { 'no rename in the log' })
      $text = $dte.ActiveDocument.Object('TextDocument').StartPoint.CreateEditPoint().GetText($dte.ActiveDocument.Object('TextDocument').EndPoint)
      Check "the file has $RenameTo after the rename" ($text -match "\b$RenameTo\b") $(if ($text -match "\b$RenameTo\b") { 'found' } else { 'not in the active document' })
    }
  }

  # Hover: Edit.QuickInfo, its popup's text.
  if ($HoverAt)
  {
    $p = Position $HoverAt
    $t = [Diagnostics.Stopwatch]::StartNew()
    $shown = ''
    while ($t.Elapsed.TotalSeconds -lt $Timeout)
    {
      Open $p.File $p.Line $p.Column
      try { $dte.ExecuteCommand('Edit.QuickInfo') } catch { }
      Start-Sleep -Milliseconds 700
      # (one line where Visual Studio wraps the text)
      $shown = ((PopupText | Select-Object -Unique) -join ' ') -replace '\s+', ' '
      if ($shown.Contains($HoverText)) { break }
    }
    Check "Quick Info at $HoverAt" ($shown.Contains($HoverText)) ("'{0}'; {1:N1} s" -f $shown, $t.Elapsed.TotalSeconds)
    Snap 'hover'
    $dte.ExecuteCommand('Edit.SelectionCancel')
  }

  # Coverage: Tools.kppShowCoverage finds the copy's kpp-coverage.json; Quick Info over a condition says
  # which outcome the tests never had; the command again hides it.
  if ($CoverageAt)
  {
    $p = Position $CoverageAt
    Open $p.File $p.Line $p.Column
    # The tests' run, as Ctrl+F5 on a test target in the coverage configuration: the project's
    # kpp-coverage.json, which tests ran each place, shown by itself.
    Push-Location $copy
    $ran = & $KppExe --no-server --coverage --coverage-file "$copy\kpp-coverage.json" --test src 2>&1
    Pop-Location
    Check 'kpp --coverage --test src' (Test-Path "$copy\kpp-coverage.json") (($ran | Select-Object -Last 1) -join ' ')
    $t = [Diagnostics.Stopwatch]::StartNew()
    $loaded = $null
    while (-not $loaded -and $t.Elapsed.TotalSeconds -lt 30)
    {
      Start-Sleep -Milliseconds 500
      $loaded = @(Get-Content (ServerLog) -ErrorAction SilentlyContinue | Where-Object { $_ -match '^kpp coverage: [0-9]+ file' }) | Select-Object -Last 1
    }
    Check 'the run''s coverage shown by itself' ([bool]$loaded) $(if ($loaded) { "$loaded; {0:N1} s" -f $t.Elapsed.TotalSeconds } else { 'no "kpp coverage:" line in the log' })
    $t = [Diagnostics.Stopwatch]::StartNew()
    $shown = ''
    while ($t.Elapsed.TotalSeconds -lt $Timeout)
    {
      Open $p.File $p.Line $p.Column
      try { $dte.ExecuteCommand('Edit.QuickInfo') } catch { }
      Start-Sleep -Milliseconds 700
      $shown = ((PopupText | Select-Object -Unique) -join ' ') -replace '\s+', ' '
      if ($shown.Contains($CoverageText)) { break }
    }
    Check "coverage's Quick Info at $CoverageAt" ($shown.Contains($CoverageText)) ("'{0}'; {1:N1} s" -f $shown, $t.Elapsed.TotalSeconds)
    Snap 'coverage'
    if ($CoverageTestsAt)
    {
      $p = Position $CoverageTestsAt
      $t = [Diagnostics.Stopwatch]::StartNew()
      $shown = ''
      while ($t.Elapsed.TotalSeconds -lt $Timeout)
      {
        Open $p.File $p.Line $p.Column
        try { $dte.ExecuteCommand('Edit.QuickInfo') } catch { }
        Start-Sleep -Milliseconds 700
        $shown = ((PopupText | Select-Object -Unique) -join ' ') -replace '\s+', ' '
        if ($shown.Contains($CoverageTestsText)) { break }
      }
      Check "coverage's tests in Quick Info at $CoverageTestsAt" ($shown.Contains($CoverageTestsText)) ("'{0}'; {1:N1} s" -f $shown, $t.Elapsed.TotalSeconds)
      Snap 'coverage-tests'
    }
    $dte.ExecuteCommand('Edit.SelectionCancel')
    try { $dte.ExecuteCommand('Tools.kppShowCoverage') } catch { "Tools.kppShowCoverage: $_" }
    Start-Sleep -Milliseconds 800
    $hidden = @(Get-Content (ServerLog) -ErrorAction SilentlyContinue | Where-Object { $_ -match '^kpp coverage: hidden' }).Count -gt 0
    Check 'Tools.kppShowCoverage hides it' $hidden ''
    Snap 'coverage-hidden'
    $before = @(Get-Content (ServerLog) -ErrorAction SilentlyContinue | Where-Object { $_ -match '^kpp coverage: [0-9]+ file' }).Count
    try { $dte.ExecuteCommand('Tools.kppShowCoverage') } catch { "Tools.kppShowCoverage: $_" }
    Start-Sleep -Milliseconds 800
    $after = @(Get-Content (ServerLog) -ErrorAction SilentlyContinue | Where-Object { $_ -match '^kpp coverage: [0-9]+ file' }).Count
    Check 'Tools.kppShowCoverage shows it again' ($after -gt $before) "$before, then $after lines"
  }

  # Completion: a line typed in, Edit.ListMembers at its end, the list's items.
  if ($CompleteAt)
  {
    $p = Position "${CompleteAt}:1"
    Open $p.File $p.Line 1
    $document = $dte.ActiveDocument
    $document.Selection.Insert("$CompleteText`n")
    $t = [Diagnostics.Stopwatch]::StartNew()
    $items = @()
    $script:listed = 0
    while ($t.Elapsed.TotalSeconds -lt $Timeout)
    {
      $document.Selection.MoveToLineAndOffset($p.Line, $CompleteText.Length + 1)
      try { $dte.ExecuteCommand('Edit.ListMembers') } catch { }
      Start-Sleep -Milliseconds 700
      $items = @(PopupText -Items)
      if ($items -contains $CompleteExpect) { break }
    }
    Check "completion after '$($CompleteText.Trim())'" ($items -contains $CompleteExpect) ("{0} items, {1}; {2:N1} s" -f $script:listed, (($items | Select-Object -First 8) -join ', '), $t.Elapsed.TotalSeconds)
    Snap 'completion'
    $dte.ExecuteCommand('Edit.SelectionCancel')
    $document.Undo() | Out-Null
  }

  # An error typed in: the Error List shows the server's diagnostic, and it goes after undo.
  Open $File $Line 1
  $dte.ActiveDocument.Selection.Insert("  kppUndeclaredName();`n")
  $document = $dte.ActiveDocument
  $dte.ExecuteCommand('View.ErrorList')
  # DTE's ErrorItems has the build's errors only: the Error List's rows are read as UI Automation sees them.
  # (read again when an element goes while it is read: a window Visual Studio closes meanwhile)
  function ErrorRow($text = 'kppUndeclaredName')
  {
    for ($try = 1; ; $try++)
    {
      try
      {
        $window = [Windows.Automation.AutomationElement]::FromHandle($devenv.MainWindowHandle)
        $rows = $window.FindAll([Windows.Automation.TreeScope]::Descendants,
          [Windows.Automation.Condition]::TrueCondition)
        foreach ($row in $rows) { if ($row.Current.Name -like "*$text*") { return $row.Current.Name } }
        return $null
      }
      catch [Windows.Automation.ElementNotAvailableException] { if ($try -ge 5) { throw } Start-Sleep -Milliseconds 300 }
      catch { if ($try -ge 5 -or $_.Exception.InnerException -isnot [Windows.Automation.ElementNotAvailableException]) { throw } Start-Sleep -Milliseconds 300 }
    }
  }
  $t = [Diagnostics.Stopwatch]::StartNew()
  $found = $null
  while (-not $found -and $t.Elapsed.TotalSeconds -lt $Timeout) { Start-Sleep -Milliseconds 500; $found = ErrorRow }
  Check 'a typed error in the Error List' ([bool]$found) $(if ($found) { "'{0}'; {1:N1} s" -f $found, $t.Elapsed.TotalSeconds } else { 'none' })
  $document.Undo() | Out-Null
  $document.Save() | Out-Null
  $t = [Diagnostics.Stopwatch]::StartNew()
  while ((ErrorRow) -and $t.Elapsed.TotalSeconds -lt $Timeout) { Start-Sleep -Milliseconds 500 }
  Check 'the error gone after undo' (-not (ErrorRow)) ("{0:N1} s" -f $t.Elapsed.TotalSeconds)

  # -RestartServer: the language server stopped as the installer stops it (kpp.iss, PrepareToInstall): the
  # extension starts another, which serves the Error List again.
  if ($RestartServer)
  {
    $servers = @(Get-CimInstance Win32_Process -Filter "Name='kpp.exe'" | Where-Object { $_.ParentProcessId -eq $devenv.Id -and $_.CommandLine -match '--lsp' })
    $servers | ForEach-Object { Stop-Process -Id $_.ProcessId -Force }
    $t = [Diagnostics.Stopwatch]::StartNew()
    $again = @()
    while (-not $again -and $t.Elapsed.TotalSeconds -lt $Timeout)
    {
      Start-Sleep -Milliseconds 500
      $again = @(Get-CimInstance Win32_Process -Filter "Name='kpp.exe'" | Where-Object { $_.ParentProcessId -eq $devenv.Id -and $_.CommandLine -match '--lsp' -and $servers.ProcessId -notcontains $_.ProcessId })
    }
    Check 'a stopped language server started again' ($servers.Count -gt 0 -and $again.Count -gt 0) ("{0} stopped, {1} started; {2:N1} s" -f $servers.Count, $again.Count, $t.Elapsed.TotalSeconds)
    Open $File $Line 1
    $dte.ActiveDocument.Selection.Insert("  kppUndeclaredName();`n")
    $document = $dte.ActiveDocument
    $t = [Diagnostics.Stopwatch]::StartNew()
    $found = $null
    while (-not $found -and $t.Elapsed.TotalSeconds -lt $Timeout) { Start-Sleep -Milliseconds 500; $found = ErrorRow }
    Check 'a typed error in the Error List from the new server' ([bool]$found) $(if ($found) { "'{0}'; {1:N1} s" -f $found, $t.Elapsed.TotalSeconds } else { 'none' })
    $document.Undo() | Out-Null
    $document.Save() | Out-Null
  }

  # Inactive code: the regions the extension was sent for the file, as its log gives them.
  if ($InactiveFile)
  {
    $leaf = Split-Path $InactiveFile -Leaf
    function InactiveNow
    {
      $now = $null
      foreach ($l in (Get-Content (ServerLog) -ErrorAction SilentlyContinue))
      {
          if ($l -match "^kpp: inactive regions in .*\\$([regex]::Escape($leaf)): ?(.*)$") { $now = $Matches[1] }
      }
      $now
    }
    function WaitInactive($what, $expected)
    {
      $t = [Diagnostics.Stopwatch]::StartNew()
      while ((InactiveNow) -ne $expected -and $t.Elapsed.TotalSeconds -lt $Timeout) { Start-Sleep -Milliseconds 300 }
      Check $what ((InactiveNow) -eq $expected) ("'{0}', expected '{1}'; {2:N1} s" -f (InactiveNow), $expected, $t.Elapsed.TotalSeconds)
    }
    $p = Position "${InactiveFile}:1:1"
    Open $p.File 1 1
    WaitInactive "inactive code in $InactiveFile (debug)" $InactiveDebug
    Start-Sleep -Seconds 2
    Snap 'inactive-debug'
    if ($Solution -and $InactiveRelease)
    {
      $dte.Solution.SolutionBuild.SolutionConfigurations.Item('Release').Activate()
      WaitInactive "inactive code in $InactiveFile (Release)" $InactiveRelease
      Start-Sleep -Seconds 2
      Snap 'inactive-release'
      $dte.Solution.SolutionBuild.SolutionConfigurations.Item('Debug').Activate()
      WaitInactive "inactive code in $InactiveFile (Debug again)" $InactiveDebug
    }
  }

  # The cells: the active configuration and the startup project pick the server's cell.
  if ($Solution -and $CellError)
  {
    $build = $dte.Solution.SolutionBuild
    $first = @($build.StartupProjects)[0]
    $firstName = [IO.Path]::GetFileNameWithoutExtension($first)
    function Wait($what, $present)
    {
      $t = [Diagnostics.Stopwatch]::StartNew()
      while ([bool](ErrorRow $CellError) -ne $present -and $t.Elapsed.TotalSeconds -lt $Timeout) { Start-Sleep -Milliseconds 500 }
      $row = ErrorRow $CellError
      Check $what ([bool]$row -eq $present) ("{0}; {1:N1} s" -f $(if ($row) { "'$row'" } else { 'no such error' }), $t.Elapsed.TotalSeconds)
    }
    $build.SolutionConfigurations.Item($CellConfiguration).Activate()
    Wait "$firstName, $CellConfiguration`: the error '$CellError'" $true
    if ($OtherTarget)
    {
      $build.StartupProjects = "$OtherTarget.vcxproj"
      Wait "$OtherTarget, $CellConfiguration`: no error '$CellError'" $false
      $build.StartupProjects = $first
    }
    $build.SolutionConfigurations.Item('Debug').Activate()
    Wait "$firstName, Debug: no error '$CellError'" $false
  }

  Snap 'end'
}
finally
{
  # The test's edits are not saved: a save prompt would keep Visual Studio open.
  try { $dte.Documents.CloseAll(2) } catch { }
  $dte.Quit()
  if (-not $devenv.WaitForExit(60000)) { "test.ps1: Visual Studio $($devenv.Id) did not quit" }
}
$log = ServerLog
# The colors (docs/editors.md, "Colors"): the extension took -File's semantic tokens after a check.
$leaf = Split-Path $File -Leaf
$colored = @(Get-Content $log -ErrorAction SilentlyContinue | Where-Object { $_ -match "^kpp: semantic tokens in .*\\$([regex]::Escape($leaf)): ([0-9]+)$" -and [int]$Matches[1] -gt 0 })
Check "semantic tokens of $File" ($colored.Count -gt 0) $(if ($colored) { $colored[-1] } else { 'none in the log' })
if (Test-Path $log)
{
  "the server's log: $log"
  Get-Content $log | Where-Object { $_ -match 'the project of|check \d+:' } | ForEach-Object { '  ' + $_.Substring(0, [Math]::Min(160, $_.Length)) }
}
"done, $failures failed"
if ($failures) { exit 1 }
exit 0

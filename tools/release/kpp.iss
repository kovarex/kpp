; The kpp installer (docs/build.md, "Installing"), built by package.ps1 with Inno Setup 6:
; ISCC /DVersion=X /DSource=<build\release\kpp> /O<output> kpp.iss
; Installs kpp.exe, stdlib\, projectlib\, libraries\ (the official libraries), and the bundled toolchain (bin\, include\, lib\,
; x86_64-w64-mingw32\: llvm-mingw, design.md 17) into Program Files\kpp and puts that directory on
; the system PATH; the uninstaller takes it off again. When VS Code is found (CodeCommand), it offers
; to install the VS Code extension kpp-vscode.vsix into it, as the user who started the installer
; (named for its editor: Windows opens every .vsix in Visual Studio's installer, which refuses a VS
; Code extension); when Visual Studio 2022 17.14 or later is found (VSIXInstaller), the Visual Studio
; extension kpp-visualstudio.vsix likewise. kpp needs nothing of Visual Studio's, so nothing is
; required.
; Its version is kpp's own, which package.ps1 passes (kpp --version; docs/build.md, "Versions").
#ifndef Version
  #error kpp.iss is built by package.ps1, which passes kpp's version (/DVersion)
#endif

[Setup]
AppId={{6B3D2A6E-58C1-4F0B-9E1D-4A7C2B9F0E31}
AppName=kpp
AppVersion={#Version}
AppPublisher=kpp
AppPublisherURL=https://github.com/kovarex/kpp
; Releases before 2026-11-02 installed into a capitalised folder; an upgrade moves it to Program
; Files\kpp: the folder is renamed and its PATH entry replaced (InstallDir, CurStepChanged).
DefaultDirName={code:InstallDir}
UsePreviousAppDir=no
DisableProgramGroupPage=yes
OutputBaseFilename=kpp-{#Version}-setup
; lzma2's best, solid, in 8 threads: 16 to 28 s and 45.2 MB on PC-PRACOVNA against 68 s and 44.7 MB
; in one thread (docs/build.md, "Installing", 2026-11-02; ultra64 runs out of memory in ISCC).
Compression=lzma2
LZMANumBlockThreads=8
SolidCompression=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
ChangesEnvironment=yes
; Explorer is told when the task fileicon gives .kpp its icon.
ChangesAssociations=yes
; Not Windows' Restart Manager, which closed an editor's language server before the copy (its editor started it again
; while kpp.exe was renamed aside): a kpp.exe in use is renamed aside, and its language servers stopped after the copy
; (SetKppAside, StopOldLanguageServers).
CloseApplications=no
UninstallDisplayName=kpp {#Version}

; FreeBSD 14.3's headers and libraries (sysroots\freebsd-x86_64, about 90 MB installed), so that `kpp
; --target freebsd` builds as installed: a component, chosen by default (kovarex, 2026-11-04);
; without it, --target freebsd needs --sysroot. Unchosen in a later install, the earlier one's goes.
; ld64.lld.exe is ld.lld.exe under another name: copied from the installed one rather than unpacked a second time
; (52 MB of LZMA, which unpacks on one thread).
#if DirExists(Source + "\sysroots\freebsd-x86_64")
[Components]
Name: main; Description: "kpp (the compiler, its standard library and toolchain)"; Types: full compact custom; Flags: fixed
Name: freebsd; Description: "FreeBSD 14.3 headers and libraries, for kpp --target freebsd (about 90 MB)"; Types: full

[Files]
Source: "{#Source}\*"; DestDir: "{app}"; Excludes: "\sysroots,\bin\ld64.lld.exe"; Flags: recursesubdirs ignoreversion; Components: main
Source: "{app}\bin\ld.lld.exe"; DestDir: "{app}\bin"; DestName: "ld64.lld.exe"; Flags: external ignoreversion; Components: main
Source: "{#Source}\sysroots\freebsd-x86_64\*"; DestDir: "{app}\sysroots\freebsd-x86_64"; Flags: recursesubdirs ignoreversion; Components: freebsd

#else
[Files]
Source: "{#Source}\*"; DestDir: "{app}"; Excludes: "\bin\ld64.lld.exe"; Flags: recursesubdirs ignoreversion
Source: "{app}\bin\ld.lld.exe"; DestDir: "{app}\bin"; DestName: "ld64.lld.exe"; Flags: external ignoreversion
#endif

; An install leaves the release's folders as the release has them: every folder of the package (and the FreeBSD sysroot,
; which goes when its component is not chosen) is deleted before the files are copied, so a file an earlier release had
; and this one has not is gone (an old stdlib\io\Stream.kpp left beside the files it was split into declared everything
; twice). The files at the top of {app} and folders the release has not stay.
#define FindHandle
#define FindResult
#define FolderName
#sub DeleteReleaseFolder
  #expr FolderName = FindGetFileName(FindHandle)
  #if FolderName != "." && FolderName != ".." && FolderName != "sysroots" && DirExists(Source + "\" + FolderName)
Type: filesandordirs; Name: "{app}\{#FolderName}"
  #endif
#endsub
[InstallDelete]
#for {FindHandle = FindResult = FindFirst(Source + "\*", faDirectory); FindResult; FindResult = FindNext(FindHandle)} DeleteReleaseFolder
#if FindHandle
  #expr FindClose(FindHandle)
#endif
Type: filesandordirs; Name: "{app}\sysroots\freebsd-x86_64"
; Earlier releases' name for the VS Code extension, which opened in Visual Studio's installer.
Type: files; Name: "{app}\kpp.vsix"

; The old kpp.exe an install renamed aside (SetKppAside) and a build still ran then.
[UninstallDelete]
Type: files; Name: "{app}\kpp.exe.*.old"

; Only a package with kpp-vscode.vsix offers it (package.ps1 leaves it out by hand without Node.js).
; cmd /c ""...\code.cmd" --install-extension "...\kpp-vscode.vsix" --force": cmd takes off the outer
; quotes and keeps the inner ones.
#if FileExists(Source + "\kpp-vscode.vsix")
[Tasks]
Name: vscode; Description: "Install kpp-vscode.vsix, the kpp extension for VS Code (colouring and IntelliSense), into VS Code"; Check: VSCodeFound

[Run]
Filename: "{cmd}"; Parameters: "/c """"{code:CodeCommandOf}"" --install-extension ""{app}\kpp-vscode.vsix"" --force"""; Flags: runasoriginaluser runhidden waituntilterminated; Tasks: vscode; StatusMsg: "Installing the VS Code extension (kpp-vscode.vsix)..."
#endif

; The Visual Studio extension (tools/vs/vsix), for Visual Studio 2022 17.14 or later, through that
; Visual Studio's VSIXInstaller (VSIXInstaller), as the user who started the installer: an extension
; is the user's own.
#if FileExists(Source + "\kpp-visualstudio.vsix")
[Tasks]
Name: visualstudio; Description: "Install kpp-visualstudio.vsix, the kpp extension for Visual Studio (colouring and IntelliSense), into Visual Studio 2022 (restart it afterwards)"; Check: VSIXInstallerFound

[Run]
Filename: "{code:VSIXInstallerOf}"; Parameters: "/quiet ""{app}\kpp-visualstudio.vsix"""; Flags: runasoriginaluser waituntilterminated; Tasks: visualstudio; StatusMsg: "Installing the Visual Studio extension (kpp-visualstudio.vsix)..."
; VSIXInstaller replaces the extension's folder but leaves Visual Studio's configuration naming the old one, so
; the next start has no grammar and no extension (a FileNotFoundException, every word in the text's color).
Filename: "{code:DevenvOf}"; Parameters: "/updateconfiguration"; Flags: runasoriginaluser waituntilterminated; Tasks: visualstudio; StatusMsg: "Updating Visual Studio's configuration for the extension..."
#endif

; The .kpp file icon in File Explorer (kpp-file.ico, tools/vs/vsix/make-icons.ps1), asked as a task: .kpp is a
; kpp.source file, whose icon it is. No program opens it: double-clicking one asks, as before. Visual Studio's
; Solution Explorer takes its icon from the Visual Studio extension, not from this.
[Tasks]
Name: fileicon; Description: "Give .kpp files kpp's icon in File Explorer"

[Registry]
Root: HKLM; Subkey: "Software\Classes\.kpp"; ValueType: string; ValueName: ""; ValueData: "kpp.source"; Flags: uninsdeletevalue; Tasks: fileicon
Root: HKLM; Subkey: "Software\Classes\kpp.source"; ValueType: string; ValueName: ""; ValueData: "kpp source file"; Flags: uninsdeletekey; Tasks: fileicon
Root: HKLM; Subkey: "Software\Classes\kpp.source\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\kpp-file.ico"; Tasks: fileicon

[Registry]
Root: HKLM; Subkey: "SYSTEM\CurrentControlSet\Control\Session Manager\Environment"; ValueType: expandsz; ValueName: "Path"; ValueData: "{olddata};{app}"; Check: NotOnPath(ExpandConstant('{app}'))

[Code]
function NotOnPath(Directory: string): Boolean;
var
  Path: string;
begin
  if not RegQueryStringValue(HKLM, 'SYSTEM\CurrentControlSet\Control\Session Manager\Environment', 'Path', Path) then
    Result := True
  else
    Result := Pos(';' + Uppercase(Directory) + ';', ';' + Uppercase(Path) + ';') = 0;
end;

// VS Code's command line, bin\code.cmd: on the PATH, else where VS Code's user installer puts it
// (%LOCALAPPDATA%\Programs), else its system installer's (Program Files); '' when there is none.
function CodeCommand(): string;
var
  Path, Dir: string;
  At: Integer;
begin
  Result := '';
  Path := GetEnv('PATH') + ';';
  while (Result = '') and (Path <> '') do
  begin
    At := Pos(';', Path);
    Dir := RemoveQuotes(Trim(Copy(Path, 1, At - 1)));
    Delete(Path, 1, At);
    if (Dir <> '') and FileExists(AddBackslash(Dir) + 'code.cmd') then
      Result := AddBackslash(Dir) + 'code.cmd';
  end;
  if (Result = '') and FileExists(ExpandConstant('{localappdata}\Programs\Microsoft VS Code\bin\code.cmd')) then
    Result := ExpandConstant('{localappdata}\Programs\Microsoft VS Code\bin\code.cmd');
  if (Result = '') and FileExists(ExpandConstant('{commonpf64}\Microsoft VS Code\bin\code.cmd')) then
    Result := ExpandConstant('{commonpf64}\Microsoft VS Code\bin\code.cmd');
end;

// (CodeCommand for {code:...}, which passes a parameter)
function CodeCommandOf(Param: string): string;
begin
  Result := CodeCommand();
end;

function VSCodeFound(): Boolean;
begin
  Result := CodeCommand() <> '';
end;

var
  VSIXInstallerPath: string;
  VSIXInstallerLooked: Boolean;

// Visual Studio 2022's VSIXInstaller.exe, 17.14 or later (the extension's lowest), as vswhere finds
// it; '' when there is none. vswhere runs once.
function VSIXInstaller(): string;
var
  VsWhere, Found: string;
  Lines: TArrayOfString;
  Code: Integer;
begin
  if not VSIXInstallerLooked then
  begin
    VSIXInstallerLooked := True;
    VsWhere := ExpandConstant('{commonpf32}\Microsoft Visual Studio\Installer\vswhere.exe');
    Found := ExpandConstant('{tmp}\vsixinstaller.txt');
    if FileExists(VsWhere) and
       Exec(ExpandConstant('{cmd}'), '/c ""' + VsWhere + '" -latest -version [17.14,18.0) -find Common7\IDE\VSIXInstaller.exe > "' + Found + '""',
            '', SW_HIDE, ewWaitUntilTerminated, Code) and (Code = 0) and LoadStringsFromFile(Found, Lines) and (GetArrayLength(Lines) > 0) and
       FileExists(Trim(Lines[0])) then
      VSIXInstallerPath := Trim(Lines[0]);
  end;
  Result := VSIXInstallerPath;
end;

// (VSIXInstaller for {code:...}, which passes a parameter)
function VSIXInstallerOf(Param: string): string;
begin
  Result := VSIXInstaller();
end;

// That Visual Studio's devenv.exe, beside it.
function DevenvOf(Param: string): string;
begin
  Result := ExtractFilePath(VSIXInstaller()) + 'devenv.exe';
end;

function VSIXInstallerFound(): Boolean;
begin
  Result := VSIXInstaller() <> '';
end;

procedure RemoveFromPath(Directory: string);
var
  Path: string;
  At: Integer;
begin
  if not RegQueryStringValue(HKLM, 'SYSTEM\CurrentControlSet\Control\Session Manager\Environment', 'Path', Path) then
    exit;
  At := Pos(';' + Uppercase(Directory) + ';', ';' + Uppercase(Path) + ';');
  if At = 0 then
    exit;
  // At is where ';Directory;' starts in ';' + Path + ';': the entry and one separator go.
  if At = 1 then
    Delete(Path, 1, Length(Directory) + 1)
  else
    Delete(Path, At - 1, Length(Directory) + 1);
  RegWriteExpandStringValue(HKLM, 'SYSTEM\CurrentControlSet\Control\Session Manager\Environment', 'Path', Path);
end;

// The previous install's folder, as UsePreviousAppDir would keep it, except that the default folder
// of earlier releases, capitalised, is Program Files\kpp as written here.
function InstallDir(Param: string): string;
var
  Previous: string;
begin
  Result := ExpandConstant('{autopf}\kpp');
  if RegQueryStringValue(HKLM, 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{6B3D2A6E-58C1-4F0B-9E1D-4A7C2B9F0E31}_is1',
    'Inno Setup: App Path', Previous) and (CompareText(Previous, Result) <> 0) then
    Result := Previous;
end;

// Runs a PowerShell command, hidden; false (and a line in the log) when it fails.
function PowerShell(Command, What: string): Boolean;
var
  Code: Integer;
begin
  Result := Exec('powershell.exe', '-NoProfile -ExecutionPolicy Bypass -Command "' + Command + '"', '', SW_HIDE, ewWaitUntilTerminated, Code) and (Code = 0);
  if not Result then
    Log('Could not ' + What + ' (exit ' + IntToStr(Code) + ')');
end;

// kpp.exe as an earlier install left it, renamed aside (SetKppAside): kpp.exe.TIME.old.
const
  OldKppPattern = 'kpp.exe.*.old';

// The old kpp.exe is renamed aside before the files are copied: Windows replaces no running executable but renames
// one, and an editor's language server (`kpp --lsp`) or a build may run it (kovarex, 2026-11-22: with Visual Studio
// open the install stopped at "DeleteFile failed; code 5" on kpp.exe; its extension starts a stopped language server
// again at once, from the same kpp.exe, so stopping it before the copy left the file in use). The language servers
// running it are noted first, by process id (a renamed process's ExecutablePath stays the name it was started by), and
// stopped after the copy (StopOldLanguageServers).
procedure SetKppAside();
var
  Exe, Aside: string;
begin
  Exe := ExpandConstant('{app}\kpp.exe');
  if not FileExists(Exe) then
    exit;
  PowerShell('Set-Content -Encoding ascii ''' + ExpandConstant('{tmp}\kpp-lsp.txt') + ''' @(Get-CimInstance Win32_Process | ' +
    'Where-Object { $_.ExecutablePath -eq ''' + Exe + ''' -and $_.CommandLine -match ''--lsp'' } | ForEach-Object { $_.ProcessId })',
    'note the language servers of ' + Exe);
  Aside := Exe + '.' + GetDateTimeString('yyyymmddhhnnss', #0, #0) + '.old';
  if RenameFile(Exe, Aside) then
    Log('Renamed ' + Exe + ' to ' + Aside + ' (it may be running)')
  else
    Log('Could not rename ' + Exe + ' aside: it is replaced in place');
end;

// The language servers an editor started from the old kpp.exe (noted by SetKppAside) are stopped once the new one is
// there (kovarex, 2026-11-17: Visual Studio kept showing the old kpp's errors after an upgrade). The editors start the
// new one: VS Code's client by itself, Visual Studio's extension when its server stops (KppLanguageClient). Then the
// renamed files go, but one that a build still runs, which the next install or the uninstaller deletes.
procedure StopOldLanguageServers();
var
  Dir: string;
begin
  Dir := ExpandConstant('{app}');
  PowerShell('$ids = @(Get-Content -ErrorAction SilentlyContinue ''' + ExpandConstant('{tmp}\kpp-lsp.txt') + '''); ' +
    '$old = @($ids | ForEach-Object { Get-CimInstance Win32_Process -Filter (''ProcessId='' + $_) } | Where-Object { $_.CommandLine -match ''--lsp'' }); ' +
    'foreach ($p in $old) { Stop-Process -Id $p.ProcessId -Force -ErrorAction SilentlyContinue }; ' +
    'foreach ($p in $old) { Wait-Process -Id $p.ProcessId -Timeout 10 -ErrorAction SilentlyContinue }; ' +
    'Get-ChildItem -LiteralPath ''' + Dir + ''' -Filter ''' + OldKppPattern + ''' | Remove-Item -Force -ErrorAction SilentlyContinue; exit 0',
    'stop the language servers of the old kpp.exe in ' + Dir);
end;

// Windows keeps a folder's case: a folder whose name differs from {app}'s only in case is renamed
// through a temporary name, and its PATH entry (compared without case) is taken off, for [Registry]
// to add {app} as written. Then kpp.exe is renamed aside (SetKppAside); after the copy, the old one's
// language servers stop (StopOldLanguageServers).
procedure CurStepChanged(CurStep: TSetupStep);
var
  Dir, Old: string;
  FindRec: TFindRec;
begin
  if CurStep = ssPostInstall then
    StopOldLanguageServers();
  if CurStep <> ssInstall then
    exit;
  Dir := ExpandConstant('{app}');
  Old := '';
  if FindFirst(Dir, FindRec) then
  begin
    if FindRec.Name <> ExtractFileName(Dir) then
      Old := ExtractFilePath(Dir) + FindRec.Name;
    FindClose(FindRec);
  end;
  if Old <> '' then
  begin
    // Halfway (the temporary name taken, the new one refused), the folder goes back to its old name,
    // so that the install updates it rather than a new, empty one.
    if not RenameFile(Old, Dir + '.renaming') then
      Log('Could not rename ' + Old + ' to ' + Dir + ': it keeps its name')
    else if not RenameFile(Dir + '.renaming', Dir) then
    begin
      Log('Could not rename ' + Dir + '.renaming to ' + Dir + ': back to ' + Old);
      RenameFile(Dir + '.renaming', Old);
    end;
    RemoveFromPath(Dir);
  end;
  SetKppAside();
end;

// The compile servers this kpp.exe started are stopped before the files are replaced, every user's (copies of it in
// %TEMP%\kpp-server, `kpp-server-KEY.exe --serve KEY "<this kpp.exe>" STAMP`; kovarex, 2026-11-21: Visual Studio's
// builds of a newly installed kpp kept reaching the old one's server until he ended it by hand): a server also exits
// by itself once its kpp changes, but only between builds. A build running from this folder is left alone, and an
// editor's language server until the new kpp.exe is there (SetKppAside).
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Exe: string;
begin
  Result := '';
  Exe := ExpandConstant('{app}\kpp.exe');
  if not FileExists(Exe) then
    exit;
  PowerShell('Get-CimInstance Win32_Process | Where-Object { $_.CommandLine -and $_.CommandLine.IndexOf('' --serve '') -ge 0 -and ' +
    '$_.CommandLine.IndexOf([char]34 + ''' + Exe + ''' + [char]34, [StringComparison]::OrdinalIgnoreCase) -ge 0 } | ' +
    'ForEach-Object { Stop-Process -Id $_.ProcessId -Force }',
    'stop the compile servers of ' + Exe);
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usPostUninstall then
    RemoveFromPath(ExpandConstant('{app}'));
end;

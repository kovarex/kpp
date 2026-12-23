# kpp-visualstudio.vsix: kpp in Visual Studio 2022

The Visual Studio extension (docs/editors.md, "Visual Studio 2022"). It needs Visual Studio
2022 17.14 or later. It gives:
- colouring, from the TextMate grammar `tools\vs\kpp\Syntaxes\kpp.tmLanguage.json`, and VS
  Code's `language-configuration.json` (comments, brackets), both registered by `kpp.pkgdef`;
- IntelliSense from the compiler's language server, `kpp --lsp`: errors (squiggles and the Error
  List), go to definition (F12, Edit.GoToDefinition), hover, completion and references, through
  Visual Studio's language client;
- go to declaration (Ctrl+F12, Edit.GoToDeclaration). Visual Studio's language client leaves that
  command unavailable, so `GoToDeclaration.cs` handles it in .kpp editors: it sends
  `textDocument/declaration` on the client's connection and opens the answer;
- the program's names in the search window (Ctrl+T, Edit.GoToAll). Visual Studio cancels its own search over language
  clients before it asks the server, so `SymbolSearch.cs` sends `workspace/symbol` itself. It is built against the
  search window's assembly of the Visual Studio that builds it (no NuGet package has it);
- the colors (docs/editors.md, "Colors"), VS Code's Light Modern and Dark Modern: `SemanticColors.cs`
  draws the server's semantic tokens as kpp's own classifications (`Colors.cs`), and
  `kpp.tmLanguage.tmTheme` the grammar's control keywords, numbers, strings and comments; `make-colors.ps1` has
  the colors per theme;
- the cell (docs/editors.md, "Cells") from a solution kpp generated: `Cell.cs` takes the startup
  project as the target and the active configuration as the configuration. They go to the server
  at its start, and as `kpp/selectCell` when either changes.

- test coverage (docs/editors.md, "Coverage in Visual Studio"): Tools > kpp > Show Coverage and Load
  Coverage File... (`KppPackage.cs`, `KppCommands.vsct`, registered by `kpp.pkgdef`) show a `kpp --coverage`
  file's statements, conditions and missing defaults as colours, with Quick Info (`Coverage.cs`).

- the .kpp file icon in Solution Explorer (docs/editors.md, "The .kpp file icon"): `kpp.pkgdef` names it for .kpp,
  `kpp.imagemanifest` lists its pictures, `make-icons.ps1` draws them (`Images\`); run it again after changing
  the drawing.

It also gives the debugger kpp's `this.x` in the watch window, hovers, the Immediate window and breakpoint
conditions (docs/debugging.md, "this in the watch window"): `KppFrameLanguage.cs` and
`KppExpressionEvaluator.cs`, debugger engine components configured by `KppVisualStudio.vsdconfigxml`.

It is an in-process extension (`ILanguageClient`, `ILanguageClientCustomMessage2`), not a
VisualStudio.Extensibility `LanguageServerProvider`. The out-of-process provider gives an
extension no way to send the server a request of its own, so it cannot serve go to
declaration. Installing it therefore needs a restart of Visual Studio.

- **The server:** `KPP_LSP_SERVER` when that is set, else `kpp.exe` on the PATH (the installer puts
  it there), else `kpp.exe`. Its log goes to `%LOCALAPPDATA%\kpp\visual-studio-lsp.log`. (`visual-studio-lsp-PID.log` when another Visual Studio holds that one.) When no
  server is found, Visual Studio's info bar says so.
- **Build:** `build.cmd` writes `tools\vs\kpp-visualstudio.vsix`. It needs the .NET 8 SDK (`winget install
  --id Microsoft.DotNet.SDK.8 -e`) and Visual Studio's MSBuild; the "Visual Studio extension
  development" workload is not needed.
- **Install:** the kpp installer does it (`VSIXInstaller.exe /quiet`, with the release's version in the manifest, so a
  later release replaces an earlier one); or double-click kpp-visualstudio.vsix, or run `VSIXInstaller.exe
  kpp-visualstudio.vsix` from Visual Studio's Common7\IDE. Restart Visual Studio afterwards.
- **Test:** `test.ps1` installs it into the experimental instance (`/rootsuffix Exp`), so the user's
  own Visual Studio is untouched. It opens a copy of a project as a folder, or with `-Solution` as
  the solution kpp generates. It checks through DTE and UI Automation:
  - where Edit.GoToDefinition and Edit.GoToDeclaration land;
  - that a typed error reaches the Error List, and leaves it after undo;
  - with `-HoverAt` and `-CompleteAt`, Quick Info's text and the completion list's items, read from
    their popups through UI Automation;
  - with `-CellError`, that the active configuration and the startup project switch the cell;
  - with `-ReferencesAt` and `-ReferencesCount`, Find All References (Shift+F12): the server's answer
    (its log line) and the rows Visual Studio's window shows;
  - with `-SearchFor` and `-SearchExpect`, a name typed letter by letter into the search window (Ctrl+T): its first
    line, and where Enter on it lands;
  - with `-NavigateBack`, that View.NavigateBackward (Alt+Left where bound) after go to definition
    returns to where it was asked.

  It ends with a screenshot of the window (usage in its header). The first start of the
  experimental instance shows Visual Studio's sign-in, which finishes on its own.

  `debugger-check.ps1` (after test.ps1 installed the extension) debugs `debugger-test` and checks `this.`
  in expressions and breakpoint conditions, setting a value, Locals, natvis and stepping.

  `colors-check.ps1` (likewise) opens `colors-test` and compares what each line draws, pixel by pixel, with the table
  of colors in Light and in Dark, and keeps the two pictures.

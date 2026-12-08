@echo off
rem One heavy job at a time on PRACOVNA: this script runs under tools\heavy\heavy.cmd (it says how).
if defined KPP_HEAVY_HELD goto :heavy_held
call "%~dp0..\..\tools\heavy\heavy.cmd" "%~f0" %*
exit /b %errorlevel%
:heavy_held
rem Converts the whole Factorio source (CommonUtil, Agui, src, and the tests with UnitTest++, the
rem unit-test library they are written in) to kpp into a factorio-in-kpp checkout (the directory given
rem as the first argument, else FACTORIO_IN_KPP: a thread's own copy, setup-checkout.cmd; C:\factorio-in-kpp
rem only for a factorio-in-kpp push, committed there by hand), each file at its path in
rem Factorio's repository (kpp's --convert-base): src\, tests\ and libraries\CommonUtil\ ... With it,
rem the C and C++ shims the game links (native\) into libraries\kpp-native\. What the game takes from
rem Factorio unchanged (data\, shaders\, the other libraries, the tests' saves) resources.cmd copies. Then converts the CommonUtil and Agui libraries and the game's Util module again on their
rem own (into kpp\, with the hand-written files kept there), checks that kpp compiles them, and runs
rem the smoke tests against that result: the stubs in tests\stubs\ stand in for the modules a whole
rem conversion pulls in (FloatCast.cpp merged into FloatCast.kpp needs global and Logging, for example).
rem Then imgui frames through the generated imgui interface (native\generate_imgui.py), the glm port
rem against glm, the converted Lua against the C++ build's (tests\lua_compat.lua, the gate of Lua's
rem conversion), and the GDI+ classes (overrides\added\src\Graphics\GdiplusClasses.kpp) against the
rem SDK's gdiplus.h, and RE2 through the RegexUtil override (tests\regex_smoke.kpp) with the game's re2.lib.
rem Last, the converter's own tests: the sizes a serialiser writes (tests\convert_sizes\sizes.cpp),
rem std::variant as typed unions (tests\convert_variant\variant.cpp) and Factorio's own printf
rem mismatches made explicit (tests\convert_formats\formats.cpp), whose conversions print what their
rem C++ builds print, and the rules where C and C++ differ (tests\convert_c\rules.c, pending), whose
rem conversion as C prints what its C build prints.
rem Hand-written parts are in overrides\.
rem The last line sums it up, and the exit code agrees with it: `convert: ALL PASSED (headline 0, release
rem errors 0, final errors 0, tests errors 0, smoke tests 16/16, C rules pending)` and 0; or `convert:
rem FAILED: STEP` (the first step that failed; the run stops there) or `convert: FAILED: headline 3,
rem release errors 0, ...` and 1.
setlocal
rem The Factorio source tree read (src, libraries, tests, data): C:\Factorio unless FACTORIO names another,
rem as a snapshot of an older commit taken with git archive. Its prebuilt libraries and executables
rem (vs2022\, bin\) are always C:\Factorio's.
if not defined FACTORIO set FACTORIO=C:\Factorio
rem Since 2026-11-11 C:\Factorio is kovarex's working tree on the kpp branch (the converted game), which
rem has no C++ to convert: FACTORIO names a C++ checkout of Factorio's master then (a clone with
rem --reference C:\Factorio, data\ left out of a sparse checkout, will do; its BuildVersion.hpp generated
rem from PowerShell or cmd, where `find` is Windows', not Git Bash's).
if not exist "%FACTORIO%\src\Main.cpp" (echo convert: %FACTORIO% has no C++ sources ^(src\Main.cpp^): set FACTORIO to a C++ checkout of Factorio, C:\Factorio being on the kpp branch& exit /b 2)
cd /d "%~dp0"
set KPP=..\..\compiler\build\kpp.exe
set SMOKES=0
set STEP=the whole conversion
set SRC=%FACTORIO%\src
rem The checkout written: the first argument, else FACTORIO_IN_KPP; none is an error. Each thread
rem writes its own copy (setup-checkout.cmd); C:\factorio-in-kpp, which every thread reads, only for
rem a factorio-in-kpp push.
set WHOLE=%FACTORIO_IN_KPP%
if not "%~1"=="" set WHOLE=%~1
if "%WHOLE%"=="" goto :nocheckout
rem Factorio's src\Info\BuildVersion.hpp is generated (FASTBuild runs scripts\build\generate_build_version.bat
rem and git ignores the file): a fresh clone has none, and its VERSION_STRING would be 42 unresolved names.
if not exist "%FACTORIO%\src\Info\BuildVersion.hpp" goto :nobuildversion
rem Lua (libraries\Lua): its .c files as the C++ the game compiles them as, with the game's C++
rem overloads of its API (LuaCPPUtilities.hpp), into kpp\Lua\.
rem No other input has .c files.
set LUA=%FACTORIO%\libraries\Lua
set EXT=--ext .cpp,.hpp,.h,.kpp,.c
rem The C libraries (c-libraries.cmd), first: each converted on its own by C's rules into
rem kpp\clib\NAME\ (its report there), then copied into the checkout's libraries\NAME\ and into
rem kpp\NAME\. Their headers stay C, but a scoped library's interface (CLIBSCOPED, design.md 16): the
rem checkout has them from resources.cmd, and the builds import them (CLIBINC). A scoped library is a
rem library of the builds (--library-root, and its build.kpp, c-libraries\NAME\build.kpp, in the
rem checkout), and the game's conversions write its names qualified (--convert-library, CLIBUSE).
set STEP=the C libraries
call "%~dp0c-libraries.cmd" || goto :failed
set CLIBKPP=
set CLIBWHOLE=
set CLIBUSE=
rem Each converted for Windows, Linux and FreeBSD (unless CONVERT_LINUX=0), Linux's and FreeBSD's made one by
rem config::platform, then that with Windows' (--convert-merge-platform, design.md 12), the marks taken out by
rem --convert-merge of that text with itself. A library whose Linux arm64 code differs from its x86-64 code,
rem c-libraries\NAME\arm64.txt (vorbis's and opus's SSE conversions, their fallbacks on arm64), is converted for
rem Linux arm64 too (tools\ports\linux-arm64-predefines.txt), and that made one with Linux x86-64's by config::arch first.
rem Each with the game's own defines beside clang's predefines (--convert-game-defines: the game's C libraries' build).
set LINUXCONVERT=--convert-platform linux --convert-predefines ..\..\tools\ports\linux-predefines.txt --convert-game-defines
set LINUXARM64CONVERT=--convert-platform linux --convert-predefines ..\..\tools\ports\linux-arm64-predefines.txt --convert-game-defines
set FREEBSDCONVERT=--convert-platform freebsd --convert-predefines ..\..\tools\ports\freebsd-predefines.txt --convert-game-defines
for %%d in (clib clib-w clib-l clib-la clib-lx clib-f clib-p clib-b) do if exist kpp\%%d rd /s /q kpp\%%d
for %%l in (%CLIBRARIES%) do (
  call :libraryUses %%l
  call %KPP% --no-std --quiet --c-sources --convert-marks --overrides c-libraries\%%l %%LIBUSE%% --convert kpp\clib-w\%%l --convert-base %FACTORIO% --ext .c,.h,.hpp %%CLIBSRC_%%l%% %%CLIBEX_%%l%% %%CLIBIN_%%l%% || goto :clibfailed
  if "%CONVERT_LINUX%"=="0" (xcopy /s /y /q /i kpp\clib-w\%%l kpp\clib-b\%%l >nul) else (
    call %KPP% --no-std --quiet --c-sources --convert-marks %LINUXCONVERT% --overrides c-libraries\%%l %%LIBUSE%% --convert kpp\clib-l\%%l --convert-base %FACTORIO% --ext .c,.h,.hpp %%CLIBSRC_%%l%% %%CLIBEX_%%l%% %%CLIBIN_%%l%% || goto :clibfailed
    call %KPP% --no-std --quiet --c-sources --convert-marks %FREEBSDCONVERT% --overrides c-libraries\%%l %%LIBUSE%% --convert kpp\clib-f\%%l --convert-base %FACTORIO% --ext .c,.h,.hpp %%CLIBSRC_%%l%% %%CLIBEX_%%l%% %%CLIBIN_%%l%% || goto :clibfailed
    set CLIBLINUX=kpp\clib-l\%%l
    if exist c-libraries\%%l\arm64.txt (
      call %KPP% --no-std --quiet --c-sources --convert-marks %LINUXARM64CONVERT% --overrides c-libraries\%%l %%LIBUSE%% --convert kpp\clib-la\%%l --convert-base %FACTORIO% --ext .c,.h,.hpp %%CLIBSRC_%%l%% %%CLIBEX_%%l%% %%CLIBIN_%%l%% || goto :clibfailed
      %KPP% --convert-merge-platform kpp\clib-l\%%l kpp\clib-la\%%l kpp\clib-lx\%%l "config::arch == Arch::X86_64" "config::arch == Arch::Arm64" > kpp\clib-lx-%%l.log 2>&1 || goto :clibmergefailed
      set CLIBLINUX=kpp\clib-lx\%%l
    )
    call %KPP% --convert-merge-platform %%CLIBLINUX%% kpp\clib-f\%%l kpp\clib-p\%%l Linux FreeBSD > kpp\clib-p-%%l.log 2>&1 || goto :clibmergefailed
    %KPP% --convert-merge-platform kpp\clib-w\%%l kpp\clib-p\%%l kpp\clib-b\%%l Windows Linux,FreeBSD > kpp\clib-b-%%l.log 2>&1 || goto :clibmergefailed
  )
  %KPP% --convert-merge kpp\clib-b\%%l kpp\clib-b\%%l kpp\clib\%%l > kpp\clib-%%l.log 2>&1 || goto :clibmergefailed
  if exist "%WHOLE%\libraries\%%l" del /s /q "%WHOLE%\libraries\%%l\*.kpp" >nul
  xcopy /s /y /q /i kpp\clib\%%l\libraries\%%l "%WHOLE%\libraries\%%l" >nul
  if exist kpp\%%l rd /s /q kpp\%%l
  xcopy /s /y /q /i kpp\clib\%%l\libraries\%%l kpp\%%l >nul
  if exist c-libraries\%%l\interface.txt (
    copy /y c-libraries\%%l\build.kpp "%WHOLE%\libraries\%%l" >nul
    call set CLIBKPP=%%CLIBKPP%% --library-root %%l kpp\%%l
    call set CLIBWHOLE=%%CLIBWHOLE%% --library-root %%l %WHOLE%\libraries\%%l --exclude %WHOLE%\libraries\%%l\build.kpp
    call set CLIBUSE=%%CLIBUSE%% --convert-library %%l kpp\clib\%%l\libraries\%%l
  ) else (
    call set CLIBKPP=%%CLIBKPP%% kpp\%%l
    call set CLIBWHOLE=%%CLIBWHOLE%% %WHOLE%\libraries\%%l
  )
)
echo C libraries converted: %CLIBRARIES% (scoped:%CLIBSCOPED%)
set STEP=the whole conversion
rem Fresh every run, as kpp\ below: a file an older conversion wrote and this one does not (a header
rem no file includes any more, as ShaderProgram.hpp) would stay in the tree and be built with it. The
rem conversion's files only: tests\ and the libraries keep resources.cmd's (saves, READMEs).
if exist "%WHOLE%\src" rd /s /q "%WHOLE%\src"
for %%d in (libraries\CommonUtil libraries\Agui libraries\cxxopts libraries\StackWalker libraries\Lua libraries\crc32fast libraries\UnitTest++ tests) do if exist "%WHOLE%\%%d" del /s /q "%WHOLE%\%%d\*.kpp" >nul
rem Both configurations (docs/design.md 12, "DEBUG as config::debug"): the game as its
rem FastDebug and its Release preprocess it, each #if group marked, made one text by --convert-merge,
rem a group whose two texts differ written as `if constexpr (config::debug)`
rem (overrides\configuration-choices.txt: the few no `if constexpr` can choose between).
for %%c in (debug release final) do if exist kpp\whole-%%c rd /s /q kpp\whole-%%c
set WHOLEWIN=%FACTORIO%\libraries\CommonUtil %FACTORIO%\libraries\Agui %FACTORIO%\libraries\cxxopts %FACTORIO%\libraries\StackWalker %LUA% %FACTORIO%\libraries\crc32fast %SRC% %FACTORIO%\libraries\UnitTest++ %FACTORIO%\tests
set WHOLEPOSIX=%FACTORIO%\libraries\CommonUtil %FACTORIO%\libraries\Agui %FACTORIO%\libraries\cxxopts %LUA% %FACTORIO%\libraries\crc32fast %SRC% %FACTORIO%\libraries\UnitTest++ %FACTORIO%\tests
call :whole kpp\whole-debug WHOLEWIN "" || goto :failed
call :whole kpp\whole-release WHOLEWIN "--convert-release" || goto :failed
rem And the official builds' FinalRelease: Release's defines with FINAL_RELEASE,
rem PACKAGED_BUILD and ALL_IN_ONE, a group whose text it alone has written with config::finalRelease.
call :whole kpp\whole-final WHOLEWIN "--convert-final" || goto :failed
rem The same three for Linux (docs/design.md 12, "One spelling on every platform"; CONVERT_LINUX=0
rem leaves it out, the checkout then Windows' alone)
rem (--convert-platform linux, clang's predefines in tools\ports\linux-predefines.txt and the game's defines, --convert-game-defines;
rem StackWalker is Windows' alone), each configuration's two made
rem one by config::platform (--convert-merge-platform), and those three made one by the configurations.
set WHOLEIN=kpp\whole
if "%CONVERT_LINUX%"=="0" goto :wholemerge
set STEP=the Linux conversion of the whole
for %%c in (debug release final) do if exist kpp\whole-linux-%%c rd /s /q kpp\whole-linux-%%c
for %%c in (debug release final) do if exist kpp\whole-both-%%c rd /s /q kpp\whole-both-%%c
for %%c in (debug release final) do if exist kpp\whole-freebsd-%%c rd /s /q kpp\whole-freebsd-%%c
for %%c in (debug release final) do if exist kpp\whole-posix-%%c rd /s /q kpp\whole-posix-%%c
set LINUXCONVERT=--convert-platform linux --convert-predefines ..\..\tools\ports\linux-predefines.txt --convert-game-defines
set FREEBSDCONVERT=--convert-platform freebsd --convert-predefines ..\..\tools\ports\freebsd-predefines.txt --convert-game-defines
call :whole kpp\whole-linux-debug WHOLEPOSIX "%LINUXCONVERT%" || goto :failed
call :whole kpp\whole-freebsd-debug WHOLEPOSIX "%FREEBSDCONVERT%" || goto :failed
call :whole kpp\whole-linux-release WHOLEPOSIX "%LINUXCONVERT% --convert-release" || goto :failed
call :whole kpp\whole-freebsd-release WHOLEPOSIX "%FREEBSDCONVERT% --convert-release" || goto :failed
call :whole kpp\whole-linux-final WHOLEPOSIX "%LINUXCONVERT% --convert-final" || goto :failed
call :whole kpp\whole-freebsd-final WHOLEPOSIX "%FREEBSDCONVERT% --convert-final" || goto :failed
set STEP=the platforms made one
for %%c in (debug release final) do %KPP% --convert-merge-platform kpp\whole-linux-%%c kpp\whole-freebsd-%%c kpp\whole-posix-%%c Linux FreeBSD > kpp\whole-posix-%%c.log 2>&1 || (type kpp\whole-posix-%%c.log& goto :failed)
for %%c in (debug release final) do %KPP% --convert-merge-platform kpp\whole-%%c kpp\whole-posix-%%c kpp\whole-both-%%c Windows Linux,FreeBSD > kpp\whole-both-%%c.log 2>&1 || (type kpp\whole-both-%%c.log& goto :failed)
set WHOLEIN=kpp\whole-both
:wholemerge
%KPP% --convert-merge %WHOLEIN%-debug %WHOLEIN%-release %WHOLE% overrides\configuration-choices.txt %WHOLEIN%-final || goto :failed
rem Factorio's own test runner and UnitTest++'s framework, which kpp's runner replaced: converted for
rem the tests' macros their headers define, then left out (overrides\left-out-files.txt).
set STEP=the left-out files
for /f "eol=# tokens=*" %%f in (overrides\left-out-files.txt) do if exist "%WHOLE%\%%f" (del /q "%WHOLE%\%%~f") else (echo convert: overrides\left-out-files.txt names %%f, which the conversion did not write& goto :failed)
type %WHOLE%\CONVERSION.md | findstr /B "Files"
rem (No tools\factorio.natvis: what the debugger shows is each type's debugValue and flags declarations,
rem design.md 26 and 27, the game's own since its natvis's last rule moved, thread F, 2026-11-13.)
set STEP=the shims for the checkout
rem The shims, for the build of the checkout (its build.kpp): the sources native\build.cmd compiles,
rem with the headers they include from Factorio's src\ (which the checkout has as kpp only) and the
rem manifest and icons factorio.rc names, at paths relative to libraries\kpp-native.
set NATIVE=%WHOLE%\libraries\kpp-native
if exist "%NATIVE%" rd /s /q "%NATIVE%"
mkdir "%NATIVE%\include\LED\Logitech\Includes"
for %%f in (native\*.c native\*.cpp) do copy /y %%f "%NATIVE%" >nul
xcopy /s /y /q /i native\include "%NATIVE%\include" >nul
copy /y %FACTORIO%\src\LED\Logitech\Includes\LogitechLEDLib.h "%NATIVE%\include\LED\Logitech\Includes" >nul || goto :failed
copy /y %FACTORIO%\fastbuild\win\Factorio.manifest "%NATIVE%" >nul || goto :failed
rem (and its icons beside it: a thread's copy has no data\, setup-checkout.cmd)
rem (from git, which a checkout without data\ has too)
for %%i in (factorio.ico factorio-icon.png) do git -C %FACTORIO% show HEAD:data/core/graphics/%%i > "%NATIVE%\%%i" || goto :failed
powershell -NoProfile -Command "(Get-Content -Raw native\factorio.rc).Replace('\"build/', '\"') | Set-Content -NoNewline -Encoding ascii '%NATIVE%\factorio.rc'" || goto :failed
powershell -NoProfile -ExecutionPolicy Bypass -File tests\native-rc.ps1 -Native "%NATIVE%" || goto :failed
set STEP=the conversion into kpp\
set CINC=--cinclude %FACTORIO%\libraries\SDL3\include --cinclude %FACTORIO%\libraries\SDL_Mixer\include --cinclude %FACTORIO%\libraries\Lua --cinclude %FACTORIO%\libraries --cinclude %FACTORIO%\libraries\curl\include --cinclude %FACTORIO%\libraries\glad\include --cinclude %FACTORIO%\libraries\trio --cinclude native\include
rem Fresh every run: a file an older conversion wrote and this one does not (a header no file includes
rem any more) would still be compiled.
for %%d in (CommonUtil Agui cxxopts StackWalker Lua crc32fast src) do if exist kpp\%%d rd /s /q kpp\%%d
for %%c in (debug release final) do if exist kpp\conv-%%c rd /s /q kpp\conv-%%c
%KPP% --no-std --quiet --convert-marks --convert kpp\conv-debug %EXT% --overrides overrides %CLIBUSE% %FACTORIO%\libraries\CommonUtil %FACTORIO%\libraries\Agui %FACTORIO%\libraries\cxxopts %FACTORIO%\libraries\StackWalker %LUA% %FACTORIO%\libraries\crc32fast %SRC% || goto :failed
%KPP% --no-std --quiet --convert-marks --convert-release --convert kpp\conv-release %EXT% --overrides overrides %CLIBUSE% %FACTORIO%\libraries\CommonUtil %FACTORIO%\libraries\Agui %FACTORIO%\libraries\cxxopts %FACTORIO%\libraries\StackWalker %LUA% %FACTORIO%\libraries\crc32fast %SRC% || goto :failed
%KPP% --no-std --quiet --convert-marks --convert-final --convert kpp\conv-final %EXT% --overrides overrides %CLIBUSE% %FACTORIO%\libraries\CommonUtil %FACTORIO%\libraries\Agui %FACTORIO%\libraries\cxxopts %FACTORIO%\libraries\StackWalker %LUA% %FACTORIO%\libraries\crc32fast %SRC% || goto :failed
%KPP% --convert-merge kpp\conv-debug kpp\conv-release kpp overrides\configuration-choices.txt kpp\conv-final || goto :failed
type kpp\CONVERSION.md | findstr /B "Files -"
set CINC=%CINC% %CLIBINC%
rem (and their own headers: the configured imports, minizip's)
for %%l in (%CLIBRARIES%) do call set CINC=%%CINC%% --cinclude kpp\%%l
rem Remove stale top-level directories left by older conversions (the converter now writes src\
rem files under kpp\src\; a stale kpp\Map\ would shadow the correctly renamed kpp\src\Map\).
rem Keep CommonUtil, Agui, Util (from the libraries and the smoke tests) and src itself.
if exist kpp\src for /d %%d in (kpp\src\*) do if exist "kpp\%%~nxd" if /i not "%%~nxd"=="src" if /i not "%%~nxd"=="CommonUtil" if /i not "%%~nxd"=="Agui" if /i not "%%~nxd"=="Util" rd /s /q "kpp\%%~nxd"
rem Remove stale top-level .kpp files that are also in kpp\src\ (from older flat conversions);
rem the full-src build (kpp ... kpp) would see both copies and hit duplicate definitions.
rem Exempt files the smoke tests reference explicitly at kpp\*.kpp (they are not in kpp\src\
rem when they originated from the libraries or stubs).
if exist kpp\src for %%f in (kpp\src\*.kpp) do if exist "kpp\%%~nxf" del /q "kpp\%%~nxf"
rem Mirror kpp\src\Util\ to kpp\Util\ so the smoke tests find their files (the converter writes
rem src files under kpp\src\ but the smoke tests reference kpp\Util\). Fresh every run: a copy
rem kept from an older conversion would test stale code.
if exist kpp\Util rd /s /q kpp\Util
if exist kpp\src\Util xcopy /s /y /q /i kpp\src\Util kpp\Util >nul
rem Copy stubs for types that are outside the converted subset but needed for codegen.
if exist stubs\kpp xcopy /s /y /q stubs\kpp kpp\ >nul
rem Explicit by default (design.md "Explicit by default", kovarex 2026-11-07): an unmarked constructor or
rem conversion operator is explicit, and a function argument's braces name their type. The converter drops
rem C++'s `explicit` and marks what converts; the types of braced arguments, which it cannot spell in kpp
rem reading C++, kpp's error names: "write `Vector{x, y}`, not `{x, y}`". apply-fixes.py writes them, in
rem kpp\ and in the checkout, from each configuration's check: Windows' debug, release and final, the
rem checkout's with its tests, Linux's and Linux's final (CrashHandler's upload of the log is final's alone); a build through codegen where templates' instances are walked. Twice:
rem a fix can show the next. Explicit by default is kpp's default (D's 13d36a85), and so is no implicit
rem fallthrough, for which the converter drops the `break;` that ends a case (design.md "No implicit fallthrough").
rem The packages' builds besides the game's own (design.md 12, "Build variants as config
rem constants"): each pass below checks the checkout in them too, so that a fix in code only a variant
rem compiles (its `if constexpr` branch, its `when` declaration) is made as in the rest. Steam's builds
rem report errors where the converted code calls Steam's C++ API, which the kpp branch's port replaces;
rem the passes take the warnings of the code around them all the same.
set VARIANTCONFIGS="--config spaceAge=false" "--config demo=true --config spaceAge=false" "--config headless=true" "--config steam=true" "--config steam=true --config demo=true --config spaceAge=false"
set STEP=the explicit-by-default pass
set EBD=--std ..\..\stdlib %CINC% --this-pointer --diagnostic-columns --errors 0 --unresolved 0
set L=%WHOLE%\libraries
set GAMESYSROOT=..\..\compiler\build\sysroots\linux-x86_64-factorio
for %%r in (1 2) do (
  %KPP% %EBD% --emit-llvm kpp\ebd.ll kpp\CommonUtil kpp\Agui kpp\cxxopts kpp\StackWalker kpp\Lua kpp\crc32fast %CLIBKPP% kpp\src > nul 2> kpp\ebd-%%r-debug.txt
  %KPP% %EBD% --check --release kpp\CommonUtil kpp\Agui kpp\cxxopts kpp\StackWalker kpp\Lua kpp\crc32fast %CLIBKPP% kpp\src > nul 2> kpp\ebd-%%r-release.txt
  %KPP% %EBD% --check --release --config finalRelease=true kpp\CommonUtil kpp\Agui kpp\cxxopts kpp\StackWalker kpp\Lua kpp\crc32fast %CLIBKPP% kpp\src > nul 2> kpp\ebd-%%r-final.txt
  %KPP% %EBD% --emit-llvm kpp\ebd-whole.ll --ext .kpp --tests %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\StackWalker %L%\Lua %L%\crc32fast %CLIBWHOLE% %L%\UnitTest++ %WHOLE%\src %WHOLE%\tests > nul 2> kpp\ebd-%%r-whole.txt
  %KPP% %EBD% --check --ext .kpp --release %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\StackWalker %L%\Lua %L%\crc32fast %CLIBWHOLE% %WHOLE%\src > nul 2> kpp\ebd-%%r-whole-release.txt
  %KPP% %EBD% --check --ext .kpp --release --config finalRelease=true %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\StackWalker %L%\Lua %L%\crc32fast %CLIBWHOLE% %WHOLE%\src > nul 2> kpp\ebd-%%r-whole-final.txt
  type nul > kpp\ebd-%%r-variants.txt
  for %%v in (%VARIANTCONFIGS%) do %KPP% %EBD% --check --ext .kpp --release %%~v %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\StackWalker %L%\Lua %L%\crc32fast %CLIBWHOLE% %WHOLE%\src > nul 2>> kpp\ebd-%%r-variants.txt
  type nul > kpp\ebd-%%r-linux.txt
  if not "%CONVERT_LINUX%"=="0" if exist %GAMESYSROOT%\kpp-sysroot.txt %KPP% %EBD% --cinclude %FACTORIO%\libraries\libbacktrace --target linux --sysroot %GAMESYSROOT% --emit-llvm kpp\ebd-linux.ll --ext .kpp --tests %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\Lua %L%\crc32fast %CLIBWHOLE% %L%\UnitTest++ %WHOLE%\src %WHOLE%\tests > nul 2> kpp\ebd-%%r-linux.txt
  type nul > kpp\ebd-%%r-linux-final.txt
  if not "%CONVERT_LINUX%"=="0" if exist %GAMESYSROOT%\kpp-sysroot.txt %KPP% %EBD% --cinclude %FACTORIO%\libraries\libbacktrace --target linux --sysroot %GAMESYSROOT% --check --release --config finalRelease=true --ext .kpp %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\Lua %L%\crc32fast %CLIBWHOLE% %WHOLE%\src > nul 2> kpp\ebd-%%r-linux-final.txt
  python -I apply-fixes.py kpp\ebd-%%r-debug.txt kpp\ebd-%%r-release.txt kpp\ebd-%%r-final.txt kpp\ebd-%%r-whole.txt kpp\ebd-%%r-whole-release.txt kpp\ebd-%%r-whole-final.txt kpp\ebd-%%r-linux.txt kpp\ebd-%%r-linux-final.txt kpp\ebd-%%r-variants.txt || goto :failed
)
for %%f in (kpp\ebd.ll kpp\ebd-whole.ll kpp\ebd-linux.ll) do if exist %%f del %%f
rem (kpp\Util is a copy of kpp\src\Util, made before the fixes: again)
if exist kpp\Util rd /s /q kpp\Util
if exist kpp\src\Util xcopy /s /y /q /i kpp\src\Util kpp\Util >nul
rem The nullptr pass (kovarex, 2026-11-04): each literal 0 that converts to a pointer or member pointer,
rem as kpp's --zero-null-warnings finds it with kpp's own types, written nullptr (tools\ports\fix-null.py), in kpp\
rem and in the checkout (a build through codegen, where `return 0;` is reported too). The headline and the
rem tests' count below take the warning too: one left is a line.
set STEP=the nullptr pass
%KPP% --std ..\..\stdlib %CINC% --this-pointer --zero-null-warnings --diagnostic-columns --emit-llvm kpp\zero-null.ll kpp\CommonUtil kpp\Agui kpp\cxxopts kpp\StackWalker kpp\Lua kpp\crc32fast %CLIBKPP% kpp\src 2> kpp\zero-null.txt
python -I ..\..\tools\ports\fix-null.py kpp\zero-null.txt kpp || goto :failed
set L=%WHOLE%\libraries
%KPP% --std ..\..\stdlib %CINC% --ext .kpp --tests --this-pointer --zero-null-warnings --diagnostic-columns --emit-llvm kpp\zero-null-whole.ll %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\StackWalker %L%\Lua %L%\crc32fast %CLIBWHOLE% %L%\UnitTest++ %WHOLE%\src %WHOLE%\tests 2> kpp\zero-null-whole.txt
python -I ..\..\tools\ports\fix-null.py kpp\zero-null-whole.txt "%WHOLE%" || goto :failed
type nul > kpp\zero-null-variants.txt
for %%v in (%VARIANTCONFIGS%) do %KPP% --std ..\..\stdlib %CINC% --ext .kpp --this-pointer --zero-null-warnings --diagnostic-columns --check %%~v %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\StackWalker %L%\Lua %L%\crc32fast %CLIBWHOLE% %WHOLE%\src > nul 2>> kpp\zero-null-variants.txt
python -I ..\..\tools\ports\fix-null.py kpp\zero-null-variants.txt "%WHOLE%" || goto :failed
rem And the Linux branches: Linux's build of the merged checkout (until it compiles, its other errors
rem are B's list; the warnings of the code it reaches are written all the same).
rem With the game's Linux sysroot (the -dev packages of linux-packages.txt: libudev, EGL, X11, dbus...),
rem made once by tools\sysroot\linux.ps1, and the Linux build's own include (libbacktrace).
set GAMESYSROOT=..\..\compiler\build\sysroots\linux-x86_64-factorio
if not "%CONVERT_LINUX%"=="0" if not exist %GAMESYSROOT%\kpp-sysroot.txt powershell -NoProfile -ExecutionPolicy Bypass -File ..\..\tools\sysroot\linux.ps1 -ExtraPackages linux-packages.txt -Out %GAMESYSROOT% > kpp\sysroot.log 2>&1 || (type kpp\sysroot.log& goto :failed)
if not "%CONVERT_LINUX%"=="0" (
  %KPP% --std ..\..\stdlib %CINC% --cinclude %FACTORIO%\libraries\libbacktrace --target linux --sysroot %GAMESYSROOT% --ext .kpp --tests --this-pointer --zero-null-warnings --diagnostic-columns --emit-llvm kpp\zero-null-linux.ll %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\Lua %L%\crc32fast %CLIBWHOLE% %L%\UnitTest++ %WHOLE%\src %WHOLE%\tests 2> kpp\zero-null-linux.txt
  python -I ..\..\tools\ports\fix-null.py kpp\zero-null-linux.txt "%WHOLE%" || goto :failed
)
rem `this` is a reference (design.md 23d): required this.'s fixes (--this-warnings, in each configuration, applied
rem once: a member with a global of its spelling is only a warning here, and would be the global silently under
rem --this-reference), then kpp --convert-this-reference writes every other `this` in kpp\ and the checkout, and
rem the builds below take --this-reference.
set STEP=the this pass
set THISW=--std ..\..\stdlib %CINC% --this-pointer --this-warnings --diagnostic-columns --errors 0 --unresolved 0
%KPP% %THISW% --emit-llvm kpp\this.ll kpp\CommonUtil kpp\Agui kpp\cxxopts kpp\StackWalker kpp\Lua kpp\crc32fast %CLIBKPP% kpp\src > nul 2> kpp\this-debug.txt
%KPP% %THISW% --check --release kpp\CommonUtil kpp\Agui kpp\cxxopts kpp\StackWalker kpp\Lua kpp\crc32fast %CLIBKPP% kpp\src > nul 2> kpp\this-release.txt
%KPP% %THISW% --check --release --config finalRelease=true kpp\CommonUtil kpp\Agui kpp\cxxopts kpp\StackWalker kpp\Lua kpp\crc32fast %CLIBKPP% kpp\src > nul 2> kpp\this-final.txt
%KPP% %THISW% --emit-llvm kpp\this.ll --ext .kpp --tests %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\StackWalker %L%\Lua %L%\crc32fast %CLIBWHOLE% %L%\UnitTest++ %WHOLE%\src %WHOLE%\tests > nul 2> kpp\this-whole.txt
%KPP% %THISW% --check --ext .kpp --release %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\StackWalker %L%\Lua %L%\crc32fast %CLIBWHOLE% %WHOLE%\src > nul 2> kpp\this-whole-release.txt
%KPP% %THISW% --check --ext .kpp --release --config finalRelease=true %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\StackWalker %L%\Lua %L%\crc32fast %CLIBWHOLE% %WHOLE%\src > nul 2> kpp\this-whole-final.txt
type nul > kpp\this-variants.txt
for %%v in (%VARIANTCONFIGS%) do %KPP% %THISW% --check --ext .kpp --release %%~v %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\StackWalker %L%\Lua %L%\crc32fast %CLIBWHOLE% %WHOLE%\src > nul 2>> kpp\this-variants.txt
set THISFILES=kpp\this-debug.txt kpp\this-release.txt kpp\this-final.txt kpp\this-whole.txt kpp\this-whole-release.txt kpp\this-whole-final.txt kpp\this-variants.txt
if not "%CONVERT_LINUX%"=="0" %KPP% %THISW% --cinclude %FACTORIO%\libraries\libbacktrace --target linux --sysroot %GAMESYSROOT% --emit-llvm kpp\this.ll --ext .kpp --tests %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\Lua %L%\crc32fast %CLIBWHOLE% %L%\UnitTest++ %WHOLE%\src %WHOLE%\tests > nul 2> kpp\this-linux.txt
if not "%CONVERT_LINUX%"=="0" %KPP% %THISW% --cinclude %FACTORIO%\libraries\libbacktrace --target linux --sysroot %GAMESYSROOT% --check --release --config finalRelease=true --ext .kpp %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\Lua %L%\crc32fast %CLIBWHOLE% %WHOLE%\src > nul 2> kpp\this-linux-final.txt
if not "%CONVERT_LINUX%"=="0" %KPP% %THISW% --cinclude %FACTORIO%\libraries\libbacktrace --target freebsd --sysroot ..\..\compiler\build\sysroots\freebsd-x86_64 --emit-llvm kpp\this.ll --ext .kpp --tests %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\Lua %L%\crc32fast %CLIBWHOLE% %L%\UnitTest++ %WHOLE%\src %WHOLE%\tests > nul 2> kpp\this-freebsd.txt
if not "%CONVERT_LINUX%"=="0" set THISFILES=%THISFILES% kpp\this-linux.txt kpp\this-linux-final.txt kpp\this-freebsd.txt
if exist kpp\this.ll del kpp\this.ll
python -I apply-fixes.py --this %THISFILES% || goto :failed
%KPP% --convert-this-reference kpp\CommonUtil kpp\Agui kpp\cxxopts kpp\StackWalker kpp\Lua kpp\crc32fast kpp\src || goto :failed
rem (kpp\Util is a copy of kpp\src\Util, made before the fixes: again)
if exist kpp\Util rd /s /q kpp\Util
if exist kpp\src\Util xcopy /s /y /q /i kpp\src\Util kpp\Util >nul
%KPP% --convert-this-reference %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\StackWalker %L%\Lua %L%\crc32fast %L%\UnitTest++ %WHOLE%\src %WHOLE%\tests || goto :failed
set CINC=%CINC% --this-reference
rem Unused names are errors (kovarex, 2026-11-11; design.md 7, item 8): a local, a parameter nothing uses gets
rem [[maybe_unused]] where kpp's --unused-checks finds it, in kpp\ and in the checkout, in each configuration and
rem platform the this pass builds (..\..\tools\unused\fix.py; it fails on a place it cannot mark; a private field
rem gets [[maybe_unused]] too, a lambda's capture nothing uses `(void)x;` in its body). None is in Factorio's own
rem code: they are the C libraries'
rem (minizip, trio, StackWalker, Lua) and what the conversion leaves (testAssertFailed's column, a lambda only
rem an __except used, macros folded into literals, a [[maybe_unused]] lost when a definition is merged).
set STEP=the unused pass
set UNUSED=--std ..\..\stdlib %CINC% --unused-checks --diagnostic-columns --errors 0 --unresolved 0 --check
%KPP% %UNUSED% kpp\CommonUtil kpp\Agui kpp\cxxopts kpp\StackWalker kpp\Lua kpp\crc32fast %CLIBKPP% kpp\src > nul 2> kpp\unused-debug.txt
%KPP% %UNUSED% --release kpp\CommonUtil kpp\Agui kpp\cxxopts kpp\StackWalker kpp\Lua kpp\crc32fast %CLIBKPP% kpp\src > nul 2> kpp\unused-release.txt
%KPP% %UNUSED% --release --config finalRelease=true kpp\CommonUtil kpp\Agui kpp\cxxopts kpp\StackWalker kpp\Lua kpp\crc32fast %CLIBKPP% kpp\src > nul 2> kpp\unused-final.txt
python -I ..\..\tools\unused\fix.py kpp kpp\unused-debug.txt kpp\unused-release.txt kpp\unused-final.txt || goto :failed
rem (kpp\Util is a copy of kpp\src\Util, made before the fixes: again)
if exist kpp\Util rd /s /q kpp\Util
if exist kpp\src\Util xcopy /s /y /q /i kpp\src\Util kpp\Util >nul
%KPP% %UNUSED% --ext .kpp --tests %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\StackWalker %L%\Lua %L%\crc32fast %CLIBWHOLE% %L%\UnitTest++ %WHOLE%\src %WHOLE%\tests > nul 2> kpp\unused-whole.txt
%KPP% %UNUSED% --ext .kpp --release %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\StackWalker %L%\Lua %L%\crc32fast %CLIBWHOLE% %WHOLE%\src > nul 2> kpp\unused-whole-release.txt
%KPP% %UNUSED% --ext .kpp --release --config finalRelease=true %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\StackWalker %L%\Lua %L%\crc32fast %CLIBWHOLE% %WHOLE%\src > nul 2> kpp\unused-whole-final.txt
set UNUSEDFILES=kpp\unused-whole.txt kpp\unused-whole-release.txt kpp\unused-whole-final.txt
if not "%CONVERT_LINUX%"=="0" %KPP% %UNUSED% --cinclude %FACTORIO%\libraries\libbacktrace --target linux --sysroot %GAMESYSROOT% --ext .kpp --tests %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\Lua %L%\crc32fast %CLIBWHOLE% %L%\UnitTest++ %WHOLE%\src %WHOLE%\tests > nul 2> kpp\unused-linux.txt
if not "%CONVERT_LINUX%"=="0" %KPP% %UNUSED% --cinclude %FACTORIO%\libraries\libbacktrace --target linux --sysroot %GAMESYSROOT% --release --config finalRelease=true --ext .kpp %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\Lua %L%\crc32fast %CLIBWHOLE% %WHOLE%\src > nul 2> kpp\unused-linux-final.txt
if not "%CONVERT_LINUX%"=="0" %KPP% %UNUSED% --cinclude %FACTORIO%\libraries\libbacktrace --target freebsd --sysroot ..\..\compiler\build\sysroots\freebsd-x86_64 --ext .kpp --tests %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\Lua %L%\crc32fast %CLIBWHOLE% %L%\UnitTest++ %WHOLE%\src %WHOLE%\tests > nul 2> kpp\unused-freebsd.txt
if not "%CONVERT_LINUX%"=="0" set UNUSEDFILES=%UNUSEDFILES% kpp\unused-linux.txt kpp\unused-linux-final.txt kpp\unused-freebsd.txt
python -I ..\..\tools\unused\fix.py "%WHOLE%" %UNUSEDFILES% || goto :failed
rem The headline number:
rem stderr lines of the full build of exactly CommonUtil, Agui, cxxopts, StackWalker, Lua, crc32fast, the C
rem libraries and src, not the kpp\Util copy.
echo == full-src codegen errors: kpp\CommonUtil kpp\Agui kpp\cxxopts kpp\StackWalker kpp\Lua kpp\crc32fast%CLIBKPP% kpp\src (all errors in kpp\full-errors.txt)
%KPP% --std ..\..\stdlib %CINC% --errors 0 --unresolved 0 --zero-null-warnings --emit-llvm kpp\full.ll kpp\CommonUtil kpp\Agui kpp\cxxopts kpp\StackWalker kpp\Lua kpp\crc32fast %CLIBKPP% kpp\src 2> kpp\full-errors.txt
set FULLRC=%errorlevel%
rem System32's find: a Unix find earlier on the PATH (Git's) would walk the disk instead.
%SystemRoot%\System32\find.exe /c /v "" kpp\full-errors.txt
for /f %%n in ('type kpp\full-errors.txt ^| %SystemRoot%\System32\find.exe /c /v ""') do set HEADLINE=%%n
if not "%FULLRC%"=="0" if not "%FULLRC%"=="1" echo NOT A VALID COUNT: kpp crashed (exit %FULLRC%)& set HEADLINE=not valid ^(kpp exit %FULLRC%^)
findstr /c:"importing C headers failed" kpp\full-errors.txt >nul && (echo NOT A VALID COUNT: importing the C headers failed, see kpp\full-errors.txt& set HEADLINE=not valid, importing the C headers failed)
rem The same build in release and in final, which the headline's debug build does not see: 2026-11-06, a
rem class with a debug-only operator= met Vector's assignments, the game built in neither, and every gate
rem passed. --check reports every error a build reports and writes nothing, about 20 s each. Gates as
rem the headline is (0): every stderr line.
echo == release and final checks: the headline's build with --check (errors in kpp\release-errors.txt, kpp\final-errors.txt)
%KPP% --std ..\..\stdlib %CINC% --errors 0 --unresolved 0 --zero-null-warnings --check --release kpp\CommonUtil kpp\Agui kpp\cxxopts kpp\StackWalker kpp\Lua kpp\crc32fast %CLIBKPP% kpp\src > kpp\release-check.txt 2> kpp\release-errors.txt
set RELEASERC=%errorlevel%
%KPP% --std ..\..\stdlib %CINC% --errors 0 --unresolved 0 --zero-null-warnings --check --release --config finalRelease=true kpp\CommonUtil kpp\Agui kpp\cxxopts kpp\StackWalker kpp\Lua kpp\crc32fast %CLIBKPP% kpp\src > kpp\final-check.txt 2> kpp\final-errors.txt
set FINALRC=%errorlevel%
for /f %%n in ('type kpp\release-errors.txt ^| %SystemRoot%\System32\find.exe /c /v ""') do set RELEASEERRORS=%%n
for /f %%n in ('type kpp\final-errors.txt ^| %SystemRoot%\System32\find.exe /c /v ""') do set FINALERRORS=%%n
if not "%RELEASERC%"=="0" if "%RELEASEERRORS%"=="0" set RELEASEERRORS=not valid ^(kpp exit %RELEASERC%^)
if not "%FINALRC%"=="0" if "%FINALERRORS%"=="0" set FINALERRORS=not valid ^(kpp exit %FINALRC%^)
echo release errors %RELEASEERRORS%, final errors %FINALERRORS%
rem The tests' count, a gate as the headline is (0): the same errors in the whole conversion
rem (%WHOLE%) with UnitTest++ and the tests, which the headline leaves out. Each is a function that
rem tests.cmd's --stub-missing build makes a stub of, so a test would not run what C++ runs.
echo == tests codegen errors: %WHOLE% with UnitTest++ and tests (all errors in kpp\tests-errors.txt)
set L=%WHOLE%\libraries
%KPP% --std ..\..\stdlib %CINC% --tests --ext .kpp --errors 0 --unresolved 0 --zero-null-warnings --emit-llvm kpp\tests-full.ll %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\StackWalker %L%\Lua %L%\crc32fast %CLIBWHOLE% %L%\UnitTest++ %WHOLE%\src %WHOLE%\tests 2> kpp\tests-errors.txt
set TESTSRC=%errorlevel%
%SystemRoot%\System32\find.exe /c /v "" kpp\tests-errors.txt
for /f %%n in ('type kpp\tests-errors.txt ^| %SystemRoot%\System32\find.exe /c /v ""') do set TESTSERRORS=%%n
if not "%TESTSRC%"=="0" if not "%TESTSRC%"=="1" echo NOT A VALID COUNT: kpp crashed (exit %TESTSRC%)& set TESTSERRORS=not valid ^(kpp exit %TESTSRC%^)
rem The game itself (Main.kpp too, which the tests leave out) in the packages' builds that need no
rem library of their own (design.md 12, "Build variants as config constants"): the game, the
rem base game, the demo and the headless server, each --check'd, a gate as the headline is (0). Steam's
rem builds also need its API (kpp_steam.h, the game's port of SteamContext), which the kpp branch has.
echo == variants: %WHOLE%'s game checked in the game's, the base game's, the demo's and the headless server's builds (errors in kpp\variant-errors.txt)
if exist kpp\variant-errors.txt del kpp\variant-errors.txt
for %%v in ("" "--config spaceAge=false" "--config demo=true --config spaceAge=false" "--config headless=true") do (
  %KPP% --std ..\..\stdlib %CINC% --ext .kpp --errors 0 --unresolved 0 --zero-null-warnings --check %%~v %L%\CommonUtil %L%\Agui %L%\cxxopts %L%\StackWalker %L%\Lua %L%\crc32fast %CLIBWHOLE% %WHOLE%\src >nul 2>> kpp\variant-errors.txt
)
for /f %%n in ('type kpp\variant-errors.txt ^| %SystemRoot%\System32\find.exe /c /v ""') do set VARIANTERRORS=%%n
echo variant errors %VARIANTERRORS%
set "STEP=smoke test"
echo == smoke test: tests\smoke.kpp against the converted CommonUtil (SystemClipboard stubbed: the real one needs SDL)
setlocal EnableDelayedExpansion
rem (CommonUtil's StringUtil prints through trio: the scoped library converted, trio::trio_snprintf, or
rem the C one)
set TRIOLINK=--lib C:\Factorio\vs2022\Releasex64\trio.lib
if exist c-libraries\trio\interface.txt set TRIOLINK=--library-root trio kpp\trio
set FILES=
for %%f in (kpp\CommonUtil\*.kpp) do if not %%~nf==SystemClipboard set FILES=!FILES! %%f
%KPP% --std ..\..\stdlib %CINC% --quiet --exe kpp\smoke.exe !FILES! tests\stubs\SystemClipboard.kpp tests\smoke.kpp %TRIOLINK% || goto :failed
kpp\smoke.exe > kpp\smoke.out.txt
fc /w kpp\smoke.out.txt tests\smoke.expected > nul && (echo smoke test: output as expected& set /a SMOKES+=1) || (echo smoke test: OUTPUT DIFFERS & fc /w kpp\smoke.out.txt tests\smoke.expected & goto :failed)
set "STEP=Agui smoke test"
echo == Agui smoke test: tests\agui_smoke.kpp against the converted Agui (Void backend)
%KPP% --std ..\..\stdlib %CINC% --quiet --exe kpp\agui_smoke.exe !FILES! tests\stubs\SystemClipboard.kpp tests\stubs\AguiGameWidgets.kpp kpp\Agui tests\agui_smoke.kpp %TRIOLINK% || goto :failed
kpp\agui_smoke.exe > kpp\agui_smoke.out.txt
fc /w kpp\agui_smoke.out.txt tests\agui_smoke.expected > nul && (echo agui smoke test: output as expected& set /a SMOKES+=1) || (echo agui smoke test: OUTPUT DIFFERS & fc /w kpp\agui_smoke.out.txt tests\agui_smoke.expected & goto :failed)
set "STEP=Util smoke test"
echo == Util smoke test: tests\util_smoke.kpp against the converted Util subset (containers, sorting, the math expression evaluator; Logging, Util helpers, Math, FloatCast, RuntimeError and prefetch stubbed)
rem (ExtendedBitBuffer and ScopedEntityStorage are the game's: an Entity's and a Surface's, which the subset has not)
set UFILES=
for %%f in (kpp\Util\Container\*.kpp) do if not %%~nf==ExtendedBitBuffer if not %%~nf==ScopedEntityStorage set UFILES=!UFILES! %%f
%KPP% --std ..\..\stdlib %CINC% --quiet --exe kpp\util_smoke.exe !FILES! !UFILES! tests\stubs\SystemClipboard.kpp tests\stubs\Log.kpp tests\stubs\UtilHelpers.kpp tests\stubs\MathStubs.kpp tests\stubs\FloatCast.kpp tests\stubs\UtilTemplateNames.kpp kpp\src\c-imports.kpp kpp\src\Util\ReleaseAssert.kpp kpp\Util\Sort kpp\Util\MathExpressions kpp\Util\BitBuffer.kpp kpp\Util\ToStr.kpp kpp\Util\LogLevel.kpp kpp\src\Typedefs.kpp kpp\src\TypeTraitsExtensions.kpp kpp\src\Graphics\BitmapFormat.kpp kpp\src\Noise\NoiseRegisterIndex.kpp tests\util_smoke.kpp %TRIOLINK% || goto :failed
kpp\util_smoke.exe > kpp\util_smoke.out.txt
fc /w kpp\util_smoke.out.txt tests\util_smoke.expected > nul && (echo util smoke test: output as expected& set /a SMOKES+=1) || (echo util smoke test: OUTPUT DIFFERS & fc /w kpp\util_smoke.out.txt tests\util_smoke.expected & goto :failed)
set "STEP=imgui smoke test"
echo == imgui smoke test: tests\imgui_smoke.kpp through kpp\src\Debug\ImGui.kpp and native\imgui_c.cpp with the game's imgui.lib (the same frames as tests\imgui_smoke.cpp, whose output is the expected one)
call native\build.cmd >nul || goto :failed
%KPP% --std ..\..\stdlib %CINC% --quiet --exe kpp\imgui_smoke.exe kpp\src\Debug\ImGui.kpp tests\imgui_smoke.kpp --lib native\build\factorio-native.lib --lib C:\Factorio\vs2022\Releasex64\imgui.lib --lib -luser32 --lib -limm32 || goto :failed
kpp\imgui_smoke.exe > kpp\imgui_smoke.out.txt
fc /w kpp\imgui_smoke.out.txt tests\imgui_smoke.expected > nul && (echo imgui smoke test: output as expected& set /a SMOKES+=1) || (echo imgui smoke test: OUTPUT DIFFERS & fc /w kpp\imgui_smoke.out.txt tests\imgui_smoke.expected & goto :failed)
set "STEP=glm smoke test"
echo == glm smoke test: tests\glm_smoke.kpp through the glm port in kpp\src\API\glm.kpp (bit for bit what tests\glm_smoke.cpp computes with glm itself)
%KPP% --std ..\..\stdlib %CINC% --quiet --exe kpp\glm_smoke.exe kpp\src\API\glm.kpp tests\glm_smoke.kpp || goto :failed
kpp\glm_smoke.exe > kpp\glm_smoke.out.txt
fc /w kpp\glm_smoke.out.txt tests\glm_smoke.expected > nul && (echo glm smoke test: output as expected& set /a SMOKES+=1) || (echo glm smoke test: OUTPUT DIFFERS & fc /w kpp\glm_smoke.out.txt tests\glm_smoke.expected & goto :failed)
set "STEP=Lua compatibility check"
echo == Lua compatibility check: tests\lua_compat.lua run by the converted Lua (tests\lua_compat.kpp with kpp\Lua) prints what the game's lua.lib prints (tests\lua_compat.expected, from tests\lua_compat.cpp)
%KPP% --std ..\..\stdlib %CINC% --quiet --exe kpp\lua_compat.exe tests\lua_compat.kpp kpp\Lua %TRIOLINK% || goto :failed
kpp\lua_compat.exe tests\lua_compat.lua > kpp\lua_compat.out.txt
fc /w kpp\lua_compat.out.txt tests\lua_compat.expected > nul && (echo Lua compatibility check: output as expected& set /a SMOKES+=1) || (echo Lua compatibility check: OUTPUT DIFFERS & fc /w kpp\lua_compat.out.txt tests\lua_compat.expected & goto :failed)
set "STEP=GDI+ smoke test"
echo == GDI+ smoke test: tests\gdiplus_smoke.kpp through kpp\src\Graphics\GdiplusClasses.kpp and gdiplus.dll (the layouts and results of tests\gdiplus_smoke.cpp, the same against the SDK's gdiplus.h)
%KPP% --std ..\..\stdlib %CINC% --quiet --exe kpp\gdiplus_smoke.exe kpp\src\Graphics\GdiplusClasses.kpp kpp\src\Graphics\DX11\ComInterfaces.kpp tests\gdiplus_smoke.kpp --lib -lgdiplus --lib -lshlwapi || goto :failed
kpp\gdiplus_smoke.exe > kpp\gdiplus_smoke.out.txt
fc /w kpp\gdiplus_smoke.out.txt tests\gdiplus_smoke.expected > nul && (echo GDI+ smoke test: output as expected& set /a SMOKES+=1) || (echo GDI+ smoke test: OUTPUT DIFFERS & fc /w kpp\gdiplus_smoke.out.txt tests\gdiplus_smoke.expected & goto :failed)
set "STEP=regex smoke test"
echo == regex smoke test: tests\regex_smoke.kpp through kpp\src\Util\RegexUtil.kpp and native\re2_c.cpp with the game's re2.lib (RE2's own results: skipped groups, typed targets, Consume, Replace)
%KPP% --std ..\..\stdlib %CINC% --quiet --exe kpp\regex_smoke.exe kpp\src\c-imports.kpp kpp\src\Util\RegexUtil.kpp tests\regex_smoke.kpp --lib native\build\factorio-native.lib --lib C:\Factorio\vs2022\Releasex64\re2.lib || goto :failed
kpp\regex_smoke.exe > kpp\regex_smoke.out.txt
fc /w kpp\regex_smoke.out.txt tests\regex_smoke.expected > nul && (echo regex smoke test: output as expected& set /a SMOKES+=1) || (echo regex smoke test: OUTPUT DIFFERS & fc /w kpp\regex_smoke.out.txt tests\regex_smoke.expected & goto :failed)
set "STEP=size widths"
echo == size widths: tests\convert_sizes\sizes.cpp, converted and run, writes the bytes C++ writes for each std container size a serialiser takes (tests\convert_sizes.expected, from the C++ build of the same file)
if exist kpp\convert_sizes rd /s /q kpp\convert_sizes
%KPP% --no-std --quiet --convert kpp\convert_sizes --ext .cpp tests\convert_sizes || goto :failed
call :ebdfix kpp\convert_sizes || goto :failed
%KPP% --std ..\..\stdlib --this-pointer --quiet --exe kpp\convert_sizes.exe kpp\convert_sizes || goto :failed
kpp\convert_sizes.exe > kpp\convert_sizes.out.txt
fc /w kpp\convert_sizes.out.txt tests\convert_sizes.expected > nul && (echo size widths: output as expected& set /a SMOKES+=1) || (echo size widths: OUTPUT DIFFERS & fc /w kpp\convert_sizes.out.txt tests\convert_sizes.expected & goto :failed)
set "STEP=variants"
echo == variants: tests\convert_variant\variant.cpp, std::variant as the game uses it, converted to a typed union and run, prints what its C++ build prints (tests\convert_variant.expected)
if exist kpp\convert_variant rd /s /q kpp\convert_variant
%KPP% --no-std --quiet --convert kpp\convert_variant --ext .cpp tests\convert_variant || goto :failed
call :ebdfix kpp\convert_variant || goto :failed
%KPP% --std ..\..\stdlib --this-pointer --quiet --exe kpp\convert_variant.exe kpp\convert_variant || goto :failed
kpp\convert_variant.exe > kpp\convert_variant.out.txt
fc /w kpp\convert_variant.out.txt tests\convert_variant.expected > nul && (echo variants: output as expected& set /a SMOKES+=1) || (echo variants: OUTPUT DIFFERS & fc /w kpp\convert_variant.out.txt tests\convert_variant.expected & goto :failed)
set "STEP=printf formats"
echo == printf formats: tests\convert_formats\formats.cpp, Factorio's own 64-bit arguments read as 32 bits and extra arguments, converted and run, prints what its C++ build prints (tests\convert_formats.expected) and passes the format check
if exist kpp\convert_formats rd /s /q kpp\convert_formats
%KPP% --no-std --quiet --convert kpp\convert_formats --ext .cpp tests\convert_formats || goto :failed
call :ebdfix kpp\convert_formats || goto :failed
%KPP% --std ..\..\stdlib --this-pointer --quiet --exe kpp\convert_formats.exe kpp\convert_formats || goto :failed
kpp\convert_formats.exe > kpp\convert_formats.out.txt
rem (and written without the casts and StringView chains a value printing the same needs not: `player`, `small`, `toStr(tick)`, C text `actionName(1)`)
findstr /c:", updateTick, " kpp\convert_formats\convert_formats\formats.kpp | findstr /c:", player, " | findstr /c:", small, " | findstr /c:", toStr(tick), " | findstr /c:", actionName(1), " > nul || (echo printf formats: A VALUE THAT PRINTS THE SAME WRITTEN WITH A CAST & goto :failed)
fc /w kpp\convert_formats.out.txt tests\convert_formats.expected > nul && (echo printf formats: output as expected& set /a SMOKES+=1) || (echo printf formats: OUTPUT DIFFERS & fc /w kpp\convert_formats.out.txt tests\convert_formats.expected & goto :failed)
echo == namespace-scope objects: tests\convert_init\init.cpp, objects initialized by parentheses at namespace and class scope, converted to braces or `= T(args)` (kpp reads `T f(...)` there as a function) and run, prints what its C++ build prints (tests\convert_init.expected)
if exist kpp\convert_init rd /s /q kpp\convert_init
%KPP% --no-std --quiet --convert kpp\convert_init --ext .cpp tests\convert_init || goto :failed
call :ebdfix kpp\convert_init || goto :failed
%KPP% --std ..\..\stdlib --this-pointer --quiet --exe kpp\convert_init.exe kpp\convert_init || goto :failed
kpp\convert_init.exe > kpp\convert_init.out.txt
fc /w kpp\convert_init.out.txt tests\convert_init.expected > nul && (echo namespace-scope objects: output as expected& set /a SMOKES+=1) || (echo namespace-scope objects: OUTPUT DIFFERS & fc /w kpp\convert_init.out.txt tests\convert_init.expected & goto :failed)
set "STEP=asserts"
echo == asserts: tests\convert_asserts\asserts.cpp, the game's release_assert written as kpp's release_assert statement (its file, line and text taken where it stands; the macro's handler called through kpp_assert_failed) and a do/while statement macro without its wrapper, converted and run, prints what its C++ build prints (tests\convert_asserts.expected), and its text has no do/while
if exist kpp\convert_asserts rd /s /q kpp\convert_asserts
%KPP% --no-std --quiet --convert kpp\convert_asserts --ext .cpp tests\convert_asserts || goto :failed
call :ebdfix kpp\convert_asserts || goto :failed
%KPP% --std ..\..\stdlib --this-pointer --quiet --exe kpp\convert_asserts.exe kpp\convert_asserts || goto :failed
kpp\convert_asserts.exe > kpp\convert_asserts.out.txt
findstr /c:"while (false)" kpp\convert_asserts\convert_asserts\asserts.kpp > nul && (echo asserts: A DO/WHILE IS LEFT& goto :failed)
findstr /c:"release_assert(this->value == 3);" kpp\convert_asserts\convert_asserts\asserts.kpp > nul || (echo asserts: RELEASE_ASSERT NOT WRITTEN AS KPP'S& goto :failed)
fc /w kpp\convert_asserts.out.txt tests\convert_asserts.expected > nul && (echo asserts: output as expected& set /a SMOKES+=1) || (echo asserts: OUTPUT DIFFERS & fc /w kpp\convert_asserts.out.txt tests\convert_asserts.expected & goto :failed)
echo == member function bodies: tests\convert_inline, Widget.hpp and Widget.cpp converted into one Widget.kpp whose class holds each body at its declaration (no out-of-class Widget::area; Widget::renamed with its declaration taking the definition's parameter names, Widget::shadowed outside, as a default argument names its parameter's name; Widget::padded, declared over two lines, with its body and comment indented from the declaration's first line, tests\convert_inline.padded.txt), and run, prints what its C++ build prints (tests\convert_inline.expected)
if exist kpp\convert_inline rd /s /q kpp\convert_inline
%KPP% --no-std --quiet --convert kpp\convert_inline --ext .cpp,.hpp tests\convert_inline || goto :failed
call :ebdfix kpp\convert_inline || goto :failed
%KPP% --std ..\..\stdlib --this-pointer --quiet --exe kpp\convert_inline.exe kpp\convert_inline || goto :failed
findstr /s /c:"Widget::area(" kpp\convert_inline\*.kpp > nul && (echo member function bodies: Widget::area is still defined outside its class& goto :failed)
findstr /s /c:"Widget::renamed(" kpp\convert_inline\*.kpp > nul && (echo member function bodies: Widget::renamed, a parameter named otherwise in its declaration, is still defined outside its class& goto :failed)
findstr /s /c:"Widget::shadowed(" kpp\convert_inline\*.kpp > nul || (echo member function bodies: Widget::shadowed moved into its class, where its parameter would hide what its default argument names& goto :failed)
findstr /s /c:"void nothing(i32) {}" kpp\convert_inline\*.kpp > nul || (echo member function bodies: Widget::nothing, an empty body with its parameter unnamed, is not `void nothing^(i32^) {}`& goto :failed)
python -I -c "import sys; sys.exit(0 if open(r'tests\convert_inline.padded.txt', encoding='utf-8').read() in open(r'kpp\convert_inline\convert_inline\Widget.kpp', encoding='utf-8').read() else 1)" || (echo member function bodies: Widget::padded's body and comment are not where tests\convert_inline.padded.txt has them, indented from its declaration's first line& goto :failed)
python -I -c "import sys; sys.exit(0 if open(r'tests\convert_inline.indented.txt', encoding='utf-8').read() in open(r'kpp\convert_inline\convert_inline\Widget.kpp', encoding='utf-8').read() else 1)" || (echo member function bodies: a definition inside an indented namespace keeps that indentation in its class& goto :failed)
findstr /s /c:"template class Plain<" kpp\convert_inline\*.kpp > nul && (echo explicit instantiations: Plain^<int^>, which does nothing in kpp, is still there& goto :failed)
findstr /s /c:"template class Registered<" kpp\convert_inline\*.kpp > nul || (echo explicit instantiations: Registered^<int^>, whose static member runs code at startup, was removed& goto :failed)
kpp\convert_inline.exe > kpp\convert_inline.out.txt
fc /w kpp\convert_inline.out.txt tests\convert_inline.expected > nul && (echo member function bodies: output as expected& set /a SMOKES+=1) || (echo member function bodies: OUTPUT DIFFERS & fc /w kpp\convert_inline.out.txt tests\convert_inline.expected & goto :failed)
echo == switch: tests\convert_switch\switch.cpp, a switch's cases without the break that ends them (no implicit fallthrough: on a line of its own, after a statement, ending a block, before a comment, as a group's only statement; breaks that leave early stay), C++'s running on written fallthrough;, labels side by side one label listing their values, converted and run, prints what its C++ build prints (tests\convert_switch.expected), cases a macro writes too (an X-macro, Lua's vmcase, a switch in a do/while macro), and 4 breaks and 8 fallthrough;s are left in its text
if exist kpp\convert_switch rd /s /q kpp\convert_switch
%KPP% --no-std --quiet --convert kpp\convert_switch --ext .cpp tests\convert_switch || goto :failed
call :ebdfix kpp\convert_switch || goto :failed
%KPP% --std ..\..\stdlib --this-pointer --quiet --exe kpp\convert_switch.exe kpp\convert_switch || goto :failed
python -I -c "import sys; n = sum(l.count('break;') for l in open(r'kpp\convert_switch\convert_switch\switch.kpp', encoding='utf-8') if not l.lstrip().startswith('//')); print('switch:', n, 'breaks left'); sys.exit(0 if n == 4 else 1)" || (echo switch: NOT 4 BREAKS LEFT IN kpp\convert_switch\convert_switch\switch.kpp& goto :failed)
python -I -c "import sys; n = sum(l.count('fallthrough;') for l in open(r'kpp\convert_switch\convert_switch\switch.kpp', encoding='utf-8') if not l.lstrip().startswith('//')); print('switch:', n, 'fallthrough;'); sys.exit(0 if n == 8 else 1)" || (echo switch: NOT 8 FALLTHROUGHS IN kpp\convert_switch\convert_switch\switch.kpp& goto :failed)
kpp\convert_switch.exe > kpp\convert_switch.out.txt
fc /w kpp\convert_switch.out.txt tests\convert_switch.expected > nul && (echo switch: output as expected& set /a SMOKES+=1) || (echo switch: OUTPUT DIFFERS & fc /w kpp\convert_switch.out.txt tests\convert_switch.expected & goto :failed)
echo == not-equal operators: tests\convert_notequal\notequal.cpp, a class's not-equal operator dropped where it is the negation of its == (its negation written, defaulted, free, terms negated, out of its class, a template with a requires-clause), made the == where the class has none, converted and run, prints what its C++ build prints (tests\convert_notequal.expected), and none is left in its text; tests\convert_notequal\kept.cpp, the ones kept for review (another field, virtual, an == written through it): 3 left in its text, and kpp refuses each
if exist kpp\convert_notequal rd /s /q kpp\convert_notequal
%KPP% --no-std --quiet --convert kpp\convert_notequal --ext .cpp tests\convert_notequal || goto :failed
call :ebdfix kpp\convert_notequal || goto :failed
%KPP% --std ..\..\stdlib --this-pointer --quiet --exe kpp\convert_notequal.exe kpp\convert_notequal\convert_notequal\notequal.kpp || goto :failed
python -I -c "import sys; w = 'operator' + chr(33) + '='; n = sum(l.count(w) for l in open(r'kpp\convert_notequal\convert_notequal\notequal.kpp', encoding='utf-8') if not l.lstrip().startswith('//')); print('not-equal operators:', n, 'left'); sys.exit(0 if n == 0 else 1)" || (echo not-equal operators: NOT 0 LEFT IN kpp\convert_notequal\convert_notequal\notequal.kpp& goto :failed)
python -I -c "import sys; w = 'operator' + chr(33) + '='; n = sum(l.count(w) for l in open(r'kpp\convert_notequal\convert_notequal\kept.kpp', encoding='utf-8') if not l.lstrip().startswith('//')); print('not-equal operators:', n, 'kept for review'); sys.exit(0 if n == 3 else 1)" || (echo not-equal operators: NOT 3 KEPT IN kpp\convert_notequal\convert_notequal\kept.kpp& goto :failed)
%KPP% --std ..\..\stdlib --this-pointer --quiet --check kpp\convert_notequal\convert_notequal\kept.kpp > kpp\convert_notequal.kept.txt 2>&1 && (echo not-equal operators: KPP TOOK THE ONES KEPT FOR REVIEW, kpp\convert_notequal.kept.txt& goto :failed)
python -I -c "import sys; w = ': error: operator' + chr(33) + '= returning bool is not declared in kpp'; errors = [l for l in open(r'kpp\convert_notequal.kept.txt', encoding='utf-8') if ': error: ' in l]; print('not-equal operators:', len(errors), 'refused'); sys.exit(0 if len(errors) == 3 and all(w in l for l in errors) else 1)" || (echo not-equal operators: NOT EXACTLY THE 3 REFUSED, kpp\convert_notequal.kept.txt& goto :failed)
kpp\convert_notequal.exe > kpp\convert_notequal.out.txt
fc /w kpp\convert_notequal.out.txt tests\convert_notequal.expected > nul && (echo not-equal operators: output as expected& set /a SMOKES+=1) || (echo not-equal operators: OUTPUT DIFFERS & fc /w kpp\convert_notequal.out.txt tests\convert_notequal.expected & goto :failed)
set "STEP=this check"
echo == this: tests\convert_this\this.cpp, each C++ spelling of the object, converted, written as a reference (kpp --convert-this-reference) and run with --this-reference, prints what its C++ build prints (tests\convert_this.expected)
if exist kpp\convert_this rd /s /q kpp\convert_this
%KPP% --no-std --quiet --convert kpp\convert_this --ext .cpp tests\convert_this || goto :failed
call :ebdfix kpp\convert_this || goto :failed
%KPP% --std ..\..\stdlib --this-pointer --this-warnings --diagnostic-columns --errors 0 --unresolved 0 --emit-llvm kpp\convert_this.ll kpp\convert_this > nul 2> kpp\convert_this.warnings.txt
python -I apply-fixes.py --this kpp\convert_this.warnings.txt > nul || goto :failed
del kpp\convert_this.ll
%KPP% --convert-this-reference kpp\convert_this > nul || goto :failed
%KPP% --std ..\..\stdlib --quiet --this-reference --exe kpp\convert_this.exe kpp\convert_this || goto :failed
kpp\convert_this.exe > kpp\convert_this.out.txt
fc /w kpp\convert_this.out.txt tests\convert_this.expected > nul && (echo this: output as expected& set /a SMOKES+=1) || (echo this: OUTPUT DIFFERS & fc /w kpp\convert_this.out.txt tests\convert_this.expected & goto :failed)
set "STEP=alignment check"
echo == alignment: tests\convert_align\align.cpp converted and written with `this` as a reference: continuation lines keep their alignment, a block's lines their indentation ^(tests\convert_align.expected.kpp^), and it runs
if exist kpp\convert_align rd /s /q kpp\convert_align
%KPP% --no-std --quiet --convert kpp\convert_align --ext .cpp tests\convert_align || goto :failed
%KPP% --convert-this-reference kpp\convert_align > nul || goto :failed
fc /b kpp\convert_align\convert_align\align.kpp tests\convert_align.expected.kpp > nul && (echo alignment: as expected) || (echo alignment: DIFFERS& fc kpp\convert_align\convert_align\align.kpp tests\convert_align.expected.kpp & goto :failed)
%KPP% --std ..\..\stdlib --quiet --this-reference --exe kpp\convert_align.exe kpp\convert_align || goto :failed
kpp\convert_align.exe > nul || goto :failed
set "STEP=slips check"
echo == slips: tests\convert_slips\slips.cpp converted: an if's or else's empty body `;` as `{}`, an assignment as a condition in its own parentheses ^(tests\convert_slips.expected.kpp^); built with --slip-checks, and it runs
if exist kpp\convert_slips rd /s /q kpp\convert_slips
%KPP% --no-std --quiet --convert kpp\convert_slips --ext .cpp tests\convert_slips || goto :failed
fc /b kpp\convert_slips\convert_slips\slips.kpp tests\convert_slips.expected.kpp > nul && (echo slips: as expected) || (echo slips: DIFFERS& fc kpp\convert_slips\convert_slips\slips.kpp tests\convert_slips.expected.kpp & goto :failed)
%KPP% --std ..\..\stdlib --quiet --slip-checks --exe kpp\convert_slips.exe kpp\convert_slips || goto :failed
kpp\convert_slips.exe > nul || goto :failed
set "STEP=long lines check"
echo == long lines: tests\convert_longlines\longlines.cpp converted, written with `this` as a reference and in the conversion's code style ^(--convert-style^): X-macro lists, which a macro's expansion writes on one line, laid out in the code style ^(tests\convert_longlines.expected.kpp^), and it runs ^(tests\convert_longlines.expected^)
if exist kpp\convert_longlines rd /s /q kpp\convert_longlines
%KPP% --no-std --quiet --convert kpp\convert_longlines --ext .cpp tests\convert_longlines || goto :failed
%KPP% --convert-this-reference kpp\convert_longlines > nul || goto :failed
%KPP% --convert-style kpp\convert_longlines > nul || goto :failed
fc /b kpp\convert_longlines\convert_longlines\longlines.kpp tests\convert_longlines.expected.kpp > nul && (echo long lines: as expected) || (echo long lines: DIFFERS& fc kpp\convert_longlines\convert_longlines\longlines.kpp tests\convert_longlines.expected.kpp & goto :failed)
%KPP% --std ..\..\stdlib --quiet --this-reference --exe kpp\convert_longlines.exe kpp\convert_longlines || goto :failed
kpp\convert_longlines.exe > kpp\convert_longlines.out.txt
fc /w kpp\convert_longlines.out.txt tests\convert_longlines.expected > nul && (echo long lines: output as expected) || (echo long lines: OUTPUT DIFFERS & fc /w kpp\convert_longlines.out.txt tests\convert_longlines.expected & goto :failed)
set "STEP=bitfield check"
echo == bitfield: tests\convert_bitfield converted: BITFIELD written with the members its own definition has ^(Factorio 2.1.24's, without the xor and complement operators: tests\convert_bitfield.expected^)
if exist kpp\convert_bitfield rd /s /q kpp\convert_bitfield
%KPP% --no-std --quiet --convert kpp\convert_bitfield --ext .cpp,.hpp tests\convert_bitfield || goto :failed
fc /b kpp\convert_bitfield\convert_bitfield\use.kpp tests\convert_bitfield.expected > nul && (echo bitfield: as expected) || (echo bitfield: DIFFERS& fc kpp\convert_bitfield\convert_bitfield\use.kpp tests\convert_bitfield.expected & goto :failed)
set "STEP=platforms check"
echo == platforms: tests\convert_platform\platform.cpp converted for Windows and for Linux ^(--convert-platform linux, clang's predefines in tools\ports\linux-predefines.txt^) in debug and release, each configuration's two made one by config::platform ^(--convert-merge-platform^), then the configurations by config::debug; built and run for Windows ^(tests\convert_platform.expected^) and for Linux under WSL ^(tests\convert_platform.linux.expected^)
if exist kpp\cplat rd /s /q kpp\cplat
set LINUXCONVERT=--convert-platform linux --convert-predefines ..\..\tools\ports\linux-predefines.txt --convert-game-defines
%KPP% --no-std --quiet --convert-marks --convert kpp\cplat\wd --ext .cpp tests\convert_platform || goto :failed
%KPP% --no-std --quiet --convert-marks --convert-release --convert kpp\cplat\wr --ext .cpp tests\convert_platform || goto :failed
%KPP% --no-std --quiet --convert-marks %LINUXCONVERT% --convert kpp\cplat\ld --ext .cpp tests\convert_platform || goto :failed
%KPP% --no-std --quiet --convert-marks %LINUXCONVERT% --convert-release --convert kpp\cplat\lr --ext .cpp tests\convert_platform || goto :failed
%KPP% --convert-merge-platform kpp\cplat\wd kpp\cplat\ld kpp\cplat\d > nul || goto :failed
%KPP% --convert-merge-platform kpp\cplat\wr kpp\cplat\lr kpp\cplat\r > nul || goto :failed
%KPP% --convert-merge kpp\cplat\d kpp\cplat\r kpp\cplat\out > nul || goto :failed
call :ebdfix kpp\cplat\out || goto :failed
%KPP% --std ..\..\stdlib --this-pointer --quiet --exe kpp\cplat\platform.exe kpp\cplat\out || goto :failed
%KPP% --std ..\..\stdlib --this-pointer --quiet --target linux --sysroot ..\..\compiler\build\sysroots\linux-x86_64 --exe kpp\cplat\platform kpp\cplat\out || goto :failed
kpp\cplat\platform.exe > kpp\cplat\windows.txt
wsl.exe -e kpp/cplat/platform > kpp\cplat\linux.txt 2>&1 || (echo platforms: the Linux build did not run under WSL ^(kpp\cplat\linux.txt^)& goto :failed)
fc /w kpp\cplat\windows.txt tests\convert_platform.expected > nul || (echo platforms: WINDOWS OUTPUT DIFFERS & fc /w kpp\cplat\windows.txt tests\convert_platform.expected & goto :failed)
fc /w kpp\cplat\linux.txt tests\convert_platform.linux.expected > nul && (echo platforms: output as expected on Windows and Linux& set /a SMOKES+=1) || (echo platforms: LINUX OUTPUT DIFFERS & fc /w kpp\cplat\linux.txt tests\convert_platform.linux.expected & goto :failed)
set "STEP=variants check"
echo == variants: tests\convert_variants\variants.cpp converted for each combination of STEAM, DEMO, HEADLESS and SPACE_AGE and made one by config::steam, config::demo, config::headless and config::spaceAge ^(variants.ps1^), built as each package's build ^(build.kpp's --config^) and run ^(tests\convert_variants.expected^)
if exist kpp\cvar rd /s /q kpp\cvar
mkdir kpp\cvar
setlocal
set FACTORIO=tests
set EXT=--ext .cpp
set CLIBUSE=
set WHOLEOUT=kpp\cvar\marked
set WHOLEOPTS=
set WHOLEINPUTS=tests\convert_variants
powershell -NoProfile -ExecutionPolicy Bypass -File variants.ps1 || (endlocal& goto :failed)
endlocal
%KPP% --convert-merge kpp\cvar\marked kpp\cvar\marked kpp\cvar\out > nul || goto :failed
for %%v in ("full:" "alpha:--config spaceAge=false" "demo:--config demo=true --config spaceAge=false" "headless:--config headless=true" "steam:--config steam=true --config spaceAge=false" "steam-expansion:--config steam=true" "steam-demo:--config steam=true --config demo=true --config spaceAge=false") do for /f "tokens=1* delims=:" %%a in (%%v) do (
  %KPP% --std ..\..\stdlib --quiet %%b --exe kpp\cvar\%%a.exe overrides\added\CommonUtil\BuildVariant.kpp kpp\cvar\out || goto :failed
  echo == %%a>> kpp\cvar\out.txt
  kpp\cvar\%%a.exe >> kpp\cvar\out.txt
)
fc /w kpp\cvar\out.txt tests\convert_variants.expected > nul && (echo variants: output as expected in each build& set /a SMOKES+=1) || (echo variants: OUTPUT DIFFERS & fc /w kpp\cvar\out.txt tests\convert_variants.expected & goto :failed)
set "STEP=configurations check"
echo == configurations: the game's DEBUG code is config::debug's (docs/design.md 12): tests\configurations.kpp with the converted BuildConstants prints IsDebug, IsFinalRelease and IsPackagedBuild in debug, release and final, and debug-only.py finds TransportLine's referenceSet and Rcu's writeLockCount only where config::debug is true, in a when (config::debug) declaration or an if constexpr (config::debug), and IsDebug chosen by config::debug (tests\configurations.expected)
%KPP% --std ..\..\stdlib --quiet --exe kpp\configurations-debug.exe kpp\CommonUtil\FinalRelease.kpp kpp\src\BuildConstants.kpp tests\configurations.kpp || goto :failed
%KPP% --std ..\..\stdlib --quiet --release --exe kpp\configurations-release.exe kpp\CommonUtil\FinalRelease.kpp kpp\src\BuildConstants.kpp tests\configurations.kpp || goto :failed
%KPP% --std ..\..\stdlib --quiet --release --config finalRelease=true --exe kpp\configurations-final.exe kpp\CommonUtil\FinalRelease.kpp kpp\src\BuildConstants.kpp tests\configurations.kpp || goto :failed
kpp\configurations-debug.exe > kpp\configurations.out.txt
kpp\configurations-release.exe >> kpp\configurations.out.txt
kpp\configurations-final.exe >> kpp\configurations.out.txt
python -I debug-only.py kpp >> kpp\configurations.out.txt
fc /w kpp\configurations.out.txt tests\configurations.expected > nul && (echo configurations: output as expected& set /a SMOKES+=1) || (echo configurations: OUTPUT DIFFERS & fc /w kpp\configurations.out.txt tests\configurations.expected & goto :failed)
set "STEP=C rules"
echo == C rules: tests\convert_c\rules.c, where C and C++ differ (void* conversions, designated initializers, compound literals, C++ keywords as names...), converted as C and run, prints what its C build prints (tests\convert_c.expected)
rem Pending until the converter's C mode exists:
rem it is reported, not failed, and a pass while pending fails the run, as spec.cmd's pending snippets do.
set CRULES=pending
if exist kpp\convert_c rd /s /q kpp\convert_c
if exist kpp\convert_c.exe del kpp\convert_c.exe
%KPP% --no-std --quiet --convert kpp\convert_c --ext .c tests\convert_c > kpp\convert_c.log 2>&1
%KPP% --std ..\..\stdlib --this-pointer --quiet --exe kpp\convert_c.exe kpp\convert_c >> kpp\convert_c.log 2>&1
set CRULESOK=0
if exist kpp\convert_c.exe (kpp\convert_c.exe > kpp\convert_c.out.txt 2>&1 && fc /w kpp\convert_c.out.txt tests\convert_c.expected > nul && set CRULESOK=1)
if %CRULES%==pending (if %CRULESOK%==1 (echo C rules: FIXED while pending: remove the pending mark& goto :failed) else (echo C rules: pending, kpp\convert_c.log)) else (if %CRULESOK%==1 (echo C rules: output as expected) else (echo C rules: OUTPUT DIFFERS, kpp\convert_c.log& goto :failed))
rem Every file the conversion wrote ends its lines with LF alone, in the checkout and in kpp\ (a file of
rem both is "inconsistent" to Visual Studio): tests\line-endings.ps1.
set STEP=the line ends (a converted file has a CR)
powershell -NoProfile -ExecutionPolicy Bypass -File tests\line-endings.ps1 -Checkout "%WHOLE%" -Also kpp || goto :failed
rem The converted files read as the program's own: no first line naming the sources, no forward
rem declaration of a class the program defines (tests\converted-text.ps1).
set STEP=the converted text (a source line or a needless forward declaration)
powershell -NoProfile -ExecutionPolicy Bypass -File tests\converted-text.ps1 -Checkout "%WHOLE%" || goto :failed
rem The one line that says whether everything passed: the headline, the release and final checks and
rem the tests' count are gates (0).
set SUMMARY=headline %HEADLINE%, release errors %RELEASEERRORS%, final errors %FINALERRORS%, tests errors %TESTSERRORS%, variant errors %VARIANTERRORS%, smoke tests %SMOKES%/20, C rules %CRULES%
if not "%HEADLINE%"=="0" goto :countsfailed
if not "%RELEASEERRORS%"=="0" goto :countsfailed
if not "%FINALERRORS%"=="0" goto :countsfailed
if not "%TESTSERRORS%"=="0" goto :countsfailed
if not "%VARIANTERRORS%"=="0" goto :countsfailed
echo convert: ALL PASSED (%SUMMARY%)
exit /b 0
:countsfailed
echo convert: FAILED: %SUMMARY%
exit /b 1
:ebdfix
rem (explicit by default for a converted program, %1: its braced arguments' fixes, as the game's, twice)
for %%r in (1 2) do (
  %KPP% --std ..\..\stdlib --this-pointer --diagnostic-columns --errors 0 --unresolved 0 --emit-llvm %1.ebd.ll %1 > nul 2> %1.ebd-%%r.txt
  python -I apply-fixes.py %1.ebd-%%r.txt > nul || exit /b 1
)
if exist %1.ebd.ll del %1.ebd.ll
goto :eof
rem One conversion of the whole (%1 the directory written, %2 WHOLEWIN or WHOLEPOSIX: the inputs, %3 the
rem configuration's and the platform's options, quoted), with every variant of the game's build (design.md
rem 12, "Build variants as config constants"): variants.ps1 converts each combination of STEAM,
rem DEMO, HEADLESS and SPACE_AGE and makes them one, each #if group on them chosen by config::steam,
rem config::demo, config::headless or config::spaceAge. CONVERT_VARIANTS=0 converts the game's own build
rem alone (Space Age, no Steam, demo or headless code), as before 2026-11-16.
:whole
setlocal
call set WHOLEINPUTS=%%%~2%%
set WHOLEOPTS=%~3
set WHOLEOUT=%~1
if "%CONVERT_VARIANTS%"=="0" (
  %KPP% --no-std --quiet --convert-marks --convert-native-tests %WHOLEOPTS% --convert %1 --convert-base %FACTORIO% %EXT% --overrides overrides %CLIBUSE% %WHOLEINPUTS% || exit /b 1
  endlocal& exit /b 0
)
powershell -NoProfile -ExecutionPolicy Bypass -File variants.ps1 || exit /b 1
endlocal& exit /b 0
:libraryUses
rem (LIBUSE: the --convert-library options of the scoped libraries C library %1 uses,
rem c-libraries\%1\uses.txt, converted before it: minizip's zlib)
set LIBUSE=
if exist "c-libraries\%1\uses.txt" for /f "usebackq eol=# delims=" %%u in ("c-libraries\%1\uses.txt") do call set LIBUSE=%%LIBUSE%% --convert-library %%u kpp\clib\%%u\libraries\%%u
goto :eof
:nobuildversion
echo convert: %FACTORIO%\src\Info\BuildVersion.hpp is missing: Factorio's build generates it. Run %FACTORIO%\scripts\build\generate_build_version.bat in %FACTORIO% ^(or build Factorio once^), then convert again.
exit /b 2
:nocheckout
echo convert: name the factorio-in-kpp checkout to write: convert.cmd DIR, or set FACTORIO_IN_KPP=DIR. Each thread writes its own copy, made once by setup-checkout.cmd; C:\factorio-in-kpp only for a factorio-in-kpp push.
exit /b 2
:clibmergefailed
for %%f in (kpp\clib-b-*.log kpp\clib-*.log) do type %%f
set STEP=the C libraries made one by platform
goto :failed
:clibfailed
echo convert: a C library's conversion failed
:failed
rem (A top-level exit: a failing `call ... || exit /b 1` inside the C libraries' loop would leave the
rem exit code 0 when convert.cmd runs as `cmd /c convert.cmd`.)
echo convert: FAILED: %STEP%
exit /b 1

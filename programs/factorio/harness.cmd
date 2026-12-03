@echo off
rem One heavy job at a time on PRACOVNA: this script runs under tools\heavy\heavy.cmd (it says how).
if defined KPP_HEAVY_HELD goto :heavy_held
call "%~dp0..\..\tools\heavy\heavy.cmd" "%~f0" %*
exit /b %errorlevel%
:heavy_held
rem A library's differential harness (docs/path-to-factorio.md, "Converting the C libraries"): the
rem gate a converted library passes before factorio-in-kpp's build.kpp links it instead of the C one.
rem
rem   harness.cmd NAME [CONVERSION]
rem
rem harness\NAME.cpp (or .c) is a driver that feeds the library inputs and prints what it gets back.
rem It is built twice:
rem - with the C or C++ library as the game links it today: CONVERSION\build\clib\NAME.lib, which
rem   `kpp factorio` builds in the factorio-in-kpp checkout CONVERSION (FACTORIO_IN_KPP unless
rem   given), clang-cl with the library's own flags (so it runs before the library's swap: after it,
rem   build.kpp builds no NAME.lib); a header-only one the game compiles into another (sdf, in
rem   kpp-native's header_only.c) has no .lib of its own: its c-libraries\NAME\implementation.c, that
rem   part of the other, is compiled beside the driver with the flags of the library its clib.txt
rem   names, and that library's .lib is not linked (an implementation.cpp, jc_voronoi's, compiled on
rem   its own with all of them, its C++ standard too);
rem - converted by kpp --convert together with the library's sources (FACTORIO\libraries\NAME, or
rem   the directory c-libraries\NAME\directory.txt names, stb_rect_pack's imgui), and compiled by
rem   kpp. A C library has a directory c-libraries\NAME: it is converted by C's rules
rem   (--c-sources), with c-libraries\NAME as the conversion's overrides (its
rem   expand-macros.txt names the headers whose macros the converted code expands), and its headers
rem   stay C imports, found in the directories c-libraries\NAME\includes.txt names (below
rem   FACTORIO\libraries\NAME). Its inputs.txt names the C interfaces it uses, parsed with it (zlib.h for
rem   minizip), and its links.txt the C libraries both builds link (build\clib\NAME.lib: the C zlib for
rem   minizip, so that the builds differ in minizip alone). The scoped libraries its uses.txt names are
rem   converted on their own first, and the kpp build compiles them in place of their C .lib, which the C
rem   build still links (minizip's zlib; sdl-mixer's vorbis, opus and opusfile). A scoped library's
rem   conversion and an unscoped one's that uses others (sdl-mixer's) go through convert.cmd's nullptr and
rem   unused passes, with the libraries converted for them, as a C++ library's does (:passes): vorbis's
rem   floor0_look takes a parameter it does not read, and opus's celt_encoder.c compares a pointer with 0.
rem A C++ library that the game converts with its own code has a directory cxx-libraries\NAME
rem instead (open-vcdiff, imgui, re2; crc32fast needs none): the driver and the library's sources (the
rem files its sources.txt names, those of FACTORIO\libraries\NAME the game builds, with that directory's
rem headers: open-vcdiff's decoder, re2; without one, the directory: imgui) are converted together by the
rem game's rules, as convert.cmd converts the game: below FACTORIO, with its overrides (source-edits.txt,
rem in-place-includes.txt) and the scoped libraries its uses.txt names, each converted on its own first
rem (from the directory its directory.txt names: imgui's stb_rect_pack.h) and a library of the kpp build
rem (open-vcdiff's zlib, imgui's stb_rect_pack). convert.cmd's nullptr pass writes nullptr for each
rem literal 0 kpp converts to a pointer (tools\ports\fix-null.py: imgui's stb_truetype has some), its unused pass
rem keeps a parameter, local or private field nothing uses with [[maybe_unused]] (..\..\tools\unused\fix.py:
rem re2 has parameters its functions do not read), and the conversion is compiled with --this-pointer,
rem as convert.cmd's passes compile it before its this pass. Its c-sources.txt names C files below
rem FACTORIO\libraries that only the C++ build compiles: what the game's C libraries gave the library,
rem which their kpp gives the kpp build (zlib's adler32.c); its system-libraries.txt the system
rem libraries both builds link, which the C++ library names in its #pragma comment(lib) lines and the
rem conversion drops (imgui's imm32).
rem Both run on the same inputs, the files under CONVERSION that harness\NAME.inputs names (one
rem `dir` pattern per line, such as data\*.ogg), and their outputs must be byte-identical, and so
rem must what they write to stderr (the library's messages: open-vcdiff's).
rem Everything is written to kpp\harness\NAME. Exit 0 only when both match.
setlocal
if "%~1"=="" (echo usage: harness.cmd NAME [CONVERSION]& exit /b 2)
set NAME=%~1
rem (the checkout: the second argument, else FACTORIO_IN_KPP, convert.cmd's)
set CONVERSION=%FACTORIO_IN_KPP%
if not "%~2"=="" set CONVERSION=%~f2
if "%CONVERSION%"=="" (echo harness: name the factorio-in-kpp checkout: harness.cmd NAME DIR, or set FACTORIO_IN_KPP=DIR& exit /b 2)
if not defined FACTORIO set FACTORIO=C:\Factorio
cd /d "%~dp0"
set KPP=..\..\compiler\build\kpp.exe
set CLANGCL=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\Llvm\x64\bin\clang-cl.exe
set DRIVER=harness\%NAME%.cpp
if not exist %DRIVER% set DRIVER=harness\%NAME%.c
if not exist %DRIVER% (echo no harness\%NAME%.cpp or .c& exit /b 2)
rem (build.kpp's name of the library: c-libraries\NAME\clib.txt where it is not NAME, stb_image's stb)
set CLIB=%NAME%
if exist c-libraries\%NAME%\clib.txt for /f "usebackq eol=# delims=" %%n in ("c-libraries\%NAME%\clib.txt") do set CLIB=%%n
set CLIBRARY=%CONVERSION%\build\clib\%CLIB%.lib
if not exist "%CLIBRARY%" (echo %CLIBRARY% is missing: build it with `kpp factorio` in %CONVERSION%& exit /b 2)
rem (a header-only library compiled into another: its implementation.c in place of the other's .lib)
set CIMPL=
set CLIBLINK="%CLIBRARY%"
if exist c-libraries\%NAME%\implementation.c (
  set CIMPL=c-libraries\%NAME%\implementation.c
  set CLIBLINK=
)
if exist c-libraries\%NAME%\implementation.cpp (
  set CIMPL=c-libraries\%NAME%\implementation.cpp
  set CLIBLINK=
)
set OUT=kpp\harness\%NAME%
rem (the directory of its sources below FACTORIO\libraries: NAME, or its directory.txt's where the game's
rem copy is another library's, stb_rect_pack's imgui; a list of sources is converted below its name)
set CDIR=%NAME%
if exist c-libraries\%NAME%\directory.txt for /f "usebackq eol=# delims=" %%d in ("c-libraries\%NAME%\directory.txt") do set CDIR=%%d
set CMODE=
set CINC=
set CLINC=
set CINPUTS=
set CLINKS=
set KLINKS=
if exist c-libraries\%NAME%\links.txt for /f "usebackq eol=# delims=" %%i in ("c-libraries\%NAME%\links.txt") do call set CLINKS=%%CLINKS%% "%CONVERSION%\build\clib\%%i.lib"& call set KLINKS=%%KLINKS%% --lib "%CONVERSION%\build\clib\%%i.lib"
if exist c-libraries\%NAME%\inputs.txt for /f "usebackq eol=# delims=" %%i in ("c-libraries\%NAME%\inputs.txt") do call set CINPUTS=%%CINPUTS%% "%FACTORIO%\libraries\%%i"
if exist c-libraries\%NAME% set CMODE=--c-sources --overrides c-libraries\%NAME%
rem (a C++ library the game converts with its own code: cxx-libraries\NAME, above)
set CXX=
if exist cxx-libraries\%NAME% set CXX=cxx-libraries\%NAME%
rem (the library's sources: its directory, or the files its sources.txt names, stb_image's two headers)
set CSOURCES=%FACTORIO%\libraries\%CDIR%
if exist c-libraries\%NAME%\sources.txt set CSOURCES=
if exist c-libraries\%NAME%\sources.txt for /f "usebackq eol=# delims=" %%i in ("c-libraries\%NAME%\sources.txt") do call set CSOURCES=%%CSOURCES%% "%FACTORIO%\libraries\%CDIR%\%%i"
rem (a C++ library's: its directory, for the headers, and the files its sources.txt names, .cc ones,
rem which the conversion's --ext does not take from the directory)
if defined CXX if exist %CXX%\sources.txt for /f "usebackq eol=# delims=" %%i in ("%CXX%\sources.txt") do call set CSOURCES=%%CSOURCES%% "%FACTORIO%\libraries\%CDIR%\%%i"
rem (and the system libraries its system-libraries.txt names, a C++ library's or a C library's, which both
rem builds link: the C or C++ build as NAME.lib, the kpp build as --lib -lNAME; kpp links user32 and a few
rem others itself, Link.cpp. sdl-mixer's are the game's Windows ones, for SDL3's sdl.lib)
set KSYSLIBS=
if defined CXX if exist %CXX%\system-libraries.txt for /f "usebackq eol=# delims=" %%i in ("%CXX%\system-libraries.txt") do call set CLINKS=%%CLINKS%% %%i.lib& call set KSYSLIBS=%%KSYSLIBS%% --lib -l%%i
if exist c-libraries\%NAME%\system-libraries.txt for /f "usebackq eol=# delims=" %%i in ("c-libraries\%NAME%\system-libraries.txt") do call set CLINKS=%%CLINKS%% %%i.lib& call set KSYSLIBS=%%KSYSLIBS%% --lib -l%%i
rem (less the files its exclude.txt names, as the game's build leaves them out: vorbis's barkmel.c, a program)
set CEXCLUDE=
if exist c-libraries\%NAME%\exclude.txt for /f "usebackq eol=# delims=" %%i in ("c-libraries\%NAME%\exclude.txt") do call set CEXCLUDE=%%CEXCLUDE%% --exclude "%FACTORIO%\libraries\%CDIR%\%%i"
rem (C files both builds compile, below FACTORIO\libraries, its c-sources.txt: a library it calls that the game
rem no longer builds as C, vorbis's ogg; the kpp build links their objects, compiled with the library's flags)
set CSRCS=
set CSRCOBJS=
if exist c-libraries\%NAME%\c-sources.txt for /f "usebackq eol=# delims=" %%i in ("c-libraries\%NAME%\c-sources.txt") do call set CSRCS=%%CSRCS%% "%FACTORIO%\libraries\%%i"& call set CSRCOBJS=%%CSRCOBJS%% --lib "%OUT%\cobj\%%~ni.obj"
rem (and the conversion's own headers: the configured imports c-headers.txt names, kpp_*.h)
if exist c-libraries\%NAME% set CINC=%CINC% --cinclude %OUT%\converted\%CDIR%
if exist c-libraries\%NAME%\includes.txt for /f "usebackq delims=" %%i in ("c-libraries\%NAME%\includes.txt") do call set CINC=%%CINC%% --cinclude "%FACTORIO%\libraries\%CDIR%\%%i"& call set CLINC=%%CLINC%% /I"%CONVERSION%\libraries\%CDIR%\%%i"
if exist %OUT% rd /s /q %OUT%
mkdir %OUT%\driver

rem The inputs: one list of files, the same for both builds.
if exist %OUT%\inputs.txt del %OUT%\inputs.txt
type nul > %OUT%\inputs.txt
rem (data\ from the checkout, or, in a copy that has none (setup-checkout.cmd), from the one its game
rem reads: config.ini's read-data)
set DATAROOT=%CONVERSION%
if not exist "%CONVERSION%\data" if exist "%CONVERSION%\config\config.ini" for /f "usebackq tokens=1,* delims==" %%a in ("%CONVERSION%\config\config.ini") do if "%%a"=="read-data" set DATAROOT=%%~dpb
if "%DATAROOT:~-1%"=="\" set DATAROOT=%DATAROOT:~0,-1%
if exist harness\%NAME%.inputs for /f "usebackq delims=" %%p in ("harness\%NAME%.inputs") do call :inputFiles "%%p"
rem (System32's find: a Unix find earlier on the PATH, Git's, would walk the disk instead)
for /f %%n in ('%SystemRoot%\System32\find.exe /c /v "" ^< %OUT%\inputs.txt') do echo == %NAME%: %%n input files

rem The C or C++ build: the driver compiled with the library's flags (build.kpp's, as kpp recorded
rem them in flags.txt), linked with the library build.kpp built.
rem Without its /c, for one command that compiles and links (with the same /vctoolsdir).
set /p FLAGS=<"%CONVERSION%\build\clib\%CLIB%\flags.txt"
set FLAGS=%FLAGS:/c =%
set LIBFLAGS=%FLAGS%
rem (a driver in C: the library's C++ standard flag is no C one)
if /i "%DRIVER:~-2%"==".c" set FLAGS=%FLAGS:/std:c++20=%
rem (an implementation in C++, jc_voronoi's kpp-native jc_voronoi.cpp: compiled on its own with all of the
rem library's flags, its C++ standard too, and linked as that object)
if /i not "%CIMPL:~-4%"==".cpp" goto :implementationCompiled
"%CLANGCL%" %LIBFLAGS% /c /I"%CONVERSION%\libraries" %CLINC% /Fo%OUT%\implementation.obj %CIMPL% > %OUT%\implementation-build.txt 2>&1 || (type %OUT%\implementation-build.txt& exit /b 1)
set CIMPL=%OUT%\implementation.obj
:implementationCompiled
rem (a C++ library's C files, cxx-libraries\NAME\c-sources.txt: compiled as C, without the library's C++
rem flags, and linked into the C++ build alone)
set CXXCOBJS=
if not defined CXX goto :cxxCSourcesCompiled
if not exist %CXX%\c-sources.txt goto :cxxCSourcesCompiled
set CXXCSRCS=
for /f "usebackq eol=# delims=" %%i in ("%CXX%\c-sources.txt") do call set CXXCSRCS=%%CXXCSRCS%% "%FACTORIO%\libraries\%%i"& call set CXXCOBJS=%%CXXCOBJS%% "%OUT%\cxxobj\%%~ni.obj"
set CXXCFLAGS=%LIBFLAGS:/EHsc=%
set CXXCFLAGS=%CXXCFLAGS:/std:c++20=%
set CXXCFLAGS=%CXXCFLAGS:/std:c++17=%
mkdir %OUT%\cxxobj
"%CLANGCL%" %CXXCFLAGS% /c /Fo%OUT%\cxxobj\ %CXXCSRCS% > %OUT%\cxxobj-build.txt 2>&1 || (type %OUT%\cxxobj-build.txt& exit /b 1)
:cxxCSourcesCompiled
"%CLANGCL%" %FLAGS% /I"%CONVERSION%\libraries" %CLINC% -fuse-ld=lld /Fo%OUT%\ /Fe%OUT%\c.exe %DRIVER% %CIMPL% %CSRCS% %CXXCOBJS% %CLIBLINK% %CLINKS% > %OUT%\c-build.txt 2>&1 || (type %OUT%\c-build.txt& exit /b 1)
rem (the C files both builds compile, as the objects the kpp build links)
if not defined CSRCS goto :cSourcesCompiled
mkdir %OUT%\cobj
"%CLANGCL%" %FLAGS% /c /I"%CONVERSION%\libraries" %CLINC% /Fo%OUT%\cobj\ %CSRCS% > %OUT%\cobj-build.txt 2>&1 || (type %OUT%\cobj-build.txt& exit /b 1)
:cSourcesCompiled

rem The kpp build: the driver and the library converted together, then compiled. A scoped library
rem (c-libraries\NAME\interface.txt, design.md 16) is converted on its own, as convert.cmd converts it
rem for the game, and the driver with --convert-library, which writes its uses qualified (zstd::...):
rem the library is compiled as the library NAME (--library-root), the driver as the program.
copy /y %DRIVER% %OUT%\driver\ > nul
if exist c-libraries\%NAME%\interface.txt goto :scoped
if defined CXX goto :cxx
if exist c-libraries\%NAME%\uses.txt goto :unscopedUses
%KPP% --no-std --quiet %CMODE% --convert %OUT%\converted --ext .cpp,.hpp,.h,.kpp,.c %OUT%\driver %CSOURCES% %CEXCLUDE% %CINPUTS% > %OUT%\convert.txt 2>&1 || (type %OUT%\convert.txt& exit /b 1)
%KPP% --std ..\..\stdlib --quiet %CINC% %KLINKS% %KSYSLIBS% %CSRCOBJS% --exe %OUT%\kpp.exe %OUT%\converted > %OUT%\kpp-build.txt 2>&1 || (type %OUT%\kpp-build.txt& exit /b 1)
goto :run
:unscopedUses
rem (an unscoped C library that uses scoped ones, c-libraries\NAME\uses.txt, sdl-mixer's vorbis, opus and
rem opusfile: each converted on its own first, as for a scoped library, and a library of the kpp build in place
rem of its C .lib, which the C build still links; the driver and the library converted together, their uses of
rem them written qualified. Then convert.cmd's nullptr pass and its unused pass, as the game's conversion of
rem the library gets them: SDL_mixer's decoders take parameters they do not read)
set USED=
set USEDROOTS=
type nul > %OUT%\convert.txt
for /f "usebackq eol=# delims=" %%u in ("c-libraries\%NAME%\uses.txt") do call :useLibrary %%u || exit /b 1
set KLINKS=
if exist c-libraries\%NAME%\links.txt for /f "usebackq eol=# delims=" %%i in ("c-libraries\%NAME%\links.txt") do call :linkUnlessUsed %%i
%KPP% --no-std --quiet %CMODE% %USED% --convert %OUT%\converted --ext .cpp,.hpp,.h,.kpp,.c %OUT%\driver %CSOURCES% %CEXCLUDE% %CINPUTS% >> %OUT%\convert.txt 2>&1 || (type %OUT%\convert.txt& exit /b 1)
set PASSARGS=%CINC% %USEDROOTS%
call :passes || exit /b 1
%KPP% --std ..\..\stdlib --quiet %CINC% %KLINKS% %KSYSLIBS% %CSRCOBJS% %USEDROOTS% --exe %OUT%\kpp.exe %OUT%\converted > %OUT%\kpp-build.txt 2>&1 || (type %OUT%\kpp-build.txt& exit /b 1)
goto :run
:cxx
rem (a C++ library the game converts with its own code: the driver and the library's files converted
rem together as convert.cmd converts the game, below FACTORIO, with its overrides and the scoped libraries
rem uses.txt names, each converted on its own first, written qualified; the conversion compiled with
rem --this-pointer, as convert.cmd's passes compile it before its this pass, and those libraries as
rem libraries)
set USED=
set USEDROOTS=
type nul > %OUT%\convert.txt
if exist %CXX%\uses.txt for /f "usebackq eol=# delims=" %%u in ("%CXX%\uses.txt") do call :useLibrary %%u || exit /b 1
%KPP% --no-std --quiet --overrides overrides %USED% --convert %OUT%\converted --convert-base %FACTORIO% --ext .cpp,.hpp,.h,.kpp,.c %OUT%\driver %CSOURCES% >> %OUT%\convert.txt 2>&1 || (type %OUT%\convert.txt& exit /b 1)
rem (convert.cmd's passes: re2's Round1 and Round2, Inst::InitNop and the Parse for void take parameters they
rem do not read)
set PASSARGS=--this-pointer %USEDROOTS% %KSYSLIBS%
call :passes || exit /b 1
%KPP% --std ..\..\stdlib --quiet --this-pointer %USEDROOTS% %KSYSLIBS% --exe %OUT%\kpp.exe %OUT%\converted > %OUT%\kpp-build.txt 2>&1 || (type %OUT%\kpp-build.txt& exit /b 1)
goto :run
:scoped
rem (the scoped libraries it uses, c-libraries\NAME\uses.txt, minizip's zlib: each converted on its own
rem first, as convert.cmd does, and a library of the kpp build in place of its C .lib, which the C
rem build still links)
set USED=
set USEDROOTS=
type nul > %OUT%\convert.txt
if exist c-libraries\%NAME%\uses.txt for /f "usebackq eol=# delims=" %%u in ("c-libraries\%NAME%\uses.txt") do call :useLibrary %%u || exit /b 1
set KLINKS=
if exist c-libraries\%NAME%\links.txt for /f "usebackq eol=# delims=" %%i in ("c-libraries\%NAME%\links.txt") do call :linkUnlessUsed %%i
%KPP% --no-std --quiet %CMODE% %USED% --convert %OUT%\library --ext .c,.h,.hpp %CSOURCES% %CEXCLUDE% %CINPUTS% >> %OUT%\convert.txt 2>&1 || (type %OUT%\convert.txt& exit /b 1)
rem (the hand-written files the library adds, written at their path below Factorio's repository,
rem libraries\NAME\: beside its converted ones, which a list of sources puts at NAME\, stb_image's)
if exist %OUT%\library\libraries\%CDIR% xcopy /s /y /q %OUT%\library\libraries\%CDIR% %OUT%\library\%CDIR%\ >nul
%KPP% --no-std --quiet --c-sources %USED% --convert-library %NAME% %OUT%\library\%CDIR% --convert %OUT%\converted --ext .cpp,.c %OUT%\driver >> %OUT%\convert.txt 2>&1 || (type %OUT%\convert.txt& exit /b 1)
set PASSARGS=%CINC% %USEDROOTS% --library-root %NAME% %OUT%\library\%CDIR%
call :passes || exit /b 1
%KPP% --std ..\..\stdlib --quiet %CINC% %KLINKS% %KSYSLIBS% %CSRCOBJS% %USEDROOTS% --library-root %NAME% %OUT%\library\%CDIR% --exe %OUT%\kpp.exe %OUT%\converted > %OUT%\kpp-build.txt 2>&1 || (type %OUT%\kpp-build.txt& exit /b 1)
goto :run
:passes
rem (convert.cmd's nullptr pass, a build through codegen with --zero-null-warnings, each literal 0 it finds
rem converting to a pointer written nullptr by ..\..\tools\ports\fix-null.py, and its unused pass, a check with --unused-checks,
rem each parameter, local, private field or capture it finds unused kept by ..\..\tools\unused\fix.py: in
rem the driver's conversion and in the libraries converted for it, %OUT%\library, compiled with PASSARGS)
%KPP% --std ..\..\stdlib --quiet --zero-null-warnings --diagnostic-columns %PASSARGS% --emit-llvm %OUT%\zero-null.ll %OUT%\converted > nul 2> %OUT%\zero-null.txt
if exist %OUT%\zero-null.ll del %OUT%\zero-null.ll
python -I ..\..\tools\ports\fix-null.py %OUT%\zero-null.txt %OUT%\converted %OUT%\library || exit /b 1
%KPP% --std ..\..\stdlib --quiet --unused-checks --diagnostic-columns --errors 0 --unresolved 0 %PASSARGS% --check %OUT%\converted > nul 2> %OUT%\unused.txt
python -I ..\..\tools\unused\fix.py %OUT% %OUT%\unused.txt || exit /b 1
goto :eof
:useLibrary
rem (its sources as for the library itself: FACTORIO\libraries\NAME, or the files its sources.txt names in
rem the directory its directory.txt names, converted below that directory's name: imgui's stb_rect_pack.h)
set UDIR=%1
if exist c-libraries\%1\directory.txt for /f "usebackq eol=# delims=" %%d in ("c-libraries\%1\directory.txt") do set UDIR=%%d
set USOURCES=%FACTORIO%\libraries\%UDIR%
if exist c-libraries\%1\sources.txt set USOURCES=
if exist c-libraries\%1\sources.txt for /f "usebackq eol=# delims=" %%i in ("c-libraries\%1\sources.txt") do call set USOURCES=%%USOURCES%% "%FACTORIO%\libraries\%UDIR%\%%i"
rem (less the files its exclude.txt names, as for the library itself: opus's opus_compare.c, a program with its own main)
set UEXCLUDE=
if exist c-libraries\%1\exclude.txt for /f "usebackq eol=# delims=" %%i in ("c-libraries\%1\exclude.txt") do call set UEXCLUDE=%%UEXCLUDE%% --exclude "%FACTORIO%\libraries\%UDIR%\%%i"
rem (the C interfaces it parses, its inputs.txt: ogg's for vorbis and opusfile, and the scoped libraries it uses
rem in turn, its uses.txt, converted before it: they come earlier in the uses.txt that names it, opus before
rem opusfile in sdl-mixer's)
set UINPUTS=
if exist c-libraries\%1\inputs.txt for /f "usebackq eol=# delims=" %%i in ("c-libraries\%1\inputs.txt") do call set UINPUTS=%%UINPUTS%% "%FACTORIO%\libraries\%%i"
set UUSES=
if exist c-libraries\%1\uses.txt for /f "usebackq eol=# delims=" %%v in ("c-libraries\%1\uses.txt") do call set UUSES=%%UUSES%% --convert-library %%v %OUT%\library\%%v
%KPP% --no-std --quiet --c-sources --overrides c-libraries\%1 %UUSES% --convert %OUT%\library --ext .c,.h,.hpp %USOURCES% %UEXCLUDE% %UINPUTS% >> %OUT%\convert.txt 2>&1 || (type %OUT%\convert.txt& exit /b 1)
set USED=%USED% --convert-library %1 %OUT%\library\%UDIR%
set USEDROOTS=%USEDROOTS% --library-root %1 %OUT%\library\%UDIR%
goto :eof
:linkUnlessUsed
findstr /x /c:"%1" "c-libraries\%NAME%\uses.txt" >nul 2>&1 && goto :eof
set KLINKS=%KLINKS% --lib "%CONVERSION%\build\clib\%1.lib"
goto :eof
:run

%OUT%\c.exe %OUT%\inputs.txt > %OUT%\c-output.txt 2> %OUT%\c-errors.txt
set CEXIT=%errorlevel%
%OUT%\kpp.exe %OUT%\inputs.txt > %OUT%\kpp-output.txt 2> %OUT%\kpp-errors.txt
set KEXIT=%errorlevel%
for /f %%n in ('%SystemRoot%\System32\find.exe /c /v "" ^< %OUT%\c-output.txt') do set LINES=%%n
fc /b %OUT%\c-output.txt %OUT%\kpp-output.txt > nul
if errorlevel 1 (
  echo == %NAME%: OUTPUTS DIFFER ^(exit %CEXIT% and %KEXIT%^): %OUT%\c-output.txt, %OUT%\kpp-output.txt
  fc /lb10 %OUT%\c-output.txt %OUT%\kpp-output.txt
  exit /b 1
)
if not "%CEXIT%"=="%KEXIT%" (echo == %NAME%: the same output, but exit %CEXIT% and %KEXIT%& exit /b 1)
rem (and what they write to stderr: the library's messages, open-vcdiff's after the driver's number of its case)
fc /b %OUT%\c-errors.txt %OUT%\kpp-errors.txt > nul
if errorlevel 1 (
  echo == %NAME%: the same output, but what they write to stderr differs: %OUT%\c-errors.txt, %OUT%\kpp-errors.txt
  fc /lb10 %OUT%\c-errors.txt %OUT%\kpp-errors.txt
  exit /b 1
)
for /f %%n in ('%SystemRoot%\System32\find.exe /c /v "" ^< %OUT%\c-errors.txt') do set ERRLINES=%%n
echo == %NAME%: identical, %LINES% lines and %ERRLINES% on stderr (exit %CEXIT%)
exit /b 0

rem One line of harness\NAME.inputs: its files, a data\ pattern's under DATAROOT.
:inputFiles
set PATTERN=%~1
set ROOT=%CONVERSION%
if /i "%PATTERN:~0,5%"=="data\" set ROOT=%DATAROOT%
dir /s /b /a-d /on "%ROOT%\%PATTERN%" >> %OUT%\inputs.txt 2>nul
exit /b 0

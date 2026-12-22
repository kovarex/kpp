@echo off
rem run_tests' own checks, one per call (tests\run_tests.ps1 runs them side by side, each a process):
rem   inline.cmd e2e NAME | access | diagnostics plain|msvc | clashes | missing | runbuild | allowed |
rem              rejected | library NAME
rem Run from compiler\. Prints "ok   ..." or "FAIL ..." and exits 0 or 1.
setlocal EnableDelayedExpansion
cd /d "%~dp0.."
set KPP=build\kpp.exe
if not exist build\tests mkdir build\tests
goto :%~1

rem An end-to-end program: tests\run\NAME.kpp compiled, run, and its output compared with NAME.expected.
:e2e
set NAME=%~2
%KPP% --quiet --exe build\tests\%NAME%.exe tests\run\%NAME%.kpp > build\tests\%NAME%.compile.txt 2>&1
if errorlevel 1 (
  echo FAIL %NAME%: compile
  type build\tests\%NAME%.compile.txt
  exit /b 1
)
build\tests\%NAME%.exe > build\tests\%NAME%.out.txt
fc /w build\tests\%NAME%.out.txt tests\run\%NAME%.expected > nul
if errorlevel 1 (
  echo FAIL %NAME%: output differs
  fc /w build\tests\%NAME%.out.txt tests\run\%NAME%.expected
  exit /b 1
)
echo ok   %NAME%
rem (a passing program's build goes: its objects and IR, about 400 files at kpp's default modules)
del /q build\tests\%NAME%.exe build\tests\%NAME%.exe.* build\tests\%NAME%.compile.txt build\tests\%NAME%.out.txt 2> nul
exit /b 0

rem Access (docs/design.md, "struct and class"): the errors of the uses it denies, and with --access-warnings
rem the notes of those friends allow, on tests\access\access.kpp.
:access
%KPP% --quiet --access-warnings --exe build\tests\access.exe tests\access\access.kpp 2> build\tests\access.all.txt > nul
%SystemRoot%\System32\findstr.exe /b /c:"tests\access\access.kpp" build\tests\access.all.txt > build\tests\access.warnings.txt
fc /w build\tests\access.warnings.txt tests\access\access.expected > nul
if errorlevel 1 (
  echo FAIL access warnings: build\tests\access.warnings.txt differs from tests\access\access.expected
  fc /w build\tests\access.warnings.txt tests\access\access.expected
  exit /b 1
)
echo ok   access warnings
exit /b 0

rem Diagnostics (docs/build.md, "Visual Studio"): each labelled error, a code generator's gap too, at
rem path:line, and with --msvc-diagnostics at path(line), which Visual Studio reads. Sorted: codegen's
rem errors come in the order its threads finish.
:diagnostics
set M=%~2
if %M%==msvc (set FORM=--msvc-diagnostics) else (set FORM=)
%KPP% --quiet %FORM% --exe build\tests\diagnostics-%M%.exe tests\diagnostics\diagnostics.kpp 2>&1 | %SystemRoot%\System32\sort.exe > build\tests\%M%.errors.txt
fc /w build\tests\%M%.errors.txt tests\diagnostics\%M%.expected > nul
if errorlevel 1 (
  echo FAIL %M% diagnostics: build\tests\%M%.errors.txt differs from tests\diagnostics\%M%.expected
  fc /w build\tests\%M%.errors.txt tests\diagnostics\%M%.expected
  exit /b 1
)
echo ok   %M% diagnostics
exit /b 0

rem Top-level names (docs/design.md, "One global scope, so clashes are errors"): a name two of the
rem program's files declare is an error, a static one's too (not local to its file yet), and no code
rem is generated; one type named twice or one constant written alike in two files is one name.
:clashes
%KPP% --quiet --exe build\tests\clashes.exe tests\clashes\errors 2>&1 | %SystemRoot%\System32\sort.exe > build\tests\clashes.errors.txt
fc /w build\tests\clashes.errors.txt tests\clashes\errors.expected > nul
if errorlevel 1 (
  echo FAIL clashes: build\tests\clashes.errors.txt differs from tests\clashes\errors.expected
  fc /w build\tests\clashes.errors.txt tests\clashes\errors.expected
  exit /b 1
)
echo ok   clashes
exit /b 0

rem An input path that names no file or directory: an error naming it and exit 1, not a crash in the
rem listing of the sources ("fatal: recursive_directory_iterator ...").
:missing
%KPP% --quiet --exe build\tests\missing.exe tests\no-such-input > build\tests\missing.out.txt 2>&1
set RC=!errorlevel!
%SystemRoot%\System32\findstr.exe /c:"error: tests\no-such-input: no such file or directory" build\tests\missing.out.txt > nul
if errorlevel 1 (
  echo FAIL missing input: build\tests\missing.out.txt does not name tests\no-such-input
  type build\tests\missing.out.txt
  exit /b 1
)
if !RC! neq 1 (
  echo FAIL missing input: exit !RC!, 1 expected
  exit /b 1
)
echo ok   missing input
exit /b 0

rem build.kpp at compile time (docs/design.md 12, GlobalScope::runBuild): the description of each
rem configuration, computed by the interpreter with Vector and String; a build() that calls C is an
rem error at its line.
:runbuild
(for %%c in (debug release) do %KPP% --quiet --run-build %%c tests\runbuild\project.kpp tests\runbuild\build.kpp) > build\tests\runbuild.txt 2>&1
%KPP% --quiet --run-build debug tests\runbuild\project.kpp tests\runbuild\calls_c.kpp 2> build\tests\runbuild.errors.txt > nul
fc /w build\tests\runbuild.txt tests\runbuild\descriptions.expected > nul
if errorlevel 1 (
  echo FAIL runbuild: build\tests\runbuild.txt differs from tests\runbuild\descriptions.expected
  fc /w build\tests\runbuild.txt tests\runbuild\descriptions.expected
  exit /b 1
)
fc /w build\tests\runbuild.errors.txt tests\runbuild\errors.expected > nul
if errorlevel 1 (
  echo FAIL runbuild errors: build\tests\runbuild.errors.txt differs from tests\runbuild\errors.expected
  fc /w build\tests\runbuild.errors.txt tests\runbuild\errors.expected
  exit /b 1
)
rem A build description's budget (Interpreter.cpp, ConstBudget: 32 million steps over build() and describe()):
rem 2,000 exclude() lines in one function of a build.kpp, with the real projectlib, are described to the last
rem (until 2026-11-08 one call of build()'s took a million steps at most: "an evaluation of more than a million steps").
%KPP% --quiet --run-build matrix ..\projectlib tests\runbuild\excludes.kpp tests\runbuild\settings.kpp > build\tests\runbuild.excludes.txt 2> build\tests\runbuild.excludes.errors.txt
if errorlevel 1 (
  echo FAIL runbuild excludes: kpp --run-build of tests\runbuild\excludes.kpp failed
  type build\tests\runbuild.excludes.errors.txt
  exit /b 1
)
findstr /x /c:"exclude linux libraries/big/src/module_199/file_1999.c" build\tests\runbuild.excludes.txt > nul
if errorlevel 1 (
  echo FAIL runbuild excludes: build\tests\runbuild.excludes.txt does not describe the 2,000th exclude
  exit /b 1
)
rem A description made in parts at once (GlobalScope::runBuild, projectlib's kppDescribe) is describe()'s text on one
rem thread, byte for byte: 24 cells at -j 1, 3 and 8; and the error of a cell that fails is the same at each.
for %%j in (1 3 8) do (
  %KPP% -j %%j --quiet --run-build matrix ..\projectlib tests\runbuild\cells.kpp tests\runbuild\settings.kpp > build\tests\runbuild.cells.%%j.txt 2>&1
  if errorlevel 1 (
    echo FAIL runbuild cells: kpp -j %%j --run-build of tests\runbuild\cells.kpp failed
    type build\tests\runbuild.cells.%%j.txt
    exit /b 1
  )
  %KPP% -j %%j --quiet --run-build matrix ..\projectlib tests\runbuild\cells.kpp tests\runbuild\cells_fail.kpp > build\tests\runbuild.cells_fail.%%j.txt 2>&1
  if not errorlevel 1 (
    echo FAIL runbuild cells: kpp -j %%j --run-build of tests\runbuild\cells.kpp with cells_fail.kpp did not fail
    exit /b 1
  )
)
for %%f in (cells cells_fail) do for %%j in (3 8) do (
  fc /b build\tests\runbuild.%%f.1.txt build\tests\runbuild.%%f.%%j.txt > nul
  if errorlevel 1 (
    echo FAIL runbuild cells: build\tests\runbuild.%%f.%%j.txt differs from -j 1's build\tests\runbuild.%%f.1.txt
    fc build\tests\runbuild.%%f.1.txt build\tests\runbuild.%%f.%%j.txt
    exit /b 1
  )
)
rem The budget is describe()'s on one thread at every -j: cells_budget.kpp's cells pass it in each part made at once,
rem and not together. The error is at the same line for each -j: the loop's head or its body, by the steps that the
rem standard library takes before it.
for %%j in (1 3 8) do (
  %KPP% -j %%j --quiet --run-build matrix ..\projectlib tests\runbuild\cells_budget.kpp tests\runbuild\settings.kpp > build\tests\runbuild.cells_budget.%%j.txt 2>&1
  if not errorlevel 1 (
    echo FAIL runbuild cells: kpp -j %%j --run-build of tests\runbuild\cells_budget.kpp, over the budget, did not fail
    exit /b 1
  )
  findstr /r /c:"cells_budget.kpp:1[78]: an evaluation of more than 32 million steps" build\tests\runbuild.cells_budget.%%j.txt > nul
  if errorlevel 1 (
    echo FAIL runbuild cells: build\tests\runbuild.cells_budget.%%j.txt does not say the budget's error at cells_budget.kpp:17 or 18
    type build\tests\runbuild.cells_budget.%%j.txt
    exit /b 1
  )
  fc /b build\tests\runbuild.cells_budget.1.txt build\tests\runbuild.cells_budget.%%j.txt > nul
  if errorlevel 1 (
    echo FAIL runbuild cells: build\tests\runbuild.cells_budget.%%j.txt differs from -j 1's build\tests\runbuild.cells_budget.1.txt
    type build\tests\runbuild.cells_budget.1.txt
    type build\tests\runbuild.cells_budget.%%j.txt
    exit /b 1
  )
)
findstr /c:"cells.kpp:27: a call to puts" build\tests\runbuild.cells_fail.8.txt > nul
if errorlevel 1 (
  echo FAIL runbuild cells: build\tests\runbuild.cells_fail.8.txt does not say the failing cell's error
  type build\tests\runbuild.cells_fail.8.txt
  exit /b 1
)
echo ok   runbuild
exit /b 0

rem A name declared alike in two files is one name: the program builds and runs.
:allowed
%KPP% --quiet --exe build\tests\allowed.exe tests\clashes\allowed > build\tests\allowed.compile.txt 2>&1
if errorlevel 1 (
  echo FAIL clashes allowed: compile
  type build\tests\allowed.compile.txt
  exit /b 1
)
build\tests\allowed.exe > build\tests\allowed.out.txt
fc /w build\tests\allowed.out.txt tests\clashes\allowed.expected > nul
if errorlevel 1 (
  echo FAIL clashes allowed: output differs
  exit /b 1
)
echo ok   clashes allowed
exit /b 0

rem A module clang rejects (here: a flag clang does not know) is an error whatever --quiet says, with
rem clang's message, and the build fails, --keep-going or not.
:rejected
%KPP% --quiet --keep-going --clang-flags -fno-such-kpp-flag --exe build\tests\rejected.exe tests\debuginfo\lines.kpp > nul 2> build\tests\rejected.errors.txt
if not errorlevel 1 (
  echo FAIL rejected module: the build exited 0
  exit /b 1
)
%SystemRoot%\System32\findstr.exe /c:"error: clang rejected module 0 (exit 1)" build\tests\rejected.errors.txt > nul && %SystemRoot%\System32\findstr.exe /c:"-fno-such-kpp-flag" build\tests\rejected.errors.txt > nul
if errorlevel 1 (
  echo FAIL rejected module: build\tests\rejected.errors.txt does not report module 0 with clang's message
  exit /b 1
)
echo ok   rejected module reported
exit /b 0

rem A library in ..\libraries (libraries\README.md): its own tests, kpp --test in its directory (its
rem build.kpp, so the libraries it uses come in: mariadb uses net).
:library
set L=%~2
pushd ..\libraries\%L%
..\..\compiler\%KPP% --no-server --test > ..\..\compiler\build\tests\library-%L%.txt 2>&1
set LIBRARY_EXIT=!errorlevel!
popd
if !LIBRARY_EXIT! neq 0 (
  echo FAIL library %L%: kpp --test in ..\libraries\%L%
  type build\tests\library-%L%.txt
  exit /b 1
)
echo ok   library %L%
exit /b 0

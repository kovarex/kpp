# Getting started with kpp

kpp is a C++-like language and its compiler. This page covers installing it, making a first program
and building a project. The decided language rules are in [design.md](design.md).

## Install

kpp runs on 64-bit Windows 10 and 11, on macOS 14 and later on Apple Silicon, and on x86-64 and arm64 Linux
(glibc 2.39 or later, with the system's clang 19 and lld), and builds programs for Linux and FreeBSD too
(`--target`). The Windows release
brings FreeBSD 14.3's headers and libraries
(the installer's FreeBSD component, chosen by default), so `kpp --target freebsd` works as installed;
for Linux, give `--sysroot`. It also brings the official libraries (`libraries\`: json, http,
httpclient, mariadb and the rest), which a project's `project.use("json")` finds there.

On Windows:

1. Download the newest release from
   [github.com/kovarex/kpp/releases/latest](https://github.com/kovarex/kpp/releases/latest):
   - `kpp-VERSION-setup.exe` installs into `C:\Program Files\kpp` and adds it to the PATH;
   - or `kpp-VERSION.zip`: unzip it anywhere and run `kpp.exe` from that folder.
2. Open a new terminal and check it:
   ```
   kpp --version
   ```

The Windows release brings its own toolchain (clang and lld from LLVM, with MinGW-w64's Windows headers
and libraries), so a kpp program needs nothing else installed: no Visual Studio, no Windows SDK.

On a Mac (Apple Silicon, macOS 14 or later):

1. Install Apple's Command Line Tools, if neither they nor Xcode are there: `xcode-select --install`.
2. Download `kpp-VERSION-macos-arm64.tar.xz` from the same page and unpack it anywhere:
   ```
   tar -xf kpp-VERSION-macos-arm64.tar.xz
   xattr -dr com.apple.quarantine kpp-VERSION-macos-arm64
   ```
   The release is not notarized yet, so macOS refuses a browser's download until the second line allows
   it (a download by curl needs none).
3. Put the folder on the PATH (or run `./kpp` from it) and check it: `kpp --version`.

It brings its own clang and lld (LLVM 19's), so it needs nothing else: not Homebrew's LLVM. Its
programs use only the system's own libraries.

## A first program

```
kpp new hello
cd hello
kpp hello --run
```

`kpp new` writes `build.kpp`, `src\main.kpp` and a `.gitignore`. Edit `src\main.kpp` and run the last
command again; the compile server keeps the program in memory, so a rebuild compiles only what
changed.

A single file needs no project: `kpp --run hello.kpp`. A real program is a project: `kpp new`, then
plain `kpp`.

## Building a project

In a directory with a `build.kpp`, or below one:

| Command | What it does |
|---|---|
| `kpp` | a menu of the commands below (in a console, Git Bash too) |
| `kpp debug`, `kpp release` | builds every target in that configuration |
| `kpp TARGET CONFIGURATION` | builds one target in one configuration, into `build\CONFIGURATION\TARGET.exe` |
| `kpp TARGET --run ARGS` | builds and runs it |
| `kpp --test` | builds and runs the tests |
| `kpp options` | lists the used libraries' options and their values |
| `kpp measure` | times the project's builds on this machine and prints them as a table (below) |
| `kpp --generate-visual-studio-files` | writes a Visual Studio solution (one project per target, one configuration per named configuration) |
| `kpp --generate-vs-code-files` | the same for VS Code |
| `kpp --version`, `kpp --help` | the version, the toolchain a build would use, the usage |

Targets, configurations (`debug`, `release`, your own), library options and the toolchain are set in
`build.kpp`, written in kpp itself: see [build.md](build.md).

## Measuring the readme's compile times yourself

The readme's OpenTTD table is measured on OpenTTD in kpp, the branch kpp of
[kovarex/OpenTTD](https://github.com/kovarex/OpenTTD/tree/kpp), whose README says what its build needs. In a checkout
of it, with the kpp you installed:

```
kpp measure
```

It times, in 3 rounds, kpp's side of three of the table's rows: an edit of one function and an edit of the template
`Clamp` (each made, built through the compile server, put back and built again) and the clean build of the game; then
the whole builds of the game and of its unit tests. It prints kpp's version, the machine and how busy it was before
each round, each build's time, and ends with the table, ready to paste: each row the average of its rounds. The files
it edits are put back after every build, also on Ctrl+C, and it starts only when they have no changes of their own.
`--rounds N` sets the rounds. kpp measure gives its builds no `--set`, so on Linux the game needs SDL3 as a system
package. What it edits is in the project's build.kpp ([build.md](build.md), "kpp measure"), so any project can be
measured the same way.

The C++ column, with kpp's beside it and the two builds' rounds interleaved, is what the fork's `kpp/build-bench.sh`
measures on Linux (its usage is in its first lines).

## Editors

- **VS Code:** the installer offers the extension (`kpp-vscode.vsix`, also in the release); it colours `.kpp`
  files and gives completion, errors and navigation through the compiler's language server
  (`kpp --lsp`).
- **Visual Studio:** the installer offers the extension (`kpp-visualstudio.vsix`, also in the release;
  Visual Studio 2022 17.14 or later): colouring and IntelliSense through `kpp --lsp`. Generate a
  solution with `kpp --generate-visual-studio-files`.
- **Other editors:** anything that speaks the Language Server Protocol, see [editors.md](editors.md).

## Projects that link Visual Studio-built C++ libraries

A project whose `build.kpp` says `--toolchain msvc` needs Visual Studio 2022 or its Build Tools with:
- "MSVC v143 - VS 2022 C++ x64/x86 build tools",
- "C++ Clang Compiler for Windows",
- a Windows 10 or 11 SDK.

kpp says so before it compiles anything when one of them is missing.

## Building kpp itself

```
git clone https://github.com/kovarex/kpp.git
kpp\compiler\build.cmd
```

This needs the same Visual Studio components plus "C++ CMake tools for Windows"; the result is
`compiler\build\kpp.exe`, the same program a release names `kpp.exe`. `tools\release\package.cmd`
makes the release package and installer.

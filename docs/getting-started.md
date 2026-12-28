# Getting started with kpp

## TL;DR for existing projects

1. [Install kpp](#install).
2. Run `kpp` in the root of the project and select what you want to do.

## Install

Download the file for your system from the [latest release](https://github.com/kovarex/kpp/releases/latest):

- **Windows 10 and 11** (64-bit)
  - run `kpp-VERSION-setup.exe`
  - nothing else is needed: no Visual Studio, no Windows SDK
- **macOS 14 and later** (Apple Silicon)
  - unpack `kpp-VERSION-macos-arm64.tar.xz` and put its folder on the PATH
  - run `xattr -dr com.apple.quarantine kpp-VERSION-macos-arm64`: macOS blocks kpp otherwise, as it is not notarized yet
  - run `xcode-select --install`, unless you have Xcode or its Command Line Tools
- **Linux** (x86-64 and arm64, glibc 2.39 or later)
  - unpack `kpp-VERSION-linux-x86_64.tar.gz` or `kpp-VERSION-linux-arm64.tar.gz` and put its folder on the PATH
  - install clang 19 or later and lld
  - on Ubuntu 24.04: `sudo apt install clang-19 lld-19`, and set `KPP_CLANG=/usr/bin/clang-19`

Check it in a new terminal: `kpp --version`.

## Start a new project

```
kpp new hello
cd hello
kpp --run
```

Every `.kpp` file in `src/` is part of the program, and `build.kpp` says how it is built.

## More

- [Building](build.md): build.kpp, every command, building for another system (`--target`)
- [Editors](editors.md): VS Code, Visual Studio and others
- [Libraries](../libraries/README.md) that come with kpp (json, http, mariadb and more): `project.use("json")` in
  `build.kpp`
- [The language](primer.md): what a C++ programmer writes differently

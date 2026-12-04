#!/bin/sh
# The toolchain kpp's macOS release brings (docs/build.md, "Installing"), as Windows' brings llvm-mingw: LLVM
# 19.1.7's clang, lld and llvm-ar for Apple Silicon, clang's headers, and the two macOS runtimes a kpp program
# links (compiler-rt's builtins, which clang links into every macOS program, and AddressSanitizer's dylib, which
# kpp --sanitize address copies beside the program), from LLVM's own macOS arm64 release, unchanged. A Mac
# then needs nothing but Apple's SDK (the Command Line Tools or Xcode), which kpp finds through xcrun: kpp refuses
# Apple's clang (`clang --version` says 17; kpp's IR needs LLVM 19's), and the release would otherwise need
# Homebrew's llvm@19 and lld@19 named by KPP_CLANG.
# The archive (1.41 GB, the one tools/sysroot/llvm-macos.ps1 pins: its SHA-256 is the one LLVM attests) is
# streamed through the SHA-256 and tar, and nothing of it is written but these files (346 MB), each checked
# against its pinned SHA-256 (clang's 258 headers by one SHA-256 of their sorted `sha256sum` lines), before they
# are moved into OUT, which is printed: OUT/bin (clang-19 and the link clang, lld and its links ld64.lld and
# ld.lld, which clang's Darwin and GNU drivers run, llvm-ar and the link llvm-ranlib) and OUT/lib/clang/19
# (include, lib/darwin). tools/release/package-macos.sh puts them beside kpp, where kpp takes bin/clang first.
# Runs on a Mac (bsdtar reads xz itself) or Linux (GNU tar runs xz); needs curl.
#   sh tools/sysroot/llvm-macos-toolchain.sh [OUT]   (OUT: build/llvm-macos)
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-$here/../../build/llvm-macos}
name=LLVM-19.1.7-macOS-ARM64
url=https://github.com/llvm/llvm-project/releases/download/llvmorg-19.1.7/$name.tar.xz
sha256=d93bf12952d89fe4ec7501c40475718b722407da6a8d651f05c995863468e570
files="bin/clang-19=572445ec045cc85b4d0948d30acaf9311d78b2731a68ba98bfc3e0cb9d011eb9
bin/lld=f17d3623994d7d98482d049e0e041c9c2e7934a07e240e3d935eef49a27003d7
bin/llvm-ar=6afe4ed2f57a90bf9d761c42f7712909c604add2156c1def1373e4a78ae03a5c
lib/clang/19/lib/darwin/libclang_rt.osx.a=4dea2032108c7e64350a4331ed226cf31266eb92896fd74e2525cdd533204244
lib/clang/19/lib/darwin/libclang_rt.asan_osx_dynamic.dylib=545cd7db5458a1958c1ccf2d58d90cb4ae46bad17611cee13b2f313a78ab5e8e"
links="bin/clang=clang-19 bin/ld64.lld=lld bin/ld.lld=lld bin/llvm-ranlib=llvm-ar"
headers=lib/clang/19/include
headersSha256=5b55c6c9cc95463f81bfb6f3e929ab98a2e1d0fdf7f21bf0bfa9eca05b470f4c
# (shasum where there is no sha256sum; a word list, not a function, so that xargs runs it too)
if command -v sha256sum > /dev/null 2>&1; then sum256=sha256sum; else sum256="shasum -a 256"; fi
complete() # every file there with its pinned SHA-256, every link naming its file
{
  for pair in $files; do
    [ -f "$1/${pair%%=*}" ] && [ "$($sum256 "$1/${pair%%=*}" | cut -d' ' -f1)" = "${pair#*=}" ] || return 1
  done
  for pair in $links; do
    [ -L "$1/${pair%%=*}" ] && [ "$(readlink "$1/${pair%%=*}")" = "${pair#*=}" ] || return 1
  done
  [ -d "$1/$headers" ] && [ "$(cd "$1/$headers" && find . -type f | LC_ALL=C sort | xargs $sum256 | $sum256 | cut -d' ' -f1)" = "$headersSha256" ]
}
mkdir -p "$out"
out=$(cd "$out" && pwd -P)
if complete "$out"; then echo "$out"; exit 0; fi
# (in the system's temporary directory: a FIFO cannot be made on every file system)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
members="$name/$headers"
for pair in $files $links; do members="$members $name/${pair%%=*}"; done
# (the archive's SHA-256 from the same stream as the files: a file out of an archive that is not the pinned one is
# never moved into place)
mkfifo "$work/archive.pipe"
curl -fsSL "$url" | tee "$work/archive.pipe" | tar -xJf - -C "$work" $members &
got=$($sum256 < "$work/archive.pipe" | cut -d' ' -f1)
wait $! || { echo "downloading or unpacking $url failed" >&2; exit 1; }
if [ "$got" != "$sha256" ]; then echo "$url had SHA-256 $got, not the pinned $sha256" >&2; exit 1; fi
if ! complete "$work/$name"; then echo "$name.tar.xz gave other files than the pinned ones" >&2; exit 1; fi
rm -rf "$out/bin" "$out/lib"
mv "$work/$name/bin" "$out/bin"
mkdir -p "$out/lib"
mv "$work/$name/lib/clang" "$out/lib/clang"
echo "$out"

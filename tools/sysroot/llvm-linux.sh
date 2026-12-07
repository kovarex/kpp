#!/bin/sh
# ThreadSanitizer's and AddressSanitizer's runtimes for Linux, LLVM 19.1.7's, on a Linux host (llvm-linux.ps1 is
# Windows' and says why kpp brings them): the archive streamed through sha256sum, xz and tar, with nothing of it
# written but the six files, each checked against its pinned SHA-256, into OUT, and OUT printed: kpp's place for
# them, lib/clang/19/lib/<triple> beside kpp (compiler/build's for a build of kpp, a release's, which
# tools/release/package-linux.sh copies). For x86-64 or arm64: the machine's processor, or --arch's. Needs curl, xz
# and GNU tar.
#   sh tools/sysroot/llvm-linux.sh [--arch x86_64|arm64] [OUT]   (OUT: compiler/build/lib/clang/19/lib/<triple>)
# x86-64's archive is LLVM's own build, pinned by the SHA-256 LLVM attests (llvm-linux.ps1). arm64's is the
# release's AArch64 build by Linaro's release tester, pinned by its SHA-256 once its .sig on the release's page
# checked good with the key it names, "Muhammad Omair Javaid (LLVM Release Signing Key)", fingerprint
# 0FB96824606D15FDD54C3D092FFC629D3F563BDC (from keyserver.ubuntu.com; checked 2026-12-07).
set -e
here=$(cd "$(dirname "$0")" && pwd)
arch=
if [ "${1:-}" = --arch ]; then
  [ $# -ge 2 ] || { echo "--arch needs x86_64 or arm64" >&2; exit 2; }
  arch=$2
  shift 2
fi
if [ -z "$arch" ]; then
  case $(uname -m) in
    x86_64 | amd64) arch=x86_64 ;;
    aarch64 | arm64) arch=arm64 ;;
    *) echo "LLVM's Linux runtimes are x86-64's and arm64's, not this processor's ($(uname -m)): give --arch" >&2; exit 2 ;;
  esac
fi
case $arch in
  x86_64)
    triple=x86_64-unknown-linux-gnu
    name=LLVM-19.1.7-Linux-X64
    sha256=4a5ec53951a584ed36f80240f6fbf8fdd46b4cf6c7ee87cc2d5018dc37caf679
    runtimes="libclang_rt.tsan.a=c31e2457e7389691bee42a04637d8b69211ea9f88471903b671c6cf45abd9ed3
libclang_rt.tsan.a.syms=717915ff75e775a40e2dece6c60a06845e7b190da4e2ffb35c1eb86f5d7a3256
libclang_rt.asan.a=fdebdb409e72f542be566fe47806612f8648dbc466eda2f97041effa76e1187a
libclang_rt.asan.a.syms=8ab0595dcef4f27cc853c7e44afbeeb7e837e70544365b1956ad445d268791b8
libclang_rt.asan_static.a=88e6b3165ba95eebc7577e913b9367987a9958a477d7ef3f47a0df1c696b4b13
libclang_rt.asan-preinit.a=668906f73a80793641f8cfd14e767ad0e47eaa4e037743ac253d9bc4503b3dab"
    ;;
  arm64)
    triple=aarch64-unknown-linux-gnu
    name=clang+llvm-19.1.7-aarch64-linux-gnu
    sha256=a73d9326e5d756e3937df6a9f621664d76403b59119f741901106b387e53a6ae
    runtimes="libclang_rt.tsan.a=ac32e5710825010e4453a0d3222a650bbf6a48b8fe1487a1d6b902c419a9a72d
libclang_rt.tsan.a.syms=717915ff75e775a40e2dece6c60a06845e7b190da4e2ffb35c1eb86f5d7a3256
libclang_rt.asan.a=1fc6e7e704179057d84c9784a9083463d64bac58dbad3f9d85503cbeab7caf9f
libclang_rt.asan.a.syms=8ab0595dcef4f27cc853c7e44afbeeb7e837e70544365b1956ad445d268791b8
libclang_rt.asan_static.a=bac0aaeae258382f5c21fab3d55871e17374326653b53c2691923c1b2e86fa66
libclang_rt.asan-preinit.a=c095d8aa31115b41be8665e3f02bb1fe19ea5eb94746f56b2aae1c8d506968b4"
    ;;
  *) echo "--arch $arch: LLVM's Linux runtimes are x86_64's and arm64's" >&2; exit 2 ;;
esac
url=https://github.com/llvm/llvm-project/releases/download/llvmorg-19.1.7/$name.tar.xz
out=${1:-$here/../../compiler/build/lib/clang/19/lib/$triple}
mkdir -p "$out"
out=$(cd "$out" && pwd)
complete() # every file there with its pinned SHA-256
{
  for pair in $runtimes; do
    [ -f "$1/${pair%%=*}" ] && [ "$(sha256sum "$1/${pair%%=*}" | cut -d' ' -f1)" = "${pair#*=}" ] || return 1
  done
}
if complete "$out"; then echo "$out"; exit 0; fi
# (in the system's temporary directory: a FIFO cannot be made on every file system, WSL's /mnt/c not)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
prefix=$name/lib/clang/19/lib/$triple
members=
for pair in $runtimes; do members="$members $prefix/${pair%%=*}"; done
# (the archive's SHA-256 from the same stream as the files: a file out of an archive that is not the pinned one is
# never moved into place)
mkfifo "$work/archive.pipe"
curl -fsSL "$url" | tee "$work/archive.pipe" | xz -dc | tar -xf - -C "$work" $members &
got=$(sha256sum < "$work/archive.pipe" | cut -d' ' -f1)
wait $! || { echo "downloading or unpacking $url failed" >&2; exit 1; }
if [ "$got" != "$sha256" ]; then echo "$url had SHA-256 $got, not the pinned $sha256" >&2; exit 1; fi
if ! complete "$work/$prefix"; then echo "$name.tar.xz gave other files than the pinned ones" >&2; exit 1; fi
for pair in $runtimes; do mv -f "$work/$prefix/${pair%%=*}" "$out/"; done
echo "$out"

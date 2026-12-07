#!/bin/sh
# A glibc sysroot for kpp --target linux (x86-64) or linux-arm64 on a Linux host (linux.ps1 is Windows'; kpp for
# Linux comes without one): Debian 11's (bullseye, 11.11), whose glibc 2.31 is the oldest a kpp program runs on
# (docs/design.md, "Targets and hosts", Q6), from linux.ps1's eight pinned packages for that processor, the same
# files and SHA-256: the C headers, the C runtime's start files and libraries, Linux's headers, gcc 10's runtime
# (crtbegin, libgcc, libgcc_s) and its C++ library. A program linked against it needs glibc 2.31 or newer, where
# one linked against the host's own system (kpp's default on Linux) needs the host's. --packages FILE adds a
# program's own packages from the same index, one `pool/... SIZE SHA256` line each (# starts a comment), as
# linux.ps1's -ExtraPackages (programs/factorio/linux-packages.txt).
# Downloads the packages (deb.debian.org, else archive.debian.org), checks each one's size and SHA-256, unpacks
# them into OUT in Debian's own layout (lib/, lib64/, usr/include/, usr/lib/, and each package's copyright file
# in usr/share/doc/), and prints the sysroot, which kpp takes as --sysroot OUT, or without it at
# sysroots/linux-<arch> beside kpp. Links stay links (an absolute one made relative, to the sysroot's own file),
# and the libraries Debian 11 keeps in lib/ are linked from usr/lib/ too, where a merged-/usr system has them.
# The processor is the machine's, or --arch's. Needs curl, ar (binutils) and GNU tar.
#   sh tools/sysroot/linux.sh [--arch x86_64|arm64] [--packages FILE] [OUT]
#   (OUT: compiler/build/sysroots/linux-<arch> in the repository)
set -e
here=$(cd "$(dirname "$0")" && pwd)
arch=
extra=
while [ $# -gt 0 ]; do
  case $1 in
    --arch | --packages)
      [ $# -ge 2 ] || { echo "$1 needs a value" >&2; exit 2; }
      if [ "$1" = --arch ]; then arch=$2; else extra=$2; fi
      shift 2
      ;;
    -*) echo "$1: linux.sh takes --arch x86_64|arm64, --packages FILE and the output directory" >&2; exit 2 ;;
    *) break ;;
  esac
done
if [ -z "$arch" ]; then
  case $(uname -m) in
    x86_64 | amd64) arch=x86_64 ;;
    aarch64 | arm64) arch=arm64 ;;
    *) echo "kpp's Linux sysroots are x86-64's and arm64's, not this processor's ($(uname -m)): give --arch" >&2; exit 2 ;;
  esac
fi
# Debian's directory of the architecture's libraries and headers, its dynamic loader, and the packages
# (linux.ps1's: its comment says where their SHA-256 come from).
case $arch in
  x86_64)
    triple=x86_64-linux-gnu
    loader=lib64/ld-linux-x86-64.so.2
    packages="pool/main/g/glibc/libc6_2.31-13+deb11u11_amd64.deb 2822708 05F7264DA867B37F4C5CE49266B558EA1E81E05A9464F623152FCA70F3550282
pool/main/g/glibc/libc6-dev_2.31-13+deb11u11_amd64.deb 2361268 E7F7B45D9C5CFCF37609F0B6EFD3C645272C812144703AF89DFD32218FCB0FD3
pool/main/l/linux/linux-libc-dev_5.10.223-1_amd64.deb 1755736 E3BE603BD12377BB90FCFB0F2048CA3A81C886E49D6F09945B82159D1C54F7B2
pool/main/g/gcc-10/libgcc-10-dev_10.2.1-6_amd64.deb 2327620 3B711374092B84E732C4E73CF33E02CFF02E34A5F105EB6467DE8D9038E4CD9D
pool/main/g/gcc-10/libgcc-s1_10.2.1-6_amd64.deb 41400 E478F2709D8474165BB664DE42E16950C391F30EAA55BC9B3573281D83A29DAF
pool/main/g/gcc-10/gcc-10-base_10.2.1-6_amd64.deb 201332 BE65535E94F95FBF04B104E8AB36790476F063374430F7DFC6C516CBE2D2CD1E
pool/main/g/gcc-10/libstdc++-10-dev_10.2.1-6_amd64.deb 1741436 20B1F56863DCC5F187D6CB53B2AA6149BD013BE4EC67E10C2C31A22FDA619A01
pool/main/g/gcc-10/libstdc++6_10.2.1-6_amd64.deb 492540 5C155C58935870BF3B4BFE769116841C0D286A74F59ECCFD5645693AC23F06B1"
    ;;
  arm64)
    triple=aarch64-linux-gnu
    loader=lib/ld-linux-aarch64.so.1
    packages="pool/main/g/glibc/libc6_2.31-13+deb11u11_arm64.deb 2455356 BAAA9AA184E2F21738C5819055E6740CC5B22F198E3F416E33F82B40FF6933D8
pool/main/g/glibc/libc6-dev_2.31-13+deb11u11_arm64.deb 2029884 28D478134722DCD4B0BD2045A199301D18713BF95947B9FCE66634E7AEACAB2E
pool/main/l/linux/linux-libc-dev_5.10.223-1_arm64.deb 1735984 8B6374A64412D33EAC61D74F77B8F932DA4B8A707EA8A614791E2A35B8917618
pool/main/g/gcc-10/libgcc-10-dev_10.2.1-6_arm64.deb 876396 80FC73D339ADA2E194175AFE83CD89014565242153B6E3C2128849D8817DA367
pool/main/g/gcc-10/libgcc-s1_10.2.1-6_arm64.deb 34572 E2FCDB378D3C1AD1BCB64D4FB6B37AAB44011152BECA12A4944F435A2582DF1F
pool/main/g/gcc-10/gcc-10-base_10.2.1-6_arm64.deb 201340 7D782BECE7B4A36BED045A7E17D17244CB8F7E4732466091B01412EBF215DEFB
pool/main/g/gcc-10/libstdc++-10-dev_10.2.1-6_arm64.deb 1703864 CEE7CA63613B50A8A51CC670DB385C7E6D1181B72C94148FC8B7992E4570782D
pool/main/g/gcc-10/libstdc++6_10.2.1-6_arm64.deb 450672 7869AA540CC46E9F3D4267D5BDE2AF0E5B429A820C1D6F1A4CFCCFE788C31890"
    ;;
  *) echo "--arch $arch: kpp's Linux sysroots are x86_64's and arm64's" >&2; exit 2 ;;
esac
if [ -n "$extra" ]; then
  [ -f "$extra" ] || { echo "--packages $extra: no such file" >&2; exit 2; }
  while IFS= read -r line || [ -n "$line" ]; do
    line=$(echo "${line%%#*}" | sed 's/^[[:space:]]*//; s/[[:space:]]*$//')
    [ -n "$line" ] || continue
    if ! echo "$line" | grep -Eq '^pool/[^[:space:]]+[[:space:]]+[0-9]+[[:space:]]+[0-9A-Fa-f]{64}$'; then
      echo "$extra: not \`pool/... SIZE SHA256\`: $line" >&2
      exit 2
    fi
    packages="$packages
$(echo "$line" | awk '{ print $1, $2, toupper($3) }')"
  done < "$extra"
fi
# (the stamp linux.ps1 writes for the same packages: a sysroot either made is the other's)
identity="Debian 11.11 $(echo "$packages" | awk '{ print $3 }' | tr '\n' ' ' | sed 's/ $//')"
out=${1:-$here/../../compiler/build/sysroots/linux-$arch}
mkdir -p "$out"
out=$(cd "$out" && pwd)
stamp="$out/kpp-sysroot.txt"
if [ -f "$stamp" ] && [ "$(tr -d '\r' < "$stamp")" = "$identity" ]; then echo "$out"; exit 0; fi
# (Only a directory this script or linux.ps1 made, one linux-from-wsl.sh made (a glibc sysroot: its libc.so.6
# and stdio.h, no stamp) or an empty one is cleared: a wrong OUT is refused.)
if [ ! -f "$stamp" ] && [ -n "$(ls -A "$out")" ] && ! { [ -e "$out/usr/lib/$triple/libc.so.6" ] && [ -e "$out/usr/include/stdio.h" ]; }; then
  echo "$out is not empty and is no sysroot this script made" >&2
  exit 1
fi
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
# The packages, each checked; a mirror that does not have one (bullseye moves to archive.debian.org) is passed over.
good() { [ -f "$1" ] && [ "$(wc -c < "$1")" -eq "$2" ] && [ "$(sha256sum "$1" | cut -d' ' -f1)" = "$(echo "$3" | tr A-F a-f)" ]; }
mkdir "$work/debs"
while read -r file size sha256; do
  deb="$work/debs/$(basename "$file")"
  for mirror in https://deb.debian.org/debian https://archive.debian.org/debian; do
    good "$deb" "$size" "$sha256" && break
    curl -fsSL --retry 3 --connect-timeout 30 --max-time 600 -o "$deb" "$mirror/$file" || true
  done
  good "$deb" "$size" "$sha256" || { echo "$file: no mirror gave the file of $size bytes and SHA-256 $sha256" >&2; exit 1; }
done <<EOF
$packages
EOF
find "$out" -mindepth 1 -delete
# Each package's data archive (an ar member, data.tar.xz), of which the trees a sysroot needs.
while read -r file size sha256; do
  deb="$work/debs/$(basename "$file")"
  data=$(ar t "$deb" | grep '^data\.tar') || { echo "$deb has no data archive" >&2; exit 1; }
  rm -f "$work/$data"
  (cd "$work" && ar x "$deb" "$data")
  trees=
  listing=$(tar -tf "$work/$data")
  for tree in ./lib ./lib64 ./usr/include ./usr/lib ./usr/share/doc; do
    if echo "$listing" | grep -q "^$tree/"; then trees="$trees $tree"; fi
  done
  [ -z "$trees" ] || tar -xf "$work/$data" -C "$out" $trees
done <<EOF
$packages
EOF
# (of the packages' documentation, their copyright files alone)
find "$out/usr/share/doc" -type f ! -name copyright -delete
# A link to an absolute path means Debian's own file: the same file in the sysroot.
find "$out" -type l | while read -r link; do
  target=$(readlink "$link")
  case $target in
    /*) ln -sfn "$(realpath -m --relative-to="$(dirname "$link")" "$out$target")" "$link" ;;
  esac
done
# Debian 11's libraries are in lib/ (its /usr is not merged yet): usr/lib/ links each one that it has not, where a
# merged-/usr system has them and where kpp's tools look (run_spec.py); the linker scripts (libc.so:
# /lib/<triple>/libc.so.6) still find theirs in lib/.
for library in "$out/lib/$triple"/*; do
  name=$(basename "$library")
  if [ ! -d "$library" ] && [ ! -e "$out/usr/lib/$triple/$name" ] && [ ! -L "$out/usr/lib/$triple/$name" ]; then
    ln -s "../../../lib/$triple/$name" "$out/usr/lib/$triple/$name"
  fi
done
for need in usr/lib/$triple/crt1.o usr/lib/$triple/crti.o usr/lib/$triple/libc.so usr/lib/$triple/libc_nonshared.a \
            usr/lib/$triple/libm.so lib/$triple/libc.so.6 usr/lib/$triple/libc.so.6 lib/$triple/libm.so.6 \
            lib/$triple/libgcc_s.so.1 $loader usr/lib/gcc/$triple/10/crtbegin.o usr/lib/gcc/$triple/10/libgcc.a \
            usr/lib/gcc/$triple/10/libgcc_eh.a usr/include/stdio.h usr/include/$triple/bits/types.h usr/include/linux/errno.h \
            usr/include/c++/10/vector usr/include/$triple/c++/10/bits/c++config.h usr/lib/gcc/$triple/10/libstdc++.a \
            usr/share/doc/libc6/copyright usr/share/doc/gcc-10-base/copyright usr/share/doc/linux-libc-dev/copyright; do
  if [ ! -s "$out/$need" ]; then echo "the sysroot has no $need" >&2; exit 1; fi
done
echo "$identity" > "$stamp"
echo "$out"

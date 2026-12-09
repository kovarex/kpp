#!/bin/sh
# Packages a kpp built on a Mac as kpp's macOS release for Apple Silicon (docs/build.md, "Installing"):
# build/release/kpp-<version>-macos-arm64/ with kpp (compiler/build/kpp), LICENSE.txt, stdlib/, projectlib/, libraries/
# (the official libraries: each one's tracked files), README.txt, NOTICE-toolchain.txt and the bundled toolchain, LLVM
# 19.1.7's clang, lld and llvm-ar (bin/) with clang's headers and the macOS runtimes kpp's programs link
# (lib/clang/19/), from LLVM's own macOS arm64 release (tools/sysroot/llvm-macos-toolchain.sh, pinned), which kpp
# takes before any other clang, as Windows' kpp takes its llvm-mingw; then build/release/kpp-<version>-macos-arm64.tar.xz.
# A Mac needs nothing else but Apple's SDK (the Command Line Tools or Xcode), which kpp asks xcrun for. The version and
# commit are kpp's own (kpp --version), never given by hand. Its check (tools/release/check-release-macos.sh) unpacks
# the tarball outside the repository and uses it as a Mac without Homebrew's LLVM would: PATH cut to the system's, no
# KPP_CLANG.
#   sh tools/release/package-macos.sh
set -eu
repository=$(cd "$(dirname "$0")/../.." && pwd)
compiler="$repository/compiler/build/kpp"
printed=$("$compiler" --version | head -n 1)
version=$(echo "$printed" | sed -n 's/^kpp \([0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\(+dirty\)\{0,1\}\), commit \([0-9a-f]\{40\}\)$/\1/p')
commit=$(echo "$printed" | sed -n 's/^kpp .*, commit \([0-9a-f]\{40\}\)$/\1/p')
[ -n "$version" ] && [ -n "$commit" ] || { echo "compiler/build/kpp has no version to package (kpp --version: $printed)"; exit 1; }
name="kpp-$version-macos-arm64"
out="$repository/build/release"
kpp="$out/$name"
echo "packaging kpp $version, commit $commit"
rm -rf "$kpp" "$out/$name.tar.xz"
mkdir -p "$kpp"
cp "$compiler" "$kpp/kpp"
# Apache 2.0's section 4(a): every copy carries the license.
cp "$repository/LICENSE" "$kpp/LICENSE.txt"
cp -R "$repository/stdlib" "$kpp/stdlib"
cp -R "$repository/projectlib" "$kpp/projectlib"
# kpp's documentation, which `kpp docs` prints from beside the compiler.
cp -R "$repository/docs" "$kpp/docs"
# The toolchain, its links kept as links (cp -R follows none).
toolchain=$(sh "$repository/tools/sysroot/llvm-macos-toolchain.sh" | tail -n 1)
cp -R "$toolchain/bin" "$kpp/bin"
mkdir -p "$kpp/lib"
cp -R "$toolchain/lib/clang" "$kpp/lib/clang"
# The official libraries: each one's tracked files (its tests and licence texts with it), no build/.
libraries=""
for dir in "$repository"/libraries/*/; do
  library=$(basename "$dir")
  [ -f "$dir/build.kpp" ] || continue
  git -C "$repository" ls-files -- "libraries/$library" | while read -r file; do
    mkdir -p "$kpp/$(dirname "$file")"
    cp "$repository/$file" "$kpp/$file"
  done
  libraries="$libraries${libraries:+, }$library"
done
cp "$repository/libraries/README.md" "$kpp/libraries/"
cat > "$kpp/NOTICE-toolchain.txt" <<EOF
The bundled toolchain (bin/, lib/clang/19/) is LLVM 19.1.7's, from LLVM's own release for macOS on Apple Silicon
(https://github.com/llvm/llvm-project/releases/tag/llvmorg-19.1.7, LLVM-19.1.7-macOS-ARM64.tar.xz), unchanged: clang,
lld and llvm-ar, clang's headers, and compiler-rt's builtins (libclang_rt.osx.a) and AddressSanitizer runtime
(libclang_rt.asan_osx_dynamic.dylib). Apache-2.0 WITH LLVM-exception, as kpp: LICENSE.txt.
EOF
cat > "$kpp/README.txt" <<EOF
kpp $version for macOS on Apple Silicon (commit $commit)

kpp builds kpp programs: \`kpp\` in a project's directory (its build.kpp), \`kpp new\` makes one,
\`kpp --run\` builds and runs it, \`kpp --test\` runs its tests. Put this directory on PATH, or run
./kpp from it. Documentation: https://github.com/kovarex/kpp/blob/master/docs/build.md

kpp brings its own toolchain (bin/ and lib/clang/: LLVM 19.1.7's clang, lld and llvm-ar,
NOTICE-toolchain.txt) and needs nothing else but Apple's macOS SDK: the Command Line Tools
(xcode-select --install) or Xcode, which kpp finds through xcrun. It runs on macOS 14 or later, and
its programs link only the system's own libraries. \`kpp --toolchain xcode\` compiles a project's C
libraries with Xcode's clang and links with Apple's linker instead, kpp's own code still with the
bundled clang (docs/build.md, "The toolchain").

This release is not signed or notarized yet: a copy downloaded by a web browser is quarantined, and
macOS will not run its programs (kpp, bin/clang-19, bin/lld, bin/llvm-ar) until they are allowed.
Allow the whole directory once in Terminal:
  xattr -dr com.apple.quarantine $name
A download by curl is not quarantined.

The official libraries are in libraries/ ($libraries; libraries/README.md): use("json") finds them
there when a project has no copy of its own.

Builds and code queries (\`kpp query\`, \`kpp --mcp\`) go through a compile server that keeps the program in memory,
and \`kpp --lsp\` is the language server, on a Mac as on Windows and Linux.

kpp and its libraries are licensed under the Apache License 2.0 with LLVM Exceptions: LICENSE.txt.
Third-party code keeps its own licence, its text beside it.
EOF
# xz in every core (bsdtar's own: a Mac has no xz command): 68.4 MB (the toolchain alone 64, which gzip makes 106). No extended
# attributes, and none of a Mac's AppleDouble ._ files for them (COPYFILE_DISABLE).
COPYFILE_DISABLE=1 tar -C "$out" --no-xattrs --options xz:threads=0 -cJf "$out/$name.tar.xz" "$name"
echo "built $out/$name.tar.xz ($(wc -c < "$out/$name.tar.xz" | tr -d ' ') bytes)" # (du -h said 80M for 68 MB on CI's APFS)

# The check, outside the repository, from the tarball.
smoke=$(mktemp -d)
trap 'rm -rf "$smoke"' EXIT
tar -C "$smoke" -xf "$out/$name.tar.xz"
sh "$repository/tools/release/check-release-macos.sh" "$smoke/$name" "$version" "$commit"
echo "package-macos: ALL PASSED ($name.tar.xz)"

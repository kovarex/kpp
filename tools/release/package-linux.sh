#!/bin/sh
# Packages a kpp built on Linux as kpp's Linux release for the machine's processor (docs/build.md,
# "Installing"): build/release/kpp-<version>-linux-<arch>/ (x86_64 or arm64) with kpp (compiler/build/kpp
# under the name users type), LICENSE.txt, stdlib/, projectlib/, libraries/ (the official libraries: each
# one's tracked files), README.txt and, for a kpp with TPDE in it, LICENSE-fadec.txt; then
# build/release/kpp-<version>-linux-<arch>.tar.gz. The version and commit are kpp's own (kpp --version), never
# given by hand. No toolchain inside: a Linux system's clang 19 and lld build a release and link, kpp's own back end
# a debug build where it has one (docs/compile-speed.md, "The back end"), clang otherwise
# (KPP_CLANG, else the clang on PATH; docs/design.md, "Stage 5, kpp on a Linux host").
# Its smoke test unpacks the tarball outside the repository and runs, there, kpp new and kpp --run
# (`Hello from kpp`), a project that uses kpp's own json library, and kpp --version (the package's
# stdlib and libraries named).
#   sh tools/release/package-linux.sh
set -eu
repository=$(cd "$(dirname "$0")/../.." && pwd)
compiler="$repository/compiler/build/kpp"
printed=$("$compiler" --version | head -n 1)
version=$(echo "$printed" | sed -n 's/^kpp \([0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\(+dirty\)\{0,1\}\), commit \([0-9a-f]\{40\}\)$/\1/p')
commit=$(echo "$printed" | sed -n 's/^kpp .*, commit \([0-9a-f]\{40\}\)$/\1/p')
[ -n "$version" ] && [ -n "$commit" ] || { echo "compiler/build/kpp has no version to package (kpp --version: $printed)"; exit 1; }
# (the processor kpp was built for and runs on: this machine's)
case $(uname -m) in
  x86_64 | amd64) arch=x86_64 triple=x86_64-unknown-linux-gnu processor=x86-64 ;;
  aarch64 | arm64) arch=arm64 triple=aarch64-unknown-linux-gnu processor=arm64 ;;
  *) echo "kpp's Linux release is for x86-64 and arm64, not this processor ($(uname -m))"; exit 1 ;;
esac
name="kpp-$version-linux-$arch"
out="$repository/build/release"
kpp="$out/$name"
echo "packaging kpp $version, commit $commit"
rm -rf "$kpp" "$out/$name.tar.gz"
mkdir -p "$kpp"
cp "$compiler" "$kpp/kpp"
strip "$kpp/kpp" 2>/dev/null || true
# Apache 2.0's section 4(a): every copy carries the license.
cp "$repository/LICENSE" "$kpp/LICENSE.txt"
# A kpp built with LLVM (CI's linux_build, the x86-64 release) has LLVM 19's back end and TPDE in it, and with TPDE
# its x86-64 encoder, fadec, whose BSD 3-Clause License asks that a binary carry its notice.
inside=""
case $("$compiler" --version | sed -n 's/^back end: //p') in
  *TPDE*)
    cp "$repository/compiler/third_party/tpde/deps/fadec/LICENSE" "$kpp/LICENSE-fadec.txt"
    inside="kpp compiles a debug build's modules itself, with LLVM 19's back end (Ubuntu's llvm-19-dev, https://llvm.org)
and TPDE (https://github.com/tpde2/tpde) built into it, both under Apache-2.0 WITH LLVM-exception, as kpp;
TPDE's x86-64 encoder fadec (https://github.com/aengelke/fadec) is under the BSD 3-Clause License:
LICENSE-fadec.txt.

" ;;
esac
cp -r "$repository/stdlib" "$kpp/stdlib"
cp -r "$repository/projectlib" "$kpp/projectlib"
# kpp's documentation, which `kpp docs` prints from beside the compiler.
cp -r "$repository/docs" "$kpp/docs"
# ThreadSanitizer's and AddressSanitizer's runtimes for Linux on this processor (--sanitize thread|address;
# docs/build.md, "Sanitizers"), LLVM 19.1.7's six files (12 MB) from LLVM's release (tools/sysroot/llvm-linux.sh),
# at their place in clang's resource directory beside kpp, which kpp prefers to its clang's: a clang without
# compiler-rt's sanitizers (llvm-mingw's, which Factorio's kpp CI links with) then links them too.
runtimes=$(sh "$repository/tools/sysroot/llvm-linux.sh" --arch $arch | tail -n 1)
mkdir -p "$kpp/lib/clang/19/lib/$triple"
cp "$runtimes"/libclang_rt.* "$kpp/lib/clang/19/lib/$triple/"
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
cat > "$kpp/README.txt" <<EOF
kpp $version for Linux $processor (commit $commit)

kpp builds kpp programs: \`kpp\` in a project's directory (its build.kpp), \`kpp new\` makes one,
\`kpp --run\` builds and runs it, \`kpp --test\` runs its tests. kpp needs clang 19 or later and lld
(Debian and Ubuntu: apt install clang-19 lld-19; then KPP_CLANG=/usr/bin/clang-19, or clang 19 as
the clang on PATH). Put this directory on PATH, or run ./kpp from it.
Documentation: https://github.com/kovarex/kpp/blob/master/docs/build.md

The official libraries are in libraries/ ($libraries; libraries/README.md): use("json") finds them
there when a project has no copy of its own.

lib/clang/19/lib/$triple/ holds ThreadSanitizer's and AddressSanitizer's runtimes
(--sanitize thread, --sanitize address), LLVM 19.1.7's compiler-rt from LLVM's Linux release for
this processor (https://github.com/llvm/llvm-project/releases/tag/llvmorg-19.1.7), unchanged:
Apache-2.0 WITH LLVM-exception, as kpp.

${inside}Builds and code queries (\`kpp query\`, \`kpp --mcp\`) go through a compile server that keeps the program in memory,
and \`kpp --lsp\` is the language server, on Linux as on Windows.

kpp and its libraries are licensed under the Apache License 2.0 with LLVM Exceptions: LICENSE.txt.
Third-party code keeps its own licence, its text beside it.
EOF
tar -C "$out" -czf "$out/$name.tar.gz" "$name"
echo "built $out/$name.tar.gz ($(du -h "$out/$name.tar.gz" | cut -f1))"

# The smoke test, outside the repository, from the tarball.
smoke=$(mktemp -d)
trap 'rm -rf "$smoke"' EXIT
tar -C "$smoke" -xzf "$out/$name.tar.gz"
installed="$smoke/$name/kpp"
mkdir "$smoke/hello" && cd "$smoke/hello"
"$installed" new > /dev/null
run=$("$installed" --run | tail -n 1)
[ "$run" = "Hello from kpp" ] || { echo "the packaged kpp did not build a new project: '$run'"; exit 1; }
echo "smoke test: kpp new and kpp --run: $run"
mkdir -p "$smoke/json/src" && cd "$smoke/json"
printf 'void build(Project& project)\n{\n  project.executable("app", {"src"});\n  project.use("json");\n}\n' > build.kpp
printf 'int main()\n{\n  std::println(json::parseJson("[1, 2]").size());\n  return 0;\n}\n' > src/main.kpp
run=$("$installed" --run | tail -n 1)
[ "$run" = "2" ] || { echo "the packaged kpp did not build a project using its json library: '$run'"; exit 1; }
echo "smoke test: a project using json: $run"
# ThreadSanitizer from the package's own runtime: a data race reported, exit code 66.
mkdir -p "$smoke/race/src" && cd "$smoke/race"
printf 'int counter = 0;\nvoid work() { counter = counter + 1; }\nint main()\n{\n  std::Thread thread(work);\n  counter = counter + 1;\n  thread.join();\n  return 0;\n}\n' > src/main.kpp
"$installed" --sanitize thread --exe race src/main.kpp > /dev/null
code=0
./race 2> race.log || code=$?
[ "$code" = 66 ] && grep -q "WARNING: ThreadSanitizer: data race" race.log || { echo "the packaged kpp's --sanitize thread did not report a data race (exit $code)"; cat race.log; exit 1; }
echo "smoke test: --sanitize thread reports a data race"
printed=$("$installed" --version)
echo "$printed"
echo "$printed" | grep -q "^kpp $version" && echo "$printed" | grep -q "^stdlib: $smoke/$name/stdlib\$" &&
  echo "$printed" | grep -q "^libraries: $smoke/$name/libraries ($libraries)\$" || { echo "kpp --version names another stdlib or libraries"; exit 1; }
"$installed" docs | grep -q "^build  *Building kpp programs\$" && "$installed" docs build installing | grep -qx "## Installing" ||
  { echo "kpp docs did not print the package's documentation"; exit 1; }
echo "smoke test: kpp docs lists the package's documentation and prints a section of it"
echo "package-linux: ALL PASSED ($name.tar.gz)"

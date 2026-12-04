#!/bin/sh
# Checks kpp's macOS release, unpacked in INSTALL, as a Mac user uses it (docs/build.md, "Installing"): with PATH cut to
# the system's own (/usr/bin:/bin:/usr/sbin:/sbin: Apple's xcrun, lipo and otool, no Homebrew) and no KPP_CLANG, so that
# nothing but the release's own toolchain can build. kpp and the toolchain's programs are Apple Silicon's, kpp runs on
# macOS 13.3 and later (its toolchain, LLVM's own build, on 14.0 and later); kpp --version names VERSION, COMMIT, the
# bundled toolchain and the stdlib and libraries beside kpp; a single file builds, linked by the bundled lld; kpp new's
# project builds and runs in debug and release, its program linking only the system's libraries; a project uses kpp's
# json library; --sanitize address reports a heap overflow, its runtime copied beside the program from the release; and
# --toolchain xcode builds with Xcode's clang and Apple's linker for what is not kpp code. Run by package-macos.sh on
# the tarball it made, and by release-check.yml on the published one. Its last line says ALL PASSED, or FAILED with
# the checks that failed (exit 1).
#   sh tools/release/check-release-macos.sh INSTALL VERSION [COMMIT]
set -u
install=$(cd "$1" && pwd -P)
version=$2
commit=${3:-}
kpp="$install/kpp"
PATH=/usr/bin:/bin:/usr/sbin:/sbin
export PATH
unset KPP_CLANG SDKROOT
work=$(mktemp -d)
work=$(cd "$work" && pwd -P)
# (the compile servers of its two projects stopped, in their directories, as kpp --stop-server does there)
trap 'for project in "$work/hello" "$work/json"; do [ -f "$project/build.kpp" ] && (cd "$project" && "$kpp" --stop-server > /dev/null 2>&1); done; rm -rf "$work"' EXIT
checks=0
failed=""
pass() { checks=$((checks + 1)); echo "ok: $1"; }
fail() { checks=$((checks + 1)); failed="$failed${failed:+; }$1"; echo "FAIL: $1"; }
# The oldest macOS a Mach-O file runs on: LC_BUILD_VERSION's minos.
minos() { otool -l "$1" | awk '$1 == "cmd" { build = ($2 == "LC_BUILD_VERSION") } build && $1 == "minos" { print $2; exit }'; }
echo "checking kpp $version${commit:+, commit $commit}, unpacked in $install"

for file in kpp bin/clang-19 bin/lld bin/llvm-ar; do
  archs=$(lipo -archs "$install/$file" 2>&1)
  case " $archs " in
    *" arm64 "*) pass "$file is for $archs" ;;
    *) fail "$file is not for arm64 ($archs)" ;;
  esac
done
[ "$(minos "$kpp")" = 13.3 ] && pass "kpp runs on macOS 13.3 and later" || fail "kpp runs on macOS $(minos "$kpp") and later, not 13.3 (compiler/CMakeLists.txt)"
[ "$(minos "$install/bin/clang-19")" = 14.0 ] && pass "the toolchain runs on macOS 14.0 and later" ||
  fail "bin/clang-19 runs on macOS $(minos "$install/bin/clang-19") and later, not 14.0 (README.txt says 14)"

printed=$("$kpp" --version 2>&1)
echo "$printed" | sed 's/^/  /'
echo "$printed" | grep -q "^kpp $version, commit ${commit:-[0-9a-f]*}\$" && pass "kpp --version: kpp $version" || fail "kpp --version names another version or commit than kpp $version${commit:+, commit $commit}"
echo "$printed" | grep -qxF "toolchain: $install/bin/clang (bundled: builds macos by default)" && pass "kpp --version names the bundled toolchain" ||
  fail "kpp --version does not name the bundled toolchain $install/bin/clang"
echo "$printed" | grep -qxF "stdlib: $install/stdlib" && pass "kpp --version names the release's stdlib" || fail "kpp --version names another stdlib than $install/stdlib"
echo "$printed" | grep -q "^libraries: $install/libraries (" && pass "kpp --version names the release's libraries" || fail "kpp --version names other libraries than $install/libraries"

# A single file, linked by the bundled lld (its line names the bundled clang and lld).
mkdir -p "$work/single" && cd "$work/single"
printf 'int main(int argc, char**)\n{\n  std::println("hello from macos ", argc);\n  return 3;\n}\n' > hello.kpp
out=$("$kpp" --exe hello hello.kpp 2>&1)
echo "$out" | grep -qxF "toolchain: $install/bin/clang (bundled, macos: links with lld)" && pass "a single file builds with the bundled clang and lld" ||
  { echo "$out" | tail -n 20; fail "a single file's build does not name the bundled clang and lld"; }
ran=$(./hello a b 2>&1)
code=$?
[ "$ran" = "hello from macos 3" ] && [ $code -eq 3 ] && pass "it runs: $ran (exit $code)" || fail "the single file printed '$ran' (exit $code), not 'hello from macos 3' (exit 3)"

# kpp new's project, in debug and release, through the compile server; its program links only the system's libraries.
cd "$work"
"$kpp" new hello > /dev/null 2>&1
if [ -f hello/src/main.kpp ]; then
  cd hello
  for configuration in debug release; do
    out=$("$kpp" hello "$configuration" --run 2> "$work/errors.txt")
    last=$(echo "$out" | tail -n 1)
    [ "$last" = "Hello from kpp" ] && pass "kpp new's project, $configuration: $last" ||
      { echo "$out" | tail -n 20; tail -n 20 "$work/errors.txt"; fail "kpp new's project, $configuration: '$last', not 'Hello from kpp'"; }
    libraries=$(otool -L "build/$configuration/hello" 2>&1 | tail -n +2 | awk '{ print $1 }' | tr '\n' ' ')
    foreign=$(echo "$libraries" | tr ' ' '\n' | grep -v -e '^$' -e '^/usr/lib/' -e '^/System/Library/')
    [ -n "$libraries" ] && [ -z "$foreign" ] && pass "its program links only the system's libraries: $libraries" ||
      fail "build/$configuration/hello links $libraries (not the system's: $foreign)"
  done
  cd "$work"
else
  fail "kpp new hello made no hello/src/main.kpp"
fi

# A project using kpp's own json library, which use("json") finds in the release's libraries/.
mkdir -p "$work/json/src" && cd "$work/json"
printf 'void build(Project& project)\n{\n  project.executable("app", {"src"});\n  project.use("json");\n}\n' > build.kpp
printf 'int main()\n{\n  std::println(json::parseJson("[1, 2]").size());\n  return 0;\n}\n' > src/main.kpp
out=$("$kpp" --run 2> "$work/errors.txt")
last=$(echo "$out" | tail -n 1)
[ "$last" = 2 ] && pass "a project using json: $last" || { echo "$out" | tail -n 20; tail -n 20 "$work/errors.txt"; fail "a project using json printed '$last', not 2"; }

# AddressSanitizer from the release's runtime, copied beside the program: a heap overflow reported (abort_on_error=0: the
# report and exit 1, not macOS's default abort, a crash report and the shell's "Abort trap: 6").
mkdir -p "$work/asan" && cd "$work/asan"
printf 'int main(int argc, char**)\n{\n  i32* values = new i32[4];\n  values[argc + 3] = 1;\n  delete[] values;\n  return 0;\n}\n' > overflow.kpp
out=$("$kpp" --sanitize address --exe overflow overflow.kpp 2>&1)
if [ -f overflow ] && [ -f libclang_rt.asan_osx_dynamic.dylib ]; then
  ASAN_OPTIONS=abort_on_error=0 ./overflow > asan.log 2>&1
  code=$?
  grep -q "ERROR: AddressSanitizer: heap-buffer-overflow" asan.log && [ $code -ne 0 ] && pass "--sanitize address reports a heap overflow (exit $code)" ||
    { tail -n 20 asan.log; fail "--sanitize address: exit $code, no heap-buffer-overflow reported"; }
else
  echo "$out" | tail -n 20
  fail "--sanitize address made no program with its runtime beside it"
fi

# --toolchain xcode: Xcode's clang and Apple's linker for what is not kpp code, kpp's own modules the bundled clang's.
mkdir -p "$work/xcode" && cd "$work/xcode"
printf 'int main()\n{\n  std::println("hello xcode");\n  return 0;\n}\n' > main.kpp
out=$("$kpp" --toolchain xcode --exe app main.kpp 2>&1)
echo "$out" | grep -q "^toolchain: $install/bin/clang (bundled, macos: links with Apple's linker through " && [ "$(./app 2>&1)" = "hello xcode" ] &&
  pass "--toolchain xcode: built with the bundled clang, linked by Apple's linker" || { echo "$out" | tail -n 20; fail "--toolchain xcode did not build with the bundled clang and Apple's linker"; }

cd "$work"
if [ -z "$failed" ]; then
  echo "check-release-macos: ALL PASSED ($checks checks)"
  exit 0
fi
echo "check-release-macos: FAILED ($failed)"
exit 1

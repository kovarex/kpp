#!/bin/bash
# Builds kpp in each checkout given, in ir-text's container image (CI's linux_build tools). One heavy job.
set -e
I=/home/kovarex/kpp-sandbox/scratch/ir-text
for d in "$@"; do
  d=$(realpath "$d"); C=$(realpath "$(git -C "$d" rev-parse --path-format=absolute --git-common-dir)")
  podman --root $I/podman --runroot $I/podman-run run --rm -v "$d:$d" -v "$C:$C:ro" -w "$d" kpp-linux-build bash -c '
    git config --global --add safe.directory "*"
    cmake -S compiler -B compiler/build -G Ninja -DCMAKE_C_COMPILER=clang-19 -DCMAKE_CXX_COMPILER=clang++-19 -DCMAKE_BUILD_TYPE=Release "-DCMAKE_EXE_LINKER_FLAGS=-static-libstdc++ -static-libgcc" -DKPP_LLVM_DIR=/usr/lib/llvm-19 &&
    cmake --build compiler/build -j32'
  "$d/compiler/build/kpp" --version | head -1
done

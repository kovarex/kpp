#!/bin/bash
# Builds kpp in a checkout: build-kpp.sh CHECKOUT (CMake with Unix Makefiles, clang, Release, as the first build here)
set -u
cd $1/compiler
if [ ! -f build/CMakeCache.txt ]; then
  cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=/usr/bin/clang -DCMAKE_CXX_COMPILER=/usr/bin/clang++ "-DCMAKE_CXX_FLAGS=-include climits" > build-cmake.log 2>&1 || { tail -20 build-cmake.log; exit 1; }
fi
make -C build -j32 kpp > build.log 2>&1
code=$?
tail -3 build.log
exit $code

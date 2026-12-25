cmake_minimum_required(VERSION 3.25)
# The oldest macOS a Mac's kpp runs on (docs/build.md, "Installing"): without one Apple's clang builds for its
# SDK's version (15.5 on CI's macos-15 runner), and kpp's macOS release would refuse every older Mac. 13.3 is the
# oldest whose libc++ has all kpp uses (floating-point std::to_chars: TypeTable.cpp, Codegen/Operators.cpp).
# Before project(), which reads it; ignored off Apple; -DCMAKE_OSX_DEPLOYMENT_TARGET or MACOSX_DEPLOYMENT_TARGET
# names another.
if (NOT DEFINED ENV{MACOSX_DEPLOYMENT_TARGET})
  set(CMAKE_OSX_DEPLOYMENT_TARGET 13.3 CACHE STRING "The oldest macOS kpp runs on")
endif()
project(kpp C CXX)

# clang before 19 miscompiles kpp when it optimizes: in a file that defines a thread_local of its own beside one of a
# header's `inline thread_local` variables (Interpreter.cpp's beside GlobalScopeImpl.hpp's recentUses), it calls the
# file's TLS initialization through the header variable's weak alias (_ZTH10recentUses), which the linker may take
# from another file, so the file's own thread_locals are used unconstructed (a compile server's SIGFPE in an empty
# unordered_map's insert). clang 19 calls the file's own function.
if (CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 19)
  message(FATAL_ERROR "kpp is built with clang 19 or later, not clang ${CMAKE_CXX_COMPILER_VERSION}, which miscompiles "
    "its thread_local variables: -DCMAKE_C_COMPILER=clang-19 -DCMAKE_CXX_COMPILER=clang++-19")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# -std=c++20, not gnu++20: GNU's dialect defines `linux` and `unix` as macros (1), and the converter
# has variables of those names (the Linux build on ubuntu, 2026-11-06).
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if (NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_executable(kpp
  src/main.cpp
  src/allocator.c
  src/allocator.cpp
  src/Driver/BodyGraft.cpp
  src/Driver/CImport.cpp
  src/Driver/Compile.cpp
  src/Driver/ConfigConstants.cpp
  src/Driver/FrontEnd.cpp
  src/Driver/Link.cpp
  src/Driver/LinePatch.cpp
  src/Driver/ModuleCompile.cpp
  src/Driver/Options.cpp
  src/Driver/Profile.cpp
  src/Driver/Runtime.cpp
  src/Driver/ThreadSanitizer.cpp
  src/convert.cpp
  src/cppwriter.cpp
  src/format.cpp
  src/fix.cpp
  src/lexer.cpp
  src/SymbolTable.cpp
  src/parser.cpp
  src/resolver.cpp
  src/Resolver/Walker.cpp
  src/Resolver/FlowChecks.cpp
  src/Resolver/ReturnedReferences.cpp
  src/Resolver/PrettyFunction.cpp
  src/Resolver/Lookup.cpp
  src/Resolver/AudienceLists.cpp
  src/Resolver/InstanceTasks.cpp
  src/Resolver/AccessChecker.cpp
  src/Resolver/ByteLayout.cpp
  src/Resolver/TypeOfAst.cpp
  src/Resolver/Indexer.cpp
  src/Resolver/GlobalScope.cpp
  src/Resolver/OverloadResolution.cpp
  src/Resolver/Instantiation.cpp
  src/Resolver/Interpreter.cpp
  src/TypeTable.cpp
  src/Codegen/CCallingConvention.cpp
  src/Codegen/Calls.cpp
  src/Codegen/ClassMetadata.cpp
  src/Codegen/CodegenSession.cpp
  src/Codegen/ConstantData.cpp
  src/Codegen/Constants.cpp
  src/Codegen/ControlFlow.cpp
  src/Codegen/CoverageProbes.cpp
  src/Codegen/DebugInfo.cpp
  src/Codegen/Diagnostics.cpp
  src/Codegen/EmitterNames.cpp
  src/Codegen/Exceptions.cpp
  src/Codegen/Expressions.cpp
  src/Codegen/FoldInstances.cpp
  src/Codegen/FunctionDefinitions.cpp
  src/Codegen/Functions.cpp
  src/Codegen/InlineAsm.cpp
  src/Codegen/ItaniumExceptions.cpp
  src/Codegen/Lambdas.cpp
  src/Codegen/Layout.cpp
  src/Codegen/Operators.cpp
  src/Codegen/ParameterPacks.cpp
  src/Codegen/Scopes.cpp
  src/Codegen/SseBuiltins.cpp
  src/Codegen/Statements.cpp
  src/Codegen/TypedUnions.cpp
  src/Codegen/Values.cpp
  src/consteval.cpp
  src/instance.cpp
  src/source.cpp
  src/config.cpp
  src/server.cpp
  src/lsp.cpp
  src/natvis.cpp
  src/run.cpp
  src/host.cpp
  src/elfinplace.cpp
  src/generate.cpp
  src/packages.cpp
  src/Project/Project.cpp
  src/Project/Describe.cpp
  src/Project/DescribeFile.cpp
  src/Project/Build.cpp
  src/Project/CLibraryBuild.cpp
  src/Project/IdeProjects.cpp
  src/Project/Measure.cpp
  src/Project/Menu.cpp
  src/Project/Release.cpp
  src/Project/Registry.cpp
  src/Project/Https.cpp
  src/Project/Login.cpp
  src/Project/Store.cpp
  src/Project/Copies.cpp
  src/Project/Licenses.cpp
  src/Project/TextDiff.cpp
  src/Project/Steps.cpp
  src/Project/UserSettings.cpp
  src/tests.cpp
  src/coverage.cpp
  src/Ast/AstWalk.cpp
  src/version.cpp
  src/backend.cpp
  src/coffmerge.cpp
  src/irreader.cpp
)
target_include_directories(kpp PRIVATE src)

# ThreadSanitizer's runtime for Windows x86-64 and Visual Studio's toolchain (tsan/build.py), beside kpp, which links it
# for --sanitize thread. The one for windows-gnu needs llvm-mingw's clang: the release's packaging builds it.
if (MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
  find_package(Python3 COMPONENTS Interpreter)
  if (Python3_FOUND)
    get_filename_component(kpp_clang_directory "${CMAKE_CXX_COMPILER}" DIRECTORY)
    set(kpp_tsan_library "${CMAKE_CURRENT_BINARY_DIR}/lib/clang/19/lib/windows/kpp_tsan-x86_64.lib")
    file(GLOB kpp_tsan_own CONFIGURE_DEPENDS tsan/*.cpp tsan/*.h tsan/build.py)
    file(GLOB_RECURSE kpp_tsan_llvm CONFIGURE_DEPENDS third_party/tsan/lib/*)
    add_custom_command(OUTPUT "${kpp_tsan_library}"
      COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tsan/build.py" --clang "${kpp_clang_directory}/clang.exe"
              --out "${CMAKE_CURRENT_BINARY_DIR}/lib/clang/19/lib/windows"
      DEPENDS ${kpp_tsan_own} ${kpp_tsan_llvm}
      COMMENT "ThreadSanitizer's runtime" VERBATIM)
    add_custom_target(kpp_tsan ALL DEPENDS "${kpp_tsan_library}")
  else()
    message(WARNING "no Python: kpp is built without ThreadSanitizer's runtime for Windows, so --sanitize thread is refused")
  endif()
endif()

# kpp's allocator (src/allocator.c, docs/build.md "The allocator"): rpmalloc 1.4.5, vendored in
# third_party/rpmalloc, is malloc for the whole process on every host; kpp --version checks it. Its
# source is rpmalloc's own, warnings and all. On Windows only the static C runtime lets an
# executable replace malloc (the DLL's own allocations would stay on the Windows heap), so kpp is
# built with it, with LLVM or without.
if (MSVC)
  set_source_files_properties(src/allocator.c PROPERTIES COMPILE_OPTIONS "/W0;/WX-")
  set_property(TARGET kpp PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
else()
  set_source_files_properties(src/allocator.c PROPERTIES COMPILE_OPTIONS "-w")
endif()

# kpp's version (docs/build.md, "Versions"): version.cmake runs at every build and rewrites
# generated/version.hpp only when the version or the commit changed, so only version.cpp recompiles.
add_custom_target(kpp_version
  COMMAND "${CMAKE_COMMAND}" "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}/.." "-DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/generated/version.hpp"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/version.cmake"
  BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/generated/version.hpp"
  COMMENT "kpp's version")
add_dependencies(kpp kpp_version)
target_include_directories(kpp PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
if (MSVC)
  # Warnings are errors, so the build stays at none. Two are off: `T{a, b}` leaving the later
  # fields to their defaults is the code's aggregate style, and `a || b && c` reads as `a + b * c`.
  target_compile_options(kpp PRIVATE /W4 /WX /EHsc)
  if (CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    target_compile_options(kpp PRIVATE -Wno-missing-field-initializers -Wno-logical-op-parentheses)
  endif()
  target_compile_definitions(kpp PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
  # 1 GB reserved, committed as used: the main thread's and every thread's default (host::compilerStack).
  target_link_options(kpp PRIVATE /STACK:1073741824)
else()
  # A POSIX host (design.md, "Targets and hosts", 5): clang or g++ with libstdc++, POSIX threads; the
  # main thread's stack is the system's (8 MB on Linux): main.cpp runs the compiler on a thread of
  # host::compilerStack, every other thread's default (host::useCompilerStackForThreads).
  find_package(Threads REQUIRED)
  target_link_libraries(kpp PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
  # -rdynamic: the compile server's crash report names each frame's function (dladdr reads the
  # dynamic symbol table; server.cpp's crashLogged).
  target_link_options(kpp PRIVATE -rdynamic)
endif()

# LLVM's back end inside kpp (src/backend.cpp, docs/compile-speed.md, "The back end"): KPP_LLVM_DIR names
# LLVM 19's lib and include: on Windows the official clang+llvm-19.1.7 release, as compiler/llvm.ps1 unpacks
# it; on Linux the distribution's LLVM 19 (Ubuntu's llvm-19-dev: /usr/lib/llvm-19; the official release's
# static libraries are LLVM bitcode, for its own ThinLTO, which no other linker takes). Without it kpp runs
# clang per module.
set(KPP_LLVM_DIR "" CACHE PATH "LLVM (lib and include) for the in-process back end; empty: none")
if (KPP_LLVM_DIR AND WIN32)
  # The release's static libraries (not its DLLs' import libraries: LLVM-C, LTO, Remarks); the linker
  # takes what the back end uses. (Its CMake package names its tools in bin\, which kpp needs not.)
  file(GLOB kpp_llvm_libs "${KPP_LLVM_DIR}/lib/LLVM*.lib")
  list(FILTER kpp_llvm_libs EXCLUDE REGEX "LLVM-C[.]lib$")
  target_include_directories(kpp SYSTEM PRIVATE "${KPP_LLVM_DIR}/include")
  target_compile_definitions(kpp PRIVATE KPP_WITH_LLVM)
  target_sources(kpp PRIVATE src/coffmergecv.cpp)
  # (The release's libraries are built against the static C runtime, /MT, as kpp is: above.)
  set(kpp_llvm_system_libs psapi shell32 ole32 uuid advapi32 ws2_32 ntdll)
  target_link_libraries(kpp PRIVATE ${kpp_llvm_libs} ${kpp_llvm_system_libs})
  if (MSVC)
    # (LLVM's headers are not warning-free at /W4.)
    set_source_files_properties(src/backend.cpp src/irreader.cpp src/cppwriter.cpp src/coffmergecv.cpp PROPERTIES COMPILE_OPTIONS "/W0;/WX-")
  endif()
elseif (KPP_LLVM_DIR)
  # Linux: LLVM's static libraries, in one group (their order: each other's), with what LLVM's Support
  # links (zlib and zstd, statically, so that kpp needs no library the system may lack). (Not its CMake
  # package, which wants the whole of LLVM's install.) kpp's files that derive from LLVM's classes compile
  # without RTTI, as LLVM's default build does: then they need no typeinfo of LLVM's classes, which an LLVM
  # built so has not (Ubuntu's has it).
  file(GLOB kpp_llvm_libs "${KPP_LLVM_DIR}/lib/libLLVM*.a")
  target_include_directories(kpp SYSTEM PRIVATE "${KPP_LLVM_DIR}/include")
  target_compile_definitions(kpp PRIVATE KPP_WITH_LLVM)
  target_sources(kpp PRIVATE src/coffmergecv.cpp)
  target_link_libraries(kpp PRIVATE -Wl,--start-group ${kpp_llvm_libs} -Wl,--end-group -l:libzstd.a -l:libz.a rt m)
  set(kpp_llvm_system_libs -l:libzstd.a -l:libz.a Threads::Threads ${CMAKE_DL_LIBS} rt m)
  set_source_files_properties(src/backend.cpp src/irreader.cpp src/cppwriter.cpp src/coffmergecv.cpp PROPERTIES COMPILE_OPTIONS "-fno-rtti")
endif()
# TPDE (third_party/tpde), the back end KPP_BACKEND=tpde selects, in a kpp with LLVM on an x86-64 host, Linux's or
# Windows': it writes x86-64 ELF and COFF.
if (KPP_LLVM_DIR AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
  include(third_party/tpde/tpde.cmake)
  # kir (src/Kir): kpp's own reading of its module texts, which TPDE compiles from (tpde-kir) without LLVM's module.
  set(kpp_kir_sources src/Kir/Kir.cpp src/Kir/KirReader.cpp src/Kir/KirDebug.cpp src/Kir/KirDwarf.cpp src/Kir/KirCodeView.cpp src/Kir/KirSlice.cpp src/Kir/KirVerify.cpp)
  target_sources(kpp PRIVATE src/elfmerge.cpp src/elfplaces.cpp src/tpdedwarf.cpp ${kpp_kir_sources})
  if (NOT MSVC)
    set_source_files_properties(src/tpdedwarf.cpp ${kpp_kir_sources} PROPERTIES COMPILE_OPTIONS "-fno-rtti")
  endif()
  target_compile_definitions(kpp PRIVATE KPP_WITH_TPDE)
  target_link_libraries(kpp PRIVATE kpp_tpde_llvm kpp_tpde_kir)
endif()

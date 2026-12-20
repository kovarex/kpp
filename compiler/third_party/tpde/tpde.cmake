# TPDE inside kpp (README.md): the back end KPP_BACKEND=tpde selects for a Linux x86-64 debug build
# (src/backend.cpp), in a kpp built on Linux or Windows. Included by compiler/CMakeLists.txt with LLVM (KPP_LLVM_DIR,
# kpp_llvm_libs, kpp_llvm_system_libs) set up:
# TPDE compiles LLVM's modules, and its encoders are generated at build time from LLVM's own code
# generation, as TPDE's build does:
#   fadec's encoder tables   parseinstrs.py (Python 3) from instrs.txt
#   tpde_encodegen           a build tool, linked with LLVM
#   encode_template_x64.hpp  tpde_encodegen on encode_template.c, compiled to bitcode by LLVM's clang
# TPDE's own warnings are not kpp's to fix: its files compile with none (clang-cl's /w, clang's -w), and its headers are
# system headers to kpp's files. On Windows its libraries and the build tool use the static C runtime, as kpp and LLVM's
# release do (/MT), and its files keep RTTI, as kpp's (Linux's tpde-kir has none, as LLVM's own build).
set(kpp_tpde "${CMAKE_CURRENT_SOURCE_DIR}/third_party/tpde")
set(kpp_tpde_generated "${CMAKE_CURRENT_BINARY_DIR}/tpde")
file(MAKE_DIRECTORY "${kpp_tpde_generated}")
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
if (MSVC)
  set(kpp_tpde_options /w)
  set(kpp_tpde_kir_options /w)
else()
  set(kpp_tpde_options -w)
  set(kpp_tpde_kir_options -w -fno-rtti)
endif()

# The clang of LLVM's own version: the bitcode tpde_encodegen reads must be its LLVM's. On Windows the release's
# bin\clang.exe, with its lib\clang\19\include (compiler\llvm.ps1 unpacks both), not Visual Studio's clang.
if (WIN32)
  find_program(KPP_TPDE_CLANG NAMES clang PATHS "${KPP_LLVM_DIR}/bin" NO_DEFAULT_PATH NO_CACHE REQUIRED)
else()
  find_program(KPP_TPDE_CLANG NAMES clang clang-19 HINTS "${KPP_LLVM_DIR}/bin" NO_CACHE REQUIRED)
endif()

add_custom_command(
  OUTPUT "${kpp_tpde_generated}/fadec-encode2-public.inc" "${kpp_tpde_generated}/fadec-encode2-private.inc"
  COMMAND "${Python3_EXECUTABLE}" "${kpp_tpde}/deps/fadec/parseinstrs.py" encode2 "${kpp_tpde}/deps/fadec/instrs.txt"
          "${kpp_tpde_generated}/fadec-encode2-public.inc" "${kpp_tpde_generated}/fadec-encode2-private.inc" --64
  DEPENDS "${kpp_tpde}/deps/fadec/parseinstrs.py" "${kpp_tpde}/deps/fadec/instrs.txt"
  COMMENT "fadec's encoder tables")
add_library(kpp_fadec STATIC "${kpp_tpde}/deps/fadec/encode2.c"
            "${kpp_tpde_generated}/fadec-encode2-public.inc" "${kpp_tpde_generated}/fadec-encode2-private.inc")
target_include_directories(kpp_fadec SYSTEM PUBLIC "${kpp_tpde}/deps/fadec" "${kpp_tpde_generated}")
set_target_properties(kpp_fadec PROPERTIES C_STANDARD 11)
target_compile_options(kpp_fadec PRIVATE ${kpp_tpde_options})

add_library(kpp_tpde STATIC
  "${kpp_tpde}/tpde/src/Assembler.cpp"
  "${kpp_tpde}/tpde/src/AssemblerElf.cpp"
  "${kpp_tpde}/tpde/src/AssemblerCoff.cpp"
  "${kpp_tpde}/tpde/src/base.cpp"
  "${kpp_tpde}/tpde/src/ElfMapper.cpp"
  "${kpp_tpde}/tpde/src/FunctionWriter.cpp"
  "${kpp_tpde}/tpde/src/StringTable.cpp"
  "${kpp_tpde}/tpde/src/ValueAssignment.cpp"
  "${kpp_tpde}/tpde/src/util/SmallVector.cpp"
  "${kpp_tpde}/tpde/src/x64/FunctionWriterX64.cpp")
target_include_directories(kpp_tpde SYSTEM PUBLIC "${kpp_tpde}/tpde/include")
target_compile_definitions(kpp_tpde PUBLIC TPDE_ARCH_X86_64)
target_link_libraries(kpp_tpde PUBLIC kpp_fadec)
target_compile_options(kpp_tpde PRIVATE ${kpp_tpde_options})

add_executable(kpp_tpde_encodegen
  "${kpp_tpde}/tpde-encodegen/src/main.cpp"
  "${kpp_tpde}/tpde-encodegen/src/encode_gen.cpp"
  "${kpp_tpde}/tpde-encodegen/src/x64/Target.cpp"
  "${kpp_tpde}/tpde-encodegen/src/arm64/Target.cpp")
target_include_directories(kpp_tpde_encodegen PRIVATE "${kpp_tpde}/tpde-encodegen/src")
target_include_directories(kpp_tpde_encodegen SYSTEM PRIVATE "${KPP_LLVM_DIR}/include")
target_compile_definitions(kpp_tpde_encodegen PRIVATE TPDE_ARCH_X86_64)
target_compile_options(kpp_tpde_encodegen PRIVATE ${kpp_tpde_options})
if (WIN32)
  target_link_libraries(kpp_tpde_encodegen PRIVATE ${kpp_llvm_libs} ${kpp_llvm_system_libs})
else()
  target_link_libraries(kpp_tpde_encodegen PRIVATE -Wl,--start-group ${kpp_llvm_libs} -Wl,--end-group ${kpp_llvm_system_libs})
endif()

add_custom_command(
  OUTPUT "${kpp_tpde_generated}/encode_template_x64.bc"
  COMMAND "${KPP_TPDE_CLANG}" -c -emit-llvm -ffreestanding -fcf-protection=none -O3 -fomit-frame-pointer -fno-math-errno
          --target=x86_64-linux -march=x86-64-v4 -o "${kpp_tpde_generated}/encode_template_x64.bc"
          "${kpp_tpde}/tpde-llvm/src/encode_template.c"
  DEPENDS "${kpp_tpde}/tpde-llvm/src/encode_template.c"
  COMMENT "TPDE's encoder templates, as LLVM bitcode")
add_custom_command(
  OUTPUT "${kpp_tpde_generated}/encode_template_x64.hpp"
  COMMAND kpp_tpde_encodegen -o "${kpp_tpde_generated}/encode_template_x64.hpp"
          "${kpp_tpde_generated}/encode_template_x64.bc" "${kpp_tpde}/tpde-llvm/src/encode_template.ll"
  DEPENDS kpp_tpde_encodegen "${kpp_tpde_generated}/encode_template_x64.bc" "${kpp_tpde}/tpde-llvm/src/encode_template.ll"
  COMMENT "TPDE's encoders")

add_library(kpp_tpde_llvm STATIC
  "${kpp_tpde}/tpde-llvm/src/JITMapper.cpp"
  "${kpp_tpde}/tpde-llvm/src/LLVMAdaptor.cpp"
  "${kpp_tpde}/tpde-llvm/src/LLVMCompiler.cpp"
  "${kpp_tpde}/tpde-llvm/src/x64/LLVMCompilerX64.cpp"
  "${kpp_tpde_generated}/encode_template_x64.hpp")
target_include_directories(kpp_tpde_llvm SYSTEM PUBLIC "${kpp_tpde}/tpde-llvm/include")
target_include_directories(kpp_tpde_llvm PRIVATE "${kpp_tpde}/tpde-llvm/src" "${kpp_tpde_generated}")
target_include_directories(kpp_tpde_llvm SYSTEM PRIVATE "${KPP_LLVM_DIR}/include")
target_compile_definitions(kpp_tpde_llvm PRIVATE TPDE_LLVM_X64)
target_compile_options(kpp_tpde_llvm PRIVATE ${kpp_tpde_options})
target_link_libraries(kpp_tpde_llvm PUBLIC kpp_tpde)

# tpde-kir (README.md): tpde-llvm over kir, kpp's own reading of its module texts (src/Kir), with the same encoders.
add_library(kpp_tpde_kir STATIC
  "${kpp_tpde}/tpde-kir/src/KirAdaptor.cpp"
  "${kpp_tpde}/tpde-kir/src/KirCompiler.cpp"
  "${kpp_tpde}/tpde-kir/src/KirFuncletLayout.cpp"
  "${kpp_tpde}/tpde-kir/src/x64/KirCompilerX64.cpp"
  "${kpp_tpde}/tpde-kir/src/x64/KirCompilerX64Coff.cpp"
  "${kpp_tpde_generated}/encode_template_x64.hpp")
target_include_directories(kpp_tpde_kir SYSTEM PUBLIC "${kpp_tpde}/tpde-kir/include")
target_include_directories(kpp_tpde_kir PRIVATE "${kpp_tpde}/tpde-kir/src" "${kpp_tpde_generated}" "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_include_directories(kpp_tpde_kir SYSTEM PRIVATE "${KPP_LLVM_DIR}/include")
target_compile_options(kpp_tpde_kir PRIVATE ${kpp_tpde_kir_options})
target_link_libraries(kpp_tpde_kir PUBLIC kpp_tpde)

if (MSVC)
  set_property(TARGET kpp_fadec kpp_tpde kpp_tpde_encodegen kpp_tpde_llvm kpp_tpde_kir PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
endif()

# irreplay and irscan: what building kpp's IR through LLVM's API costs against parsing its text, and the
# floor of a text reader. Measurement tools, not part of kpp.
#   Windows (the LLVM kpp links, compiler\llvm.ps1):
#     cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang-cl -DKPP_LLVM_DIR=<llvm.ps1's directory>
#   Linux (a distribution's LLVM 19):
#     cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release -DLLVM_DIR=/usr/lib/llvm-19/lib/cmake/llvm
cmake_minimum_required(VERSION 3.20)
project(irtools CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded") # (LLVM's release libraries are /MT, as kpp is)
add_executable(irscan irscan.cpp)
add_executable(irreplay irreplay.cpp)
set(KPP_LLVM_DIR "" CACHE PATH "the official clang+llvm 19.1.7 release's lib and include, as compiler/llvm.ps1 unpacks them")
if (KPP_LLVM_DIR)
  file(GLOB llvm_libs "${KPP_LLVM_DIR}/lib/LLVM*.lib")
  list(FILTER llvm_libs EXCLUDE REGEX "LLVM-C[.]lib$")
  target_include_directories(irreplay PRIVATE "${KPP_LLVM_DIR}/include")
  target_link_libraries(irreplay PRIVATE ${llvm_libs} psapi shell32 ole32 uuid advapi32 ws2_32 ntdll)
  if (MSVC)
    target_compile_options(irreplay PRIVATE /W0 /EHsc)
  endif()
else()
  find_package(LLVM 19.1 REQUIRED CONFIG)
  target_include_directories(irreplay PRIVATE ${LLVM_INCLUDE_DIRS})
  target_compile_definitions(irreplay PRIVATE ${LLVM_DEFINITIONS})
  llvm_map_components_to_libnames(llvm_libs core irreader bitreader bitwriter passes target analysis support
    x86codegen x86asmparser x86desc x86info aarch64codegen aarch64asmparser aarch64desc aarch64info)
  target_link_libraries(irreplay PRIVATE ${llvm_libs})
endif()

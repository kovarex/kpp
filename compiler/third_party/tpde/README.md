# TPDE

The back end of a debug build for Linux x86-64 in a kpp built with LLVM (docs/compile-speed.md): TPDE compiles an LLVM
module's functions in one pass over the IR, LLVM the functions TPDE does not take, and kpp merges the two objects
(src/backend.cpp, src/elfmerge.cpp) and writes the DWARF of TPDE's functions (src/tpdedwarf.cpp). tpde.cmake builds it
into an x86-64 kpp built with LLVM (CMake's KPP_LLVM_DIR), on Linux (clang) or Windows (clang-cl, the static C runtime).

- Source: https://github.com/tpde2/tpde, commit 050927ee81dc11a9e599fa2524ff0eef16daf51a (2026-11-13), with LLVM 19
  taken again: upstream's cf320d04 (2026-11-04) dropped LLVM 19 to 21, and here it is reverted (but for its patches
  of clang and flang, which put TPDE in their drivers), with what later LLVMs added (the ptrtoaddr instruction, the
  intrinsics llvm.atan2, llvm.modf, llvm.minimumnum and llvm.maximumnum) compiled only where the LLVM has it. Its
  x86-64 encoder, fadec: https://github.com/aengelke/fadec, commit 3994d89500985491b1a7ccc17827a22058b3de49
  (2025-08-21), TPDE's submodule deps/fadec.
- Kept: tpde/ (the framework: src, include), tpde-llvm/ (the LLVM compiler: src, include), tpde-encodegen/src (the build
  tool that makes the encoders), fadec's encoder (deps/fadec: encode2.c, fadec-enc2.h, instrs.txt, parseinstrs.py,
  LICENSE, README.md), LICENSES/ and CREDITS. Not kept: tests, tools, docs, the other submodules (spdlog, args, disarm),
  TPDE's own CMake files (tpde.cmake replaces them).
- Licence: TPDE under the Apache License 2.0 with LLVM Exceptions, as kpp (LICENSES/), CREDITS naming its
  contributors; fadec under the BSD 3-Clause License, Copyright (c) 2018, Alexis Engelke (deps/fadec/LICENSE).
- kpp's changes, each marked `kpp` where it is:
  - Debug information: hooks in tpde/include/tpde/CompilerBase.hpp and x64/CompilerX64.hpp (a static alloca's frame
    offset, where the epilogue starts, where the function ended up and the prologue bytes removed after its body), and
    in tpde-llvm/src/LLVMCompilerBase.hpp a row of a line table where an instruction's location changes, given to
    `LLVMCompiler::debug_writer` (tpde-llvm/include/tpde-llvm/LLVMCompiler.hpp's DebugWriter, src/tpdedwarf.cpp's).
  - `LLVMCompiler::failed_functions`: the functions compile_to_elf could not compile, which kpp gives to LLVM.
  - `LLVMCompiler::function_sections`: a section of its own for each function and global variable, as clang's
    -ffunction-sections -fdata-sections, so that the linker drops those nothing uses.
  - Exceptions: `catch (...)`'s type, `ptr null`, is the type table's null entry (it was taken for a global); a type
    info no landing pad compiled before names gets its entry in the table (tpde/src/FunctionWriter.cpp: an assert).
  - Global constructors and destructors of one priority run in their list's order, as LLVM's (a stable sort).
  - An alias of a function is a function's symbol (STT_FUNC), as LLVM writes it, not a data object's.
  - Inline assembly `nop` and `pause` (a spin loop's hint), beside the empty one and `int3`, which TPDE takes; a
    function with any other inline assembly goes to LLVM (src/backend.cpp's beyondTpde).
  - x86-64 alone: tpde-llvm/src/LLVMCompiler.cpp includes an architecture's compiler under its TPDE_ARCH_ macro,
    tpde/src/ElfMapper.cpp uses disarm only on AArch64.
  - A Windows host: tpde/src/ElfMapper.cpp includes unistd.h only where it maps an object (`__unix__`); elsewhere its
    mapper is TPDE's own stand-in, which maps nothing (kpp uses no JIT). MSVC's standard library includes fewer of its
    headers from one another than libstdc++ and libc++: tpde/include/tpde/base.hpp, which every file of tpde,
    tpde-llvm and tpde-kir includes, includes the ones they use, and the few files that do not include it and
    tpde-encodegen's include theirs. tpde-encodegen/src/encode_gen.cpp gives APInt its value as uint64_t (clang-cl
    takes `false` for a null pointer too, so the constructor of words fit as well).
- tpde-kir/ is kpp's: tpde-llvm (src, include) compiling kpp's own IR (src/Kir/, kir) instead of an LLVM module, its
  `llvm::` IR classes `kir::`'s of the same names and members, LLVM 19's branches alone. Where it does what tpde-llvm
  does another way, the code is marked `kpp`: a value's number kept in kir's instruction (no lookup tables), a global's
  index by its kind, a constant expression's instructions counting their uses as LLVM's use lists would, the offsets
  of a global initializer folded as LLVM's ConstantFoldConstant folds them, a thread-local global found where it is
  used, two constants compared by their values where tpde-llvm compares LLVM's one object of each (a funnel shift of a
  value with itself is a rotate), no JIT. A change to tpde-llvm is made to tpde-kir too: both compile a module to the
  same object, byte for byte.

To update: take TPDE's new commit and fadec's commit its deps/fadec names, copy the files listed above over these
(keeping kpp's changes, found by `kpp` in the code), bring tpde.cmake's source lists in line with TPDE's
CMakeLists.txt files, change the commits here, then run the spec and the game's tests with a kpp built with LLVM (CI's
linux_spec and linux_backends run the spec).

# TPDE

The back end of a debug build for Linux x86-64, and for Windows x86-64 where KPP_BACKEND=tpde asks for it, in a kpp
built with LLVM (docs/compile-speed.md): TPDE compiles an LLVM module's functions in one pass over the IR, LLVM the
functions TPDE does not take, and kpp merges the two objects (src/backend.cpp, src/elfmerge.cpp, src/coffmerge.cpp)
and writes the DWARF of TPDE's functions on Linux (src/tpdedwarf.cpp). tpde.cmake builds it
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
    offset, where the epilogue starts, where the function ended up and the prologue bytes removed after its body, and
    its frame, `debug_frame`'s DebugFrame: where the prologue ends, whether rbp is set, the frame's size and the pushed
    registers' part of it, a dynamic alloca), and in tpde-llvm/src/LLVMCompilerBase.hpp a row of a line table where an
    instruction's location changes, given to `LLVMCompiler::debug_writer`
    (tpde-llvm/include/tpde-llvm/LLVMCompiler.hpp's DebugWriter, src/tpdedwarf.cpp's).
    With a debug writer, an address a variable's declaration names that is no static alloca with a slot (an argument,
    a capture's field, an over-aligned or dynamic alloca) is written into a slot of the frame of its own once defined
    (`debug_find_addresses`, `debug_store_address`: its liveness counts the write as a use, at its definition, the
    prologue's values' before the body's first instruction; such a getelementptr fuses with no instruction), and
    `DebugFunction::addresses` gives the writer each slot, which it reads the variable through. tpde-kir's COFF also
    keeps, for a reference variable whose place is a field of an object an argument points to (a lambda's capture by
    reference), the reference read from that field in a second slot (`debug_reference_in_callers_object`,
    `DebugFunction::references`), which CodeView names as the variable itself.
  - `LLVMCompiler::failed_functions`: the functions compile_to_elf could not compile, which kpp gives to LLVM.
  - `LLVMCompiler::function_sections`: a section of its own for each function and global variable, as clang's
    -ffunction-sections -fdata-sections, so that the linker drops those nothing uses. Without them an ELF weak variable
    that is its comdat's key has no section and group either: its symbol alone makes its copies one.
  - Exceptions: `catch (...)`'s type, `ptr null`, is the type table's null entry (it was taken for a global); a type
    info no landing pad compiled before names gets its entry in the table (tpde/src/FunctionWriter.cpp: an assert).
  - Global constructors and destructors of one priority run in their list's order, as LLVM's (a stable sort).
  - An alias of a function is a function's symbol (STT_FUNC), as LLVM writes it, not a data object's.
  - A global's address read from the GOT has the relocation LLVM writes for it, `R_X86_64_REX_GOTPCRELX`
    (`load_address_of_var_reference`): the linker makes the read a `lea`, without a GOT entry, where it links the symbol.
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
  - COFF, Windows' objects: tpde/include/tpde/COFF.hpp (the format's structures and constants) and AssemblerCoff
    (tpde/include/tpde/AssemblerCoff.hpp, tpde/src/AssemblerCoff.cpp), an assembler writing them as LLVM 19 lays out
    its objects for x86_64-pc-windows-msvc and x86_64-w64-windows-gnu: a COMDAT for each function or global of a comdat
    (associative to its key's section) and, with function sections, for every other one (MinGW's named `.text$name`),
    the big object's header past 65,279 sections, a relocation's addend written in its field, a weak external with a
    default of 0 for an undefined weak symbol, the constructor lists' sections (`.CRT$XCU` and its priorities' names,
    MinGW's `.ctors`), no `.eh_frame`: Windows' unwinding reads `.pdata` and `.xdata`, a function's RUNTIME_FUNCTION
    and UNWIND_INFO, which `add_unwind_info` writes in the sections LLVM 19 gives them (a function's own section's
    associative to its COMDAT, MinGW's `.pdata$name` and `.xdata$name` COMDATs that no symbol leads, as GCC's), each
    field relocated by ADDR32NB. x64/CompilerX64.hpp and the encoder's templates (tpde-encodegen/src/x64/Target.cpp
    writes theirs) take the relocations of a constant's and of a call's address from the assembler (`R_X64_PC32`,
    `R_X64_CALL`: AssemblerElfX64's are ELF's), and DataSection befriends AssemblerCoff. `comdat_key` names the symbol
    that leads a section's COMDAT (which the section's `.debug$S` is made associative to), and a SECTION relocation
    against an unnamed local symbol (CodeView's section index) adds no offset to its field. Each section's definition
    record holds its data's checksum as LLVM's writes it (JamCRC from 0, over the data as written).
  - Windows x64's calling convention: x64/CompilerX64.hpp's CCAssignerWin64 passes an argument by its position in rcx,
    rdx, r8 and r9 or xmm0 to xmm3, the rest on the stack past the 32 bytes of shadow space every call reserves, a
    variadic call's floating-point value in the integer register too, and returns a value in rax or xmm0 and an sret
    pointer in rax; an argument by value (byval) or wider than 8 bytes is its error, which sends the function to LLVM
    (CompilerBase.hpp checks the prologue's). Its callee-saved registers are rbx, rbp, rdi, rsi, r12 to r15 and xmm6 to
    xmm15, which it does not allocate. A function's CCInfo says which convention it has (`is_win64`). There is no red
    zone, and a frame of 4 KB or more and a dynamic alloca probe the stack through `__chkstk` (MSVC) or `___chkstk_ms`
    (MinGW), as LLVM's do: the prologue's call is relocated by FunctionWriter's `reloc_prologue`, which keeps it before
    the body's relocations (DataSection's `move_last_relocation_to`). A call through a variable reference (the pointer
    a dllimport's address is in, `__imp_name`) loads it into a register: it has no stack slot to call through.
  - Windows x64's unwinding: in a COFF object a function with a frame has the prologue Windows' unwinder reads, which
    takes rsp from the frame register and undoes the prologue's earlier steps from there, wherever the body moved rsp
    (a dynamic alloca, a call's stack arguments below one): `push rbp`, a push of each callee-saved register, `push
    rax` where they are an odd count, rbp set to what rsp was after `push rbp` (`lea rbp, [rsp + 8n]`, `mov rbp, rsp`
    where nothing was pushed), where the body's frame offsets count from, as after the ELF prologue, then the
    allocation, probed or not; the epilogue is the ELF one. Its UNWIND_INFO (x64/CompilerX64.hpp's
    `win64_unwind_info`: UWOP_PUSH_NONVOL, UWOP_ALLOC_SMALL, UWOP_ALLOC_LARGE, UWOP_SET_FPREG with rbp) goes to
    AssemblerCoff's `add_unwind_info`; a function without a frame, which moves no rsp, needs none.
  - Windows' exception handling (SEH's `__C_specific_handler`): a function with invokes has the handler in its
    UNWIND_INFO (UNW_FLAG_EHANDLER and UNW_FLAG_UHANDLER) and, as its data, a scope table (x64/CompilerX64.hpp's
    `coff_scope_table`, AssemblerCoff's `add_unwind_info` with a handler and its data's ADDR32NB relocations): a range
    per invoke's call, from its instruction to just past its return address, extended over the next call while that is
    an invoke of the same chain, and for each range its chain's actions, the innermost first, each a filter function
    and the code a catch continues at. The IR's layer gives each invoke its chain (`coff_add_chain`) and marks its call
    (`coff_invoke_chain`); CallBuilder's `call_impl` and `call_chkstk` record every call the body makes
    (`coff_before_call`, `coff_after_call`): a nop goes before an invoke's call that would start at the previous call's
    return address or at a catch's code (`coff_boundary`), and one after it, so the byte at its return address is its
    own, never an epilogue's or a catch's first instruction. COFF writes no .eh_frame personality pointer.
  - An alias at a constant offset into a global (getelementptrs of constant indices: kpp's MSVC table names on Windows,
    each at its table's address point) is defined at that offset: the assemblers' `sym_copy` takes it.
  - Windows' funclets (`__C_specific_handler`'s: a cleanup is a funclet, a function the handler calls with the parent's
    frame, and a catchpad's block is the parent's code): Analyzer.hpp's `layout_funclets` puts the parent's blocks
    first, in TPDE's order, then each funclet's blocks together (`funclet_region_begin`, `block_funclet`), the funclets'
    blocks in no loop but the root; for an adaptor without funclets (`cur_funclet_count`, `block_funclet`) nothing
    changes. CompilerBase.hpp's `begin_funclet` keeps what reaches a funclet in stack slots: no fixed assignment for a
    value used in a funclet or defined in one, no slot of a parent's value reused in the funclets, which allocate no
    callee-saved register (and the function's clobbered ones are checked to be the parent's), and no value in a
    register at a funclet's start; the derived compiler's `funclet_begin` is told of each.
  - Windows' funclets' code (x64/CompilerX64.hpp): the parent's one epilogue goes before its first funclet
    (`funclet_begin`, `coff_parent_epilogue`: `lea rsp, [rbp - 8n]`, the pops, `ret`; each return jumps to it), so the
    parent's RUNTIME_FUNCTION ends there; each funclet is called by the unwinder with the parent's frame (the
    establisher, rsp after the parent's pushes) in rdx and begins `push rbp; sub rsp, N; lea rbp, [rdx + 8n]`
    (`coff_funclet_prologue`), so its code reads the parent's frame through rbp as the parent's does, and a cleanupret
    is `add rsp, N; pop rbp; ret` (`coff_funclet_epilogue`). N is the function's room for calls' arguments (at least
    32), patched when the function ends; each funclet has a RUNTIME_FUNCTION and an UNWIND_INFO of its own
    (UWOP_ALLOC_SMALL or UWOP_ALLOC_LARGE, then UWOP_PUSH_NONVOL of rbp; no handler). A scope table's entry for a
    cleanup is a __finally's: the funclet as its handler, no jump target (`coff_scope_table`).
- tpde-kir/ is kpp's: tpde-llvm (src, include) compiling kpp's own IR (src/Kir/, kir) instead of an LLVM module, its
  `llvm::` IR classes `kir::`'s of the same names and members, LLVM 19's branches alone. Where it does what tpde-llvm
  does another way, the code is marked `kpp`: a value's number kept in kir's instruction (no lookup tables), a global's
  index by its kind, a constant expression's instructions counting their uses as LLVM's use lists would, the offsets
  of a global initializer folded as LLVM's ConstantFoldConstant folds them, a thread-local global found where it is
  used, two constants compared by their values where tpde-llvm compares LLVM's one object of each (a funnel shift of a
  value with itself is a rotate), no JIT. A change to tpde-llvm is made to tpde-kir too: both compile a module to the
  same ELF object, byte for byte. tpde-kir also writes COFF: `KirCompiler::create` takes the target (x86-64 Linux,
  Windows' MSVC or MinGW-w64) and `compile_to_object` writes its object; src/x64/KirCompilerX64.cpp is compiled a
  second time with AssemblerCoff (src/x64/KirCompilerX64Coff.cpp), where KirCompilerBase's `is_coff` branches choose
  COFF's sections (`coff_select_section`) and constructor lists (`coff_structors`), load the address of a dllimport, an
  extern_weak and a MinGW declared variable from the pointer that holds it (`coff_indirect_sym`: `__imp_name`, a
  `.refptr.name` stub), and leave to LLVM the global TPDE writes no COFF of (llvm.used, dllexport, a weak definition
  outside a comdat: a function alone, named in `failed_functions`, a variable with its module) and the function with
  a thread-local access, a personality other than `__C_specific_handler` or a landingpad. Its exception handling is
  Windows' catches and cleanups (`compile_invoke_coff`): an invoke's chain
  read from the IR (`coff_unwind_actions`: a cleanuppad's funclet, then the pad its cleanupret unwinds to
  (`coff_cleanup_unwind`); each catchswitch's catchpads, a filter function and the catchpad's block, then the
  catchswitch it unwinds to), a catchswitch no code, a catchpad's block where the unwinder continues in the function's
  frame, a catchret a branch, a cleanuppad its funclet's prologue and a cleanupret its epilogue, a call's "funclet"
  bundle ignored, a pad's token no value; an invoke's call is made with every value in its stack slot (a funclet laid
  out after a later use of a value reads it there); an invoke is no dynamic alloca there (KirAdaptor's `coff`), so a
  catch runs with the body's rsp, and a function with a dynamic alloca and an invoke is left to LLVM. Each such
  function's scope table is checked against its IR walked anew (`coff_check_scope_table`: each call's return address
  in the ranges of exactly its invoke's actions, or in none, and a nop there; no catch's code in a range; no call of an
  invoke in a funclet; the ranges ascending, inside the parent's code; each cleanup's handler a funclet's start, whose
  prologue reads the parent's frame where the parent's prologue put it; the funclets' room for calls one size): a
  failure is an internal error of the module's compile (`internal_error`). Its code for Windows calls as
  Windows x64 does (CCAssignerWin64 for the C and the fast convention; another leaves its function to LLVM), names
  `_fltused` where an MSVC module uses floating point, calls `__main` at the start of a MinGW `main`, and gives LLVM a
  function that calls a library function with an i128 or fp128 value, which Windows' libraries take by pointer. kpp's
  back end gives it a Windows debug build's modules where `KPP_BACKEND=tpde` asks for it (src/backend.cpp). Its adaptor
  finds a function's funclets (`analyze_funclets`: a cleanuppad's block and what its normal edges reach) and leaves to
  LLVM a function whose exception handling TPDE does not take (`funclet_refusal`: another personality, a landingpad,
  phis in a pad's block, a pad inside a cleanup, a catchpad whose filter is no function, a block in two funclets or
  reached from the parent's code, a funclet with a loop, an invoke, a return or inline assembly in a funclet, a
  funclet's value used outside it, a dynamic or over-aligned alloca); a token (a pad's value) has no parts and no
  liveness. `KirCompiler::check_funclet_layout` (src/KirFuncletLayout.cpp) checks the layout of a module's functions
  (kpp's KPP_TEST_FUNCLET_LAYOUT). Its DebugWriter (include/tpde-kir/KirCompiler.hpp: each function's rows, slots and
  frame) writes DWARF into an ELF object and CodeView into a COFF one (`finish` for each assembler: kpp's
  src/Kir/KirDwarf.cpp and src/Kir/KirCodeView.cpp).

To update: take TPDE's new commit and fadec's commit its deps/fadec names, copy the files listed above over these
(keeping kpp's changes, found by `kpp` in the code), bring tpde.cmake's source lists in line with TPDE's
CMakeLists.txt files, change the commits here, then run the spec and the game's tests with a kpp built with LLVM (CI's
linux_spec and linux_backends run the spec).

// SPDX-FileCopyrightText: 2025 Contributors to TPDE <https://tpde.org>
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
#pragma once

// kpp: tpde-llvm's compiler (tpde-llvm/include/tpde-llvm/LLVMCompiler.hpp)
// over kir, kpp's own IR (compiler/src/Kir/Kir.hpp), which kpp reads from the
// module texts its code generation writes: the same compiler, so that both
// write a function's same bytes, without an LLVM module.

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kir {
struct AllocaInst;
struct Function;
struct GlobalValue;
struct Module;
struct Value;
} // namespace kir

namespace tpde::elf {
class AssemblerElf;
} // namespace tpde::elf

namespace tpde::coff {
class AssemblerCoff;
} // namespace tpde::coff

namespace tpde_kir {

/// kpp: a function compile_to_object compiled, as a debug information writer
/// (kpp's KirDwarf.cpp, KirCodeView.cpp) is told of it.
struct DebugFunction {
  const kir::Function *function;
  /// Its code's section (a tpde::SecRef's id) and where it is in it.
  uint32_t section, start, size;
  /// Its frame: where its prologue ends (an offset in the section); whether
  /// it has one, rbp then where its slots are counted from; the frame's size
  /// below the return address, and the part of it the prologue pushes (rbp
  /// and the callee-saved registers); and whether it allocates on the stack
  /// as it runs.
  uint32_t body_start = 0;
  bool has_frame = false;
  uint32_t frame_size = 0, saved_size = 0;
  bool dynamic_alloca = false;
  /// The first code byte (offset in the section) of each instruction whose
  /// location differs from the one before it, in order, with the location's
  /// DILocation (its metadata node's number in the module).
  std::span<const std::pair<uint32_t, uint32_t>> rows;
  /// Each static alloca's place in the frame: rbp plus this, once the
  /// prologue has run.
  std::span<const std::pair<const kir::AllocaInst *, int32_t>> slots;
  /// Each address a variable's declaration names that is no static alloca
  /// in slots (an argument, a capture's field, an over-aligned or dynamic
  /// alloca): the slot of the frame, rbp plus this, TPDE wrote it into once
  /// its value was defined (the prologue's: before the body's first
  /// instruction), as a debugger reads the variable through the slot.
  std::span<const std::pair<const kir::Value *, int32_t>> addresses;
  /// COFF: of those addresses, each that is a reference variable's place in
  /// an object the caller made (a lambda's capture by reference): the slot,
  /// rbp plus this, holding the reference read from it once the address was
  /// defined, which CodeView names as the variable itself.
  std::span<const std::pair<const kir::Value *, int32_t>> references;
};

/// kpp: writes a module's debug information into TPDE's object: DWARF into
/// ELF's, CodeView into COFF's.
class DebugWriter {
public:
  virtual ~DebugWriter() = default;
  virtual void function(const DebugFunction &) = 0;
  /// After the module's last function: adds its sections to the object;
  /// symbol gives a global's symbol in it (a tpde::SymRef's id, 0: none).
  virtual void
      finish(tpde::elf::AssemblerElf &,
             const std::function<uint32_t(const kir::GlobalValue *)> &symbol) = 0;
  virtual void
      finish(tpde::coff::AssemblerCoff &,
             const std::function<uint32_t(const kir::GlobalValue *)> &symbol) = 0;
};

/// Compiler for kir modules
class KirCompiler {
protected:
  KirCompiler() = default;

public:
  virtual ~KirCompiler();

  KirCompiler(const KirCompiler &) = delete;
  KirCompiler &operator=(const KirCompiler &) = delete;

  /// kpp: the targets kir's modules have: x86-64 Linux (ELF) and Windows
  /// (COFF), MSVC's or MinGW-w64's.
  enum class Target {
    x86_64_linux,
    x86_64_windows_msvc,
    x86_64_windows_gnu,
  };

  /// Create a compiler for the target (kpp: its object format, ELF or COFF,
  /// and its calling convention, SysV's or Windows x64's). The only supported
  /// code model is small, the only supported relocation model is PIC.
  static std::unique_ptr<KirCompiler> create(Target target = Target::x86_64_linux);

  /// Compile the module to an object file (the target's: ELF or COFF) and
  /// emit it into the buffer. The module might be modified during compilation.
  /// \returns true on success.
  virtual bool compile_to_object(kir::Module &mod, std::vector<uint8_t> &buf) = 0;

  /// kpp: the functions the last compile_to_object could not compile, by name
  /// (empty when it failed for the module as a whole).
  std::vector<std::string> failed_functions;
  /// kpp: where the last compile_to_object found TPDE's own output wrong (a
  /// check of what it wrote against the IR failed): what, naming the
  /// function. A function so compiled is no failed function, which LLVM
  /// would compile instead: the module's compile is an error.
  std::string internal_error;

  /// kpp: told of each function compile_to_object compiles, when set, and
  /// asked to finish before the object is written; ELF's alone (a COFF
  /// object's compile fails with one).
  DebugWriter *debug_writer = nullptr;

  /// kpp: a section of its own for each function and global variable, as
  /// clang's -ffunction-sections -fdata-sections give them, so that the
  /// linker's --gc-sections drops those nothing uses.
  bool function_sections = false;

  /// kpp: what check_funclet_layout found in a module.
  struct FuncletLayoutCheck {
    /// Its functions with Windows' funclets (cleanuppads) TPDE would lay out,
    /// and their funclets.
    uint32_t functions = 0, funclets = 0;
    /// Its functions with Windows' pads TPDE would leave to LLVM for their
    /// exception handling: each one's name and why.
    std::vector<std::pair<std::string, std::string>> refused;
    /// The layout's rules each function broke: its name and the rule (empty:
    /// none, as it should be).
    std::vector<std::pair<std::string, std::string>> broken;
  };

  /// kpp: a test of Windows' funclet regions and their layout
  /// (KPP_TEST_FUNCLET_LAYOUT, src/backend.cpp), before TPDE compiles the
  /// functions that have them: each function of the module with a catchswitch,
  /// catchpad or cleanuppad read by tpde-kir's adaptor and analyzed as TPDE's
  /// compile analyzes it, then checked: the parent's blocks first, each
  /// funclet's together after them, every loop but the root inside the
  /// parent's, each value's liveness from its definition to each use, a
  /// funclet's values inside it. The module is modified as TPDE modifies it.
  static FuncletLayoutCheck check_funclet_layout(kir::Module &mod);
};

} // namespace tpde_kir

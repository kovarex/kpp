// SPDX-FileCopyrightText: 2025 Contributors to TPDE <https://tpde.org>
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace llvm {
class AllocaInst;
class DILocation;
class Function;
class GlobalValue;
class Module;
class Triple;
class Value;
} // namespace llvm

namespace tpde::elf {
class AssemblerElf;
} // namespace tpde::elf

namespace tpde_llvm {

/// kpp: a function compile_to_elf compiled, as a debug information writer
/// (kpp's tpdedwarf.cpp) is told of it.
struct DebugFunction {
  const llvm::Function *function;
  /// Its code's section (a tpde::SecRef's id) and where it is in it.
  uint32_t section, start, size;
  /// The first code byte (offset in the section) of each instruction whose
  /// location differs from the one before it, in order.
  std::span<const std::pair<uint32_t, const llvm::DILocation *>> rows;
  /// Each static alloca's place in the frame: rbp plus this, once the
  /// prologue has run.
  std::span<const std::pair<const llvm::AllocaInst *, int32_t>> slots;
  /// Each address a variable's declaration names that is no static alloca
  /// in slots (an argument, a capture's field, an over-aligned or dynamic
  /// alloca): the slot of the frame, rbp plus this, TPDE wrote it into once
  /// its value was defined (the prologue's: before the body's first
  /// instruction), as a debugger reads the variable through the slot.
  std::span<const std::pair<const llvm::Value *, int32_t>> addresses;
};

/// kpp: writes a module's debug information into TPDE's object.
class DebugWriter {
public:
  virtual ~DebugWriter() = default;
  virtual void function(const DebugFunction &) = 0;
  /// After the module's last function: adds its sections to the object;
  /// symbol gives a global's symbol in it (a tpde::SymRef's id, 0: none).
  virtual void
      finish(tpde::elf::AssemblerElf &,
             const std::function<uint32_t(const llvm::GlobalValue *)> &symbol) = 0;
};

class JITMapperImpl;

/// In-memory mapper for JIT execution. Memory and registered unwind info will
/// be released on destruction.
class JITMapper {
private:
  friend class JITMapperImpl;

  std::unique_ptr<JITMapperImpl> impl;

public:
  explicit JITMapper(std::unique_ptr<JITMapperImpl> impl);
  ~JITMapper();

  JITMapper(const JITMapper &) = delete;
  JITMapper(JITMapper &&other);

  JITMapper &operator=(const JITMapper &) = delete;
  JITMapper &operator=(JITMapper &&other);

  /// Get the address for a global, which must be contained in the compiled
  /// module.
  void *lookup_global(llvm::GlobalValue *) const;

  /// Get the range, mapped to memory
  std::pair<void *, size_t> get_mapped_range() const;

  /// Indicate whether compilation and in-memory mapping was successful.
  operator bool() const { return impl != nullptr; }
};

/// Compiler for LLVM modules
class LLVMCompiler {
protected:
  LLVMCompiler() = default;

public:
  virtual ~LLVMCompiler();

  LLVMCompiler(const LLVMCompiler &) = delete;
  LLVMCompiler &operator=(const LLVMCompiler &) = delete;

  /// Create a compiler for the specified target triple; returns null if the
  /// triple is not supported. The only supported code model is small, the only
  /// supported relocation model is PIC.
  static std::unique_ptr<LLVMCompiler> create(const llvm::Triple &triple);

  /// Compile the module to an object file and emit it into the buffer. The
  /// module might be modified during compilation.
  /// \returns true on success.
  virtual bool compile_to_elf(llvm::Module &mod, std::vector<uint8_t> &buf) = 0;

  /// kpp: the functions the last compile_to_elf could not compile, by name
  /// (empty when it failed for the module as a whole).
  std::vector<std::string> failed_functions;

  /// kpp: told of each function compile_to_elf compiles, when set, and asked
  /// to finish before the object is written.
  DebugWriter *debug_writer = nullptr;

  /// kpp: a section of its own for each function and global variable, as
  /// clang's -ffunction-sections -fdata-sections give them, so that the
  /// linker's --gc-sections drops those nothing uses.
  bool function_sections = false;

  /// Compile the module and map it into memory, calling resolver to resolve
  /// references to external symbols. This function will also register unwind
  /// information. The module might be modified during compilation.
  virtual JITMapper
      compile_and_map(llvm::Module &mod,
                      std::function<void *(std::string_view)> resolver) = 0;
};

} // namespace tpde_llvm

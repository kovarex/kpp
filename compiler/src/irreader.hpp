#pragma once
// kpp's reader of the IR text its code generator writes (docs/compile-speed.md, "kpp's reader of its IR"): the
// module LLVM's parser (llvm::parseIR) makes of the text, made with the same calls of LLVM's API in the same
// order, so that it is that module in every respect the back end sees (every value's uses in the same order,
// the same metadata, the same upgrades), in under half the time. It reads what kpp writes, not every IR text:
// anything else is an error that names it, never a module that differs. Built with the back end, when CMake is
// given LLVM (KPP_LLVM_DIR).
#include <memory>
#include <string>
#include <string_view>

namespace llvm
{
  class LLVMContext;
  class Module;
}

// The module of IR text `text` (followed by a 0 byte, as a std::string's text is) in context, named `name` as
// parseIR names it (the buffer's name: the object's `.file` symbol); null with error set where the text has
// what LLVM's parser rejects or what this reader does not read.
std::unique_ptr<llvm::Module> readIR(std::string_view text, const std::string& name, llvm::LLVMContext& context,
                                     std::string& error);

#pragma once
// The CodeView debug information of a kir module TPDE compiles into a COFF object (tpde-kir): LLVM's CodeViewDebug's, from
// kir's debug nodes (KirDebug.hpp).
#include <memory>
#include <string>
#include <vector>

namespace kir
{
  struct Module;
}

namespace tpde_kir
{
  class DebugWriter;
}

// A writer for the module's object, or none when the module has no debug information; with unplaced, it adds there each
// variable it writes without a place (`x` of `f`), which a debugger shows as optimized out (BackendOptions::unplacedVariables).
std::unique_ptr<tpde_kir::DebugWriter> kirCodeViewWriter(kir::Module& module, std::vector<std::string>* unplaced = nullptr);

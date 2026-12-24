#pragma once
// The debug information of a kir module TPDE compiles (tpde-kir): tpdedwarf.hpp's, from kir's debug nodes (KirDebug.hpp).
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
std::unique_ptr<tpde_kir::DebugWriter> kirDebugWriter(kir::Module& module, std::vector<std::string>* unplaced = nullptr);

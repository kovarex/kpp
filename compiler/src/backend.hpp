#pragma once
// LLVM's back end inside kpp (docs/compile-speed.md, "The back end"): a
// module's IR compiled to an object in this process, on the calling thread, as `clang -O0 -c` compiles
// it (the same -O0 pipeline, the same target options), without writing the IR to a file or starting a
// process. Built only when CMake is given LLVM (KPP_LLVM_DIR); otherwise inProcessBackend() is false
// and the driver runs clang per module as before.
#include <atomic>
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include "ModulePieces.hpp"

// What KPP_BACKEND=tpde's modules came to, for the build's summary line: the functions TPDE compiled and those LLVM
// did, the modules TPDE compiled again (it had failed on a function, which went to LLVM), and the modules LLVM
// compiled whole (TPDE failed on the module itself: a global it does not take).
struct TpdeCounts
{
  std::atomic<size_t> tpdeFunctions{0};
  std::atomic<size_t> llvmFunctions{0};
  std::atomic<size_t> again{0};
  std::atomic<size_t> wholeModules{0};
};

struct BackendOptions
{
  std::string path;    // the module's IR file, where clang would have read it: its file name is the object's
                       // `.file` symbol, and the text is written there only when LLVM fails on it
  unsigned module = 0; // its number, for the messages
  bool functionSections = true; // -ffunction-sections -fdata-sections: not in an --incremental-link build (main.cpp)
  // KPP_BACKEND=tpde (a debug build for Linux x86-64, or for Windows x86-64 where KPP_BACKEND=tpde asks for it): TPDE
  // compiles the module's functions, LLVM those TPDE does not take, and the two objects are one (backend.cpp,
  // elfmerge.cpp, coffmerge.cpp); counts, where given, adds up what each compiled.
  bool tpde = false;
  TpdeCounts* counts = nullptr;
  // With tpde: the module's pieces (codegen's ModulePieces), which kir's reader reads where they are, the module's text
  // being empty (or, KPP_KIR=check, theirs: compiled both ways and compared); attributes, what the driver gives each
  // function definition after its parameter list in the text (driver::forTarget's " uwtable"), which the pieces do not
  // have; wholeText, their text as the driver gives it (forTarget's), for what is compiled from LLVM's module of the
  // whole text (a module TPDE fails on as a whole, one kir's reader does not read) and a failure's report.
  const ModulePieces* pieces = nullptr;
  std::string attributes;
  std::function<std::string()> wholeText;
  // KPP_TEST_SPLIT_COFF (a test of coffmerge.cpp without TPDE): Split, a COFF target's module is compiled by LLVM as two
  // objects, its functions split between them, merged into one, as TPDE's and LLVM's will be (backend.cpp, emitSplit);
  // Whole, the module prepared for that split and compiled as one object, which the split's objects are compared with.
  enum class SplitCoff : unsigned char
  {
    Off,
    Split,
    Whole,
  };
  SplitCoff splitCoff = SplitCoff::Off;
  // KPP_TEST_FUNCLET_LAYOUT (a test of TPDE's layout of Windows' funclets before TPDE compiles them): with tpde, a COFF
  // module's functions with Windows' exception-handling pads are analyzed as TPDE analyzes a function, and checked
  // (tpde_kir::KirCompiler::check_funclet_layout): a note says what was found, a broken rule fails the module.
  bool funcletLayoutCheck = false;
  // KPP_TEST_UNPLACED_VARIABLES (a test of the debug information TPDE's functions have): with tpde, a warning names each
  // variable of TPDE's functions that its debug information (KirDwarf) gives no place, as a debugger would show it
  // "optimized out".
  bool unplacedVariables = false;
};

// Whether this kpp was built with LLVM's back end in it.
bool inProcessBackend();

// Whether this kpp was built with TPDE in it (third_party/tpde: Linux x86-64 with LLVM), for KPP_BACKEND=tpde.
bool tpdeBackend();

// The object file for module text ir (textual LLVM IR, followed by a 0 byte as a std::string's text
// is: kpp's reader of its IR reads up to it; empty with options.pieces, the module's pieces), in object; false with error
// set when the IR is rejected
// (by kpp's reader, LLVM's parser or the verifier), the target is, or what the back end makes of it
// (its diagnostics' errors; its warnings go to stderr). A fatal error of LLVM's ends the process after
// naming the module. Thread-safe: each call has an LLVMContext and a TargetMachine of its own.
bool compileModule(std::string_view ir, const BackendOptions& options, std::string& object, std::string& error);

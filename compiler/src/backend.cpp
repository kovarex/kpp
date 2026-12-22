#include "backend.hpp"

#ifndef KPP_WITH_LLVM

bool inProcessBackend() { return false; }

bool tpdeBackend() { return false; }

bool compileModule(std::string_view, const BackendOptions&, std::string&, std::string& error)
{
  error = "this kpp was built without LLVM's back end (CMake's KPP_LLVM_DIR)";
  return false;
}

#else

#include "coffmerge.hpp"
#include "irreader.hpp"
#ifdef KPP_WITH_TPDE
#include "Kir/Kir.hpp"
#include "Kir/KirCodeView.hpp"
#include "Kir/KirDwarf.hpp"
#include "Kir/KirNames.hpp"
#include "elfmerge.hpp"
#include "tpdedwarf.hpp"
#include "tpde-kir/KirCompiler.hpp"
#include "tpde-llvm/LLVMCompiler.hpp"
#endif
#include "llvm/Analysis/TargetLibraryInfo.h"
#include "llvm/CodeGen/MachineFunctionPass.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/TargetInstrInfo.h"
#include "llvm/CodeGen/TargetSubtargetInfo.h"
#include "llvm/IR/DebugInfo.h"
#include "llvm/IR/DebugInfoMetadata.h"
#include "llvm/IR/DiagnosticInfo.h"
#include "llvm/IR/DiagnosticPrinter.h"
#include "llvm/IR/InlineAsm.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/LegacyPassManager.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Verifier.h"
#include "llvm/IRReader/IRReader.h"
#include "llvm/MC/MCInst.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/SourceMgr.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Target/TargetMachine.h"
#include "llvm/Target/TargetOptions.h"
#include "llvm/TargetParser/Host.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/Transforms/Utils/ModuleUtils.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

bool inProcessBackend() { return true; }

#ifdef KPP_WITH_TPDE
bool tpdeBackend() { return true; }
#else
bool tpdeBackend() { return false; }
#endif

namespace
{
  // The module this thread is compiling, for LLVM's fatal-error handler.
  struct Compiling
  {
    std::string_view ir;
    const BackendOptions* options;
  };
  thread_local const Compiling* compiling = nullptr;

  // A report_fatal_error in LLVM ends the process when this handler returns (LLVM's rule: it cannot be
  // recovered from), on whichever thread it happened. Before that, it names the module and writes its
  // text where clang would have read it, so the failure is never kpp exiting with no module named.
  void fatalError(void*, const char* reason, bool)
  {
    if (compiling)
    {
      // (a module handed over as pieces: their text, BackendOptions::wholeText)
      std::string written = compiling->ir.empty() && compiling->options->wholeText ? compiling->options->wholeText() : std::string();
      std::string_view text = compiling->ir.empty() ? std::string_view(written) : compiling->ir;
      std::ofstream(compiling->options->path, std::ios::binary).write(text.data(), std::streamsize(text.size()));
      fprintf(stderr, "%s: error: LLVM's back end failed on module %u, which ends kpp: %s\n", compiling->options->path.c_str(),
              compiling->options->module, reason);
    }
    else
      fprintf(stderr, "kpp: error: LLVM failed outside a module, which ends kpp: %s\n", reason);
    fflush(stderr);
  }

  // The targets kpp builds for (design.md, "Targets and hosts"): x86-64 and AArch64.
  void initializeTargets()
  {
    static std::once_flag once;
    std::call_once(once, []
    {
      LLVMInitializeX86TargetInfo();
      LLVMInitializeX86Target();
      LLVMInitializeX86TargetMC();
      LLVMInitializeX86AsmPrinter();
      LLVMInitializeX86AsmParser(); // (inline asm in the modules)
      LLVMInitializeAArch64TargetInfo();
      LLVMInitializeAArch64Target();
      LLVMInitializeAArch64TargetMC();
      LLVMInitializeAArch64AsmPrinter();
      LLVMInitializeAArch64AsmParser();
      llvm::install_fatal_error_handler(fatalError);
      // compileModule verifies a module once. LLVM's parser would run the verifier a second time, for debug
      // information of older versions than kpp writes (UpgradeDebugInfo: 3.4% of a debug build's back end).
      const char* arguments[] = {"kpp", "-disable-auto-upgrade-debug-info"};
      llvm::cl::ParseCommandLineOptions(2, arguments);
    });
  }

  // What LLVM reports while it compiles a module (inline asm the assembler rejects, a call it cannot
  // lower, ...). Without a handler of the context's, an error prints and exit(1)s the whole process
  // from a worker thread: here it fails the module instead, as clang's exit code did. Warnings are
  // printed, never dropped; a note goes with the error before it.
  struct Diagnostics
  {
    static void handle(const llvm::DiagnosticInfo* diagnostic, void* self)
    {
      const llvm::DiagnosticInfo& info = *diagnostic;
      Diagnostics& d = *static_cast<Diagnostics*>(self);
      std::string text;
      llvm::raw_string_ostream out(text);
      llvm::DiagnosticPrinterRawOStream printer(out);
      info.print(printer);
      out.flush();
      switch (info.getSeverity())
      {
      case llvm::DS_Error:
        d.errors += "error: " + text + "\n";
        break;
      case llvm::DS_Note:
        if (!d.errors.empty())
        {
          d.errors += "note: " + text + "\n";
          break;
        }
        fprintf(stderr, "%s: note: %s\n", d.options->path.c_str(), text.c_str());
        break;
      case llvm::DS_Warning:
        fprintf(stderr, "%s: warning: %s\n", d.options->path.c_str(), text.c_str());
        break;
      case llvm::DS_Remark:
        break; // (only the remarks asked for arrive, and kpp asks for none)
      }
    }

    const BackendOptions* options;
    std::string errors;
  };

  // Each `asm "nop"` in a function (Emitter::emitCall: two per invoke, 631,606 in the game's debug build) as
  // the instruction it is: the asm printer makes a new asm parser for every inline asm, 3.9% of that build's
  // back end. The object is the same, byte for byte, so this runs right before the printer (the passes
  // before it tell an inline asm from an instruction: on Win64, whether a call is a function's last
  // instruction), and a nop between a call and an epilogue stays an inline asm: the printer's own nop after a
  // call before an epilogue looks back over pseudo instructions, and an inline asm is one, an instruction not.
  struct NopsAsInstructions : llvm::MachineFunctionPass
  {
    static char ID;

    NopsAsInstructions() : llvm::MachineFunctionPass(ID) {}

    llvm::StringRef getPassName() const override { return "kpp's nops as instructions"; }

    void getAnalysisUsage(llvm::AnalysisUsage& usage) const override
    {
      usage.setPreservesAll();
      llvm::MachineFunctionPass::getAnalysisUsage(usage);
    }

    bool runOnMachineFunction(llvm::MachineFunction& function) override
    {
      const llvm::TargetInstrInfo& instructions = *function.getSubtarget().getInstrInfo();
      const unsigned nop = instructions.getNop().getOpcode();
      bool changed = false;
      auto replace = [&](llvm::MachineInstr& asmNop)
      {
        llvm::BuildMI(*asmNop.getParent(), asmNop, asmNop.getDebugLoc(), instructions.get(nop));
        asmNop.eraseFromParent();
        changed = true;
      };
      // (the nops after the last call with only pseudo instructions since it, across blocks as the printer looks)
      std::vector<llvm::MachineInstr*> sinceCall;
      auto replaceThose = [&]
      {
        for (llvm::MachineInstr* asmNop : sinceCall)
          replace(*asmNop);
        sinceCall.clear();
      };
      bool afterCall = false;
      for (llvm::MachineBasicBlock& block : function)
        for (llvm::MachineInstr& instruction : llvm::make_early_inc_range(block))
          if (instruction.isCall())
          {
            replaceThose();
            afterCall = true;
          }
          else if (instruction.isInlineAsm() && llvm::StringRef(instruction.getOperand(llvm::InlineAsm::MIOp_AsmString).getSymbolName()) == "nop")
          {
            if (afterCall)
              sinceCall.push_back(&instruction);
            else
              replace(instruction);
          }
          else if (!instruction.isPseudo())
          {
            replaceThose();
            afterCall = false;
          }
          else if (!sinceCall.empty() && instructions.getName(instruction.getOpcode()) == "SEH_Epilogue")
          {
            sinceCall.clear();
            afterCall = false;
          }
      replaceThose();
      return changed;
    }
  };
  char NopsAsInstructions::ID = 0;

  // LLVM's "Live DEBUG_VALUE analysis" run only for a function that has a debug instruction. The pass extends
  // the ranges of DBG_VALUEs over a function's blocks, and it walks every instruction of every function to do
  // it (its tables made anew per function), whether there is one or not. An unoptimized kpp function mostly
  // has none: a variable declared on a slot made at the function's start is a row of the function's frame
  // table, never a DBG_VALUE (one declared on an address the body computes, a lambda's capture, is one). With
  // no debug instruction the pass changes nothing, so the object is the same, byte for byte (checked over 64 of
  // the game's modules, where 4% of the functions have one): 5.9% of this back end's time (2026-11-24). LLVM's own pass is kept as it is and run through its
  // FunctionPass interface, with the resolver the pass manager would have given it.
  struct LiveDebugValuesWhereAny : llvm::MachineFunctionPass
  {
    static char ID;

    explicit LiveDebugValuesWhereAny(llvm::Pass* pass) : llvm::MachineFunctionPass(ID), inner(pass) {}

    llvm::StringRef getPassName() const override { return "Live DEBUG_VALUE analysis where a function has a debug instruction"; }

    void getAnalysisUsage(llvm::AnalysisUsage& usage) const override { inner->getAnalysisUsage(usage); }

    bool doInitialization(llvm::Module& module) override
    {
      llvm::MachineFunctionPass::doInitialization(module);
      return inner->doInitialization(module);
    }

    bool doFinalization(llvm::Module& module) override { return inner->doFinalization(module); }

    bool runOnMachineFunction(llvm::MachineFunction& function) override
    {
      bool any = false;
      for (const llvm::MachineBasicBlock& block : function)
      {
        for (const llvm::MachineInstr& instruction : block)
          if (instruction.isDebugInstr())
          {
            any = true;
            break;
          }
        if (any)
          break;
      }
      if (!any)
        return false;
      if (!inner->getResolver())
      {
        // (as the pass manager does for a pass it adds: a resolver of its own, with the analyses it requires)
        auto* resolver = new llvm::AnalysisResolver(getResolver()->getPMDataManager());
        inner->setResolver(resolver); // (the pass frees it)
        llvm::AnalysisUsage usage;
        inner->getAnalysisUsage(usage);
        for (llvm::AnalysisID id : usage.getRequiredSet())
          if (llvm::Pass* found = getResolver()->findImplPass(id))
            resolver->addAnalysisImplsPair(id, found);
      }
      return static_cast<llvm::FunctionPass*>(inner.get())->runOnFunction(function.getFunction());
    }

    std::unique_ptr<llvm::Pass> inner;
  };
  char LiveDebugValuesWhereAny::ID = 0;

  // The passes LLVM's target machine adds to write an object, with kpp's before its asm printer (x86-64's;
  // the nops of other targets go through the asm parser) and around its live debug values.
  struct ObjectPasses : llvm::legacy::PassManagerBase
  {
    explicit ObjectPasses(llvm::legacy::PassManager& passes) : passes(passes) {}

    void add(llvm::Pass* pass) override
    {
      if (pass->getPassName() == "Live DEBUG_VALUE analysis")
      {
        passes.add(new LiveDebugValuesWhereAny(pass));
        return;
      }
      if (pass->getPassName() == "X86 Assembly Printer")
        passes.add(new NopsAsInstructions);
      passes.add(pass);
    }

    llvm::legacy::PassManager& passes;
  };

  // The module LLVM's parser makes of `ir` (llvm::parseIR); null with error set where it rejects the text.
  std::unique_ptr<llvm::Module> parseWithLLVM(std::string_view ir, const std::string& sourceName, llvm::LLVMContext& context,
                                              std::string& error)
  {
    llvm::SMDiagnostic diagnostic;
    std::unique_ptr<llvm::Module> module =
      llvm::parseIR(llvm::MemoryBufferRef(llvm::StringRef(ir.data(), ir.size()), sourceName), diagnostic, context);
    if (!module)
    {
      std::string text;
      llvm::raw_string_ostream out(text);
      diagnostic.print("kpp", out);
      error = out.str();
    }
    return module;
  }

  // A module as LLVM prints it, with the order of each value's uses (what KPP_IR_READER=check compares).
  std::string printed(const llvm::Module& module)
  {
    std::string text;
    llvm::raw_string_ostream out(text);
    module.print(out, nullptr, /*ShouldPreserveUseListOrder*/ true);
    return out.str();
  }

  // The line of `text` that starts at `at`.
  std::string_view lineAt(std::string_view text, size_t at)
  {
    size_t end = text.find('\n', at);
    return text.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at);
  }

  // The module of module text `ir` (docs/compile-speed.md, "kpp's reader of its IR"): made by kpp's reader of its IR
  // (irreader.cpp), which makes the module LLVM's parser makes, use lists and all, in under half its time. KPP_IR_READER
  // chooses otherwise: "llvm", LLVM's parser (for a module the reader says it does not read); "check", both, each in a
  // context of its own, the module failing where the two print differently (the reader's is compiled).
  std::unique_ptr<llvm::Module> readModule(std::string_view ir, const std::string& sourceName, llvm::LLVMContext& context,
                                           std::string& error)
  {
    const char* choice = std::getenv("KPP_IR_READER");
    std::string_view reader = choice ? choice : "";
    if (reader == "llvm")
      return parseWithLLVM(ir, sourceName, context, error);
    if (!reader.empty() && reader != "check")
    {
      error = "KPP_IR_READER is \"" + std::string(reader) + "\": it is \"llvm\" (LLVM's parser), \"check\" (kpp's reader and " +
              "LLVM's parser, compared) or not set (kpp's reader)";
      return nullptr;
    }
    std::unique_ptr<llvm::Module> module = readIR(ir, sourceName, context, error);
    if (!module || reader.empty())
      return module;
    llvm::LLVMContext parsedContext;
    std::unique_ptr<llvm::Module> parsed = parseWithLLVM(ir, sourceName, parsedContext, error);
    if (!parsed)
    {
      error = "KPP_IR_READER=check: kpp's reader read a module LLVM's parser rejects: " + error;
      return nullptr;
    }
    std::string read = printed(*module), expected = printed(*parsed);
    if (read == expected)
      return module;
    size_t at = 0;
    while (at < read.size() && at < expected.size() && read[at] == expected[at])
      at++;
    size_t line = 1 + size_t(std::count(read.begin(), read.begin() + ptrdiff_t(at), '\n'));
    size_t start = read.rfind('\n', at == 0 ? 0 : at - 1);
    start = start == std::string::npos || at == 0 ? 0 : start + 1;
    error = "KPP_IR_READER=check: kpp's reader made another module than LLVM's parser; printed, they differ first at line " +
            std::to_string(line) + ":\n  LLVM's parser: " + std::string(lineAt(expected, start).substr(0, 400)) +
            "\n  kpp's reader:  " + std::string(lineAt(read, start).substr(0, 400));
    return nullptr;
  }

  // LLVM's object of module (the whole module, or with KPP_BACKEND=tpde the functions TPDE does not take): clang's -O0
  // pipeline and its code generator, kpp's passes among it (ObjectPasses).
  // clang's -O0 pipeline: the always-inliner (kpp's alwaysinline functions) and what else it runs.
  void runO0Pipeline(llvm::Module& module, llvm::TargetMachine& machine)
  {
    llvm::LoopAnalysisManager loops;
    llvm::FunctionAnalysisManager functions;
    llvm::CGSCCAnalysisManager cgscc;
    llvm::ModuleAnalysisManager modules;
    llvm::PassBuilder builder(&machine);
    builder.registerModuleAnalyses(modules);
    builder.registerCGSCCAnalyses(cgscc);
    builder.registerFunctionAnalyses(functions);
    builder.registerLoopAnalyses(loops);
    builder.crossRegisterProxies(loops, functions, cgscc, modules);
    llvm::ModulePassManager pipeline = builder.buildO0DefaultPipeline(llvm::OptimizationLevel::O0);
    pipeline.run(module, modules);
  }

  bool emitWithLLVM(llvm::Module& module, llvm::TargetMachine& machine, const llvm::Triple& triple, const Diagnostics& diagnostics,
                    std::string& object, std::string& error)
  {
    runO0Pipeline(module, machine);
    llvm::SmallVector<char, 0> buffer;
    llvm::raw_svector_ostream out(buffer);
    llvm::legacy::PassManager codegen;
    codegen.add(new llvm::TargetLibraryInfoWrapperPass(llvm::TargetLibraryInfoImpl(triple)));
    // (DisableVerify: the module was verified above.)
    ObjectPasses passes(codegen);
    if (machine.addPassesToEmitFile(passes, out, nullptr, llvm::CodeGenFileType::ObjectFile, /*DisableVerify*/ true))
    {
      error = "the target cannot emit an object file";
      return false;
    }
    codegen.run(module);
    if (!diagnostics.errors.empty())
    {
      error = diagnostics.errors;
      return false;
    }
    object.assign(buffer.data(), buffer.size());
    return true;
  }

  // A module text as LLVM's back end takes it: LLVM's module of it (readModule), verified, and the target machine of
  // its triple.
  struct LLVMModule
  {
    llvm::LLVMContext context;
    Diagnostics diagnostics{nullptr, {}};
    std::unique_ptr<llvm::Module> module;
    llvm::Triple triple;
    std::unique_ptr<llvm::TargetMachine> machine;
  };

  bool readWithLLVM(std::string_view ir, const BackendOptions& options, LLVMModule& read, std::string& error)
  {
    read.diagnostics.options = &options;
    read.context.setDiagnosticHandlerCallBack(&Diagnostics::handle, &read.diagnostics);
    std::string sourceName = std::filesystem::path(options.path).filename().string(); // (the `.file` symbol clang writes)
    read.module = readModule(ir, sourceName, read.context, error);
    if (!read.module)
      return false;
    // The IR checked before the back end sees it: an IR bug of kpp's is the verifier's message here,
    // never a crash in the back end or an object built from broken IR.
    {
      std::string text;
      llvm::raw_string_ostream out(text);
      if (llvm::verifyModule(*read.module, &out))
      {
        error = "LLVM's verifier: " + out.str();
        return false;
      }
    }
    // The target is the module's own (kpp's target triple and data layout); LLVM's must agree with it,
    // never replace it: a data layout of kpp's that is not LLVM's for the triple is kpp's error.
    std::string triple = read.module->getTargetTriple();
    if (triple.empty())
    {
      error = "the module names no target triple";
      return false;
    }
    std::string lookupError;
    const llvm::Target* target = llvm::TargetRegistry::lookupTarget(triple, lookupError);
    if (!target)
    {
      error = lookupError;
      return false;
    }
    // As clang -O0 -c -ffunction-sections -fdata-sections -ffp-contract=off sets them for its back end
    // (the driver's own compile line; `clang -###` shows the cc1 flags): sections per function and per
    // global (not in an --incremental-link build, whose compile line has neither), address-significance
    // tables, strict floating-point contraction, position-independent code, the generic x86-64 CPU; and
    // per target what Visual Studio's clang (windows) and llvm-mingw's (windows-gnu, the same LLVM
    // 19.1.7) set apart.
    read.triple = llvm::Triple(triple);
    const llvm::Triple& parsed = read.triple;
    llvm::TargetOptions targetOptions;
    targetOptions.FunctionSections = options.functionSections;
    targetOptions.DataSections = options.functionSections;
    targetOptions.EmitAddrsig = true;
    targetOptions.AllowFPOpFusion = llvm::FPOpFusion::Strict;
    // -mrelax-all, clang's own default at -O0 until LLVM 19: every jump is assembled in its long form at
    // once, so the assembler's layout relaxes nothing. 2.5% of this back end's time over the game's 256
    // modules, more over larger ones (a section is laid out again while any jump in it grows), for
    // objects 0.5% larger (2026-11-23). The clang compile line of an unoptimized module has the flag too
    // (ModuleCompile.cpp), so the two still make the same object.
    targetOptions.MCOptions.MCRelaxAll = true;
    if (parsed.isWindowsGNUEnvironment())
    {
      // llvm-mingw's: -fno-use-init-array (MinGW-w64's runtime runs the .ctors section, which LLVM
      // writes in reverse so that it runs in llvm.global_ctors' order), -exception-model=seh, and no
      // -mincremental-linker-compatible (lld links it, not link.exe /INCREMENTAL).
      targetOptions.UseInitArray = false;
      targetOptions.ExceptionModel = llvm::ExceptionHandling::WinEH;
    }
    else if (parsed.isOSWindows())
    {
      // Visual Studio's: objects link.exe /INCREMENTAL can patch, and constructors run in the order
      // llvm.global_ctors lists them (.CRT$XCU). LLVM's default (UseInitArray false: the legacy .ctors
      // section) emitted the list reversed, so the globals were built at startup in the opposite order
      // (found comparing the game's objects with clang's).
      targetOptions.MCOptions.MCIncrementalLinkerCompatible = true;
      targetOptions.UseInitArray = true;
    }
    else
      targetOptions.UseInitArray = true; // (Linux's .init_array, clang's -fuse-init-array there)
    const char* cpu = parsed.getArch() == llvm::Triple::x86_64 ? "x86-64" : parsed.isAArch64() ? "generic" : "";
    read.machine.reset(
      target->createTargetMachine(triple, cpu, "", targetOptions, llvm::Reloc::PIC_, std::nullopt, llvm::CodeGenOptLevel::None));
    if (!read.machine)
    {
      error = "no target machine for " + triple;
      return false;
    }
    std::string layout = read.machine->createDataLayout().getStringRepresentation();
    if (read.module->getDataLayoutStr() != layout)
    {
      error = "kpp's data layout \"" + read.module->getDataLayoutStr() + "\" is not LLVM's for " + triple + ": \"" + layout + "\"";
      return false;
    }
    return true;
  }

  // The module with only the bodies of the functions in kept and the aliases of those (the other object of the module has
  // them undefined): the rest of what it defines declared. Without withData (LLVM's half beside TPDE's, whose object has
  // them) its global variables are declared too, and it has none of its appending variables (the constructor and
  // destructor lists, llvm.used) and no debug information of its variables; withData (KPP_TEST_SPLIT_COFF's first half)
  // keeps them, and the aliases of the variables. A value of local linkage declared so stays dso_local: the reference
  // finds it in the same object. For a COFF target any value declared so is dso_local: its definition is in the same
  // object, and is reached as the whole module would reach it (not through MinGW's .refptr, as a variable another image
  // may define).
  void keepOnly(llvm::Module& module, const std::unordered_set<const llvm::Function*>& kept, bool withData = false)
  {
    const bool coff = llvm::Triple(module.getTargetTriple()).isOSBinFormatCOFF();
    for (llvm::Function& function : module)
      if (!function.isDeclaration() && !kept.count(&function))
      {
        bool local = function.hasLocalLinkage() || coff;
        function.deleteBody();
        function.setComdat(nullptr);
        if (local)
          function.setDSOLocal(true);
      }
    if (!withData)
    {
      for (llvm::GlobalVariable& global : llvm::make_early_inc_range(module.globals()))
      {
        if (global.hasAppendingLinkage())
        {
          global.eraseFromParent();
          continue;
        }
        if (global.isDeclaration())
          continue;
        bool local = global.hasLocalLinkage() || coff;
        global.setInitializer(nullptr);
        global.setLinkage(llvm::GlobalValue::ExternalLinkage);
        global.setComdat(nullptr);
        if (local)
          global.setDSOLocal(true);
      }
      // (TPDE's object describes the module's global variables and the types the unit keeps: LLVM's, the functions alone)
      for (llvm::GlobalVariable& global : module.globals())
        global.eraseMetadata(llvm::LLVMContext::MD_dbg);
      if (llvm::NamedMDNode* units = module.getNamedMetadata("llvm.dbg.cu"))
        for (llvm::MDNode* node : units->operands())
          if (auto* unit = llvm::dyn_cast<llvm::DICompileUnit>(node))
          {
            llvm::MDTuple* none = llvm::MDTuple::get(module.getContext(), {});
            unit->replaceGlobalVariables(none);
            unit->replaceRetainedTypes(none);
            unit->replaceEnumTypes(none);
          }
    }
    for (llvm::GlobalAlias& alias : llvm::make_early_inc_range(module.aliases()))
    {
      const llvm::GlobalObject* aliasee = alias.getAliaseeObject();
      if (const auto* function = llvm::dyn_cast_or_null<llvm::Function>(aliasee); function && kept.count(function))
        continue;
      if (withData && llvm::isa_and_nonnull<llvm::GlobalVariable>(aliasee))
        continue;
      bool local = alias.hasLocalLinkage() || coff;
      llvm::GlobalValue* declaration;
      if (auto* type = llvm::dyn_cast<llvm::FunctionType>(alias.getValueType()))
        declaration = llvm::Function::Create(type, llvm::GlobalValue::ExternalLinkage, alias.getAddressSpace(), "", &module);
      else
        declaration = new llvm::GlobalVariable(module, alias.getValueType(), false, llvm::GlobalValue::ExternalLinkage, nullptr, "", nullptr,
                                               alias.getThreadLocalMode(), alias.getAddressSpace());
      declaration->takeName(&alias);
      alias.replaceAllUsesWith(declaration);
      alias.eraseFromParent();
      if (local)
        declaration->setDSOLocal(true);
    }
  }

  // KPP_TEST_SPLIT_COFF (BackendOptions::splitCoff): the module's object for a COFF target made as TPDE's will be, two
  // objects merged (coffmerge.cpp), both of them LLVM's here. The module is always-inlined first, whole, so that each half
  // has its functions' code as one object would (and no half drops a function inlined into its callers that the other
  // half calls). Every other function definition is the second half's (a COMDAT's with the first of it; one of a COMDAT a
  // variable has too, the first's), and the second has the rest declared (keepOnly, as LLVM's beside TPDE's); the first
  // has the module's variables, its own functions and the rest declared, and the debug information of its variables and
  // the types the unit keeps, as TPDE's object will have (with --debug-info both halves have CodeView, made one). A value
  // of private linkage is made internal, and an unnamed one named: each object then names it in its symbol table, where
  // the other's reference to it finds it (coffmerge's localNames). Two halves that do not merge are
  // written beside the module's path (.first.o, .second.o). whole (KPP_TEST_SPLIT_COFF=whole): the module so prepared is
  // one object, the split's to be compared with.
  bool emitSplit(llvm::Module& module, llvm::TargetMachine& machine, const llvm::Triple& triple, const Diagnostics& diagnostics,
                 const std::string& path, bool whole, std::string& object, std::string& error)
  {
    runO0Pipeline(module, machine);
    for (llvm::Function& function : module)
      function.removeFnAttr(llvm::Attribute::AlwaysInline);
    std::vector<std::string> localNames;
    std::unordered_set<const llvm::Comdat*> ofVariables;
    for (llvm::GlobalValue& value : module.global_values())
    {
      if (value.hasPrivateLinkage())
        value.setLinkage(llvm::GlobalValue::InternalLinkage);
      if (!value.hasName() && !value.isDeclaration())
        value.setName("kpp.split.unnamed");
      if (value.hasLocalLinkage())
        localNames.push_back(value.getName().str());
      if (llvm::isa<llvm::GlobalVariable>(value) && value.getComdat())
        ofVariables.insert(value.getComdat());
    }
    std::unordered_set<const llvm::Function*> halves[2];
    std::unordered_map<const llvm::Comdat*, bool> comdats;
    bool toSecond = false;
    for (llvm::Function& function : module)
    {
      if (function.isDeclaration())
        continue;
      bool second = toSecond;
      if (const llvm::Comdat* comdat = function.getComdat())
        second = !ofVariables.count(comdat) && comdats.emplace(comdat, toSecond).first->second;
      toSecond = !toSecond;
      halves[second].insert(&function);
    }
    if (whole || halves[0].empty() || halves[1].empty())
      return emitWithLLVM(module, machine, triple, diagnostics, object, error);
    llvm::ValueToValueMapTy map;
    std::unique_ptr<llvm::Module> first = llvm::CloneModule(module, map);
    std::unordered_set<const llvm::Function*> firstKept;
    for (const llvm::Function* function : halves[0])
      firstKept.insert(llvm::cast<llvm::Function>(map[function]));
    keepOnly(*first, firstKept, true);
    keepOnly(module, halves[1]);
    std::string objects[2];
    if (!emitWithLLVM(*first, machine, triple, diagnostics, objects[0], error) ||
        !emitWithLLVM(module, machine, triple, diagnostics, objects[1], error))
      return false;
    std::unordered_set<std::string_view> names(localNames.begin(), localNames.end());
    if (!mergeCoffObjects(objects[0], objects[1], names, object, error))
    {
      std::ofstream(path + ".first.o", std::ios::binary).write(objects[0].data(), std::streamsize(objects[0].size()));
      std::ofstream(path + ".second.o", std::ios::binary).write(objects[1].data(), std::streamsize(objects[1].size()));
      error = "KPP_TEST_SPLIT_COFF: the module's two objects do not merge (" + path + ".first.o, " + path + ".second.o): " + error;
      return false;
    }
    return true;
  }

#ifdef KPP_WITH_TPDE
  // KPP_BACKEND=tpde: TPDE (third_party/tpde), a back end of one pass over the IR, compiles the module's functions and
  // LLVM the few TPDE does not take; the two objects are merged into one (elfmerge.cpp).

  // A function TPDE is left none of, known before it tries:
  // - one with vector values: TPDE takes some, but splits most into their elements; the game made its seed-12345 map with
  //   20% more CPU time than LLVM's build where its 153 such functions were TPDE's, 5% with them LLVM's (2026-12-07);
  // - inline asm other than what TPDE writes itself (none, a nop, pause, int3: kpp's spin waits), and x86's own
  //   intrinsics, which it takes none of;
  // - one that calls a function that returns twice (setjmp: the call's returns_twice, Emitter::cReturnsTwice), which TPDE
  //   does not know of: after a value's last use in its order of the blocks it gives the value's stack slot to another
  //   value, and that order may put the path that ends in longjmp after the uses that the second return reaches, so that
  //   a value read there (a parameter or a reference variable read as itself, `this`) was another's by then; LLVM's -O0
  //   keeps each value's slot its own.
  // (Any other function TPDE fails on goes to LLVM too: compileWithTpde.)
  bool beyondTpde(const llvm::Function& function)
  {
    auto vector = [](const llvm::Value* value) { return value->getType()->isVectorTy(); };
    for (const llvm::Argument& argument : function.args())
      if (vector(&argument))
        return true;
    if (function.getReturnType()->isVectorTy())
      return true;
    for (const llvm::BasicBlock& block : function)
      for (const llvm::Instruction& instruction : block)
        if (vector(&instruction) || llvm::any_of(instruction.operands(), [&](const llvm::Use& operand) { return vector(operand.get()); }))
          return true;
        else if (const auto* call = llvm::dyn_cast<llvm::CallBase>(&instruction))
        {
          if (call->hasFnAttr(llvm::Attribute::ReturnsTwice))
            return true;
          if (const auto* inlineAsm = llvm::dyn_cast<llvm::InlineAsm>(call->getCalledOperand()))
          {
            llvm::StringRef text = inlineAsm->getAsmString();
            if (!call->getType()->isVoidTy() || call->arg_size() != 0 || !(text.empty() || text == "nop" || text == "pause" || text == "int3"))
              return true;
          }
          else if (const llvm::Function* callee = call->getCalledFunction(); callee && callee->getName().starts_with("llvm.x86."))
            return true;
        }
    return false;
  }

  // The module as TPDE and LLVM both take it, so that the halves agree:
  // - "\1name", a C declaration's asm label (glibc's __isoc23_strtol): LLVM's mangler writes `name`, TPDE would write
  //   the \1. Where the module declares `name` too, the two declarations are one.
  // - a global variable without `align` (kpp writes none) at the data layout's preferred alignment, where LLVM places it:
  //   TPDE places it at 1 (a std::mutex so placed made futex fail).
  // - a private value internal: each half's object then names it in its symbol table (LLVM names no private one), where
  //   the other half's reference to it finds it (elfmerge's localNames).
  // - with ownConstants (an ELF object without a section for each function and variable), a constant that every module using
  //   it has its own copy of, and that nothing asks the address of (linkonce_odr and unnamed_addr: a string literal),
  //   internal: the linker would look its name up in every object that has it, a fifth of a debug build's definitions, and
  //   drop none of the copies, which are in no section of their own.
  bool prepareForTpde(llvm::Module& module, bool ownConstants, std::string& error)
  {
    std::vector<llvm::GlobalValue*> labelled;
    for (llvm::GlobalValue& value : module.global_values())
      if (value.getName().starts_with("\1"))
        labelled.push_back(&value);
    for (llvm::GlobalValue* value : labelled)
    {
      std::string name = value->getName().drop_front(1).str();
      llvm::GlobalValue* existing = module.getNamedValue(name);
      if (!existing)
      {
        value->setName(name);
        continue;
      }
      if (!value->isDeclaration() || !existing->isDeclaration() || value->getValueID() != existing->getValueID())
      {
        error = "the module has both \"\\1" + name + "\" and \"" + name + "\", which TPDE cannot tell apart";
        return false;
      }
      value->replaceAllUsesWith(existing);
      value->eraseFromParent();
    }
    const llvm::DataLayout& layout = module.getDataLayout();
    for (llvm::GlobalVariable& global : module.globals())
      if (!global.getAlign() && !global.isDeclaration() && !global.hasAppendingLinkage())
        global.setAlignment(layout.getPreferredAlign(&global));
    for (llvm::GlobalValue& value : module.global_values())
      if (value.hasPrivateLinkage())
        value.setLinkage(llvm::GlobalValue::InternalLinkage);
    if (ownConstants)
      for (llvm::GlobalVariable& global : module.globals())
        if (global.isConstant() && global.hasLinkOnceODRLinkage() && global.hasGlobalUnnamedAddr() && !global.isDeclaration())
        {
          global.setLinkage(llvm::GlobalValue::InternalLinkage);
          global.setComdat(nullptr);
        }
    return true;
  }

  // Module's object (an x86-64 ELF target's): TPDE's, with LLVM's of the functions TPDE does not take (withLLVM: LLVM's
  // object of a module) merged into it. A function TPDE fails on goes to LLVM with those, and TPDE compiles the module
  // again; where TPDE fails on the module itself (a global it does not take), LLVM compiles it whole, which a warning
  // says.
  bool compileWithTpde(llvm::Module& module, const llvm::Triple& triple, const BackendOptions& options,
                       const std::function<bool(llvm::Module&, std::string&, std::string&)>& withLLVM, std::string& object,
                       std::string& error)
  {
    if (!prepareForTpde(module, !options.functionSections, error))
      return false;
    std::vector<std::string> localNames;
    for (llvm::GlobalValue& value : module.global_values())
      if (value.hasLocalLinkage())
        localNames.push_back(value.getName().str());
    std::vector<llvm::Function*> llvmHalf;
    size_t functions = 0;
    for (llvm::Function& function : module)
      if (!function.isDeclaration())
      {
        ++functions;
        if (beyondTpde(function))
          llvmHalf.push_back(&function);
      }
    thread_local std::unique_ptr<tpde_llvm::LLVMCompiler> compiler;
    if (!compiler)
      compiler = tpde_llvm::LLVMCompiler::create(triple);
    if (!compiler)
    {
      error = "TPDE compiles no " + triple.str();
      return false;
    }
    // (LLVM's functions are declarations in TPDE's object: available_externally, which TPDE compiles none of)
    std::vector<std::pair<llvm::Function*, llvm::GlobalValue::LinkageTypes>> linkages;
    std::vector<uint8_t> tpdeObject;
    for (unsigned round = 0;; ++round)
    {
      for (size_t i = linkages.size(); i < llvmHalf.size(); ++i)
      {
        linkages.emplace_back(llvmHalf[i], llvmHalf[i]->getLinkage());
        llvmHalf[i]->setLinkage(llvm::GlobalValue::AvailableExternallyLinkage);
      }
      std::unique_ptr<tpde_llvm::DebugWriter> debug = tpdeDebugWriter(module); // (TPDE writes no DWARF of its own)
      compiler->debug_writer = debug.get();
      compiler->function_sections = options.functionSections;
      bool compiled = compiler->compile_to_elf(module, tpdeObject);
      compiler->debug_writer = nullptr;
      if (compiled)
        break;
      size_t before = llvmHalf.size();
      for (const std::string& name : compiler->failed_functions)
        if (llvm::Function* failed = module.getFunction(name); failed && !failed->isDeclarationForLinker())
          llvmHalf.push_back(failed);
      if (llvmHalf.size() == before || round == 2)
      {
        for (auto [function, linkage] : linkages)
          function->setLinkage(linkage);
        fprintf(stderr, "%s: warning: TPDE failed on module %u as a whole; LLVM compiled it\n", options.path.c_str(), options.module);
        if (options.counts)
        {
          options.counts->wholeModules += 1;
          options.counts->llvmFunctions += functions;
        }
        return withLLVM(module, object, error);
      }
      if (options.counts)
        options.counts->again += 1;
    }
    for (auto [function, linkage] : linkages)
      function->setLinkage(linkage);
    if (options.counts)
    {
      options.counts->tpdeFunctions += functions - llvmHalf.size();
      options.counts->llvmFunctions += llvmHalf.size();
    }
    if (llvmHalf.empty())
    {
      object.assign(reinterpret_cast<const char*>(tpdeObject.data()), tpdeObject.size());
      return true;
    }
    keepOnly(module, std::unordered_set<const llvm::Function*>(llvmHalf.begin(), llvmHalf.end()));
    std::string llvmObject;
    if (!withLLVM(module, llvmObject, error))
      return false;
    std::unordered_set<std::string_view> names(localNames.begin(), localNames.end());
    if (!mergeElfObjects(std::string_view(reinterpret_cast<const char*>(tpdeObject.data()), tpdeObject.size()), llvmObject, names, object, error))
    {
      error = "TPDE's and LLVM's objects of the module do not merge: " + error;
      return false;
    }
    return true;
  }

  // TPDE from kir (src/Kir, KPP_KIR): kpp's own reading of the module text, which tpde-kir (third_party/tpde/README.md), a
  // copy of tpde-llvm over kir, compiles to the object tpde-llvm makes of LLVM's module, byte for byte. The steps are
  // those above, over kir's module: LLVM reads the text only where it compiles some of the module's functions.

  // Whether constant `value` is a thread-local global or names one (through constant expressions).
  bool namesThreadLocal(const kir::Value* value)
  {
    if (const auto* global = llvm::dyn_cast<kir::GlobalValue>(value))
      return global->isThreadLocal();
    if (const auto* withOperands = llvm::dyn_cast<kir::ConstantWithOperands>(value))
      for (const kir::Constant* operand : withOperands->operands())
        if (namesThreadLocal(operand))
          return true;
    return false;
  }

  // Whether a Windows function's exception handling is what TPDE's funclets do not take and kpp's code has (tpde-kir's
  // KirAdaptor::analyze_funclets refuses it too, and more, but only once TPDE compiles the module, which a refusal makes
  // it do again without the function): a landingpad; a dynamic or over-aligned alloca beside Windows' pads (the unwinder
  // gives a funclet and a catch the frame's rsp); a cleanup whose blocks loop (an array's elements destroyed one by one).
  bool windowsPadsBeyondTpde(const kir::Function& function)
  {
    bool pads = false;
    for (const kir::BasicBlock& block : function)
      if (const kir::Instruction* pad = block.getFirstNonPHI())
        switch (pad->getOpcode())
        {
          case kir::Instruction::LandingPad:
            return true;
          case kir::Instruction::CleanupPad:
          case kir::Instruction::CatchSwitch:
          case kir::Instruction::CatchPad:
            pads = true;
            break;
          default:
            break;
        }
    if (!pads)
      return false;
    for (const kir::BasicBlock& block : function)
      for (const kir::Instruction& instruction : block)
        if (const auto* alloca = llvm::dyn_cast<kir::AllocaInst>(&instruction);
            alloca && (!alloca->isStaticAlloca() || alloca->getAlign().value() > 16))
          return true;
    // (a depth-first walk of each cleanup's blocks by their normal edges: 1 on the path, 2 done)
    std::vector<uint8_t> state(function.blockCount, 0);
    std::vector<std::pair<const kir::BasicBlock*, unsigned>> path;
    for (const kir::BasicBlock& entry : function)
    {
      const kir::Instruction* pad = entry.getFirstNonPHI();
      if (!pad || pad->getOpcode() != kir::Instruction::CleanupPad || state[entry.getNumber()] != 0)
        continue;
      path.emplace_back(&entry, 0);
      state[entry.getNumber()] = 1;
      while (!path.empty())
      {
        auto& [block, next] = path.back();
        if (next == block->successorCount())
        {
          state[block->getNumber()] = 2;
          path.pop_back();
          continue;
        }
        const kir::BasicBlock* successor = block->successor(next++);
        if (successor->isEHPad())
          continue;
        if (state[successor->getNumber()] == 1)
          return true;
        if (state[successor->getNumber()] == 0)
        {
          state[successor->getNumber()] = 1;
          path.emplace_back(successor, 0);
        }
      }
    }
    return false;
  }

  // beyondTpde, of kir's function. For a COFF target (coff: Windows, where TPDE writes no thread-local access,
  // third_party/tpde/README.md) also:
  // - one whose exception handling TPDE does not take (windowsPadsBeyondTpde); TPDE takes catchswitches and their
  //   catchpads (a try's catch, the catchswitch of a noexcept function that may throw, target.hpp's seh()) and
  //   cleanuppads (funclets: a local's destructor run while an exception passes), writing their scope table;
  // - one that reaches a thread-local variable (llvm.threadlocal.address, or the variable named otherwise);
  // - one that is dllexport, or a weak definition outside a comdat (a C header's inline function), of which TPDE writes
  //   no COFF.
  bool beyondTpde(const kir::Function& function, bool coff)
  {
    if (coff && function.dllStorage == kir::GlobalValue::DLLExportStorageClass)
      return true;
    if (coff && function.isWeakForLinker() && !function.getComdat())
      return true;
    if (coff && function.hasPersonalityFn() && windowsPadsBeyondTpde(function))
      return true;
    for (unsigned i = 0; i < function.argCount; ++i)
      if (function.args[i].getType()->isVectorTy())
        return true;
    if (function.getReturnType()->isVectorTy())
      return true;
    for (const kir::BasicBlock& block : function)
      for (const kir::Instruction& instruction : block)
      {
        if (instruction.getType()->isVectorTy())
          return true;
        for (const kir::Value* operand : instruction.operands())
          if (operand->getType()->isVectorTy() || (coff && namesThreadLocal(operand)))
            return true;
        const auto* call = llvm::dyn_cast<kir::CallBase>(&instruction);
        if (!call)
          continue;
        if (coff && call->getIntrinsicID() == kir::Intrinsic::threadlocal_address)
          return true;
        if (call->hasFnAttr(kir::Attribute::ReturnsTwice))
          return true;
        if (const auto* inlineAsm = llvm::dyn_cast<kir::InlineAsm>(call->getCalledOperand()))
        {
          llvm::StringRef text = inlineAsm->getAsmString();
          if (!call->getType()->isVoidTy() || call->arg_size() != 0 || !(text.empty() || text == "nop" || text == "pause" || text == "int3"))
            return true;
        }
        else if (const kir::Function* callee = call->getCalledFunction(); callee && callee->getName().starts_with("llvm.x86."))
          return true;
      }
    return false;
  }

  // `constant` made `to` where it is `from`, and so each of its operands.
  void replaceIn(kir::Constant*& constant, kir::GlobalValue* from, kir::GlobalValue* to)
  {
    if (constant == from)
    {
      constant = to;
      return;
    }
    if (auto* withOperands = llvm::dyn_cast<kir::ConstantWithOperands>(constant))
      for (unsigned i = 0; i < withOperands->operandCount; ++i)
        replaceIn(withOperands->operandList[i], from, to);
  }

  // Global `from` replaced by `to` in each operand that names it, as LLVM's replaceAllUsesWith replaces it.
  void replaceGlobal(kir::Module& module, kir::GlobalValue* from, kir::GlobalValue* to)
  {
    auto value = [&](kir::Value*& operand)
    {
      if (operand == from)
        operand = to;
      else if (auto* withOperands = llvm::dyn_cast<kir::ConstantWithOperands>(operand))
      {
        kir::Constant* constant = withOperands;
        replaceIn(constant, from, to);
      }
    };
    for (kir::GlobalVariable* global : module.globalVariables)
      if (global->initializer)
        replaceIn(global->initializer, from, to);
    for (kir::GlobalAlias* alias : module.aliases)
      replaceIn(alias->aliasee, from, to);
    for (kir::Function* function : module.functions)
    {
      if (function->personality)
        replaceIn(function->personality, from, to);
      for (kir::BasicBlock& block : *function)
        for (kir::Instruction& instruction : block)
        {
          for (unsigned i = 0; i < instruction.operandCount; ++i)
            value(instruction.operandList[i]);
          if (auto* call = llvm::dyn_cast<kir::CallBase>(&instruction))
            value(call->callee);
        }
    }
  }

  // prepareForTpde, of kir's module.
  bool prepareForTpde(kir::Module& module, bool ownConstants, std::string& error)
  {
    std::vector<kir::GlobalValue*> labelled; // (in LLVM's order of a module's values: functions, variables, aliases)
    auto collect = [&](const auto& values)
    {
      for (kir::GlobalValue* value : values)
        if (value->getName().starts_with("\1"))
          labelled.push_back(value);
    };
    collect(module.functions);
    collect(module.globalVariables);
    collect(module.aliases);
    for (kir::GlobalValue* value : labelled)
    {
      std::string_view name = value->name.substr(1);
      kir::GlobalValue* existing = module.getNamedValue(name);
      if (!existing)
      {
        value->name = name;
        bool made = false;
        module.names->globals.insert(name, NameHash::hash(name.data(), name.size()), made) = value;
        continue;
      }
      if (!value->isDeclaration() || !existing->isDeclaration() || value->getValueID() != existing->getValueID())
      {
        error = "the module has both \"\\1" + std::string(name) + "\" and \"" + std::string(name) + "\", which TPDE cannot tell apart";
        return false;
      }
      replaceGlobal(module, value, existing);
      auto erase = [&](auto& values)
      {
        auto at = std::find(values.begin(), values.end(), value);
        for (auto later = values.erase(at); later != values.end(); ++later)
          (*later)->index -= 1;
      };
      if (value->getValueID() == kir::Value::FunctionVal)
        erase(module.functions);
      else if (value->getValueID() == kir::Value::GlobalVariableVal)
        erase(module.globalVariables);
      else
        erase(module.aliases);
    }
    for (kir::GlobalVariable* global : module.globalVariables)
      if (!global->getAlign() && !global->isDeclaration() && !global->hasAppendingLinkage())
        global->setAlignment(module.layout.getPreferredAlign(global));
    auto internal = [](const auto& values)
    {
      for (kir::GlobalValue* value : values)
        if (value->hasPrivateLinkage())
          value->setLinkage(kir::GlobalValue::InternalLinkage);
    };
    internal(module.functions);
    internal(module.globalVariables);
    internal(module.aliases);
    if (ownConstants)
      for (kir::GlobalVariable* global : module.globalVariables)
        if (global->isConstant() && global->hasLinkOnceODRLinkage() && global->hasGlobalUnnamedAddr() && !global->isDeclaration())
        {
          global->setLinkage(kir::GlobalValue::InternalLinkage);
          global->comdat = nullptr;
          global->dsoLocal = true;
        }
    return true;
  }

  // A module's whole text where the back end needs it: the text it was given, or its pieces' (BackendOptions::wholeText),
  // written out the first time it is asked for.
  struct WholeText
  {
    std::string_view given;
    const BackendOptions& options;
    std::string made;
    bool asked = false;

    std::string_view get()
    {
      if (!given.empty() || !options.wholeText)
        return given;
      if (!asked)
      {
        made = options.wholeText();
        asked = true;
      }
      return made;
    }
  };

  // compileWithTpde, of kir's module of text ir (or of its pieces): where TPDE leaves functions to LLVM, LLVM compiles them
  // from its own reading of the part of the text they need (kir::sliceFor, of the pieces as of the text; readWithLLVM,
  // which verifies it), the module where TPDE fails on it from the whole text. Where LLVM's reader or verifier rejects a
  // slice (a mistake of the slice's, unless the whole text is rejected too), the whole text is LLVM's, which a warning says
  // (strict: an error).
  bool compileFromKir(kir::Module& module, WholeText& ir, const BackendOptions& options, bool strict, std::string& object,
                      std::string& error)
  {
    llvm::Triple triple(module.getTargetTriple());
    const bool coff = triple.isOSBinFormatCOFF();
    if (triple.getArch() != llvm::Triple::x86_64 || !(triple.isOSBinFormatELF() || coff))
    {
      error = "TPDE compiles no " + triple.str() + " from kir";
      return false;
    }
    // (what LLVM's verifier checks and kir's reader does not: an IR bug of kpp's fails the module, as it does where LLVM
    // reads it, and is never compiled)
    if (!kir::verify(module, error))
    {
      error = "kir's check of the IR: " + error;
      return false;
    }
    // (the functions LLVM compiles that are known before TPDE tries, and their slice, of the module as read)
    std::vector<kir::Function*> llvmHalf;
    size_t functions = 0;
    for (kir::Function* function : module.functions)
      if (!function->isDeclaration())
      {
        ++functions;
        if (beyondTpde(*function, coff))
          llvmHalf.push_back(function);
      }
    std::string slice, unsliced;
    if (!llvmHalf.empty() && !kir::sliceFor(module, std::vector<const kir::Function*>(llvmHalf.begin(), llvmHalf.end()), slice, unsliced))
      slice.clear();
    size_t sliced = llvmHalf.size();
    const bool ownConstants = !coff && !options.functionSections;
    if (!prepareForTpde(module, ownConstants, error))
      return false;
    if (options.funcletLayoutCheck && coff)
    {
      tpde_kir::KirCompiler::FuncletLayoutCheck check = tpde_kir::KirCompiler::check_funclet_layout(module);
      std::string refused;
      for (const auto& [name, why] : check.refused)
        refused += "; refused " + name + ": " + why;
      fprintf(stderr, "%s: note: funclet layout: %u functions, %u funclets, %zu refused%s\n", options.path.c_str(), check.functions,
              check.funclets, check.refused.size(), refused.c_str());
      if (!check.broken.empty())
      {
        error = "the funclet layout of " + check.broken[0].first + " breaks a rule: " + check.broken[0].second;
        return false;
      }
    }
    std::vector<std::string_view> localNames;
    auto local = [&](const auto& values)
    {
      for (const kir::GlobalValue* value : values)
        if (value->hasLocalLinkage())
          localNames.push_back(value->name);
    };
    local(module.functions);
    local(module.globalVariables);
    local(module.aliases);
    using KirTarget = tpde_kir::KirCompiler::Target;
    const KirTarget target = !coff                                ? KirTarget::x86_64_linux
                             : triple.isWindowsGNUEnvironment() ? KirTarget::x86_64_windows_gnu
                                                                : KirTarget::x86_64_windows_msvc;
    thread_local std::unique_ptr<tpde_kir::KirCompiler> compilers[3]; // (by target)
    std::unique_ptr<tpde_kir::KirCompiler>& compiler = compilers[int(target)];
    if (!compiler)
      compiler = tpde_kir::KirCompiler::create(target);
    // (LLVM's functions are declarations in TPDE's object: available_externally, which TPDE compiles none of)
    std::vector<uint8_t> tpdeObject;
    size_t declared = 0;
    for (unsigned round = 0;; ++round)
    {
      for (; declared < llvmHalf.size(); ++declared)
        llvmHalf[declared]->setLinkage(kir::GlobalValue::AvailableExternallyLinkage);
      // (its functions' debug information: kir's, DWARF in ELF, CodeView in COFF)
      std::vector<std::string> unplaced;
      std::vector<std::string>* unplacedOut = options.unplacedVariables ? &unplaced : nullptr;
      std::unique_ptr<tpde_kir::DebugWriter> debug =
        coff ? kirCodeViewWriter(module, unplacedOut) : kirDebugWriter(module, unplacedOut);
      compiler->debug_writer = debug.get();
      compiler->function_sections = options.functionSections;
      bool compiled = compiler->compile_to_object(module, tpdeObject);
      compiler->debug_writer = nullptr;
      if (compiled)
        for (const std::string& variable : unplaced)
          fprintf(stderr, "%s: warning: TPDE's debug information places variable %s nowhere\n", options.path.c_str(),
                  variable.c_str());
      if (!compiler->internal_error.empty())
      {
        // (TPDE's check of what it wrote failed: an error, never a function left to LLVM in silence)
        error = "internal error: " + compiler->internal_error;
        return false;
      }
      if (compiled)
        break;
      size_t before = llvmHalf.size();
      for (const std::string& name : compiler->failed_functions)
        if (kir::Function* failed = module.getFunction(name); failed && !failed->isDeclarationForLinker())
          llvmHalf.push_back(failed);
      if (llvmHalf.size() == before || round == 2)
      {
        fprintf(stderr, "%s: warning: TPDE failed on module %u as a whole; LLVM compiled it\n", options.path.c_str(), options.module);
        if (options.counts)
        {
          options.counts->wholeModules += 1;
          options.counts->llvmFunctions += functions;
        }
        LLVMModule read;
        if (!readWithLLVM(ir.get(), options, read, error) || !prepareForTpde(*read.module, ownConstants, error))
          return false;
        return emitWithLLVM(*read.module, *read.machine, read.triple, read.diagnostics, object, error);
      }
      if (options.counts)
        options.counts->again += 1;
    }
    if (options.counts)
    {
      options.counts->tpdeFunctions += functions - llvmHalf.size();
      options.counts->llvmFunctions += llvmHalf.size();
    }
    if (llvmHalf.empty())
    {
      object.assign(reinterpret_cast<const char*>(tpdeObject.data()), tpdeObject.size());
      return true;
    }
    // (a function TPDE failed on is not in the slice: of a module read from its pieces, the slice of all of LLVM's, of its
    // pieces read again as they were, so that its whole text is never written for them)
    if (llvmHalf.size() != sliced && options.pieces)
    {
      std::string unread, why;
      slice.clear();
      if (std::unique_ptr<kir::Module> again = kir::readModule(*options.pieces, options.attributes, unread))
      {
        std::vector<const kir::Function*> all;
        for (const kir::Function* function : llvmHalf)
        {
          const kir::Function* same = again->getFunction(function->name);
          if (!same)
            same = again->getFunction("\1" + std::string(function->name)); // (prepareForTpde took its label's mark off)
          if (same)
            all.push_back(same);
        }
        if (all.size() == llvmHalf.size() && kir::sliceFor(*again, all, slice, why))
          sliced = llvmHalf.size();
        else
          slice.clear();
      }
    }
    std::unique_ptr<LLVMModule> read = std::make_unique<LLVMModule>();
    if (!slice.empty() && llvmHalf.size() == sliced && !readWithLLVM(slice, options, *read, error))
    {
      std::string sliceError = error;
      read = std::make_unique<LLVMModule>();
      if (!readWithLLVM(ir.get(), options, *read, error))
        return false;
      if (strict)
      {
        error = "LLVM's reading of the slice of the module's text kir made failed, of the whole text not: " + sliceError;
        return false;
      }
      fprintf(stderr, "%s: warning: LLVM's reading of the slice of module %u that kir made failed (%s); LLVM read the whole text\n",
              options.path.c_str(), options.module, sliceError.c_str());
    }
    else if (!read->module && !readWithLLVM(ir.get(), options, *read, error))
      return false;
    if (!prepareForTpde(*read->module, ownConstants, error))
      return false;
    std::unordered_set<const llvm::Function*> half;
    for (const kir::Function* function : llvmHalf)
    {
      const llvm::Function* same = read->module->getFunction(function->getName());
      if (!same || same->isDeclaration())
      {
        error = "LLVM's module of the text defines no function " + function->getName().str() + ", which kir's does";
        return false;
      }
      half.insert(same);
    }
    keepOnly(*read->module, half);
    // (on Windows, where half of a module's functions may be LLVM's, an alwaysinline function of LLVM's that LLVM's
    // always-inliner inlines into all its callers in LLVM's half would be deleted from its object, and TPDE's half may call
    // it: one that could be deleted so is kept, llvm.compiler.used, which writes nothing into a COFF object)
    if (coff)
    {
      std::vector<llvm::GlobalValue*> kept;
      for (llvm::Function& function : *read->module)
        if (half.count(&function) && function.hasFnAttribute(llvm::Attribute::AlwaysInline) && function.isDiscardableIfUnused())
          kept.push_back(&function);
      if (!kept.empty())
        llvm::appendToCompilerUsed(*read->module, kept);
    }
    std::string llvmObject;
    if (!emitWithLLVM(*read->module, *read->machine, read->triple, read->diagnostics, llvmObject, error))
      return false;
    std::unordered_set<std::string_view> names(localNames.begin(), localNames.end());
    std::string_view tpdeHalf(reinterpret_cast<const char*>(tpdeObject.data()), tpdeObject.size());
    if (coff ? !mergeCoffObjects(tpdeHalf, llvmObject, names, object, error) : !mergeElfObjects(tpdeHalf, llvmObject, names, object, error))
    {
      error = "TPDE's and LLVM's objects of the module do not merge: " + error;
      return false;
    }
    return true;
  }
#endif

  // Module's object from LLVM's module of its text ir: with KPP_BACKEND=tpde, TPDE's and LLVM's (compileWithTpde) for an
  // ELF target, LLVM's for a COFF one (TPDE takes a COFF target's module from kir alone: where kir's reader does not read it,
  // LLVM compiles it whole, counted so; byLLVM set), otherwise LLVM's (with KPP_TEST_SPLIT_COFF, two of LLVM's merged:
  // emitSplit).
  bool compileFromLLVM(std::string_view ir, const BackendOptions& options, std::string& object, std::string& error,
                       bool* byLLVM = nullptr)
  {
    LLVMModule read;
    if (!readWithLLVM(ir, options, read, error))
      return false;
#ifdef KPP_WITH_TPDE
    if (options.tpde && read.triple.isOSBinFormatCOFF())
    {
      if (byLLVM)
        *byLLVM = true;
      if (options.counts)
      {
        options.counts->wholeModules += 1;
        for (const llvm::Function& function : *read.module)
          if (!function.isDeclaration())
            options.counts->llvmFunctions += 1;
      }
    }
    else if (options.tpde)
    {
      auto withLLVM = [&](llvm::Module& half, std::string& halfObject, std::string& halfError)
      {
        return emitWithLLVM(half, *read.machine, read.triple, read.diagnostics, halfObject, halfError);
      };
      return compileWithTpde(*read.module, read.triple, options, withLLVM, object, error);
    }
#endif
    if (options.splitCoff != BackendOptions::SplitCoff::Off && read.triple.isOSBinFormatCOFF())
      return emitSplit(*read.module, *read.machine, read.triple, read.diagnostics, options.path, options.splitCoff == BackendOptions::SplitCoff::Whole,
                       object, error);
    return emitWithLLVM(*read.module, *read.machine, read.triple, read.diagnostics, object, error);
  }
}

bool compileModule(std::string_view ir, const BackendOptions& options, std::string& object, std::string& error)
{
  initializeTargets();
  Compiling current{ir, &options};
  compiling = &current;
  struct Done
  {
    ~Done() { compiling = nullptr; }
  } done;
#ifdef KPP_WITH_TPDE
  // KPP_KIR, for KPP_BACKEND=tpde: not set, TPDE compiles from kir's module of the module's pieces (options.pieces, its text
  // empty: the driver hands them over, ModulePieces.hpp) or of its text (compileFromKir); "off", from LLVM's module of the
  // text (compileFromLLVM); "check", from both, the module failing where the two objects differ (written beside the
  // module's path then, as .kir.o and .llvm.o) or where kir's reader does not read the text; and with the module's pieces,
  // from kir's module of them too, the module failing where its object is not the text's (.pieces.o and .kir.o) or where
  // kir's reader does not read them. A module kir's reader does not read (KirReader.cpp: what kpp's code generation
  // writes) is LLVM's to compile from its text, which a warning says.
  if (options.tpde)
  {
    const char* choice = std::getenv("KPP_KIR");
    std::string_view kir = choice ? choice : "";
    if (!kir.empty() && kir != "off" && kir != "check")
    {
      error = "KPP_KIR is \"" + std::string(kir) + "\": it is \"off\" (TPDE compiles from LLVM's module), \"check\" (from kir's " +
              "and LLVM's, compared) or not set (from kir's)";
      return false;
    }
    if (kir != "off")
    {
      std::string unread;
      WholeText whole{ir, options};
      // (the module's pieces alone, read where they are: ModulePieces.hpp)
      if (ir.empty() && options.pieces)
      {
        std::unique_ptr<kir::Module> module = kir::readModule(*options.pieces, options.attributes, unread);
        if (module)
          return compileFromKir(*module, whole, options, false, object, error);
        bool byLLVM = false;
        if (!compileFromLLVM(whole.get(), options, object, error, &byLLVM))
          return false;
        fprintf(stderr, "%s: warning: kir's reader does not read module %u's pieces (%s); %s\n", options.path.c_str(), options.module,
                unread.c_str(), byLLVM ? "LLVM compiled it" : "TPDE compiled it from LLVM's module");
        return true;
      }
      std::unique_ptr<kir::Module> module = kir::readModule(ir, unread);
      if (module && kir.empty())
        return compileFromKir(*module, whole, options, false, object, error);
      if (module)
      {
        std::string kirObject;
        if (!compileFromKir(*module, whole, options, true, kirObject, error))
          return false;
        module.reset();
        BackendOptions alone = options; // (counted once)
        alone.counts = nullptr;
        // (the module's pieces, where the driver has them: kir's module of them gives the object of its text, ModulePieces.hpp)
        if (options.pieces)
        {
          std::unique_ptr<kir::Module> fromPieces = kir::readModule(*options.pieces, options.attributes, unread);
          if (!fromPieces)
          {
            error = "KPP_KIR=check: kir's reader does not read the module's pieces, which it reads in their text: " + unread;
            return false;
          }
          std::string piecesObject;
          if (!compileFromKir(*fromPieces, whole, alone, true, piecesObject, error))
          {
            error = "KPP_KIR=check: of the module's pieces: " + error;
            return false;
          }
          if (piecesObject != kirObject)
          {
            size_t at = 0;
            while (at < piecesObject.size() && at < kirObject.size() && piecesObject[at] == kirObject[at])
              at++;
            std::ofstream(options.path + ".kir.o", std::ios::binary).write(kirObject.data(), std::streamsize(kirObject.size()));
            std::ofstream(options.path + ".pieces.o", std::ios::binary).write(piecesObject.data(), std::streamsize(piecesObject.size()));
            error = "KPP_KIR=check: TPDE's object of the module from kir's module of its pieces (" + std::to_string(piecesObject.size()) +
                    " bytes) is not its object from kir's module of its text (" + std::to_string(kirObject.size()) + " bytes), from byte " +
                    std::to_string(at) + " on: " + options.path + ".pieces.o, " + options.path + ".kir.o";
            return false;
          }
        }
        if (!compileFromLLVM(ir, alone, object, error))
          return false;
        if (object == kirObject)
          return true;
        size_t at = 0;
        while (at < object.size() && at < kirObject.size() && object[at] == kirObject[at])
          at++;
        std::ofstream(options.path + ".kir.o", std::ios::binary).write(kirObject.data(), std::streamsize(kirObject.size()));
        std::ofstream(options.path + ".llvm.o", std::ios::binary).write(object.data(), std::streamsize(object.size()));
        error = "KPP_KIR=check: TPDE's object of the module from kir (" + std::to_string(kirObject.size()) + " bytes) is not its " +
                "object from LLVM's module (" + std::to_string(object.size()) + " bytes), from byte " + std::to_string(at) + " on: " +
                options.path + ".kir.o, " + options.path + ".llvm.o";
        return false;
      }
      bool byLLVM = false;
      if (!compileFromLLVM(ir, options, object, error, &byLLVM))
        return false;
      if (kir == "check")
      {
        error = "KPP_KIR=check: kir's reader does not read the module, which LLVM's does: " + unread;
        return false;
      }
      fprintf(stderr, "%s: warning: kir's reader does not read module %u (%s); %s\n", options.path.c_str(), options.module, unread.c_str(),
              byLLVM ? "LLVM compiled it" : "TPDE compiled it from LLVM's module");
      return true;
    }
  }
#endif
  if (ir.empty() && options.wholeText)
    return compileFromLLVM(options.wholeText(), options, object, error);
  return compileFromLLVM(ir, options, object, error);
}

#endif

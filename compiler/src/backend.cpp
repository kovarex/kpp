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

#include "irreader.hpp"
#ifdef KPP_WITH_TPDE
#include "elfmerge.hpp"
#include "tpdedwarf.hpp"
#include "tpde-llvm/LLVMCompiler.hpp"
#include <unordered_set>
#endif
#include "llvm/Analysis/TargetLibraryInfo.h"
#include "llvm/CodeGen/MachineFunctionPass.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/TargetInstrInfo.h"
#include "llvm/CodeGen/TargetSubtargetInfo.h"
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
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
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
      std::ofstream(compiling->options->path, std::ios::binary).write(compiling->ir.data(), std::streamsize(compiling->ir.size()));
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
  bool emitWithLLVM(llvm::Module& module, llvm::TargetMachine& machine, const llvm::Triple& triple, const Diagnostics& diagnostics,
                    std::string& object, std::string& error)
  {
    // clang's -O0 pipeline: the always-inliner (kpp's alwaysinline functions) and what else it runs.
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
  bool prepareForTpde(llvm::Module& module, std::string& error)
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
    return true;
  }

  // The module with only the bodies of the functions in llvmHalf and the aliases of those (TPDE's object has them
  // undefined): the rest of what it defines declared (TPDE's object has it), and none of its appending variables (the
  // constructor and destructor lists, llvm.used: TPDE's object has them). A value of local linkage declared so stays
  // dso_local: the reference finds it in the same object.
  void keepOnly(llvm::Module& module, const std::unordered_set<const llvm::Function*>& llvmHalf)
  {
    for (llvm::Function& function : module)
      if (!function.isDeclaration() && !llvmHalf.count(&function))
      {
        bool local = function.hasLocalLinkage();
        function.deleteBody();
        function.setComdat(nullptr);
        if (local)
          function.setDSOLocal(true);
      }
    for (llvm::GlobalVariable& global : llvm::make_early_inc_range(module.globals()))
    {
      if (global.hasAppendingLinkage())
      {
        global.eraseFromParent();
        continue;
      }
      if (global.isDeclaration())
        continue;
      bool local = global.hasLocalLinkage();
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
    for (llvm::GlobalAlias& alias : llvm::make_early_inc_range(module.aliases()))
    {
      if (const auto* function = llvm::dyn_cast_or_null<llvm::Function>(alias.getAliaseeObject()); function && llvmHalf.count(function))
        continue;
      bool local = alias.hasLocalLinkage();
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

  // Module's object (an x86-64 ELF target's): TPDE's, with LLVM's of the functions TPDE does not take (withLLVM: LLVM's
  // object of a module) merged into it. A function TPDE fails on goes to LLVM with those, and TPDE compiles the module
  // again; where TPDE fails on the module itself (a global it does not take), LLVM compiles it whole, which a warning
  // says.
  bool compileWithTpde(llvm::Module& module, const llvm::Triple& triple, const BackendOptions& options,
                       const std::function<bool(llvm::Module&, std::string&, std::string&)>& withLLVM, std::string& object,
                       std::string& error)
  {
    if (!prepareForTpde(module, error))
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
#endif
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
  llvm::LLVMContext context;
  Diagnostics diagnostics{&options, {}};
  context.setDiagnosticHandlerCallBack(&Diagnostics::handle, &diagnostics);
  std::string sourceName = std::filesystem::path(options.path).filename().string(); // (the `.file` symbol clang writes)
  std::unique_ptr<llvm::Module> module = readModule(ir, sourceName, context, error);
  if (!module)
    return false;
  // The IR checked before the back end sees it: an IR bug of kpp's is the verifier's message here,
  // never a crash in the back end or an object built from broken IR.
  {
    std::string text;
    llvm::raw_string_ostream out(text);
    if (llvm::verifyModule(*module, &out))
    {
      error = "LLVM's verifier: " + out.str();
      return false;
    }
  }
  // The target is the module's own (kpp's target triple and data layout); LLVM's must agree with it,
  // never replace it: a data layout of kpp's that is not LLVM's for the triple is kpp's error.
  std::string triple = module->getTargetTriple();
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
  llvm::Triple parsed(triple);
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
  std::unique_ptr<llvm::TargetMachine> machine(
    target->createTargetMachine(triple, cpu, "", targetOptions, llvm::Reloc::PIC_, std::nullopt, llvm::CodeGenOptLevel::None));
  if (!machine)
  {
    error = "no target machine for " + triple;
    return false;
  }
  std::string layout = machine->createDataLayout().getStringRepresentation();
  if (module->getDataLayoutStr() != layout)
  {
    error = "kpp's data layout \"" + module->getDataLayoutStr() + "\" is not LLVM's for " + triple + ": \"" + layout + "\"";
    return false;
  }
#ifdef KPP_WITH_TPDE
  if (options.tpde)
  {
    auto withLLVM = [&](llvm::Module& half, std::string& halfObject, std::string& halfError)
    {
      return emitWithLLVM(half, *machine, parsed, diagnostics, halfObject, halfError);
    };
    return compileWithTpde(*module, parsed, options, withLLVM, object, error);
  }
#endif
  return emitWithLLVM(*module, *machine, parsed, diagnostics, object, error);
}

#endif

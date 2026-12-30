// struct Emitter, one per codegen thread: its state, and its members in the files it includes, each
// where it stood in codegen.cpp. Included by codegen.cpp and each Codegen/ translation unit; in
// namespace codegen (a file of its own since 2026-11-05). What is the current function's is its base,
// FunctionState.
#pragma once
#include <array>
#include <map>

#include "CodegenShared.hpp"

namespace codegen
{
  // How deep a class is followed through its bases and members, as the front end does (GlobalScope::Impl::maxNestedLevels), and an
  // operator-> returning a class with an operator-> (its maxArrowChain).
  inline constexpr int maxClassNesting = 4096, maxArrowChain = 256;
  // A class template's instances being laid out inside one another (buildStruct; the front end's maxInstanceBases).
  inline constexpr int maxInstancesBuilding = 1024;
  // Expressions and statements in one another, each rvalue and lvalue a level: a member chain counts two levels a member (1 GB stacks).
  inline constexpr int maxExpressionNesting = 2048;
#include "FunctionState.hpp"

  struct Emitter : FunctionState
  {
    struct SharedLock
    {
      SharedLock(SpinRecursiveMutex& m, int& depth) : lock(m), depth(depth) { ++depth; }
      ~SharedLock()
      {
        if (lock.owns_lock())
          --depth;
      }
      // (let go before its scope ends: a shared helper emitted without the lock, claimSharedHelper)
      void unlock()
      {
        lock.unlock();
        --depth;
      }

      std::unique_lock<SpinRecursiveMutex> lock;
      int& depth;
    };
    SharedLock sharedLock() { return SharedLock(sh.mutex, sharedDepth); }
    bool mayPublish() const { return sharedDepth == 1 && globalsDefining == 0; }
    // A function's definition (addDefinition), counted in result.functions; an incremental build
    // takes the count of the ones it drops off again.
    void addFunction(const std::string& name, const std::string& text, bool ownItself = false)
    {
      addDefinition(name, text, ownItself, true);
      ++sh.functions;
    }
    // What a first use emits, whichever user is first (a generic lambda's call operator for its
    // arguments, a lambda's function-pointer thunk; a lambda's call operator its closure's first writer
    // emits goes to lambdaHome's), goes to the module its name hashes to, as an
    // instantiation does (queueInstantiation): users in two modules emitted at once (callers of one
    // level) would otherwise move it between runs. Its owner stays the user's.
    struct NameHome
    {
      NameHome(Emitter& e, const std::string& name) : e(e), module(e.currentModule)
      {
        if (e.moduleCount > 1)
          e.currentModule = e.sh.homeModule(name);
      }
      NameHome(Emitter& e, unsigned home) : e(e), module(e.currentModule)
      {
        if (e.moduleCount > 1)
          e.currentModule = home;
      }
      ~NameHome() { e.currentModule = module; }

      Emitter& e;
      unsigned module;
    };
    struct ConstContextScope // restores constContext when an Unsupported leaves the fold
    {
      ConstContextScope(Emitter& e, Decl* d) : e(e), saved(e.constContext) { e.constContext = d; }
      ~ConstContextScope() { e.constContext = saved; }

      Emitter& e;
      Decl* saved;
    };
    struct ArgsScope
    {
      ArgsScope(Emitter& e, const TemplateArgs* args) : e(e), saved(e.currentArgs) { e.currentArgs = args; }
      ~ArgsScope() { e.currentArgs = saved; }

      Emitter& e;
      const TemplateArgs* saved;
    };

    struct Value
    {
      std::string text;         // IR operand; for class types the object's address
      const Ty* ty;             // Value type (never a reference)
      bool isTemporary = false; // Class temporary owned by the current full-expression
      // A class object's value category where rvalue knew it (Lvalue, Rvalue), for a ref-qualified
      // conversion operator (`operator int() &` converts no temporary; conversionObject).
      enum class Category : uint8_t { Unknown, Lvalue, Rvalue } category = Category::Unknown;
    };

    // Where a class converts to bool, which decides whether its explicit operator bool (kpp's unmarked
    // one) converts ([over.match.conv] 1.1, [conv] 4): Direct, a condition (`if (x)`, `!x`, `x && y`,
    // `x ? a : b`) or a direct-initialization, takes it; Copy (`bool b = x;`, an argument, a return,
    // an assignment) takes only the implicit conversions. Unknown, where the caller does not say: the
    // two must choose the same operator, else an error, never one of them by chance (until 2026-11-08
    // every conversion took it as a condition does: `bool b = x;` called the explicit operator bool
    // where C++ calls an implicit `operator int()`).
    enum class ConversionContext : uint8_t { Unknown, Direct, Copy };

    static bool isLambda(const Ty* t) { return t && t->kind == TyKind::Lambda && t->decl; }
    static bool isAggregate(const Ty* t) { return isClass(t) || isLambda(t); }
    // A parameter's LLVM type: a pointer for a class, a reference or a type not known yet; LLVM's empty struct for void
    // (design.md 8.5, void as a value: `Out& operator<<(Out&, void)`); else the type's own.
    std::string parameterType(const Ty* t, Node* at)
    {
      if (isAggregate(t) || t->isReference() || !t->isKnown())
        return "ptr";
      return types.unqualified(t)->kind == TyKind::Void ? "{}" : llType(t, at);
    }
    // A result that comes back through the caller's hidden result slot: a class, and a closure (a
    // lambda returned by value lives in memory like every closure; returned as an LLVM value, its
    // address and its bytes were confused: `ret %closure %o3`).
    static bool returnsInMemory(const Ty* t) { return isAggregate(t); }
    static LambdaExpr* lambdaOf(const Ty* t)
    {
      LambdaExpr* l = isLambda(t) && t->decl->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(t->decl)->lambda : nullptr;
      return l ? l->ofElement(t->value) : nullptr;
    }

    static bool isGenericLambda(const Ty* t) { LambdaExpr* l = lambdaOf(t); return l && !l->templateParams.empty(); }

    Emitter(GlobalScope& global, const SymbolTable& symbols, Shared& sh) : global(global), types(global.types()), symbols(symbols), sh(sh) {}

#include "Diagnostics.hpp"
#include "EmitterNames.hpp"
#include "Layout.hpp"
#include "ClassMetadata.hpp"
#include "ParameterPacks.hpp"
#include "Lambdas.hpp"
#include "DebugInfo.hpp"
#include "Functions.hpp"
#include "CCallingConvention.hpp"
#include "Calls.hpp"
#include "Constants.hpp"
#include "Values.hpp"
#include "ConstantData.hpp"
#include "Operators.hpp"
#include "SseBuiltins.hpp"
#include "Expressions.hpp"
#include "Scopes.hpp"
#include "Exceptions.hpp"
#include "ItaniumExceptions.hpp"
#include "Statements.hpp"
#include "InlineAsm.hpp"
#include "TypedUnions.hpp"
#include "ControlFlow.hpp"
#include "FunctionDefinitions.hpp"
#include "CoverageProbes.hpp"

    GlobalScope& global;
    TypeTable& types;
    const SymbolTable& symbols;
    Shared& sh;
    // The shared state, under the names the emitter has always used (see Shared). What the
    // emitter changes there it changes under sharedLock().
    CodegenResult& result = sh.result;
    SharedText& decls = sh.decls;
    SharedText& body = sh.body;
    SharedText& shared = sh.shared;
    unsigned& moduleCount = sh.moduleCount;
    std::vector<SharedText>& bodies = sh.bodies;
    std::vector<SharedText>& moduleDecls = sh.moduleDecls;
    std::vector<Shared::Startup>& startups = sh.startups;
    NameKeyMap<std::string>& threadLocalInits = sh.threadLocalInits;
    std::vector<NameKeySet>& vtablesIn = sh.vtablesIn;
    std::unordered_map<ParsedFile*, unsigned>& fileModule = sh.fileModule;
    NameKeyMap<unsigned>& definedIn = sh.definedIn;
    NameKeyMap<std::string>& declareLines = sh.declareLines;
    bool& debug = sh.debug;
    std::atomic<bool>& usesAssert = sh.usesAssert;
    std::atomic<bool>& usesThreadExit = sh.usesThreadExit;
    std::atomic<bool>& usesProgramExit = sh.usesProgramExit;
    NameKeyMap<const Ty*>& irTypeNames = sh.irTypeNames;
    std::unordered_map<const Ty*, StructInfo>& structs = sh.structs;
    std::unordered_map<const Ty*, StructInfo*>& structsByType = sh.structsByType;
    std::unordered_map<Decl*, std::string>& globals = sh.globals;
    bool& dyncastEmitted = sh.dyncastEmitted;
    NameKeyMap<std::string>& instanceGlobals = sh.instanceGlobals;
    NameSet& declaredNames = sh.declaredNames;
    std::unordered_map<const Ty*, ClosureInfo>& closures = sh.closures;
    NameKeyMap<const Ty*>& lambdaInstances = sh.lambdaInstances;
    NameSet& requested = sh.requested;
    // What this emitter asked for: the next level's functions (the driver gathers them).
    std::vector<Instantiation> worklist;
    // The program's own functions it emitted (level 0), by IR name, each with its file: gathered into
    // Shared::programFunctions at level 0's barrier and after a server's build.
    std::vector<std::pair<std::string, const ParsedFile*>> programFunctionsNow;
    // Its errors and the functions they left out, gathered once all are emitted.
    std::vector<std::string> errors, failedFunctions;
    std::vector<std::string> failedStartups; // the startup functions of globals that an error left out, by IR name
    NameKeyMap<std::string> failedAt; // failed function's IR name -> "qualified name at file:line"
    // Where its errors came from, for a compile server's session kept across builds with errors
    // (rebuildLLVM): the program functions (level 0) whose own emission raised them, by IR name, the
    // template instances whose own emission did, with how each was emitted (erroringInstances), and
    // whether any came from elsewhere (a lambda's operator on demand, a global's constructor, a shared
    // text, a check after the emission), which a later build cannot emit again on its own.
    NameKeyMap<FunctionDecl*> erroring;
    NameKeyMap<Instantiation> erroringInstances;
    NameKeySet shownInstances; // (those of erroringInstances with an error that is shown)
    NameKeySet layoutErrors;   // (those of both whose error is a layout, a closure or a global that could not be made)
    bool failingAtLayout = false;
    // The global whose definition is under way, the innermost (globalForOnce, emitGlobalConstructor): an error in it is its own,
    // whichever function or global names it first, and goes with it (Shared::erroredGlobals).
    const Shared::ErroredGlobal* definingNow = nullptr;
    std::vector<Shared::ErroredGlobal> erroredGlobals;
    bool startingUp = false; // (emitStartupGlobal, which notes itself what fails in it)
    // The global whose constant data is being made (globalForOnce, variableInstanceGlobal, preEvaluateGlobal), while no function is emitted
    // in the middle of it: what it asks for is asked for by its initializer, and an error in it names that (dataContext), not the function
    // whose emission defines the global. Which one that is the threads decide: until 2026-12-30 `constexpr Handler HANDLERS[2] = {&ready,
    // &half<i32>};`, used by two functions, had its error in half<i32> "requested by first()" in one build and "by second()" in the next
    // (spec templates/error_in_an_instance_that_a_constant_names_names_the_constant).
    struct DataDefining
    {
      const Shared::ErroredGlobal& global;
      Node* use;                // what fails at the place where it is used is an error of the text that uses it (dataAt)
      const DataDefining* user; // the global whose data uses it, if one's does
    };
    const DataDefining* dataNow = nullptr;
    const DataDefining* dataAt(Node* at);
    std::string dataContext(const DataDefining& data);
    bool unattributedErrors = false;
    // An error's note named a statement that an edit since replaced (instantiationNotes: a kept instance's chain):
    // rebuildLLVM leaves the build to codegen in full.
    bool notePlaceLost = false;
    // The failures not shown (error's shown false: each follows from an error the checker reported):
    // failures all the same, for every decision that asks whether codegen failed (errors holds the
    // shown ones only).
    size_t hiddenErrors = 0;
    bool& mallocDeclared = sh.mallocDeclared;
    std::atomic<bool>& usesExceptions = sh.usesExceptions;
    std::atomic<bool>& usesNoexceptFilter = sh.usesNoexceptFilter;
    NameKeyMap<bool>& emittedShared = sh.emittedShared;
    std::string& exceptionTypeinfo = sh.exceptionTypeinfo;
    uint64_t& exceptionMessageMark = sh.exceptionMessageMark;
    std::string& exceptionMessageOffset = sh.exceptionMessageOffset;
    NameKeySet& sharedDeclared = sh.sharedDeclared;
    // The shared lock, and how many times this emitter holds it. An answer computed under it is
    // published for the other emitters (FinalAnswers) only while it holds the lock once and defines
    // no global (globalsDefining: a definition runs without the lock): then it is in no other
    // computation of its own half done. (Layouts are no such answer: structFor builds them without
    // this lock and publishes each whole, its vtables included; a layout published before its
    // vtables were made had another emitter call a virtual function directly.)
    int sharedDepth = 0;
    int globalsDefining = 0;

    unsigned currentModule = 0;  // where the function being emitted goes
    bool emittingShared = false; // string constants go to the shared decls
    bool enumeratorsShared = false; // a debug type is being made of enumerators' values (Shared::enumeratorsHeld)
    // The function emitFunction emits, as the checker typed it (an instance's copy; fail).
    const FunctionDecl* checkerChecked = nullptr;
    // The copy of a generic lambda whose body, typed for a call, is emitted now: what the checker found in it is said once, as
    // checkerChecked's is.
    const LambdaExpr* checkedLambda = nullptr;
    Decl* constContext = nullptr; // The declaration whose initializer evalConst is folding (a variable template's): the context of the traits in it.
    ParsedFile* currentFile = nullptr;
    int recursionDepth = 0; // guards rvalue/lvalue/statement against stack overflow
    int instancesBuilding = 0; // buildStruct's nesting of class template instances

    // Template arguments in effect: of the instantiation being emitted, or temporarily of a class
    // whose constructors/fields are being inspected.
    const TemplateArgs* currentArgs = nullptr;
    // How many times retypeForElement retyped a whole function: a pack expansion or a `for constexpr`, which retype a
    // statement path, retype the whole function back when another retype did meanwhile (an expansion in a lambda in
    // their pattern or body), and a lambda emitted in the middle of an element types the function for that element again
    // (emitLambda). Not part of the function's state, which a lambda's call operator emitted in the middle saves and sets
    // anew.
    uint64_t wholeRetypes = 0;
    // The last scalar assignment emitted and the place it stored to: an assignment used as an
    // lvalue (`int& r = (a[i++] = v);`) is that place, its left operand not evaluated again.
    const BinaryExpr* assignedAt = nullptr;
    const Expr* offsetofMember = nullptr; // the member offsetof names, whose place is its own if it is a reference (memberObject)
    std::string assignedPlace;
    const FoldExpr* foldAssignedAt = nullptr; // the fold of assignments just emitted and the object it gives (lvalue)
    std::string foldAssignedPlace;
    const Expr* evaluatedFirst = nullptr; // the stand-in for an assignment's right operand evaluated before its left
    // The argument whose parameter is made already, and how a call passes it (argumentText): an assignment's right operand
    // (madeParameter).
    struct MadeArgument
    {
      const Expr* argument = nullptr;
      std::string text;
    };
    MadeArgument madeArgument;
    // What the next call does between its arguments and the call (constructInherited).
    const std::function<void()>* beforeCall = nullptr;
    // The `__range` of a range-for that calls free begin(__range) and end(__range): a variable of
    // the compiler's and the name of it passed to the calls (one each per such loop).
    std::deque<VariableDecl> rangeVariables;
    std::deque<NameExpr> rangeNames;
    // The range-for whose `__begin != __end` is emitted as that expression now (iteratorLoop), and its end's type: no
    // operator for it is the program's error, which missingOperator says.
    RangeForStmt* comparedIterators = nullptr;
    const Ty* comparedEnd = nullptr;
    // The objects a defaulted comparison compares by their own operators (`a.dir < b.dir` for a
    // member with no <=>): a variable of the compiler's for each, names of them, the comparison.
    std::deque<VariableDecl> comparedVariables;
    std::deque<NameExpr> comparedNames;
    std::deque<BinaryExpr> comparisons;
    Span<uint32_t> pendingDesignators;                        // of the brace list constructInto is about to consume
    bool pendingList = false; // constructInto's next arguments are a brace list's elements (its listElements also marks T(x)'s)
    std::unordered_map<Decl*, int64_t> enumeratorValues;
    struct InstanceEnumerator
    {
      int64_t value = 0;
      std::vector<const void*> read; // what evaluating it noted (noteHeld): the code that takes the value depends on it
    };
    std::map<std::pair<Decl*, const Ty*>, InstanceEnumerator> instanceEnumerators; // (an instance's, enumeratorValue)
    std::vector<const void*>* notesKept = nullptr; // while one is evaluated: its read
    std::unordered_map<Decl*, std::string> qualifiedNames; // qualifiedName() per declaration

    unsigned currentDepth = 0;       // of the function being emitted: 0 for one that is not an instantiation
    std::string currentFunctionName; // LLVM name of the function being emitted
    std::string currentRequestedBy;  // for an instantiation: the function that first used it
    // What an error's `(in ...)` calls them (fail): the function as errors print types
    // (displayFunctionName: `a(Item^&)`, `Probe::Reading(int32)`, `sum<int32>(const Vector<int32>&)`), a
    // lambda by the function it is written in and its line, a vtable or a global's initializer; the
    // LLVM names above are the program's, never shown. Empty: those names are shown.
    std::string currentContext;
    std::string currentRequestedByContext;
    // For an instantiation: how it was asked for (Instantiation::chain), an error's notes, one per step
    // (fail). chainOwner: the function that chain is of, where that is not currentContext (a lambda's
    // call operator emitted in the function it is written in: that function's).
    std::shared_ptr<const RequestStep> currentChain;
    std::string chainOwner;


    std::string funcletOverride;                              // the pad being emitted, for its calls
  };
}

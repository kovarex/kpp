#pragma once
// Code generation for the kpp v0 subset: textual LLVM IR for the whole program, compiled to
// machine code by the bundled clang. See docs/design.md, "The core language".
#include "Ast/Ast.hpp"
#include "resolver.hpp"
#include "target.hpp"
#include "ModulePieces.hpp"
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// The COFF section an assert's line is in (--debug-info on Windows, Emitter::lineOperand): `.kpplin$` and an FNV hash of its
// file's absolute path (the debug info's, a driver::LineMap's file), lowercased with `\` for `/`, so that a compile server's
// patch of a kept object (driver::patchLineTables) finds a moved file's asserts by the section's name. The linker groups the
// sections into one, `.kpplin`.
inline std::string lineSlotSection(std::string_view absolutePath)
{
  uint32_t h = 2166136261u;
  for (char c : absolutePath)
  {
    char k = c == '/' ? '\\' : char(tolower((unsigned char)c));
    h = (h ^ (unsigned char)k) * 16777619u;
  }
  char text[24];
  snprintf(text, sizeof text, ".kpplin$%08x", h);
  return text;
}

// --sanitize thread: the TBAA nodes of the "vtable pointer" tag that a vtable pointer's loads and stores carry
// (codegen::vptrAccess, which says why), which driver::forTarget appends to every module.
inline const char* const vptrAccessMetadata = "!999999990 = !{!999999991, !999999991, i64 0}\n"
                                              "!999999991 = !{!\"vtable pointer\", !999999992, i64 0}\n"
                                              "!999999992 = !{!\"Simple C++ TBAA\"}\n";

// A class the debug information defines (--debug-info with variables), by the name its definition
// gives it (debuggerClassName, Codegen/DebugInfo.inl): what the .natvis's per-instance rules name and
// cast to (makeNatvis), so that the two agree by construction.
struct DebugClass
{
  const struct Ty* type;
  std::string name;
};

// A construction that two constructors take equally well, as codegen's error of one ends (Emitter::constructInto): the checker
// reports it where it types the construction, so beside errors of the checker's it is not shown.
inline constexpr std::string_view ambiguousConstruction = "is ambiguous: more than one constructor takes it as well";

struct CodegenResult
{
  // Whether codegen failed, its failures shown or not: a function a hidden one left out is left out
  // too (declared or stubbed with --keep-going, emitted again by a compile server's next build).
  bool failed() const { return !errors.empty() || hiddenErrors != 0; }

  std::string ir;                   // the whole program as one module (moduleCount == 1)
  std::vector<std::string> modules; // or one module per group of files, each complete on its own (codegenOutputModules)
  // A build without errors whose CodegenOptions::form asks for them: each module's pieces (ModulePieces), its text in
  // modules being empty (ModuleForm::Pieces) or theirs (Both). A build with errors has texts alone.
  std::vector<ModulePieces> pieces;
  std::vector<std::string> errors; // "file:line: message"
  size_t hiddenErrors = 0;         // failures not in errors: each follows from an error the checker reported (not shown again)
  std::vector<std::string> failedFunctions; // IR names of the functions an error left out
  size_t stubs = 0;                 // with stubMissing: functions left out that are stubs aborting when called
  size_t functions = 0;
  size_t structs = 0;
  std::vector<bool> changedModules; // rebuildLLVM: which modules it assembled again (the others' texts are empty here)
  // rebuildLLVM: of those, the ones whose texts changed only in their lines (a function emitted again because an edit moved its
  // lines or its positions, its code the one it had: debug lines, assert lines in a build of Shared::patchableLines): their objects'
  // line tables and assert lines are patched, not compiled (driver::patchLineTables)
  std::vector<bool> linesOnlyModules;
  // With a PieceStream: the program pieces whose object the stream compiles, its text being modules[k]
  // (handed over at level 0's barrier, the same at the end).
  std::vector<bool> streamed;
  size_t emittedAgain = 0;          // rebuildLLVM: the functions it emitted (the changed and added ones, those that inlined a changed body, first uses)
  size_t modulesTaken = 0, modulesInAll = 0; // rebuildLLVM: how many of the program's modules hold something that it changed, and may be assembled again
  size_t droppedUnreached = 0;      // rebuildLLVM: the functions made on demand it dropped, which no text reached once those were emitted
  double unreachedAsked = 0;        // rebuildLLVM: the seconds it took asking every text for them (0: no name was lost, nothing asked)
  std::string declined;             // rebuildLLVM: why it did not rebuild (rebuilt false), for the server's log
  size_t instanceAssertsChecked = 0; // the class template instances whose static_asserts it checked (GlobalScope::checkerErrors)
  // --debug-info: the classes the program's modules define, sorted by name (null without it; a kept session holds it too).
  std::shared_ptr<const std::vector<DebugClass>> debugClasses;
  // Every build: the classes laid out whose definition has a debugValue() (docs/debugging.md, "debugValue"),
  // sorted by name, whose bodies the driver checks (debugValueErrors) whether or not it writes a .natvis.
  std::vector<DebugClass> debugValueClasses;
  // CodegenOptions::foldInstances: the instances whose code another's is, each an alias of that one in its module (a rebuild's
  // count is the whole program's), and the time folding took (codegen::foldInstances), for the report.
  size_t folded = 0;
  double foldSeconds = 0;
};

// Codegen's state kept between builds by the compile server (docs/compile-speed.md, "Codegen's kept session"): the
// shared texts, layouts and names, each module's definitions with their owners, the emitters. It
// points into the program (GlobalScope, types, the parsed files): destroy it before them.
struct CodegenSession;
struct CodegenSessionDeleter
{
  void operator()(CodegenSession* session) const;
};
using CodegenSessionPtr = std::unique_ptr<CodegenSession, CodegenSessionDeleter>;

// Streaming (docs/compile-speed.md, "Codegen"): a debug build's program pieces handed over at level 0's barrier,
// so that the back end compiles them while codegen emits the instances. piece(k, text) is called on
// codegen's threads, once for each program piece the barrier has whole (k < the module count, its index
// in CodegenResult::modules), when no error came before, and takes the text, its pieces, or both (CodegenOptions::form:
// the text empty when it has none). The end assembles every piece again: CodegenResult::streamed says which are the one
// handed over.
struct PieceStream
{
  std::function<void(unsigned k, std::string&& text, ModulePieces* pieces)> piece;
};

// How codegen hands each module over (CodegenResult::modules, pieces; PieceStream): its text; its pieces alone, which kir's
// reader reads where they are (ModulePieces.hpp: a build TPDE compiles); or both, KPP_KIR=check's, which compiles each
// way and compares (a run with KPP_CHECK_REBUILD has both where it would have pieces, for its check of the texts).
enum class ModuleForm : uint8_t
{
  Text,
  Pieces,
  Both,
};

// Which module each of the program's files has its functions in, by the files' paths. An even division of their list moves files from one
// module to the next at every module's end when a file joins the program or leaves it, so a compile server keeps the one that it made: a
// file that joins takes the module of the one before it in the list, and one that left has its module again when it comes back.
struct FileModules
{
  unsigned modules = 0; // how many there are, the build's (0: none made yet)
  size_t files = 0;     // how many files were divided evenly
  std::unordered_map<std::string, unsigned> moduleOf;
};

// What a build asks of codegen (generateLLVM), each by its name (J's refactoring list, item 14: the
// entry took them as nine positional parameters, seven of them bools).
struct CodegenOptions
{
  bool debug = true; // config::debug; `assert` statements compile to nothing when it is false.
  // > 1 splits the output into that many modules (functions by file, instantiations by the hash of
  // their name) so that LLVM can compile them in parallel.
  unsigned moduleCount = 1;
  // Assemble the IR even when there are errors (--keep-going): the functions with errors are left out
  // and only declared, so that what remains can be compiled and linked.
  bool despiteErrors = false;
  unsigned threads = 1; // how many threads emit functions at once (the output does not depend on it)
  // With despiteErrors (a bring-up tool, never the default): every function an error left out, and
  // every one used without a definition, is defined as a stub that aborts with its name and line when
  // called, so that the program links and runs up to the first one it reaches.
  bool stubMissing = false;
  // Calls of trivial functions are emitted as the callees' bodies (docs/compile-speed.md, "Inlining
  // trivial functions"); false (--no-inline) keeps every call.
  bool inlineTrivial = true;
  // --sanitize undefined: signed overflow, a division by zero, a shift count out of range and a float
  // converted to an integer that cannot hold it call the assert hook (Emitter::undefinedCheck).
  bool sanitizeUndefined = false;
  // --sanitize overflow: signed overflow of + - * and unary minus (which kpp wraps, as -fwrapv) calls it too.
  bool sanitizeOverflow = false;
  // --sanitize thread: a vtable pointer's loads and stores carry TBAA's "vtable pointer" tag (vptrAccess).
  bool sanitizeThread = false;
  // --sanitize address: the startup functions run from one (Emitter::ctorsText).
  bool sanitizeAddress = false;
  // --coverage (design.md 28): probes in the program's own functions, and module 0's table of them
  // (Codegen/CoverageProbes.hpp).
  bool coverage = false;
  // --debug-info: line tables, each statement's instructions at its line, so that a debugger steps
  // through the kpp source (docs/debugging.md).
  bool debugInfo = false;
  // With debugInfo: the directory the driver wrote its generated sources to (`<tests>.kpp` as tests.kpp,
  // generatedSourceFile), which their debug information names, so that a stack trace and the debugger show a file
  // that exists (kovarex, 2026-11-22); empty: their names as they are.
  std::string generatedSources;
  const Target* target = nullptr; // the platform the IR is for (--target; null: Windows x64)
  bool optimize = false; // --optimize: the modules are optimized (ThinLTO), and not split (codegenOutputModules)
  // false: a build that writes nothing (--check, the language server's): the functions are emitted, for their
  // errors, and no module's text is assembled; a kept session leaves them to the first build that writes them, as
  // a build with errors does (kovarex, 2026-11-18: an edit's check re-assembled two modules of 7 MB, 0.38 s).
  bool assemble = true;
  // A compile server's edit pieces (a debug build in pieces, codegenOutputModules): the files, by their paths, whose program
  // functions have an output module of their own, after the instance pieces (2M + e, in this order), so that an edit of one
  // compiles a small object, not its module's whole program piece (kovarex, 2026-11-22: a body edit of a game test built in
  // 2.6 s, "it should be sub 2 seconds"; its program piece took 0.7 s to compile, and its object 0.5 s more of the link).
  // A path no file of the program has (none: the file that had the place left the program) is an empty piece, so that the ones
  // after it keep their places.
  std::vector<std::string> editPieces;
  // The division a compile server keeps (null: the even one, made for this build alone); one without files is made here.
  FileModules* fileModules = nullptr;
  // A debug build of several modules: each set of instances whose code is the same compiled once (Shared::foldInstances),
  // the others aliases of it (CodegenResult::folded); false (--no-fold) compiles each.
  bool foldInstances = false;
  ModuleForm form = ModuleForm::Text; // (each module's text, its pieces or both: ModuleForm)
};

// keep: hand the session back (a build of several modules) instead of freeing it: one with errors only
// when each came from a program function's own emission (none assembled then).
// stream: the program pieces handed over at level 0's barrier (PieceStream).
CodegenResult generateLLVM(std::vector<std::unique_ptr<ParsedFile>>& files, GlobalScope& global, const SymbolTable& symbols,
                           const CodegenOptions& options, CodegenSessionPtr* keep = nullptr, PieceStream* stream = nullptr);

// How many modules a build of moduleCount modules writes (CodegenResult::modules): a debug build of
// several, not optimized, has each in two, its program piece (what the functions the program writes
// own) and its instance piece (the rest), the program pieces first (docs/compile-speed.md, "Codegen").
// (The pieces are for kpp's -O0 back end; an optimized build's is ThinLTO's link, where twice the
// modules only cost.)
unsigned codegenOutputModules(unsigned moduleCount, bool debug, bool optimize);

// A kept session's edit pieces (CodegenOptions::editPieces): how many it has, and the files (by their paths) it gives one
// each from its next rebuildLLVM on, which assembles their modules again (none in a session without pieces). Each takes the place
// of a file that left the program, or one after the last; pieces: the paths by their places. How many it added.
unsigned codegenEditPieces(const CodegenSession& session);
size_t addEditPieces(CodegenSession& session, const std::vector<std::string>& paths, std::vector<std::string>& pieces);

// The program's files as they are now, before a kept session's next rebuildLLVM, where some joined the program or left it since the
// session was made or last heard of them: one that joined gets a module (FileModules), and the edit piece of one that left is empty.
// False when so many joined that the program is better divided anew: it is generated in full then.
bool fileModulesNow(CodegenSession& session, const std::vector<std::unique_ptr<ParsedFile>>& files, FileModules& division);

// An incremental build after the resolver checked the changed bodies again (its steps 3b and 4):
// emits again the functions whose declarations got new bodies (or were walked again), emits the
// added ones (plain program functions), drops what the removed ones' and the old bodies' emissions
// added (their definitions, their lambdas' operators, their static locals), and assembles again the
// modules that changed: result.changedModules says which, the others' texts are left empty. The
// lists hold FunctionDecls, never instances: those of a template (or of a local class) are skipped,
// what is emitted of them being their instances. The functions (instances included) whose emission
// inlined a changed or removed body, or ran it in a constant fold, are emitted again too. The
// callers of an edited function come in changedBodies (the server's walksReading): codegen knows
// only the callers that inline, and one that only called it inlines it once it is trivial. Errors of
// program functions' own emissions keep the session (those functions are emitted again by every
// later build; no module is assembled until a build has none: it assembles every module changed
// since). rebuilt is false when it cannot (another error, a change to the shared declarations;
// result.declined says which): the session is then unusable, and the caller builds from scratch. changedLayouts: the
// classes whose data members changed (non-template ones): their layouts and those holding them are
// laid out again, and every function that used one of them is emitted again (declined for a
// polymorphic one, or one a destructor helper, a descriptor, a global or a lambda's capture holds).
// readingLayouts: the instances of class templates whose layouts read a changed name through their arguments
// (GlobalScope::LayoutRecord): laid out again as those are, and no other instance of their templates.
// instancesOf: templates one of whose instances read a change (the resolver checked it again or
// took it out): all their instances, and the functions that inlined one, are emitted again.
// replaced: the bodies the edit replaced (changedBodies holds their readers too): only their lambdas' closures are new types, so
// only what was made for those goes; a function emitted again with the body it had keeps what was made for its closures.
// movedLines (--debug-info): functions kept as they were whose lines an edit moved: emitted again for their line tables
// (a template's: its instances), and nothing else with them, not their callers (inlined code carries no lines of its callee).
// movedPositions (every build): the files whose kept tokens an edit moved, with each kept line's place now: what holds a
// position whose line or column moved (Shared::Definition::positions: an assert's, a test call's, a caller location's, an
// inlined callee's) is emitted again.
// changedEnums: the enumerations whose enumerators an edit changed (added, taken out, given other values; the enumeration kept):
// what codegen generated for each is made again as a build from scratch makes it, its values and its count (constant data in the
// shared declarations) and the functions that switch on its values (str(), isValid(), enumeratorName(), the enum-name
// intrinsic's), homed in one module each; with --debug-info its debug type, in the modules that hold it. What read its list or
// its enumerators comes in changedBodies and instancesOf. (Declined: a build of one module, a release build, and an enumerator's
// name that the functions name no more.)
// A build that assembled modules and compiled none of them (it stopped at an error outside codegen: the
// checker's): those modules (changedModules, a build's result; empty: all of them, a build in full)
// are assembled again by the next build, whose own changes may leave their texts as this build had
// them, which the objects never got (an unchanged module keeps its object: the server's build after a
// fixed static_assert linked the object from before the edit, silently; thread K, 2026-11-07).
void unassembledAgain(CodegenSession& session, const std::vector<bool>& changedModules);

// Those of the functions to which the kept session's emitters gave a name (or to an instance) that their declared type does not give them
// now: a compile server's build whose edit changed what a function's declared type names (BodyGraft's retyped), `void set(Level level)`
// where Level names another type, the name its callers' calls and its definition have. The session keeps the names they had: the next
// rebuildLLVM takes the code of those names out and emits the functions under the new ones.
std::vector<FunctionDecl*> renamedFunctions(CodegenSession& session, const std::vector<const Decl*>& functions);

// Whether spec, a class template's specialization, is for the arguments that it was for when the kept session named its functions and
// its static members, whose names have them (`template<> struct Row<Given>` of a `using Given = i32;`: `Row<int32>::size`).
bool specialisationStands(CodegenSession& session, const ClassDecl* spec);

// The class cls (as written: a template's for its instances) has a member function that an edit gave another access or another declared
// type, the function kept: the next rebuildLLVM describes the class and its member functions to the debugger again.
void describeAgain(CodegenSession& session, const Decl* cls);

// A file whose kept tokens an edit moved (a compile server's build, remapKeptFile): each line before the edit that a kept token
// is on, all of them on one line now, with that line (sorted, from 1: a line whose tokens are on two lines now is left out), the
// lines before the edit on which a kept token's column changed (sorted), or all: every position in it counts as moved (the kept
// code is older than the edit before it: a build between them generated no code).
struct MovedPositions
{
  const ParsedFile* file = nullptr;
  std::vector<std::pair<uint32_t, uint32_t>> lines;
  std::vector<uint32_t> columnsMoved;
  bool all = false;
};

// assembleModules false: a build that writes nothing (CodegenOptions::assemble): the changed modules are left unassembled.
CodegenResult rebuildLLVM(CodegenSession& session, const std::vector<FunctionDecl*>& changedBodies, const std::vector<FunctionDecl*>& movedLines,
                          const std::vector<MovedPositions>& movedPositions, const std::vector<FunctionDecl*>& replaced,
                          const std::vector<const Decl*>& replacedLambdas,
                          const std::vector<FunctionDecl*>& added, const std::vector<FunctionDecl*>& removed,
                          const std::vector<const Decl*>& changedLayouts, const std::vector<const Ty*>& readingLayouts,
                          const std::vector<const Decl*>& instancesOf, const std::vector<const Decl*>& changedGlobals,
                          const std::vector<const Decl*>& removedGlobals, const std::vector<const Decl*>& addedGlobals,
                          const std::vector<const Decl*>& changedEnums, const std::vector<const Ty*>& droppedClasses, bool& rebuilt,
                          bool assembleModules = true,
                          ModuleForm form = ModuleForm::Text);

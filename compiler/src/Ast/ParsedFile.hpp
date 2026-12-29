#pragma once
// A file's parse (Ast.hpp includes it, after the nodes it holds).

// The roles format mode records that are no node's (ParsedFile::formatRoles): a template argument or
// parameter list's brackets, a trailing return type's `->` and a lambda's body.
enum FormatRole : uint8_t { FormatTemplateOpen = 200, FormatTemplateClose, FormatTrailingArrow, FormatLambdaBody };

struct ParsedFile
{
  struct NamespaceDecl* libraryNamespace = nullptr;

  Arena arena;
  Span<Decl*> decls;
  const std::vector<Token>* tokens = nullptr; // Set by parseFile; the driver keeps the vector alive.
  std::string_view text;
  std::string path; // Set by the driver, for diagnostics.
  bool isImported = false; // Preprocessed C declarations, not user code.
  bool asksForC = false; // It has an `extern "C" import` or `extern "C" define` (a speculative parse may have read it): one of decls.
  // C the converter reads (--c-sources): parsed as C++ is, its macros as written, with C's rules where C++'s would read
  // the same tokens otherwise (`T (name)(...)` declares a function, parseDeclaratorParts).
  bool cSource = false;
  // C++ the converter reads: its macros of specifier words, which the parse takes as macros whatever their case (Cycles'
  // `#define ccl_device static inline`; a name in capitals is taken for one anyway), or null.
  const std::set<std::string, std::less<>>* specifierMacros = nullptr;
  // And those of them whose text begins with an explicit specialization's `template<>`, which the parse reads as that
  // header (Cycles' `#define ccl_device_template_spec template<> inline __attribute__((always_inline))`), or null.
  const std::set<std::string, std::less<>>* specializationMacros = nullptr;
  // And its function-like macros whose every definition is nothing, which the parse passes over with their arguments
  // where a specifier or a qualifier stands, as it does a macro of specifier words (Vulkan Memory Allocator's `#define
  // VMA_LEN_IF_NOT_NULL(len)`, `const VkMemoryRequirements* VMA_LEN_IF_NOT_NULL(allocationCount) pVkMemoryRequirements`),
  // or null.
  const std::set<std::string, std::less<>>* nothingFunctionMacros = nullptr;
  // And its object-like macros whose every definition begins as no type does (`#define SUFFIX "_old"`, `#define LIMIT (3 +
  // 4)`), which begin no function's parameter, or null.
  const std::set<std::string, std::less<>>* valueMacros = nullptr;
  // And the names of the four that this file has where they are no macros of its own or of a file that C++ reads before it:
  // each with the ranges of the text where this file defines it as one, none for a macro of other files alone
  // (SourceConfiguration::macroPlaces). Or null.
  using MacroPlaces = std::map<std::string, std::vector<std::pair<size_t, size_t>>, std::less<>>;
  const MacroPlaces* macroPlaces = nullptr;
  // Whether a name at an offset of this file's text is one of the macros of names, one of the four.
  bool isMacroOf(const std::set<std::string, std::less<>>* names, std::string_view name, size_t offset) const
  {
    if (!names || !names->count(name))
      return false;
    if (!macroPlaces)
      return true;
    auto places = macroPlaces->find(name);
    return places == macroPlaces->end() || std::any_of(places->second.begin(), places->second.end(), [&](const auto& range)
                                                       { return range.first <= offset && offset < range.second; });
  }
  // The namespace-scope declarations a false `when` dropped (design.md 19), each with its parent: not
  // declarations of the program, but names a lookup stops at (the resolver's index, Scope::absent).
  std::vector<Decl*> absentDecls;
  bool droppedWhen = false; // a false `when` dropped a declaration in it, at namespace or class scope
  // The conditions that the parser decided before any name was known, an enumerator by its spelling: a `when`'s and an `if
  // constexpr`'s at namespace or class scope and the file's `requires`, each with the class or the namespace's block it stands in
  // (null at the top level) and the answer. The resolver checks their names and their values
  // (GlobalScope::checkDeclarationConditions). Not a `when`'s in a function's own class, which that class's walk checks: a compile
  // server's edit of the function's body brings another.
  struct DeclarationCondition
  {
    Expr* condition;
    Decl* in;
    bool holds;
  };
  std::vector<DeclarationCondition> declarationConditions;
  // The tokens [from, to) the parser dropped for this configuration: a false `when` at namespace or
  // class scope, `when` included, and a declaration-scope `if constexpr` branch not taken, braces
  // included (the language server shows them as inactive: docs/editors.md, "Inactive code"). In the
  // order the parser finished them, not sorted, and they may nest (a class's false member inside a
  // false namespace `when` comes first): sort and merge before searching them. Not in them: a local's
  // `when` (the walk decides it: Decl::whenKnown), a class template's member decided per instance, a
  // `when` whose declaration did not parse, and the `if constexpr (...)` and `else` tokens. A compile
  // server's graft assigns the new text's ranges (they index its tokens).
  std::vector<std::pair<uint32_t, uint32_t>> droppedTokens;
  // Each [[deprecated]] declaration of the file with the token of its reason's string literal
  // (UINT32_MAX: none written), which a call's warning quotes (Walker::noteDeprecatedCall).
  std::vector<std::pair<const struct Decl*, uint32_t>> deprecations;
  // The source offsets of kpp's own words where the parser takes them as such (the language server
  // colors them: docs/editors.md, "Colors"): check, require, fail, requireThrows, checkThrows, assert,
  // release_assert, fallthrough, nameof, test, suite, depends, tags, generate, implicit, both_const,
  // class_const, accumulate, conditional, caller, import, a config declaration's config; in test code skipped without --tests, by
  // their neighbours. Not sorted; a speculative parse may repeat one. Offsets, as a test's tokens
  // are spliced.
  std::vector<uint32_t> kppWords;
  // The token of each `static` word of a declaration at namespace scope, an error (design.md 15: a file's own names
  // are private, the others the program's): the converter's last pass drops those it left (ProgramPasses.inl's
  // withTopLevelStaticsDropped).
  std::vector<uint32_t> topLevelStatics;
  // C++ the converter reads: each `<` after a constant parameter of a template, which compares and which kpp reads so too
  // (the parser's atTemplateValueName), so nothing after it needs parentheses. A speculative parse may repeat one.
  std::vector<uint32_t> constantComparisons;
  // A test or a suite in it, parsed (--tests) or skipped: the language server checks a program whose
  // own files have one with --tests (docs/editors.md, "How it checks"). A test declaration alone is
  // none (the game's ReleaseAssert.kpp has one, and its cell is no test build).
  bool hasTestCode = false;
  // A --tests build renames the program's main (__kpp_program_main): its name's source offset, where
  // the language server finds the declaration's name.
  uint32_t programMainOffset = UINT32_MAX;
  // Format mode (kpp format, format.cpp; null in every other parse): the role of each punctuator and
  // keyword token, at its source offset: the kind of the node the parser made at it plus one, or a
  // FormatRole. The parser then reads both sides of a `when` and of a declaration-scope `if
  // constexpr`, and test code as written, with no token spliced in.
  std::vector<uint8_t>* formatRoles = nullptr;
  bool isLibrary = false;  // The standard library's sources (set by the driver): the top-level names they claim are reserved.
  // `this` is the object here (design.md 23d, --this-reference; set by the driver): the program's own
  // files and its libraries', not the standard library's (converted when the meaning becomes the default).
  bool thisReference = true;
  // The global scope (a scoped library's file: the library's namespace) as this file sees it: a scope of its `private`
  // top-level names (design.md 15), of none in most files, around which that one is. Every file has one, made by the
  // resolver's index: what the names a top-level declaration writes are looked up from, so that they are looked up for
  // this file, whichever file's code asks for the declaration.
  Scope* privateScope = nullptr;
  // Its code package (design.md "Code packages", set by the driver): its directory's path from its root, the root's name
  // first (`src/entity`), and the root's directory, which tells two roots of one name apart. Empty for the sources the
  // driver writes, which are in none.
  std::string package, packageRoot;
  // The audiences it is in (design.md 15): its package's, whose wider ones are the packages around it and then its
  // library's (set by the resolver's index; a file in no package: its library's).
  const struct Audience* audience = nullptr;
  // A list of functions and classes written as an audience (design.md 15): `private(Inserter::update, Belt)` before a
  // namespace's declaration, `private(Belt::drop):` on a class's label.
  struct AudienceList
  {
    struct Name
    {
      QualifiedName name;
      uint32_t token;
      std::string text; // as written
    };
    std::vector<Name> names; // in the order written
    Decl* in = nullptr;      // the class or the namespace's block it is written in; null at the top level
    std::string shown;       // as a message names it: `Inserter::update and Belt`
    std::string key;         // its names in one order, each once: lists of one key written in one namespace are one audience
    const Audience* audience = nullptr; // what its names name (the resolver's index)

    // `Inserter::update, Belt`
    std::string written() const
    {
      std::string out;
      for (const Name& n : names)
        out += (out.empty() ? "" : ", ") + n.text;
      return out;
    }
  };
  std::vector<AudienceList> audienceLists; // Decl::audienceList is a list's number here, from 1
  // Each namespace it has a block of as it sees it, by the namespace's scope: likewise a scope of its `private` names there,
  // whose parent is the namespace's. And those of them that have a name, which a lookup consults at the namespace.
  std::vector<std::pair<Scope*, Scope*>> namespaceViews;
  std::vector<std::pair<Scope*, Scope*>> namespacePrivateScopes;
  // The library it is a file of (design.md 16; set by the driver): its name, empty for the program's
  // files and the standard library's; for a scoped library also the name's symbol, and the namespace
  // of that name its top-level declarations are in (the resolver's index makes it, their parent).
  std::string library;
  uint32_t libraryScope = UINT32_MAX;
  uint32_t index = 0;      // Position in the driver's file list (the library first): declaration order across files.
  // What names its lambdas' closures apart from other files' (`__lambda_<tag>_<n>`, the parser's), and
  // its private entities (filePrivatePrefix, `inflate.kpp@<tag>::helper`): a hash of the file's name
  // under its root, so that those names (in the IR, the PDB, a module's hash) are the same wherever
  // the sources are and whatever files come before it (main.cpp, lambdaTags). 0, unset: the index
  // names the closures, the path's hash the private entities.
  uint32_t lambdaTag = 0;
  std::vector<Diagnostic> diagnostics;
  // C++ the converter reads: each template argument list, and a lambda's template parameters, by the tokens of its `<` and of
  // the `>` that ends it (of a `>>` the first half), in the order of their ends. logical: a list with `&&` or `||` at its top
  // level that kpp's own reading takes for a comparison (design.md 22), whose arguments the converter writes in parentheses.
  struct TemplateList { uint32_t open, close; bool logical; };
  std::vector<TemplateList> templateLists;
  // The struct rule's breaks in it (design.md "struct and class": a struct is a public value type),
  // which the resolver reports as errors under kpp --struct-rule.
  std::vector<Diagnostic> structRule;
  // `(HANDLE) -1`, `(T) *p`, parsed as `(name) op x`, with the declaration it is in: a cast when the
  // name is a type, rewritten as one by the resolver's finishIndex.
  std::vector<std::pair<BinaryExpr*, Decl*>> castCandidates;
  // Its lambdas with a template parameter list (`[]<u32 N>(...)`): their constant parameters of a named type told
  // from type parameters by the resolver's finishIndex, as a function template's are (classifyTemplateParam).
  std::vector<LambdaExpr*> templateLambdas;
  // Its lambdas written outside any function (LambdaExpr::ownFunction), wherever a declaration has an expression, whose bodies
  // declare classes or enumerations: those are given their scopes once the program's names are known (GlobalScope::finishIndex),
  // where the lambda is in a class that only the lookup of a qualifier tells (`i32 Belt::length = [] {...}();`).
  std::vector<LambdaExpr*> typedLambdas;
  // Declarations that hold only some of a function's default arguments: a default before a parameter
  // without one, or any on an out-of-line definition (GlobalScope::mergeDefaultArguments).
  std::vector<FunctionDecl*> splitDefaults;
  // `class Cache* getCache();`, `Box<class Tag>`, outside a function body: an elaborated type specifier of one name, with the
  // declaration it is written in (the parser's currentParent) and its key. Where lookup finds no class of the name it
  // declares one, in the namespace around the declaration ([basic.scope.pdecl] 7; GlobalScope::finishIndex).
  struct ElaboratedName
  {
    NamedType* type;
    Decl* where;
    Kw keyword;
    ClassDecl* declared = nullptr; // the class it declared (finishIndex), at its place: a compile server's graft moves it (remapKeptFile)
  };
  std::vector<ElaboratedName> elaboratedNames;
  // The names that the C headers' text (isImported) writes so, `struct NAME`: each names a class of the global namespace,
  // which they declare by it where they do not otherwise (GlobalScope::Impl::importedTags).
  std::unordered_set<uint32_t> tagNames;
  // Its test suites (design.md 8.7; parsed only in a --tests build), for the checks across files
  // (driver::checkTestSuites): two suites of one name, two tests of one name in a suite, a depends
  // naming no suite, a cycle. Each with its name's token, its dependencies' and its tests' names
  // with their tokens.
  struct TestSuite
  {
    uint32_t name = UINT32_MAX, token = 0;
    std::vector<std::pair<uint32_t, uint32_t>> depends, tests;
  };
  std::vector<TestSuite> testSuites;
  uint32_t declCount = 0; // All declaration nodes created.
  uint32_t functionBodies = 0;
  uint32_t nodeCount = 0;
  // A compile server's kept file whose bodies were replaced (step 3b): the arena holds the old
  // bodies too, so the parse statistics report what a parse of the file as it is now allocates.
  size_t arenaBytesReported = 0;
  // A compile server's edits of the file, oldest first (remapKeptFile): each one's kept tokens, as runs of the source
  // offsets [from, to) before it that are at `at` onwards after it, sorted. A place code keeps across builds as an offset
  // (codegen's RequestStep: a kept instance's "requested here" note) is one with the number of edits the file had then,
  // and where it is now is that offset carried through the edits since (offsetNow).
  struct OffsetRun
  {
    uint32_t from, to, at;
  };
  std::vector<std::vector<OffsetRun>> edits;
  // Where an offset of a token, taken when the file had had editsThen edits, is now (AstWalk.cpp): UINT32_MAX when an edit
  // since replaced its token.
  uint32_t offsetNow(uint32_t offset, size_t editsThen) const;
};

// Whether GCC's packed attribute packs class c, in kpp code or in an imported C header: off Windows its bit fields are laid
// out by GCC's rules, where a [[packed]] class keeps MSVC's units on every target.
inline bool packedByGcc(const ClassDecl* c)
{
  return (c->attributes & ATTR_Packed) && (c->gnuPacked || (c->file && c->file->isImported));
}

// The alignment, in bits, that a bit field wider than 0 is laid out with off Windows, and that a named one gives its class: its
// type's (ofType), a single bit where GCC's attribute packs it or its class, raised by the one written on it (0: none); under
// #pragma pack at most the pragma's, whatever is packed (clang's LayoutBitField and GCC's update_alignment_for_field).
inline uint64_t bitfieldAlignBits(const ClassDecl* c, const Decl* m, uint64_t ofType, uint64_t written)
{
  bool packed = !c->pack && (packedByGcc(c) || (m->attributes & ATTR_Packed));
  uint64_t align = packed ? 1 : ofType;
  if (written > align)
    align = written;
  return c->pack && align > c->pack * 8u ? c->pack * 8u : align;
}

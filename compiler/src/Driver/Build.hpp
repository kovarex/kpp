// The driver: what one build made, kept by a compile server; the declarations, in namespace driver
// (Driver.hpp includes this), the definitions in Build.cpp (main.cpp split, stage 2, 2026-11-05,
// moved without a change).
  double seconds(std::chrono::steady_clock::duration d);
  inline int codegenExit = 0;
  inline std::string lastImportStamps;
 // the C import's header stamps (importCHeaders), for a server's next build
  inline std::string lastImportsLine;
  // the imports report of the build running (importCHeaders)

  // A function's body in a file's tokens: its `{`, or the `:` of a constructor's member initializers before it
  // (definitionStart), and the matching `}`; eligible when what depends
  // on it outside it can be found: not when a return type is deduced from it (callers elsewhere are
  // typed by it). Or a variable's initializer (v, f null): its first token and its last, eligible when the variable's type
  // is not deduced from it (initializerEligible).
  struct Body
  {
    FunctionDecl* f;
    uint32_t open, close;
    bool eligible;
    bool templated; // a template's or a class template's: its instances are checked again (step 4)
    bool constant;  // constexpr or consteval: what the evaluator computed by running it is found (step 4)
    VariableDecl* v = nullptr;
  };

  // A config:: constant declared in source (config.cpp): its declaration and its file.
  struct ConfigDeclared
  {
    ConfigDeclaration declaration;
    std::string path;
  };


  struct ImportToolchain; // (CImport.hpp, after this)
  struct EarlyImport;     // (likewise)

  // The program's global definitions of main and wmain.
  struct EntryPoints
  {
    bool main = false, takesArguments = false; // (main's)
    bool wide = false;
  };

  // Everything one build made, from the files read to the resolved program. A compile server keeps
  // it for the next request: a request that changes only function bodies is built from it, the
  // changed bodies checked again and nothing else (docs/compile-speed.md, "What an edit builds again").
  struct Build
  {
    Options options;
    std::vector<SourceFile> files;
    // clang asked for the C import's toolchain while the files are lexed and parsed (runParse takes it;
    // after files: it reads them until it is taken or destroyed)
    std::unique_ptr<ImportToolchain> importToolchain;
    std::vector<LexResult> lexed;
    std::unique_ptr<SymbolTable> symbols;
    // the C import made beside them (after symbols: its thread interns names until it is taken or destroyed)
    std::unique_ptr<EarlyImport> earlyImport;
    std::unique_ptr<SourceConfiguration> configuration;
    std::vector<std::unique_ptr<ParsedFile>> parsed;
    std::unique_ptr<GlobalScope> global;
    std::vector<ResolveStats> stats;
    std::vector<int> fileLibrary; // (files[i]'s: its options.libraryRoots entry, -1 for the program's; the files the driver adds are the program's)
    std::vector<uint32_t> lambdaTags; // (files[i]'s: what names its lambdas' closures, ParsedFile::lambdaTag; lambdaTags; and the C import's)
    std::vector<PackageOf> packages; // files[i]'s code package (packages.hpp): an audience (design.md 15), and --packages' listing
    // What the reports print that a later build of the kept program cannot recompute.
    std::string importsLine, indexLine;
    std::map<std::string, ConfigDeclared> configDeclared; // the config:: constants its sources declare (configDeclarations)
    std::map<size_t, std::vector<ConfigDeclaration>> configFound; // (by the file whose text declares them, as it does)
    double indexTime = 0, finishTime = 0; // (the index line again, when a later build changed the entries)
    size_t indexScopes = 0, indexEntries = 0; // as the index left them (the resolve adds instances' after)
    std::vector<std::string> clashes;
    size_t parseErrors = 0; // in the program's files (not the C import's): the build stops before codegen
    double resolveTime = 0;
    GlobalScope::InstantiationStats instantiation{}; // at the end of the resolve (codegen instantiates more)
    ResolveStats instanceStats;
    bool keepable = false; // the whole pipeline ran as one build of the files (not --repeat, --convert, --dump)
    // The parses later versions of files were taken from (step 3b): their arenas hold the nodes
    // grafted into the kept files.
    std::vector<std::unique_ptr<ParsedFile>> grafts;
    // Codegen's kept state (step 5b) and what the next build changes for it; each module's size in
    // bytes as last built (the IR report counts the modules rebuildLLVM did not assemble again).
    // Declared last: destroyed first, before the program it points into.
    std::vector<size_t> moduleBytes;
    std::vector<FunctionDecl*> changedBodies, addedFunctions, removedFunctions;
    std::vector<FunctionDecl*> renamedFunctions; // (the kept ones that codegen names otherwise now, by their declared types)
    // The classes whose data members an incremental build changed (step 4's layout edits): codegen
    // lays them out again (rebuildLLVM).
    std::vector<const Decl*> changedLayouts;
    // The class templates' instances whose layouts read a changed name through their arguments (GlobalScope::LayoutRecord):
    // laid out again too.
    std::vector<const Ty*> readingLayouts;
    // The templates of the instances an incremental build checked again or took out (they read a
    // change: recheckInstancesOf): codegen emits their instances again.
    std::vector<const Decl*> instancesOf;
    // The globals whose initializers read a changed or edited name: codegen emits their constructors
    // again (rebuildLLVM).
    std::vector<const Decl*> changedGlobals;
    // The variables an incremental build took out (a class's static member, a namespace's variable): codegen makes again the
    // constant globals whose evaluation read one (rebuildLLVM), which no walk records, and drops theirs, with what it made for
    // the lambdas of their initializers. And the data members, for the lambdas of their default initializers.
    std::vector<const Decl*> removedGlobals;
    // The variables of namespaces it put in, but constexpr ones: those built at startup codegen builds, whether or not code
    // names them.
    std::vector<const Decl*> addedGlobals;
    // The enumerations whose enumerators an incremental build changed (added, taken out, given other values; the enumeration
    // kept): codegen makes again what it generated for them, their values, their count and the functions that switch on them
    // (rebuildLLVM).
    std::vector<const Decl*> changedEnums;
    // The class instances an incremental build took out (no one asks for them now): codegen drops
    // their layouts (rebuildLLVM).
    std::vector<const Ty*> droppedClasses;
    bool rebuildCodegen = false;
    // How many class instances the builds before had checked (GlobalScope::instancesChecked), for the server's log.
    size_t instancesCheckedBefore = 0;
    // The files an incremental build edited (their bodies or whole functions), by their paths: a debug build in pieces
    // gives each a program piece of its own (runCodegen's serverEditPieces).
    std::vector<std::string> editedFiles;
    size_t firstEditPiece = size_t(-1); // the output module of the first edit piece (runCodegen)
    bool filesMoved = false; // files joined the program or left it since codegen's kept session was made or last heard of them (runCodegen)
    // The last link that this program's builds left to the project's build (--defer-link): its command, arguments and
    // environment, and the time EXE.link.command was written, which another build of the same outputs writes too. And whether
    // an object changed since. A build that changes none of it leaves no link to do (runCodegen).
    std::string lastLink;
    std::filesystem::file_time_type lastLinkWritten;
    std::atomic<bool> objectsChanged{true};
    // The build generated no code (parse errors, a clash; reportResolve): codegen's kept session has
    // not seen what it changed, which the next build that generates code emits too (incrementalBuild).
    bool codegenBehind = false;
    // The program's files' stamps (as listed; none for a file written just before the listing, whose stamp a later write
    // could leave as it is: stampSettled) and their texts' hashes, by the files' order: a compile server's next build
    // does not read a file whose stamp is the same again (compile).
    std::vector<FileStamp> stamps;
    std::vector<uint64_t> textHashes;
    // A compile server's build: the files whose texts are the kept build's (their stamps the same), which its incremental
    // build neither compares again (the game's 138 MB at each language-server check, kovarex 2026-11-18) nor has.
    std::vector<uint8_t> textsKept;
    // An incremental build renumbered a kept lambda's closure or a kept class or enumeration (one added or removed above it in
    // its file): the names in the code carry the numbers (`f::Local@6c1f0e2a_3`), so codegen runs in full (its session keeps
    // the types' names). See remapKeptFile.
    bool positionalCodegenInFull = false;
    // An incremental build took out a closure that instances were made for (its lambda in a replaced body, or in a declaration
    // taken out): their records go (dropUnusedInstances), also when no request of an old walk is gone, as when codegen made the
    // only one (a generic lambda converted to a pointer to function). See remapKeptFile.
    bool closureInstancesGone = false;
    // The instances' copies that an incremental build did not map to a file's new version (remapKeptFile's old ones): made of what the
    // edit replaced or took out, their tokens those of the text before it. Code generation keeps none (dropUnusedInstances).
    std::unordered_set<const Node*> oldCopies;
    // --debug-info: the kept functions whose lines an edit moved (emitted again for their line tables, not for their code).
    std::vector<FunctionDecl*> movedLines;
    // The files whose lines an edit moved, with their lines before and after (remapKeptFile): the kept objects of the modules
    // whose texts changed only in their lines (debug lines, assert lines) are patched by these instead of compiled
    // (LinePatch.hpp). None when the lines moved since the kept objects are not this build's edit alone (a build before it
    // generated no code).
    std::vector<LineMap> lineMaps;
    // The files whose kept tokens an edit moved, lines or columns (remapKeptFile, every build): codegen emits again what holds a
    // position that moved (rebuildLLVM). All of a file's when a build before generated no code.
    std::vector<MovedPositions> movedPositions;
    // The functions whose bodies this build replaced (changedBodies holds their readers too, emitted again with the bodies they
    // had): their lambdas' closures are new types, what was made for the old ones goes (rebuildLLVM).
    std::vector<FunctionDecl*> replacedBodies;
    // And the lambdas written in no function that it replaced or took out, in an initializer, a type or a signature
    // (remapKeptFile): each one's closure, and the function that what its body declares belongs to (LambdaExpr::ownFunction).
    std::vector<const Decl*> replacedLambdas;
    // What a build knows of the program's declarations that an edit of functions' bodies alone leaves as it is (incrementalBuild), asked
    // once (runCodegen; until 2026-12-30 at every build, 4 of the 130 ms that such an edit took in a program of 4,600 files). The program's
    // entry points; and the classes whose debugValue and debugItems were all found right (debugValueErrors), with the functions whose
    // bodies that read, which an edit may still replace.
    std::optional<EntryPoints> entries;
    struct DebugValues
    {
      bool right = false;
      std::vector<const Ty*> classes;
      std::unordered_set<const FunctionDecl*> bodies;
    } debugValues;
    CodegenSessionPtr codegen;
    // The session a codegen in full replaced: freed once the build has answered its client
    // (incrementalBuild), not on the build's own time (about 1 s on the game).
    CodegenSessionPtr retiredCodegen;
  };
  inline std::mutex keptMutex;
              // held by a server's build until it has kept its result
  inline std::unique_ptr<Build> keptBuild;
  // a server's last build (under keptMutex)

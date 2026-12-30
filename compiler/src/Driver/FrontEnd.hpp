// The driver: parsing and resolving a build, and their reports; the declarations, in namespace
// driver (Driver.hpp includes this), the definitions in FrontEnd.cpp (main.cpp split, stage 2,
// 2026-11-05, moved without a change).
  // A config:: constant of an enumeration type (config.cpp takes any other name for one: `config Mode
  // m = Mode::Fast;`): when the parsed program declares its type as a class, or as an enumeration
  // without that enumerator, an error at its declaration, not at <config>'s constant. A type it does
  // not find (an alias, a template's) is the resolver's. Their messages; checkConfigEnumerations prints them and gives their number.
  std::vector<std::string> configEnumerationErrors(const Build& build, const std::map<std::string, ConfigDeclared>& declared);
  size_t checkConfigEnumerations(Build& build);


  // The test suites across the program's files (design.md 8.7; ParsedFile::testSuites, a --tests
  // build's): two suites of one name, two tests of one name in a suite, a depends naming no suite,
  // suites that depend on each other in a cycle. Their messages; checkTestSuites prints them and gives their number.
  std::vector<std::string> testSuiteErrors(const Build& build);
  size_t checkTestSuites(Build& build);


  void runResolve(Build& build);
  void reportParse(Build& build, double parseTime);
  void reportResolve(Build& build);


  uint32_t lineOf(const std::string& text, uint32_t offset);


  // A byte offset's column, from 1 (--diagnostic-columns).
  uint32_t columnOf(const std::string& text, uint32_t offset);


  // --c-type-warnings: C's names of the integer types (int, unsigned, short, long, long long, signed
  // and unsigned char, int32_t, size_t ...) are for C interop only (design.md, "Integer types and
  // sizes"): each one written outside an extern "C" declaration, the C headers and the standard
  // library is a warning naming kpp's type (u32, i64 ...). No error: the exit code stays.
  void warnCTypeNames(const std::vector<SourceFile>& files, const std::vector<LexResult>& lexed, const std::vector<std::unique_ptr<ParsedFile>>& parsed);


  // The ParsedFile of build's file i before its parse, with what the parser and the resolver know of a file beside its text: its place,
  // what names its lambdas and its private entities, its code package and library, and what `this` is in it.
  std::unique_ptr<ParsedFile> newParsedFile(const Build& build, size_t i, const Options& options, SymbolTable& symbols);


  void runParse(Build& build);
  // The offsets of the parse's errors in the text of a C++ file that a conversion reads, as runParse parses it, and of the
  // macros' uses that the conversion needs written out as well: those among the declarations of its own namespace std.
  std::vector<uint32_t> cppParseErrors(size_t file, const std::string& text, SymbolTable& symbols, const Options& options);


  // The parse statistics and the parse errors.
  void reportParse(Build& build, double parseTime);


  void runResolve(Build& build);


  // Whether anybody reads the resolve's statistics: the report, which --quiet leaves out, or KPP_DUMP_FILESTATS. (A compile server
  // builds one set of arguments: it is the same for all its builds.)
  bool statisticsRead();

  // The resolve's statistics, then codegen (or the conversion), and the build is done.
  void reportResolve(Build& build);


  double seconds(std::chrono::steady_clock::duration d);


  void reportLex(size_t fileCount, const FileStats& total, size_t symbolCount, unsigned threads, double collectTime, double lexTime);

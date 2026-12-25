// The driver: --sanitize thread for Windows; the declarations, in namespace driver (Driver.hpp includes this), the
// definitions in ThreadSanitizer.cpp.
  // The C functions the runtime wraps on Windows that the program defines itself (kpp code of C linkage): every module and
  // library goes on using the program's.
  std::unordered_set<std::string> ownWrappedFunctions(const std::vector<std::unique_ptr<ParsedFile>>& parsed, const SymbolTable& symbols);

  // A sanitized Windows module's text with its uses (calls and addresses alike) of the C functions the runtime wraps, but
  // the program's own, naming the wrappers. Done on the finished text, so that the code kpp writes by hand (new's malloc)
  // is renamed too.
  void nameSanitizerWrappers(std::string& text, const std::unordered_set<std::string>& own);

  // The program's C and C++ libraries (--lib) in a sanitized Windows build: nothing intercepts their locks in the running
  // program, so the link takes copies (llvm-objcopy) whose uses of the system's locks, waits and threads are the runtime's
  // wrappers too. Their accesses stay unseen, and their heap blocks unknown, but the shadow of one they free or move is cleared.
  // linkedLibrary is what the link names for a library, the library itself where nothing is to rename (a DLL's import
  // library); libraryCopiesCommand makes the copies, before the link in one shell line, since a project's own libraries are
  // built while kpp compiles. Empty when there are none.
  std::string linkedLibrary(const Options& options, const std::string& library);
  std::string libraryCopiesCommand(const Options& options);

  // Names the static C++ library of the toolchain that the program's C++ libraries use by its file among options.libs, so that
  // it is copied as they are: the calls behind their std::mutex and std::thread are in it.
  void nameCppLibrary(Options& options);

  // What instruments a module for Windows. clang's driver refuses -fsanitize=thread there, its compiler proper does not. The
  // pass cannot give functions of Windows' exception handling an exit on an exception's way out ("Scoped EH not supported").
  inline constexpr std::string_view windowsThreadFlags = "-Xclang -fsanitize=thread -mllvm -tsan-handle-cxx-exceptions=0";

  // A sanitized Windows module with handlers or cleanups is compiled in two steps, since the calls ThreadSanitizer's pass
  // adds there have no "funclet" operand bundle, and LLVM's back end cuts the code at such a call. This does the first:
  // `compile` (clang and its flags) instruments source into a file beside it, whose calls get their bundles; source and
  // clangFlags are then what the second step compiles, without the pass and a profile's flags, and said what clang said (its
  // warnings, the functions a profile does not fit). Any other module (text, source's) is left as it is. False with the
  // error when it fails.
  bool instrumentFunclets(const std::string& compile, const std::string& text, std::string& source, std::string& clangFlags, std::string& said, std::string& error);

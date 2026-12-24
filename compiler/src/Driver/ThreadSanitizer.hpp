// The driver: --sanitize thread for Windows; the declarations, in namespace driver (Driver.hpp includes this), the
// definitions in ThreadSanitizer.cpp.
  // A sanitized Windows module's text with its uses (calls and addresses alike) of the C functions the runtime wraps
  // naming the wrappers. Done on the finished text, so that the code kpp writes by hand (new's malloc) is renamed too.
  void nameSanitizerWrappers(std::string& text);

  // What instruments a module for Windows. clang's driver refuses -fsanitize=thread there, its compiler proper does not. The
  // pass cannot give functions of Windows' exception handling an exit on an exception's way out ("Scoped EH not supported").
  inline constexpr std::string_view windowsThreadFlags = "-Xclang -fsanitize=thread -mllvm -tsan-handle-cxx-exceptions=0";

  // A sanitized Windows module with handlers or cleanups is compiled in two steps, since the calls ThreadSanitizer's pass
  // adds there have no "funclet" operand bundle, and LLVM's back end cuts the code at such a call. This does the first:
  // `compile` (clang and its flags) instruments source into a file beside it, whose calls get their bundles; source and
  // clangFlags are then what the second step compiles, without the pass. Any other module (text, source's) is left as it
  // is. False with the error when it fails.
  bool instrumentFunclets(const std::string& compile, const std::string& text, std::string& source, std::string& clangFlags, std::string& error);

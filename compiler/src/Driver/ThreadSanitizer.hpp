// The driver: --sanitize thread for Windows; the declarations, in namespace driver (Driver.hpp includes this), the
// definitions in ThreadSanitizer.cpp.
  // A sanitized Windows module's text with its uses (calls and addresses alike) of the C functions the runtime wraps
  // naming the wrappers. Done on the finished text, so that the code kpp writes by hand (new's malloc) is renamed too.
  void nameSanitizerWrappers(std::string& text);

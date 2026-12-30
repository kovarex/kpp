// MacroKinds.inl: what a macro is: a string, a name, spliced text.
// Part of convert.cpp, included where it stood in its anonymous namespace (a file of its own since 2026-11-05, moved without a change).

  // Whether text is one or more string literals and nothing else (`"a" "b"`, `u8"x"`, `R"(x)"`).
  bool isStringLiterals(const std::string& text)
  {
    size_t i = 0;
    bool any = false;
    for (;;)
    {
      while (i < text.size() && (text[i] == ' ' || text[i] == '\t'))
        ++i;
      if (i == text.size())
        return any;
      if (text.compare(i, 2, "u8") == 0)
        i += 2;
      else if (text[i] == 'u' || text[i] == 'U' || text[i] == 'L')
        ++i;
      i += text.compare(i, 2, "R\"") == 0;
      if (i == text.size() || text[i] != '"')
        return false;
      const size_t start = i;
      i = quotedEnd(text, i);
      if (i < start + 2 || text[i - 1] != '"')
        return false;
      any = true;
    }
  }

  // Whether name is in capitals (letters, digits and underscores, a letter among them), as C's
  // macros and Windows' typedefs are.
  bool isAllCapsName(std::string_view name)
  {
    bool letter = false;
    for (char c : name)
    {
      if (c >= 'a' && c <= 'z')
        return false;
      letter = letter || (c >= 'A' && c <= 'Z');
    }
    return letter && name.size() > 1;
  }

  // Whether text is a qualified name, `A::b` (`#define vkCreateInstance VulkanImpl::CreateInstanceWrapper`).
  bool isQualifiedName(const std::string& text)
  {
    size_t i = 0, parts = 0;
    while (i < text.size())
    {
      if (!(isalpha((unsigned char)text[i]) || text[i] == '_'))
        return false;
      while (i < text.size() && (isalnum((unsigned char)text[i]) || text[i] == '_'))
        ++i;
      ++parts;
      if (i == text.size())
        break;
      if (text.compare(i, 2, "::") != 0)
        return false;
      i += 2;
    }
    return parts >= 2;
  }

  // Whether text is one number, `1`, `0x10u`, `202002L` or `0.5f`, a sign and parentheses around it allowed.
  bool isNumberText(std::string_view text)
  {
    while (text.size() > 2 && text.front() == '(' && text.back() == ')')
      text = text.substr(1, text.size() - 2);
    if (text.size() > 1 && (text[0] == '-' || text[0] == '+'))
      text.remove_prefix(1);
    if (text.empty() || !(isdigit((unsigned char)text[0]) || (text[0] == '.' && text.size() > 1 && isdigit((unsigned char)text[1]))))
      return false;
    for (size_t i = 1; i < text.size(); ++i)
      if (!(isalnum((unsigned char)text[i]) || text[i] == '_' || text[i] == '.' || (text[i] == '\'' && i + 1 < text.size()) ||
            ((text[i] == '-' || text[i] == '+') && (text[i - 1] == 'e' || text[i - 1] == 'E' || text[i - 1] == 'p' || text[i - 1] == 'P'))))
        return false;
    return true;
  }

  // Whether text is one name, `gflags`.
  bool isPlainName(const std::string& text)
  {
    return !text.empty() && (isalpha((unsigned char)text[0]) || text[0] == '_') &&
           std::all_of(text.begin(), text.end(), [](char c) { return isalnum((unsigned char)c) || c == '_'; });
  }

  // Whether an object-like macro's body starts an insertion into a stream that a qualified name names (open-vcdiff's
  // logging.h, `#define VCD_ERROR std::cerr << "ERROR: "`, used as `VCD_ERROR << "bad size " << size << VCD_ENDL;`):
  // no value but the start of each use's expression, which the conversion writes out at its uses, as the preprocessor
  // did (a constant of it would be the stream after one insertion, written once).
  bool isStreamInsertionBody(const std::string& body)
  {
    size_t a = body.find_first_not_of(" \t");
    size_t shift = body.find("<<");
    if (a == std::string::npos || shift == std::string::npos || shift <= a || body.compare(shift, 3, "<<=") == 0)
      return false;
    size_t b = body.find_last_not_of(" \t", shift - 1);
    return b != std::string::npos && b >= a && isQualifiedName(body.substr(a, b - a + 1));
  }

  // Whether an object-like macro's body is C++'s fallthrough attribute as a compiler spells it (re2's util.h:
  // `#define FALLTHROUGH_INTENDED [[clang::fallthrough]]` for clang, `[[gnu::fallthrough]]` for GCC): a use of it,
  // `FALLTHROUGH_INTENDED;`, is the statement `[[fallthrough]];`, which kpp writes `fallthrough;`.
  bool isFallthroughAttribute(const std::string& body)
  {
    std::string word;
    for (char c : body)
      if (c != ' ' && c != '\t')
        word += c;
    return word == "[[fallthrough]]" || word == "[[clang::fallthrough]]" || word == "[[gnu::fallthrough]]" ||
           word == "__attribute__((fallthrough))" || word == "__attribute__((__fallthrough__))";
  }

  // A function-like macro's parameters and text, as the place that reads a macro's text sees it: what a FunctionMacroLookup
  // finds by the macro's name (both null where it finds none).
  struct FunctionMacroText
  {
    const std::vector<std::string>* params = nullptr;
    const std::string* body = nullptr;
  };
  using FunctionMacroLookup = std::function<FunctionMacroText(const std::string&)>;

  // And an object-like macro's text by its name (null where it finds none).
  using ObjectMacroLookup = std::function<const std::string*(const std::string&)>;

  // A macro's text without the white space around it and the parentheses around all of it (`("paren")`: "paren").
  std::string withoutOuterParentheses(std::string text)
  {
    for (;;)
    {
      const size_t a = text.find_first_not_of(" \t\r\n"), b = text.find_last_not_of(" \t\r\n");
      text = a == std::string::npos ? std::string() : text.substr(a, b - a + 1);
      if (text.size() < 2 || text.front() != '(' || closingParenthesis(text, 0) != text.size() - 1)
        return text;
      text = text.substr(1, text.size() - 2);
    }
  }

  // Whether an object-like macro of the C library's headers (C's and POSIX's) has this name, or one of the compiler's
  // whose text no list of its macros has (clangValueMacros).
  bool isLibraryMacroName(const std::string& name)
  {
    static const std::set<std::string, std::less<>> names = []
    {
      std::set<std::string, std::less<>> all = {
        "NULL", "EOF", "WEOF", "BUFSIZ", "FILENAME_MAX", "FOPEN_MAX", "TMP_MAX", "L_tmpnam", "SEEK_SET", "SEEK_CUR",
        "SEEK_END", "_IOFBF", "_IOLBF", "_IONBF", "EXIT_SUCCESS", "EXIT_FAILURE", "RAND_MAX", "MB_CUR_MAX",
        "CLOCKS_PER_SEC", "TIME_UTC", "errno", "CHAR_BIT", "CHAR_MIN", "CHAR_MAX", "SCHAR_MIN", "SCHAR_MAX",
        "UCHAR_MAX", "SHRT_MIN", "SHRT_MAX", "USHRT_MAX", "INT_MIN", "INT_MAX", "UINT_MAX", "LONG_MIN", "LONG_MAX",
        "ULONG_MAX", "LLONG_MIN", "LLONG_MAX", "ULLONG_MAX", "MB_LEN_MAX", "SIZE_MAX", "SSIZE_MAX", "PTRDIFF_MIN",
        "PTRDIFF_MAX", "INTPTR_MIN", "INTPTR_MAX", "UINTPTR_MAX", "INTMAX_MIN", "INTMAX_MAX", "UINTMAX_MAX",
        "WCHAR_MIN", "WCHAR_MAX", "WINT_MIN", "WINT_MAX", "SIG_ATOMIC_MIN", "SIG_ATOMIC_MAX", "PATH_MAX", "NAME_MAX",
        "LINE_MAX", "ARG_MAX", "OPEN_MAX", "PIPE_BUF", "IOV_MAX", "HOST_NAME_MAX", "LOGIN_NAME_MAX", "MAX_PATH",
        "_MAX_PATH", "FLT_RADIX", "FLT_ROUNDS", "FLT_EVAL_METHOD", "DECIMAL_DIG", "HUGE_VAL", "HUGE_VALF", "HUGE_VALL",
        "INFINITY", "NAN", "M_E", "M_LOG2E", "M_LOG10E", "M_LN2", "M_LN10", "M_PI", "M_PI_2", "M_PI_4", "M_1_PI",
        "M_2_PI", "M_2_SQRTPI", "M_SQRT2", "M_SQRT1_2", "FP_NAN", "FP_INFINITE", "FP_ZERO", "FP_SUBNORMAL", "FP_NORMAL",
        "FE_DIVBYZERO", "FE_INEXACT", "FE_INVALID", "FE_OVERFLOW", "FE_UNDERFLOW", "FE_ALL_EXCEPT", "FE_DOWNWARD",
        "FE_TONEAREST", "FE_TOWARDZERO", "FE_UPWARD", "FE_DFL_ENV", "LC_ALL", "LC_COLLATE", "LC_CTYPE", "LC_MONETARY",
        "LC_NUMERIC", "LC_TIME", "LC_MESSAGES", "SIGABRT", "SIGFPE", "SIGILL", "SIGINT", "SIGSEGV", "SIGTERM", "SIGHUP",
        "SIGQUIT", "SIGTRAP", "SIGBUS", "SIGKILL", "SIGUSR1", "SIGUSR2", "SIGPIPE", "SIGALRM", "SIGCHLD", "SIGCONT",
        "SIGSTOP", "SIGTSTP", "SIGTTIN", "SIGTTOU", "SIG_DFL", "SIG_IGN", "SIG_ERR", "STDIN_FILENO", "STDOUT_FILENO",
        "STDERR_FILENO", "O_RDONLY", "O_WRONLY", "O_RDWR", "O_CREAT", "O_EXCL", "O_TRUNC", "O_APPEND", "O_NONBLOCK",
        "O_CLOEXEC", "O_DIRECTORY", "F_GETFD", "F_SETFD", "F_GETFL", "F_SETFL", "FD_CLOEXEC", "R_OK", "W_OK", "X_OK",
        "F_OK", "S_IRUSR", "S_IWUSR", "S_IXUSR", "S_IRWXU", "S_IRGRP", "S_IWGRP", "S_IXGRP", "S_IRWXG", "S_IROTH",
        "S_IWOTH", "S_IXOTH", "S_IRWXO", "S_IFMT", "S_IFREG", "S_IFDIR", "S_IFLNK", "RTLD_LAZY", "RTLD_NOW",
        "RTLD_GLOBAL", "RTLD_LOCAL", "RTLD_DEFAULT", "RTLD_NEXT", "PROT_NONE", "PROT_READ", "PROT_WRITE", "PROT_EXEC",
        "MAP_FAILED", "MAP_SHARED", "MAP_PRIVATE", "MAP_FIXED", "MAP_ANONYMOUS", "FD_SETSIZE", "INADDR_ANY",
        "INADDR_LOOPBACK", "EPERM", "ENOENT", "ESRCH", "EINTR", "EIO", "ENXIO", "E2BIG", "ENOEXEC", "EBADF", "ECHILD",
        "EAGAIN", "ENOMEM", "EACCES", "EFAULT", "EBUSY", "EEXIST", "EXDEV", "ENODEV", "ENOTDIR", "EISDIR", "EINVAL",
        "ENFILE", "EMFILE", "ENOTTY", "ETXTBSY", "EFBIG", "ENOSPC", "ESPIPE", "EROFS", "EMLINK", "EPIPE", "EDOM",
        "ERANGE", "EDEADLK", "ENAMETOOLONG", "ENOLCK", "ENOSYS", "ENOTEMPTY", "ELOOP", "EWOULDBLOCK", "EILSEQ",
        "EOVERFLOW", "ENOTSUP", "EOPNOTSUPP", "ETIMEDOUT", "ECONNREFUSED", "ECONNRESET", "ECONNABORTED", "EINPROGRESS",
        "EALREADY", "ENOTSOCK", "EADDRINUSE", "EADDRNOTAVAIL", "ENETUNREACH", "EHOSTUNREACH", "EISCONN", "ENOTCONN",
        "EMSGSIZE", "ENOBUFS", "EPROTO", "EBADMSG", "ECANCELED", "EOWNERDEAD", "ENOTRECOVERABLE", "__DATE__",
        "__TIME__", "__TIMESTAMP__", "__COUNTER__", "__INCLUDE_LEVEL__", "__BASE_FILE__"};
      for (const char* bits : {"8", "16", "32", "64"})
        for (const char* kind : {"", "_LEAST", "_FAST"})
          for (const char* end : {"_MIN", "_MAX"})
          {
            all.insert(std::string("INT") + kind + bits + end);
            if (end == std::string_view("_MAX"))
              all.insert(std::string("UINT") + kind + bits + end);
          }
      for (const char* type : {"FLT", "DBL", "LDBL"})
        for (const char* end : {"_DIG", "_MANT_DIG", "_DECIMAL_DIG", "_EPSILON", "_MIN", "_MAX", "_TRUE_MIN", "_MIN_EXP",
                                "_MAX_EXP", "_MIN_10_EXP", "_MAX_10_EXP", "_HAS_SUBNORM"})
          all.insert(std::string(type) + end);
      return all;
    }();
    return names.count(name);
  }

  // Whether the name is a macro of the system headers or of the compiler, whose text C++ has and the conversion does not
  // where no list of them says it (convertToKpp's systemMacroText). The compiler's own are all in --convert-predefines'
  // file, where one is given; without it the common ones are known by their names.
  bool isSystemMacroName(const std::string& name)
  {
    static const std::set<std::string, std::less<>> compilers = {
      "__cplusplus", "__STDC_VERSION__", "__STDC_HOSTED__", "__VERSION__", "__GNUC__", "__GNUC_MINOR__", "__GNUC_PATCHLEVEL__",
      "__clang__", "__clang_major__", "__clang_minor__", "__clang_patchlevel__", "__clang_version__", "_MSC_VER", "_MSC_FULL_VER",
      "__linux__", "__unix__", "__x86_64__", "__SIZEOF_POINTER__", "__SIZEOF_LONG__", "__SIZEOF_INT__", "__BYTE_ORDER__",
      "__CHAR_BIT__", "__INT_MAX__", "__LONG_MAX__", "__SIZE_MAX__", "__OPTIMIZE__"};
    return isLibraryMacroName(name) || (convertPredefines.empty() && compilers.count(name));
  }

  // The text of a macro of <limits.h>, which is the compiler's own header by clang and by g++: made of the compiler's
  // macros (clang's `(__SCHAR_MAX__*2 +1)` is 255), and those by their numbers where no list has them. Without a list
  // Visual C++'s stands for Windows, clang's for the others.
  std::optional<std::string> limitMacroText(const std::string& name)
  {
    const bool listed = !convertPredefines.empty();
    if (!listed && convertPlatform != "windows")
    {
      static const std::map<std::string, const char*, std::less<>> numbers = {
        {"__CHAR_BIT__", "8"}, {"__SCHAR_MAX__", "127"}, {"__SHRT_MAX__", "32767"}, {"__INT_MAX__", "2147483647"},
        {"__LONG_MAX__", "9223372036854775807L"}, {"__LONG_LONG_MAX__", "9223372036854775807LL"}};
      if (auto number = numbers.find(name); number != numbers.end())
        return number->second;
    }
    struct Texts
    {
      const char *clang, *gcc, *visualC;
    };
    static const std::map<std::string, Texts, std::less<>> limits = {
      {"CHAR_BIT", {"__CHAR_BIT__", "__CHAR_BIT__", "8"}},
      {"SCHAR_MIN", {"(-__SCHAR_MAX__-1)", "(-SCHAR_MAX - 1)", "(-128)"}},
      {"SCHAR_MAX", {"__SCHAR_MAX__", "__SCHAR_MAX__", "127"}},
      {"UCHAR_MAX", {"(__SCHAR_MAX__*2 +1)", "(SCHAR_MAX * 2 + 1)", "0xff"}},
      {"CHAR_MIN", {"SCHAR_MIN", "SCHAR_MIN", "SCHAR_MIN"}},
      {"CHAR_MAX", {"__SCHAR_MAX__", "SCHAR_MAX", "SCHAR_MAX"}},
      {"SHRT_MIN", {"(-__SHRT_MAX__ -1)", "(-SHRT_MAX - 1)", "(-32768)"}},
      {"SHRT_MAX", {"__SHRT_MAX__", "__SHRT_MAX__", "32767"}},
      {"USHRT_MAX", {"(__SHRT_MAX__ * 2 + 1)", "(SHRT_MAX * 2 + 1)", "0xffff"}},
      {"INT_MIN", {"(-__INT_MAX__ -1)", "(-INT_MAX - 1)", "(-2147483647 - 1)"}},
      {"INT_MAX", {"__INT_MAX__", "__INT_MAX__", "2147483647"}},
      {"UINT_MAX", {"(__INT_MAX__ *2U +1U)", "(INT_MAX * 2U + 1U)", "0xffffffff"}},
      {"LONG_MIN", {"(-__LONG_MAX__ -1L)", "(-LONG_MAX - 1L)", "(-2147483647L - 1)"}},
      {"LONG_MAX", {"__LONG_MAX__", "__LONG_MAX__", "2147483647L"}},
      {"ULONG_MAX", {"(__LONG_MAX__ *2UL+1UL)", "(LONG_MAX * 2UL + 1UL)", "0xffffffffUL"}},
      {"LLONG_MIN", {"(-__LONG_LONG_MAX__-1LL)", "(-LLONG_MAX - 1LL)", "(-9223372036854775807i64 - 1)"}},
      {"LLONG_MAX", {"__LONG_LONG_MAX__", "__LONG_LONG_MAX__", "9223372036854775807i64"}},
      {"ULLONG_MAX", {"(__LONG_LONG_MAX__*2ULL+1ULL)", "(LLONG_MAX * 2ULL + 1ULL)", "0xffffffffffffffffui64"}}};
    // (FreeBSD's clang takes the system's header)
    auto limit = limits.find(name);
    if (limit == limits.end() || convertPlatform == "freebsd")
      return std::nullopt;
    if (convertPredefines.count("__CHAR_UNSIGNED__") && name.starts_with("CHAR_M"))
      return name == "CHAR_MIN" ? "0" : "UCHAR_MAX";
    if (listed ? !convertPredefines.count("__GNUC__") && !convertPredefines.count("__clang__") : convertPlatform == "windows")
      return limit->second.visualC;
    return !listed || convertPredefines.count("__clang__") ? limit->second.clang : limit->second.gcc;
  }

  // The text of one of the C library's macros in C++ where every library of the platform has the same one, by the
  // platform's own headers: the ones that a program's own assertion macros meet most.
  std::optional<std::string> libraryMacroText(const std::string& name)
  {
    const bool windows = convertPlatform == "windows", bsd = convertPlatform == "freebsd", mac = convertPlatform == "mac";
    if (name == "EOF")
      return "(-1)";
    if (name == "NULL" && (!windows || convertPredefines.empty()))
      return windows ? "0" : "__null";
    if (name == "errno")
      return windows ? "(*_errno())" : bsd ? "(* __error())" : mac ? "(*__error())" : "(*__errno_location ())";
    return limitMacroText(name);
  }

  // The text of a macro body made of string literals, string macros (in objects, or the library's system
  // headers' in system) and calls of function-like macros (in macros) that give string literals, expanded:
  // luaconf.h's `LUA_QL("%s")` with `#define LUA_QL(x) "'" x "'"` is `"'" "%s" "'"`, SDL_stdinc.h's
  // `#define SDL_PRIu32 PRIu32` inttypes.h's `"u"`. In parentheses too, `#define SUFFIX (".kpp")` (until 2026-12-29 a
  // constant, a pointer to the characters: `sizeof(SUFFIX)` was 8). Empty when the body is anything else.
  // With defined, the texts of all the object-like macros of the file so far, also one that names a macro that is nothing
  // (oneTBB's `"libirml" DEBUG_SUFFIX ".so.1"`), and one whose function-like macros write an argument as a string
  // (OpenImageIO's `OIIO_MAKE_VERSION_STRING(OIIO_VERSION_MAJOR, ...)`, `#a "." #b` in the macro it calls): an argument
  // is expanded before it goes in, as the preprocessor does it, but for one after `#`. Where one after `#` came from
  // another macro's parameter and still has a name in it, which may be a macro of another file's: empty.
  std::string stringMacroText(const std::string& written, const std::map<std::string, std::string>& objects,
                              const FunctionMacroLookup& macros, const std::map<std::string, std::string>* system = nullptr,
                              int depth = 0, const ObjectMacroLookup* defined = nullptr)
  {
    if (depth > 8)
      return "";
    const std::string body = withoutOuterParentheses(written);
    // (an argument with the file's object-like macros replaced in it, through one another)
    std::function<std::string(const std::string&, int)> expandedArgument = [&](const std::string& argument, int level)
    {
      std::string result;
      for (size_t q = 0; q < argument.size();)
        if (size_t literal = quotedEnd(argument, q); literal != std::string::npos)
        {
          result.append(argument, q, literal - q);
          q = literal;
        }
        else if (isIdentChar(argument[q]))
        {
          size_t r = q;
          while (r < argument.size() && isIdentChar(argument[r]))
            ++r;
          std::string word = argument.substr(q, r - q);
          const std::string* text = level > 8 ? nullptr : (*defined)(word);
          result += text ? expandedArgument(*text, level + 1) : word;
          q = r;
        }
        else
          result += argument[q++];
      return result;
    };
    std::string out;
    size_t i = 0;
    auto skipSpace = [&]()
    {
      while (i < body.size() && (body[i] == ' ' || body[i] == '\t'))
        ++i;
    };
    for (skipSpace(); i < body.size(); skipSpace())
    {
      if (body[i] == '"')
      {
        size_t e = i + 1;
        while (e < body.size() && body[e] != '"')
          e += body[e] == '\\' ? 2 : 1;
        if (e >= body.size())
          return "";
        out += (out.empty() ? "" : " ") + body.substr(i, e + 1 - i);
        i = e + 1;
      }
      else if (isalpha((unsigned char)body[i]) || body[i] == '_')
      {
        size_t e = i;
        while (e < body.size() && (isalnum((unsigned char)body[e]) || body[e] == '_'))
          ++e;
        std::string name = body.substr(i, e - i);
        i = e;
        skipSpace();
        std::string text;
        const std::string* own = defined ? (*defined)(name) : nullptr;
        if (auto o = objects.find(name); o != objects.end() && isStringLiterals(o->second))
          text = o->second;
        else if (own && own->empty())
          continue; // (a macro that is nothing)
        else if (o == objects.end() && system && system->count(name))
          text = system->at(name);
        else if (FunctionMacroText m = i < body.size() && body[i] == '(' ? macros(name) : FunctionMacroText{}; m.body)
        {
          // The arguments, split at top-level commas, put in for the parameters by name.
          std::vector<std::string> args;
          int level = 0;
          size_t start = i + 1, k = i;
          for (; k < body.size(); ++k)
          {
            if (body[k] == '"')
            {
              k = quotedEnd(body, k) - 1;
              continue;
            }
            if (body[k] == '(')
              ++level;
            else if (body[k] == ')' && --level == 0)
              break;
            else if (body[k] == ',' && level == 1)
            {
              args.push_back(body.substr(start, k - start));
              start = k + 1;
            }
          }
          if (k >= body.size())
            return "";
          args.push_back(body.substr(start, k - start));
          i = k + 1;
          const std::vector<std::string>& params = *m.params;
          const std::string& macroBody = *m.body;
          if (args.size() != params.size())
            return "";
          std::string expanded;
          for (size_t q = 0; q < macroBody.size();)
          {
            if (isalpha((unsigned char)macroBody[q]) || macroBody[q] == '_')
            {
              size_t r = q;
              while (r < macroBody.size() && (isalnum((unsigned char)macroBody[r]) || macroBody[r] == '_'))
                ++r;
              std::string word = macroBody.substr(q, r - q);
              auto param = std::find(params.begin(), params.end(), word);
              expanded += param == params.end() ? word : defined ? expandedArgument(args[param - params.begin()], 0) : args[param - params.begin()];
              q = r;
            }
            else if (defined && macroBody[q] == '#' && macroBody.compare(q, 2, "##") != 0)
            {
              // (`#a`: the argument as the use has it)
              size_t r = macroBody.find_first_not_of(" \t", q + 1), e = r;
              while (e < macroBody.size() && isIdentChar(macroBody[e]))
                ++e;
              auto param = r == std::string::npos ? params.end() : std::find(params.begin(), params.end(), macroBody.substr(r, e - r));
              if (param == params.end())
                return "";
              const std::string& argument = args[param - params.begin()];
              if (depth > 0 && std::any_of(argument.begin(), argument.end(), [](char c) { return isalpha((unsigned char)c) || c == '_'; }))
                return "";
              expanded += stringize(argument);
              q = e;
            }
            else if (defined && macroBody.compare(q, 2, "##") == 0)
              return "";
            else if (macroBody[q] == '"')
            {
              size_t r = quotedEnd(macroBody, q);
              expanded += macroBody.substr(q, r - q);
              q = r;
            }
            else
              expanded += macroBody[q++];
          }
          text = stringMacroText(expanded, objects, macros, system, depth + 1, defined);
        }
        if (text.empty())
          return "";
        out += (out.empty() ? "" : " ") + text;
      }
      else
        return "";
    }
    return isStringLiterals(out) ? out : "";
  }

  // A C library's system headers' object-like macros that are string literals, through one another (glibc's
  // PRIu64, `__PRI64_PREFIX "u"`, is `"l" "u"`): the conversion writes them at their uses as it writes the
  // library's own string macros, and a macro of the library made of them is one too (SDL_PRIu32). A name two
  // headers define otherwise is none of them. Each one's body, as the headers define it, goes in system.strings.
  std::map<std::string, std::string> systemStringMacros(SystemHeaders& system)
  {
    std::map<std::string, std::string> objects;
    std::set<std::string> differing;
    for (const auto& [header, section] : system.found)
      for (const auto& [name, body] : section.macros)
        if (!isFunctionMacroEntry(body))
          if (auto [at, added] = objects.emplace(name, body); !added && at->second != body)
            differing.insert(name);
    for (const std::string& name : differing)
      objects.erase(name);
    std::map<std::string, std::string> out;
    const FunctionMacroLookup noFunctions = [](const std::string&) { return FunctionMacroText{}; };
    for (bool changed = true; changed;)
    {
      changed = false;
      for (const auto& [name, body] : objects)
        if (!out.count(name))
          if (std::string text = isStringLiterals(body) ? body : stringMacroText(body, out, noFunctions); !text.empty())
          {
            out[name] = text;
            system.strings[name] = body;
            changed = true;
          }
    }
    return out;
  }

  // Whether an object-like macro's text is a label's value and more labels after it, which its use begins as a `case`'s
  // value (Blender's shader tool: `#define EXPRESSION_TOKENS Ampersand: case BitwiseNot: case Colon`, used as `case
  // EXPRESSION_TOKENS:`): a `case` after a `:` outside brackets, no conditional's. Not one with a `default` among them,
  // which no list of values holds.
  bool continuesCaseLabel(const std::string& body)
  {
    bool continues = false;
    int depth = 0, questions = 0;
    for (size_t i = 0; i < body.size(); ++i)
      if (size_t literal = quotedEnd(body, i); literal != std::string::npos)
        i = literal - 1;
      else if (char c = body[i]; c == '(' || c == '[' || c == '{')
        ++depth;
      else if (c == ')' || c == ']' || c == '}')
        --depth;
      else if (depth == 0 && c == '?')
        ++questions;
      else if (c == ':' && i + 1 < body.size() && body[i + 1] == ':')
        ++i;
      else if (depth == 0 && c == ':' && questions > 0)
        --questions;
      else if (depth == 0 && c == ':')
      {
        size_t next = body.find_first_not_of(" \t\r\n\\", i + 1);
        size_t end = next;
        while (end < body.size() && isIdentChar(body[end]))
          ++end;
        if (next == std::string::npos || body.compare(next, end - next, "case") != 0)
          return false;
        continues = true;
      }
    return continues;
  }

  // Whether an object-like macro's body is no value but text C++ splices in where the name stands:
  // nothing (`#define LUAI_DDEF /* empty */`), declarations (lobject.h's `#define CommonHeader
  // GCObject *next; lu_byte tt; lu_byte marked`, used as `CommonHeader;` among a struct's members),
  // a type (`#define LUA_NUMBER double`, `#define LUAI_UMEM size_t`, `unsigned LUA_INT32`), or
  // storage and attribute words (`#define LUA_API extern "C"`, `#define l_noret void
  // __declspec(noreturn)`). The conversion writes such a macro out at its uses, as the
  // preprocessor did; a constant of it would be wrong.
  bool isSplicedMacroBody(std::string body)
  {
    body = commentsAsSpaces(body); // (outside its literals: a `"/*"` is no comment)
    if (body.find_first_not_of(" \t") == std::string::npos)
      return true;
    {
      // Case labels (Blender's DNA_ID_enums.h, `#define IDP_ANY_STRUCT_TYPE_CASE case IDP_CURVE_MAPPING: case
      // IDP_COLOR_BAND: case IDP_CURVE_PROFILE`, used as `IDP_ANY_STRUCT_TYPE_CASE: {`): the switch's labels at each use.
      // Until 2026-12-19 it was left with a TODO, each use a label kpp never jumps to in the case before it, so the
      // values went to the switch's default, SILENTLY, or, with none, did nothing (15 errors of kpp's check of
      // Blender's conversion, the switches without a default).
      size_t a = body.find_first_not_of(" \t");
      size_t e = a;
      while (e < body.size() && isIdentChar(body[e]))
        ++e;
      std::string_view first = std::string_view(body).substr(a, e - a);
      if ((first == "case" || first == "default") && (e == body.size() || !isIdentChar(body[e])))
        return true;
      // (and a label's value with more labels after it, `case EXPRESSION_TOKENS:`: until 2026-12-22 a TODO, "not declared")
      if (continuesCaseLabel(body))
        return true;
    }
    {
      // A member's path (zlib's deflate.h `#define Freq fc.freq`, used as `tree[n].Freq`).
      size_t a = body.find_first_not_of(" \t"), b = body.find_last_not_of(" \t");
      std::string path = body.substr(a, b - a + 1);
      bool member = path.find('.') != std::string::npos && !isdigit((unsigned char)path[0]) && path.back() != '.';
      for (size_t k = 0; k < path.size() && member; ++k)
        member = isIdentChar(path[k]) || (path[k] == '.' && k > 0 && path[k - 1] != '.');
      if (member)
        return true;
    }
    // Declarations, a braced initializer, a list (lobject.h's `#define NILCONSTANT {NULL}, LUA_TNIL`), the end of
    // blocks that another macro opens (Blender's `#define FOREACH_OBJECT_END } } ((void)0)` after a use of the
    // function-like FOREACH_OBJECT_BEGIN; until 2026-12-07 such a macro was left, its name standing in the code).
    int depth = 0;
    for (size_t i = 0; i < body.size(); ++i)
      if (size_t literal = quotedEnd(body, i); literal != std::string::npos)
        i = literal - 1;
      else if (body[i] == ';' || body[i] == '{' || body[i] == '}' || (body[i] == ',' && depth == 0))
        return true;
      else if (body[i] == '(')
        ++depth;
      else if (body[i] == ')')
        --depth;
    // (and C++'s constexpr and the like: fast_float's `#define FASTFLOAT_CONSTEXPR14 constexpr`, until 2026-12-07 left with
    // a TODO, its name standing before the function; and an access specifier and a try block's head: json.hpp's `#define
    // JSON_PRIVATE_UNLESS_TESTED private`, `public` in its tests' build, used as a label in its class, and `#define JSON_TRY
    // try`, until 2026-12-08 constants `= private;` and `= try;` that kpp refuses; and a statement's words: Eigen's Macros.h,
    // `#define EIGEN_THROW throw`, a rethrow at each use, until 2026-12-13 the constant `= throw;`, "expected an expression"
    // and its 7 uses "not declared"; and the words a member function's declaration takes, before it or after its
    // parameters: Bullet's btDbvt.h `#define DBVT_VIRTUAL virtual` before ICollide's member functions, until 2026-12-14 left
    // with a TODO, its name standing before each of them, kpp's error at each, and audaspace's Exception.h `#define
    // AUD_NOEXCEPT noexcept` after its exceptions' destructors and what(), until 2026-12-14 the constant `= noexcept;` and
    // each use "expected ';' or function body"; not `explicit`, which kpp has not, a constructor converting only where it
    // says implicit: the conversion reads that from the constructor's own words; and a pointer's restrict qualifier,
    // Imath's ImathPlatform.h `#define IMATH_RESTRICT __restrict`, until 2026-12-19 the constant `= __restrict;`, a parse
    // error, which kpp reads after a `*` as C's)
    static const std::set<std::string> words = {"void", "char", "short", "int", "long", "float", "double", "signed", "unsigned", "bool",
                                                "const", "volatile", "extern", "static", "inline", "__forceinline", "__inline", "register",
                                                "__vectorcall", "__cdecl", "__stdcall", "__fastcall", "__thiscall", "restrict", "__restrict",
                                                "__restrict__",
                                                "constexpr", "consteval", "constinit", "thread_local", "public", "protected", "private", "try",
                                                "throw", "return", "break", "continue", "goto", "virtual", "mutable", "noexcept",
                                                "override", "final"};
    bool keyword = false;
    size_t identifiers = 0;
    std::string last;
    for (size_t i = 0; i < body.size();)
    {
      char c = body[i];
      if (c == ' ' || c == '\t' || c == '*' || c == '&')
        ++i;
      else if (c == '"')
      {
        // extern "C"
        if (body.compare(i, 3, "\"C\"") != 0)
          return false;
        i += 3;
      }
      else if (isalpha((unsigned char)c) || c == '_')
      {
        size_t e = i;
        while (e < body.size() && (isalnum((unsigned char)body[e]) || body[e] == '_'))
          ++e;
        std::string w = body.substr(i, e - i);
        i = e;
        // (and C++'s alignas, a declaration's alignment as __declspec(align(16)) is: Eigen's `#define EIGEN_ALIGN_TO_BOUNDARY(n)
        // alignas(n)`, whose EIGEN_ALIGN16 was until 2026-12-13 the constant `= alignas(16);`, splicedCallText)
        // (a condition after noexcept and a dynamic exception specification's types after throw too: `noexcept(false)`,
        // `throw()`, each taken with its parentheses)
        size_t next = body.find_first_not_of(" \t", i);
        bool exceptionSpecification = (w == "noexcept" || w == "throw") && next != std::string::npos && body[next] == '(';
        if (w == "__declspec" || w == "__attribute__" || w == "alignas" || exceptionSpecification)
        {
          size_t open = body.find_first_not_of(" \t", i);
          if (open == std::string::npos || body[open] != '(')
            return false;
          int depth = 0;
          size_t k = open;
          for (; k < body.size(); ++k)
            if (body[k] == '(')
              ++depth;
            else if (body[k] == ')' && --depth == 0)
              break;
          if (k >= body.size())
            return false;
          i = k + 1;
          keyword = true;
        }
        else if (w == "template")
        {
          // An explicit specialization's `template<>`, a declaration's start as the words after it are (Cycles'
          // `#define ccl_device_template_spec template<> inline __attribute__((always_inline))`: until 2026-12-08 left
          // with a TODO, its name standing before each specialization, 67 of them in 12 files)
          size_t open = body.find_first_not_of(" \t", i);
          size_t close = open == std::string::npos || body[open] != '<' ? std::string::npos
                                                                          : body.find_first_not_of(" \t", open + 1);
          if (close == std::string::npos || body[close] != '>')
            return false;
          i = close + 1;
          keyword = true;
        }
        else if (words.count(w))
          keyword = true;
        else
        {
          ++identifiers;
          last = w;
        }
      }
      else if (body.compare(i, 2, "[[") == 0 && body.find("]]", i + 2) != std::string::npos)
      {
        // A C++ attribute, as __attribute__ is (Blender's `#define BLI_NO_UNIQUE_ADDRESS [[no_unique_address]]` before a
        // data member: until 2026-12-07 left with a TODO, its name read as the member's type, and Blender's Array and
        // Vector lost their allocator_ and inline_buffer_)
        i = body.find("]]", i + 2) + 2;
        keyword = true;
      }
      else
        return false;
    }
    // Words with at most one other name (`unsigned LUA_INT32`, `struct lua_State`), or a C typedef's
    // name alone (`size_t`, `ptrdiff_t`).
    return (keyword && identifiers <= 1) || (identifiers == 1 && last.size() > 2 && last.compare(last.size() - 2, 2, "_t") == 0);
  }

  // Whether an object-like macro's body calls a function, a name followed by `(` that is no
  // function-like macro (functionMacroNames: every one the converted files define) and no operator
  // of the language: UnitTest++'s `#define BREAK_UNDER_DEBUGGER (IsDebuggerPresent() &&
  // (DebugBreak(), true))`. Such a macro is written out at its uses, as the preprocessor writes it:
  // a constant would call the functions once, when the program starts.
  bool callsFunction(const std::string& body, const std::set<std::string>& functionMacroNames)
  {
    static const std::set<std::string> notCalls = {"sizeof", "alignof", "decltype", "static_cast", "reinterpret_cast", "const_cast",
                                                   "dynamic_cast", "noexcept", "alignas", "__declspec", "__attribute__", "__pragma",
                                                   "defined", "typeid", "L", "u8", "R"};
    for (size_t i = 0; i < body.size();)
    {
      if (size_t literal = quotedEnd(body, i); literal != std::string::npos)
        i = literal;
      else if (body.compare(i, 2, "/*") == 0)
      {
        size_t e = body.find("*/", i + 2);
        i = e == std::string::npos ? body.size() : e + 2;
      }
      else if (body.compare(i, 2, "//") == 0)
        return false;
      else if (isalpha((unsigned char)body[i]) || body[i] == '_')
      {
        size_t e = i;
        while (e < body.size() && (isIdentChar(body[e]) || (body[e] == ':' && e + 1 < body.size() && body[e + 1] == ':')))
          e += body[e] == ':' ? 2 : 1;
        std::string name = body.substr(i, e - i);
        size_t after = e;
        while (after < body.size() && (body[after] == ' ' || body[after] == '\t'))
          ++after;
        std::string last = name.substr(name.rfind(':') == std::string::npos ? 0 : name.rfind(':') + 1);
        if (after < body.size() && body[after] == '(' && !notCalls.count(last) && !functionMacroNames.count(name))
          return true;
        i = e;
      }
      else
        ++i;
    }
    return false;
  }

  // Whether an object-like macro's body reads a member or an element: `.` and a name after a name or a closing bracket
  // (not in a number, `1.f`), `->`, or `[` after one (Squirrel's sqvm.cpp `#define arg0 (_i_._arg0)`, `_i_` the
  // instruction its interpreter loop reads; sqvm.h's `#define TARGET _stack._vals[_stackbase+arg0]`, the VM's
  // members). Its names are the use's, a local or a member of the function it is used in, which a constant at the
  // file's scope does not see: it is written out at its uses, as the preprocessor writes it.
  bool readsMemberOrElement(const std::string& body)
  {
    std::string previous; // the last token before i outside literals: a name, a number or one character
    for (size_t i = 0; i < body.size();)
    {
      char c = body[i];
      if (size_t literal = quotedEnd(body, i); literal != std::string::npos)
      {
        i = literal;
        previous = "\"";
      }
      else if (body.compare(i, 2, "/*") == 0)
      {
        size_t e = body.find("*/", i + 2);
        i = e == std::string::npos ? body.size() : e + 2;
      }
      else if (body.compare(i, 2, "//") == 0)
        break;
      else if (isIdentChar(c))
      {
        size_t e = i;
        while (e < body.size() && (isIdentChar(body[e]) || (isdigit((unsigned char)c) && body[e] == '.')))
          ++e;
        previous = body.substr(i, e - i);
        i = e;
      }
      else if (c == ' ' || c == '\t')
        ++i;
      else
      {
        bool afterOperand = !previous.empty() && (isalpha((unsigned char)previous[0]) || previous[0] == '_' || previous == ")" || previous == "]");
        size_t next = body.find_first_not_of(" \t", i + 1);
        if (c == '-' && i + 1 < body.size() && body[i + 1] == '>' && afterOperand)
          return true;
        if (c == '.' && afterOperand && next != std::string::npos && (isalpha((unsigned char)body[next]) || body[next] == '_'))
          return true;
        if (c == '[' && afterOperand && !(i + 1 < body.size() && body[i + 1] == '['))
          return true;
        previous = std::string(1, c);
        ++i;
      }
    }
    return false;
  }

  // Whether an object-like macro's body is a value of type void, a cast to it, in any parentheses: `((void)0)`,
  // `(void)sizeof(x)`, `static_cast<void>(0)`, `void(0)`. No constant is of that type: such a macro is written out at its
  // uses (OpenImageIO's `#define OIIO_ABORT_IF_DEBUG (void)0`, the last operand of its assertions' comma expression; until
  // 2026-12-22 `const auto OIIO_ABORT_IF_DEBUG = (void)0;`, "the variable ... is of type void, which holds no value").
  bool isVoidValue(const std::string& body)
  {
    std::string text;
    for (char c : directiveWithoutComments(body))
      if (!isspace((unsigned char)c) && c != '\\')
        text += c;
    // (the parentheses around the whole text)
    while (text.size() > 2 && text.front() == '(' && text.back() == ')')
    {
      int depth = 0;
      size_t close = 0;
      for (; close < text.size(); ++close)
      {
        depth += text[close] == '(' ? 1 : text[close] == ')' ? -1 : 0;
        if (depth == 0)
          break;
      }
      if (close + 1 != text.size())
        break;
      text = text.substr(1, text.size() - 2);
    }
    return (text.size() > 6 && text.compare(0, 6, "(void)") == 0) || text.compare(0, 18, "static_cast<void>(") == 0 || text.compare(0, 5, "void(") == 0;
  }

  // Whether an object-like macro's body is an operation: an operator between two operands outside any brackets (`1 + 2`,
  // `1 << 4`, Cycles' `BVH_MOTION | BVH_HAIR`, `a ? b : c`), whose operands the operators around a use take apart, as the
  // preprocessor writes the text there: `SUM * 3` of `#define SUM 1 + 2` is `1 + 2 * 3`, 7, and `~FLAG` of `#define FLAG 1
  // << 1` is `~1 << 1`, -4. Such a macro is written out at its uses: a constant is one operand there (9, and -3). So is one
  // whose first operand stands before each use, `0.51 DEGREES` of `#define DEGREES *MATH_DEG_TO_RAD` (sky_hosek.cpp). A sign
  // or another prefix operator before an operand (`-1`, `~0u`), a type's `*` or `&` (`Node *`), a template's angle brackets
  // (`std::numeric_limits<float>::max()`), a list (`2,1,0`) and an assignment are none.
  bool isOperationBody(const std::string& body)
  {
    auto isLiteralStart = [&](size_t i) { return quotedEnd(body, i) != std::string::npos; };
    // (past spaces, comments and the backslashes that continue the #define's line)
    auto skipSpaces = [&](size_t i)
    {
      for (;;)
      {
        while (i < body.size() && (body[i] == ' ' || body[i] == '\t' || body[i] == '\r' || body[i] == '\n' ||
                                   (body[i] == '\\' && body.find_first_not_of(" \t\r", i + 1) < body.size() &&
                                    body[body.find_first_not_of(" \t\r", i + 1)] == '\n')))
          ++i;
        if (body.compare(i, 2, "/*") != 0)
          return i;
        size_t e = body.find("*/", i + 2);
        i = e == std::string::npos ? body.size() : e + 2;
      }
    };
    auto wordEnd = [&](size_t i)
    {
      while (i < body.size() && isIdentChar(body[i]))
        ++i;
      return i;
    };
    // (C++'s words that start no operand, a declaration's among them, and those that are binary operators)
    static const std::set<std::string> prefixWords = {"sizeof", "alignof", "new",    "delete", "throw",    "co_await", "not",
                                                      "compl",  "const",   "volatile", "static", "constexpr", "typename", "struct",
                                                      "class",  "enum",    "union",  "unsigned", "signed"};
    static const std::set<std::string> operatorWords = {"and", "or", "xor", "bitand", "bitor", "not_eq"};
    // Whether an operand starts at i, after any prefix operators (`btScalar **` and `Node &` are types, `a * -b` a product).
    auto operandAfter = [&](size_t i)
    {
      i = skipSpaces(i);
      while (i < body.size() && strchr("+-!~*&", body[i]))
        i = skipSpaces(i + 1);
      if (i >= body.size())
        return false;
      if (isLiteralStart(i) || isdigit((unsigned char)body[i]) || body[i] == '(' || body[i] == '.' || body.compare(i, 2, "::") == 0)
        return true;
      if (!isIdentChar(body[i]))
        return false;
      std::string word = body.substr(i, wordEnd(i) - i);
      return !(prefixWords.count(word) || operatorWords.count(word)) || word == "sizeof" || word == "alignof" || word == "new" ||
             word == "not" || word == "compl";
    };
    // (where the angle brackets of a template's arguments that open at i, after a name, close; npos where that `<` is an
    // operator: no `>` closes it before an operator that a template's argument holds only in brackets)
    auto templateArgumentsEnd = [&](size_t i) -> size_t
    {
      int angles = 0, brackets = 0;
      for (; i < body.size(); ++i)
      {
        if (isLiteralStart(i))
        {
          i = quotedEnd(body, i) - 1;
          continue;
        }
        char c = body[i];
        if (c == '(' || c == '[' || c == '{')
          ++brackets;
        else if (c == ')' || c == ']' || c == '}')
        {
          if (--brackets < 0)
            return std::string::npos;
        }
        else if (brackets == 0)
        {
          if (body.compare(i, 2, "&&") == 0 || body.compare(i, 2, "||") == 0 || body.compare(i, 2, "<<") == 0 ||
              body.compare(i, 2, "<=") == 0 || c == '?' || c == ';')
            return std::string::npos;
          if (c == '<')
            ++angles;
          else if (c == '>' && --angles == 0)
            return i + 1;
        }
      }
      return std::string::npos;
    };
    static const char* const operators[] = {"<<=", ">>=", "<=>", "->*", "...", "::", "->", "++", "--", "<<", ">>", "<=", ">=",
                                            "==",  "!=",  "&&",  "||",  "+=",  "-=", "*=", "/=", "%=", "&=", "|=", "^=", ".*"};
    static const std::set<std::string> binary = {"*", "/", "%", "+", "-", "<<", ">>", "<", ">", "<=", ">=", "==", "!=", "&", "^",
                                                 "|", "&&", "||", "?", "<=>"};
    // (an operator that is no prefix one before the first operand; `*p`, a dereference, reads its object at each use too)
    if (size_t first = skipSpaces(0); first < body.size() && strchr("*/%^|", body[first]) && operandAfter(first + 1))
      return true;
    bool operand = false; // whether the last token outside brackets ends an operand
    int depth = 0;
    for (size_t i = 0; i < body.size();)
    {
      char c = body[i];
      if (isLiteralStart(i))
      {
        i = quotedEnd(body, i);
        operand = operand || depth == 0;
      }
      else if (size_t after = skipSpaces(i); after > i)
        i = after;
      else if (body.compare(i, 2, "//") == 0)
        break;
      else if (isdigit((unsigned char)c) || (c == '.' && i + 1 < body.size() && isdigit((unsigned char)body[i + 1])))
      {
        // (a number: `1.5f`, `0x1p-3`, `1e-5`, `1'000`)
        for (++i; i < body.size();)
          if (isIdentChar(body[i]) || body[i] == '.' || (body[i] == '\'' && isDigitSeparator(body, i)) ||
              ((body[i] == '+' || body[i] == '-') && strchr("eEpP", body[i - 1])))
            ++i;
          else
            break;
        operand = operand || depth == 0;
      }
      else if (isIdentChar(c))
      {
        size_t e = wordEnd(i);
        std::string word = body.substr(i, e - i);
        i = e;
        if (depth > 0)
          continue;
        if (operatorWords.count(word))
        {
          if (operand && operandAfter(i))
            return true;
          operand = false;
          continue;
        }
        operand = !prefixWords.count(word);
        if (size_t open = skipSpaces(i); operand && open < body.size() && body[open] == '<')
          if (size_t close = templateArgumentsEnd(open); close != std::string::npos)
            i = close;
      }
      else if (c == '(' || c == '[' || c == '{')
      {
        ++depth;
        ++i;
      }
      else if (c == ')' || c == ']' || c == '}')
      {
        depth = std::max(depth - 1, 0);
        operand = operand || depth == 0;
        ++i;
      }
      else
      {
        // an operator: the longest of C++'s at i
        std::string op(1, c);
        for (const char* o : operators)
          if (body.compare(i, strlen(o), o) == 0)
          {
            op = o;
            break;
          }
        i += op.size();
        if (depth > 0)
          continue;
        if (operand && binary.count(op) && operandAfter(i))
          return true;
        // (a postfix `++` or `--` leaves an operand; `.`, `->` and `::` a member's or a scope's name to come)
        operand = operand && (op == "++" || op == "--");
      }
    }
    return false;
  }

  // Whether an object-like macro's body names a value that may differ between its definition and a use, or from one use to
  // the next (varyingNames, the program's names of variables that are no constants, parameters, locals and data members):
  // Squirrel's sqlexer.cpp `#define CUR_CHAR (_currdata)`, the lexer's current character. It is written out at its uses,
  // as the preprocessor writes it: a constant would read the value once, when the program starts (until 2026-12-02
  // `const auto CURRENT = (counter);`, which read 0 where C++ reads the counter at each use). A name after `.` or `->` is
  // a member's (readsMemberOrElement), a literal's text none.
  bool namesVaryingValue(const std::string& body, const std::set<std::string>& varyingNames)
  {
    if (varyingNames.empty())
      return false;
    std::string previous; // the last token before i outside literals and comments
    for (size_t i = 0; i < body.size();)
    {
      char c = body[i];
      if (size_t literal = quotedEnd(body, i); literal != std::string::npos)
      {
        i = literal;
        previous = "\"";
      }
      else if (body.compare(i, 2, "/*") == 0)
      {
        size_t e = body.find("*/", i + 2);
        i = e == std::string::npos ? body.size() : e + 2;
      }
      else if (body.compare(i, 2, "//") == 0)
        break;
      else if (isdigit((unsigned char)c))
      {
        while (i < body.size() && (isIdentChar(body[i]) || body[i] == '.' || body[i] == '\''))
          ++i; // (a number, `1.5f`, `0x1'0000`)
        previous = "0";
      }
      else if (isIdentChar(c))
      {
        size_t e = i;
        while (e < body.size() && isIdentChar(body[e]))
          ++e;
        if (previous != "." && previous != "->" && varyingNames.count(body.substr(i, e - i)))
          return true;
        previous = body.substr(i, e - i);
        i = e;
      }
      else if (c == ' ' || c == '\t')
        ++i;
      else
      {
        previous = c == '-' && i + 1 < body.size() && body[i + 1] == '>' ? "->" : std::string(1, c);
        i += previous.size();
      }
    }
    return false;
  }

  // The words C's preprocessor and the compilers make the place of their use: its file, its line, a count of the uses
  // before it, the name of the function around it.
  bool isPlaceOfUseWord(const std::string& name)
  {
    static const std::set<std::string> words = {"__FILE__",     "__LINE__",     "__FILE_NAME__", "__BASE_FILE__",       "__COUNTER__",
                                                "__func__",     "__FUNCTION__", "__FUNCSIG__",   "__PRETTY_FUNCTION__", "__builtin_FILE",
                                                "__builtin_LINE", "__builtin_FUNCTION"};
    return words.count(name) != 0;
  }

  // Whether an object-like macro's text names the place of its use (isPlaceOfUseWord), in its own words or in the text
  // of a macro that it names or calls (macroText: a macro's text by its name, or null), to a depth of 8. Such a macro
  // is written out at its uses, which give the words their file, line and function there, as C's preprocessor expands
  // the macro at each: a constant has its definition's (until 2026-12-13 `#define LINE_TEXT STRINGIFY(__LINE__)` was
  // the constant `"" "" "5"`, the line of the #define where C has each use's, and Blender's `#define AT __FILE__ ":"
  // STRINGIFY(__LINE__)` a TODO line, whose uses named nothing declared). A name after `.` or `->` is a member's, a literal's
  // text none.
  bool namesPlaceOfUse(const std::string& body, const std::function<const std::string*(const std::string&)>& macroText = nullptr,
                       int depth = 0)
  {
    std::string previous; // the last token before i outside literals and comments
    for (size_t i = 0; i < body.size();)
    {
      char c = body[i];
      if (size_t literal = quotedEnd(body, i); literal != std::string::npos)
      {
        i = literal;
        previous = "\"";
      }
      else if (body.compare(i, 2, "/*") == 0)
      {
        size_t e = body.find("*/", i + 2);
        i = e == std::string::npos ? body.size() : e + 2;
      }
      else if (body.compare(i, 2, "//") == 0)
        break;
      else if (isdigit((unsigned char)c))
      {
        while (i < body.size() && (isIdentChar(body[i]) || body[i] == '.' || body[i] == '\''))
          ++i; // (a number, `1.5f`, `0x1'0000`)
        previous = "0";
      }
      else if (isIdentChar(c))
      {
        size_t e = i;
        while (e < body.size() && isIdentChar(body[e]))
          ++e;
        std::string name = body.substr(i, e - i);
        if (previous != "." && previous != "->")
        {
          if (isPlaceOfUseWord(name))
            return true;
          if (const std::string* text = macroText && depth < 8 ? macroText(name) : nullptr;
              text && *text != body && namesPlaceOfUse(*text, macroText, depth + 1))
            return true;
        }
        previous = std::move(name);
        i = e;
      }
      else if (c == ' ' || c == '\t')
        ++i;
      else
      {
        previous = c == '-' && i + 1 < body.size() && body[i + 1] == '>' ? "->" : std::string(1, c);
        i += previous.size();
      }
    }
    return false;
  }

  // The arguments between a macro use's parentheses (without them), split at the commas no parenthesis holds, each
  // without the white space around it. None for an empty text.
  std::vector<std::string> macroArgumentsOf(const std::string& text)
  {
    std::vector<std::string> arguments;
    if (text.find_first_not_of(" \t\r\n") == std::string::npos)
      return arguments;
    size_t from = 0;
    int depth = 0;
    for (size_t k = 0; k <= text.size(); ++k)
    {
      if (size_t end = k < text.size() ? commentEnd(text, k) : std::string::npos; end != std::string::npos)
      {
        k = end - 1; // (a comment: no commas, no literals)
        continue;
      }
      if (size_t literal = quotedEnd(text, k); literal != std::string::npos)
      {
        k = literal - 1;
        continue;
      }
      if (k < text.size() && text[k] == '(')
        ++depth;
      else if (k < text.size() && text[k] == ')')
        --depth;
      else if (k == text.size() || (text[k] == ',' && depth == 0))
      {
        std::string argument = text.substr(from, k - from);
        size_t a = argument.find_first_not_of(" \t\r\n"), b = argument.find_last_not_of(" \t\r\n");
        arguments.push_back(a == std::string::npos ? std::string() : argument.substr(a, b - a + 1));
        from = k + 1;
      }
    }
    return arguments;
  }

  // A function-like macro's text with a use's arguments put in as they are written, unexpanded, which is enough to tell
  // what the text is (callsMacroOfNoConstant): a parameter's name is its argument, `__VA_ARGS__` (or a named variadic
  // parameter, `args...`) the arguments from the variadic parameter on, `#param` the argument as a string literal, and
  // `##` joins its neighbours.
  std::string functionMacroWithArguments(const std::vector<std::string>& params, const std::string& body, const std::vector<std::string>& args)
  {
    auto argumentOf = [&](const std::string& name) -> std::optional<std::string>
    {
      for (size_t p = 0; p < params.size(); ++p)
      {
        const std::string& param = params[p];
        bool variadic = param.size() >= 3 && param.compare(param.size() - 3, 3, "...") == 0;
        std::string own = !variadic ? param : param == "..." ? std::string("__VA_ARGS__") : param.substr(0, param.find_last_not_of(" .") + 1);
        if (own != name)
          continue;
        if (!variadic)
          return p < args.size() ? args[p] : std::string();
        std::string joined;
        for (size_t a = p; a < args.size(); ++a)
          joined += (a > p ? ", " : "") + args[a];
        return joined;
      }
      return std::nullopt;
    };
    std::string out;
    for (size_t i = 0; i < body.size();)
    {
      char c = body[i];
      if (size_t end = commentEnd(body, i); end != std::string::npos)
      {
        out.append(body, i, end - i); // (a comment as written: no parameters, no literals)
        i = end;
      }
      else if (size_t literal = quotedEnd(body, i); literal != std::string::npos)
      {
        out.append(body, i, literal - i);
        i = literal;
      }
      else if (c == '#' && i + 1 < body.size() && body[i + 1] == '#')
      {
        while (!out.empty() && (out.back() == ' ' || out.back() == '\t'))
          out.pop_back();
        for (i += 2; i < body.size() && (body[i] == ' ' || body[i] == '\t');)
          ++i;
      }
      else if (c == '#')
      {
        size_t n = i + 1;
        while (n < body.size() && (body[n] == ' ' || body[n] == '\t'))
          ++n;
        size_t e = n;
        while (e < body.size() && isIdentChar(body[e]))
          ++e;
        std::optional<std::string> argument = argumentOf(body.substr(n, e - n));
        if (!argument)
        {
          out += c;
          ++i;
          continue;
        }
        out += '"';
        for (char a : *argument)
        {
          if (a == '"' || a == '\\')
            out += '\\';
          out += a;
        }
        out += '"';
        i = e;
      }
      else if (isIdentChar(c))
      {
        size_t e = i;
        while (e < body.size() && isIdentChar(body[e]))
          ++e;
        std::string name = body.substr(i, e - i);
        std::optional<std::string> argument = isdigit((unsigned char)c) ? std::nullopt : argumentOf(name);
        out += argument ? *argument : name;
        i = e;
      }
      else
        out += body[i++];
    }
    return out;
  }

  // The text of an object-like macro whose whole text is one call of a function-like macro (functions: those its definition
  // sees, by name) whose text, the call's arguments put in, is text C++ splices in (isSplicedMacroBody), directly or
  // through such a call in turn: that text, which the conversion writes out at the macro's uses as a spliced macro's own.
  // Eigen's ConfigureVectorization.h, `#define EIGEN_ALIGN16 EIGEN_ALIGN_TO_BOUNDARY(16)` with `#define
  // EIGEN_ALIGN_TO_BOUNDARY(n) alignas(n)`: until 2026-12-13 the constant `const auto EIGEN_ALIGN16 = alignas(16);`, and the
  // name standing before each aligned array of Eigen's headers (34, about 50 errors of kpp's check). None for any other text.
  std::optional<std::string> splicedCallText(const std::string& body, const FunctionMacroLookup& functions, int depth = 0)
  {
    size_t a = body.find_first_not_of(" \t"), b = body.find_last_not_of(" \t");
    if (a == std::string::npos || !(isalpha((unsigned char)body[a]) || body[a] == '_') || body[b] != ')')
      return std::nullopt;
    size_t e = a;
    while (e < body.size() && isIdentChar(body[e]))
      ++e;
    size_t open = body.find_first_not_of(" \t", e);
    if (open == std::string::npos || body[open] != '(')
      return std::nullopt;
    size_t close = closingParenthesis(body, open);
    if (close != b)
      return std::nullopt;
    FunctionMacroText macro = functions(body.substr(a, e - a));
    if (!macro.params || !macro.body)
      return std::nullopt;
    std::string text = functionMacroWithArguments(*macro.params, *macro.body, macroArgumentsOf(body.substr(open + 1, close - open - 1)));
    if (isSplicedMacroBody(text))
      return text;
    return depth < 8 ? splicedCallText(text, functions, depth + 1) : std::nullopt;
  }

  bool namesMacroOfNoConstant(const std::string& body, const std::string& self, const std::map<std::string, std::string>& objects,
                              const std::set<std::string>* functionMacroNames, const std::set<std::string>* varyingNames, int depth,
                              const FunctionMacroLookup* functions);
  bool callsMacroOfNoConstant(const std::string& body, const FunctionMacroLookup& functions, const std::map<std::string, std::string>& objects,
                              const std::set<std::string>* functionMacroNames, const std::set<std::string>* varyingNames, int depth = 0);

  // Whether an object-like macro's text, without its comments, is a value of literals: numbers, strings and characters, a
  // null pointer's and a truth value's words, the names of built-in types (a cast) and the names that `named` takes.
  template<typename Named>
  bool isValueOfLiterals(const std::string& text, Named named)
  {
    static const std::set<std::string> words = {"NULL",     "nullptr",  "true",     "false",    "unsigned",  "signed",  "bool",     "char",
                                                "short",    "int",      "long",     "float",    "double",    "size_t",  "wchar_t",  "char8_t",
                                                "char16_t", "char32_t", "int8_t",   "int16_t",  "int32_t",   "int64_t", "uint8_t",  "uint16_t",
                                                "uint32_t", "uint64_t", "intptr_t", "uintptr_t", "intmax_t", "uintmax_t"};
    for (size_t k = 0; k < text.size();)
      if (size_t literal = quotedEnd(text, k); literal != std::string::npos)
        k = literal;
      else if (isdigit((unsigned char)text[k]))
        while (k < text.size() && (isIdentChar(text[k]) || text[k] == '.' || (text[k] == '\'' && isDigitSeparator(text, k))))
          ++k;
      else if (isalpha((unsigned char)text[k]) || text[k] == '_')
      {
        size_t e = k;
        while (e < text.size() && isIdentChar(text[e]))
          ++e;
        if (std::string word = text.substr(k, e - k); !words.count(word) && !named(word))
          return false;
        k = e;
      }
      else
        ++k;
    return true;
  }

  // An object-like macro's text looked at as the value of a constant, `const auto NAME = TEXT;`: without its comments, how
  // many quotes it has, and whether it may be one: names, numbers, characters and the operators of a value, and no word of a
  // declaration. (Not a comparison, `(LEVEL == 3)`, nor a `%`: most are for #if lines alone, oneTBB's `#define
  // __TBB_CPP17_PRESENT (__TBB_LANG >= 201703L)`, whose names the program does not declare.)
  struct ConstantText
  {
    std::string checked;
    int quotes = 0;
    bool constant = true;
    // (a text of one literal, or of none)
    bool isValue() const { return constant && (quotes == 0 || quotes == 2); }
  };
  ConstantText constantText(const std::string& body, bool ofC)
  {
    ConstantText text;
    std::string& checked = text.checked;
    int& quotes = text.quotes;
    bool& constant = text.constant;
    int depth = 0;
    // Checked without its comments, with tabs and line ends as spaces (lstate.h's `#define
    // CIST_LUA\t(1<<0)\t/* ... */`) and with what a character literal holds as `x`
    // (lstrlib.c's `#define L_ESC '%'`).
    checked = directiveWithoutComments(body);
    for (char& c : checked)
      if (c == '\t' || c == '\r' || c == '\n')
        c = ' ';
    for (size_t c = 0; c < checked.size(); ++c)
      if (checked[c] == '"')
      {
        for (++c; c < checked.size() && checked[c] != '"'; ++c)
          if (checked[c] == '\\')
            ++c;
      }
      else if (checked[c] == '\'' && !(c > 0 && isalnum((unsigned char)checked[c - 1]))) // not a digit separator
      {
        for (++c; c < checked.size() && checked[c] != '\''; ++c)
        {
          if (checked[c] == '\\' && c + 1 < checked.size())
            checked[c++] = 'x';
          checked[c] = 'x';
        }
      }
    // A qualified name in a value (re2's dfa.cc: `#define DeadState reinterpret_cast<DFA::State*>(1)`), but not as the
    // whole body, which is written out at its uses, each definition's where a file defines the name more than once
    // (objectMacroAt; OpenTTD's engines.h, `#define S LandscapeType::Tropic` and later `#define S EngineClass::Steam`,
    // whose constants were two of one name), nor in a string, whose `:` makes no constant as before.
    size_t bodyStart = checked.find_first_not_of(' '), bodyEnd = checked.find_last_not_of(' ');
    bool qualifiedName = bodyStart != std::string::npos && isQualifiedName(checked.substr(bodyStart, bodyEnd + 1 - bodyStart));
    // In C++ a choice in parentheses too (Blender's MEM_guardedalloc.h: MEM_MIN_CPP_ALIGNMENT,
    // `(__STDCPP_DEFAULT_NEW_ALIGNMENT__ < alignof(void *) ? __STDCPP_DEFAULT_NEW_ALIGNMENT__ : alignof(void *))`, which
    // its allocators' static_asserts name; until 2026-12-14 a TODO line, and each use "not declared"): a `:` that
    // closes a `?` of its parentheses, not a label's or an access specifier's (`public:`). One outside parentheses is
    // written out at its uses (isOperationBody); C's macros are all written out.
    std::vector<int> choices; // the parentheses' depth at each `?` whose `:` is to come
    for (size_t k = 0; k < checked.size(); ++k)
    {
      char c = checked[k];
      if (c == '"')
        ++quotes;
      else if (c == ':' && k + 1 < checked.size() && checked[k + 1] == ':' && !qualifiedName && quotes % 2 == 0)
        ++k;
      else if (c == '?' && !ofC && quotes % 2 == 0)
        choices.push_back(depth);
      else if (c == ':' && !ofC && quotes % 2 == 0 && !choices.empty() && choices.back() == depth)
        choices.pop_back();
      else if (!(isIdentChar(c) || strchr(" .+-*/()<>|&~!^,'\\xX", c)))
        constant = false;
      else if (quotes % 2 == 0)
      {
        depth += c == '(' ? 1 : c == ')' ? -1 : 0;
        if (c == ',' && depth == 0)
          constant = false; // a list (`2,1,0` for a resource script), not a value
      }
    }
    if (!choices.empty())
      constant = false; // (a `?` without its `:`)
    // A body of declaration words (`#define STBDDEF static`) is no value either; its comments' words are none
    // (lz4hc.h's `#define LZ4_STREAMHC_MINSIZE  262200  /* static size, for inter-version compatibility */`,
    // until 2026-11-22 a TODO, "'LZ4_STREAMHC_MINSIZE' is not declared" in Unreal's copy of LZ4).
    static const std::set<std::string> declarationWords = {
      "static",  "inline", "extern", "const", "volatile", "register", "thread_local", "constexpr",     "virtual",  "explicit",
      "friend",  "typedef", "struct", "class", "union",   "enum",     "template",     "typename",      "using",    "namespace",
      "__forceinline", "__inline", "__declspec", "__cdecl", "__stdcall", "__fastcall"};
    for (size_t k = 0; k < checked.size() && constant;)
    {
      if (checked[k] == '"')
      {
        size_t e = checked.find('"', k + 1);
        k = e == std::string::npos ? checked.size() : e + 1;
      }
      else if (isalpha((unsigned char)checked[k]) || checked[k] == '_')
      {
        size_t e = k;
        while (e < checked.size() && isIdentChar(checked[e]))
          ++e;
        if (declarationWords.count(checked.substr(k, e - k)))
          constant = false;
        k = e;
      }
      else if (isdigit((unsigned char)checked[k]))
      {
        while (k < checked.size() && isIdentChar(checked[k]))
          ++k;
      }
      else
        ++k;
    }
    return text;
  }

  // Whether a macro's text is string literals with names or calls beside them, which other macros may make literals
  // (stringMacroText): Blender's `#define BKE_TEMPLATE_EXPRESSION_ABBREVIATION "{" BLI_STR_UTF8_HORIZONTAL_ELLIPSIS "}"`.
  bool mayBeStringLiterals(const std::string& written)
  {
    if (written.find('"') == std::string::npos)
      return false;
    const std::string text = withoutOuterParentheses(directiveWithoutComments(written));
    for (size_t k = 0; k < text.size();)
      if (size_t literal = quotedEnd(text, k); literal != std::string::npos)
      {
        if (text[k] != '"')
          return false; // (a character)
        k = literal;
      }
      else if (isalpha((unsigned char)text[k]) || text[k] == '_')
      {
        while (k < text.size() && isIdentChar(text[k]))
          ++k;
        if (size_t open = text.find_first_not_of(" \t\r\n", k); open != std::string::npos && text[open] == '(')
        {
          const size_t close = closingParenthesis(text, open);
          if (close >= text.size())
            return false;
          k = close + 1;
        }
      }
      else if (isspace((unsigned char)text[k]))
        ++k;
      else
        return false;
    return true;
  }

  // Whether the text of an object-like macro that the conversion writes out at its uses (objects: those macros' texts,
  // by name) is a value that can be no constant: it reads a member or an element, calls a function, names a value that
  // may vary or the place of its use (namesPlaceOfUse) or starts an insertion into a stream, is an operation whose
  // operands the operators around each use take apart (isOperationBody) or a value that the conversion makes no constant of
  // (constantText, but for one that other macros may make string literals), or names another of objects whose text is such
  // a value, or calls a function-like macro (functions, where given) whose text is, in turn.
  // A string's text, a qualified name and spliced text (a type, storage words: SIMD_T in Bullet's `#define SIMD_T_SIZE
  // sizeof(SIMD_T)`, a constant) are none.
  bool textCanBeNoConstant(const std::string& text, const std::map<std::string, std::string>& objects,
                           const std::set<std::string>* functionMacroNames, const std::set<std::string>* varyingNames, int depth = 0,
                           const FunctionMacroLookup* functions = nullptr)
  {
    if (isStringLiterals(text) || isQualifiedName(text))
      return false;
    if (readsMemberOrElement(text) || isStreamInsertionBody(text) || namesPlaceOfUse(text) || isOperationBody(text) ||
        isVoidValue(text) || (functionMacroNames && callsFunction(text, *functionMacroNames)) ||
        (varyingNames && namesVaryingValue(text, *varyingNames)) ||
        (!isSplicedMacroBody(text) && !constantText(text, false).isValue() && !mayBeStringLiterals(text)))
      return true;
    return depth < 8 && (namesMacroOfNoConstant(text, std::string(), objects, functionMacroNames, varyingNames, depth + 1, functions) ||
                         (functions && callsMacroOfNoConstant(text, *functions, objects, functionMacroNames, varyingNames, depth + 1)));
  }

  // Whether a macro's text calls a function-like macro (functions: those the place that reads the text sees, by name) whose
  // text, the use's arguments put in, can be no constant (textCanBeNoConstant), as a function's call in it can be: such an
  // object-like macro is written out at its uses, where the preprocessor expands the call. A constant would evaluate the
  // call once, when the program starts: the object-like macro `#define NEXT_ID NEXT_ID_FROM(0)` with `#define
  // NEXT_ID_FROM(base) (next_id() + (base))` was until 2026-12-08 `const auto NEXT_ID = (next_id() + (0));`, one id for every
  // use (callsFunction takes a function-like macro's name for no function's), and libmv's logging.h `#define LG VLOG(1)`, a
  // glog message the stream of each use writes into, was a constant of one message. A name after `.` or `->` is a member's.
  bool callsMacroOfNoConstant(const std::string& body, const FunctionMacroLookup& functions, const std::map<std::string, std::string>& objects,
                              const std::set<std::string>* functionMacroNames, const std::set<std::string>* varyingNames, int depth)
  {
    std::string previous; // the last token before i outside literals and comments
    for (size_t i = 0; i < body.size();)
    {
      char c = body[i];
      if (size_t literal = quotedEnd(body, i); literal != std::string::npos)
      {
        i = literal;
        previous = "\"";
      }
      else if (body.compare(i, 2, "/*") == 0)
      {
        size_t e = body.find("*/", i + 2);
        i = e == std::string::npos ? body.size() : e + 2;
      }
      else if (body.compare(i, 2, "//") == 0)
        break;
      else if (isdigit((unsigned char)c))
      {
        while (i < body.size() && (isIdentChar(body[i]) || body[i] == '.' || body[i] == '\''))
          ++i; // (a number, `1.5f`, `0x1'0000`)
        previous = "0";
      }
      else if (isIdentChar(c))
      {
        size_t e = i;
        while (e < body.size() && isIdentChar(body[e]))
          ++e;
        std::string name = body.substr(i, e - i);
        size_t open = e;
        while (open < body.size() && (body[open] == ' ' || body[open] == '\t'))
          ++open;
        if (open < body.size() && body[open] == '(' && previous != "." && previous != "->")
          if (FunctionMacroText macro = functions(name); macro.params && macro.body)
          {
            size_t close = closingParenthesis(body, open);
            if (close < body.size() &&
                textCanBeNoConstant(functionMacroWithArguments(*macro.params, *macro.body, macroArgumentsOf(body.substr(open + 1, close - open - 1))),
                                    objects, functionMacroNames, varyingNames, depth, &functions))
              return true;
          }
        previous = std::move(name);
        i = e;
      }
      else if (c == ' ' || c == '\t')
        ++i;
      else
      {
        previous = c == '-' && i + 1 < body.size() && body[i + 1] == '>' ? "->" : std::string(1, c);
        i += previous.size();
      }
    }
    return false;
  }

  // Whether an object-like macro's body names another macro of objects (other than self) whose text can be no constant
  // (textCanBeNoConstant): Blender's UI_view2d.hh, `#define UI_TIME_SCRUB_MARGIN_Y (23 * UI_SCALE_FAC)`, DNA_theme_types.h's
  // UI_SCALE_FAC `((void)0, U.scale_factor)`, the preferences' scale, which the user changes while Blender runs. Such a
  // macro is written out at its uses too, as the preprocessor rescans it there: a constant would read the value once, when
  // the program starts (until 2026-12-08 `const auto UI_TIME_SCRUB_MARGIN_Y = (23 * ((void)0, U.scale_factor));`, read
  // before Blender read its preferences). A name after `.` or `->` is a member's, a literal's text none.
  bool namesMacroOfNoConstant(const std::string& body, const std::string& self, const std::map<std::string, std::string>& objects,
                              const std::set<std::string>* functionMacroNames, const std::set<std::string>* varyingNames, int depth = 0,
                              const FunctionMacroLookup* functions = nullptr)
  {
    if (objects.empty())
      return false;
    std::string previous; // the last token before i outside literals and comments
    for (size_t i = 0; i < body.size();)
    {
      char c = body[i];
      if (size_t literal = quotedEnd(body, i); literal != std::string::npos)
      {
        i = literal;
        previous = "\"";
      }
      else if (body.compare(i, 2, "/*") == 0)
      {
        size_t e = body.find("*/", i + 2);
        i = e == std::string::npos ? body.size() : e + 2;
      }
      else if (body.compare(i, 2, "//") == 0)
        break;
      else if (isdigit((unsigned char)c))
      {
        while (i < body.size() && (isIdentChar(body[i]) || body[i] == '.' || body[i] == '\''))
          ++i; // (a number, `1.5f`, `0x1'0000`)
        previous = "0";
      }
      else if (isIdentChar(c))
      {
        size_t e = i;
        while (e < body.size() && isIdentChar(body[e]))
          ++e;
        std::string name = body.substr(i, e - i);
        if (previous != "." && previous != "->" && name != self)
          if (auto o = objects.find(name);
              o != objects.end() && textCanBeNoConstant(o->second, objects, functionMacroNames, varyingNames, depth, functions))
            return true;
        previous = std::move(name);
        i = e;
      }
      else if (c == ' ' || c == '\t')
        ++i;
      else
      {
        previous = c == '-' && i + 1 < body.size() && body[i + 1] == '>' ? "->" : std::string(1, c);
        i += previous.size();
      }
    }
    return false;
  }

  // Whether name is a function that the compiler makes itself, its builtins and the processor's operations: it has no
  // address, so no constant holds it.
  bool isCompilersFunction(const std::string& name)
  {
    return name == "alloca" || name == "_alloca" || name.rfind("__builtin_", 0) == 0 || name.rfind("_mm", 0) == 0;
  }

  // Whether `#define name body` makes name another name for a function or variable, written out at
  // its uses as the preprocessor does: override_printf.h's `#define sprintf trio_sprintf`, which
  // Lua's C++ build is force-included with so that it formats as trio does (a constant of it would
  // be another sprintf beside the library's). A name in capitals keeps its constant, but for one of a
  // function of the compiler's own (Eigen's `#define EIGEN_ALLOCA alloca`, abseil's `#define
  // ABSL_INTERNAL_STRING_VIEW_MEMCMP __builtin_memcmp`: until 2026-12-23 constants, whose functions the link missed).
  bool isAliasMacro(const std::string& name, const std::string& body)
  {
    if (body.empty() || body == name || !(isalpha((unsigned char)body[0]) || body[0] == '_') ||
        (isAllCapsName(name) && !isCompilersFunction(body)))
      return false;
    for (char c : body)
      if (!(isalnum((unsigned char)c) || c == '_'))
        return false;
    return true;
  }

  // Where a pragma operator that only says what the compiler warns of ends, `_Pragma("GCC diagnostic push")` or
  // `_Pragma("clang diagnostic ignored \"-Wcast-align\"")` at `at` (after its `)`), or npos where text has none there.
  // The converter removes such an operator from a macro's text where it writes the macro out, as it removes a `#pragma`
  // line: kpp has warnings of its own (Blender's DNA_DEFINE_CXX_METHODS, whose DNA_DEPRECATED_IGNORE wraps a constructor
  // in GCC's diagnostic push and pop, and fast_float's FASTFLOAT_SIMD_DISABLE_WARNINGS; until 2026-12-07 written out,
  // which kpp does not parse: 1,100 parse errors in Blender, its DNA structs lost with them). Another pragma stays, and
  // kpp reports it: a `pack` changes a layout.
  size_t diagnosticPragmaEnd(const std::string& text, size_t at)
  {
    if (text.compare(at, 7, "_Pragma") != 0 || (at > 0 && isIdentChar(text[at - 1])) ||
        (at + 7 < text.size() && isIdentChar(text[at + 7])))
      return std::string::npos;
    size_t open = text.find_first_not_of(" \t\r\n", at + 7);
    if (open == std::string::npos || text[open] != '(')
      return std::string::npos;
    size_t quote = text.find_first_not_of(" \t\r\n", open + 1);
    if (quote == std::string::npos || text[quote] != '"')
      return std::string::npos;
    size_t end = quote + 1;
    while (end < text.size() && text[end] != '"')
      end += text[end] == '\\' ? 2 : 1;
    size_t close = end < text.size() ? text.find_first_not_of(" \t\r\n", end + 1) : std::string::npos;
    if (close == std::string::npos || text[close] != ')')
      return std::string::npos;
    std::istringstream words(text.substr(quote + 1, end - quote - 1));
    std::string compiler, kind;
    words >> compiler >> kind;
    return (compiler == "GCC" || compiler == "clang") && kind == "diagnostic" ? close + 1 : std::string::npos;
  }

  // text without its pragma operators of diagnostics (diagnosticPragmaEnd), and the spaces after each; string and
  // character literals as they are.
  std::string withoutDiagnosticPragmas(const std::string& text)
  {
    if (text.find("_Pragma") == std::string::npos)
      return text;
    std::string out;
    for (size_t i = 0; i < text.size();)
    {
      if (size_t end = commentEnd(text, i); end != std::string::npos)
      {
        out.append(text, i, end - i); // (a comment as written: no pragmas, no literals)
        i = end;
      }
      else if (size_t literal = quotedEnd(text, i); literal != std::string::npos)
      {
        out.append(text, i, literal - i);
        i = literal;
      }
      else if (size_t end = diagnosticPragmaEnd(text, i); end != std::string::npos)
      {
        i = std::min(text.find_first_not_of(" \t", end), text.size());
        if (i == text.size() || text[i] == '\n' || text[i] == '\r')
          while (!out.empty() && (out.back() == ' ' || out.back() == '\t'))
            out.pop_back(); // (and the spaces before one that ends a line)
      }
      else if (isIdentChar(text[i]))
      {
        size_t e = i;
        while (e < text.size() && isIdentChar(text[e]))
          ++e;
        out.append(text, i, e - i);
        i = e;
      }
      else
        out += text[i++];
    }
    return out;
  }

  // What a spliced macro (isSplicedMacroBody) is written out as: its body without comments and
  // without calling conventions, which kpp has none of (SSE.hpp's `#define VCALL __vectorcall` is
  // nothing), the spliced and string macros it names (in objects) written out in turn
  // (lobject.h's ClosureHeader begins with CommonHeader), and without its pragma operators of diagnostics
  // (diagnosticPragmaEnd). own: the names of the conversion's macros that are the file's own.
  std::string splicedMacroText(std::string body, const std::map<std::string, std::string>& objects,
                               const std::set<std::string>* own, int depth = 0)
  {
    body = commentsAsSpaces(withoutDiagnosticPragmas(body)); // (outside its literals: a `"/*"` is no comment)
    static const std::set<std::string> conventions = {"__vectorcall", "__cdecl", "__stdcall", "__fastcall", "__thiscall"};
    std::string out;
    for (size_t i = 0; i < body.size();)
    {
      if (size_t literal = quotedEnd(body, i); literal != std::string::npos)
      {
        out.append(body, i, literal - i);
        i = literal;
      }
      else if (isalpha((unsigned char)body[i]) || body[i] == '_')
      {
        size_t e = i;
        while (e < body.size() && (isalnum((unsigned char)body[e]) || body[e] == '_'))
          ++e;
        std::string word = body.substr(i, e - i);
        i = e;
        if (conventions.count(word))
          continue;
        if (word == "NULL")
        {
          out += "nullptr"; // lobject.h's NILCONSTANT, `{NULL}, LUA_TNIL`
          continue;
        }
        if (auto known = knownMacros.find(word); known != knownMacros.end() && !(own && own->count(word)))
        {
          out += known->second; // as at its uses in the source (NILCONSTANT's LUA_TNIL: 0, whose #define goes)
          continue;
        }
        auto o = objects.find(word);
        if (o != objects.end() && depth < 8 && (isSplicedMacroBody(o->second) || isStringLiterals(o->second) || readsMemberOrElement(o->second)))
          out += splicedMacroText(o->second, objects, own, depth + 1);
        else
          out += word;
      }
      else
        out += body[i] == '\t' ? ' ' : body[i], ++i;
    }
    size_t a = out.find_first_not_of(' '), b = out.find_last_not_of(' ');
    return a == std::string::npos ? std::string() : out.substr(a, b - a + 1);
  }

  // The text of an object-like macro whose own text is words alone, macros of objects among them, and is, with their texts
  // written out (splicedMacroText), text C++ splices in: a declaration's attributes, each a macro of its own. None for any
  // other text, and while one of the names is a macro whose text is not known yet (unresolved).
  std::optional<std::string> splicedNamesText(const std::string& body, const std::map<std::string, std::string>& objects,
                                              const std::function<bool(const std::string&)>& unresolved,
                                              const std::set<std::string>* own)
  {
    bool namesMacro = false;
    for (size_t i = 0; i < body.size();)
      if (body[i] == ' ' || body[i] == '\t' || body[i] == '\r' || body[i] == '\n' || body[i] == '\\')
        ++i;
      else if (isalpha((unsigned char)body[i]) || body[i] == '_')
      {
        size_t e = i;
        while (e < body.size() && isIdentChar(body[e]))
          ++e;
        std::string name = body.substr(i, e - i);
        if (unresolved(name))
          return std::nullopt;
        namesMacro = namesMacro || objects.count(name);
        i = e;
      }
      else
        return std::nullopt;
    if (!namesMacro)
      return std::nullopt;
    std::string text = splicedMacroText(body, objects, own);
    return isSplicedMacroBody(text) ? std::optional(std::move(text)) : std::nullopt;
  }


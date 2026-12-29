// OwnMacros.inl: the names of a program that the conversion writes by name, and that are the program's own.
// Part of convert.cpp.

// The conversion writes some macros by name, wherever a file has them (writtenByName): the game's (LOG_DEBUG, WHEN_ASSERT),
// Windows' (TEXT, RGB, CALLBACK), C's (NULL, M_PI), the compilers' and some libraries'. A program may have its own of such a
// name: a macro, `#define LOG_DEBUG(x) std::cerr << x` or `#define NEAR 0.1f`, or anything that it declares, a class RGB or an
// enumerator NEAR, where C++ then has no macro of the name. Those are converted as its other names are (FileConverter's
// ownMacro), in the file and in the files that C++ reads after it (addOwnNames):
// - A file's macro is the one the conversion knows where it has that one's text (isKnownMacro). So is one that C++ reads only
//   while the name is no macro, `#ifndef M_PI`, where the platform's or the compiler's headers have it (definedElsewhere).
// - What a file declares is none (findDeclaredNames).
// - Neither are one of Windows' macros of nothing and FORMAT_STRING, which the parse must not see, where the file has the name
//   in a place where the macro cannot be (Preprocessed::HiddenName).
// And a name that no header outside the program has here is the program's own in all of its files, where none of them defines
// the macro as the conversion knows it: a header may use what the files that include it define.
// Until 2026-12-29 each such name was the conversion's macro, but where own-macros.txt named it: `LOG_DEBUG(x)` of any program
// was `((void)0)`, without a word.

namespace
{
  // The macros written by name that are the game's, which no header outside a program defines.
  const std::set<std::string, std::less<>> macrosOfTheGame = {
    "FORMAT_ATTR", "TAG_FORMAT_ATTR", "NO_INLINE", "ALWAYS_INLINE", "EXTERNC", "BREAK_UNDER_DEBUGGER", "UNITTEST_EXTENSION",
    "DEV_TOOL_VARIABLE", "BEGIN_SUPPRESS_CONVERSIONS", "END_SUPPRESS_CONVERSIONS", "BEGIN_FORCE_OPTIMIZE", "END_FORCE_OPTIMIZE",
    "SUPPRESS_UBSAN", "PADDING_WARNING", "FORMAT_STRING", "WHEN_ASSERT", "FOR_DEVELOPER", "toCStr", "SAVING_TAG",
    "SAVING_STATISTICS", "LOG", "LOG_INFO", "LOG_NOTICE", "LOG_WARNING", "LOG_ERROR", "LOG_DATA", "LOG_GRAPHICS", "LOG_FUTURE",
    "LOG_VERBOSE", "LOG_DEBUG", "EXECUTE_FOR_LOG_DEBUG", "LOG_DEBUG_VALUE", "LOG_REQUEST_MINIDUMP_IN_CRASH_REPORT",
    "LOG_STACKTRACE", "FLUSH_LOG", "LOG_AND_ABORT", "LOG_AND_ABORT_NEVER_THROW", "LOG_ENUM_AND_ABORT", "SUPPRESS_NEXT",
    "ADD_VALUE", "SKIP_VALUE", "ADD_ENUM", "verify", "ENUM", "ENUM_IMPL", "ENUM_IMPL_NOSTRING", "BITFIELD", "MAKE_OPTIONAL"};
  // And those of Windows' headers and its C library, which no other platform has.
  const std::set<std::string, std::less<>> macrosOfWindows = {
    "NTAPI", "WINAPI", "APIENTRY", "CALLBACK", "STDMETHODCALLTYPE", "FAR", "NEAR", "VOID", "EXCEPTION_ACCESS_VIOLATION",
    "EXCEPTION_STACK_OVERFLOW", "EXCEPTION_ILLEGAL_INSTRUCTION", "E_NOT_VALID_STATE", "INIT_ONCE_STATIC_INIT", "REFIID",
    "LoadLibrary", "GetModuleHandle", "GetModuleHandleEx", "MapVirtualKey", "GetModuleFileName", "GetFileAttributes",
    "GetEnvironmentVariable", "WriteConsoleInput", "GetMonitorInfo", "EnumDisplayDevices", "EnumDisplaySettings", "_tcscat_s",
    "GetProcessMemoryInfo", "EnumProcessModules", "GetModuleInformation", "GetModuleFileNameEx", "GetPerformanceInfo",
    "GetFileVersionInfoSize", "GetFileVersionInfo", "VerQueryValue", "_CrtSetReportMode", "_CrtSetReportFile", "FAILED",
    "SUCCEEDED", "LOBYTE", "HIBYTE", "LOWORD", "HIWORD", "TEXT", "_T", "MAKEINTRESOURCE", "RGB", "MAKELANGID", "MAKEWORD",
    "MAKELCID", "DialogBox", "InterlockedIncrement", "InterlockedDecrement", "ZeroMemory", "_countof", "D3D11CalcSubresource"};
  // Whether a header outside the program may define the macro of this name in this conversion.
  bool definedElsewhere(const std::string& name)
  {
    return !macrosOfTheGame.count(name) && (convertPlatform == "windows" || !macrosOfWindows.count(name));
  }

  // A #define or #undef line of a file, in any of its #if branches: its name, the offset of its `#` and its line; whether C++
  // reads it only while the name is no macro (fallback: in an #if group taken only then, at any depth, `#ifndef X`; an #if or
  // #elif with `!defined(X)` anywhere in it, as trio's `#if defined(PREDEF_STANDARD_C99) && !defined(isascii)`; an #elif or
  // #else after one testing `defined(X)`), which may be said of more #defines than C++ has as such, never of fewer; whether
  // it reads it only while the name is a macro (whereDefined: the offset of the line of its #if group, `#ifdef X` or `#if
  // defined(X)`, or `#ifndef X` or `#if !defined(X)` where the line is in its #else); and a #define's parameters, none for an
  // object-like macro's, and text.
  struct MacroLine
  {
    std::string name;
    size_t at = 0, line = 0;
    bool undefines = false, fallback = false;
    size_t whereDefined = SIZE_MAX;
    std::optional<std::vector<std::string>> params;
    std::string body;
  };
}

// (HeaderMacros.inl)
std::pair<std::vector<std::string>, std::string> functionMacroDefinition(const std::string& paramText,
                                                                         const std::string& bodyText);

namespace
{
  // t's #define and #undef lines, not those in comments: a comment's `#define X` defines nothing.
  std::vector<MacroLine> macroLines(std::string_view t)
  {
    std::vector<MacroLine> found;
    size_t lines = 1, counted = 0; // (the line of offset `counted`)
    struct Group
    {
      std::set<std::string> undefinedHere, definedBefore;
      size_t at = 0;                      // (its first line)
      // (the name that its one test is of, `defined(X)` here, `!defined(X)` in its first branch)
      std::string definedHere, undefinedIn;
    };
    std::vector<Group> groups;
    // (the names expr tests by `defined X` or `defined(X)`: after a `!`, or not)
    auto tested = [](const std::string& expr, bool negated)
    {
      std::set<std::string> names;
      for (size_t at = expr.find("defined"); at != std::string::npos; at = expr.find("defined", at + 7))
      {
        if ((at > 0 && isIdentChar(expr[at - 1])) || (at + 7 < expr.size() && isIdentChar(expr[at + 7])))
          continue;
        size_t b = at;
        while (b > 0 && (expr[b - 1] == ' ' || expr[b - 1] == '\t' || expr[b - 1] == '('))
          --b;
        if ((b > 0 && expr[b - 1] == '!') != negated)
          continue;
        size_t n = at + 7;
        while (n < expr.size() && (expr[n] == ' ' || expr[n] == '\t' || expr[n] == '('))
          ++n;
        size_t e = n;
        while (e < expr.size() && isIdentChar(expr[e]))
          ++e;
        if (e > n)
          names.insert(expr.substr(n, e - n));
      }
      return names;
    };
    // (the name of an expr that is one such test and nothing else, or nothing)
    auto testedAlone = [&](const std::string& expr, bool negated)
    {
      const std::set<std::string> names = tested(expr, negated);
      if (names.size() != 1)
        return std::string();
      std::string rest;
      for (char c : expr)
        if (c != ' ' && c != '\t' && c != '(' && c != ')' && c != '\r')
          rest += c;
      return rest == (negated ? "!defined" : "defined") + *names.begin() ? *names.begin() : std::string();
    };
    // (the first word of the rest of a directive, and where it ends)
    auto firstWord = [](const std::string& rest, size_t* end = nullptr)
    {
      size_t n = rest.find_first_not_of(" \t");
      if (n == std::string::npos)
        return std::string();
      size_t e = n;
      while (e < rest.size() && isIdentChar(rest[e]))
        ++e;
      if (end)
        *end = e;
      return rest.substr(n, e - n);
    };
    bool inComment = false;
    for (size_t pos = 0; pos < t.size();)
    {
      // a logical line, as preprocessText reads it
      size_t start = pos, end = logicalLineEnd(t, pos, inComment);
      pos = end + 1;
      bool commentAtStart = inComment;
      inComment = blockCommentOpenAfter(t.substr(start, end - start), inComment);
      size_t p = start == 0 ? byteOrderMarkLength(t) : start;
      while (p < end && (t[p] == ' ' || t[p] == '\t'))
        ++p;
      if (commentAtStart || p >= end || t[p] != '#')
        continue;
      size_t hashAt = p++;
      while (p < end && (t[p] == ' ' || t[p] == '\t'))
        ++p;
      size_t ws = p;
      while (p < end && isalpha((unsigned char)t[p]))
        ++p;
      std::string word(t.substr(ws, p - ws));
      std::string rest = continuationsAsSpaces(directiveWithoutComments(std::string(t.substr(p, end - p))));
      if (word == "ifndef")
        groups.push_back({{firstWord(rest)}, {}, start, {}, firstWord(rest)});
      else if (word == "ifdef")
        groups.push_back({{}, {firstWord(rest)}, start, firstWord(rest), {}});
      else if (word == "if")
        groups.push_back({tested(rest, true), tested(rest, false), start, testedAlone(rest, false), testedAlone(rest, true)});
      else if (word == "elif" && !groups.empty())
      {
        Group& g = groups.back();
        g.undefinedHere = tested(rest, true);
        g.undefinedHere.insert(g.definedBefore.begin(), g.definedBefore.end());
        for (const std::string& name : tested(rest, false))
          g.definedBefore.insert(name);
        g.definedHere.clear();
        g.undefinedIn.clear();
      }
      else if (word == "else" && !groups.empty())
      {
        Group& g = groups.back();
        g.undefinedHere = g.definedBefore;
        g.definedHere = std::move(g.undefinedIn);
      }
      else if (word == "endif" && !groups.empty())
        groups.pop_back();
      else if (word == "define" || word == "undef")
      {
        size_t nameEnd = 0;
        MacroLine macro;
        macro.name = firstWord(rest, &nameEnd);
        if (macro.name.empty())
          continue;
        for (const Group& g : groups)
          macro.fallback = macro.fallback || g.undefinedHere.count(macro.name) != 0;
        if (!groups.empty() && groups.back().definedHere == macro.name)
          macro.whereDefined = groups.back().at;
        lines += std::count(t.begin() + counted, t.begin() + hashAt, '\n');
        counted = hashAt;
        macro.at = hashAt;
        macro.line = lines;
        macro.undefines = word == "undef";
        size_t close = nameEnd < rest.size() && rest[nameEnd] == '(' ? rest.find(')', nameEnd) : std::string::npos;
        if (close != std::string::npos)
        {
          auto [params, body] = functionMacroDefinition(rest.substr(nameEnd + 1, close - nameEnd - 1), rest.substr(close + 1));
          macro.params = std::move(params);
          macro.body = std::move(body);
        }
        else if (size_t from = rest.find_first_not_of(" \t\r", nameEnd); from != std::string::npos)
          macro.body = rest.substr(from, rest.find_last_not_of(" \t\r") + 1 - from);
        found.push_back(std::move(macro));
      }
    }
    return found;
  }

  // Calls f(name, text, undefines) for each `#define NAME` or `#undef NAME` of t, read quickly: in every #if branch and in
  // comments too, the text what follows the name to the end of the line.
  template <typename F>
  void forEachMacroLine(std::string_view t, F&& f)
  {
    for (size_t at = t.find('#'); at != std::string_view::npos; at = t.find('#', at + 1))
    {
      const size_t word = t.find_first_not_of(" \t", at + 1);
      if (word == std::string_view::npos)
        return;
      const bool undefines = t.compare(word, 5, "undef") == 0;
      if (!undefines && t.compare(word, 6, "define") != 0)
        continue;
      const size_t from = word + (undefines ? 5 : 6), n = t.find_first_not_of(" \t", from);
      size_t e = n;
      while (e < t.size() && isIdentChar(t[e]))
        ++e;
      if (n == std::string_view::npos || n == from || e == n)
        continue;
      f(t.substr(n, e - n), t.substr(e, std::min(t.find('\n', e), t.size()) - e), undefines);
    }
  }

  // Whether a line of t defines or undefines a macro that the conversion writes by name.
  bool hasMacroWrittenByName(std::string_view t)
  {
    for (size_t at = t.find('#'); at != std::string_view::npos; at = t.find('#', at + 1))
    {
      size_t word = t.find_first_not_of(" \t", at + 1);
      if (word == std::string_view::npos)
        return false;
      size_t n = t.compare(word, 6, "define") == 0 ? word + 6
                 : t.compare(word, 5, "undef") == 0 ? word + 5
                                                    : std::string_view::npos;
      n = n == std::string_view::npos ? n : t.find_first_not_of(" \t", n);
      size_t e = n;
      while (e < t.size() && isIdentChar(t[e]))
        ++e;
      if (e < t.size() && e > n && writtenByName(std::string(t.substr(n, e - n))))
        return true;
    }
    return false;
  }

  // A number as its value: `3.14159265358979323846` and `3.141592653589793L` are one double, `0xC0000005L` and `3221225477` one
  // integer; a float's (`0.5f`) is another.
  std::string numberValueText(std::string number)
  {
    std::erase(number, '\'');
    for (char& c : number)
      c = char(tolower((unsigned char)c));
    const bool hex = number.compare(0, 2, "0x") == 0;
    char* end = nullptr;
    if (number.find_first_of(hex ? ".p" : ".e") != std::string::npos)
    {
      const double value = strtod(number.c_str(), &end);
      char text[64];
      snprintf(text, sizeof text, "%.17g", value);
      return text + std::string(end[0] == 'l' && end[1] == 0 ? "" : end);
    }
    const unsigned long long value = strtoull(number.c_str(), &end, 0);
    return strspn(end, "ul") == strlen(end) ? std::to_string(value) : number;
  }

  // Where the number that starts at i ends, npos where none starts there.
  size_t numberEnd(const std::string& text, size_t i)
  {
    auto digitAt = [&](size_t at) { return at < text.size() && isdigit((unsigned char)text[at]); };
    if (!digitAt(i) && !(text[i] == '.' && digitAt(i + 1)))
      return std::string::npos;
    size_t e = i + 1;
    while (e < text.size() && (isIdentChar(text[e]) || text[e] == '.' || (text[e] == '\'' && isDigitSeparator(text, e)) ||
                               ((text[e] == '+' || text[e] == '-') && strchr("eEpP", text[e - 1]))))
      ++e;
    return e;
  }

  // What tells a macro's text from another's: its tokens, without comments, parentheses and `;`, without the words that say
  // nothing of what its use is (attributes, calling conventions, pragmas, `inline`, `constexpr`), its numbers by their values.
  // `((void)0)` is a text of nothing.
  std::vector<std::string> macroMeaning(const std::string& text)
  {
    static const std::set<std::string, std::less<>> sayingNothing = {
      "inline",          "__inline",               "__inline__", "__forceinline", "constexpr", "__extension__",
      "__format_string", "_Printf_format_string_", "__cdecl",    "_cdecl",        "__stdcall", "_stdcall",
      "__fastcall",      "_fastcall",              "__vectorcall", "__thiscall"};
    static const std::set<std::string, std::less<>> withArguments = {"__attribute__", "__attribute", "__declspec",
                                                                     "_declspec",     "__pragma",    "_Pragma"};
    std::vector<std::string> tokens;
    for (size_t i = 0; i < text.size();)
    {
      const char c = text[i];
      if (size_t comment = commentEnd(text, i); comment != std::string::npos)
        i = comment;
      else if (size_t literal = quotedEnd(text, i); literal != std::string::npos)
      {
        tokens.push_back(text.substr(i, literal - i));
        i = literal;
      }
      else if (size_t number = numberEnd(text, i); number != std::string::npos)
      {
        tokens.push_back(numberValueText(text.substr(i, number - i)));
        i = number;
      }
      else if (isIdentChar(c))
      {
        size_t e = i;
        while (e < text.size() && isIdentChar(text[e]))
          ++e;
        std::string word = text.substr(i, e - i);
        i = e;
        if (withArguments.count(word))
        {
          size_t open = text.find_first_not_of(" \t", e);
          size_t close = open != std::string::npos && text[open] == '(' ? closingParenthesis(text, open) : std::string::npos;
          if (close != std::string::npos)
          {
            // (MSVC's spelling of thread_local)
            if (std::string inside = text.substr(open + 1, close - open - 1); inside.find("thread") != std::string::npos)
              tokens.push_back("thread_local");
            i = close + 1;
          }
        }
        else if (!sayingNothing.count(word))
          tokens.push_back(word == "int" ? "i32" : std::move(word)); // (the conversion's texts are written as kpp's)
      }
      else if (size_t attributes = text.compare(i, 2, "[[") == 0 ? text.find("]]", i + 2) : std::string::npos;
               attributes != std::string::npos)
        i = attributes + 2;
      else
      {
        ++i;
        if (!isspace((unsigned char)c) && c != '\\' && c != '(' && c != ')' && c != ';')
          tokens.push_back(std::string(1, c));
      }
    }
    if (tokens.size() == 2 && tokens[0] == "void" && tokens[1] == "0")
      tokens.clear();
    return tokens;
  }

  // Which other names are the program's own where a macro is defined.
  using OwnHere = std::function<bool(const std::string&)>;

  // The text with the uses of the macros that the conversion writes by name in it written out as it writes them, but of the
  // macro `name` itself, whose text it is, and of the program's own: LOG_INFO's `LOG(LogLevel::Info, $1)`.
  std::string knownMacrosWrittenOut(const std::string& text, const std::string& name, const OwnHere& ownHere, int depth = 0)
  {
    std::string out;
    for (size_t i = 0; i < text.size();)
    {
      size_t e = commentEnd(text, i);
      e = e == std::string::npos ? quotedEnd(text, i) : e;
      if (e != std::string::npos || !isIdentChar(text[i]))
      {
        e = e == std::string::npos ? i + 1 : e;
        out.append(text, i, e - i);
        i = e;
        continue;
      }
      for (e = i; e < text.size() && isIdentChar(text[e]);)
        ++e;
      std::string word = text.substr(i, e - i);
      const bool known =
        word != name && depth < 8 && writtenByName(word) && !macrosWrittenAsClasses.count(word) && !ownHere(word);
      if (auto object = known ? knownMacros.find(word) : knownMacros.end(); object != knownMacros.end())
      {
        out += " " + object->second + " ";
        i = e;
        continue;
      }
      const std::string* arguments = known ? argumentMacroFor(word) : nullptr;
      const std::string* whole = known && !arguments ? knownFunctionMacroFor(word) : nullptr;
      size_t open = arguments || whole ? text.find_first_not_of(" \t", e) : std::string::npos;
      size_t close = open != std::string::npos && text[open] == '(' ? closingParenthesis(text, open) : std::string::npos;
      if (close == std::string::npos)
      {
        out += word;
        i = e;
        continue;
      }
      std::string given = knownMacrosWrittenOut(text.substr(open + 1, close - open - 1), name, ownHere, depth + 1);
      std::vector<std::string> args = arguments ? macroArgumentsOf(given) : std::vector<std::string>{given};
      const std::string& macro = arguments ? *arguments : functionMacroText(word, whole);
      for (size_t k = 0; k < macro.size(); ++k)
        if (size_t n = k + 1 < macro.size() && isdigit((unsigned char)macro[k + 1]) ? size_t(macro[k + 1] - '1') : SIZE_MAX;
            (macro[k] == '$' || macro[k] == '#') && n < args.size())
        {
          out += macro[k] == '$' ? args[n] : stringize(args[n]);
          ++k;
        }
        else
          out += macro[k];
      i = close + 1;
    }
    return out;
  }

  // Whether a macro of the program has one of these texts, written as the conversion's own, `$1` its first argument, with its
  // parameters and the other macros in it written as the conversion has them.
  bool hasMacroText(const MacroLine& macro, std::vector<std::string> texts, const OwnHere& ownHere)
  {
    const std::string* arguments = argumentMacroFor(macro.name);
    const std::string* whole = arguments ? nullptr : knownFunctionMacroFor(macro.name);
    // (where one of the two is a macro without parameters, what a use has in its parentheses follows its text)
    const size_t count = macro.params ? macro.params->size() : arguments ? arityOf(*arguments) : 1;
    std::vector<std::string> args;
    std::string list;
    for (size_t k = 1; k <= count; ++k)
    {
      args.push_back("$" + std::to_string(k));
      list += (k > 1 ? ", " : "") + args.back();
    }
    std::string text = macro.params ? functionMacroWithArguments(*macro.params, macro.body, args) : macro.body;
    if (!macro.params && (arguments || whole))
      text += "(" + list + ")";
    const std::vector<std::string> tokens = macroMeaning(knownMacrosWrittenOut(text, macro.name, ownHere));
    for (std::string& expected : texts)
    {
      if (whole)
        for (size_t at = expected.find("$1"); at != std::string::npos; at = expected.find("$1", at + list.size()))
          expected.replace(at, 2, list);
      else if (arguments)
      {
        for (size_t k = 0; k + 1 < expected.size(); ++k)
          if (expected[k] == '#' && isdigit((unsigned char)expected[k + 1]))
          {
            expected.replace(k, 2, "\"$" + expected.substr(k + 1, 1) + "\"");
            k += 3;
          }
      }
      else if (macro.params && !expected.empty())
        expected += "(" + list + ")";
      if (macroMeaning(expected) == tokens)
        return true;
    }
    return false;
  }

  // Whether a macro of the program is the one that the conversion writes by its name: one of its text, or, of the game's, one
  // that names the class whose function the conversion's text calls (`Logging::`), where that text is another on purpose.
  // `lines`: its file's, in every #if branch.
  bool isKnownMacro(const MacroLine& macro, const std::vector<MacroLine>& lines, const OwnHere& ownHere)
  {
    const std::string& name = macro.name;
    if (macrosWrittenAsClasses.count(name))
    {
      // (what their expansions make: the class around `enum class Enum`, the class of bits' base, the specialized template)
      return collapsedSpaces(macro.body).find(name == "ENUM"            ? "ENUM_IMPL"
                                              : name == "BITFIELD"      ? "BitFieldBase"
                                              : name == "MAKE_OPTIONAL" ? "OptionalEmptyValue"
                                                                        : "enum class Enum") != std::string::npos;
    }
    auto beside = [&](const auto& is) // (one of another branch)
    {
      return std::any_of(lines.begin(), lines.end(),
                         [&](const MacroLine& m) { return !m.undefines && m.name == name && m.at != macro.at && is(m); });
    };
    // verify's argument is asserted in a debug build and only evaluated in a release one, each a branch of the game's.
    if (name == "verify")
    {
      auto asserts = [&](const MacroLine& m) { return hasMacroText(m, {"assert($1)"}, ownHere); };
      auto evaluates = [&](const MacroLine& m) { return hasMacroText(m, {"$1", "(void)($1)"}, ownHere); };
      return asserts(macro) ? beside(evaluates) : evaluates(macro) && beside(asserts);
    }
    const std::string* arguments = argumentMacroFor(name);
    const std::string* whole = arguments ? nullptr : knownFunctionMacroFor(name);
    const std::string& known = arguments ? *arguments : whole ? functionMacroText(name, whole) : knownMacros.find(name)->second;
    std::vector<std::string> texts = {known};
    // (and the other texts of the same macro, each C library's of errno)
    static const std::map<std::string, std::vector<std::string>, std::less<>> alsoWritten = {
      {"NULL", {"0", "((void*)0)", "__null", "0L"}},
      {"errno", {"(*_errno())", "(*__errno_location())", "(*__error())"}},
      {"alloca", {"_alloca"}},
      {"REFIID", {"const IID&"}},
      {"FAR", {"far", "_far", "__far"}},
      {"NEAR", {"near", "_near", "__near"}},
      {"BREAK_UNDER_DEBUGGER", {"(IsDebuggerPresent() && (DebugBreak(), true))"}}};
    if (auto also = alsoWritten.find(name); also != alsoWritten.end())
      texts.insert(texts.end(), also->second.begin(), also->second.end());
    if (hasMacroText(macro, texts, ownHere))
      return true;
    // (one that is nothing in a build and the conversion's in another, the game's FOR_DEVELOPER)
    if (macroMeaning(macro.body).empty())
      return beside([&](const MacroLine& m) { return hasMacroText(m, texts, ownHere); });
    if (!macrosOfTheGame.count(name))
      return false;
    const std::vector<std::string> words = macroMeaning(known);
    const std::vector<std::string> body = macroMeaning(knownMacrosWrittenOut(macro.body, name, ownHere));
    for (size_t k = 0; k + 2 < words.size(); ++k)
      if (words[k + 1] == ":" && words[k + 2] == ":" && isIdentChar(words[k][0]) && words[k] != "std" && words[k] != "config")
        return std::search(body.begin(), body.end(), words.begin() + k, words.begin() + k + 3) != body.end();
    return false;
  }
}

// The files that read one of these files, themselves among them: those whose #include lines lead to it.
std::vector<size_t> SourceConfiguration::Impl::readersOf(const std::vector<size_t>& files) const
{
  std::vector<std::vector<size_t>> includedFrom(includeLines.size());
  for (size_t k = 0; k < includeLines.size(); ++k)
    for (const auto& [at, header] : includeLines[k])
      includedFrom[header].push_back(k);
  std::vector<char> seen(includeLines.size(), 0);
  std::vector<size_t> found;
  auto add = [&](size_t i)
  {
    if (!seen[i])
      found.push_back(i);
    seen[i] = 1;
  };
  for (size_t i : files)
    add(i);
  for (size_t k = 0; k < found.size(); ++k)
    for (size_t reader : includedFrom[found[k]])
      add(reader);
  return found;
}

namespace
{
  // Whether the name at an offset of t is the one that a #define or #undef line has.
  bool namedByDirective(std::string_view t, size_t at)
  {
    auto before = [&](size_t end, const auto& is)
    {
      while (end > 0 && is(t[end - 1]))
        --end;
      return end;
    };
    auto isSpace = [](char c) { return c == ' ' || c == '\t'; };
    const size_t end = before(at, isSpace), start = before(end, isIdentChar), hash = before(start, isSpace);
    const std::string_view word = t.substr(start, end - start);
    return (word == "define" || word == "undef") && hash > 0 && t[hash - 1] == '#';
  }
}

// Adds to each file's own names (ownMacros) those among `names`, or among the macros where there are none, that are the
// program's own somewhere in it (NameAt), as C++ reads the files in any translation unit: from where such a name stands on, in
// the file and in those read after it, until the macro that the conversion knows is defined. A header may use what the file
// that includes it has before its #include line, and it is one text in the program: one unit where the name is the program's
// own is enough. After an #undef line a use of the name is the program's own, but where a header outside the program that is
// read later may have the macro (definedElsewhere). And where no such header has it, nor one of the program's files as the
// conversion knows it, a name is the program's own in every file.
void SourceConfiguration::Impl::addOwnNames(const NamesAt& names)
{
  using Is = NameAt::Is;
  std::map<std::string, size_t, std::less<>> number;
  std::set<std::string> everywhere;
  for (const auto& [i, at] : names.empty() ? macroNames : names)
    for (const NameAt& name : at)
      if ((name.is == Is::Own || name.is == Is::Declared) && !definedElsewhere(name.name) && !knownMacrosDefined.count(name.name))
        everywhere.insert(name.name);
      else if (name.is != Is::Known)
        number.emplace(name.name, number.size());
  for (std::set<std::string>& own : ownMacros)
    own.insert(everywhere.begin(), everywhere.end());
  if (number.empty())
    return;
  NamesAt read;
  for (const NamesAt* places : std::initializer_list<const NamesAt*>{&macroNames, &names})
    for (const auto& [i, at] : *places)
      for (const NameAt& name : at)
        if (number.count(name.name))
          read[i].push_back(name);
  std::vector<size_t> files;
  for (auto& [i, at] : read)
  {
    std::stable_sort(at.begin(), at.end(), [](const NameAt& a, const NameAt& b) { return a.at < b.at; });
    files.push_back(i);
  }
  // Each translation unit that comes to one of these files read as C++ reads it, 64 names at a time, a bit each: what they are
  // where it is, none of the three before a line of the program says it, and each file with those that are its own.
  struct State
  {
    uint64_t own = 0, known = 0, undefined = 0;
    bool operator==(const State&) const = default;
  };
  struct Reading
  {
    size_t unit = SIZE_MAX; // the last unit that read the file, and the names there
    State before, after;
    bool open = false;
  };
  const std::vector<char> units = translationUnits();
  const std::vector<size_t> readers = readersOf(files);
  for (size_t first = 0; first < number.size(); first += 64)
  {
    std::vector<uint64_t> own(results.size(), 0);
    std::vector<Reading> readings(results.size());
    State now;
    size_t unit = 0;
    std::map<std::string, uint64_t, std::less<>> asked; // (those whose uses after an #undef line are the program's own)
    uint64_t elsewhere = 0, ofUses = 0;
    for (const auto& [name, n] : number)
      if (n >= first && n < first + 64)
      {
        const uint64_t bit = uint64_t(1) << (n - first);
        elsewhere |= definedElsewhere(name) ? bit : 0;
        if (!definedElsewhere(name) || windowsMacrosOfNothing.count(name))
        {
          asked.emplace(name, bit);
          ofUses |= bit;
        }
      }
    // (where a file has them, read once it is asked)
    std::vector<std::optional<std::map<uint32_t, uint64_t>>> uses(results.size());
    auto usedIn = [&](size_t i, uint32_t from, uint32_t to)
    {
      if (!uses[i])
      {
        uses[i].emplace();
        const std::string& t = results[i]->configured;
        auto has = [&](const auto& name) { return FileConverter::containsWord(t, name.first); };
        for (size_t at = std::any_of(asked.begin(), asked.end(), has) ? 0 : t.size(), e; at < t.size(); at = e)
          if ((e = commentEnd(t, at)) == std::string::npos && (e = quotedEnd(t, at)) == std::string::npos)
          {
            for (e = at; e < t.size() && isIdentChar(t[e]);)
              ++e;
            auto name = asked.find(std::string_view(t).substr(at, e - at));
            if (name != asked.end() && !namedByDirective(t, at))
              uses[i]->emplace(uint32_t(at), name->second);
            e += e == at;
          }
      }
      uint64_t used = 0;
      for (auto use = uses[i]->lower_bound(from); use != uses[i]->end() && use->first < to; ++use)
        used |= use->second;
      return used;
    };
    std::function<void(size_t)> readFile = [&](size_t i)
    {
      Reading& reading = readings[i];
      if (!results[i] || (reading.unit == unit && reading.open))
        return;
      if (reading.unit == unit)
      {
        // (read before in this unit: skipped by its guard, or read again, with no other names than it was)
        if (results[i]->pragmaOnce || !results[i]->guard.empty())
          return;
        if (reading.before == now)
        {
          now = reading.after;
          return;
        }
      }
      reading = {unit, now, now, true};
      auto at = read.find(i);
      size_t next = 0;
      uint32_t from = 0;
      // (the file's text up to an offset, with the names as they are there)
      auto textTo = [&](uint32_t to)
      {
        own[i] |= now.own;
        if (now.undefined & ofUses & ~own[i] && from < to)
          own[i] |= now.undefined & usedIn(i, from, to);
        from = to;
      };
      auto readTo = [&](uint32_t end)
      {
        for (; at != read.end() && next < at->second.size() && at->second[next].at < end; ++next)
        {
          const NameAt& name = at->second[next];
          const size_t n = number.find(name.name)->second;
          if (n < first || n >= first + 64)
            continue;
          textTo(name.at);
          const uint64_t bit = uint64_t(1) << (n - first);
          // (a fallback is not read where the name is a macro, and what may stand beside the macro says nothing there)
          if (name.is == Is::Declared ? !(now.undefined & bit) && ((now.known | elsewhere) & bit)
                                      : name.fallback && ((name.is == Is::Own ? now.known : now.own) & bit))
            continue;
          now.own &= ~bit;
          now.known &= ~bit;
          now.undefined &= ~bit;
          (name.is == Is::Known ? now.known : name.is == Is::Undefined ? now.undefined : now.own) |= bit;
        }
        textTo(end);
      };
      for (const auto& [line, header] : includeLines[i])
      {
        readTo(line);
        readFile(header);
      }
      readTo(UINT32_MAX);
      reading.after = now;
      reading.open = false;
    };
    // (a file of no unit, in an include cycle that no other file reaches, by itself)
    for (bool ofUnits : {true, false})
      for (size_t i : readers)
        if (ofUnits ? units[i] != 0 : readings[i].unit == SIZE_MAX)
        {
          unit = i;
          now = {};
          readFile(i);
        }
    for (const auto& [name, n] : number)
      if (n >= first && n < first + 64)
        for (size_t i = 0; i < own.size(); ++i)
          if (own[i] >> (n - first) & 1)
            ownMacros[i].insert(name);
  }
}

// Where file i's lines of macroNames are, once its text has macros written out (writeOutMacrosNotRead).
void SourceConfiguration::Impl::placeMacroNames(size_t i)
{
  auto at = macroNames.find(i);
  if (at == macroNames.end())
    return;
  const std::string& code = results[i]->configured;
  size_t k = 0;
  for (const MacroLine& macro : macroLines(texts[i]))
    if (k < at->second.size() && at->second[k].name == macro.name && macro.at < code.size() && code[macro.at] == '#')
      at->second[k++].at = uint32_t(macro.at);
}

// By file, the macros of its own that have the names of those the conversion writes by name (ownMacros), from the #define and
// #undef lines that C++ reads.
void SourceConfiguration::Impl::findOwnMacros()
{
  struct Definition
  {
    size_t file = 0, line = 0, at = 0; // (its line: fileLines[file][line], macroNames[file][at])
    bool own = false;
  };
  std::map<std::string, std::vector<Definition>> definitions;
  std::map<size_t, std::vector<MacroLine>> fileLines;
  macroNames.clear();
  for (size_t i = 0; i < results.size(); ++i)
  {
    if (!results[i] || !hasMacroWrittenByName(results[i]->configured))
      continue;
    const std::string& code = results[i]->configured;
    std::vector<MacroLine>& lines = fileLines[i];
    lines = macroLines(texts[i]);
    for (size_t k = 0; k < lines.size(); ++k)
      if (const MacroLine& macro = lines[k]; writtenByName(macro.name) && macro.at < code.size() && code[macro.at] == '#')
      {
        std::vector<NameAt>& names = macroNames[i];
        if (!macro.undefines)
          definitions[macro.name].push_back({i, k, names.size(), false});
        const NameAt::Is is = macro.undefines ? NameAt::Is::Undefined : NameAt::Is::Known;
        names.push_back({uint32_t(macro.at), macro.name, is, macro.fallback});
      }
  }
  // (again until no text of a macro names another that has become the program's own)
  for (bool changed = true; changed;)
  {
    knownMacrosDefined.clear();
    for (const auto& [name, all] : definitions)
      for (const Definition& d : all)
      {
        if (!d.own)
          knownMacrosDefined.insert(name);
        macroNames[d.file][d.at].is = d.own ? NameAt::Is::Own : NameAt::Is::Known;
      }
    ownMacros.assign(results.size(), {});
    addOwnNames({});
    changed = false;
    for (auto& [name, all] : definitions)
      for (Definition& d : all)
      {
        const std::vector<MacroLine>& lines = fileLines[d.file];
        const MacroLine& macro = lines[d.line];
        if (d.own || (macro.fallback && definedElsewhere(name)))
          continue;
        d.own = !isKnownMacro(macro, lines, [&](const std::string& other) { return ownMacros[d.file].count(other) != 0; });
        changed = changed || d.own;
      }
  }
}

// The names among those that the parse must not see which a file has where the macro cannot be (Preprocessed::HiddenName)
// are its own; the others are hidden from the parse (hideNames).
void SourceConfiguration::Impl::findOwnNames()
{
  NamesAt names;
  for (size_t i = 0; i < results.size(); ++i)
    if (results[i])
      for (const Preprocessed::HiddenName& hidden : results[i]->hiddenNames)
        if (!hidden.macro)
          names[i].push_back({hidden.from, hidden.name, NameAt::Is::Own});
  if (!names.empty())
    addOwnNames(names);
  hidesNames = true;
  for (size_t i = 0; i < results.size(); ++i)
    if (results[i])
      hideNames(i);
}

// The names that the program's files declare: a function, a class, a variable or a member, an enumerator, an alias, a
// namespace, a parameter. Where C++ reads such a declaration it has no macro without parameters of the name, and none with
// parameters where the name is a function's or a class's with a constructor. Anything else may stand beside one of these,
// an enumerator FAILED beside windows.h's FAILED(hr): the program's own only where the name is no macro (NameAt's Declared).
void SourceConfiguration::Impl::findDeclaredNames(const std::vector<ConvertInput>& inputs, SymbolTable& symbols)
{
  std::unordered_map<uint32_t, std::string> names; // (by symbol)
  auto addNames = [&](const auto& table)
  {
    for (const auto& [name, text] : table)
      if (writtenByName(name))
        names.emplace(symbols.intern(name), name);
  };
  addNames(knownMacros);
  addNames(knownFunctionMacros);
  addNames(argumentMacros);
  addNames(posixArgumentMacros);
  addNames(macArgumentMacros);
  for (const std::string& name : macrosWrittenAsClasses)
    names.emplace(symbols.intern(name), name);
  std::vector<char> known(symbols.size(), 0);
  for (const auto& [symbol, name] : names)
    known[symbol] = 1;
  NamesAt declared;
  for (const ConvertInput& in : inputs)
  {
    const size_t i = indexOf(in.path);
    auto isName = [&](const Token& t) { return t.getKind() == TokenKind::Identifier && known[t.id]; };
    if (i == SIZE_MAX || !in.parsed || in.parsed->isImported || !in.tokens ||
        std::none_of(in.tokens->begin(), in.tokens->end(), isName))
      continue;
    auto declares = [&](uint32_t symbol, Node* n, bool called)
    {
      if (symbol >= known.size() || !known[symbol])
        return;
      const std::string& name = names.at(symbol);
      auto object = knownMacros.find(name);
      const bool beside = object == knownMacros.end() && !called;
      // (one that is another function's name, LoadLibrary, is that one's wherever it stands)
      if (object != knownMacros.end() && definedElsewhere(name) && isPlainName(object->second) &&
          lookupKeyword(object->second) == UINT32_MAX)
        return;
      declared[i].push_back({n->token < in.tokens->size() ? (*in.tokens)[n->token].offset : 0, name,
                             beside ? NameAt::Is::Declared : NameAt::Is::Own});
    };
    auto last = [](const QualifiedName& name)
    { return name.empty() || name.last().special != 0 ? UINT32_MAX : name.last().symbol; };
    forEachNode(in.parsed->decls, [&](Node* n)
    {
      switch (n->kind)
      {
        case NodeKind::FunctionDecl:
        {
          // (without a return type, its class's constructor: any other in a class, `FOO(x);`, is a macro's use; glibc's and
          // Windows' headers declare the function alloca)
          auto* f = static_cast<FunctionDecl*>(n);
          const uint32_t name = last(f->name);
          auto* c = f->parent && f->parent->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(f->parent) : nullptr;
          if (f->returnType ? f->body || symbols.name(name) != "alloca" : c && last(c->name) == name)
            declares(name, n, true);
          break;
        }
        case NodeKind::VariableDecl:
        {
          // (`extern int errno;` declares C's)
          auto* v = static_cast<VariableDecl*>(n);
          if (uint32_t name = last(v->name); name != UINT32_MAX && !((v->flags & DF_Extern) && symbols.name(name) == "errno"))
            declares(name, n, false);
          for (Expr* binding : v->structuredBindings)
            if (binding && binding->kind == NodeKind::NameExpr)
              declares(last(static_cast<NameExpr*>(binding)->name), n, false);
          break;
        }
        case NodeKind::ParamDecl: declares(static_cast<ParamDecl*>(n)->name, n, false); break;
        case NodeKind::TemplateParamDecl: declares(static_cast<TemplateParamDecl*>(n)->name, n, false); break;
        case NodeKind::EnumeratorDecl: declares(static_cast<EnumeratorDecl*>(n)->name, n, false); break;
        case NodeKind::UsingAliasDecl: declares(static_cast<UsingAliasDecl*>(n)->name, n, false); break;
        case NodeKind::ClassDecl: declares(last(static_cast<ClassDecl*>(n)->name), n, false); break;
        case NodeKind::EnumDecl: declares(last(static_cast<EnumDecl*>(n)->name), n, false); break;
        case NodeKind::NamespaceDecl:
          declares(static_cast<NamespaceDecl*>(n)->name, n, false);
          for (const NamePart& part : static_cast<NamespaceDecl*>(n)->nested.parts)
            declares(part.symbol, n, false);
          break;
        default: break;
      }
    });
  }
  if (!declared.empty())
    addOwnNames(declared);
}

// Takes the names that are not the file's own (Preprocessed::hiddenNames) out of its text, for the parse.
void SourceConfiguration::Impl::hideNames(size_t i)
{
  std::string& t = results[i]->configured;
  for (const Preprocessed::HiddenName& hidden : results[i]->hiddenNames)
  {
    if (ownMacros[i].count(hidden.name))
      continue;
    auto blankPart = [&](uint32_t from, uint32_t to)
    {
      for (uint32_t k = from; k < to; ++k)
        if (t[k] != '\n' && t[k] != '\r')
          t[k] = ' ';
      results[i]->blanked.push_back({from, to - from, std::string()});
    };
    blankPart(hidden.from, hidden.to);
    if (hidden.close)
      blankPart(hidden.close, hidden.close + 1);
  }
  results[i]->hiddenNames.clear();
}

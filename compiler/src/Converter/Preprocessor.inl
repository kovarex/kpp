// Preprocessor.inl: the preprocessed text of a file, and macro expansion's text helpers.
// Part of convert.cpp, included where it stood in its anonymous namespace (a file of its own since 2026-11-05, moved without a change).

  // The length of the UTF-8 byte order mark a source file starts with (a few of the game's files
  // have one), or 0. The lexer skips it; the line scans here treat it as space, and the converted
  // text leaves it out (after the header comment it would read as a name).
  size_t byteOrderMarkLength(std::string_view text)
  {
    return text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF ? 3 : 0;
  }

  // A directive's text after its name as C reads it, its comments gone before it (C's translation phase 3,
  // after the lines' continuations are joined): each block comment one space, and a line comment the rest
  // of the logical line; string and character literals as written. curl's openssl.c writes
  // `#if (OPENSSL_VERSION_NUMBER >= 0x0090700fL) && /* 0.9.7 or later */ \`, its next line the rest of the
  // condition, which a cut at the comment left `... &&`. (A `'` inside a number is C++14's and C23's digit
  // separator, 1'000'000, no character constant.)
  std::string directiveWithoutComments(const std::string& text)
  {
    std::string out;
    for (size_t i = 0; i < text.size();)
    {
      char ch = text[i];
      size_t number = i; // (the start of the number a `'` is in: back over its digits, letters and separators)
      while (ch == '\'' && number > 0 && (isIdentChar(text[number - 1]) || text[number - 1] == '\''))
        --number;
      if (ch == '\'' && number < i && isdigit((unsigned char)text[number]))
        out += text[i++];
      else if (ch == '"' || ch == '\'')
      {
        size_t j = i + 1;
        while (j < text.size() && text[j] != ch && text[j] != '\n')
          j += text[j] == '\\' && j + 1 < text.size() ? 2 : 1;
        j = std::min(j + 1, text.size());
        out.append(text, i, j - i);
        i = j;
      }
      else if (text.compare(i, 2, "//") == 0)
        break;
      else if (text.compare(i, 2, "/*") == 0)
      {
        size_t close = text.find("*/", i + 2);
        out += ' ';
        i = close == std::string::npos ? text.size() : close + 2;
      }
      else
        out += text[i++];
    }
    return out;
  }

  // The end of the logical line that starts at `start` (the offset of the '\n' that ends it, or the text's size), as C
  // reads its lines: the continuations joined, and a directive's line (one whose first character is `#`, and which does
  // not start inside a block comment: commentAtStart) going on with a block comment it opens to the end of the line the
  // comment closes on, what stands after the comment there included: C removes comments before it reads directives.
  // (curl.h's `#ifndef CURL_NO_OLDIES /* define this to test if your app builds with all`, the comment closed on the
  // next line, which the parse read as code when only the #ifndef's first line was blanked; a #define's value or an
  // #if's condition that goes on after such a comment was read without its rest.)
  size_t logicalLineEnd(std::string_view text, size_t start, bool commentAtStart)
  {
    bool directive = false;
    if (!commentAtStart)
    {
      size_t p = start == 0 ? byteOrderMarkLength(text) : start;
      while (p < text.size() && (text[p] == ' ' || text[p] == '\t'))
        ++p;
      directive = p < text.size() && text[p] == '#';
    }
    for (size_t from = start;;)
    {
      size_t end = text.find('\n', from);
      if (end == std::string_view::npos)
        return text.size();
      size_t last = end;
      while (last > start && (text[last - 1] == '\r' || text[last - 1] == ' '))
        --last;
      if (last > start && text[last - 1] == '\\')
        from = end + 1;
      else if (directive && blockCommentOpenAfter(text.substr(start, end - start), false))
      {
        size_t close = text.find("*/", end);
        if (close == std::string_view::npos)
          return text.size();
        from = close + 2;
      }
      else
        return end;
    }
  }

  // A file as the configuration preprocesses it.
  struct Preprocessed
  {
    // What blankForParse took out of `configured` for the parse: [offset, offset + length) of the
    // text, and what the conversion writes there instead.
    struct Blank { uint32_t offset, length; std::string replacement; };

    std::string configured;                              // the text, the dropped lines and every conditional directive blanked
    std::vector<std::pair<uint32_t, uint32_t>> dropped;  // the [begin, end) offsets of the lines the configuration drops
    std::vector<std::pair<uint32_t, std::string>> notes; // the #if lines that test a symbol nothing defines, with a TODO text
    std::vector<std::set<std::string>> noteNames;        // and those symbols, a set per note
    std::vector<std::pair<uint32_t, std::string>> unread; // the #if lines the evaluator did not read to their end (IfEval::unread)
    std::vector<std::pair<uint32_t, std::string>> systemErrors; // C: the #include lines of system headers the converter does not know so (SystemHeaders)
    MacroTable defined;                                  // the macros it leaves defined beyond the build's (its includes' too)
    std::set<std::string> undefined;                     // the build's or its includes' macros it #undefs
    std::set<std::string> systemDefined;                 // C: those of `defined` whose value a system header gave (SystemHeaders)
    std::vector<Blank> blanked;
  };

  // math.h's constants, POSIX's M_ names: glibc's and FreeBSD's math.h define them in their default
  // (GNU) mode, Windows' with _USE_MATH_DEFINES, which the game's build defines (fromSource). The C
  // mode's `#include <math.h>` defines them (preprocessText): vorbis's os.h tests `#ifndef M_PI`
  // after including math.h, and its own `#define M_PI (3.1415926536f)` is a float, which no C build
  // of the game takes. (glibc's spellings; Windows' have more digits for some, each the same double.)
  const MacroTable mathHeaderConstants = {
    {"M_E", "2.7182818284590452354"}, {"M_LOG2E", "1.4426950408889634074"}, {"M_LOG10E", "0.43429448190325182765"},
    {"M_LN2", "0.69314718055994530942"}, {"M_LN10", "2.30258509299404568402"}, {"M_PI", "3.14159265358979323846"},
    {"M_PI_2", "1.57079632679489661923"}, {"M_PI_4", "0.78539816339744830962"}, {"M_1_PI", "0.31830988618379067154"},
    {"M_2_PI", "0.63661977236758134308"}, {"M_2_SQRTPI", "1.12837916709551257390"}, {"M_SQRT2", "1.41421356237309504880"},
    {"M_SQRT1_2", "0.70710678118654752440"}};

  // Walks a file's preprocessor lines under the configuration: `#if` and its relatives choose the
  // lines that stay, an active `#define` or `#undef` changes what later lines see, and an active
  // `#include` of a converted file adds what that file leaves defined (`included` gives it, or null
  // for any other header; it is told the macros as they stand there, and which of them a system header gave, for a
  // header its includer configures where it includes it: SourceConfiguration's `of`). A `#ifndef X` followed by
  // `#define X` is an include guard, not a test.
  // `known`: the names the converted files define anywhere, which no TODO calls unexpected.
  // `c`: a C library's file (--c-sources), where `#include <math.h>` defines its constants
  // (mathHeaderConstants) and only a `#define X` of nothing, of 1 or of (1) makes its `#ifndef X` (or an `#if`
  // of `!defined(X)` alone that holds the rest of the file) a guard: one
  // of a value (`#ifndef M_PI` `#define M_PI (3.1415926536f)`) is a fallback, which the C build takes
  // where no header it reads defines the name first, so its test stays a test (convertToKpp's error
  // unless undefined.txt lists the name). `system`: the library's system headers (C: overrides/system-macros-PLATFORM.txt),
  // whose #include defines what the header defines in its C build, and which answer __has_include. `baseSystem`: the
  // names of `base` whose value a system header gave (base being the macros where an includer includes the file).
  using IncludedHeader = std::function<const Preprocessed*(const std::string&, const MacroTable&, const std::set<std::string>&)>;
  Preprocessed preprocessText(std::string_view text, const IncludedHeader& included, const std::set<std::string>* known = nullptr,
                              const MacroTable* base = nullptr, bool c = false, const SystemHeaders* system = nullptr,
                              const std::set<std::string>* baseSystem = nullptr)
  {
    Preprocessed out;
    out.configured = std::string(text);
    const MacroTable& baseDefines = base ? *base : buildDefines(); // (C sources: cLibraryDefines)
    MacroTable table = baseDefines;
    // (C: the names whose value in table a system header gave, not a #define of the library's: a system header whose
    // macros depend on such a name has the value the C build has there too, the header's own or another's.)
    std::set<std::string> systemDefined = baseSystem ? *baseSystem : std::set<std::string>();
    auto blank = [&](size_t from, size_t to)
    {
      for (size_t i = from; i < to && i < out.configured.size(); ++i)
        if (out.configured[i] != '\n' && out.configured[i] != '\r')
          out.configured[i] = ' ';
    };
    struct Level
    {
      bool parentActive, taken;
    };
    std::vector<Level> stack;
    bool active = true;
    size_t dropStart = SIZE_MAX;
    std::string guard; // the symbol of a #ifndef that the next directive may define, as a guard
    size_t guardNote = SIZE_MAX;
    bool guardHoldsRest = false; // (C: its #if holds the rest of the file, where a #define of (1) is a guard too)
    auto setActive = [&](bool now, size_t at)
    {
      if (active && !now)
        dropStart = at;
      else if (!active && now && dropStart != SIZE_MAX)
      {
        out.dropped.push_back({uint32_t(dropStart), uint32_t(at)});
        dropStart = SIZE_MAX;
      }
      active = now;
    };
    auto evaluate = [&](const std::string& expr, uint32_t at, const std::string& line)
    {
      std::set<std::string> undefined;
      IfEval e{expr, table, &undefined, known};
      e.c = c;
      e.system = system;
      bool value = e.expression().v != 0;
      if (!e.readToEnd())
        out.unread.push_back({at, line});
      if (!undefined.empty())
      {
        std::string names;
        for (const std::string& name : undefined)
          names += (names.empty() ? "" : ", ") + name;
        out.notes.push_back({at, line + ": " + names + " defined by no build flag and no converted file it includes, so undefined"});
        out.noteNames.push_back(undefined);
      }
      return value;
    };
    // C: the offsets of the #if lines at the file's top level whose #endif ends the file (only comments after
    // it), the groups that hold the rest of the file. An #if of `!defined(X)` alone is a guard only there (opus's entcode.h
    // includes its headers, then `#if !defined(_entcode_H)` `# define _entcode_H (1)` to its end), where
    // trio's `#if !defined(TRIO_C99)` `# define TRIO_C99 1` `#endif` is a fallback, a question of its own.
    std::set<size_t> holdRestOfFile;
    if (c)
    {
      struct Directive
      {
        size_t from, to; // its logical line
        int kind;        // +1 an #if, -1 an #endif, 0 any other
      };
      std::vector<Directive> directives;
      bool commentOpen = false;
      for (size_t at = 0; at < text.size();)
      {
        size_t from = at, to = logicalLineEnd(text, at, commentOpen);
        at = to + 1;
        bool commentAtStart = commentOpen;
        commentOpen = blockCommentOpenAfter(text.substr(from, to - from), commentOpen);
        size_t p = from == 0 ? byteOrderMarkLength(text) : from;
        while (p < to && (text[p] == ' ' || text[p] == '\t'))
          ++p;
        if (commentAtStart || p >= to || text[p] != '#')
          continue;
        ++p;
        while (p < to && (text[p] == ' ' || text[p] == '\t'))
          ++p;
        size_t w = p;
        while (p < to && isalpha((unsigned char)text[p]))
          ++p;
        std::string_view word = text.substr(w, p - w);
        directives.push_back({from, to, word == "if" || word == "ifdef" || word == "ifndef" ? 1 : word == "endif" ? -1 : 0});
      }
      // (whether only whitespace and comments follow offset at)
      auto onlyCommentsAfter = [&](size_t at)
      {
        while (at < text.size())
          if (text[at] == ' ' || text[at] == '\t' || text[at] == '\r' || text[at] == '\n')
            ++at;
          else if (text.compare(at, 2, "/*") == 0)
          {
            size_t close = text.find("*/", at + 2);
            if (close == std::string_view::npos)
              return true;
            at = close + 2;
          }
          else if (text.compare(at, 2, "//") == 0)
          {
            size_t eol = text.find('\n', at);
            at = eol == std::string_view::npos ? text.size() : eol;
          }
          else
            return false;
        return true;
      };
      int depth = 0;
      size_t open = SIZE_MAX;
      for (size_t k = 0; k < directives.size(); ++k)
      {
        if (directives[k].kind == 1 && depth++ == 0)
          open = directives[k].from;
        else if (directives[k].kind == -1 && depth > 0 && --depth == 0 && k + 1 == directives.size() && onlyCommentsAfter(directives[k].to))
          holdRestOfFile.insert(open);
      }
    }
    size_t pos = 0;
    // Whether a block comment is open where the line starts: its `#` lines are comment, as C removes
    // comments before it reads directives (TestSpellcheck.cpp comments out a test body with its
    // #ifdef WIN32 ... `#endif*/`).
    bool inComment = false;
    while (pos < text.size())
    {
      // A logical line: continuations joined, and a directive's block comment that goes on past its line with it.
      size_t start = pos, end = logicalLineEnd(text, pos, inComment);
      pos = end + 1;
      bool commentAtStart = inComment;
      inComment = blockCommentOpenAfter(text.substr(start, end - start), inComment);
      size_t p = start == 0 ? byteOrderMarkLength(text) : start;
      while (p < end && (text[p] == ' ' || text[p] == '\t'))
        ++p;
      if (commentAtStart || p >= end || text[p] != '#')
      {
        if (!active)
          blank(start, end);
        continue;
      }
      ++p;
      while (p < end && (text[p] == ' ' || text[p] == '\t'))
        ++p;
      size_t ws = p;
      while (p < end && isalpha((unsigned char)text[p]))
        ++p;
      std::string word(text.substr(ws, p - ws));
      std::string rest = directiveWithoutComments(std::string(text.substr(p, end - p)));
      // (a continuation's backslash a space, the newline after it kept; one that escapes, in a character constant
      // or a string, stays with what it escapes: `#if '\n' == 10`)
      for (size_t i = 0; i < rest.size(); ++i)
        if (rest[i] == '\r')
          rest[i] = ' ';
        else if (rest[i] == '\\')
        {
          size_t e = i + 1;
          while (e < rest.size() && (rest[e] == ' ' || rest[e] == '\t' || rest[e] == '\r'))
            ++e;
          if (e == rest.size() || rest[e] == '\n')
            rest[i] = ' ';
          else
            ++i;
        }
      auto firstWord = [](const std::string& r)
      {
        std::string sym;
        for (char ch : r)
          if (isIdentChar(ch))
            sym += ch;
          else if (!sym.empty())
            break;
        return sym;
      };
      // X, where the #if expression r is `!defined(X)` or `!defined X` and nothing else; else empty.
      auto negatedDefinedAlone = [](const std::string& r)
      {
        size_t i = 0;
        auto skip = [&]
        {
          while (i < r.size() && (r[i] == ' ' || r[i] == '\t' || r[i] == '\n'))
            ++i;
        };
        skip();
        if (i >= r.size() || r[i] != '!')
          return std::string();
        ++i;
        skip();
        if (r.compare(i, 7, "defined") != 0 || (i + 7 < r.size() && isIdentChar(r[i + 7])))
          return std::string();
        i += 7;
        skip();
        bool parenthesized = i < r.size() && r[i] == '(';
        if (parenthesized)
        {
          ++i;
          skip();
        }
        size_t n = i;
        while (i < r.size() && isIdentChar(r[i]))
          ++i;
        std::string sym = r.substr(n, i - n);
        skip();
        if (parenthesized)
        {
          if (i >= r.size() || r[i] != ')')
            return std::string();
          ++i;
          skip();
        }
        return i == r.size() && !sym.empty() ? sym : std::string();
      };
      std::string directive = "#" + word + rest;
      while (!directive.empty() && directive.back() == ' ')
        directive.pop_back();
      std::string pendingGuard = std::move(guard);
      size_t pendingNote = guardNote;
      bool pendingHoldsRest = guardHoldsRest;
      guardHoldsRest = false;
      guard.clear();
      guardNote = SIZE_MAX;
      if (word == "if" || word == "ifdef" || word == "ifndef")
      {
        bool value = false;
        if (active)
        {
          if (word == "if")
          {
            size_t notesBefore = out.notes.size();
            value = evaluate(rest, uint32_t(start), directive);
            // C: an #if of `!defined(X)` alone that holds the rest of the file is `#ifndef X` written otherwise,
            // a guard if the next directive defines X so (holdRestOfFile).
            if (std::string sym = c && holdRestOfFile.count(start) ? negatedDefinedAlone(rest) : std::string(); !sym.empty())
            {
              guard = sym;
              guardNote = out.notes.size() > notesBefore ? notesBefore : SIZE_MAX;
              guardHoldsRest = true;
            }
          }
          else
          {
            std::string sym = firstWord(rest);
            size_t notesBefore = out.notes.size();
            value = evaluate("defined(" + sym + ")", uint32_t(start), directive);
            if (word == "ifndef")
            {
              value = !value;
              guard = sym;
              guardNote = out.notes.size() > notesBefore ? notesBefore : SIZE_MAX;
            }
          }
        }
        stack.push_back({active, value});
        setActive(active && value, start);
        blank(start, end);
      }
      else if (word == "elif" || word == "else")
      {
        if (!stack.empty())
        {
          Level& l = stack.back();
          bool value = word == "else" || (l.parentActive && !l.taken && evaluate(rest, uint32_t(start), directive));
          bool now = l.parentActive && !l.taken && value;
          l.taken = l.taken || now;
          setActive(now, start);
        }
        blank(start, end);
      }
      else if (word == "endif")
      {
        if (!stack.empty())
        {
          setActive(stack.back().parentActive, start);
          stack.pop_back();
        }
        blank(start, end);
      }
      else if (!active)
        blank(start, end);
      else if (word == "define")
      {
        size_t n = rest.find_first_not_of(" \t");
        size_t e = n;
        while (e < rest.size() && isIdentChar(rest[e]))
          ++e;
        if (n != std::string::npos && e > n)
        {
          std::string name = rest.substr(n, e - n);
          std::string body;
          bool functionLike = e < rest.size() && rest[e] == '(';
          size_t close = functionLike ? rest.find(')', e) : e;
          if (close == std::string::npos)
            close = rest.size() - 1;
          size_t from = functionLike ? close + 1 : e;
          size_t a = rest.find_first_not_of(" \t", from), b = rest.find_last_not_of(" \t");
          body = a == std::string::npos ? std::string() : rest.substr(a, b - a + 1);
          // A function-like macro's entry has its parameters, for an #if that uses it (`#define
          // __has_feature(x) 0`, `#if __has_feature(memory_sanitizer)`: re2's sparse_array.h).
          table[name] = functionLike ? functionMacroEntry(rest.substr(e + 1, close - e - 1), body) : body;
          systemDefined.erase(name);
          out.undefined.erase(name);
          bool guard = !c || (!functionLike && (body.empty() || body == "1" || (pendingHoldsRest && body == "(1)")));
          if (guard && name == pendingGuard && pendingNote != SIZE_MAX && pendingNote < out.notes.size())
          {
            out.notes.erase(out.notes.begin() + pendingNote);
            out.noteNames.erase(out.noteNames.begin() + pendingNote);
          }
        }
      }
      else if (word == "undef")
      {
        std::string sym = firstWord(rest);
        systemDefined.erase(sym);
        if (table.erase(sym))
          out.undefined.insert(sym);
      }
      else if (word == "include" && included)
      {
        size_t open = rest.find_first_of("<\"");
        size_t close = open == std::string::npos ? open : rest.find_first_of(">\"", open + 1);
        if (close != std::string::npos)
        {
          std::string name = rest.substr(open + 1, close - open - 1);
          if (const Preprocessed* header = included(name, table, systemDefined))
          {
            for (const auto& [name, body] : header->defined)
            {
              table[name] = body;
              if (header->systemDefined.count(name))
                systemDefined.insert(name);
              else
                systemDefined.erase(name);
            }
            for (const std::string& name : header->undefined)
            {
              table.erase(name);
              systemDefined.erase(name);
            }
          }
          else
          {
            // (C: a system header defines its macros, as the library's C build finds it on this platform. One it
            // does not find is an error: the build takes no branch that includes it; so is one that does not compile
            // alone, whose macros the converter does not know. So is one whose macros depend on a macro of the
            // library's that is not here as the build's flags leave it, where they were made: the header's #if
            // lines test it, and the value the library gives it changes what the header defines, unless the file has
            // the header's macros for the library's values there (a section `with` them: SDL3's files define
            // _GNU_SOURCE before any system header). One a system header gave is no value of the library's: the C
            // build has it there too, and its header defined it so (curl's tftp.c includes <arpa/inet.h> after
            // <netinet/in.h>, whose INADDR_LOOPBACK, defined `#ifndef INADDR_LOOPBACK`, socketpair.c defines too,
            // after its includes).)
            std::string spelled = rest.substr(open, close - open + 1);
            if (system && system->missing.count(name))
              out.systemErrors.push_back({uint32_t(start), "an #include of " + spelled + ", which the library's C build does not find on this platform (" +
                                                               system->file + "): the build takes no branch that includes it"});
            else if (system && system->failing.count(name))
              out.systemErrors.push_back({uint32_t(start), "an #include of " + spelled + ", which does not compile alone with the library's flags on this platform (" +
                                                               system->file + "), so the converter does not know what it defines"});
            else if (system)
              if (auto found = system->found.find(name); found != system->found.end())
              {
                const MacroTable& context = system->context ? *system->context : baseDefines;
                auto shown = [](const MacroTable& macros, MacroTable::const_iterator at)
                {
                  return at == macros.end() ? std::string("undefined")
                         : at->second.empty() ? std::string("defined")
                         : isFunctionMacroEntry(at->second) ? std::string("a function-like macro")
                                                            : "`" + at->second + "`";
                };
                std::map<std::string, std::optional<std::string>> library; // the library's values that are not the build's
                for (const std::string& dependency : found->second.depends)
                {
                  if (systemDefined.count(dependency))
                    continue;
                  auto here = table.find(dependency);
                  auto built = context.find(dependency);
                  bool defined = here != table.end(), inContext = built != context.end();
                  if (defined != inContext || (defined && here->second != built->second))
                    library[dependency] = defined ? std::optional<std::string>(here->second) : std::nullopt;
                }
                const MacroTable* macros = &found->second.macros;
                const std::set<std::string>* optimization = &found->second.optimization;
                if (!library.empty())
                {
                  auto there = std::find_if(found->second.contexts.begin(), found->second.contexts.end(),
                                            [&](const SystemHeaders::Context& c) { return c.with == library; });
                  if (there != found->second.contexts.end())
                  {
                    macros = &there->macros;
                    optimization = &there->optimization;
                  }
                  else
                    for (const auto& [dependency, value] : library)
                      out.systemErrors.push_back({uint32_t(start), "an #include of " + spelled + ", whose macros " + system->file + " has where " +
                                                                       dependency + " is " + shown(context, context.find(dependency)) +
                                                                       ", as the build's flags leave it, and the library has it " +
                                                                       shown(table, table.find(dependency)) +
                                                                       " here, which changes what the header defines (its #if lines test it), "
                                                                       "and no section of the header there"});
                }
                for (const auto& [macro, body] : *macros)
                {
                  table[macro] = body;
                  systemDefined.insert(macro);
                }
                for (const std::string& macro : *optimization)
                {
                  table.erase(macro);
                  systemDefined.erase(macro);
                }
              }
            if (c && name == "math.h" && (convertPlatform != "windows" || table.count("_USE_MATH_DEFINES")))
              for (const auto& [constant, value] : mathHeaderConstants)
              {
                table[constant] = value;
                systemDefined.insert(constant);
              }
          }
        }
      }
    }
    if (!active && dropStart != SIZE_MAX)
      out.dropped.push_back({uint32_t(dropStart), uint32_t(text.size())});
    for (const auto& [name, body] : table)
      if (auto b = baseDefines.find(name); b == baseDefines.end() || b->second != body)
      {
        out.defined[name] = body;
        if (systemDefined.count(name))
          out.systemDefined.insert(name);
      }
    for (const auto& [name, body] : baseDefines)
      if (!table.count(name))
        out.undefined.insert(name);
    return out;
  }

  // Known object-like and function-like macros of the corpus that have a direct kpp spelling (a
  // platform's own, setConvertPlatform).
  std::map<std::string, std::string> knownMacros = {
    // Lua's per-compiler attributes (llimits.h's l_noret, luaconf.h's LUAI_FUNC: MSVC's __declspec,
    // GCC's and clang's __attribute__), one spelling on every platform: noreturn is kpp's attribute,
    // a symbol's visibility none of kpp's business.
    {"l_noret", "[[noreturn]] void"}, {"LUAI_FUNC", "extern"}, {"LUAI_DDEC", "extern"}, {"LUAI_DDEF", ""},
    // Stack allocation, kpp's builtin on every target (malloc.h's `#define alloca _alloca`, glibc's
    // `#define alloca(size) __builtin_alloca (size)`): the builtin's name, which the C import declares
    // on every target.
    {"alloca", "__builtin_alloca"},
    // clang's and MSVC's builtin of std::is_constant_evaluated (Unreal's UE_IF_CONSTEVAL), the library's.
    {"__builtin_is_constant_evaluated", "std::isConstantEvaluated"},
    // MSVC's and GCC's spellings of alignof (Unreal's MinimalWindowsApi: `__alignof(Windows::OVERLAPPED) == __alignof(OVERLAPPED)`).
    {"__alignof", "alignof"}, {"__alignof__", "alignof"},
    {"FORMAT_ATTR", ""}, {"TAG_FORMAT_ATTR", ""}, {"NO_INLINE", "[[noinline]]"}, {"ALWAYS_INLINE", "[[forceinline]]"},
    // imgui's export macro, empty but in a DLL build of it (imgui.h's IMGUI_API), and its printf-format checks (IM_FMTARGS(FMT)
    // and IM_FMTLIST(FMT), GCC's and clang's `__attribute__((format(printf, FMT, FMT+1)))`): nothing in kpp.
    {"IMGUI_API", ""}, {"IM_FMTARGS", ""}, {"IM_FMTLIST", ""},
    {"NTAPI", ""}, {"WINAPI", ""}, {"APIENTRY", ""}, {"CALLBACK", ""}, {"STDMETHODCALLTYPE", ""}, {"EXTERNC", "extern \"C\""},
    {"FAR", ""}, {"NEAR", ""}, {"VOID", "void"}, {"NULL", "nullptr"},
    // UnitTest++'s per-compiler macros, nothing in kpp: BREAK_UNDER_DEBUGGER (CheckInternal.kpp's
    // breakUnderDebugger is it; `((void)0)` off Windows) and GCC's UNITTEST_EXTENSION, `__extension__`.
    {"BREAK_UNDER_DEBUGGER", ""}, {"UNITTEST_EXTENSION", ""},
    {"DEV_TOOL_VARIABLE", ""}, {"BEGIN_SUPPRESS_CONVERSIONS", ""}, {"END_SUPPRESS_CONVERSIONS", ""}, {"BEGIN_FORCE_OPTIMIZE", ""},
    {"END_FORCE_OPTIMIZE", ""}, {"SUPPRESS_UBSAN", ""}, {"PADDING_WARNING", ""},
    // errno: the stdlib's accessor, one spelling on every platform (_errno() on Windows, glibc's
    // __errno_location(), FreeBSD's __error()).
    {"errno", "(*std::platform::errnoLocation())"},
    // The sanitizers the build checks with (kpp --sanitize, build.md "Sanitizers"): the game's ASAN and
    // TSAN (BuildConstants' IsASAN, IsTSAN) and __SANITIZE_ADDRESS__ branches, which source-edits.txt
    // writes with these names.
    {"KPP_SANITIZE_ADDRESS", "config::sanitizeAddress"}, {"KPP_SANITIZE_THREAD", "config::sanitizeThread"},
    // SDL_stdinc.h's format for an Sint64, which SDLWindow concatenates with a literal (Windows').
    {"SDL_PRIs64", "\"I64d\""},
    // C headers' constants that are casts, which the C import does not take for constants (signal.h,
    // SDL_audio.h, SDL_touch.h).
    // (SIG_DFL is a null handler on every platform: Windows' `((_crt_signal_t)0)`, glibc's
    // `((__sighandler_t) 0)`)
    {"SIG_DFL", "nullptr"},
    {"SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK", "((SDL_AudioDeviceID)0xFFFFFFFFu)"}, {"SDL_AUDIO_DEVICE_DEFAULT_RECORDING", "((SDL_AudioDeviceID)0xFFFFFFFEu)"},
    {"SDL_TOUCH_MOUSEID", "((SDL_MouseID)(-1))"}, {"SDL_MOUSE_TOUCHID", "((SDL_TouchID)(-1))"},
    // SDL_hints.h's names, which the game joins to a literal (SoundInterfaceSDL's
    // `SDL_HINT_AUDIO_DRIVER " is set to \"%s\". Ignoring..."`): the literal itself.
    {"SDL_HINT_AUDIO_DRIVER", "\"SDL_AUDIO_DRIVER\""},
    {"EXCEPTION_ACCESS_VIOLATION", "((DWORD)0xC0000005L)"}, {"EXCEPTION_STACK_OVERFLOW", "((DWORD)0xC00000FDL)"},
    {"EXCEPTION_ILLEGAL_INSTRUCTION", "((DWORD)0xC000001DL)"}, {"E_NOT_VALID_STATE", "((HRESULT)0x8007139FL)"},
    {"INIT_ONCE_STATIC_INIT", "{}"}, {"CURLOPT_XFERINFODATA", "CURLOPT_PROGRESSDATA"},
    // luaconf.h's number format, a string the import does not make a constant (StringUtil formats
    // numbers as Lua writes them).
    {"LUA_NUMBER_FMT", "\"%.14g\""},
    // guiddef.h's reference to an interface id, which C (and so the import and the COM classes,
    // native/generate_com.py) has as a pointer (GDIPlus's IStream::QueryInterface).
    {"REFIID", "const IID*"},
    // Windows' functions with an A and a W form, as the game's narrow build has them.
    {"LoadLibrary", "LoadLibraryA"}, {"GetModuleHandle", "GetModuleHandleA"}, {"GetModuleHandleEx", "GetModuleHandleExA"},
    {"MapVirtualKey", "MapVirtualKeyA"}, {"GetModuleFileName", "GetModuleFileNameA"}, {"GetFileAttributes", "GetFileAttributesA"},
    {"GetEnvironmentVariable", "GetEnvironmentVariableA"}, {"WriteConsoleInput", "WriteConsoleInputA"},
    {"GetMonitorInfo", "GetMonitorInfoA"}, {"EnumDisplayDevices", "EnumDisplayDevicesA"}, {"EnumDisplaySettings", "EnumDisplaySettingsA"},
    // stb_dxt's static internals, which DXTCompression calls: native/header_only.c gives them C names
    // (native/include/kpp_stb_dxt.h).
    {"stb__InitDXT", "kpp_stb__InitDXT"}, {"stb__EvalColors", "kpp_stb__EvalColors"}, {"stb__DitherBlock", "kpp_stb__DitherBlock"},
    {"stb__MatchColorsBlock", "kpp_stb__MatchColorsBlock"}, {"stb__OptimizeColorsBlock", "kpp_stb__OptimizeColorsBlock"},
    {"stb__RefineBlock", "kpp_stb__RefineBlock"}, {"stb__CompressAlphaBlock", "kpp_stb__CompressAlphaBlock"},
    {"stb__OMatch5", "kpp_stb__OMatch5"}, {"stb__OMatch6", "kpp_stb__OMatch6"},
    // tchar.h's names, as the narrow build has them (StackWalker).
    {"_tcscat_s", "strcat_s"},
    // psapi.h's functions, which kernel32 has under K32 names (PSAPI_VERSION 2).
    {"GetProcessMemoryInfo", "K32GetProcessMemoryInfo"}, {"EnumProcessModules", "K32EnumProcessModules"},
    {"GetModuleInformation", "K32GetModuleInformation"}, {"GetModuleFileNameEx", "K32GetModuleFileNameExA"},
    {"GetPerformanceInfo", "K32GetPerformanceInfo"},
    {"GetFileVersionInfoSize", "GetFileVersionInfoSizeA"}, {"GetFileVersionInfo", "GetFileVersionInfoA"}, {"VerQueryValue", "VerQueryValueA"},
    // Tracy's other profiling macros, dropped as ZoneScoped is below.
    {"ZoneScopedNC", ""}, {"TracyMessage", ""}, {"TracyPlot", ""}, {"TracySystem", ""}, {"FrameMark", ""},
    // math.h constants
    {"M_PI", "3.14159265358979323846"}, {"M_PI_2", "1.57079632679489661923"}, {"M_PI_4", "0.78539816339744830962"},
    {"M_1_PI", "0.31830988618379067154"}, {"M_2_PI", "0.63661977236758134308"}, {"M_SQRT2", "1.41421356237309504880"},
    {"M_LN2", "0.69314718055994530942"}, {"M_LN10", "2.30258509299404568402"}, {"M_E", "2.71828182845904523536"},
    // Tracy profiling macros (stripped)
    {"ZoneScoped", ""}, {"ZoneScopedN", ""}, {"ZoneNamedN", ""}};
  // The names above that are the game's C++ names for another library's own: stb_dxt's internals, which the game's
  // C++ reaches through native/header_only.c's C names. A C file keeps them (FileConverterTokens.inl): converted as
  // a C library (c-libraries\stb_dxt), stb_dxt.h defines them, and they are the library's names.
  const std::set<std::string> knownMacrosOfTheGamesCpp = {
    "stb__InitDXT",     "stb__EvalColors",         "stb__DitherBlock", "stb__MatchColorsBlock", "stb__OptimizeColorsBlock",
    "stb__RefineBlock", "stb__CompressAlphaBlock", "stb__OMatch5",     "stb__OMatch6"};
  // `MACRO(arg)` becomes the text with $1 standing for the argument (`toCStr(x)` is `toStr(x).c_str()`).
  // The game's Log macros become calls of Logging's functions with the use's file and line, as
  // Log.hpp defines them for this configuration: ENABLE_DEBUG_LOG is defined by no file, so
  // LOG_DEBUG and its relatives are `((void)0)` (a replacement without $1 keeps the use as a comment).
  const std::map<std::string, std::string> knownFunctionMacros = {{"FORMAT_STRING", "$1"}, {"WHEN_ASSERT", "$1"}, {"FOR_DEVELOPER", "$1"},
                                                                  {"toCStr", "toStr($1).c_str()"},
                                                                  // Scoped guards that needed a unique name per line are `_` locals.
                                                                  {"SAVING_TAG", "Serialiser::TagWriter _($1)"},
                                                                  {"SAVING_STATISTICS", "Serialiser::SavingStatsWriter _($1)"},
                                                                  {"LOG", "Logging::log(__FILE__, __LINE__, $1)"},
                                                                  {"LOG_INFO", "Logging::log(__FILE__, __LINE__, LogLevel::Info, $1)"},
                                                                  {"LOG_NOTICE", "Logging::log(__FILE__, __LINE__, LogLevel::Notice, $1)"},
                                                                  {"LOG_WARNING", "Logging::log(__FILE__, __LINE__, LogLevel::Warning, $1)"},
                                                                  {"LOG_ERROR", "Logging::log(__FILE__, __LINE__, LogLevel::Error, $1)"},
                                                                  {"LOG_DATA", "Logging::log(__FILE__, __LINE__, LogLevel::Data, $1)"},
                                                                  {"LOG_GRAPHICS", "Logging::log(__FILE__, __LINE__, LogLevel::Graphics, $1)"},
                                                                  {"LOG_FUTURE", "Logging::log(__FILE__, __LINE__, LogLevel::Future, $1)"},
                                                                  {"LOG_VERBOSE", "Logging::logVerbose(__FILE__, __LINE__, LogLevel::Verbose, $1)"},
                                                                  {"LOG_DEBUG", "((void)0)"}, {"EXECUTE_FOR_LOG_DEBUG", "((void)0)"}, {"LOG_DEBUG_VALUE", "((void)0)"},
                                                                  {"LOG_REQUEST_MINIDUMP_IN_CRASH_REPORT", "Logging::log(__FILE__, __LINE__, LogLevel::Notice, \"Include minidump in crash report.\")"},
                                                                  {"LOG_STACKTRACE", "Logging::logStackTrace()"}, {"FLUSH_LOG", "Logging::flush()"},
                                                                  // The debug C runtime's report settings (the tests' Main.cpp sends assertion
                                                                  // reports to stderr), as crtdbg.h has them without _DEBUG: nothing to set,
                                                                  // kpp's asserts report themselves.
                                                                  {"_CrtSetReportMode", "((int)0)"}, {"_CrtSetReportFile", "((void*)0)"},
                                                                  {"LOG_AND_ABORT", "Logging::logAndAbortOrThrow(__FILE__, __LINE__, LogLevel::Error, $1)"},
                                                                  {"LOG_AND_ABORT_NEVER_THROW", "Logging::logAndAbortOrThrow(__FILE__, __LINE__, LogLevel::Error, $1)"},
                                                                  {"LOG_ENUM_AND_ABORT", "Logging::logEnumAndAbortOrThrow(__FILE__, __LINE__, LogLevel::Error, $1)"},
                                                                  {"SUPPRESS_NEXT", "++result.suppressN"},
                                                                  // The Windows headers' function-like macros the game uses, as
                                                                  // winerror.h, minwindef.h, winsock2.h and winnt.h (narrow build)
                                                                  // define them: the C import brings no function-like macros, and
                                                                  // the headers are too large to expand wholesale (minwindef.h's
                                                                  // min and max).
                                                                  {"FAILED", "(((HRESULT)($1)) < 0)"}, {"SUCCEEDED", "(((HRESULT)($1)) >= 0)"},
                                                                  {"LOBYTE", "((BYTE)(((DWORD_PTR)($1)) & 0xff))"},
                                                                  {"HIBYTE", "((BYTE)((((DWORD_PTR)($1)) >> 8) & 0xff))"},
                                                                  {"LOWORD", "((WORD)(((DWORD_PTR)($1)) & 0xffff))"},
                                                                  {"HIWORD", "((WORD)((((DWORD_PTR)($1)) >> 16) & 0xffff))"},
                                                                  {"FD_ZERO", "(((fd_set*)($1))->fd_count = 0)"}, {"TEXT", "$1"}, {"_T", "$1"},
                                                                  // zlib.h's inflateInit, as zlib.h defines it.
                                                                  {"inflateInit", "inflateInit_(($1), ZLIB_VERSION, (int)sizeof(z_stream))"}};
  // Macros that use an argument more than once or stringize it (`#NAME`): $N is argument N as
  // converted (with `this->` and the other rewrites), #N its original spelling as a string literal,
  // which is what the preprocessor's # makes. The prototype explorer's hand-written reflection
  // (macro survey case C) converts use by use, so the explorer shows what it showed before.
  const std::map<std::string, std::string> argumentMacros = {
    {"ADD_VALUE", "Values::addValue($1, PrototypeExplorerWidgets::demangleMemberName(#1), #1, result)"},
    {"SKIP_VALUE", "if constexpr (std::isReference<decltype($1)>) Values::recordReference(#1, result); else Values::recordValue($1, #1, result)"},
    {"ADD_ENUM", "Values::recordValue($1, #1, result); result.add($1, $2, $3)"},
    // Util.hpp's `verify(x)`: x evaluated in every build, asserted only where asserts are (its #ifndef
    // NDEBUG branch is `assert(x)`, which kpp's release build compiles out with x:
    // TransitionalRequestBuffers' `verify(set.erase(silo))` erased nothing there).
    {"verify", "[&] { if constexpr (config::debug) { assert($1); } else { (void)($1); } }()"},
    // Windows' wingdi.h and winnt.h, as knownFunctionMacros above (with `(DWORD)((BYTE)(x))` where
    // wingdi.h has `(DWORD)(BYTE)(x)`, which kpp asks to have written out).
    {"RGB", "((COLORREF)(((BYTE)($1) | ((WORD)((BYTE)($2)) << 8)) | (((DWORD)((BYTE)($3))) << 16)))"},
    {"MAKELANGID", "((((WORD)($2)) << 10) | (WORD)($1))"}, {"FD_ISSET", "__WSAFDIsSet((SOCKET)($1), (fd_set*)($2))"},
    {"FD_SET", "kppFdSet((SOCKET)($1), (fd_set*)($2))"},
    // winnt.h's InterlockedIncrement and InterlockedDecrement, MSVC intrinsics on x64: the new value,
    // by the atomic add the library's Atomic is made of (stdlib/core/Thread.kpp, codegen's intrinsic).
    {"InterlockedIncrement", "(std::kpp_atomic_add32((long*)($1), 1) + 1)"}, {"InterlockedDecrement", "(std::kpp_atomic_add32((long*)($1), -1) - 1)"},
    {"ZeroMemory", "memset(($1), 0, ($2))"},
    // stdlib.h's element count of an array, as its C definition has it (GraphicsInterfaceDX11's
    // `_countof(lvl)` of the feature levels).
    {"_countof", "(sizeof($1) / sizeof(($1)[0]))"},
    // d3d11.h's inline function, which it has only for C++ (the import's C has none).
    {"D3D11CalcSubresource", "((UINT)($1) + (UINT)($2) * (UINT)($3))"}};

  // Header macros the conversion defines its own way, wherever a header defines them. UnitTest++'s
  // CHECK_INTERNAL, which every check macro (CHECK, CHECK_EQUAL, ...) expands to, wrote a try and three
  // catches out at each check; its replacement is one call of UnitTest::checkInternal
  // (overrides/added/UnitTest++/CheckInternal.kpp), which has them once, with the condition and the
  // id in lambdas, evaluated where the macro evaluates them (the condition inside the try, the id
  // only when the check fails). An id of nullptr, the checks' other than *_SIGNED, calls the
  // overload without one (checkInternalWithoutId).
  const std::map<std::string, std::string> replacedMacroBodies = {
    {"CHECK_INTERNAL", "UnitTest::checkInternal([&](UnitTest::MemoryOutStream& CHECK_INTERNAL_stream) -> bool { return (condition); }, (filename), "
                       "(line), [&](UnitTest::MemoryOutStream& UNIT_TEST_ID_OUT_stream) { UNIT_TEST_ID_OUT_stream << (id); })"}};
  const std::string checkInternalWithoutId =
    "UnitTest::checkInternal([&](UnitTest::MemoryOutStream& CHECK_INTERNAL_stream) -> bool { return (condition); }, (filename), (line))";

  // The preprocessor's #: the spelling with each run of whitespace one space, `"` and `\` escaped.
  std::string stringize(std::string_view spelling)
  {
    std::string out = "\"";
    bool space = false;
    for (char c : spelling)
    {
      if (isspace((unsigned char)c))
      {
        space = true;
        continue;
      }
      if (space && out.size() > 1)
        out += ' ';
      space = false;
      if (c == '"' || c == '\\')
        out += '\\';
      out += c;
    }
    return out + "\"";
  }

  // The class body Util/Enums.hpp's ENUM_IMPL_NOSTRING(Name, Type, values...) expands to, and with
  // strings the part ENUM_IMPL adds (str() and construction from text, with the names as
  // StringUtil::addDashes spells them).
  std::string enumClassBody(const std::string& name, const std::string& type, const std::vector<std::string>& values, bool strings)
  {
    std::string list, validate;
    for (const std::string& v : values)
    {
      list += (list.empty() ? "      " : ",\n      ") + v;
      validate += "        case Enum::" + v + ": return true;\n";
    }
    std::string out =
      "  public:\n"
      "    enum class Enum : " + type + "\n"
      "    {\n" + list + "\n"
      "    };\n"
      "\n"
      "    using UnderlyingType = " + type + ";\n"
      "\n"
      "    " + name + "() = delete;\n"
      "    implicit constexpr " + name + "(Enum value) : value(value) {}\n"
      "    constexpr " + name + "(" + type + " value) : value(static_cast<Enum>(value)) { this->validate(); }\n"
      "\n"
      "    constexpr operator " + type + "() const { return static_cast<" + type + ">(this->value); }\n"
      "    implicit constexpr operator Enum() const { return this->value; }\n"
      "    constexpr " + type + " asType() const { return static_cast<" + type + ">(this->value); }\n"
      "    constexpr Enum asEnum() const { return this->value; }\n"
      "    constexpr bool isValid() const\n"
      "    {\n"
      "      switch (this->value)\n"
      "      {\n" + validate +
      "      }\n"
      "      return false;\n"
      "    }\n"
      "\n"
      "    constexpr void validate() const\n"
      "    {\n"
      "      if (!this->isValid())\n"
      "        throw RuntimeError(\"Invalid enum value \\\"\" + std::toString(this->asType()) + \"\\\" of " + name + "\");\n"
      "    }\n"
      "\n"
      "    constexpr bool operator==(Enum other) const { return this->value == other; }\n"
      "    constexpr bool operator==(const " + name + "& other) const = default;\n"
      "\n"
      "    using enum Enum;\n"
      "    static constexpr size_t value_count = " + std::to_string(values.size()) + ";\n"
      "    static constexpr EnumItems<" + name + ", 0, value_count> values() { return {}; }\n"
      "\n"
      "  protected:\n"
      "    Enum value;\n";
    if (strings)
    {
      std::string toStr, fromStr;
      for (const std::string& v : values)
      {
        toStr += "        case Enum::" + v + ": return StringUtil::addDashes(\"" + v + "\");\n";
        fromStr += "      if (StringUtil::compare(val, StringUtil::addDashes(\"" + v + "\").c_str(), true))\n        return Enum::" + v + ";\n";
      }
      out +=
        "  public:\n"
        "    " + name + "(const std::String& str) : " + name + "(str.c_str()) {}\n"
        "    " + name + "(const char* str) : value(" + name + "::findValue(str)) {}\n"
        "\n"
        "    std::String str() const\n"
        "    {\n"
        "      switch (this->value)\n"
        "      {\n" + toStr +
        "      }\n"
        "      return \"\";\n"
        "    }\n"
        "\n"
        "  protected:\n"
        "    static Enum findValue(const char* val)\n"
        "    {\n" + fromStr +
        "      throw RuntimeError(\"Invalid value \\\"\" + std::String(val) + \"\\\" of " + name + "\");\n"
        "    }\n";
    }
    return out + "  private:\n";
  }

  // How many arguments an argument macro takes: the highest N of its $N and #N.
  size_t arityOf(const std::string& replacement)
  {
    size_t arity = 0;
    for (size_t i = 0; i + 1 < replacement.size(); ++i)
      if ((replacement[i] == '$' || replacement[i] == '#') && isdigit((unsigned char)replacement[i + 1]))
        arity = std::max(arity, size_t(replacement[i + 1] - '0'));
    return arity;
  }

  // An argument macro's replacement: $N and #N as argumentMacros describes.
  std::string expandArguments(const std::string& replacement, const std::vector<std::string>& args, const std::vector<std::string>& spellings)
  {
    std::string out;
    for (size_t i = 0; i < replacement.size(); ++i)
    {
      char c = replacement[i];
      if ((c == '$' || c == '#') && i + 1 < replacement.size() && isdigit((unsigned char)replacement[i + 1]))
      {
        size_t n = size_t(replacement[++i] - '1');
        if (n < args.size())
          out += c == '$' ? args[n] : stringize(spellings[n]);
        continue;
      }
      out += c;
    }
    return out;
  }

  // std:: names and their kpp library spelling: the standard library is the scoped library std (design.md 16), the
  // compiler's traits with it. Names not here keep their name and are counted. What clib/ declares stays C's, and
  // global: `::name`, as inside a namespace with its own `malloc`, `std::malloc` meant the C one.
  const std::map<std::string, std::string> stdNames = {
    {"string", "std::String"}, {"string_view", "std::StringView"}, {"wstring", "std::WString"}, {"vector", "std::Vector"}, {"pair", "std::Pair"},
    {"optional", "std::Optional"}, {"map", "std::Map"}, {"set", "std::Set"}, {"unordered_map", "std::HashMap"}, {"unordered_set", "std::HashSet"},
    {"deque", "std::Deque"}, {"list", "std::List"}, {"array", "std::Array"}, {"span", "std::Span"}, {"dynamic_extent", "std::dynamicExtent"}, {"unique_ptr", "std::UniquePtr"}, {"default_delete", "std::DefaultDelete"}, {"queue", "std::Queue"},
    {"replace", "std::replace"}, {"advance", "std::advance"}, {"make_optional", "std::makeOptional"}, {"clock", "::clock"}, {"abort", "::abort"},
    {"shared_ptr", "std::SharedPtr"}, {"weak_ptr", "std::WeakPtr"}, {"function", "std::Function"}, {"identity", "std::Identity"}, {"tuple", "std::Tuple"}, {"variant", "std::Variant"},
    {"initializer_list", "std::InitializerList"}, {"numeric_limits", "std::Limits"}, {"endian", "std::Endian"}, {"runtime_error", "std::RuntimeError"},
    {"strong_ordering", "std::strong_ordering"}, {"weak_ordering", "std::weak_ordering"}, {"partial_ordering", "std::partial_ordering"},
    {"logic_error", "std::LogicError"}, {"exception", "std::Exception"}, {"out_of_range", "std::OutOfRange"}, {"invalid_argument", "std::InvalidArgument"},
    {"move", "std::move"}, {"forward", "std::forward"}, {"swap", "std::swap"}, {"min", "std::min"}, {"max", "std::max"}, {"clamp", "std::clamp"},
    {"sort", "std::sort"}, {"stable_sort", "std::stableSort"}, {"find", "std::find"}, {"find_if", "std::findIf"}, {"remove_if", "std::removeIf"}, {"erase_if", "std::eraseIf"},
    {"remove", "std::remove"}, {"transform", "std::transform"}, {"count_if", "std::countIf"}, {"all_of", "std::allOf"}, {"any_of", "std::anyOf"},
    {"none_of", "std::noneOf"}, {"lower_bound", "std::lowerBound"}, {"upper_bound", "std::upperBound"}, {"reverse", "std::reverse"},
    {"fill", "std::fill"}, {"copy", "std::copy"}, {"accumulate", "std::accumulate"}, {"begin", "std::begin"}, {"end", "std::end"}, {"size", "std::size"},
    {"isnan", "std::isnan"}, {"isinf", "std::isinf"}, {"abs", "std::abs"}, {"floor", "std::floor"}, {"ceil", "std::ceil"}, {"round", "std::round"},
    {"sqrt", "std::sqrt"}, {"pow", "std::pow"}, {"tolower", "::tolower"}, {"toupper", "::toupper"}, {"size_t", "size_t"}, {"align_val_t", "std::align_val_t"},
    {"nullptr_t", "nullptr_t"}, {"to_string", "std::toString"}, {"make_unique", "std::makeUnique"}, {"make_shared", "std::makeShared"},
    {"make_pair", "std::makePair"}, {"make_tuple", "std::makeTuple"}, {"get", "std::get"}, {"declval", "std::declval"}, {"memcpy", "std::memcpy"},
    {"memset", "std::memset"}, {"strlen", "std::strlen"}, {"is_same_v", "std::isSame"}, {"is_constructible_v", "std::isConstructible"}, {"is_array_v", "std::isArray"}, {"is_signed_v", "std::isSigned"},
    {"is_unsigned_v", "std::isUnsigned"}, {"is_pointer_v", "std::isPointer"}, {"is_enum_v", "std::isEnum"}, {"is_integral_v", "std::isIntegral"},
    {"is_floating_point_v", "std::isFloatingPoint"}, {"is_base_of_v", "std::isBaseOf"}, {"is_trivially_copyable_v", "std::isTriviallyCopyable"},
    {"is_arithmetic_v", "std::isArithmetic"}, {"is_fundamental_v", "std::isFundamental"},
    {"is_trivially_destructible_v", "std::isTriviallyDestructible"}, {"is_trivially_copy_assignable_v", "std::isTriviallyCopyAssignable"},
    {"is_trivially_copy_constructible_v", "std::isTriviallyCopyConstructible"}, {"is_trivially_default_constructible_v", "std::isTriviallyDefaultConstructible"},
    {"remove_reference_t", "std::RemoveReference"}, {"remove_const_t", "std::RemoveConst"}, {"remove_cv_t", "std::RemoveCv"},
    {"remove_extent_t", "std::RemoveExtent"}, {"remove_all_extents_t", "std::RemoveAllExtents"}, {"remove_pointer_t", "std::RemovePointer"}, {"decay_t", "std::Decay"}, {"underlying_type_t", "std::UnderlyingType"},
    {"conditional_t", "std::Conditional"}, {"enable_if_t", "std::EnableIf"}, {"chrono", "std::Chrono"}, {"atomic", "std::Atomic"}, {"mutex", "std::Mutex"},
    {"lock_guard", "std::LockGuard"}, {"unique_lock", "std::UniqueLock"}, {"thread", "std::Thread"}, {"condition_variable", "std::ConditionVariable"},
    {"exchange", "std::exchange"}, {"hash", "std::Hash"}, {"less", "std::Less"}, {"equal_to", "std::EqualTo"}, {"bind", "std::bind"}, {"ref", "std::ref"},
    {"cref", "std::cref"}, {"reference_wrapper", "std::ReferenceWrapper"}, {"is_const_v", "std::isConst"}, {"is_reference_v", "std::isReference"},
    {"numeric_limits", "std::Limits"}, {"strtoll", "::strtoll"}, {"strtoull", "::strtoull"}, {"strtod", "::strtod"}, {"strtof", "::strtof"},
    {"ostream", "std::OutStream"}, {"istream", "std::InStream"}, {"stringstream", "std::StringStream"}, {"ostringstream", "std::StringStream"},
    {"nullopt", "std::nullopt"}, {"count", "std::count"}, {"distance", "std::distance"}, {"max_element", "std::maxElement"}, {"min_element", "std::minElement"},
    {"nextafter", "std::nextafter"}, {"rbegin", "std::rbegin"}, {"rend", "std::rend"}, {"unique", "std::unique"}, {"is_class_v", "std::isClass"},
    {"is_convertible_v", "std::isConvertible"}, {"is_null_pointer_v", "std::isNullPointer"}, {"back_inserter", "std::backInserter"},
    {"is_void_v", "std::isVoid"}, {"is_function_v", "std::isFunction"}, {"invoke", "std::invoke"}, {"apply", "std::apply"}, {"tie", "std::tie"},
    {"ignore", "std::ignore"}, {"index_sequence", "std::IndexSequence"}, {"make_index_sequence", "std::MakeIndexSequence"},
    {"index_sequence_for", "std::IndexSequenceFor"}, {"byte", "u8"},
    {"int8_t", "int8_t"}, {"int16_t", "int16_t"}, {"int32_t", "int32_t"}, {"int64_t", "int64_t"}, {"uint8_t", "uint8_t"},
    {"uint16_t", "uint16_t"}, {"uint32_t", "uint32_t"}, {"uint64_t", "uint64_t"}, {"intptr_t", "intptr_t"}, {"uintptr_t", "uintptr_t"},
    {"ptrdiff_t", "ptrdiff_t"}, {"fabs", "std::fabs"}, {"fmod", "std::fmod"}, {"log", "std::log"}, {"exp", "std::exp"}, {"sin", "std::sin"}, {"cos", "std::cos"},
    {"atan2", "std::atan2"}, {"isfinite", "std::isfinite"}, {"signbit", "std::signbit"}, {"trunc", "std::trunc"}, {"lround", "std::lround"},
    {"scoped_lock", "std::ScopedLock"}, {"true_type", "std::TrueType"}, {"false_type", "std::FalseType"}, {"bad_alloc", "std::BadAlloc"},
    {"time_t", "::time_t"}, {"time", "::time"}, {"tm", "::tm"}, {"localtime", "::localtime"},
    {"uncaught_exceptions", "std::uncaught_exceptions"}, {"reverse_iterator", "std::ReverseIterator"},
    {"uninitialized_copy", "std::uninitializedCopy"}, {"visit", "std::visit"},
    // --- batch 2: remaining unmapped names from Factorio ---
    // C library functions → global
    {"_Exit", "::_Exit"}, {"exit", "::exit"}, {"printf", "::printf"}, {"signal", "::signal"},
    {"getenv", "std::getenv"}, {"malloc", "std::malloc"}, {"free", "std::free"}, {"memcmp", "std::memcmp"},
    {"strcpy", "::strcpy"}, {"strstr", "::strstr"}, {"qsort", "::qsort"},
    // math → global
    {"acos", "::acos"}, {"atan", "::atan"}, {"hypot", "::hypot"}, {"log2", "::log2"},
    {"log10", "::log10"}, {"modf", "::modf"}, {"isnormal", "::isnormal"},
    {"nextafterf", "std::nextafterf"},
    // time → global
    {"gmtime", "::gmtime"}, {"strftime", "::strftime"},
    // string conversion → global
    {"stoi", "std::stoi"}, {"stod", "std::stod"}, {"stoul", "std::stoul"}, {"stoull", "std::stoull"}, {"stof", "std::stof"}, {"stoll", "std::stoll"},
    {"iterator_traits", "std::IteratorTraits"}, {"make_move_iterator", "std::makeMoveIterator"},
    {"to_wstring", "std::toWString"}, {"getline", "std::getline"},
    // algorithms → global (camelCase)
    {"adjacent_find", "std::adjacentFind"}, {"copy_backward", "std::copyBackward"},
    {"copy_n", "std::copyN"}, {"equal", "std::equal"}, {"fill_n", "std::fillN"},
    {"generate_n", "std::generateN"}, {"is_sorted", "std::isSorted"},
    {"iter_swap", "std::iterSwap"}, {"lexicographical_compare", "std::lexicographicalCompare"},
    {"merge", "std::merge"}, {"move_backward", "std::moveBackward"},
    {"next", "std::next"}, {"prev", "std::prev"}, {"next_permutation", "std::nextPermutation"},
    {"for_each", "std::forEach"}, {"find_if_not", "std::findIfNot"}, {"copy_if", "std::copyIf"}, {"replace_if", "std::replaceIf"},
    {"binary_search", "std::binarySearch"}, {"equal_range", "std::equalRange"}, {"is_sorted_until", "std::isSortedUntil"},
    {"generate", "std::generate"}, {"search", "std::search"}, {"find_end", "std::findEnd"},
    {"nth_element", "std::nthElement"}, {"rotate", "std::rotate"},
    {"set_difference", "std::setDifference"}, {"set_intersection", "std::setIntersection"},
    {"destroy", "std::destroy"}, {"uninitialized_default_construct", "std::uninitializedDefaultConstruct"},
    {"uninitialized_move", "std::uninitializedMove"},
    {"uninitialized_value_construct", "std::uninitializedValueConstruct"},
    {"make_reverse_iterator", "std::makeReverseIterator"},
    // containers and data structures
    {"bitset", "std::Bitset"}, {"stack", "std::Stack"}, {"priority_queue", "std::PriorityQueue"},
    {"forward_list", "std::ForwardList"}, {"multimap", "std::MultiMap"}, {"multiset", "std::MultiSet"},
    // concurrency
    {"atomic_bool", "std::Atomic<bool>"}, {"atomic_size_t", "std::Atomic<size_t>"},
    {"atomic_uint8_t", "std::Atomic<u8>"}, {"atomic_uint16_t", "std::Atomic<u16>"}, {"atomic_uint32_t", "std::Atomic<u32>"},
    {"atomic_uint64_t", "std::Atomic<u64>"}, {"atomic_int8_t", "std::Atomic<i8>"}, {"atomic_int16_t", "std::Atomic<i16>"},
    {"atomic_int32_t", "std::Atomic<i32>"}, {"atomic_int64_t", "std::Atomic<i64>"}, {"atomic_load", "std::atomicLoad"},
    {"atomic_store", "std::atomicStore"}, {"atomic_exchange", "std::atomicExchange"}, {"atomic_is_lock_free", "std::atomicIsLockFree"},
    {"atomic_fetch_add", "std::atomicFetchAdd"}, {"atomic_fetch_sub", "std::atomicFetchSub"}, {"atomic_fetch_and", "std::atomicFetchAnd"},
    {"atomic_fetch_or", "std::atomicFetchOr"}, {"atomic_fetch_xor", "std::atomicFetchXor"},
    {"async", "std::async"}, {"future", "std::Future"}, {"shared_future", "std::SharedFuture"},
    {"promise", "std::Promise"}, {"future_status", "std::FutureStatus"}, {"launch", "std::Launch"},
    {"this_thread", "std::thisThread"}, {"recursive_mutex", "std::RecursiveMutex"}, {"shared_mutex", "std::SharedMutex"},
    {"shared_lock", "std::SharedLock"}, {"cv_status", "std::CvStatus"}, {"defer_lock", "std::deferLock"}, {"try_to_lock", "std::tryToLock"},
    {"once_flag", "std::OnceFlag"}, {"call_once", "std::callOnce"},
    {"adopt_lock", "std::adoptLock"}, {"defer_lock_t", "std::DeferLock"}, {"try_to_lock_t", "std::TryToLock"}, {"adopt_lock_t", "std::AdoptLock"},
    // type traits
    {"source_location", "std::CallerLocation"},
    {"type_info", "std::TypeInfo"}, {"nullopt_t", "std::NulloptType"},
    {"is_abstract_v", "std::isAbstract"}, {"is_final_v", "std::isFinal"},
    {"is_polymorphic_v", "std::isPolymorphic"}, {"is_class_v", "std::isClass"},
    {"is_move_assignable_v", "std::isMoveAssignable"},
    {"is_move_constructible_v", "std::isMoveConstructible"},
    {"is_nothrow_move_assignable_v", "std::isNothrowMoveAssignable"},
    {"is_nothrow_move_constructible_v", "std::isNothrowMoveConstructible"},
    {"is_trivially_move_assignable_v", "std::isTriviallyMoveAssignable"},
    {"is_trivially_move_constructible_v", "std::isTriviallyMoveConstructible"},
    {"is_invocable_v", "std::isInvocable"}, {"is_invocable_r_v", "std::isInvocableR"},
    {"is_copy_constructible_v", "std::isCopyConstructible"}, {"is_copy_assignable_v", "std::isCopyAssignable"},
    {"is_member_pointer_v", "std::isMemberPointer"}, {"is_member_function_pointer_v", "std::isMemberFunctionPointer"},
    {"is_member_object_pointer_v", "std::isMemberObjectPointer"},
    {"alignment_of_v", "std::alignmentOf"},
    {"add_const_t", "std::AddConst"}, {"add_lvalue_reference_t", "std::AddLvalueReference"},
    {"remove_cv", "std::RemoveCv"}, {"is_const", "std::IsConst"}, {"is_same", "std::IsSame"}, {"is_constructible", "std::IsConstructible"}, {"is_assignable", "std::IsAssignable"}, {"is_assignable_v", "std::isAssignable"}, {"invoke_result_t", "std::InvokeResult"},
    {"make_unsigned_t", "std::MakeUnsigned"}, {"conditional", "std::Conditional"},
    {"enable_if", "std::EnableIf"}, {"void_t", "std::VoidT"},
    {"bool_constant", "std::BoolConstant"}, {"integral_constant", "std::IntegralConstant"},
    {"enable_shared_from_this", "std::EnableSharedFromThis"}, {"bad_weak_ptr", "std::BadWeakPtr"},
    {"bad_optional_access", "std::BadOptionalAccess"}, {"bad_function_call", "std::BadFunctionCall"},
    // variant helpers
    {"holds_alternative", "std::holdsAlternative"}, {"get_if", "std::getIf"},
    {"in_place_index", "std::inPlaceIndex"}, {"in_place_type_t", "std::InPlaceType"},
    {"variant_alternative_t", "std::VariantAlternative"}, {"variant_size_v", "std::variantSize"},
    // tuple helpers
    {"forward_as_tuple", "std::forwardAsTuple"}, {"tuple_size_v", "std::tupleSize"}, {"tuple_size", "std::TupleSize"}, {"tuple_element", "std::TupleElement"},
    {"piecewise_construct", "std::piecewiseConstruct"},
    // iterator tags
    {"input_iterator_tag", "std::InputIteratorTag"},
    {"forward_iterator_tag", "std::ForwardIteratorTag"},
    {"bidirectional_iterator_tag", "std::BidirectionalIteratorTag"},
    {"random_access_iterator_tag", "std::RandomAccessIteratorTag"},
    // misc
    {"greater", "std::Greater"}, {"greater_equal", "std::GreaterEqual"},
    {"as_const", "std::asConst"}, {"to_address", "std::toAddress"},
    {"mem_fn", "std::memFn"}, {"move_iterator", "std::MoveIterator"},
    {"inserter", "std::inserter"}, {"back_inserter", "std::backInserter"},
    {"make_exception_ptr", "std::makeExceptionPtr"}, {"exception_ptr", "std::ExceptionPtr"}, {"rethrow_exception", "std::rethrowException"},
    {"set_terminate", "std::setTerminate"},
    {"make_unique_for_overwrite", "std::makeUniqueForOverwrite"},
    {"basic_string_view", "std::StringView"},
    {"istreambuf_iterator", "std::IstreambufIterator"},
    {"streamsize", "std::StreamSize"},
    // I/O
    {"cerr", "std::cerr"}, {"endl", "std::endl"}, {"ifstream", "std::InFileStream"},
    {"ofstream", "std::OutFileStream"},
    // random
    {"default_random_engine", "std::DefaultRandomEngine"},
    {"random_device", "std::RandomDevice"},
    {"uniform_int_distribution", "std::UniformIntDistribution"},
    // concepts
    {"convertible_to", "std::ConvertibleTo"}, {"equality_comparable", "std::EqualityComparable"},
    // misc C++
    {"sig_atomic_t", "::sig_atomic_t"}, {"isupper", "::isupper"},
    {"ratio", "std::Ratio"}, {"nano", "std::Nano"}, {"micro", "std::Micro"}, {"milli", "std::Milli"}, {"centi", "std::Centi"}, {"deci", "std::Deci"}, {"kilo", "std::Kilo"}, {"mega", "std::Mega"},
    {"string_literals", "std::stringLiterals"},
    {"numbers", "std::Numbers"},
    {"filesystem", "std::filesystem"},
    {"error_code", "std::ErrorCode"}, {"errc", "std::Errc"},
    {"system_error", "std::SystemError"}, {"system_category", "std::systemCategory"}, {"generic_category", "std::genericCategory"},
    {"error_category", "std::ErrorCategory"}, {"make_error_code", "std::make_error_code"},
    {"length_error", "std::LengthError"}, {"overflow_error", "std::OverflowError"},
    {"codecvt_utf8", "std::CodecvtUtf8"}, {"wstring_convert", "std::WStringConvert"},
    {"milli", "std::Milli"}, {"throw_with_nested", "std::throw_with_nested"}, {"rotr", "std::rotr"}, {"lcm", "std::lcm"},
    // Unreal Engine's Core (2026-11-22)
    {"is_lvalue_reference_v", "std::isLvalueReference"}, {"is_rvalue_reference_v", "std::isRvalueReference"}, {"is_volatile_v", "std::isVolatile"},
    {"is_object_v", "std::isObject"}, {"is_scalar_v", "std::isScalar"}, {"is_empty_v", "std::isEmpty"},
    {"is_default_constructible_v", "std::isDefaultConstructible"}, {"add_volatile_t", "std::AddVolatile"},
    {"conjunction_v", "std::conjunction"}, {"disjunction_v", "std::disjunction"}, {"addressof", "std::addressOf"}, {"launder", "std::launder"},
    {"memory_order", "std::memory_order"}, {"memory_order_relaxed", "std::memory_order_relaxed"}, {"memory_order_consume", "std::memory_order_consume"},
    {"memory_order_acquire", "std::memory_order_acquire"}, {"memory_order_release", "std::memory_order_release"},
    {"memory_order_acq_rel", "std::memory_order_acq_rel"}, {"memory_order_seq_cst", "std::memory_order_seq_cst"},
    {"atomic_thread_fence", "std::atomicThreadFence"}, {"atomic_int", "std::Atomic<i32>"}, {"atomic_uint", "std::Atomic<u32>"},
    {"is_constant_evaluated", "std::isConstantEvaluated"}, {"common_type_t", "std::CommonType"},
    // Unreal Engine's Core (2026-11-29: TIsImplicitlyConstructible)
    {"is_aggregate_v", "std::isAggregate"}};


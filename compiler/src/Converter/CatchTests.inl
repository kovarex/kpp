// CatchTests.inl: Catch2's tests written as kpp's own (design.md 8.7). A file that includes Catch2's header
// (catch.hpp, or a catch2/ header of version 3) gets Catch2's macros with bodies of kpp's syntax, as the game's
// UnitTest++ ones get theirs (NativeTests.inl): CHECK is `check` (Catch2's goes on after a failure, as kpp's
// does), REQUIRE `require`. What a body cannot say alone it leaves as a mark, a call of a name no program has,
// which withCatchTestsResolved resolves once the file is written: a test's name (a string in Catch2, an
// identifier in kpp), SECTION (Catch2 runs a test once per section, the code outside sections and that
// section: a test of its own each), GENERATE (the rest of the test once per value: a loop over them) and
// INFO and CAPTURE (shown with a failed check after them in their scope: its message arguments). What it
// cannot resolve goes back to Catch2's macro, a compile error in kpp.

// Whether an include names Catch2's header: its single header (catch.hpp, catch_amalgamated.hpp) or one of
// version 3's (catch2/catch_test_macros.hpp, ...).
static bool isCatchHeader(const std::string& header)
{
  std::string base = header.substr(header.find_last_of('/') + 1);
  return base == "catch.hpp" || base == "catch_amalgamated.hpp" || header.rfind("catch2/", 0) == 0 ||
         header.find("/catch2/") != std::string::npos;
}

// Whether a file's text includes a header that isIt takes (isCatchHeader, GoogleTests.inl's isGoogleTestHeader), on an
// #include line.
static bool includesHeader(std::string_view text, bool (*isIt)(const std::string&))
{
  for (size_t at = 0; at < text.size();)
  {
    size_t end = text.find('\n', at);
    if (end == std::string_view::npos)
      end = text.size();
    std::string_view line = text.substr(at, end - at);
    at = end + 1;
    size_t k = line.find_first_not_of(" \t");
    if (k == std::string_view::npos || line[k] != '#')
      continue;
    k = line.find_first_not_of(" \t", k + 1);
    if (k == std::string_view::npos || line.compare(k, 7, "include") != 0)
      continue;
    size_t open = line.find_first_of("<\"", k + 7);
    size_t close = open == std::string_view::npos ? open : line.find_first_of(">\"", open + 1);
    if (close != std::string_view::npos && isIt(std::string(line.substr(open + 1, close - open - 1))))
      return true;
  }
  return false;
}

// Catch2's macros as kpp's syntax, by name: their parameters and body. REQUIRE_NOTHROW is its expression: an
// exception that leaves a test fails it and ends it, as a failed REQUIRE_NOTHROW does. The others of Catch2
// stay macros, compile errors in kpp.
static const std::map<std::string, std::pair<std::vector<std::string>, std::string>>& catchMacros()
{
  static const std::map<std::string, std::pair<std::vector<std::string>, std::string>> macros = []
  {
    std::map<std::string, std::pair<std::vector<std::string>, std::string>> m;
    std::string condition = std::string(1, nativeConditionOpen) + "__VA_ARGS__" + nativeConditionClose;
    std::string negated = std::string(1, nativeNegatedOpen) + "__VA_ARGS__" + nativeNegatedClose;
    std::string stream = std::string(1, nativeStreamOpen) + "__VA_ARGS__" + nativeStreamClose;
    m["TEST_CASE"] = {{"..."}, "test kpp_catch_test_mark(__VA_ARGS__)"};
    m["TEST_CASE_METHOD"] = {{"className", "..."}, "test kpp_catch_test_mark(__VA_ARGS__) : className"};
    m["SECTION"] = {{"..."}, "kpp_catch_section_mark(__VA_ARGS__)"};
    m["GENERATE"] = {{"..."}, "kpp_catch_generate_mark(__VA_ARGS__)"};
    m["INFO"] = {{"..."}, "kpp_catch_info_mark(" + stream + ")"};
    m["CAPTURE"] = {{"..."}, "kpp_catch_capture_mark(__VA_ARGS__)"};
    m["CHECK"] = {{"..."}, "check(" + condition + ")"};
    m["REQUIRE"] = {{"..."}, "require(" + condition + ")"};
    m["CHECK_FALSE"] = {{"..."}, "check(!" + negated + ")"};
    m["REQUIRE_FALSE"] = {{"..."}, "require(!" + negated + ")"};
    m["REQUIRE_NOTHROW"] = {{"..."}, "__VA_ARGS__"};
    m["REQUIRE_THROWS_AS"] = {{"expression", "..."}, "requireThrows<__VA_ARGS__>(expression)"};
    m["FAIL"] = {{"..."}, "fail(" + stream + ")"};
    return m;
  }();
  return macros;
}

// The identifier a Catch2 test's or section's name becomes (kpp's names are identifiers, design.md 8.7): its
// words, each from a capital, their letters, digits and underscores kept ("FlatSet - basic" is FlatSetBasic,
// "EncodedString::ReplaceParam - positive" EncodedStringReplaceParamPositive).
static std::string catchIdentifier(const std::string& name)
{
  std::string out;
  bool wordStart = true;
  for (char c : name)
    if (isalnum((unsigned char)c) || c == '_')
    {
      out += wordStart ? (char)toupper((unsigned char)c) : c;
      wordStart = false;
    }
    else
      wordStart = true;
  return out.empty() || isdigit((unsigned char)out[0]) ? "Test" + out : out;
}

namespace catchtests
{
  // A text and the same with comments and literals blanked (maskedForTestScan), offsets kept.
  struct Scanned
  {
    std::string text, masked;

    explicit Scanned(std::string t) : text(std::move(t)), masked(maskedForTestScan(text)) {}
  };

  // The bracket that closes the one at open, or npos.
  static size_t closing(const std::string& masked, size_t open)
  {
    int depth = 0;
    for (size_t k = open; k < masked.size(); ++k)
      if (masked[k] == '(' || masked[k] == '[' || masked[k] == '{')
        ++depth;
      else if ((masked[k] == ')' || masked[k] == ']' || masked[k] == '}') && --depth == 0)
        return k;
    return std::string::npos;
  }

  static std::string trimmed(const std::string& s)
  {
    size_t b = s.find_first_not_of(" \t\r\n"), e = s.find_last_not_of(" \t\r\n");
    return b == std::string::npos ? std::string() : s.substr(b, e + 1 - b);
  }

  // The arguments in the parentheses [open, close], split at their commas outside brackets.
  static std::vector<std::string> arguments(const Scanned& s, size_t open, size_t close)
  {
    std::vector<std::string> out;
    int depth = 0;
    size_t from = open + 1;
    for (size_t k = open + 1; k < close; ++k)
    {
      char c = s.masked[k];
      if (c == '(' || c == '[' || c == '{')
        ++depth;
      else if (c == ')' || c == ']' || c == '}')
        --depth;
      else if (c == ',' && depth == 0)
      {
        out.push_back(trimmed(s.text.substr(from, k - from)));
        from = k + 1;
      }
    }
    std::string last = trimmed(s.text.substr(from, close - from));
    if (!last.empty() || !out.empty())
      out.push_back(last);
    return out;
  }

  // The text of a string literal argument (`"a" "b"` joined, its escapes read), or nothing for another.
  static std::optional<std::string> stringValue(const std::string& argument)
  {
    std::string value;
    bool any = false;
    for (size_t k = 0; k < argument.size();)
    {
      if (isspace((unsigned char)argument[k]))
      {
        ++k;
        continue;
      }
      if (argument[k] != '"')
        return std::nullopt;
      any = true;
      for (++k; k < argument.size() && argument[k] != '"'; ++k)
      {
        if (argument[k] == '\\' && k + 1 < argument.size())
          ++k;
        value += argument[k];
      }
      if (k >= argument.size())
        return std::nullopt;
      ++k;
    }
    if (!any)
      return std::nullopt;
    return value;
  }

  static std::string quoted(const std::string& text)
  {
    std::string out = "\"";
    for (char c : text)
      out += c == '"' || c == '\\' ? std::string("\\") + c : std::string(1, c);
    return out + "\"";
  }

  // Whether a `return` stands in [from, to) outside the lambdas there: a lambda's ends the lambda (its
  // introducer is a `[` that follows no name, `)` or `]`, and its body the braces after it, its parameters and
  // specifiers).
  static bool returnsOutsideLambdas(const std::string& masked, size_t from, size_t to)
  {
    for (size_t k = from; k < to; ++k)
    {
      if (masked[k] == '[')
      {
        size_t before = k == 0 ? std::string::npos : masked.find_last_not_of(" \t\r\n", k - 1);
        bool introducer = before == std::string::npos || !(isIdentChar(masked[before]) || masked[before] == ')' || masked[before] == ']');
        size_t close = closing(masked, k);
        if (!introducer || close == std::string::npos || close >= to)
          continue;
        size_t j = masked.find_first_not_of(" \t\r\n", close + 1);
        if (j != std::string::npos && masked[j] == '(')
          if (j = closing(masked, j); j != std::string::npos)
            ++j;
        while (j != std::string::npos && j < to && !strchr("{;,)", masked[j]))
          ++j;
        if (j != std::string::npos && j < to && masked[j] == '{')
          if (size_t end = closing(masked, j); end != std::string::npos)
            k = end;
        continue;
      }
      if (masked.compare(k, 6, "return") == 0 && isBareWord(masked, k, 6))
        return true;
    }
    return false;
  }

  static size_t lineStart(const std::string& text, size_t at)
  {
    size_t newline = at == 0 ? std::string::npos : text.rfind('\n', at - 1);
    return newline == std::string::npos ? 0 : newline + 1;
  }

  // The blanks that start the line of offset at.
  static std::string indentationAt(const std::string& text, size_t at)
  {
    size_t start = lineStart(text, at);
    size_t end = text.find_first_not_of(" \t", start);
    return text.substr(start, (end == std::string::npos ? text.size() : end) - start);
  }

  // The text's lines with the indentation from at their start replaced by to (a line that starts otherwise
  // stays; a blank line is left empty).
  static std::string reindented(const std::string& text, const std::string& from, const std::string& to)
  {
    std::string out;
    for (size_t at = 0; at < text.size();)
    {
      size_t end = text.find('\n', at);
      end = end == std::string::npos ? text.size() : end + 1;
      std::string line = text.substr(at, end - at);
      if (line.find_first_not_of(" \t\r\n") == std::string::npos)
        out += line.back() == '\n' ? "\n" : "";
      else if (line.compare(0, from.size(), from) == 0)
        out += to + line.substr(from.size());
      else
        out += line;
      at = end;
    }
    return out;
  }

  // The whole lines from offset from to offset to (to's line left out), without the blank ones at the start
  // and the end.
  static std::string linesBetween(const std::string& text, size_t from, size_t to)
  {
    size_t start = text.find('\n', from);
    start = start == std::string::npos || start >= to ? from : start + 1;
    size_t end = lineStart(text, to);
    if (end <= start)
      return "";
    std::string lines = text.substr(start, end - start);
    while (!lines.empty())
    {
      size_t newline = lines.find('\n');
      if (newline == std::string::npos || lines.substr(0, newline).find_first_not_of(" \t\r") != std::string::npos)
        break;
      lines.erase(0, newline + 1);
    }
    while (!lines.empty())
    {
      size_t previous = lines.size() >= 2 ? lines.rfind('\n', lines.size() - 2) : std::string::npos;
      std::string last = previous == std::string::npos ? lines : lines.substr(previous + 1);
      if (last.find_first_not_of(" \t\r\n") != std::string::npos)
        break;
      lines.erase(previous == std::string::npos ? 0 : previous + 1);
    }
    return lines;
  }

  // A statement at the top of a body: [start, end), the end past its newline when only blanks follow it on
  // its line.
  struct Statement
  {
    size_t start = 0, end = 0;
  };

  // The statements at the top of the body whose braces are at open and close: each from its first character
  // to its `;` or its block's `}` (one whose block is followed by `else`, `while`, `catch`, `;`, `,` or `)`
  // goes on). Nothing when the braces do not close.
  static std::optional<std::vector<Statement>> topStatements(const Scanned& s, size_t open, size_t close)
  {
    std::vector<Statement> out;
    for (size_t k = open + 1;;)
    {
      k = s.masked.find_first_not_of(" \t\r\n", k);
      if (k == std::string::npos || k >= close)
        return out;
      Statement st;
      st.start = k;
      for (; k < close; ++k)
      {
        char c = s.masked[k];
        if (c == '(' || c == '[')
          k = closing(s.masked, k);
        else if (c == ';')
          break;
        else if (c == '{')
        {
          k = closing(s.masked, k);
          if (k == std::string::npos)
            return std::nullopt;
          size_t next = s.masked.find_first_not_of(" \t\r\n", k + 1);
          auto word = [&](const char* w)
          { return next != std::string::npos && s.masked.compare(next, strlen(w), w) == 0 && isBareWord(s.masked, next, strlen(w)); };
          if (next != std::string::npos && next < close &&
              (strchr(";,)", s.masked[next]) || word("else") || word("while") || word("catch")))
            continue;
          break;
        }
        if (k == std::string::npos)
          return std::nullopt;
      }
      if (k >= close)
        return std::nullopt;
      st.end = k + 1;
      size_t after = s.masked.find_first_not_of(" \t\r", st.end);
      if (after != std::string::npos && s.masked[after] == '\n')
        st.end = after + 1;
      out.push_back(st);
      k = st.end;
    }
  }

  // A statement that is a section: `kpp_catch_section_mark("name")` and a block.
  struct Section
  {
    size_t blockOpen = 0, blockClose = 0;
    std::string name;
  };

  static std::optional<Section> sectionOf(const Scanned& s, const Statement& st)
  {
    static const std::string mark = "kpp_catch_section_mark(";
    if (s.masked.compare(st.start, mark.size(), mark) != 0)
      return std::nullopt;
    size_t open = st.start + mark.size() - 1, close = closing(s.masked, open);
    if (close == std::string::npos)
      return std::nullopt;
    Section section;
    section.blockOpen = s.masked.find_first_not_of(" \t\r\n", close + 1);
    if (section.blockOpen == std::string::npos || s.masked[section.blockOpen] != '{')
      return std::nullopt;
    section.blockClose = closing(s.masked, section.blockOpen);
    std::vector<std::string> args = arguments(s, open, close);
    std::optional<std::string> name = args.empty() ? std::nullopt : stringValue(args[0]);
    if (section.blockClose == std::string::npos || section.blockClose >= st.end || !name)
      return std::nullopt;
    section.name = *name;
    return section;
  }

  // The names a statement at the top of a body declares, read as kpp's parser reads a statement, without name lookup
  // (design.md 22): a (qualified) name with its template arguments, `*`, `&`, `&&`, `^` and `const` after it, then the
  // declared name and what may follow one (`;`, `=`, `(`, `{`, `[`, `,`), and the names after its commas outside
  // brackets; `auto [a, b] = ...`; a local class's, enumeration's or alias's name. A name read that nothing declares
  // only keeps a section's block (sectionBodies); a name missed is the converted test's error, "declared twice".
  static std::vector<std::string> declaredNames(const Scanned& s, const Statement& st)
  {
    std::vector<std::string> tokens;
    for (size_t k = st.start; k < st.end;)
    {
      char c = s.masked[k];
      if (isspace((unsigned char)c))
      {
        ++k;
        continue;
      }
      size_t from = k;
      if (isIdentChar(c))
        while (k < st.end && isIdentChar(s.masked[k]))
          ++k;
      else if (k + 1 < st.end && (s.masked.compare(k, 2, "::") == 0 || s.masked.compare(k, 2, "&&") == 0))
        k += 2;
      else
        ++k;
      tokens.push_back(s.masked.substr(from, k - from));
    }
    auto name = [&](size_t i)
    {
      static const std::set<std::string> keywords = {"return", "throw", "delete", "goto", "case", "default", "if", "else", "for",
                                                      "while", "do", "switch", "try", "catch", "break", "continue", "new",
                                                      "this", "sizeof", "static_assert", "assert", "release_assert", "fallthrough",
                                                      "co_return", "co_yield", "co_await", "operator", "true", "false", "nullptr"};
      return i < tokens.size() && (isalpha((unsigned char)tokens[i][0]) || tokens[i][0] == '_') && !keywords.count(tokens[i]);
    };
    auto declares = [&](size_t i) { return i < tokens.size() && strchr(";=({[,", tokens[i][0]) && tokens[i].size() == 1; };
    size_t i = 0;
    static const std::set<std::string> specifiers = {"const", "static", "constexpr", "volatile", "thread_local", "mutable", "inline"};
    while (i < tokens.size() && specifiers.count(tokens[i]))
      ++i;
    if (i + 1 < tokens.size() && (tokens[i] == "struct" || tokens[i] == "class" || tokens[i] == "union" || tokens[i] == "enum"))
    {
      size_t at = i + 1 + (tokens[i] == "enum" && (tokens[i + 1] == "class" || tokens[i + 1] == "struct"));
      return name(at) ? std::vector<std::string>{tokens[at]} : std::vector<std::string>{};
    }
    if (i + 2 < tokens.size() && tokens[i] == "using" && name(i + 1) && tokens[i + 2] == "=")
      return {tokens[i + 1]};
    if (!name(i) || tokens[i] == "using")
      return {};
    // `auto [a, b] = ...` (`auto& [a, b]`, `const auto [a, b]`)
    size_t j = i + 1;
    while (j < tokens.size() && (tokens[j] == "&" || tokens[j] == "&&"))
      ++j;
    if (tokens[i] == "auto" && j < tokens.size() && tokens[j] == "[")
    {
      std::vector<std::string> out;
      for (++j; j < tokens.size() && tokens[j] != "]"; ++j)
        if (name(j))
          out.push_back(tokens[j]);
      return out;
    }
    // the type: a qualified name and its template arguments
    for (j = i + 1; j < tokens.size();)
      if (tokens[j] == "::" && name(j + 1))
        j += 2;
      else if (tokens[j] == "<")
      {
        int depth = 0;
        for (; j < tokens.size(); ++j)
          if (tokens[j] == "<")
            ++depth;
          else if (tokens[j] == ">" && --depth == 0)
            break;
        if (j == tokens.size())
          return {};
        ++j;
      }
      else
        break;
    // a declarator: `*`, `&`, `&&`, `^` and `const`, then its name; the next ones after the commas outside brackets
    std::vector<std::string> out;
    for (bool first = true;; first = false)
    {
      while (j < tokens.size() && (tokens[j] == "*" || tokens[j] == "&" || tokens[j] == "&&" || tokens[j] == "^" || tokens[j] == "const"))
        ++j;
      if (!name(j) || !declares(j + 1))
        return first ? std::vector<std::string>{} : out;
      out.push_back(tokens[j]);
      int depth = 0;
      for (++j; j < tokens.size() && !(depth == 0 && tokens[j] == ","); ++j)
        if (tokens[j] == "(" || tokens[j] == "[" || tokens[j] == "{")
          ++depth;
        else if (tokens[j] == ")" || tokens[j] == "]" || tokens[j] == "}")
          --depth;
      if (j == tokens.size())
        return out;
      ++j;
    }
  }

  // The test's body (its braces at open and close) once for each section at its top, with the section's
  // name: the statements outside sections and that section's, in their order (Catch2 runs the test once per
  // section). The section's statements take its place, or its block where statements outside sections follow
  // it. The body alone when it has no section; nothing when a section stands elsewhere than at its top.
  static std::optional<std::vector<std::pair<std::string, std::string>>> sectionBodies(const Scanned& s, size_t open, size_t close)
  {
    size_t marks = 0;
    for (size_t at = s.masked.find("kpp_catch_section_mark(", open); at != std::string::npos && at < close;
         at = s.masked.find("kpp_catch_section_mark(", at + 1))
      ++marks;
    if (marks == 0)
      return std::vector<std::pair<std::string, std::string>>{{"", s.text.substr(open, close + 1 - open)}};
    std::optional<std::vector<Statement>> statements = topStatements(s, open, close);
    if (!statements || statements->empty())
      return std::nullopt;
    std::vector<std::optional<Section>> sections;
    for (const Statement& st : *statements)
      sections.push_back(sectionOf(s, st));
    if ((size_t)std::count_if(sections.begin(), sections.end(), [](const std::optional<Section>& x) { return x.has_value(); }) != marks)
      return std::nullopt;
    // (what stands before each statement: the first's from the body's `{`, so that it follows the brace
    // whichever statement comes first)
    auto before = [&](size_t k) { return k == 0 ? s.text.substr(open + 1, (*statements)[0].start - open - 1) : s.text.substr((*statements)[k - 1].end, (*statements)[k].start - (*statements)[k - 1].end); };
    std::vector<std::pair<std::string, std::string>> out;
    for (size_t chosen = 0; chosen < statements->size(); ++chosen)
    {
      if (!sections[chosen])
        continue;
      std::string body = "{";
      bool first = true;
      for (size_t k = 0; k < statements->size(); ++k)
      {
        if (sections[k] && k != chosen)
          continue;
        const Statement& st = (*statements)[k];
        body += first ? before(0) : before(k);
        first = false;
        if (k != chosen)
        {
          body += s.text.substr(st.start, st.end - st.start);
          continue;
        }
        const Section& section = *sections[k];
        bool last = true;
        for (size_t j = k + 1; j < statements->size(); ++j)
          last = last && sections[j].has_value();
        // (one level out it would declare a name a second time where a statement outside sections declares it, which
        // in C++ the section's block hides: that block stays)
        bool clash = false;
        std::optional<std::vector<Statement>> own = topStatements(s, section.blockOpen, section.blockClose);
        if (last && own)
        {
          std::set<std::string> outside;
          for (size_t j = 0; j < statements->size(); ++j)
            if (!sections[j])
              for (std::string& declared : declaredNames(s, (*statements)[j]))
                outside.insert(std::move(declared));
          for (const Statement& ownStatement : *own)
            for (const std::string& declared : declaredNames(s, ownStatement))
              clash = clash || outside.count(declared);
        }
        if (!last || !own || clash)
        {
          body += s.text.substr(section.blockOpen, st.end - section.blockOpen);
          continue;
        }
        // (its statements one level out, the first in the section's place)
        std::string indent = indentationAt(s.text, st.start);
        std::string lines = linesBetween(s.text, section.blockOpen, section.blockClose);
        size_t firstLine = lines.find_first_not_of(" \t\r\n");
        if (firstLine == std::string::npos)
          continue;
        std::string inner = indentationAt(lines, firstLine);
        if (inner.size() > indent.size() && inner.compare(0, indent.size(), indent) == 0)
          lines = reindented(lines, inner, indent);
        while (!body.empty() && (body.back() == ' ' || body.back() == '\t'))
          body.pop_back();
        body += lines;
      }
      body += s.text.substr(statements->back().end, close + 1 - statements->back().end);
      out.push_back({sections[chosen]->name, body});
    }
    return out;
  }

  // The range a GENERATE's arguments give, as a range for's: from_range(std::begin(x), std::end(x)) and
  // from_range(x) are x, values({a, b}) and a, b are {a, b}. Nothing for Catch2's other generators.
  static std::optional<std::string> generatedRange(const std::vector<std::string>& args)
  {
    auto callOf = [](const std::string& arg, const char* name) -> std::optional<std::string>
    {
      size_t length = strlen(name);
      if (arg.compare(0, length, name) != 0 || arg.size() <= length || arg[length] != '(' || arg.back() != ')')
        return std::nullopt;
      Scanned s(arg);
      if (closing(s.masked, length) != arg.size() - 1)
        return std::nullopt;
      return arg.substr(length + 1, arg.size() - length - 2);
    };
    static const char* generators[] = {"range", "values", "from_range", "take", "filter", "map", "chunk", "random", "table", "as", "repeat", "value"};
    if (args.size() == 1)
    {
      if (std::optional<std::string> inner = callOf(args[0], "from_range"))
      {
        Scanned s("(" + *inner + ")");
        std::vector<std::string> ends = arguments(s, 0, s.text.size() - 1);
        if (ends.size() == 1)
          return ends[0];
        if (ends.size() != 2)
          return std::nullopt;
        for (auto [begin, end] : {std::pair("std::begin", "std::end"), std::pair("std::cbegin", "std::cend"), std::pair("begin", "end")})
        {
          std::optional<std::string> from = callOf(ends[0], begin), to = callOf(ends[1], end);
          if (from && to && trimmed(*from) == trimmed(*to))
            return trimmed(*from);
        }
        for (auto [begin, end] : {std::pair(".begin()", ".end()"), std::pair("->begin()", "->end()")})
          if (ends[0].size() > strlen(begin) && ends[1].size() > strlen(end) && ends[0].compare(ends[0].size() - strlen(begin), strlen(begin), begin) == 0 &&
              ends[1].compare(ends[1].size() - strlen(end), strlen(end), end) == 0 &&
              ends[0].substr(0, ends[0].size() - strlen(begin)) == ends[1].substr(0, ends[1].size() - strlen(end)))
            return std::string(begin[0] == '-' ? "*" : "") + ends[0].substr(0, ends[0].size() - strlen(begin));
        return std::nullopt;
      }
      if (std::optional<std::string> inner = callOf(args[0], "values"))
        return !trimmed(*inner).empty() && trimmed(*inner).front() == '{' ? std::optional<std::string>(trimmed(*inner)) : std::nullopt;
    }
    std::string list;
    for (const std::string& arg : args)
    {
      for (const char* generator : generators)
        if (arg.compare(0, strlen(generator), generator) == 0 && arg.size() > strlen(generator) && strchr("(<", arg[strlen(generator)]))
          return std::nullopt;
      list += (list.empty() ? "" : ", ") + arg;
    }
    return args.empty() ? std::nullopt : std::optional<std::string>("{" + list + "}");
  }

  // The body with its GENERATEs at its top (`T x = GENERATE(...);`) as loops over their values around the
  // statements after them (Catch2 runs the rest of the test once per value), indented one level more:
  // testIndent is the test's line's. The body as it is without one; nothing when one stands elsewhere, has
  // generators kpp has no loop for, or a `return` outside a lambda follows it (which would end the loop, not one
  // run).
  static std::optional<std::string> generateLoops(const std::string& body, const std::string& testIndent)
  {
    static const std::string mark = "kpp_catch_generate_mark(";
    Scanned s(body);
    size_t at = s.masked.find(mark);
    if (at == std::string::npos)
      return body;
    size_t close = s.text.size() - 1;
    std::optional<std::vector<Statement>> statements = topStatements(s, 0, close);
    if (!statements)
      return std::nullopt;
    for (const Statement& st : *statements)
    {
      if (at < st.start || at >= st.end)
        continue;
      // `DECLARATION = mark(...);`
      size_t equals = std::string::npos;
      for (size_t k = st.start; k < at; ++k)
        if (s.masked[k] == '(' || s.masked[k] == '[' || s.masked[k] == '{')
          return std::nullopt;
        else if (s.masked[k] == '=' && s.masked[k + 1] != '=' && (k == 0 || !strchr("=!<>", s.masked[k - 1])))
          equals = k;
      size_t open = at + mark.size() - 1, markClose = closing(s.masked, open);
      size_t semicolon = markClose == std::string::npos ? markClose : s.masked.find_first_not_of(" \t\r\n", markClose + 1);
      if (equals == std::string::npos || s.masked.find_first_not_of(" \t\r\n", equals + 1) != at || semicolon == std::string::npos ||
          s.masked[semicolon] != ';' || returnsOutsideLambdas(s.masked, st.end, close))
        return std::nullopt;
      std::optional<std::string> range = generatedRange(arguments(s, open, markClose));
      if (!range)
        return std::nullopt;
      std::string declaration = trimmed(s.text.substr(st.start, equals - st.start));
      std::string indent = indentationAt(s.text, st.start);
      std::string unit = indent.size() > testIndent.size() && indent.compare(0, testIndent.size(), testIndent) == 0 ? indent.substr(testIndent.size()) : "  ";
      std::string rest = linesBetween(s.text, semicolon, close);
      std::optional<std::string> inner = generateLoops("{\n" + rest + indent + "}", testIndent + unit);
      if (!inner)
        return std::nullopt;
      std::string loop = "for (" + declaration + " : " + *range + ")\n" + indent + "{\n" + reindented(inner->substr(2, inner->size() - 2 - indent.size() - 1), "", unit) + indent + "}\n";
      return s.text.substr(0, st.start) + loop + s.text.substr(lineStart(s.text, close));
    }
    return std::nullopt;
  }

  // INFO's and CAPTURE's messages in the checks after them in their scope (Catch2 shows them with a failed
  // assertion there): each check's, require's and fail's message arguments, `; ` between messages
  // (`check(a == b, "x := ", x, "; y := ", y)`). The marks go.
  static std::string withMessagesResolved(std::string text, Counts& counts)
  {
    Scanned s(text);
    struct Message
    {
      size_t start = 0, end = 0, scopeEnd = 0;
      std::vector<std::string> pieces; // the first a string literal when it is CAPTURE's name
      bool capture = false;
    };
    std::vector<Message> messages;
    for (const char* mark : {"kpp_catch_info_mark(", "kpp_catch_capture_mark("})
      for (size_t at = s.masked.find(mark); at != std::string::npos; at = s.masked.find(mark, at + 1))
      {
        size_t open = at + strlen(mark) - 1, close = closing(s.masked, open);
        size_t semicolon = close == std::string::npos ? close : s.masked.find_first_not_of(" \t\r\n", close + 1);
        if (!isBareWord(s.masked, at, strlen(mark) - 1) || semicolon == std::string::npos || s.masked[semicolon] != ';')
          continue;
        Message m;
        m.start = at;
        m.end = semicolon + 1;
        m.capture = strcmp(mark, "kpp_catch_capture_mark(") == 0;
        int depth = 0;
        for (m.scopeEnd = m.end; m.scopeEnd < s.masked.size(); ++m.scopeEnd)
          if (s.masked[m.scopeEnd] == '{')
            ++depth;
          else if (s.masked[m.scopeEnd] == '}' && depth-- == 0)
            break;
        for (const std::string& arg : arguments(s, open, close))
          if (m.capture)
          {
            m.pieces.push_back(quoted(arg + " := "));
            m.pieces.push_back(arg);
          }
          else
            m.pieces.push_back(arg);
        if (!m.pieces.empty())
          messages.push_back(std::move(m));
      }
    std::sort(messages.begin(), messages.end(), [](const Message& a, const Message& b) { return a.start < b.start; });
    std::vector<std::pair<size_t, std::string>> edits; // an insertion at an offset; a removal is {offset, "\x01" + length}
    for (const char* word : {"check(", "require(", "fail("})
      for (size_t at = s.masked.find(word); at != std::string::npos; at = s.masked.find(word, at + 1))
      {
        size_t length = strlen(word) - 1, open = at + length, close = closing(s.masked, open);
        if (!isBareWord(s.masked, at, length) || close == std::string::npos)
          continue;
        // (fail's arguments are all its message; check's and require's after the condition)
        size_t given = arguments(s, open, close).size();
        bool fail = word[0] == 'f', any = fail ? given > 0 : given > 1, comma = !fail || given > 0;
        std::string added;
        for (const Message& m : messages)
        {
          if (m.end > at || at >= m.scopeEnd)
            continue;
          for (size_t p = 0; p < m.pieces.size(); ++p)
          {
            std::string piece = m.pieces[p];
            if (p == 0 && any && m.capture)
              piece.insert(1, "; ");
            else if (p == 0 && any)
              added += ", \"; \"";
            added += (added.empty() && !comma ? "" : ", ") + piece;
          }
          any = true;
        }
        if (!added.empty())
          edits.push_back({close, added});
      }
    for (const Message& m : messages)
    {
      // (the statement, and its line when nothing else stands on it)
      size_t from = m.start, to = m.end;
      size_t start = lineStart(s.text, m.start), after = s.text.find_first_not_of(" \t\r", m.end);
      if (s.text.find_first_not_of(" \t", start) == m.start && (after == std::string::npos || s.text[after] == '\n'))
      {
        from = start;
        to = after == std::string::npos ? s.text.size() : after + 1;
      }
      edits.push_back({from, "\x01" + std::to_string(to - from)});
      counts.add(m.capture ? "Catch2 CAPTUREs written as their checks' messages" : "Catch2 INFOs written as their checks' messages");
    }
    std::sort(edits.begin(), edits.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& [at, edit] : edits)
      if (!edit.empty() && edit[0] == '\x01')
        text.erase(at, std::stoul(edit.substr(1)));
      else
        text.insert(at, edit);
    return text;
  }
}

// The marks of Catch2's macros in a written file resolved (see the top): each test's name an identifier, unique
// in the file; a test with sections a test per section, named `Test_Section`; its GENERATEs loops; INFO and
// CAPTURE its checks' messages. A test whose name is no string, or that Catch2 hides or expects to fail (a tag
// `[.]`, `[.name]`, `[!hide]`, `[!shouldfail]`, `[!mayfail]`), stays TEST_CASE; a mark left goes back to its
// macro.
static std::string withCatchTestsResolved(std::string text, Counts& counts)
{
  using namespace catchtests;
  static const std::string testMark = "test kpp_catch_test_mark(";
  if (text.find("kpp_catch_") == std::string::npos)
    return text;
  struct Test
  {
    size_t at = 0, close = 0, bodyOpen = 0, bodyClose = 0;
    std::vector<std::string> args;
    std::string header, fixture, name; // header: what stands between the mark and the body
    bool kept = false;
  };
  std::vector<Test> tests;
  std::set<std::string> used;
  {
    Scanned s(text);
    for (size_t at = s.masked.find(testMark); at != std::string::npos; at = s.masked.find(testMark, at + 1))
    {
      Test t;
      t.at = at;
      size_t open = at + testMark.size() - 1;
      t.close = closing(s.masked, open);
      t.bodyOpen = t.close == std::string::npos ? t.close : s.masked.find('{', t.close);
      t.bodyClose = t.bodyOpen == std::string::npos ? t.bodyOpen : closing(s.masked, t.bodyOpen);
      if (!isBareWord(s.masked, at, 4) || t.bodyClose == std::string::npos)
        continue;
      t.args = arguments(s, open, t.close);
      t.header = s.text.substr(t.close + 1, t.bodyOpen - t.close - 1);
      std::string afterMark = trimmed(t.header);
      if (!afterMark.empty() && afterMark[0] == ':')
        t.fixture = trimmed(afterMark.substr(1));
      std::optional<std::string> name = t.args.empty() ? std::optional<std::string>("") : stringValue(t.args[0]);
      std::optional<std::string> tags = t.args.size() < 2 ? std::optional<std::string>("") : stringValue(t.args[1]);
      std::string why;
      if (!name || !tags || t.args.size() > 2)
        why = "a name or tags that are no string literal";
      for (size_t tag = tags ? tags->find('[') : std::string::npos; tag != std::string::npos; tag = tags->find('[', tag + 1))
      {
        std::string value = tags->substr(tag + 1, tags->find(']', tag) - tag - 1);
        if (value.empty() || value[0] == '.' || value == "!hide" || value == "!shouldfail" || value == "!mayfail")
          why = "a hidden test or one expected to fail ([" + value + "])";
        else
          counts.add("Catch2 tags left out (kpp's tests have none)");
      }
      if (!why.empty())
      {
        t.kept = true;
        counts.add("Catch2 tests left as TEST_CASE: " + why);
      }
      else
      {
        std::string base = catchIdentifier(*name);
        t.name = base;
        for (int n = 2; used.count(t.name); ++n)
          t.name = base + std::to_string(n);
        used.insert(t.name);
      }
      tests.push_back(std::move(t));
      at = tests.back().bodyClose;
    }
  }
  // (from the last: a test's text changes the offsets after it)
  for (auto t = tests.rbegin(); t != tests.rend(); ++t)
  {
    std::string joinedArgs;
    for (const std::string& arg : t->args)
      joinedArgs += (joinedArgs.empty() ? "" : ", ") + arg;
    if (t->kept)
    {
      std::string macro = t->fixture.empty() ? "TEST_CASE(" + joinedArgs + ")" : "TEST_CASE_METHOD(" + t->fixture + (joinedArgs.empty() ? "" : ", ") + joinedArgs + ")";
      bool apart = !t->header.empty() && (t->header.back() == '\n' || t->header.back() == ' ');
      text.replace(t->at, t->bodyOpen - t->at, macro + (apart ? std::string(1, t->header.back()) : ""));
      continue;
    }
    Scanned s(text);
    std::string indent = indentationAt(text, t->at);
    std::optional<std::vector<std::pair<std::string, std::string>>> bodies = sectionBodies(s, t->bodyOpen, t->bodyClose);
    if (!bodies)
    {
      counts.add("Catch2 sections left as SECTION: one inside another, or not a statement of its test");
      bodies = std::vector<std::pair<std::string, std::string>>{{"", text.substr(t->bodyOpen, t->bodyClose + 1 - t->bodyOpen)}};
    }
    std::string written;
    for (const auto& [section, body] : *bodies)
    {
      std::string name = t->name;
      if (bodies->size() > 1 || !section.empty())
      {
        std::string base = t->name + "_" + catchIdentifier(section);
        name = base;
        for (int n = 2; used.count(name); ++n)
          name = base + std::to_string(n);
        used.insert(name);
        counts.add("Catch2 sections written as tests of their own");
      }
      std::optional<std::string> looped = generateLoops(body, indent);
      if (!looped)
        counts.add("Catch2 GENERATEs left as GENERATE: not `T x = GENERATE(...);` at the top of the test, a generator with no loop, or a return after it");
      else if (*looped != body)
        counts.add("Catch2 GENERATEs written as a loop over the values");
      written += (written.empty() ? "" : "\n\n" + indent) + "test " + name + t->header + (looped ? *looped : body);
    }
    counts.add("Catch2 tests written as kpp tests");
    text.replace(t->at, t->bodyClose + 1 - t->at, written);
  }
  text = withMessagesResolved(std::move(text), counts);
  static const std::pair<const char*, const char*> marks[] = {{"test kpp_catch_test_mark(", "TEST_CASE("},
                                                              {"kpp_catch_section_mark(", "SECTION("},
                                                              {"kpp_catch_generate_mark(", "GENERATE("},
                                                              {"kpp_catch_info_mark(", "INFO("},
                                                              {"kpp_catch_capture_mark(", "CAPTURE("}};
  for (const auto& [mark, macro] : marks)
    for (size_t at = text.find(mark); at != std::string::npos; at = text.find(mark, at))
      text.replace(at, strlen(mark), macro);
  return text;
}

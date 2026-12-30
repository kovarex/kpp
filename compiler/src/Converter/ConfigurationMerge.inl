// ConfigurationMerge.inl: the configurations made one (--convert-merge).
// Part of convert.cpp, included where it stood (a file of its own since 2026-11-05, moved without a change).

void setConvertRelease()
{
  convertRelease = true;
}

void setConvertFinal()
{
  convertRelease = true;
  convertFinal = true;
}

void setConvertMarks()
{
  convertMarks = true;
}

void setConvertNativeTests()
{
  convertNativeTests = true;
}

void setConvertGameDefines()
{
  convertGameDefines = true;
}

bool setConvertFmtVersion(const std::string& version)
{
  if (version.empty() || version.size() > 3 || version.find_first_not_of("0123456789") != std::string::npos)
    return false;
  int major = std::stoi(version);
  if (major < 11)
    return false;
  convertFmtVersion = major;
  return true;
}

bool setConvertPlatform(const std::string& platform)
{
  // (mac: macOS, a POSIX platform as Linux and FreeBSD are, with its own C headers' macros: FileConverterTokens'
  // memberMacros, Preprocessor's macArgumentMacros)
  if (platform != "windows" && platform != "linux" && platform != "freebsd" && platform != "mac")
    return false;
  convertPlatform = platform;
  return true;
}

bool setConvertDefine(const std::string& name, bool defined)
{
  if (name.empty() || !(isalpha((unsigned char)name[0]) || name[0] == '_'))
    return false;
  for (char c : name)
    if (!(isalnum((unsigned char)c) || c == '_'))
      return false;
  (defined ? convertDefined : convertUndefined).push_back(name);
  return true;
}

bool setConvertPredefines(const std::filesystem::path& file)
{
  std::string text;
  if (!readFile(file, text))
    return false;
  // (clang's `-dM -E`: `#define NAME BODY` lines)
  for (size_t start = 0; start < text.size();)
  {
    size_t e = text.find('\n', start);
    if (e == std::string::npos)
      e = text.size();
    std::string line = text.substr(start, e - start);
    start = e + 1;
    while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
      line.pop_back();
    if (line.rfind("#define ", 0) != 0)
      continue;
    size_t nameEnd = line.find_first_of(" (", 8);
    std::string name = line.substr(8, nameEnd == std::string::npos ? std::string::npos : nameEnd - 8);
    if (nameEnd != std::string::npos && line[nameEnd] == '(')
      continue; // (a function-like one: none the #if lines test)
    convertPredefines[name] = nameEnd == std::string::npos ? "" : line.substr(nameEnd + 1);
  }
  return !convertPredefines.empty();
}

bool convertCharUnsigned() { return convertPredefines.count("__CHAR_UNSIGNED__") != 0; }

namespace
{
  // A converted text cut at its #if groups' marks (convertMarks): text parts, and groups of parts.
  struct MarkedPart
  {
    std::string text;              // a text part's text, without its marks' lines
    std::string group;             // a group's id (FILE:N); empty for a text part
    std::vector<MarkedPart> parts; // a group's contents
    bool openLine = false, closeLine = false; // a group's mark alone on its line (written back so: markedLike)
  };

  void addText(std::vector<MarkedPart>& parts, std::string_view text)
  {
    if (text.empty())
      return;
    if (!parts.empty() && parts.back().group.empty())
      parts.back().text += text;
    else
      parts.push_back({std::string(text), {}, {}});
  }

  // The parts from `at` to the end mark of `group`, or to the text's end for the whole text (group
  // ""). A mark alone on its line takes the line with it. A mark the conversion lost (an #if line
  // inside a macro's use, which the expansion replaced) is lost in both configurations alike: an end
  // mark without its start is left out, and one that closes an outer group ends the inner ones.
  bool parseMarked(const std::string& text, size_t& at, const std::string& group, std::vector<MarkedPart>& parts,
                   std::vector<std::string>& openGroups, bool* closeLine = nullptr)
  {
    static const std::string open = "/*kpp:if ", close = "/*kpp:endif ";
    for (;;)
    {
      size_t o = text.find(open, at), c = text.find(close, at);
      size_t mark = std::min(o, c);
      if (mark == std::string::npos)
      {
        addText(parts, std::string_view(text).substr(at));
        at = text.size();
        return true;
      }
      bool opening = mark == o;
      size_t idStart = mark + (opening ? open.size() : close.size());
      size_t end = text.find("*/", idStart);
      if (end == std::string::npos)
        return false;
      std::string id = text.substr(idStart, end - idStart);
      end += 2;
      size_t from = mark;
      while (from > at && (text[from - 1] == ' ' || text[from - 1] == '\t'))
        --from;
      size_t to = end;
      while (to < text.size() && (text[to] == ' ' || text[to] == '\t' || text[to] == '\r'))
        ++to;
      bool alone = (from == 0 || text[from - 1] == '\n') && (to == text.size() || text[to] == '\n');
      if (alone)
        to = std::min(to + 1, text.size());
      else
        from = mark, to = end;
      addText(parts, std::string_view(text).substr(at, from - at));
      if (!opening && id != group && std::find(openGroups.begin(), openGroups.end(), id) != openGroups.end())
      {
        at = from; // (the outer group's end: this one's was lost)
        return true;
      }
      at = to;
      if (!opening)
      {
        if (id == group)
        {
          if (closeLine)
            *closeLine = alone;
          return true;
        }
        continue; // (an end without its start)
      }
      MarkedPart g;
      g.group = id;
      g.openLine = alone;
      openGroups.push_back(id);
      bool nested = parseMarked(text, at, id, g.parts, openGroups, &g.closeLine);
      openGroups.pop_back();
      if (!nested)
        return false;
      parts.push_back(std::move(g));
    }
  }

  std::string flattened(const std::vector<MarkedPart>& parts)
  {
    std::string out;
    for (const MarkedPart& p : parts)
      out += p.group.empty() ? p.text : flattened(p.parts);
    return out;
  }

  struct MergeReport
  {
    size_t conditional = 0;
    size_t byAsserts = 0; // groups whose debug text is the release one with asserts (differsByAsserts)
    size_t when = 0; // declarations of one configuration written `when (config::debug)` (design.md 19)
    size_t perConfiguration = 0; // declarations whose initializer alone differs, `= config::debug ? a : b`
    size_t final = 0; // groups whose final text alone differs, written with config::finalRelease
    size_t allThree = 0; // groups whose three texts all differ (problems)
    std::map<std::string, std::string> choices; // "FILE GROUP" -> the configuration whose text both get
    std::set<std::string> chosen;
    std::vector<std::string> problems;
  };

  // The configuration constant a group's two texts are chosen by: config::debug between FastDebug's
  // (on) and Release's text, or config::finalRelease between FinalRelease's (on) and Release's (a
  // final build is never a debug one: BuildConstants.hpp's #error).
  struct MergeDimension
  {
    const char* on;      // the condition of the first text
    const char* off;     // of the second
    const char* onName;  // the configurations' names in problems
    const char* offName;
  };
  const MergeDimension debugDimension = {"config::debug", "!config::debug", "debug", "release"};
  const MergeDimension finalDimension = {"config::finalRelease", "!config::finalRelease", "final", "release"};
  // The platforms a group's two texts are chosen by (--convert-merge-platform): each platform named, so
  // that another one (macOS) has neither text and its build says so, never one of theirs. Windows'
  // and Linux's, or Linux's and FreeBSD's, or Windows' and those two's together (setMergePlatforms).
  std::string platformOn = "config::platform == Platform::Windows", platformOff = "config::platform == Platform::Linux";
  std::string platformOnName = "windows", platformOffName = "linux";
  MergeDimension platformDimension = {platformOn.c_str(), platformOff.c_str(), platformOnName.c_str(), platformOffName.c_str()};
  // --convert-merge-flag's: the two sides are builds of one platform, so a link of an if-else chain that one
  // variant alone has compiles in the others too, and is joined with the variant's condition as a
  // configuration's is (elseLinksWhen), not the whole if statement each variant's.
  bool mergingVariants = false;
  // FIRST and SECOND as `Windows` or `Linux,FreeBSD`: the conditions `config::platform ==
  // Platform::Linux || config::platform == Platform::FreeBSD` and the names `linux-freebsd`.
  void setMergePlatforms(const std::string& first, const std::string& second)
  {
    auto condition = [](const std::string& list, std::string& name)
    {
      std::string out;
      name.clear();
      // (a build variant's condition as it stands, --convert-merge-flag's `config::steam` or
      // `!config::steam`: its name `steam` or `no-steam`)
      if (list.find("config::") != std::string::npos)
      {
        name = (list[0] == '!' ? "no-" : "") + list.substr(list.find("config::") + 8);
        for (char& c : name)
          c = isalnum((unsigned char)c) || c == '-' ? char(tolower((unsigned char)c)) : '-';
        return list;
      }
      for (size_t at = 0; at <= list.size();)
      {
        size_t comma = std::min(list.find(',', at), list.size());
        std::string platform = list.substr(at, comma - at);
        out += (out.empty() ? "" : " || ") + std::string("config::platform == Platform::") + platform;
        std::string lower = platform;
        for (char& c : lower)
          c = char(tolower((unsigned char)c));
        name += (name.empty() ? "" : "-") + lower;
        at = comma + 1;
      }
      return out;
    };
    platformOn = condition(first, platformOnName);
    platformOff = condition(second, platformOffName);
    platformDimension = {platformOn.c_str(), platformOff.c_str(), platformOnName.c_str(), platformOffName.c_str()};
  }

  // A group's merged text with its marks again (--convert-merge-platform keeps them for convertMerge,
  // which makes the configurations one after): inline, so that they take no line of their own.
  // The marks around a group's (new) text as they stood: each alone on its line where it was, so
  // that --convert-merge-platform's output is cut as its input was (a configuration's text the same).
  std::string markedLike(const MarkedPart& g, const std::string& text)
  {
    return "/*kpp:if " + g.group + "*/" + (g.openLine ? "\n" : "") + text + "/*kpp:endif " + g.group + "*/" + (g.closeLine ? "\n" : "");
  }

  // A text's brackets that have no other end in it: how many of the code before it it closes, and how many of its own it
  // leaves open (`a(); } else { b();`: one of each).
  struct UnpairedBrackets
  {
    size_t closed = 0;
    size_t open = 0;
  };

  UnpairedBrackets unpairedBrackets(std::string_view text)
  {
    UnpairedBrackets unpaired;
    for (size_t k = 0; k < text.size(); ++k)
    {
      char c = text[k];
      if (size_t comment = commentEnd(text, k); comment != std::string_view::npos)
        k = comment - 1;
      else if (size_t literal = quotedEnd(text, k); literal != std::string_view::npos)
        k = literal - 1;
      else if (c == '(' || c == '[' || c == '{')
        ++unpaired.open;
      else if (c == ')' || c == ']' || c == '}')
      {
        if (unpaired.open)
          --unpaired.open;
        else
          ++unpaired.closed;
      }
    }
    return unpaired;
  }

  bool balanced(std::string_view text)
  {
    UnpairedBrackets unpaired = unpairedBrackets(text);
    return unpaired.closed == 0 && unpaired.open == 0;
  }

  // The last character of code in a text, comments and white space left out (0 for none).
  char lastCodeChar(std::string_view text)
  {
    char last = 0;
    for (size_t i = 0; i < text.size();)
    {
      if (text.compare(i, 2, "//") == 0)
        i = std::min(text.find('\n', i), text.size());
      else if (text.compare(i, 2, "/*") == 0)
      {
        size_t e = text.find("*/", i + 2);
        i = e == std::string_view::npos ? text.size() : e + 2;
      }
      else if (size_t literal = quotedEnd(text, i); literal != std::string_view::npos)
      {
        last = text[i];
        i = literal;
      }
      else
      {
        if (!isspace((unsigned char)text[i]))
          last = text[i];
        ++i;
      }
    }
    return last;
  }

  std::string firstLine(const std::string& text)
  {
    size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos)
      return "";
    size_t end = text.find_first_of("\r\n", first);
    std::string line = text.substr(first, end == std::string::npos ? std::string::npos : end - first);
    return line.size() > 90 ? line.substr(0, 90) + "..." : line;
  }

  bool blankText(const std::string& text) { return text.find_first_not_of(" \t\r\n") == std::string::npos; }

  // Whether a statement or declaration may start after a text: after `;`, `{`, `}`, the `:` of an
  // access specifier or a label, the `)` of a condition, `else` or `do`, or at the start.
  bool statementAfter(std::string_view before)
  {
    std::string_view tail = before.substr(before.size() > 4096 ? before.size() - 4096 : 0);
    // (the whole text's: a block comment longer than the tail, glad.c's list of extensions, would
    // start before it)
    char previous = lastCodeChar(before);
    if (previous == 0 || previous == ';' || previous == '{' || previous == '}' || previous == ':')
      return true;
    // (a `)` closes a statement's condition only after if, while, for or switch: a call's, a chain
    // of cxxopts' `("w,wait", "...")`, is an expression's part)
    if (previous == ')')
    {
      size_t close = tail.find_last_of(')');
      int depth = 0;
      size_t open = close;
      for (; open != std::string_view::npos; --open)
      {
        depth += tail[open] == ')';
        depth -= tail[open] == '(';
        if (depth == 0 || open == 0)
          break;
      }
      if (depth != 0)
        return false;
      size_t end = tail.find_last_not_of(" \t\r\n", open == 0 ? std::string_view::npos : open - 1);
      if (end == std::string_view::npos || open == 0)
        return false;
      size_t start = end;
      while (start > 0 && isIdentChar(tail[start - 1]))
        --start;
      std::string_view word = tail.substr(start, end + 1 - start);
      return word == "if" || word == "while" || word == "for" || word == "switch" || word == "constexpr";
    }
    size_t end = tail.find_last_not_of(" \t\r\n");
    for (std::string_view word : {"else", "do"})
      if (end != std::string_view::npos && end + 1 >= word.size() && tail.substr(end + 1 - word.size(), word.size()) == word &&
          (end + 1 == word.size() || !isIdentChar(tail[end - word.size()])))
        return true;
    return false;
  }

  // A group's text that continues an if-else chain, links alone (`#ifndef FINAL_RELEASE else if (b)
  // {...} #endif`: `else if (c) A`, `else B`), with each link's condition joined with the
  // configuration's: `else if (!config::finalRelease && (c)) A`, `else if (!config::finalRelease) B`.
  // In the configuration without the text no link is taken, as no link was there. "" when the text
  // is no such links.
  std::string elseLinksWhen(const std::string& text, const char* condition)
  {
    auto skip = [&](size_t k)
    {
      while (k < text.size())
      {
        if (isspace((unsigned char)text[k]))
          ++k;
        else if (text.compare(k, 2, "//") == 0)
          k = std::min(text.find('\n', k), text.size());
        else if (text.compare(k, 2, "/*") == 0)
        {
          size_t e = text.find("*/", k + 2);
          k = e == std::string::npos ? text.size() : e + 2;
        }
        else
          break;
      }
      return k;
    };
    // (the position after the bracket that closes the one at k, comments and string and character literals skipped)
    auto matching = [&](size_t k) -> size_t
    {
      int depth = 0;
      for (; k < text.size(); ++k)
      {
        char c = text[k];
        if (size_t end = commentEnd(text, k); end != std::string::npos)
        {
          k = end - 1;
          continue;
        }
        if (size_t literal = quotedEnd(text, k); literal != std::string::npos)
        {
          k = literal - 1;
          continue;
        }
        depth += c == '(' || c == '{';
        depth -= c == ')' || c == '}';
        if (depth == 0)
          return k + 1;
      }
      return std::string::npos;
    };
    // (the end of the statement at k: a block, or up to its `;` outside brackets)
    auto statementEnd = [&](size_t k) -> size_t
    {
      k = skip(k);
      if (k < text.size() && text[k] == '{')
        return matching(k);
      for (; k < text.size(); ++k)
      {
        if (size_t end = commentEnd(text, k); end != std::string::npos)
          k = end - 1;
        else if (size_t literal = quotedEnd(text, k); literal != std::string::npos)
          k = literal - 1;
        else if (text[k] == '(' || text[k] == '{')
        {
          k = matching(k);
          if (k == std::string::npos)
            return k;
          --k;
        }
        else if (text[k] == ';')
          return k + 1;
      }
      return std::string::npos;
    };
    std::string out;
    bool any = false;
    for (size_t i = 0;;)
    {
      size_t k = skip(i);
      out += text.substr(i, k - i);
      i = k;
      if (i >= text.size())
        break;
      if (text.compare(i, 4, "else") != 0 || (i + 4 < text.size() && isIdentChar(text[i + 4])))
        return "";
      size_t j = skip(i + 4);
      size_t end;
      if (text.compare(j, 2, "if") == 0 && (j + 2 >= text.size() || !isIdentChar(text[j + 2])))
      {
        size_t open = skip(j + 2);
        if (open >= text.size() || text[open] != '(')
          return "";
        size_t close = matching(open);
        if (close == std::string::npos)
          return "";
        out += text.substr(i, open + 1 - i) + condition + " && (" + text.substr(open + 1, close - 1 - (open + 1)) + "))";
        end = statementEnd(close);
        if (end == std::string::npos)
          return "";
        out += text.substr(close, end - close);
      }
      else
      {
        end = statementEnd(i + 4);
        if (end == std::string::npos)
          return "";
        out += "else if (" + std::string(condition) + ")" + text.substr(i + 4, end - (i + 4));
      }
      i = end;
      any = true;
    }
    return any ? out : "";
  }

  std::string_view codeStart(std::string_view item);
  bool definesType(std::string_view item);

  // Whether a text ends where a statement has to follow: after the `)` of an if's, a loop's or a switch's condition, an
  // `else` or a `do` (statementAfter's cases but those between statements).
  bool statementWanted(std::string_view before)
  {
    char last = lastCodeChar(before);
    return last != 0 && !strchr(";{}:", last) && statementAfter(before);
  }

  // Whether a text ends with a switch's condition, whose body has to follow.
  bool switchWanted(std::string_view before)
  {
    if (lastCodeChar(before) != ')' || !statementWanted(before))
      return false;
    size_t open = before.find_last_of(')');
    for (int depth = 0;; --open)
    {
      depth += before[open] == ')';
      depth -= before[open] == '(';
      if (depth == 0 || open == 0)
        break;
    }
    size_t end = open == 0 ? std::string_view::npos : before.find_last_not_of(" \t\r\n", open - 1);
    return end != std::string_view::npos && end >= 5 && before.substr(end - 5, 6) == "switch" && (end == 5 || !isIdentChar(before[end - 6]));
  }

  // Whether an item's text before a `{` outside brackets sets a value there, so that the braces are a list's or a lambda's
  // and the item ends with its `;` alone: Blender's readfile.cc, `static const Array<std::string, INDEX_ID_MAX>
  // id_alloc_names = [] { ... }();` in an `#ifndef NDEBUG`, which was cut at the lambda's `}` until 2026-12-24
  // (`if constexpr (config::debug) { (); }`). Not a template header's default (`template<typename T = i32>`), a comparison
  // or the name of an operator function.
  bool setsValueBefore(std::string_view head)
  {
    head = codeStart(head);
    while (head.substr(0, 8) == "template" && (head.size() == 8 || !isIdentChar(head[8])))
    {
      size_t k = head.find('<');
      if (k == std::string_view::npos)
        break;
      for (int depth = 0; k < head.size(); ++k)
        if (head[k] == '<' || head[k] == '(')
          ++depth;
        else if ((head[k] == '>' || head[k] == ')') && --depth == 0)
          break;
      if (k >= head.size())
        return false;
      head = codeStart(head.substr(k + 1));
    }
    int depth = 0;
    for (size_t k = 0; k < head.size(); ++k)
    {
      if (size_t end = commentEnd(head, k); end != std::string_view::npos)
      {
        k = end - 1;
        continue;
      }
      char c = head[k];
      if (size_t literal = quotedEnd(head, k); literal != std::string_view::npos)
      {
        k = literal - 1;
        continue;
      }
      if (c == '(' || c == '[' || c == '{')
        ++depth;
      else if (c == ')' || c == ']' || c == '}')
        --depth;
      if (c != '=' || depth != 0)
        continue;
      if (k + 1 < head.size() && head[k + 1] == '=')
      {
        ++k; // (`==`)
        continue;
      }
      size_t sign = k;
      while (sign > 0 && strchr("=<>!+-*/%&|^", head[sign - 1]))
        --sign;
      std::string_view signs = head.substr(sign, k - sign);
      size_t last = sign == 0 ? std::string_view::npos : head.find_last_not_of(" \t\r\n", sign - 1);
      bool operatorName = last != std::string_view::npos && last >= 7 && head.substr(last - 7, 8) == "operator";
      if (!operatorName && signs != "<" && signs != ">" && signs != "!" && signs != "=")
        return true;
    }
    return false;
  }

  // The items of a group's text where declarations and statements stand: each a statement or a
  // declaration, ending with its `;` at depth 0 or with the `}` that closes a body at depth 0 (one
  // followed by `;`, `else`, `while`, `catch` or a name, `struct S {...} s;`, runs on, and so does a
  // value's, `x = [] {...}();`: setsValueBefore). Comments and blank lines before an item are its own.
  std::vector<std::string> groupItems(const std::string& text)
  {
    std::vector<std::string> items;
    size_t start = 0, open = 0; // (the last `{` outside brackets)
    int depth = 0;
    auto nextCode = [&](size_t i)
    {
      for (;;)
      {
        while (i < text.size() && isspace((unsigned char)text[i]))
          ++i;
        if (text.compare(i, 2, "//") == 0)
          i = std::min(text.find('\n', i), text.size());
        else if (text.compare(i, 2, "/*") == 0)
        {
          size_t e = text.find("*/", i + 2);
          i = e == std::string::npos ? text.size() : e + 2;
        }
        else
          return i;
      }
    };
    for (size_t i = 0; i < text.size();)
    {
      if (text.compare(i, 2, "//") == 0)
      {
        i = std::min(text.find('\n', i), text.size());
        continue;
      }
      if (text.compare(i, 2, "/*") == 0)
      {
        size_t e = text.find("*/", i + 2);
        i = e == std::string::npos ? text.size() : e + 2;
        continue;
      }
      char c = text[i];
      if (size_t literal = quotedEnd(text, i); literal != std::string::npos)
      {
        i = literal;
        continue;
      }
      if (c == '{' && depth == 0)
        open = i;
      if (c == '(' || c == '[' || c == '{')
        ++depth;
      else if (c == ')' || c == ']' || c == '}')
        --depth;
      ++i;
      bool end = depth == 0 && c == ';';
      if (depth == 0 && c == '}' && !setsValueBefore(std::string_view(text).substr(start, open - start)))
      {
        size_t n = nextCode(i);
        auto word = [&](std::string_view w)
        { return text.compare(n, w.size(), w) == 0 && (n + w.size() >= text.size() || !isIdentChar(text[n + w.size()])); };
        end = !(n < text.size() && (text[n] == ';' || text[n] == ',' || word("else") || word("while") || word("catch") ||
                                    (isIdentChar(text[n]) && !isdigit((unsigned char)text[n]) && lastCodeChar(text.substr(start, i - start)) == '}' &&
                                     definesType(text.substr(start, i - start)))));
      }
      if (end)
      {
        // (the rest of its line, a trailing comment, is its own)
        size_t e = i;
        while (e < text.size() && (text[e] == ' ' || text[e] == '\t'))
          ++e;
        if (text.compare(e, 2, "//") == 0)
          e = std::min(text.find('\n', e), text.size());
        if (e < text.size() && text[e] == '\r')
          ++e;
        if (e < text.size() && text[e] == '\n')
          ++e;
        items.push_back(text.substr(start, e - start));
        start = i = e;
      }
    }
    if (start < text.size())
      items.push_back(text.substr(start));
    return items;
  }

  // The first words of an item's code, comments and attributes left out.
  std::string_view codeStart(std::string_view item)
  {
    size_t i = 0;
    for (;;)
    {
      while (i < item.size() && isspace((unsigned char)item[i]))
        ++i;
      if (item.compare(i, 2, "//") == 0)
        i = std::min(item.find('\n', i), item.size());
      else if (item.compare(i, 2, "/*") == 0)
      {
        size_t e = item.find("*/", i + 2);
        i = e == std::string_view::npos ? item.size() : e + 2;
      }
      else if (item.compare(i, 2, "[[") == 0)
      {
        size_t e = item.find("]]", i + 2);
        i = e == std::string_view::npos ? item.size() : e + 2;
      }
      else
        return item.substr(i);
    }
  }

  // Whether an item defines a class, union or enumeration (`struct S {...} s;` runs on after its `}`).
  bool definesType(std::string_view item)
  {
    std::string_view code = codeStart(item);
    for (std::string_view w : {"typedef", "struct", "class", "union", "enum"})
      if (code.substr(0, w.size()) == w && (code.size() == w.size() || !isIdentChar(code[w.size()])))
        return true;
    return false;
  }

  // Whether an item declares a name (a local, a member, a namespace's variable, function, class or
  // alias), as `when` takes it (design.md 19), or is a statement or something else (an access
  // specifier, static_assert): a declaration starts with a type, its words (const, static,
  // constexpr...) or a class's keyword, and names something after the type: `int x = 3;`,
  // `std::vector<Cell*> neighbors;`, `Timer timer("x");`, `void dump() const {...}`; not `x = 3;`,
  // `f(x);`, `obj.f();`, `return x;`, `++x;`, `f<int>(x);`, `__asm__ __volatile__ (...);` (a type and a name
  // by their look: OpenTTD's cpuid of Windows and Linux, not macOS's, was `when (...) __asm__ ...`, which kpp
  // refuses).
  bool declaresNameWithoutComments(std::string_view item);
  // (its block comments, a widened group's marks among them, `__int64/*kpp:endif F:@1*/ ret;`, as
  // spaces)
  bool declaresName(std::string_view item)
  {
    if (item.find("/*") == std::string_view::npos)
      return declaresNameWithoutComments(item);
    std::string text;
    for (size_t i = 0; i < item.size();)
      if (item.compare(i, 2, "/*") == 0)
      {
        size_t e = item.find("*/", i + 2);
        i = e == std::string_view::npos ? item.size() : e + 2;
        text += ' ';
      }
      else
        text += item[i++];
    return declaresNameWithoutComments(text);
  }
  bool declaresNameWithoutComments(std::string_view item)
  {
    std::string_view code = codeStart(item);
    if (code.empty() || !(isalpha((unsigned char)code[0]) || code[0] == '_' || code[0] == ':'))
      return false;
    size_t i = 0;
    auto skipSpace = [&] { while (i < code.size() && isspace((unsigned char)code[i])) ++i; };
    auto word = [&]() -> std::string_view
    {
      skipSpace();
      size_t b = i;
      while (i < code.size() && isIdentChar(code[i]))
        ++i;
      return code.substr(b, i - b);
    };
    static const std::set<std::string_view> statements = {"return", "if", "for", "while", "switch", "do", "delete", "throw", "break",
                                                         "continue", "goto", "case", "default", "else", "try", "static_assert",
                                                         "public", "private", "protected", "using", "namespace", "friend", "template",
                                                         "assert", "release_assert", "co_return", "co_yield", "co_await", "asm",
                                                         "__asm", "__asm__"};
    static const std::set<std::string_view> leading = {"const", "static", "constexpr", "inline", "thread_local", "mutable", "volatile",
                                                      "extern", "virtual", "explicit", "unsigned", "signed", "long", "short",
                                                      "struct", "class", "union", "enum", "typename", "consteval", "constinit"};
    std::string_view first = word();
    if (first == "using")
    {
      // an alias, `using MapType = HashMap<...>;` (a debug-only one used by a later `when`), not
      // `using namespace` or a using-declaration
      std::string_view alias = word();
      skipSpace();
      return !alias.empty() && alias != "namespace" && i < code.size() && code[i] == '=';
    }
    if (first.empty() || statements.count(first))
      return false;
    if (first == "typedef")
      return true;
    bool builtinWords = false, classKey = false;
    while (leading.count(first))
    {
      builtinWords = builtinWords || first == "unsigned" || first == "signed" || first == "long" || first == "short";
      classKey = classKey || first == "struct" || first == "class" || first == "union" || first == "enum";
      size_t save = i;
      std::string_view next = word();
      if (next.empty())
      {
        i = save;
        break;
      }
      first = next;
    }
    // (`unsigned long index = ...`: the builtin type's words took the name; `struct StickInfo {...}`
    // and `enum class E : u8 {`, a local class: a declaration of the name)
    skipSpace();
    if (builtinWords && i < code.size() && strchr("=;({[,", code[i]))
      return true;
    if (classKey && i < code.size() && (code[i] == '{' || (code[i] == ':' && code.compare(i, 2, "::") != 0)))
      return true;
    // the type's name: NAME(::NAME)*(<...>)?, with `*`, `&` and const after it
    for (;;)
    {
      skipSpace();
      if (i < code.size() && code[i] == '<')
      {
        int depth = 0;
        for (; i < code.size(); ++i)
        {
          depth += code[i] == '<' ? 1 : code[i] == '>' ? -1 : 0;
          if (depth == 0)
            break;
          if (code[i] == ';' || code[i] == '{')
            return false;
        }
        ++i;
        skipSpace();
      }
      if (code.compare(i, 2, "::") == 0)
      {
        i += 2;
        if (word().empty())
          return false;
        continue;
      }
      break;
    }
    for (;;)
    {
      skipSpace();
      if (i < code.size() && (code[i] == '*' || code[i] == '&'))
        ++i;
      else if (code.compare(i, 5, "const") == 0 && (i + 5 >= code.size() || !isIdentChar(code[i + 5])))
        i += 5;
      else
        break;
    }
    // then the declared name (an operator is a member function too)
    skipSpace();
    if (code.compare(i, 8, "operator") == 0)
      return true;
    std::string_view name = word();
    if (name.empty())
      return false; // (`f(x);`, `x = 3;`; a constructor declared in one configuration stays `if constexpr`)
    skipSpace();
    return i < code.size() && strchr("=;({[,:", code[i]);
  }

  // A text that is string and number literals alone, at least one ("left-" "windows", 42).
  // A config constant or a platform at text[i] (`config::demo`, `config::platform`, `Platform::Linux`),
  // as an earlier merge's choice writes them: where it ends, or 0. Such a choice between literals is a
  // literal still for the merges after (--convert-merge-flag's variants, one constant at a time).
  size_t configWordAt(const std::string& text, size_t i)
  {
    for (const char* head : {"config::", "Platform::"})
    {
      size_t n = strlen(head);
      if (text.compare(i, n, head) != 0 || (i > 0 && isIdentChar(text[i - 1])))
        continue;
      size_t e = i + n;
      while (e < text.size() && isIdentChar(text[e]))
        ++e;
      if (e > i + n)
        return e;
    }
    return 0;
  }

  bool onlyLiterals(const std::string& text)
  {
    size_t count = 0;
    for (size_t i = 0; i < text.size();)
    {
      char c = text[i];
      if (c == ' ' || c == '\t')
        ++i;
      else if (c == '"')
      {
        for (++i; i < text.size() && text[i] != '"'; ++i)
          if (text[i] == '\\')
            ++i;
        if (i >= text.size())
          return false;
        ++i;
        ++count;
      }
      else if (isdigit((unsigned char)c))
      {
        while (i < text.size() && (isIdentChar(text[i]) || text[i] == '.'))
          ++i;
        ++count;
      }
      else if (size_t e = configWordAt(text, i))
        i = e; // (an earlier merge's choice: `(!config::demo ? "steam" : "steamdemo")`)
      else if (strchr("()!?:&|=", c))
        ++i;
      else
        return false;
    }
    return count > 0;
  }
  std::string withoutOuterSpace(const std::string& text)
  {
    size_t a = text.find_first_not_of(" \t"), b = text.find_last_not_of(" \t");
    return a == std::string::npos ? std::string() : text.substr(a, b + 1 - a);
  }

  // A declaration that differs per configuration only in its initializer (`constexpr i32 ROW_STEP = 4;`
  // in debug, `= 2;` in release): one declaration choosing by the configuration, design.md 19's
  // `constexpr i32 ROW_STEP = config::debug ? 4 : 2;`. "" when the two are not so.
  std::string perConfigurationInitializer(const std::string& debug, const std::string& release, const MergeDimension& dimension)
  {
    auto split = [](const std::string& item, std::string& head, std::string& value, std::string& tail)
    {
      size_t semicolon = item.rfind(';');
      size_t equals = item.find(" = ");
      if (semicolon == std::string::npos || equals == std::string::npos || equals > semicolon)
        return false;
      head = item.substr(0, equals);
      value = item.substr(equals + 3, semicolon - equals - 3);
      tail = item.substr(semicolon);
      return head.find_first_of("({") == std::string::npos && value.find_first_of(";{") == std::string::npos;
    };
    // (each value a literal: a choice's both arms are compiled in both configurations, so a name of one
    // configuration's, SpiderLeg's `this->debugDraw`, is two `when`s instead)
    auto literal = [](const std::string& value)
    {
      for (size_t i = 0; i < value.size();)
        if (size_t e = configWordAt(value, i))
          i = e; // (an earlier merge's choice: `!config::headless ? "full" : "headless"`)
        else if (isalpha((unsigned char)value[i]) || value[i] == '_')
        {
          size_t e = i;
          while (e < value.size() && isIdentChar(value[e]))
            ++e;
          std::string word = value.substr(i, e - i);
          if (word != "true" && word != "false" && word != "nullptr")
            return false;
          i = e;
        }
        else if (isdigit((unsigned char)value[i]))
        {
          while (i < value.size() && (isIdentChar(value[i]) || value[i] == '.'))
            ++i;
        }
        else if (value[i] == '"')
          i = quotedEnd(value, i); // (a string literal: ApplicationVersion's PLATFORM, "win64" or "linux64")
        else if (strchr(" \t+-()!?:&|=", value[i]))
          ++i;
        else
          return false;
      return true;
    };
    std::string dh, dv, dt, rh, rv, rt;
    // (the heads alike but for their indentation: the #if branches nest to different depths, BUILD_MODE's
    // `#elif defined(HEADLESS)` one level above `#if defined(DEMO)`'s)
    if (!split(debug, dh, dv, dt) || !split(release, rh, rv, rt) || withoutOuterSpace(dh) != withoutOuterSpace(rh) || dv == rv || !literal(dv) ||
        !literal(rv))
      return "";
    // (an arm that is an earlier merge's choice in parentheses: `config::demo ? (...) : (...)`)
    auto arm = [](const std::string& value) { return value.find('?') == std::string::npos ? value : "(" + value + ")"; };
    return dh + " = " + dimension.on + " ? " + arm(dv) + " : " + arm(rv) + dt;
  }

  // The platforms a condition names where it is one `config::platform == Platform::X` or several joined
  // by `||` (--convert-merge-platform's, `Linux,Mac`'s); none where it is anything else.
  std::vector<std::string_view> conditionPlatforms(std::string_view condition)
  {
    const std::string_view term = "config::platform == Platform::";
    std::vector<std::string_view> names;
    for (size_t at = 0;;)
    {
      if (condition.compare(at, term.size(), term) != 0)
        return {};
      size_t end = at + term.size();
      while (end < condition.size() && (isalnum((unsigned char)condition[end]) || condition[end] == '_'))
        ++end;
      if (end == at + term.size())
        return {};
      names.push_back(condition.substr(at + term.size(), end - at - term.size()));
      if (end == condition.size())
        return names;
      if (condition.compare(end, 4, " || ") != 0)
        return {};
      at = end + 4;
    }
  }

  // Whether every platform of the condition inner is one of outer's (both conditionPlatforms').
  bool platformsWithin(std::string_view inner, std::string_view outer)
  {
    std::vector<std::string_view> in = conditionPlatforms(inner), out = conditionPlatforms(outer);
    return !in.empty() && !out.empty() &&
           std::all_of(in.begin(), in.end(),
                       [&](std::string_view p) { return std::find(out.begin(), out.end(), p) != out.end(); });
  }

  // Whether code is an `if constexpr (C) { ... }` block alone (no `else` after it), C every platform of which is
  // one of outer's (conditionPlatforms'): an earlier platform merge's block of statements, its condition and its
  // block (from its `{` to its `}`) given back. Its brackets are matched outside string and character literals
  // and comments; a raw string literal, whose text might hold one, makes it no such block.
  bool platformBlock(std::string_view code, std::string_view outer, std::string_view& condition, std::string_view& body)
  {
    if (code.substr(0, 14) != "if constexpr (")
      return false;
    size_t close = 13, open = std::string_view::npos;
    for (int depth = 0; close < code.size(); ++close)
    {
      depth += code[close] == '(';
      depth -= code[close] == ')';
      if (depth == 0)
        break;
    }
    if (close >= code.size())
      return false;
    condition = code.substr(14, close - 14);
    if (!platformsWithin(condition, outer) || (open = code.find_first_not_of(" \t\r\n", close + 1)) == std::string_view::npos ||
        code[open] != '{')
      return false;
    int depth = 0;
    for (size_t k = open; k < code.size(); ++k)
    {
      char c = code[k];
      if (code.compare(k, 2, "//") == 0)
        k = std::min(code.find('\n', k), code.size());
      else if (code.compare(k, 2, "/*") == 0)
      {
        size_t e = code.find("*/", k + 2);
        if (e == std::string_view::npos)
          return false;
        k = e + 1;
      }
      else if (size_t literal = quotedEnd(code, k); literal != std::string_view::npos)
        k = literal - 1;
      else if (c == '{')
        ++depth;
      else if (c == '}' && --depth == 0)
      {
        body = code.substr(open, k + 1 - open);
        return code.find_first_not_of(" \t\r\n", k + 1) == std::string_view::npos;
      }
    }
    return false;
  }

  std::string conditionalGroup(const std::string& debug, const std::string& release, std::string_view before, const std::string& where,
                               MergeReport& report, const MergeDimension& dimension);

  // A text's first statement and the rest of it: groupItems' first item with code, and the `else` (and a `do`'s `while`)
  // after it, which are items of their own there.
  std::pair<std::string, std::string> firstStatement(const std::string& text)
  {
    std::string first, rest;
    bool found = false;
    for (const std::string& item : groupItems(text))
    {
      std::string_view code = codeStart(item);
      auto starts = [](std::string_view c, std::string_view word)
      { return c.substr(0, word.size()) == word && (c.size() == word.size() || !isIdentChar(c[word.size()])); };
      if (!found || (rest.empty() && (code.empty() || starts(code, "else") || (starts(codeStart(first), "do") && starts(code, "while")))))
        first += item;
      else
        rest += item;
      found = found || !code.empty();
    }
    return {first, rest};
  }

  // Whether a text is more than one statement, so that the first alone is the statement of an if before it.
  bool severalStatements(const std::string& text) { return lastCodeChar(firstStatement(text).second) != 0; }

  // A platform merge's `{ if constexpr (C) { ... } ... }` (statementGroup's), every C of the platforms of condition: what is
  // in its braces, for the next platform's merge; any other text as it is.
  std::string withoutMergedBraces(const std::string& text, const char* condition)
  {
    std::string_view code = codeStart(text);
    size_t end = code.find_last_not_of(" \t\r\n");
    if (code.empty() || code[0] != '{' || code[end] != '}' || severalStatements(text))
      return text;
    size_t start = code.find('\n');
    if (start == std::string_view::npos || start > end)
      return text;
    std::string inside(code.substr(start + 1, end - start - 1));
    inside.resize(inside.find_last_not_of(" \t") + 1);
    size_t blocks = 0;
    for (const std::string& item : groupItems(inside))
    {
      std::string_view c, b;
      if (lastCodeChar(item) == 0)
        continue;
      if (!platformBlock(codeStart(item), condition, c, b))
        return text;
      ++blocks;
    }
    return blocks > 0 ? inside : text;
  }

  // A text's lines two spaces further in, those that start in a raw string literal as they are.
  std::string furtherIn(const std::string& text)
  {
    std::string out;
    size_t read = 0, literal = 0; // (the scan's place, and where the last literal before it ends)
    for (size_t start = 0; start < text.size();)
    {
      size_t e = text.find('\n', start);
      if (e == std::string::npos)
        e = text.size();
      std::string line = text.substr(start, e - start);
      if (start < literal)
        out += line + "\n"; // (a raw string's: the line starts in its text)
      else
        out += (line.find_first_not_of(" \t\r") == std::string::npos ? std::string() : "  " + line) + "\n";
      for (; read < e; ++read)
        if (size_t comment = commentEnd(text, read); comment != std::string::npos)
          read = comment - 1;
        else if (size_t quoted = quotedEnd(text, read); quoted != std::string::npos)
        {
          literal = quoted;
          read = quoted - 1;
        }
      start = e + 1;
    }
    return out;
  }

  // A group that is the statement of an if, an else or a loop without braces: each configuration's first statement is that
  // statement, chosen in braces, as the choice is several statements (`if constexpr (config::platform ==
  // Platform::Windows) { ... }` and `... Linux) { ... }`), of which the if would have the first alone. What a text has
  // after its first statement stands after the if. A configuration without a statement there has the one after the group as
  // the if's, which no choice here can say: a problem, reported; so is a switch's body.
  std::string statementGroup(const std::string& debug, const std::string& release, std::string_view before, const std::string& where,
                             MergeReport& report, const MergeDimension& dimension)
  {
    auto [debugFirst, debugRest] = firstStatement(debug);
    auto [releaseFirst, releaseRest] = firstStatement(release);
    if (lastCodeChar(debugFirst) == 0 || lastCodeChar(releaseFirst) == 0 || switchWanted(before))
    {
      report.problems.push_back(where + ": the configurations differ in the statement of an if, an else, a loop or a switch without braces (" +
                                dimension.onName + " `" + firstLine(debug) + "`, " + dimension.offName + " `" + firstLine(release) + "`)");
      return debug;
    }
    if (&dimension == &platformDimension)
    {
      debugFirst = withoutMergedBraces(debugFirst, dimension.on);
      releaseFirst = withoutMergedBraces(releaseFirst, dimension.off);
    }
    // (the braces where the if's line starts, when the statement is further in)
    auto indentAt = [](std::string_view text, size_t at)
    {
      size_t line = text.rfind('\n', at);
      line = line == std::string_view::npos ? 0 : line + 1;
      while (text.compare(line, 6, "/*kpp:") == 0) // (a group's mark before it, no line of its own)
        line = std::min(text.find("*/", line), text.size() - 2) + 2;
      size_t code = text.find_first_not_of(" \t", line);
      return std::string(text.substr(line, std::min(code, text.size()) - line));
    };
    size_t headEnd = before.find_last_not_of(" \t\r\n");
    size_t lineEnd = before.find('\n', headEnd);
    std::string indent = indentAt(debugFirst, debugFirst.find_first_not_of(" \t\r\n"));
    if (std::string head = indentAt(before, headEnd); head.size() < indent.size())
      indent = head;
    else
    {
      debugFirst = furtherIn(debugFirst);
      releaseFirst = furtherIn(releaseFirst);
    }
    std::string out = (lineEnd == std::string_view::npos ? "" : indent) + "{\n" +
                      conditionalGroup(debugFirst, releaseFirst, "{", where, report, dimension);
    if (out.back() != '\n')
      out += '\n';
    out += indent + "}\n";
    if (lastCodeChar(debugRest) == 0 && lastCodeChar(releaseRest) == 0)
      return out + (blankText(debugRest) ? releaseRest : debugRest);
    for (std::string* rest : {&debugRest, &releaseRest})
      if (!rest->empty() && !isspace((unsigned char)rest->front()))
        *rest = indent + *rest; // (`a(); b();` on one line)
    return out + conditionalGroup(debugRest, releaseRest, ";", where, report, dimension);
  }

  // A group whose configurations' texts differ, where declarations and statements stand (after `;`,
  // `{`, `}` or the `:` of an access specifier or label), each text whole ones (ending with `;` or
  // `}`), in a block, a class or a namespace (design.md 19):
  // - a declaration of one configuration is a `when (config::debug)` (`when (!config::debug)`) one:
  //   it is the enclosing scope's, so a later group's use sees it, an object lives to the end of
  //   the block, a member is in the class's layout where the configuration has it;
  // - one declaration in each that differs only in its initializer is one, choosing:
  //   `constexpr i32 ROW_STEP = config::debug ? 4 : 2;`;
  // - the other items, statements, are `if constexpr (config::debug) { ... }` blocks, in order.
  // The statement of an if, an else or a loop without braces is chosen in braces: statementGroup.
  // Anywhere else (an initializer list, a parameter list, an expression) is a problem, reported.
  std::string conditionalGroup(const std::string& debug, const std::string& release, std::string_view before, const std::string& where,
                               MergeReport& report, const MergeDimension& dimension)
  {
    auto whole = [](const std::string& text)
    {
      char last = lastCodeChar(text);
      return last == 0 || last == ';' || last == '}';
    };
    if (!statementAfter(before) || !whole(debug) || !whole(release) || !balanced(debug) || !balanced(release))
    {
      report.problems.push_back(where + ": the configurations differ where no statement or declaration stands (" + dimension.onName + " `" +
                                firstLine(debug) + "`, " + dimension.offName + " `" + firstLine(release) + "`)");
      return debug;
    }
    if (statementWanted(before))
      return statementGroup(debug, release, before, where, report, dimension);
    ++report.conditional;
    const std::string& sample = blankText(debug) ? release : debug;
    size_t first = sample.find_first_not_of(" \t\r\n");
    size_t lineStart = sample.rfind('\n', first);
    lineStart = lineStart == std::string::npos ? 0 : lineStart + 1;
    std::string indent = sample.substr(lineStart, first - lineStart);
    auto block = [&](const std::string& text)
    {
      return indent + "{\n" + furtherIn(text) + indent + "}\n";
    };
    std::vector<std::string> debugItems = groupItems(debug), releaseItems = groupItems(release);
    auto onlyCode = [&](const std::vector<std::string>& items)
    {
      std::vector<std::string> code;
      for (const std::string& item : items)
        if (!blankText(item) && lastCodeChar(item) != 0)
          code.push_back(item);
      return code;
    };
    // (several declarations, each the same or differing only in its initializer: InputState's
    // WIN_KEY_NAME, "windows" or "super", beside ALT_KEY_NAME, "alt" on both)
    if (std::vector<std::string> d = onlyCode(debugItems), r = onlyCode(releaseItems); !d.empty() && d.size() == r.size())
    {
      std::string joined;
      size_t chosenCount = 0;
      for (size_t k = 0; k < d.size() && chosenCount != SIZE_MAX; ++k)
        if (!declaresName(d[k]))
          chosenCount = SIZE_MAX;
        else if (d[k] == r[k])
          joined += d[k];
        else if (std::string chosen = perConfigurationInitializer(d[k], r[k], dimension); !chosen.empty())
        {
          joined += chosen;
          ++chosenCount;
        }
        else
          chosenCount = SIZE_MAX;
      if (chosenCount != SIZE_MAX && chosenCount > 0)
      {
        ++report.perConfiguration;
        return joined;
      }
    }
    // (the `when (` of an item, its condition's closing parenthesis; npos where it has none)
    auto whenClose = [](std::string_view code)
    {
      if (code.substr(0, 6) != "when (")
        return std::string_view::npos;
      for (size_t close = 5, depth = 0; close < code.size(); ++close)
      {
        depth += code[close] == '(';
        depth -= code[close] == ')';
        if (depth == 0)
          return close;
      }
      return std::string_view::npos;
    };
    // A declaration the first side has and the second has as its first item, a `when` of some of its
    // platforms (an earlier merge's), the same: one declaration, a `when` of the platforms of both, in
    // the first side's place (Windows' and Linux's _misc_settings_table in OpenTTD's settings.h against
    // Linux's and macOS's: written once for Windows and Linux, not twice). The second side's first item
    // alone, so that no platform's declarations change their order.
    std::set<const std::string*> joinedItems;
    if (&dimension == &platformDimension)
    {
      auto trimmed = [](std::string_view text)
      {
        size_t a = text.find_first_not_of(" \t\r\n"), b = text.find_last_not_of(" \t\r\n");
        return a == std::string_view::npos ? std::string_view() : text.substr(a, b + 1 - a);
      };
      auto firstCode = std::find_if(releaseItems.begin(), releaseItems.end(),
                                    [&](const std::string& item) { return !blankText(item) && lastCodeChar(item) != 0; });
      std::string_view second = firstCode == releaseItems.end() ? std::string_view() : codeStart(*firstCode);
      size_t close = whenClose(second);
      if (close != std::string_view::npos && platformsWithin(second.substr(6, close - 6), dimension.off))
        for (std::string& first : debugItems)
        {
          std::string_view code = codeStart(first);
          if (whenClose(code) != std::string_view::npos || !declaresName(first) ||
              trimmed(code) != trimmed(second.substr(close + 1)) ||
              trimmed(std::string_view(first).substr(0, first.size() - code.size())) !=
                trimmed(std::string_view(*firstCode).substr(0, firstCode->size() - second.size())))
            continue;
          std::string both = "when (" + std::string(dimension.on) + " || " + std::string(second.substr(6, close - 6)) + ") ";
          first.insert(first.size() - code.size(), both);
          joinedItems.insert(&first);
          releaseItems.erase(firstCode);
          ++report.when;
          break;
        }
    }
    // The same for statements: the second side's first item an earlier merge's block of some of its platforms,
    // `if constexpr (config::platform == Platform::Linux) { ... }`, whose block is the first side's run of statements
    // in a block, white space aside (Windows' and Linux's in OpenTTD's game options window, which macOS's differ
    // from): one block, an `if constexpr` of the platforms of both, in the first side's place; the second side's
    // first item alone, so that no platform's statements change their order (and not beside a declaration's join,
    // which the second side has before it, and the first side might have after it).
    std::string_view joinCondition, joinBody;
    auto joinItem = releaseItems.end();
    if (&dimension == &platformDimension && joinedItems.empty())
    {
      auto firstCode = std::find_if(releaseItems.begin(), releaseItems.end(),
                                    [&](const std::string& item) { return !blankText(item) && lastCodeChar(item) != 0; });
      if (firstCode != releaseItems.end() && platformBlock(codeStart(*firstCode), dimension.off, joinCondition, joinBody))
        joinItem = firstCode;
    }
    auto spaced = [](std::string_view text)
    {
      std::string words;
      for (size_t k = 0, comment = 0; k < text.size(); ++k)
      {
        if (size_t end = k < comment ? std::string_view::npos : commentEnd(text, k); end != std::string_view::npos)
          comment = end;
        if (size_t literal = k < comment ? std::string_view::npos : quotedEnd(text, k); literal != std::string_view::npos)
        {
          words += text.substr(k, literal - k);
          k = literal - 1;
        }
        else if (!isspace((unsigned char)text[k]))
          words += text[k];
        else if (!words.empty() && words.back() != ' ')
          words += ' ';
      }
      if (!words.empty() && words.back() == ' ')
        words.pop_back();
      return words;
    };
    // One configuration's items: each declaration a `when` (an alias too: Gui.cpp's debug-only
    // `using MapType`, design.md 19), each run of statements one block. A run of the second side's that is an
    // earlier merge's blocks of its platforms alone, with comments, is as it is: their conditions say the side's
    // (`if constexpr (config::platform == Platform::Mac)`, not that block in one of Linux's and macOS's).
    auto items = [&](const std::vector<std::string>& list, const char* condition)
    {
      std::string out, statements;
      size_t blocks = 0, others = 0; // (the run's earlier merge's blocks of the condition's platforms, its other statements)
      auto flush = [&]
      {
        if (!blankText(statements) && blocks > 0 && others == 0)
          out += statements;
        else if (!blankText(statements) && condition == dimension.on && joinItem != releaseItems.end() &&
                 spaced(block(statements)) == spaced(joinBody))
        {
          out += indent + "if constexpr (" + condition + " || " + std::string(joinCondition) + ")\n" + block(statements);
          releaseItems.erase(joinItem);
          joinItem = releaseItems.end();
          ++report.conditional;
        }
        else if (!blankText(statements))
          out += indent + "if constexpr (" + condition + ")\n" + block(statements);
        else
          out += statements;
        statements.clear();
        blocks = others = 0;
      };
      for (const std::string& item : list)
        if (joinedItems.count(&item))
        {
          flush();
          out += item;
        }
        else if (std::string_view code = codeStart(item); code.substr(0, 14) == "static_assert(" && &dimension != &platformDimension)
        {
          // A static_assert of one configuration (Map.cpp's FINAL_RELEASE one, at namespace scope,
          // where no `if constexpr` stands): one checked where its configuration's is,
          // `static_assert(!config::finalRelease || (condition), "...")`.
          flush();
          size_t comma = 14;
          for (int depth = 0; comma < code.size(); ++comma)
          {
            if (size_t end = commentEnd(code, comma); end != std::string_view::npos)
            {
              comma = end - 1; // (a comment: no commas)
              continue;
            }
            if (code[comma] == '"')
              break;
            depth += code[comma] == '(';
            depth -= code[comma] == ')';
            if (depth < 0 || (depth == 0 && code[comma] == ','))
              break;
          }
          size_t at = item.size() - code.size();
          // (`!(config::platform == Platform::Windows)`: a condition that is a comparison in parentheses)
          std::string negated = condition[0] == '!' ? std::string(condition + 1)
                                : strchr(condition, ' ') ? "!(" + std::string(condition) + ")" : "!" + std::string(condition);
          out += item.substr(0, at) + "static_assert(" + negated + " || (" + std::string(code.substr(14, comma - 14)) + ")" + std::string(code.substr(comma));
        }
        else if (std::string_view code = codeStart(item); code.substr(0, 6) == "when (")
        {
          // A `when` of the other dimension's merge (the debug and release texts made one, in a group
          // whose three texts differ): one `when` of both conditions.
          flush();
          size_t close = 5;
          for (int depth = 0; close < code.size(); ++close)
          {
            depth += code[close] == '(';
            depth -= code[close] == ')';
            if (depth == 0)
              break;
          }
          size_t at = item.size() - code.size();
          // (each side in parentheses where it is a `||`: `Platform::Linux || Platform::FreeBSD`)
          auto operand = [](std::string_view c) { return c.find("||") != std::string_view::npos ? "(" + std::string(c) + ")" : std::string(c); };
          std::string_view inner = code.substr(6, close - 6);
          // (a platform's `when` of an earlier merge, among this side's platforms: Linux's or macOS's in the
          // second side of Windows against them both, `when (config::platform == Platform::Mac)`, which
          // says the side's condition too)
          std::string both = platformsWithin(inner, condition) ? std::string(inner) : operand(condition) + " && " + operand(inner);
          out += item.substr(0, at) + "when (" + both + ")" + std::string(code.substr(close + 1));
          ++report.when;
        }
        else if (declaresName(item))
        {
          flush();
          // (its comments and blank lines before it stay before it)
          std::string_view code = codeStart(item);
          size_t at = item.size() - code.size();
          out += item.substr(0, at) + "when (" + condition + ") " + std::string(code);
          ++report.when;
        }
        else
        {
          std::string_view c, b;
          if (blankText(item) || lastCodeChar(item) == 0)
            ;
          else if (&dimension == &platformDimension && platformBlock(codeStart(item), condition, c, b))
            ++blocks;
          else
            ++others;
          statements += item;
        }
      flush();
      return out;
    };
    // (the first side's first: its join takes an item of the second's)
    std::string onText = items(debugItems, dimension.on);
    return onText + items(releaseItems, dimension.off);
  }

  // Whether a group's debug text is its release text with asserts (Lua's check_exp, `(lua_assert(c),
  // (e))` in debug and `(e)` in release; its lua_assert, `assert(c)` and `((void)0)`): kpp's assert
  // is the configuration's own (nothing where config::debug is false), so the debug text is right in
  // both. Compared with the asserts taken out of the debug text, `(void)0` out of the release one,
  // and parentheses, commas and white space out of both.
  bool differsByAsserts(const std::string& debug, const std::string& release)
  {
    if (debug.find("assert(") == std::string::npos)
      return false;
    std::string stripped;
    for (size_t i = 0; i < debug.size();)
    {
      // (comments and literals as they are: an `assert(` in them is none, and a quote in a comment opens no literal)
      size_t skipped = commentEnd(debug, i);
      if (skipped == std::string::npos)
        skipped = quotedEnd(debug, i);
      if (skipped != std::string::npos)
      {
        stripped.append(debug, i, skipped - i);
        i = skipped;
        continue;
      }
      // `([&] { assert(...); }())`, the converter's assert in an expression, or `assert(...)`
      size_t lambda = debug.compare(i, 14, "([&] { assert(") == 0 ? i : std::string::npos;
      size_t call = lambda == std::string::npos && debug.compare(i, 7, "assert(") == 0 && (i == 0 || !isIdentChar(debug[i - 1])) ? i : std::string::npos;
      if (lambda == std::string::npos && call == std::string::npos)
      {
        stripped += debug[i++];
        continue;
      }
      size_t open = lambda != std::string::npos ? lambda : i + 6;
      int depth = 0;
      size_t k = open;
      for (; k < debug.size(); ++k)
      {
        if (size_t end = commentEnd(debug, k); end != std::string::npos)
        {
          k = end - 1;
          continue;
        }
        if (size_t literal = quotedEnd(debug, k); literal != std::string::npos)
        {
          k = literal - 1;
          continue;
        }
        depth += debug[k] == '(';
        depth -= debug[k] == ')';
        if (depth == 0)
          break;
      }
      i = k + 1;
    }
    auto normal = [](const std::string& text)
    {
      std::string out;
      for (size_t i = 0; i < text.size(); ++i)
      {
        if (text.compare(i, 2, "//") == 0)
          i = std::min(text.find('\n', i), text.size());
        else if (text.compare(i, 2, "/*") == 0)
          i = std::min(text.find("*/", i + 2), text.size() - 2) + 1;
        else if (!isspace((unsigned char)text[i]) && text[i] != '(' && text[i] != ')' && text[i] != ',' && text[i] != ';')
          out += text[i];
      }
      for (size_t at = out.find("void0"); at != std::string::npos; at = out.find("void0"))
        out.erase(at, 5);
      return out;
    };
    // (an `else` whose statement is an assert, PlayerInputSource's `#ifdef DEBUG else assert(false);
    // #endif`: an empty else in release)
    std::string releaseText = normal(release), debugText = normal(stripped);
    return debugText == releaseText || (releaseText.empty() && debugText == "else");
  }

  // The forward declarations a converted file keeps at its top (`class ChildProcessAgent;`, for a class
  // that no file of the platform defines) are each platform's own: both texts get them all, Windows'
  // first, one of a platform alone `when` that platform (the other defines the class), then the lines
  // (blank lines and comments) the top had without them, where those are the same on both.
  void unionForwardDeclarations(std::string& windows, std::string& linux)
  {
    struct Top
    {
      std::vector<std::string> declarations, others;
      size_t end = 0;
    };
    auto top = [](const std::string& text)
    {
      Top t;
      size_t at = 0;
      while (at < text.size())
      {
        size_t e = text.find('\n', at);
        size_t next = e == std::string::npos ? text.size() : e + 1;
        std::string line = text.substr(at, next - at);
        std::string code = line.substr(0, line.find_last_not_of(" \t\r\n") + 1);
        bool declaration = false;
        for (const char* keyword : {"class ", "struct "})
          if (code.rfind(keyword, 0) == 0 && code.size() > strlen(keyword) + 1 && code.back() == ';')
          {
            std::string_view name = std::string_view(code).substr(strlen(keyword), code.size() - strlen(keyword) - 1);
            declaration = std::all_of(name.begin(), name.end(), [](char c) { return isIdentChar(c) || c == ':'; });
          }
        if (declaration)
          t.declarations.push_back(code);
        else if (code.empty() || code.rfind("//", 0) == 0 || code.rfind("/*kpp:", 0) == 0)
        {
          if (!code.empty())
            t.others.push_back(code);
        }
        else
          break;
        at = next;
      }
      t.end = at;
      return t;
    };
    Top w = top(windows), l = top(linux);
    if (w.declarations == l.declarations || w.others != l.others)
      return;
    // (each platform's own a `when` one: the class is defined on the other platform)
    std::string head;
    for (const std::string& d : w.declarations)
      head += (std::find(l.declarations.begin(), l.declarations.end(), d) == l.declarations.end() ? "when (" + platformOn + ") " : "") + d +
              "\n";
    for (const std::string& d : l.declarations)
      if (std::find(w.declarations.begin(), w.declarations.end(), d) == w.declarations.end())
        head += "when (" + platformOff + ") " + d + "\n";
    if (!w.others.empty())
      head += "\n";
    for (const std::string& o : w.others)
      head += o + "\n";
    windows = head + windows.substr(w.end);
    linux = head + linux.substr(l.end);
  }

  // A text's code alone: its comments (not the marks) and white space left out.
  std::string withoutComments(const std::string& text)
  {
    std::string out;
    for (size_t i = 0; i < text.size();)
    {
      if (text.compare(i, 2, "//") == 0)
        i = std::min(text.find('\n', i), text.size());
      else if (text.compare(i, 6, "/*kpp:") == 0)
      {
        // (a mark is kept, whole: read a character at a time, its `*/` and a `*` after it, `int/*kpp:endif
        // X*/*)`, opened a comment that took the code up to the next mark's end, opus's `_alloca(` in one
        // platform's text and `alloca(` in the other's, which then compared the same)
        size_t e = text.find("*/", i + 2);
        e = e == std::string::npos ? text.size() : e + 2;
        out.append(text, i, e - i);
        i = e;
      }
      else if (text.compare(i, 2, "/*") == 0)
      {
        size_t e = text.find("*/", i + 2);
        i = e == std::string::npos ? text.size() : e + 2;
      }
      else if (size_t literal = quotedEnd(text, i); literal != std::string::npos)
      {
        out.append(text, i, literal - i);
        i = literal;
      }
      else if (isspace((unsigned char)text[i]))
        ++i;
      else
        out += text[i++];
    }
    return out;
  }

  // A group's parts as text with their own groups' marks kept (a widened group's, below, whose
  // configuration groups --convert-merge still merges).
  std::string flattenedMarked(const std::vector<MarkedPart>& parts)
  {
    std::string out;
    for (const MarkedPart& p : parts)
      out += p.group.empty() ? p.text : markedLike(p, flattenedMarked(p.parts));
    return out;
  }

  // The id of a group widenToStatements made: the group's own, `+` after it.
  bool widenedGroup(const std::string& id) { return !id.empty() && id.back() == '+'; }

  // The platforms' top-level parts (w, l), where a group whose two texts differ stands where no
  // statement or declaration does (a link of a cxxopts chain, an entry of a brace list, a constructor's
  // initializer, `|| condition`, a function's signature): the group widened, in both alike, to the
  // statement or declaration around it, which each platform then has whole (`if constexpr` blocks, or
  // a `when` declaration each: design.md 12, "One spelling on every platform"). The statement's other
  // groups go into it, their marks kept. Nothing is widened where the statement cannot be found (it
  // starts before the file's text, or the groups do not match): the merge reports those as before.
  // A statement an earlier merge widened on one side alone (--convert-merge-flag's: the headless merge
  // widened Main.cpp's option chain where its HEADLESS group stood, inside DEMO's, and the demo build has
  // neither): the other side's same statement made a widened group of the same id, cut where the text
  // around it is the same on both, so that the two line up again and the statement is chosen whole.
  // Each side's parts are left as they were where they do not fit that shape.
  void alignWidened(std::vector<MarkedPart>& a, std::vector<MarkedPart>& b)
  {
    for (bool changed = true; changed;)
    {
      changed = false;
      for (int side = 0; side < 2 && !changed; ++side)
      {
        std::vector<MarkedPart>& x = side == 0 ? a : b; // (the side with the widened group)
        std::vector<MarkedPart>& y = side == 0 ? b : a;
        for (size_t k = 0; k < x.size() && !changed; ++k)
        {
          if (!widenedGroup(x[k].group) || (k < y.size() && y[k].group == x[k].group))
            continue;
          // x: [..][P][G+][S][..], P and S the text parts around it (empty where a group or the file's
          // start or end is); y: the same before and after, its middle the statement: a text starting
          // with P .. a text ending with S.
          bool hasPrefix = k > 0 && x[k - 1].group.empty(), hasSuffix = k + 1 < x.size() && x[k + 1].group.empty();
          size_t ys = hasPrefix ? k - 1 : k;
          std::string prefix = hasPrefix ? x[k - 1].text : "", suffix = hasSuffix ? x[k + 1].text : "";
          size_t after = x.size() - (hasSuffix ? k + 2 : k + 1); // parts after S in x
          bool fits = ys < y.size();
          for (size_t j = 0; j < ys && fits; ++j)
            fits = y[j].group == x[j].group;
          if (!fits)
            continue;
          size_t ye = y.size() >= ys + after + 1 ? y.size() - after - 1 : ys;
          bool fromEnd = y.size() >= ys + after + 1;
          for (size_t j = 0; j < after && fromEnd; ++j)
            fromEnd = y[ye + 1 + j].group == x[x.size() - after + j].group;
          // (the parts after it counted from the end do not line up where x has widened a statement after
          // it too, which y has as its parts: the misc table after the gui one in OpenTTD's settings.h,
          // whose macOS entries differ from Linux's, against Windows' tables: the statement's end found
          // from the front instead, before the group that follows S in x, which y has where the
          // statement ends: group ids are unique in a file)
          if (!fromEnd)
          {
            size_t m = y.size();
            if (after > 0)
              for (m = ys; m < y.size() && y[m].group != x[x.size() - after].group; ++m)
                ;
            if (m == ys || (after > 0 && m == y.size()))
              continue;
            ye = m - 1;
          }
          if ((hasPrefix && (!y[ys].group.empty() || y[ys].text.compare(0, prefix.size(), prefix) != 0)) ||
              (hasSuffix && (!y[ye].group.empty() || y[ye].text.size() < suffix.size() ||
                             y[ye].text.compare(y[ye].text.size() - suffix.size(), suffix.size(), suffix) != 0)) ||
              (ys == ye && y[ys].group.empty() && y[ys].text.size() < prefix.size() + suffix.size()))
            continue;
          MarkedPart widened;
          widened.group = x[k].group;
          widened.openLine = x[k].openLine;
          widened.closeLine = x[k].closeLine;
          for (size_t j = ys; j <= ye; ++j)
          {
            if (!y[j].group.empty())
            {
              widened.parts.push_back(y[j]);
              continue;
            }
            size_t from = j == ys ? prefix.size() : 0;
            size_t to = j == ye ? y[j].text.size() - suffix.size() : y[j].text.size();
            addText(widened.parts, std::string_view(y[j].text).substr(from, to - from));
          }
          std::vector<MarkedPart> out(y.begin(), y.begin() + ys);
          if (hasPrefix)
            out.push_back({prefix, {}, {}});
          out.push_back(std::move(widened));
          if (hasSuffix)
            out.push_back({suffix, {}, {}});
          out.insert(out.end(), y.begin() + (ye + 1), y.end());
          y = std::move(out);
          changed = true;
        }
      }
    }
  }

  void widenToStatements(std::vector<MarkedPart>& w, std::vector<MarkedPart>& l, std::string_view before)
  {
    if (w.size() != l.size())
      return;
    for (size_t i = 0; i < w.size(); ++i)
      if (w[i].group != l[i].group || (w[i].group.empty() && withoutComments(w[i].text) != withoutComments(l[i].text)))
        return;
    for (size_t i = 0; i < w.size(); ++i)
      if (w[i].group.empty())
        l[i].text = w[i].text; // (a comment of Windows' where they differ in comments alone: the cuts below are at Windows' offsets)
    for (size_t i = 0; i < w.size(); ++i)
    {
      if (w[i].group.empty())
        continue;
      std::string wt = flattened(w[i].parts), lt = flattened(l[i].parts);
      if (wt == lt)
        continue;
      // The text before the group, Windows' (the text parts are the same on both), and where each
      // part starts in it.
      std::string all;
      std::vector<size_t> starts;
      for (size_t k = 0; k < w.size(); ++k)
      {
        starts.push_back(all.size());
        all += w[k].group.empty() ? w[k].text : flattened(w[k].parts);
      }
      starts.push_back(all.size());
      std::string_view prefix = std::string_view(all).substr(0, starts[i]);
      auto whole = [](const std::string& text)
      {
        char last = lastCodeChar(text);
        return last == 0 || last == ';' || last == '}';
      };
      bool inLine = wt.find('\n') == std::string::npos && lt.find('\n') == std::string::npos;
      // (a handler of one platform, `catch (const ShaderCompilationError&) {...}` after a try's
      // block, is no statement of its own: the whole try statement is each platform's)
      auto handler = [](const std::string& text) { return codeStart(text).substr(0, 5) == "catch"; };
      // (nor are a switch's labels of one platform, `case Type::DX11:` and its statements: the whole
      // switch is each platform's, as a label in an `if constexpr` block is no label of the switch)
      auto label = [](const std::string& text)
      {
        std::string_view code = codeStart(text);
        if (code.substr(0, 5) == "case ")
          return true;
        size_t colon = code.substr(0, 7) == "default" ? code.find_first_not_of(" \t", 7) : std::string_view::npos;
        return colon != std::string_view::npos && code[colon] == ':';
      };
      bool caseLabel = label(wt) || label(lt);
      // (an if-else chain's links of one platform are no statements: the whole if statement is each
      // platform's, as a link joined with `config::platform == ...` would compile the other's code)
      bool elseLink = codeStart(blankText(wt) ? lt : wt).substr(0, 4) == "else";
      // (nor is a text whose brackets do not close in it: UDPSocket's `while (true) {` and its first
      // statements, select's on Windows and poll's on Linux, the loop's rest after the group)
      // (nor is the statement of an if, an else or a loop without braces that one platform alone has: the statement after
      // the group is the other's; nor a switch's body; nor a macro's several statements there, whose first alone is the if's)
      std::string context = std::string(before) + std::string(prefix);
      bool wanted = statementWanted(context);
      bool wholeIf = wanted && ((lastCodeChar(wt) == 0) != (lastCodeChar(lt) == 0) || switchWanted(context));
      if (statementAfter(prefix) && !wholeIf && whole(wt) && whole(lt) && !handler(wt) && !handler(lt) && balanced(wt) &&
          balanced(lt) && !caseLabel && (!elseLink || mergingVariants))
        continue;
      if (inLine && onlyLiterals(wt) && onlyLiterals(lt))
        continue;
      if (inLine && statementAfter(prefix) && !(wanted && (severalStatements(wt) || severalStatements(lt))) && i + 1 < w.size() && w[i + 1].group.empty() &&
          w[i + 1].text.find_first_not_of(" \t") != std::string::npos && w[i + 1].text[w[i + 1].text.find_first_not_of(" \t")] == ';')
        continue;
      // Scan the code (comments, strings and characters left out) with a stack of the open brackets,
      // each `{` a block's (a function's, a class's, a statement's) or a list's (`= {`, `T{`, `({`).
      struct Open
      {
        char c;
        bool block;
      };
      std::vector<Open> stack;
      std::vector<size_t> boundary{0}; // per stack size: where the last statement there ended
      auto previousWord = [&](size_t at)
      {
        size_t e = at;
        while (e > 0 && isspace((unsigned char)all[e - 1]))
          --e;
        size_t s = e;
        while (s > 0 && isIdentChar(all[s - 1]))
          --s;
        return std::string_view(all).substr(s, e - s);
      };
      auto blockBrace = [&](size_t at)
      {
        char previous = lastCodeChar(std::string_view(all).substr(boundary.back(), at - boundary.back()));
        if (previous == 0 || previous == ')' || previous == ';' || previous == '{' || previous == '}' || previous == ']' || previous == '"' ||
            previous == ':')
          return true;
        std::string_view word = previousWord(at);
        for (std::string_view keyword : {"else", "do", "try", "const", "noexcept", "override", "final", "mutable"})
          if (word == keyword)
            return true;
        // (a class's, a namespace's or an enum's head: `class A : public B {`)
        // (its comments left out: a class's doc comment's "(different animation, ...)" is no call)
        std::string code;
        for (size_t k = boundary.back(); k < at;)
          if (all.compare(k, 2, "//") == 0)
            k = std::min(all.find('\n', k), at);
          else if (all.compare(k, 2, "/*") == 0)
          {
            size_t e = all.find("*/", k + 2);
            k = e == std::string::npos ? at : std::min(e + 2, at);
            code += ' ';
          }
          else
            code += all[k++];
        std::string_view statement = code;
        if (statement.find('=') != std::string_view::npos || statement.find('(') != std::string_view::npos)
          return false;
        // (an enum's braces hold a list: its entries are not statements)
        for (size_t p = statement.find("enum"); p != std::string_view::npos; p = statement.find("enum", p + 1))
          if ((p == 0 || !isIdentChar(statement[p - 1])) && (p + 4 >= statement.size() || !isIdentChar(statement[p + 4])))
            return false;
        for (std::string_view keyword : {"class", "struct", "union", "namespace"})
          for (size_t p = statement.find(keyword); p != std::string_view::npos; p = statement.find(keyword, p + 1))
            if ((p == 0 || !isIdentChar(statement[p - 1])) && (p + keyword.size() >= statement.size() || !isIdentChar(statement[p + keyword.size()])))
              return true;
        return false;
      };
      // One step of the scan at `at`: returns the next offset. Brackets go on and off the stack.
      size_t groupBlock = SIZE_MAX; // the stack size inside the block the group stands in
      size_t start = SIZE_MAX, end = SIZE_MAX;
      auto nextCode = [&](size_t at)
      {
        while (at < all.size())
        {
          if (all.compare(at, 2, "//") == 0)
            at = std::min(all.find('\n', at), all.size());
          else if (all.compare(at, 2, "/*") == 0)
          {
            size_t e = all.find("*/", at + 2);
            at = e == std::string::npos ? all.size() : e + 2;
          }
          else if (isspace((unsigned char)all[at]))
            ++at;
          else
            break;
        }
        return at;
      };
      for (size_t at = 0; at < all.size() && end == SIZE_MAX;)
      {
        if (at >= starts[i] && groupBlock == SIZE_MAX)
        {
          // At the group: the block it stands in, and where its statement started.
          auto blockAround = [&](size_t depth)
          {
            while (depth > 0 && !stack[depth - 1].block)
              --depth;
            return depth;
          };
          groupBlock = blockAround(stack.size());
          if (caseLabel && groupBlock > 0)
            groupBlock = blockAround(groupBlock - 1); // (the block the switch stands in)
          // (a group that closes brackets of the code before it, glad.c's `} else {` and OpenSSL's `...; } else {`, stands
          // in the statement around them, the whole if: on the platform that closes the most)
          size_t closed = std::max(unpairedBrackets(wt).closed, unpairedBrackets(lt).closed);
          groupBlock = std::min(groupBlock, blockAround(stack.size() - std::min(stack.size(), closed)));
          start = boundary[groupBlock];
        }
        size_t code = nextCode(at);
        if (code != at)
        {
          at = code;
          continue;
        }
        char c = all[at];
        if (size_t literal = quotedEnd(all, at); literal != std::string::npos)
        {
          at = literal;
          continue;
        }
        if (c == '(' || c == '[' || c == '{')
        {
          stack.push_back({c, c == '{' && blockBrace(at)});
          boundary.resize(stack.size() + 1);
          boundary[stack.size()] = at + 1;
        }
        else if (c == ')' || c == ']' || c == '}')
        {
          if (stack.empty())
            return; // (unbalanced: nothing widened)
          bool block = stack.back().block;
          stack.pop_back();
          boundary.resize(stack.size() + 1);
          if (groupBlock != SIZE_MAX && at >= starts[i + 1] && stack.size() < groupBlock)
            end = at; // the block the statement is in ends
          else if (c == '}' && block)
          {
            // (a block a handler or an else follows is not a statement's end: the try's or the if's)
            size_t following = nextCode(at + 1), followingEnd = following;
            while (followingEnd < all.size() && isIdentChar(all[followingEnd]))
              ++followingEnd;
            std::string_view followingWord = std::string_view(all).substr(following, followingEnd - following);
            if (followingWord != "catch" && followingWord != "else")
              boundary[stack.size()] = at + 1;
            if (groupBlock != SIZE_MAX && at >= starts[i + 1] && stack.size() == groupBlock)
            {
              // A block's end ends the statement, unless more of it follows (`};`, `} else`, `});`).
              size_t next = nextCode(at + 1);
              size_t wordEnd = next;
              while (wordEnd < all.size() && isIdentChar(all[wordEnd]))
                ++wordEnd;
              std::string_view word = std::string_view(all).substr(next, wordEnd - next);
              if (next >= all.size() || (all[next] != ';' && all[next] != ',' && all[next] != ')' && all[next] != '(' && word != "else" &&
                  word != "while" && word != "catch"))
                end = at + 1;
            }
          }
        }
        else if (c == ':' && at + 1 < all.size() && all[at + 1] != ':' && (at == 0 || all[at - 1] != ':') &&
                 (previousWord(at) == "public" || previousWord(at) == "private" || previousWord(at) == "protected"))
          boundary[stack.size()] = at + 1; // (an access specifier ends what was before it)
        else if (c == ';')
        {
          // (a statement an else follows is the if's: `if (a) x; else y;`)
          size_t following = nextCode(at + 1), followingEnd = following;
          while (followingEnd < all.size() && isIdentChar(all[followingEnd]))
            ++followingEnd;
          bool elseFollows = std::string_view(all).substr(following, followingEnd - following) == "else";
          if (!elseFollows)
            boundary[stack.size()] = at + 1;
          if (groupBlock != SIZE_MAX && at >= starts[i + 1] && stack.size() == groupBlock && !elseFollows)
            end = at + 1;
        }
        ++at;
      }
      if (start == SIZE_MAX || end == SIZE_MAX || start > starts[i] || end <= starts[i + 1])
        continue;
      // (from the line the statement's code starts on: the white space after the last one stays)
      if (size_t code = std::min(nextCode(start), starts[i]); code > start)
        if (size_t line = all.rfind('\n', code - 1); line != std::string::npos && line >= start)
          start = line + 1;
      // The parts the statement covers: [first, last], cut where it starts and ends in a text part.
      size_t first = 0, last = 0;
      while (first + 1 < w.size() && starts[first + 1] <= start)
        ++first;
      while (last + 1 < w.size() && starts[last + 1] < end)
        ++last;
      first = std::min(first, i); // (an empty group at the statement's start is in it)
      last = std::max(last, i);
      if (!w[first].group.empty())
        start = starts[first];
      if (!w[last].group.empty())
      {
        // (a `;` right after the group goes in too: the statement ends there in a configuration
        // where the group is empty, the tests' option chain without its release-only last link)
        end = starts[last + 1];
        if (size_t next = nextCode(end); next < all.size() && all[next] == ';')
        {
          end = next + 1;
          while (last + 1 < w.size() && starts[last + 1] < end)
            ++last;
        }
      }
      auto widen = [&](std::vector<MarkedPart>& parts)
      {
        std::vector<MarkedPart> out(parts.begin(), parts.begin() + first);
        MarkedPart g;
        g.group = parts[i].group + "+";
        for (size_t k = first; k <= last; ++k)
        {
          if (!parts[k].group.empty())
          {
            g.parts.push_back(parts[k]);
            continue;
          }
          size_t from = k == first ? start - starts[k] : 0, to = k == last ? end - starts[k] : parts[k].text.size();
          if (k == first)
            addText(out, std::string_view(parts[k].text).substr(0, from));
          addText(g.parts, std::string_view(parts[k].text).substr(from, to - from));
          if (k == last)
          {
            out.push_back(std::move(g));
            g = MarkedPart();
            addText(out, std::string_view(parts[k].text).substr(to));
          }
        }
        if (!g.group.empty())
          out.push_back(std::move(g));
        out.insert(out.end(), parts.begin() + last + 1, parts.end());
        parts = std::move(out);
      };
      widen(w);
      widen(l);
      // (on from the widened group, or on with it where one platform's text of it leaves a bracket open: `do {`, whose
      // `} while (...);` is in a later group)
      i = balanced(flattened(w[first].parts)) && balanced(flattened(l[first].parts)) ? first : first - 1;
    }
  }

  // The two configurations' parts as one text: their text parts the same, each group the same (its
  // text once) or written by conditionalGroup. False where a text part differs or the parts do not
  // match (a mark the conversion lost in one of them).
  // With a third configuration (final, FinalRelease's parts; null for none): a group whose release
  // and final texts are the same is chosen by config::debug as above; one whose debug and release
  // texts are the same by config::finalRelease (final the first text); one whose three texts all
  // differ is a problem, reported.
  // dimension: what the first two texts are chosen by (config::debug, or config::platform for
  // --convert-merge-platform, which keeps the groups' marks: keepMarks).
  // before: the text before the parts, for a group within a group: whether the statement of an if has to follow it.
  bool mergeParts(const std::vector<MarkedPart>& debug, const std::vector<MarkedPart>& release, const std::vector<MarkedPart>* final, std::string& out,
                  const std::string& file, MergeReport& report, const MergeDimension& firstDimension = debugDimension, bool keepMarks = false,
                  bool widened = false, std::string_view before = {})
  {
    // (the platforms' groups widened to their statements first, at each level: widenToStatements; a
    // statement one side has widened already, the other's alike first: alignWidened)
    if (&firstDimension == &platformDimension && !final && !widened)
    {
      std::vector<MarkedPart> w = debug, l = release;
      alignWidened(w, l);
      if (w.size() != l.size())
        return false;
      widenToStatements(w, l, std::string(before) + out);
      return mergeParts(w, l, nullptr, out, file, report, firstDimension, keepMarks, true, before);
    }
    if (debug.size() != release.size() || (final && final->size() != debug.size()))
      return false;
    MergeReport reportBefore = report;
    std::string merged;
    auto textBefore = [&] { return std::string(before) + out + merged; };
    size_t skipSemicolon = std::string::npos; // the next text part's `;`, which a statement's group took
    for (size_t i = 0; i < debug.size(); ++i)
    {
      const MarkedPart& d = debug[i];
      const MarkedPart& r = release[i];
      const MarkedPart* f = final ? &(*final)[i] : nullptr;
      // (the platforms' text parts may differ in their comments alone: zlib.h's list of the library's
      // names, gzopen_w Windows' alone; Windows' is written)
      bool sameText = d.text == r.text || (&firstDimension == &platformDimension && withoutComments(d.text) == withoutComments(r.text));
      bool same = d.group == r.group && (!f || f->group == d.group) && (!d.group.empty() || (sameText && (!f || f->text == d.text)));
      if (!same)
      {
        report = reportBefore;
        return false;
      }
      if (d.group.empty())
      {
        merged += skipSemicolon == std::string::npos ? d.text : d.text.substr(0, skipSemicolon) + d.text.substr(skipSemicolon + 1);
        skipSemicolon = std::string::npos;
        continue;
      }
      std::string inner;
      // (a widened group's texts are its platforms' whole statements: chosen as they are; the
      // configurations' merge after it merges inside it, its groups' marks kept)
      bool wholeStatements = &firstDimension == &platformDimension && widenedGroup(d.group);
      // (a widened group both texts have alike, an earlier merge's, as --convert-merge-flag's
      // variants meet one: once, as it is)
      if (wholeStatements && flattenedMarked(d.parts) == flattenedMarked(r.parts))
      {
        std::string same = flattenedMarked(d.parts);
        merged += keepMarks ? markedLike(d, same) : same;
        continue;
      }
      bool nested = std::any_of(d.parts.begin(), d.parts.end(), [](const MarkedPart& part) { return !part.group.empty(); });
      if (!wholeStatements && mergeParts(d.parts, r.parts, f ? &f->parts : nullptr, inner, file, report, firstDimension, keepMarks, false,
                                         nested ? textBefore() : std::string()))
      {
        // (a use of a statement macro that is nothing in every configuration, ThorVG's `if (ret) TVGERR(...);`, whose `;`
        // the conversion left after its marks: `{}` where it is an if's, an else's or a loop's statement, as the conversion
        // of one configuration writes it; kpp refuses `if (ret) ;`)
        const MarkedPart* next = i + 1 < debug.size() && debug[i + 1].group.empty() ? &debug[i + 1] : nullptr;
        size_t semicolon = next && !keepMarks && blankText(inner) ? next->text.find_first_not_of(" \t") : std::string::npos;
        if (semicolon != std::string::npos && next->text[semicolon] == ';' && statementWanted(textBefore()))
        {
          inner = "{}";
          skipSemicolon = semicolon;
        }
        merged += keepMarks ? markedLike(d, inner) : inner;
      }
      else if (auto choice = report.choices.find(file + " " + d.group); !keepMarks && choice != report.choices.end())
      {
        merged += flattened(choice->second == "release" ? r.parts : choice->second == "final" && f ? f->parts : d.parts);
        report.chosen.insert(choice->first);
      }
      else
      {
        std::string dt = wholeStatements ? flattenedMarked(d.parts) : flattened(d.parts);
        std::string rt = wholeStatements ? flattenedMarked(r.parts) : flattened(r.parts);
        std::string ft = f ? flattened(f->parts) : rt;
        const MergeDimension* dimension = &firstDimension;
        std::string on = dt, off = rt;
        if (ft != rt)
        {
          // All three differ (an IMGUI_ENABLED block that FinalRelease leaves out, its DEBUG groups
          // inside): the debug and release texts made one first, chosen by config::debug, and that
          // text against the final one by config::finalRelease (conditionalGroup joins a `when` in
          // it: `when (!config::finalRelease && config::debug)`).
          if (dt != rt)
          {
            std::string debugAndRelease;
            if (!mergeParts(d.parts, r.parts, nullptr, debugAndRelease, file, report, debugDimension, false, false, textBefore()))
              debugAndRelease = conditionalGroup(dt, rt, textBefore(), file + " (#if group " + d.group + ")", report, debugDimension);
            off = debugAndRelease;
            ++report.allThree;
          }
          dimension = &finalDimension;
          on = ft;
          ++report.final;
        }
        // (an assert is the configuration's own, config::debug's; a release_assert is in every build)
        else if (&firstDimension == &debugDimension && differsByAsserts(dt, rt))
        {
          merged += dt;
          ++report.byAsserts;
          continue;
        }
        // (comments alone, no code in either text: a comment of one side alone, the converter's `// macro written out
        // at its uses: X` where one configuration defines X (OpenTTD's WITHOUT_COCOA on Linux and not on macOS), or
        // the same comment in both, white space aside: the comment, once, which needs no condition, where `if
        // constexpr` blocks held it alone; comments that differ keep their conditions, which say whose each is)
        auto spaced = [](const std::string& text)
        {
          std::string words;
          for (char c : text)
            if (!isspace((unsigned char)c))
              words += c;
            else if (!words.empty() && words.back() != ' ')
              words += ' ';
          if (!words.empty() && words.back() == ' ')
            words.pop_back();
          return words;
        };
        if (blankText(withoutComments(on)) && blankText(withoutComments(off)) &&
            (blankText(on) || blankText(off) || spaced(on) == spaced(off)))
        {
          std::string kept = blankText(on) ? off : on;
          merged += keepMarks ? markedLike(d, kept) : kept;
          continue;
        }
        // Links of an if-else chain that one configuration alone has: each link's condition joined
        // with the configuration's (elseLinksWhen).
        if (blankText(on) != blankText(off) && (dimension != &platformDimension || mergingVariants))
          if (std::string joined = elseLinksWhen(blankText(on) ? off : on, blankText(on) ? dimension->off : dimension->on); !joined.empty())
          {
            merged += keepMarks ? markedLike(d, joined) : joined;
            ++report.conditional;
            continue;
          }
        // (links of an if-else chain on both sides, which differ, an earlier variant's joined links among
        // them: each side's joined with its own condition, one chain; the two conditions exclude each
        // other, so each build takes the links it had. An `if constexpr` block cannot start with `else`.)
        if (mergingVariants && !blankText(on) && !blankText(off) && codeStart(on).substr(0, 4) == "else" && codeStart(off).substr(0, 4) == "else")
        {
          std::string first = elseLinksWhen(on, dimension->on), second = elseLinksWhen(off, dimension->off);
          if (!first.empty() && !second.empty())
          {
            std::string joined = first + second;
            merged += keepMarks ? markedLike(d, joined) : joined;
            ++report.conditional;
            continue;
          }
        }
        // A macro's use within a line (its id `FILE:@OFFSET`): as a statement, the `;` after it
        // closes it, `if constexpr (config::debug) { debug; } else { release; }`.
        bool inLine = on.find('\n') == std::string::npos && off.find('\n') == std::string::npos;
        // Literals that differ (a string macro's use with the literals it joins, InputState's
        // `"left-" "windows"` on Windows, `"left-" "super"` on Linux): one expression choosing,
        // `(config::platform == Platform::Windows ? "left-" "windows" : "left-" "super")`. Both arms
        // compile everywhere, being literals.
        if (inLine && onlyLiterals(on) && onlyLiterals(off))
        {
          std::string chosen = "(" + std::string(dimension->on) + " ? " + withoutOuterSpace(on) + " : " + withoutOuterSpace(off) + ")";
          merged += keepMarks ? markedLike(d, chosen) : chosen;
          ++report.conditional;
          continue;
        }
        const MarkedPart* next = i + 1 < debug.size() && debug[i + 1].group.empty() ? &debug[i + 1] : nullptr;
        size_t semicolon = next ? next->text.find_first_not_of(" \t") : std::string::npos;
        if (inLine && semicolon != std::string::npos && next->text[semicolon] == ';' && statementAfter(textBefore()) &&
            !(statementWanted(textBefore()) && (severalStatements(on) || severalStatements(off))))
        {
          auto statement = [](const std::string& text) { return blankText(text) ? std::string() : " " + text + ";"; };
          std::string chosen = blankText(on) ? "if constexpr (" + std::string(dimension->off) + ") {" + statement(off) + " }"
                                             : "if constexpr (" + std::string(dimension->on) + ") {" + statement(on) + " }" +
                                                 (blankText(off) ? "" : " else {" + statement(off) + " }");
          merged += keepMarks ? markedLike(d, chosen) : chosen;
          ++report.conditional;
          skipSemicolon = semicolon;
        }
        else
        {
          std::string chosen = conditionalGroup(on, off, textBefore(), file + " (#if group " + d.group + ")", report, *dimension);
          merged += keepMarks ? markedLike(d, chosen) : chosen;
        }
      }
    }
    out += merged;
    return true;
  }

  // (final: FinalRelease's text, or null without a third configuration)
  std::string mergedConfigurations(const std::string& file, const std::string& debug, const std::string& release, const std::string* final,
                                   MergeReport& report)
  {
    std::vector<MarkedPart> d, r, f;
    size_t a = 0, b = 0, c = 0;
    std::vector<std::string> openD, openR, openF;
    if (!parseMarked(debug, a, "", d, openD) || !parseMarked(release, b, "", r, openR) || (final && !parseMarked(*final, c, "", f, openF)))
    {
      report.problems.push_back(file + ": its #if marks do not nest");
      return debug;
    }
    std::string out;
    if (mergeParts(d, r, final ? &f : nullptr, out, file, report))
      return out;
    // (the first line where they differ: debug's and release's, else release's and final's)
    std::string fd = flattened(d), fr = flattened(r);
    const char* firstName = "debug";
    const char* secondName = "release";
    if (final && fd == fr)
    {
      fr = flattened(f);
      firstName = "release";
      secondName = "final";
    }
    size_t at = 0, line = 1;
    while (at < fd.size() && at < fr.size() && fd[at] == fr[at])
      line += fd[at++] == '\n';
    size_t lineStart = fd.rfind('\n', at == 0 ? 0 : at - 1);
    lineStart = lineStart == std::string::npos ? 0 : lineStart + 1;
    report.problems.push_back(file + ":" + std::to_string(line) + ": the configurations differ outside an #if group (" + firstName + " `" +
                              firstLine(fd.substr(lineStart)) + "`, " + secondName + " `" + firstLine(fr.substr(lineStart)) + "`)");
    return fd;
  }

  // A library's c-imports.kpp: the debug one's imports, then the release one's it lacks (an import is
  // harmless where nothing uses it).
  std::string mergedImports(const std::string& debug, const std::string& release)
  {
    std::string out = debug;
    if (!out.empty() && out.back() != '\n')
      out += '\n';
    for (size_t start = 0; start < release.size();)
    {
      size_t e = release.find('\n', start);
      if (e == std::string::npos)
        e = release.size();
      std::string line = release.substr(start, e - start);
      if (line.rfind("extern \"C\" import", 0) == 0 && debug.find(line) == std::string::npos)
        out += line + "\n";
      start = e + 1;
    }
    return out;
  }
}

int convertMerge(const std::filesystem::path& debugDir, const std::filesystem::path& releaseDir, const std::filesystem::path& outDir,
                 const std::filesystem::path& choicesFile, const std::filesystem::path& finalDir)
{
  MergeReport report;
  // The groups whose texts no `if constexpr` can choose between (an expression's part), each taken
  // from one configuration for all: `FILE GROUP debug|release|final  why`, reviewed by hand.
  if (!choicesFile.empty())
  {
    std::string text;
    if (!readFile(choicesFile, text))
      report.problems.push_back(choicesFile.generic_string() + ": cannot be read");
    for (size_t start = 0; start < text.size();)
    {
      size_t e = text.find('\n', start);
      if (e == std::string::npos)
        e = text.size();
      std::string line = text.substr(start, e - start);
      start = e + 1;
      if (line.empty() || line[0] == '#')
        continue;
      char file[512], group[256], configuration[16];
      if (sscanf(line.c_str(), "%511s %255s %15s", file, group, configuration) == 3 &&
          (std::string(configuration) == "debug" || std::string(configuration) == "release" || std::string(configuration) == "final"))
        report.choices[std::string(file) + " " + group] = configuration;
      else
        report.problems.push_back(choicesFile.generic_string() + ": not `FILE GROUP debug|release|final why`: " + line);
    }
  }
  std::map<std::string, std::string> merged; // the converted files, by path below outDir
  size_t files = 0;
  std::error_code ec;
  // (the last merge writes the checkout: its .kpp files with the code style's empty lines)
  auto write = [&](const std::string& rel, const std::string& text)
  {
    std::filesystem::path target = outDir / rel;
    std::filesystem::create_directories(target.parent_path(), ec);
    writeConvertedFile(target, target.extension() == ".kpp" ? withStyleEmptyLines(text) : text);
  };
  for (const auto& entry : std::filesystem::recursive_directory_iterator(debugDir, ec))
  {
    if (!entry.is_regular_file(ec))
      continue;
    std::string rel = entry.path().lexically_relative(debugDir).generic_string();
    std::string debug, release, final;
    readFile(entry.path(), debug);
    if (entry.path().extension() != ".kpp")
    {
      write(rel, debug); // CONVERSION.md, the configured headers
      continue;
    }
    ++files;
    if (!readFile(releaseDir / rel, release))
    {
      report.problems.push_back(rel + ": only the debug configuration writes it");
      merged[rel] = debug;
    }
    else if (!finalDir.empty() && !readFile(finalDir / rel, final))
    {
      report.problems.push_back(rel + ": the final configuration does not write it");
      merged[rel] = mergedConfigurations(rel, debug, release, nullptr, report);
    }
    else if (debug == release && (finalDir.empty() || final == release) && debug.find("/*kpp:") == std::string::npos)
      write(rel, debug); // (a hand-written file, or one without an #if)
    else if (entry.path().filename().string().rfind("c-imports", 0) == 0) // (c-imports-windows.kpp, c-imports-linux.kpp too)
      merged[rel] = finalDir.empty() ? mergedImports(debug, release) : mergedImports(mergedImports(debug, release), final);
    else
      merged[rel] = mergedConfigurations(rel, debug, release, finalDir.empty() ? nullptr : &final, report);
  }
  for (const auto& entry : std::filesystem::recursive_directory_iterator(releaseDir, ec))
    if (entry.is_regular_file(ec) && entry.path().extension() == ".kpp" &&
        !std::filesystem::exists(debugDir / entry.path().lexically_relative(releaseDir), ec))
      report.problems.push_back(entry.path().lexically_relative(releaseDir).generic_string() + ": only the release configuration writes it");
  if (!finalDir.empty())
    for (const auto& entry : std::filesystem::recursive_directory_iterator(finalDir, ec))
      if (entry.is_regular_file(ec) && entry.path().extension() == ".kpp" &&
          !std::filesystem::exists(debugDir / entry.path().lexically_relative(finalDir), ec))
        report.problems.push_back(entry.path().lexically_relative(finalDir).generic_string() + ": only the final configuration writes it");
  // The cleanups again, now that the marks are gone: an #if group's marks held a namespace open, and
  // their lines stood between blank ones.
  std::set<std::string> holding;
  for (const auto& [rel, text] : merged)
    noteNamespacesHolding(text, holding);
  size_t namespacesRemoved = 0, namespacesKept = 0, blankLines = 0;
  for (auto& [rel, text] : merged)
    write(rel, withTidyBlankLines(withoutEmptyNamespaces(text, holding, namespacesRemoved, namespacesKept), blankLines));
  // (a choice of a file this merge has not, the tests' in the conversion without them, is another
  // merge's)
  for (const auto& [key, configuration] : report.choices)
    if (!report.chosen.count(key) && std::filesystem::exists(debugDir / key.substr(0, key.find(' ')), ec))
      report.problems.push_back(choicesFile.generic_string() + ": `" + key + "` chooses for no group whose configurations differ");
  std::string summary = "\n## The two configurations made one (kpp --convert-merge)\n\n- files: " + std::to_string(files) +
                        "\n- #if groups whose configurations differ, written with `when (config::debug)` and `if constexpr (config::debug)` (design.md 19): " + std::to_string(report.conditional) +
                        "\n- their declarations, each `when (config::debug)` or `when (!config::debug)`: " + std::to_string(report.when) +
                        "\n- their declarations whose initializer alone differs, `= config::debug ? a : b`: " + std::to_string(report.perConfiguration) +
                        "\n- groups whose final text alone differs (FinalRelease's), written with `when (config::finalRelease)` and `if constexpr (config::finalRelease)`: " +
                        std::to_string(report.final) + "\n- groups whose debug, release and final texts all differ (problems): " + std::to_string(report.allThree) +
                        "\n- groups whose configurations differ by asserts alone, written as the debug one (kpp's assert is the configuration's): " +
                        std::to_string(report.byAsserts) + "\n- groups taken from one configuration (" + choicesFile.filename().string() + "): " +
                        std::to_string(report.chosen.size()) + "\n- empty namespaces removed once the marks were gone: " + std::to_string(namespacesRemoved) +
                        "\n- problems: " + std::to_string(report.problems.size()) + "\n";
  for (const std::string& p : report.problems)
    summary += "  - " + p + "\n";
  writeConvertedFile(outDir / "CONVERSION.md", summary, "ab");
  printf("convert-merge: %zu files, %zu groups whose configurations differ (%zu declarations when, %zu initializers chosen by the configuration), %zu of them final's, %zu differing by asserts alone, %zu problems\n",
         files, report.conditional, report.when, report.perConfiguration, report.final, report.byAsserts, report.problems.size());
  for (const std::string& p : report.problems)
    fprintf(stderr, "convert-merge: %s\n", p.c_str());
  return report.problems.empty() ? 0 : 1;
}

// --- one configuration's two platforms made one (CONVERSION.md TODO 17) ---

int convertMergePlatform(const std::filesystem::path& windowsDir, const std::filesystem::path& linuxDir, const std::filesystem::path& outDir,
                         const std::string& firstPlatforms, const std::string& secondPlatforms)
{
  // (windowsDir and linuxDir: the first and the second platforms' conversions, Windows' and Linux's
  // unless firstPlatforms and secondPlatforms name others)
  setMergePlatforms(firstPlatforms, secondPlatforms);
  MergeReport report;
  std::error_code ec;
  size_t files = 0, onePlatform = 0;
  auto write = [&](const std::string& rel, const std::string& text)
  {
    std::filesystem::path target = outDir / rel;
    std::filesystem::create_directories(target.parent_path(), ec);
    writeConvertedFile(target, text);
  };
  // (a file one platform alone has: its declarations are that platform's)
  auto alone = [&](const std::string& text, const std::string& condition)
  {
    ++onePlatform;
    // (a file that requires a platform already, one an earlier merge made: its own condition stays)
    if (text.rfind("requires config::platform", 0) == 0)
      return text;
    // (one that requires a build variant, --convert-merge-flag's: both conditions, a file has one requires)
    if (text.rfind("requires ", 0) == 0)
    {
      size_t semi = text.find(";\n");
      if (semi != std::string::npos)
        return "requires (" + condition + ") && (" + text.substr(9, semi - 9) + ");\n" + text.substr(semi + 2);
    }
    return "requires " + condition + ";\n" + text;
  };
  // The imports of x86's headers (splitImports), every platform's, by the file they go to beside an imports
  // file, one that requires x86-64 (an import cannot be `when`): each side's own such file, an earlier
  // merge's, adds to it, and it is written once both sides are read.
  std::map<std::string, std::string> x86Imports;
  auto writeX86Imports = [&](const std::string& rel, const std::string& text)
  {
    std::string& imports = x86Imports[rel];
    for (size_t start = 0; start < text.size();)
    {
      size_t e = std::min(text.find('\n', start), text.size());
      std::string line = text.substr(start, e - start);
      start = e + 1;
      if (line.rfind("extern \"C\" import", 0) == 0 && imports.find(line + "\n") == std::string::npos)
        imports += line + "\n";
    }
  };
  auto x86ImportsFile = [](const std::filesystem::path& path, const std::string& text)
  {
    return path.filename().string().rfind("c-imports", 0) == 0 && text.rfind("requires config::arch == Arch::X86_64;", 0) == 0;
  };
  // An imports file: the imports both have, then each platform's own in a file of its own, which
  // requires the platform (an import cannot be `when`).
  std::map<std::string, std::string> platformImports;
  auto splitImports = [&](const std::string& rel, const std::string& windows, const std::string& linux)
  {
    auto lines = [](const std::string& text)
    {
      std::vector<std::string> out;
      for (size_t start = 0; start < text.size();)
      {
        size_t e = text.find('\n', start);
        if (e == std::string::npos)
          e = text.size();
        out.push_back(text.substr(start, e - start));
        start = e + 1;
      }
      return out;
    };
    std::vector<std::string> w = lines(windows), l = lines(linux);
    std::string common, windowsOnly, linuxOnly, x86;
    // (intrin.h is every platform's: off Windows the C import takes immintrin.h and x86intrin.h for
    // it, where the game's SSE code finds _mm_ names its Linux branches include no header for. And
    // x86's alone, a header kpp refuses for another processor (design.md, "Stage 7, AArch64"): its
    // import is in a file of its own beside, which requires x86-64, as the game's c-imports-x86.kpp)
    auto x86Import = [](const std::string& line) { return line.rfind("extern \"C\" import \"intrin.h\";", 0) == 0; };
    for (const std::string& line : w)
      if (x86Import(line))
        x86 += x86.find(line) == std::string::npos ? line + "\n" : "";
      else if (line.rfind("extern \"C\" import", 0) != 0 || std::find(l.begin(), l.end(), line) != l.end())
        common += line + "\n";
      else
        windowsOnly += line + "\n";
    for (const std::string& line : l)
      if (x86Import(line))
        x86 += x86.find(line) == std::string::npos ? line + "\n" : "";
      else if (line.rfind("extern \"C\" import", 0) == 0 && std::find(w.begin(), w.end(), line) == w.end())
        linuxOnly += line + "\n";
    write(rel, common);
    std::string stem = rel.substr(0, rel.size() - 4);
    if (!x86.empty())
      writeX86Imports(stem + "-x86.kpp", x86);
    if (!windowsOnly.empty())
      write(stem + "-" + platformOnName + ".kpp", "requires " + platformOn + ";\n" + windowsOnly);
    if (!linuxOnly.empty())
      write(stem + "-" + platformOffName + ".kpp", "requires " + platformOff + ";\n" + linuxOnly);
  };
  for (const auto& entry : std::filesystem::recursive_directory_iterator(windowsDir, ec))
  {
    if (!entry.is_regular_file(ec))
      continue;
    std::string rel = entry.path().lexically_relative(windowsDir).generic_string();
    std::string windows, linux;
    readFile(entry.path(), windows);
    bool both = readFile(linuxDir / rel, linux);
    if (entry.path().extension() != ".kpp")
    {
      write(rel, windows); // CONVERSION.md (Windows'), the configured headers
      continue;
    }
    ++files;
    if (x86ImportsFile(entry.path(), windows))
    {
      writeX86Imports(rel, windows);
      writeX86Imports(rel, linux);
      continue;
    }
    if (!both)
    {
      write(rel, alone(windows, platformOn));
      continue;
    }
    if (entry.path().filename().string().rfind("c-imports", 0) == 0)
    {
      splitImports(rel, windows, linux);
      continue;
    }
    // A file whose code is all in #if groups the other platform leaves out (the DX11 files, inside
    // `#if defined(WIN32)`): a file of the one platform, its text as converted.
    if (lastCodeChar(linux) == 0 && lastCodeChar(windows) != 0)
    {
      write(rel, alone(windows, platformOn));
      continue;
    }
    if (lastCodeChar(windows) == 0 && lastCodeChar(linux) != 0)
    {
      write(rel, alone(linux, platformOff));
      continue;
    }
    // Texts whose code is the same, their comments not: Windows' text.
    if (windows != linux && withoutComments(windows) == withoutComments(linux))
    {
      write(rel, windows);
      continue;
    }
    unionForwardDeclarations(windows, linux);
    std::vector<MarkedPart> w, l;
    size_t a = 0, b = 0;
    std::vector<std::string> openW, openL;
    std::string out;
    if (!parseMarked(windows, a, "", w, openW) || !parseMarked(linux, b, "", l, openL))
      report.problems.push_back(rel + ": its #if marks do not nest");
    else if (mergeParts(w, l, nullptr, out, rel, report, platformDimension, true))
    {
      write(rel, out);
      continue;
    }
    else
    {
      std::string fw = flattened(w), fl = flattened(l);
      size_t at = 0, line = 1;
      while (at < fw.size() && at < fl.size() && fw[at] == fl[at])
        line += fw[at++] == '\n';
      size_t lineStart = fw.rfind('\n', at == 0 ? 0 : at - 1);
      lineStart = lineStart == std::string::npos ? 0 : lineStart + 1;
      report.problems.push_back(rel + ":" + std::to_string(line) + ": the platforms differ outside an #if group (windows `" + firstLine(fw.substr(lineStart)) +
                                "`, linux `" + firstLine(fl.substr(lineStart)) + "`)");
    }
    write(rel, windows);
  }
  for (const auto& entry : std::filesystem::recursive_directory_iterator(linuxDir, ec))
    if (entry.is_regular_file(ec) && entry.path().extension() == ".kpp")
    {
      std::string rel = entry.path().lexically_relative(linuxDir).generic_string();
      if (std::filesystem::exists(windowsDir / rel, ec))
        continue;
      std::string linux;
      readFile(entry.path(), linux);
      ++files;
      if (x86ImportsFile(entry.path(), linux))
        writeX86Imports(rel, linux);
      else
        write(rel, alone(linux, platformOff));
    }
  for (const auto& [rel, imports] : x86Imports)
    write(rel, "requires config::arch == Arch::X86_64; // (x86's alone: the SSE and bit scan intrinsics)\n" + imports);
  printf("convert-merge-platform: %zu files, %zu groups whose platforms differ, %zu files of one platform, %zu problems\n", files, report.conditional,
         onePlatform, report.problems.size());
  for (const std::string& problem : report.problems)
    fprintf(stderr, "convert-merge-platform: %s\n", problem.c_str());
  return report.problems.empty() ? 0 : 1;
}

// --- the build's variants made one (design.md 12, "Build variants as config constants") ---

// Two conversions of the same configuration and platform for builds of the game that differ by a
// variant (Steam's and the standalone one, the demo and the full game ...), the first's builds all
// with CONDITION false, the second's all with it true: made one as two platforms are, each #if group
// whose texts differ chosen by CONDITION with `when` and `if constexpr`, the marks kept for the merges
// after. Each side may be a merge already; the result is right for each build merged in (convert.cmd
// merges the packages' builds alone, each variant's constant set by build.kpp's configurations).
int convertMergeFlag(const std::filesystem::path& offDir, const std::filesystem::path& onDir, const std::filesystem::path& outDir, const std::string& condition)
{
  mergingVariants = true;
  return convertMergePlatform(offDir, onDir, outDir, "!" + condition, condition);
}

// `this` is a reference (design.md 23d; kpp --convert-this-reference DIR...): C++'s spellings of the object written
// kpp's, in a converted file's text, by its tokens (never a comment or a string), as the option's meaning takes
// them: `this->x` as `this.x`, `this->*p` as `this.*p`; `*this` as `this` (C++'s never calls a class's operator*),
// `(*this).x` as `this.x`, `*this` as a condition (an if's, a while's, an assert's, an operand of `&&`, `||` or `?`) as `bool(this)` (a class's conversion to bool); any other `this` is C++'s pointer, written `&this` (passed, returned, stored, compared,
// deleted, `[this]`). `this.x` and `&this`, which required `this.`'s fixes and hand-written text may have, stay.
static std::string withThisAsReference(const std::string& text, size_t counts[3])
{
  if (text.find("this") == std::string::npos)
    return text;
  SymbolTable symbols;
  LexResult lexed = lex(text, symbols);
  const std::vector<Token>& toks = lexed.tokens;
  auto spell = [&](int64_t t)
  {
    return t < 0 || size_t(t) >= toks.size() ? std::string_view() : std::string_view(text).substr(toks[size_t(t)].offset, toks[size_t(t)].length);
  };
  // (what is before a `(` that makes it no call's: a statement's word, an operator)
  auto calls = [&](int64_t t)
  {
    std::string_view s = spell(t);
    if (s.empty() || s == "return" || s == "case" || s == "throw" || s == "else" || s == "co_return" || s == "co_yield" || s == "co_await")
      return false;
    return s == ")" || s == "]" || s == ">" || isalnum((unsigned char)s[0]) || s[0] == '_';
  };
  struct Edit
  {
    size_t offset, length;
    std::string text;
  };
  std::vector<Edit> edits;
  for (int64_t t = 0; t < int64_t(toks.size()); ++t)
  {
    if (spell(t) != "this")
      continue;
    std::string_view next = spell(t + 1), previous = spell(t - 1);
    if (next == "->" || next == "->*")
    {
      edits.push_back({toks[size_t(t + 1)].offset, next.size(), next == "->" ? "." : ".*"});
      ++counts[0];
    }
    else if ((next == "." || next == ".*" || previous == "&") && !(previous == "*" && next == ".*"))
      continue;
    else if (previous == "*")
    {
      bool parenthesized = spell(t - 2) == "(" && next == ")" && spell(t + 2) == "." && !calls(t - 3);
      // (a class's conversion to bool as a condition: `if (this)` is the error "never null", design.md 23d)
      std::string_view before = spell(t - 2);
      auto oneOf = [](std::string_view x, std::initializer_list<std::string_view> list) { return std::find(list.begin(), list.end(), x) != list.end(); };
      bool condition = (oneOf(next, {"?", "&&", "||"}) && !oneOf(before, {"==", "!=", "<", ">", "<=", ">=", "<=>", "+", "-", "*", "/", "%", "&", "|", "^", "<<", ">>", "!", "~"})) ||
                       (oneOf(before, {"&&", "||"}) && oneOf(next, {")", ";", ","})) ||
                       (before == "(" && next == ")" && (spell(t - 3) == "if" || spell(t - 3) == "while")) ||
                       // (an assert's: `assert(*this, "...")`, Unreal's checkf(*this, ...) in Utf8Iterator.cpp)
                       (before == "(" && oneOf(next, {")", ","}) && oneOf(spell(t - 3), {"assert", "release_assert"}));
      if (condition)
        edits.push_back({toks[size_t(t - 1)].offset, toks[size_t(t)].offset + toks[size_t(t)].length - toks[size_t(t - 1)].offset, "bool(this)"});
      else if (parenthesized)
      {
        edits.push_back({toks[size_t(t - 2)].offset, toks[size_t(t)].offset - toks[size_t(t - 2)].offset, ""});
        edits.push_back({toks[size_t(t + 1)].offset, 1, ""});
      }
      else
        edits.push_back({toks[size_t(t - 1)].offset, toks[size_t(t)].offset - toks[size_t(t - 1)].offset, ""});
      ++counts[1];
    }
    else
    {
      if (next == "[")
      {
        edits.push_back({toks[size_t(t)].offset, 0, "(&"});
        edits.push_back({toks[size_t(t)].offset + toks[size_t(t)].length, 0, ")"});
      }
      else
        edits.push_back({toks[size_t(t)].offset, 0, "&"});
      ++counts[2];
    }
  }
  if (edits.empty())
    return text;
  std::sort(edits.begin(), edits.end(), [](const Edit& a, const Edit& b) { return a.offset > b.offset; });
  std::string out = text;
  for (const Edit& e : edits)
    out.replace(e.offset, e.length, e.text);
  // (continuation lines keep their alignment: `this->x(` is one shorter as `this.x(`, AlignContinuations.inl)
  return alignedAsBefore(text, out);
}

int convertThisReference(const std::vector<std::filesystem::path>& directories)
{
  size_t files = 0, counts[3] = {0, 0, 0};
  for (const std::filesystem::path& directory : directories)
  {
    std::error_code ec;
    if (!std::filesystem::is_directory(directory, ec))
    {
      fprintf(stderr, "convert-this-reference: %s is no directory\n", directory.generic_string().c_str());
      return 1;
    }
    for (const auto& entry : std::filesystem::recursive_directory_iterator(directory))
    {
      if (!entry.is_regular_file() || entry.path().extension() != ".kpp")
        continue;
      std::string text;
      if (!readFile(entry.path(), text))
      {
        fprintf(stderr, "convert-this-reference: cannot read %s\n", entry.path().generic_string().c_str());
        return 1;
      }
      std::string written = withThisAsReference(text, counts);
      if (written != text)
      {
        writeConvertedFile(entry.path(), written);
        ++files;
      }
    }
  }
  printf("convert-this-reference: %zu files: this-> written this. %zu, *this written this %zu, this written &this %zu\n", files, counts[0], counts[1], counts[2]);
  return 0;
}

int convertStyle(const std::vector<std::filesystem::path>& paths)
{
  std::vector<std::filesystem::path> files;
  for (const std::filesystem::path& path : paths)
  {
    std::error_code ec;
    if (std::filesystem::is_regular_file(path, ec))
      files.push_back(path);
    else if (std::filesystem::is_directory(path, ec))
    {
      for (const auto& entry : std::filesystem::recursive_directory_iterator(path))
        if (entry.is_regular_file() && entry.path().extension() == ".kpp")
          files.push_back(entry.path());
    }
    else
    {
      fprintf(stderr, "convert-style: %s is no file or directory\n", path.generic_string().c_str());
      return 1;
    }
  }
  size_t changed = 0;
  for (const std::filesystem::path& file : files)
  {
    std::string text;
    if (!readFile(file, text))
    {
      fprintf(stderr, "convert-style: cannot read %s\n", file.generic_string().c_str());
      return 1;
    }
    std::string written = withStyleEmptyLines(text);
    if (written != text)
    {
      writeConvertedFile(file, written);
      ++changed;
    }
  }
  printf("convert-style: %zu of %zu files changed\n", changed, files.size());
  return 0;
}

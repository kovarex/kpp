// FileConverterTokens.inl: FileConverter's members: macro expansion, printf and the token pass.
// Part of convert.cpp, included in struct FileConverter's body in Converter/FileConverter.hpp (a file of its own since 2026-11-05, moved without a change).

    // A macro argument as `#x` makes it a string literal, by C's rule: the white space between its
    // tokens, line breaks too (an argument may span lines: a release_assert of a long condition),
    // becomes one space, none at its ends, and the `"` and `\` of its string and character
    // literals are escaped.
    static std::string stringized(const std::string& argument)
    {
      std::string out = "\"";
      bool space = false;
      for (size_t i = 0; i < argument.size();)
      {
        char c = argument[i];
        // (a comment is a space, as C replaces it before it stringizes: `S(f(1 /* it's one */, 2))` is "f(1 , 2)"; until
        // 2026-12-20 the comment was in the string, and a quote in it opened a literal)
        size_t comment = commentEnd(argument, i);
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || comment != std::string::npos)
        {
          space = out.size() > 1;
          i = comment != std::string::npos ? comment : i + 1;
          continue;
        }
        if (space)
          out += ' ';
        space = false;
        if (const size_t end = quotedEnd(argument, i); end != std::string::npos)
        {
          // (a literal's spelling: in a raw string literal its line ends too, in another none, as a `\` before one takes it out)
          const bool raw = rawStringEnd(argument, i) != std::string_view::npos;
          for (size_t k = i; k < end; ++k)
          {
            const size_t lineEnd = argument.compare(k + 1, 1, "\r") == 0 ? k + 2 : k + 1;
            if (argument[k] == '\\' && !raw && lineEnd < end && argument[lineEnd] == '\n')
              k = lineEnd;
            else if (argument[k] == '\n')
              out += "\\n";
            else if (argument[k] != '\r')
              out += argument[k] == '"' || argument[k] == '\\' ? std::string("\\") + argument[k] : std::string(1, argument[k]);
          }
          i = end;
          continue;
        }
        out += c;
        ++i;
      }
      return out + "\"";
    }

    // Whether a macro is variadic: its last parameter is `...`, which __VA_ARGS__ stands for.
    static bool variadic(const LocalMacro& m) { return !m.params.empty() && m.params.back() == "..."; }
    // Whether a use with count arguments fits the macro: one each, or for a variadic macro any number
    // for the `...` (none included). Fewer are empty, as the game's compiler (MSVC) has it:
    // UpgradableEntity's FOR_EACH_SUPPORTED_TYPE(DEFINE_ENUM_ENTRY,) passes DEFINE_ENUM_ENTRY(type, _)
    // one argument once its empty __VA_ARGS__ takes the comma along.
    static bool argumentsFit(const LocalMacro& m, size_t count)
    {
      return variadic(m) || count <= m.params.size();
    }

    // The body of a local macro with its parameters replaced by the argument texts; `#x` quotes,
    // `##` pastes. __VA_ARGS__ is the arguments of a variadic macro's `...`, joined by commas; when
    // there are none, a comma right before it goes too, as the game's compiler (MSVC) has it, and
    // C++20's `__VA_OPT__(x)` goes (withVaOpt).
    // An argument passed on from one macro to another: its rewritten text and its spelling, between
    // \x01, \x02 and \x03, until the inner macro takes one of them (untagged).
    static std::string taggedArgument(const std::string& rewritten, const std::string& spelling)
    {
      return "\x01" + untagged(rewritten, true) + "\x02" + untagged(spelling, false) + "\x03";
    }
    static std::string withoutProtection(std::string text)
    {
      text.erase(std::remove_if(text.begin(), text.end(), [](char c) { return c == '\x04' || c == '\x05'; }), text.end());
      return text;
    }
    // A rescan's marks (rescanPainted), in its text until the expansion is written: before a name C replaces no more,
    // paintedName; around an argument an inner macro's expansion put in, text of that use's context, useTextOpen and
    // useTextClose. (Characters no other mark uses: \x10 to \x13 are Catch2's test marks, NativeTests.inl, which a
    // rescan keeps.)
    static constexpr char paintedName = '\x14', useTextOpen = '\x15', useTextClose = '\x16';
    static std::string withoutRescanMarks(std::string text)
    {
      auto mark = [](char c) { return c == paintedName || c == useTextOpen || c == useTextClose; };
      text.erase(std::remove_if(text.begin(), text.end(), mark), text.end());
      return text;
    }
    // Before a name in an argument's spelling (preExpandedSpelling), one of a macro whose text C++ puts in there and the
    // conversion does not know (isSystemMacroName): the name stands for it, but in a string (knownSpelling).
    static constexpr char unknownText = '\x1a';
    static std::string withoutUnknownTexts(std::string text)
    {
      text.erase(std::remove(text.begin(), text.end(), unknownText), text.end());
      return text;
    }
    // An argument's spelling as the macro named makes a string of it at useOffset: C++'s string has the text of a system
    // header's or the compiler's macro that stands in it, `"%" SPELL(PATH_MAX) "s"` being "%4096s", so one whose text the
    // conversion does not know is an error.
    std::string knownSpelling(std::string spelling, const std::string& macro, uint32_t useOffset)
    {
      for (size_t at; (at = spelling.find(unknownText)) != std::string::npos;)
      {
        spelling.erase(at, 1);
        size_t end = at;
        while (end < spelling.size() && isIdentChar(spelling[end]))
          ++end;
        const std::string name = spelling.substr(at, end - at);
        if (unknownTextsTold.emplace(useOffset, name).second)
          error(useOffset, "C++ puts the text of " + name + ", a macro of the " +
                             (name.starts_with("_") ? "compiler" : "system headers") + ", in the string that " + macro +
                             " makes of it, and the conversion does not know it: give its #define line in " +
                             "--convert-predefines' file or in the overrides' system-macros-" + convertPlatform + ".txt");
      }
      return spelling;
    }
    static std::string untagged(const std::string& text, bool rewritten)
    {
      if (text.find('\x01') == std::string::npos)
        return text;
      std::string out;
      for (size_t i = 0; i < text.size();)
      {
        size_t open = text.find('\x01', i);
        if (open == std::string::npos)
        {
          out.append(text, i, std::string::npos);
          break;
        }
        size_t middle = text.find('\x02', open), close = middle == std::string::npos ? middle : text.find('\x03', middle);
        out.append(text, i, open - i);
        if (close == std::string::npos)
        {
          // (a mark cut short, which no argument rescanPainted parses leaves any more: the rest, its marks dropped, once;
          // until 2026-12-07 `close + 1` was 0 there, and the loop wrote the text again and again, all the memory there was)
          for (size_t k = open + 1; k < text.size(); ++k)
            if (text[k] != '\x02' && text[k] != '\x03')
              out += text[k];
          break;
        }
        out += rewritten ? text.substr(open + 1, middle - open - 1) : text.substr(middle + 1, close - middle - 1);
        i = close + 1;
      }
      return out;
    }
    // Whether text[from, to) has a comma outside parentheses, brackets, braces and literals: an argument passed on
    // (taggedArgument) that the macro it is passed to reads as several (rescanPainted).
    static bool commaOutsideParentheses(const std::string& text, size_t from, size_t to)
    {
      int depth = 0;
      for (size_t k = from; k < to; ++k)
      {
        char c = text[k];
        if (size_t end = commentEnd(text, k); end != std::string::npos)
          k = end - 1; // (a comment: no commas, no literals)
        else if (c == '(' || c == '[' || c == '{')
          ++depth;
        else if (c == ')' || c == ']' || c == '}')
          --depth;
        else if (c == ',' && depth == 0)
          return true;
        else if (size_t raw = rawStringEnd(text, k); raw != std::string_view::npos)
          k = raw - 1;
        else if (c == '"' || (c == '\'' && !isDigitSeparator(text, k)))
          for (++k; k < to && text[k] != c; ++k)
            if (text[k] == '\\')
              ++k;
      }
      return false;
    }
    // A variadic macro's body with each C++20 `__VA_OPT__(x)` made x where its `...` has arguments (present) and
    // nothing where it has none, before the parameters are put in: OpenTTD's Debug and GrfMsg, whose
    // `fmt::format(FMT_STRING(format_string) __VA_OPT__(,) __VA_ARGS__)` was left with `__VA_OPT__` in it. The
    // white space goes with it as in written code: `f(a, b)` and `f(a)`, not `f(a , b)` and `f(a )`; an empty
    // __VA_ARGS__ right after one that goes goes too, taking a comma before it along (expandMacroOnce's rule).
    // String and character literals and comments are passed by.
    static std::string withVaOpt(const std::string& body, bool present)
    {
      std::string out;
      auto trimmed = [&]
      {
        while (!out.empty() && (out.back() == ' ' || out.back() == '\t'))
          out.pop_back();
      };
      for (size_t i = 0; i < body.size();)
      {
        if (size_t end = commentEnd(body, i); end != std::string::npos)
        {
          out.append(body, i, end - i);
          i = end;
          continue;
        }
        char c = body[i];
        if (c == '"' || (c == '\'' && !isDigitSeparator(body, i)))
        {
          size_t j = i + 1;
          if (size_t raw = rawStringEnd(body, i); raw != std::string_view::npos)
            j = raw - 1;
          while (j < body.size() && body[j] != c)
            j += body[j] == '\\' ? 2 : 1;
          size_t end = std::min(j + 1, body.size());
          out.append(body, i, end - i);
          i = end;
          continue;
        }
        if (body.compare(i, 10, "__VA_OPT__") == 0 && (i == 0 || !isIdentChar(body[i - 1])) &&
            (i + 10 == body.size() || !isIdentChar(body[i + 10])))
        {
          size_t open = body.find_first_not_of(" \t", i + 10);
          size_t close = open != std::string::npos && body[open] == '(' ? closingParen(body, open) : std::string::npos;
          if (close != std::string::npos)
          {
            std::string content = body.substr(open + 1, close - open - 1);
            i = close + 1;
            size_t first = content.find_first_not_of(" \t");
            bool comma = first != std::string::npos && content[first] == ',';
            if (present)
            {
              // (`x __VA_OPT__(,) __VA_ARGS__`: the comma right after x.)
              if (comma)
                trimmed();
              out += comma ? content.substr(first) : content;
              continue;
            }
            trimmed();
            size_t next = body.find_first_not_of(" \t", i);
            if (next != std::string::npos && body.compare(next, 11, "__VA_ARGS__") == 0 &&
                (next + 11 == body.size() || !isIdentChar(body[next + 11])))
            {
              i = next + 11;
              if (!out.empty() && out.back() == ',')
                out.pop_back();
              trimmed();
              next = body.find_first_not_of(" \t", i);
            }
            // One space stays between what was on either side, but none before `)`, `,`, `;` or `]` or after `(`
            // or `[`: the tokens it parted (`+ +`) are not glued.
            bool tight = out.empty() || out.back() == '(' || out.back() == '[' ||
                         (next != std::string::npos && std::string_view("),;]").find(body[next]) != std::string_view::npos);
            if (next != std::string::npos && !tight)
              out += ' ';
            i = next == std::string::npos ? body.size() : next;
            continue;
          }
        }
        out += c;
        ++i;
      }
      return out;
    }
    // Whether the text ends in offsetof's member designator, `offsetof(KernelParams, ` before the member (offsetofMemberAt's
    // place, in an expansion's text). Not in an index in it (`offsetof(S, items[`).
    static bool endsInOffsetofDesignator(const std::string& text)
    {
      size_t open = text.size();
      for (int nested = 0; open-- > 0;)
      {
        char c = text[open];
        if (c == ';' || c == '{' || c == '}')
          return false;
        if (c == ')' || c == ']')
          ++nested;
        else if ((c == '(' || c == '[') && nested-- == 0)
          break;
      }
      if (open == std::string::npos || text[open] != '(')
        return false;
      size_t end = open;
      while (end > 0 && (text[end - 1] == ' ' || text[end - 1] == '\t'))
        --end;
      size_t start = end;
      while (start > 0 && isIdentChar(text[start - 1]))
        --start;
      std::string_view name = std::string_view(text).substr(start, end - start);
      if (name != "offsetof" && name != "__builtin_offsetof")
        return false;
      // (after the comma that ends the type, whose template arguments' commas are inside angle brackets)
      int nesting = 0;
      for (size_t k = open + 1; k < text.size(); ++k)
        if (text[k] == '(' || text[k] == '[' || text[k] == '<')
          ++nesting;
        else if (text[k] == ')' || text[k] == ']' || text[k] == '>')
          --nesting;
        else if (nesting == 0 && text[k] == ',')
          return true;
      return false;
    }

    // The macro's body with the arguments put in. spellings, when given, are the arguments as written,
    // which # and ## take (C++ stringizes and pastes the tokens as they are), a place right after
    // `.`, `->` or `::` (a member's name: Agui's Listener puts its argument in `this->NAME` and
    // `other.NAME`) and the other places of a member's name that is no expression, offsetof's designator
    // (endsInOffsetofDesignator) and the member that an expansion among a constructor's initializers initializes
    // (memberInitializerUses); elsewhere args, the arguments with the conversion's rewrites. An argument passed on
    // to another macro takes both, tagged (taggedArgument), for that macro to choose by its own use
    // of it: UpgradableEntity's dispatch puts its call after `->`, UnitTest++'s TEST passes its name
    // on to be pasted and stringized, CHECK passes its value on to be evaluated. rescanned, from a rescan
    // (rescanPainted), is the names it replaces no more where the use stands: an argument passed on has its macros
    // expanded without them, and each argument put in is marked as text of the use's context.
    std::string expandMacroOnce(const LocalMacro& m, const std::vector<std::string>& args, const std::vector<std::string>* spellings = nullptr,
                                uint32_t useOffset = 0, const std::vector<std::string>* rescanned = nullptr)
    {
      // For each parenthesis open in the body, whether it is a macro's argument list.
      std::vector<bool> macroCalls;
      std::string out;
      bool withoutId = args.size() == 4 && m.body == replacedMacroBodies.at("CHECK_INTERNAL") &&
                       args[3].find_first_not_of(" \t") != std::string::npos &&
                       args[3].substr(args[3].find_first_not_of(" \t"), args[3].find_last_not_of(" \t") + 1 - args[3].find_first_not_of(" \t")) == "nullptr";
      const std::string& written = withoutId ? checkInternalWithoutId : m.body;
      std::string withOptional;
      bool optional = variadic(m) && written.find("__VA_OPT__") != std::string::npos;
      if (optional)
      {
        bool present = false;
        for (size_t k = m.params.size() - 1; k < args.size(); ++k)
          present = present || withoutProtection(untagged(args[k], false)).find_first_not_of(" \t\r\n") != std::string::npos;
        withOptional = withVaOpt(written, present);
        counts.add(present ? "__VA_OPT__ of a variadic macro's arguments written out"
                           : "__VA_OPT__ of no variadic arguments dropped");
      }
      const std::string& b = optional ? withOptional : written;
      if (m.body == replacedMacroBodies.at("CHECK_INTERNAL"))
        counts.add(withoutId ? "checks written as a call of UnitTest::checkInternal" : "checks with an id written as a call of UnitTest::checkInternal");
      auto variadicOf = [&](const std::vector<std::string>& list)
      {
        std::string joined;
        for (size_t k = m.params.size() - 1; k < list.size(); ++k)
          joined += (k + 1 == m.params.size() ? "" : ", ") + list[k];
        return joined;
      };
      std::string variadicArgs = variadic(m) ? variadicOf(args) : std::string();
      bool afterPaste = false;
      int depth = 0; // of the body's parentheses, brackets and braces
      // The text of argument k put in at body position at (just after the parameter's name): its
      // spelling after # or next to ##, or as a member's name; both, tagged, inside another
      // macro's arguments; else the rewritten argument.
      auto argumentAt = [&](size_t k, size_t at, bool stringize, bool pasteBefore) -> std::string
      {
        if (!spellings)
          return k < args.size() ? args[k] : std::string();
        size_t next = at;
        while (next < b.size() && b[next] == ' ')
          ++next;
        bool pasted = pasteBefore || b.compare(next, 2, "##") == 0;
        size_t last = out.find_last_not_of(" \t");
        bool member = last != std::string::npos &&
                      (out[last] == '.' || (last > 0 && out[last] == '>' && out[last - 1] == '-') || (last > 0 && out[last] == ':' && out[last - 1] == ':'));
        member = member || endsInOffsetofDesignator(out) ||
                 (!rescanned && depth == 0 && (last == std::string::npos || out[last] == ',') && next < b.size() && (b[next] == '(' || b[next] == '{') &&
                  memberInitializerUses.count(useOffset));
        bool forwarded = std::find(macroCalls.begin(), macroCalls.end(), true) != macroCalls.end();
        std::string argument = k < args.size() ? args[k] : std::string();
        std::string spelling = k < spellings->size() ? (*spellings)[k] : std::string();
        // (a C header's system macro that the files including it have otherwise, which C expands in an argument passed on
        // to be stringized or pasted, a text of each file's own there, which the header's one text cannot be)
        for (size_t a = 0; (stringize || pasted) && rescanned && !systemObjectMacrosOtherwise.empty() && a < spelling.size(); ++a)
        {
          if (size_t end = commentEnd(spelling, a); end != std::string::npos)
          {
            a = end - 1; // (a comment: no names, no literals)
            continue;
          }
          if (size_t literal = quotedEnd(spelling, a); literal != std::string::npos)
          {
            a = literal - 1;
            continue;
          }
          if (!(isalpha((unsigned char)spelling[a]) || spelling[a] == '_') || (a > 0 && isIdentChar(spelling[a - 1])))
            continue;
          size_t e = a;
          while (e < spelling.size() && isIdentChar(spelling[e]))
            ++e;
          std::string name = spelling.substr(a, e - a);
          if (systemObjectMacrosOtherwise.count(name))
            error(useOffset, "the system macro " + name + ", which C expands in " + m.name + "'s argument before " +
                                 (stringize ? "stringizing" : "pasting") + " it, is otherwise in the files that include " +
                                 "this header (C11 6.10.3.1): the header's one text cannot be each one's");
          a = e - 1;
        }
        if (m.handsOn && (stringize || pasted))
        {
          std::vector<std::string> hidden = rescanned ? *rescanned : std::vector<std::string>();
          std::string expanded = preExpandedSpelling(spelling, useOffset, &hidden);
          return stringize ? expanded : withoutUnknownTexts(expanded);
        }
        if (stringize)
          return spelling;
        if (pasted || member)
          return withoutUnknownTexts(spelling);
        bool rewritten = (rescanned ? withoutRescanMarks(argument) : argument) != withoutUnknownTexts(spelling);
        // Passed on to another macro, which may stringize or paste it: C puts in an argument that this body neither
        // stringizes nor pastes with the macros in it expanded (C11 6.10.3.1), and the other macro takes that. The
        // two-level idioms: `#define STR(x) STR2(x)` makes STR(VERSION) "3" where VERSION is 3, and `#define CAT(a, b)
        // CAT2(a, b)` makes CAT(LoadModule_, MODULE) LoadModule_opus where MODULE is opus (SDL_mixer's loader).
        std::vector<std::string> hidden = rescanned ? *rescanned : std::vector<std::string>();
        std::string expanded = forwarded ? preExpandedSpelling(spelling, useOffset, &hidden) : spelling;
        std::string put;
        if (forwarded && (rewritten || expanded != spelling))
          put = taggedArgument(argument, expanded);
        else
          // (Renamed already where a rewrite changed it: expandMacro's renames pass it by. One the
          // rewrites left alone stays plain text, a macro's name passed to an X-macro list among them.)
          put = rewritten ? "\x04" + argument + "\x05" : argument;
        return rescanned && !put.empty() ? useTextOpen + put + useTextClose : put;
      };
      for (size_t i = 0; i < b.size();)
      {
        char c = b[i];
        if (c == '#' && i + 1 < b.size() && b[i + 1] == '#')
        {
          while (!out.empty() && out.back() == ' ')
            out.pop_back();
          i += 2;
          while (i < b.size() && b[i] == ' ')
            ++i;
          afterPaste = true;
          continue;
        }
        bool pasteBefore = afterPaste;
        afterPaste = false;
        if (spellings && c == '(')
        {
          // (a name an argument put in ends, past its mark; a name the rescan replaces no more calls no macro)
          size_t last = out.find_last_not_of(rescanned ? std::string{' ', '\t', useTextClose} : std::string(" \t"));
          size_t start = last;
          while (start != std::string::npos && start > 0 && isIdentChar(out[start - 1]))
            --start;
          bool painted = start != std::string::npos && start > 0 && out[start - 1] == paintedName;
          bool call = last != std::string::npos && isIdentChar(out[last]) && !painted &&
                      localMacroAt(out.substr(start, last + 1 - start), useOffset);
          macroCalls.push_back(call);
        }
        else if (spellings && c == ')' && !macroCalls.empty())
          macroCalls.pop_back();
        if (variadic(m) && b.compare(i, 11, "__VA_ARGS__") == 0 && (i == 0 || !isIdentChar(b[i - 1])) &&
            (i + 11 == b.size() || !isIdentChar(b[i + 11])))
        {
          std::string joined;
          for (size_t k = m.params.size() - 1; k < args.size(); ++k)
            joined += (k + 1 == m.params.size() ? "" : ", ") + argumentAt(k, i + 11, false, pasteBefore);
          if (joined.empty())
          {
            size_t end = out.find_last_not_of(" \t");
            if (end != std::string::npos && out[end] == ',')
              out.erase(end);
          }
          out += joined;
          i += 11;
          continue;
        }
        bool stringize = c == '#';
        size_t idStart = stringize ? i + 1 : i;
        if (idStart < b.size() && (isalpha((unsigned char)b[idStart]) || b[idStart] == '_') && (idStart == 0 || stringize || !isIdentChar(b[idStart - 1])))
        {
          size_t j = idStart;
          while (j < b.size() && isIdentChar(b[j]))
            ++j;
          std::string word = b.substr(idStart, j - idStart);
          size_t which = m.params.size();
          for (size_t k = 0; k < m.params.size(); ++k)
            if (m.params[k] == word)
              which = k;
          if (which < m.params.size())
          {
            std::string argument = argumentAt(which, j, stringize, pasteBefore);
            out += !stringize ? argument
                              : stringized(knownSpelling(withoutProtection(untagged(argument, false)), m.name, useOffset));
          }
          else if (stringize && word == "__VA_ARGS__" && variadic(m))
            out += stringized(knownSpelling(spellings ? variadicOf(*spellings) : variadicArgs, m.name, useOffset));
          else
            out.append(b, i, j - i);
          i = j;
          continue;
        }
        if (size_t end = commentEnd(b, i); end != std::string::npos)
        {
          // A comment the expansion keeps, as written: an apostrophe in it (DrawQueue's "I'm not
          // sure") is no character literal that would hide the parameters after it.
          out.append(b, i, end - i);
          i = end;
          continue;
        }
        if (c == '"' || (c == '\'' && !isDigitSeparator(b, i)))
        {
          size_t j = i + 1;
          if (size_t raw = rawStringEnd(b, i); raw != std::string_view::npos)
            j = raw - 1;
          while (j < b.size() && b[j] != c)
          {
            if (b[j] == '\\')
              ++j;
            ++j;
          }
          size_t end = std::min(j + 1, b.size());
          out.append(b, i, end - i);
          i = end;
          continue;
        }
        depth += (c == '(' || c == '[' || c == '{') - (c == ')' || c == ']' || c == '}');
        out += c;
        ++i;
      }
      return out;
    }

    // A macro argument's spelling as C puts it in where the macro neither stringizes nor pastes it (C11 6.10.3.1): with
    // the macros in it expanded and the result rescanned. This file's object-like macros (cOwnObjectAt, also those the
    // conversion writes as constants: `#define VERSION 3`), the headers' it writes out (objectMacros), a C library's
    // system headers' and its build's (systemObjectMacros: SDL3's `SDL_assert_release(viewport != NULL)` reports
    // "viewport != ((void*)0)", clang's NULL), a converted header's of any other text, a constant's in the conversion,
    // as the file's #include lines give it there (includedObjectTextAt), __FILE__, __FILE_NAME__ and __LINE__
    // (withFileAndLine's values: a macro that stringizes what another passed on to it has them in its text, BLI_assert's
    // of an expression that holds another BLI_assert `_BLI_assert_print_pos( \"bmesh_interp.cc\", 1157, __func__,
    // ...)`, where __func__, no macro, stays); its function-like ones (localMacroAt), their own arguments put in so
    // (substitutedSpelling); a macro that no converted file defines, a system header's, the compiler's or the build's
    // (systemMacroText; until 2026-12-30 only in C: `SPELL(INT_MAX)` was "INT_MAX"). A macro's name inside its own
    // expansion stays (hidden), as C leaves it; a name the conversion knows no macro of stays as written, marked where it
    // is one of the library's or the compiler's whose text it does not know (unknownText).
    std::string preExpandedSpelling(const std::string& text, uint32_t useOffset, std::vector<std::string>* hiddenNames = nullptr, int depth = 0)
    {
      std::vector<std::string> none;
      std::vector<std::string>& hidden = hiddenNames ? *hiddenNames : none;
      if (depth > 32)
        return text;
      std::string out;
      for (size_t i = 0; i < text.size();)
      {
        char c = text[i];
        if (size_t end = commentEnd(text, i); end != std::string::npos)
        {
          out.append(text, i, end - i); // (a comment as written: no macros, no literals)
          i = end;
          continue;
        }
        if (c == '"' || (c == '\'' && !isDigitSeparator(text, i)))
        {
          size_t j = i + 1;
          if (size_t raw = rawStringEnd(text, i); raw != std::string_view::npos)
            j = raw - 1;
          while (j < text.size() && text[j] != c)
            j += text[j] == '\\' ? 2 : 1;
          size_t end = std::min(j + 1, text.size());
          out.append(text, i, end - i);
          i = end;
          continue;
        }
        if (isdigit((unsigned char)c))
        {
          // (a number, C's pp-number: its letters are no names, `1e+5`'s sign after its exponent part of it)
          size_t j = i + 1;
          while (j < text.size() && (isIdentChar(text[j]) || text[j] == '.' || ((text[j] == '+' || text[j] == '-') && strchr("eEpP", text[j - 1]))))
            ++j;
          out.append(text, i, j - i);
          i = j;
          continue;
        }
        if (!(isalpha((unsigned char)c) || c == '_'))
        {
          out += c;
          ++i;
          continue;
        }
        size_t j = i;
        while (j < text.size() && isIdentChar(text[j]))
          ++j;
        std::string name = text.substr(i, j - i);
        i = j;
        if (std::find(hidden.begin(), hidden.end(), name) != hidden.end())
        {
          out += name;
          continue;
        }
        if (name == "__LINE__" || name == "__FILE__" || name == "__FILE_NAME__")
        {
          out += withFileAndLine(name, useOffset);
          continue;
        }
        if (const LocalMacro* m = localMacroAt(name, useOffset))
        {
          size_t open = text.find_first_not_of(" \t\r\n", j);
          size_t close = open != std::string::npos && text[open] == '(' ? closingParen(text, open) : std::string::npos;
          if (close == std::string::npos)
          {
            out += name; // (a function-like macro's name with no arguments after it is no use of it)
            continue;
          }
          std::vector<std::string> arguments = macroArgumentsOf(text.substr(open + 1, close - open - 1));
          i = close + 1;
          std::string body = substitutedSpelling(*m, arguments, useOffset, hidden, depth);
          hidden.push_back(name);
          out += preExpandedSpelling(body, useOffset, &hidden, depth + 1);
          hidden.pop_back();
          continue;
        }
        const std::string* body = cOwnObjectAt(name, useOffset);
        if (!body)
        {
          body = objectMacroUseAt(name, useOffset);
          // (a string's text with the parentheses around it, which its uses are written without: `("abcd")`)
          const bool oneText = objectMacroTexts && macroNamesOfSeveralTexts && !macroNamesOfSeveralTexts->count(name);
          if (body && !in.c && oneText && isStringLiterals(*body))
            if (auto written = objectMacroTexts->find(name);
                written != objectMacroTexts->end() && trimmed(written->second).starts_with("("))
              body = &written->second;
        }
        if (!body && !ownMacroRanges.count(name))
          if (auto macro = systemObjectMacros.find(name); macro != systemObjectMacros.end())
            body = &macro->second;
        // (and a converted header's of any text, a number's too, as the file's #include lines give it there: Blender's
        // bpy_props.cc reports `"(size=%d) must be between 1 and " STRINGIFY(PYRNA_STACK_ARRAY)`, bpy_props.hh's
        // RNA_STACK_ARRAY, RNA_types.hh's 32, which until 2026-12-14 said "between 1 and PYRNA_STACK_ARRAY", and
        // `XCAT(v, VER)` stayed vVER where C pastes v2), without the white space around it, which C leaves out of the
        // replacement list (C11 6.10.3p7) and a #define whose text starts on the line after its name's has (Blender's
        // text_format.hh `#define FMT_CONT_ALL \`: `BLI_assert((FMT_CONT_ALL & cont) == cont)` reports
        // "((FMT_CONT_QUOTESINGLE | ...", not "( (FMT_CONT_QUOTESINGLE | ...")
        std::optional<std::string> included;
        if (!body && includedObjectTextAt && includedObjectTextAt(in.parsed, name, useOffset, &included) && included)
        {
          included = trimmed(*included);
          body = &*included;
        }
        if (!body && systemMacroText && !ownMacroRanges.count(name) && !(preprocessed && preprocessed->undefined.count(name)))
          if ((included = systemMacroText(name)))
            body = &*included;
        if (!body)
        {
          if (isSystemMacroName(name) && (out.empty() || out.back() != unknownText))
            out += unknownText;
          out += name;
          continue;
        }
        hidden.push_back(name);
        out += preExpandedSpelling(*body, useOffset, &hidden, depth + 1);
        hidden.pop_back();
      }
      return out;
    }
    // A function-like macro's body with the arguments put in as C puts them in (C11 6.10.3.1 to 6.10.3.3): after `#` the
    // argument as written, stringized; next to `##` as written, pasted; elsewhere with the macros in it expanded
    // (preExpandedSpelling, with the names hidden where the use stands).
    std::string substitutedSpelling(const LocalMacro& m, const std::vector<std::string>& arguments, uint32_t useOffset,
                                    std::vector<std::string>& hidden, int depth)
    {
      const std::string& b = m.body;
      size_t named = variadic(m) ? m.params.size() - 1 : m.params.size();
      auto argumentOf = [&](const std::string& word) -> std::optional<std::string>
      {
        if (variadic(m) && word == "__VA_ARGS__")
        {
          std::string joined;
          for (size_t k = named; k < arguments.size(); ++k)
            joined += (k == named ? "" : ",") + arguments[k];
          return joined;
        }
        for (size_t k = 0; k < named; ++k)
          if (m.params[k] == word)
            return k < arguments.size() ? arguments[k] : std::string();
        return std::nullopt;
      };
      std::string out;
      bool afterPaste = false;
      for (size_t i = 0; i < b.size();)
      {
        char c = b[i];
        if (c == '#' && i + 1 < b.size() && b[i + 1] == '#')
        {
          while (!out.empty() && (out.back() == ' ' || out.back() == '\t'))
            out.pop_back();
          for (i += 2; i < b.size() && (b[i] == ' ' || b[i] == '\t'); ++i)
          {
          }
          afterPaste = true;
          continue;
        }
        bool pasteBefore = afterPaste;
        afterPaste = false;
        if (size_t end = commentEnd(b, i); end != std::string::npos)
        {
          // (a comment the expansion keeps, as written: a quote in it opens no literal, which hid the parameters after it)
          out.append(b, i, end - i);
          i = end;
          continue;
        }
        if (size_t literal = quotedEnd(b, i); literal != std::string::npos)
        {
          out.append(b, i, literal - i);
          i = literal;
          continue;
        }
        bool stringize = c == '#';
        size_t start = stringize ? b.find_first_not_of(" \t", i + 1) : i;
        if (start == std::string::npos || !(isalpha((unsigned char)b[start]) || b[start] == '_') || (!stringize && i > 0 && isIdentChar(b[i - 1])))
        {
          out += c;
          ++i;
          continue;
        }
        size_t j = start;
        while (j < b.size() && isIdentChar(b[j]))
          ++j;
        std::optional<std::string> argument = argumentOf(b.substr(start, j - start));
        if (!argument)
          out.append(b, i, j - i);
        else if (stringize)
        {
          const std::string spelled = m.handsOn ? preExpandedSpelling(*argument, useOffset, &hidden, depth + 1) : *argument;
          out += stringized(knownSpelling(spelled, m.name, useOffset));
        }
        else
        {
          size_t next = b.find_first_not_of(" \t", j);
          bool pasteAfter = next != std::string::npos && b.compare(next, 2, "##") == 0;
          out += (pasteBefore || pasteAfter) && !m.handsOn
                   ? withoutUnknownTexts(*argument)
                   : preExpandedSpelling(*argument, useOffset, &hidden, depth + 1);
        }
        i = j;
      }
      return out;
    }

    // The `)` that closes the `(` at open in macro text, skipping string and character literals and
    // comments; npos when there is none.
    static size_t closingParen(const std::string& s, size_t open)
    {
      int depth = 0;
      for (size_t k = open; k < s.size(); ++k)
      {
        if (size_t raw = rawStringEnd(s, k); raw != std::string_view::npos)
          k = raw - 1;
        else if (size_t end = commentEnd(s, k); end != std::string::npos)
          k = end - 1;
        else if (s[k] == '"' || (s[k] == '\'' && !isDigitSeparator(s, k)))
        {
          char quote = s[k];
          for (++k; k < s.size() && s[k] != quote; ++k)
            if (s[k] == '\\')
              ++k;
        }
        else if (s[k] == '(')
          ++depth;
        else if (s[k] == ')' && --depth == 0)
          return k;
      }
      return std::string::npos;
    }

    // Calls visit(k, depth) for each character of s outside strings and comments, depth counting the
    // brackets of every kind open before it (a closing one is at its own depth); stops when visit
    // returns false.
    template<typename Visit>
    static void eachCodeChar(const std::string& s, Visit visit)
    {
      int depth = 0;
      for (size_t k = 0; k < s.size(); ++k)
      {
        if (size_t raw = rawStringEnd(s, k); raw != std::string_view::npos)
          k = raw - 1;
        else if (size_t end = commentEnd(s, k); end != std::string::npos)
          k = end - 1;
        else if (s[k] == '"' || (s[k] == '\'' && !isDigitSeparator(s, k)))
        {
          char quote = s[k];
          for (++k; k < s.size() && s[k] != quote; ++k)
            if (s[k] == '\\')
              ++k;
        }
        else
        {
          bool closing = s[k] == ')' || s[k] == ']' || s[k] == '}';
          depth -= closing;
          if (!visit(k, depth))
            return;
          depth += s[k] == '(' || s[k] == '[' || s[k] == '{';
        }
      }
    }
    static std::string trimmed(const std::string& s)
    {
      size_t b = s.find_first_not_of(" \t\r\n"), e = s.find_last_not_of(" \t\r\n");
      return b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
    }
    // A statement macro's expansion in C's do/while form, `do { BODY } while (false)` (or `(0)`),
    // which exists only to make `MACRO(x);` one statement wherever a statement stands: BODY, else
    // nothing.
    static std::optional<std::string> doWhileBody(const std::string& expansion)
    {
      std::string s = trimmed(expansion);
      if (s.compare(0, 2, "do") != 0 || s.size() < 3 || isIdentChar(s[2]))
        return std::nullopt;
      size_t open = s.find_first_not_of(" \t", 2);
      if (open == std::string::npos || s[open] != '{')
        return std::nullopt;
      size_t close = std::string::npos;
      eachCodeChar(s, [&](size_t k, int depth)
      {
        if (k > open && s[k] == '}' && depth == 0)
        {
          close = k;
          return false;
        }
        return true;
      });
      if (close == std::string::npos)
        return std::nullopt;
      std::string after;
      for (char c : s.substr(close + 1))
        if (!isspace((unsigned char)c))
          after += c;
      if (after != "while(false)" && after != "while(0)")
        return std::nullopt;
      // (a `break` or `continue` of its own leaves the do/while: without the wrapper it would leave
      // the loop around the use, so such a macro keeps it. One inside a block of a switch or a loop
      // of the body is that statement's; one anywhere else keeps the wrapper.)
      std::string body = trimmed(s.substr(open + 1, close - open - 1));
      auto wordAt = [&](size_t k, const char* word)
      {
        size_t n = strlen(word);
        return body.compare(k, n, word) == 0 && (k == 0 || !isIdentChar(body[k - 1])) && (k + n == body.size() || !isIdentChar(body[k + n]));
      };
      auto blockEnd = [&](size_t from) // the `}` closing the block that opens at body[from] == '{'
      {
        size_t end = std::string::npos;
        std::string rest = body.substr(from);
        eachCodeChar(rest, [&](size_t k, int depth)
        {
          if (k > 0 && rest[k] == '}' && depth == 0)
          {
            end = from + k;
            return false;
          }
          return true;
        });
        return end;
      };
      bool leaves = false;
      size_t skipTo = 0;
      eachCodeChar(body, [&](size_t k, int)
      {
        if (k < skipTo)
          return true;
        for (const char* statement : {"switch", "for", "while", "do"})
          if (wordAt(k, statement))
          {
            size_t at = k + strlen(statement);
            if (strcmp(statement, "do") != 0)
            {
              size_t paren = body.find_first_not_of(" \t", at);
              size_t closeParen = paren != std::string::npos && body[paren] == '(' ? closingParen(body, paren) : std::string::npos;
              at = closeParen == std::string::npos ? std::string::npos : closeParen + 1;
            }
            size_t brace = at == std::string::npos ? at : body.find_first_not_of(" \t", at);
            if (brace != std::string::npos && body[brace] == '{')
              if (size_t end = blockEnd(brace); end != std::string::npos)
                skipTo = end + 1;
            return true;
          }
        if (wordAt(k, "break") || wordAt(k, "continue"))
          leaves = true;
        return !leaves;
      });
      if (leaves)
        return std::nullopt;
      return body;
    }
    // Whether body is one statement (`if (c) { ... }`, `f(x);`), which stands where the do/while did
    // without braces: no `;` before its end and no `else`, at its top level.
    static bool oneStatement(const std::string& body)
    {
      if (body.empty() || (body.back() != ';' && body.back() != '}'))
        return false;
      bool one = true;
      std::string head = body.substr(0, 2);
      eachCodeChar(body, [&](size_t k, int depth)
      {
        if (depth != 0)
          return true;
        if ((body[k] == ';' && k + 1 != body.size()) || (body[k] == '}' && k + 1 != body.size()) ||
            (body.compare(k, 4, "else") == 0 && (k == 0 || !isIdentChar(body[k - 1])) && (k + 4 == body.size() || !isIdentChar(body[k + 4]))))
          one = false;
        // (a block of its own at the top, `{ ... }`, is a statement only with an if, a switch or a loop
        // before it)
        if (body[k] == '{' && head != "if" && body.compare(0, 3, "for") != 0 && body.compare(0, 5, "while") != 0 && body.compare(0, 6, "switch") != 0)
          one = false;
        return one;
      });
      return one;
    }

    // Whether the statement at offset follows a statement, a block's brace or a label (`;`, `{`, `}` or `:` before
    // it, past the directives between), so that written as nothing it leaves the statements around it as they were.
    // Otherwise it is the statement of an if, an else, a loop or a do (`if (c) M(x);`), whose place the statement
    // after it would take.
    bool followsStatementOrLabel(uint32_t offset) const
    {
      auto at = std::lower_bound(toks.begin(), toks.end(), offset, [](const Token& t, uint32_t o) { return t.offset < o; });
      while (at != toks.begin() && (at - 1)->getKind() == TokenKind::Directive)
        --at;
      if (at == toks.begin())
        return true;
      const Token& before = *(at - 1);
      return before.is(P::Semi) || before.is(P::LBrace) || before.is(P::RBrace) || before.is(P::Colon);
    }

    // The closing parenthesis of the call that a statement begins with at a name's token, where kpp's grammar reads the
    // statement as a declaration once the name is qualified: one whose argument is `&name` or `*name`, assigned to,
    // subscripted or called (design.md 22, "Parenthesised declarators"). UINT32_MAX for none.
    uint32_t callReadAsDeclaration(uint32_t i) const
    {
      if (i + 2 >= toks.size() || !toks[i + 1].is(P::LParen) || !(toks[i + 2].is(P::Amp) || toks[i + 2].is(P::Star)))
        return UINT32_MAX;
      if (!followsStatementOrLabel(toks[i].offset) && !toks[i - 1].is(P::RParen) && !toks[i - 1].is(Kw::else_) && !toks[i - 1].is(Kw::do_) &&
          !(i > 1 && toks[i - 1].is(P::LParen) && toks[i - 2].is(Kw::for_)))
        return UINT32_MAX;
      const uint32_t close = closingParenToken(i + 1);
      if (close == UINT32_MAX || close + 1 >= toks.size())
        return UINT32_MAX;
      const Token& next = toks[close + 1];
      return next.is(P::Assign) || next.is(P::LBracket) || next.is(P::LParen) ? close : UINT32_MAX;
    }

    // useOffset is where the macro is used, for __FILE__ and __LINE__ in known macros' replacements.
    std::string expandMacro(const LocalMacro& m, const std::vector<std::string>& args, uint32_t useOffset, const std::vector<std::string>* spellings = nullptr)
    {
      // The preprocessor's file and line in the body are the use's (`__FILE__` in a header's
      // release_assert-like macro).
      std::string rescanned = untagged(rescanMacros(expandMacroOnce(m, args, spellings, useOffset), useOffset, m.name), true);
      std::string text = this->renameOutsideArguments(withFileAndLine(rescanned, useOffset), useOffset);
      // (without its pragma operators of diagnostics, as a `#pragma` line goes: diagnosticPragmaEnd)
      text = structsWrittenClasses(parenthesizeShiftsAfterLessText(withTestMarksResolved(withoutDiagnosticPragmas(text))), useOffset);
      return atDeclarationScope(useOffset) ? bracedObjects(std::move(text), useOffset) : text;
    }
    // The structs that a macro's expansion defines and kpp has as classes, by structAsClass's rule read in the text, which
    // the parse does not see: one with a virtual function, a `private:` or `protected:` label, a base that is not public or
    // one that has virtual functions is a `class`, `public:` first and `public` before each base written without an access.
    // Blender's depsgraph defines a struct for each of its components so, `#define DEG_COMPONENT_NODE_DECLARE_GENERIC(name)
    // struct name##ComponentNode : public ComponentNode { DEG_COMPONENT_NODE_DECLARE; }`. A base is known by its name, found
    // from the use's namespaces outwards (polymorphicClasses).
    std::string structsWrittenClasses(std::string text, uint32_t useOffset)
    {
      if (in.c || text.find("struct") == std::string::npos)
        return text;
      // (code[k]: text[k] is no comment's or literal's character)
      std::vector<uint8_t> code;
      auto readCode = [&]()
      {
        code.assign(text.size(), 1);
        for (size_t k = 0; k < text.size(); ++k)
        {
          size_t end = literalOrCommentEnd(text, k);
          if (end == std::string::npos)
            continue;
          std::fill(code.begin() + k, code.begin() + end, 0);
          k = end - 1;
        }
      };
      auto wordEnd = [&](size_t k)
      {
        while (k < text.size() && isIdentChar(text[k]))
          ++k;
        return k;
      };
      auto polymorphic = [&](const std::string& name)
      {
        std::vector<std::string> scope = namespacesAt(useOffset).value_or(std::vector<std::string>());
        for (size_t n = scope.size() + 1; polymorphicClasses && n-- > 0;)
        {
          std::string candidate;
          for (size_t k = 0; k < n; ++k)
            candidate += scope[k] + "::";
          candidate += name;
          if (polymorphicClasses->count(candidate))
            return true;
          if ((braceableClasses && braceableClasses->count(candidate)) || (otherTypeNames && otherTypeNames->count(candidate)))
            return false;
        }
        return false;
      };
      readCode();
      // (from the last to the first, so that a struct is read before the one it stands in)
      for (size_t at = text.rfind("struct"); at != std::string::npos; at = at == 0 ? std::string::npos : text.rfind("struct", at - 1))
      {
        if (!code[at] || (at > 0 && isIdentChar(text[at - 1])) || wordEnd(at) != at + 6)
          continue;
        // Its head, up to the `{`: a definition's has no `;`, `=`, `*`, `&` or parentheses but an alignas' or an attribute's.
        std::vector<size_t> bases;
        size_t open = std::string::npos;
        int depth = 0;
        for (size_t k = at + 6; k < text.size() && open == std::string::npos; ++k)
        {
          if (!code[k])
            continue;
          char c = text[k];
          if (c == '(' && depth == 0 && bases.empty())
          {
            size_t end = text.find_last_not_of(" \t\r\n", k - 1) + 1, begin = end;
            while (begin > 0 && isIdentChar(text[begin - 1]))
              --begin;
            std::string word = text.substr(begin, end - begin);
            if (word != "alignas" && word != "__attribute__" && word != "__declspec")
              break;
          }
          if (c == '<' || c == '(' || c == '[')
            ++depth;
          else if (c == '>' || c == ')' || c == ']')
            --depth;
          if (depth < 0)
            break;
          if (depth > 0)
            continue;
          if (c == ';' || c == '=' || c == '*' || c == '&' || c == '}' || (c == ',' && bases.empty()))
            break;
          if (c == '{')
            open = k;
          else if (c == ':' && k + 1 < text.size() && text[k + 1] == ':')
            ++k;
          else if ((c == ':' && bases.empty()) || c == ',')
            bases.push_back(k + 1);
        }
        if (open == std::string::npos)
          continue;
        // Its members say a virtual function or a label, or a base is not public or has virtual functions.
        bool isClass = false;
        depth = 0;
        for (size_t k = open; k < text.size() && !isClass; ++k)
        {
          if (!code[k])
            continue;
          if (text[k] == '{' || text[k] == '(')
            ++depth;
          else if ((text[k] == '}' || text[k] == ')') && --depth == 0)
            break;
          if (!isIdentChar(text[k]))
            continue;
          size_t end = wordEnd(k);
          std::string_view word = std::string_view(text).substr(k, end - k);
          size_t next = text.find_first_not_of(" \t\r\n", end);
          isClass = depth == 1 && (word == "virtual" || word == "override" ||
                                   ((word == "private" || word == "protected") && next != std::string::npos && text[next] == ':' &&
                                    text.compare(next, 2, "::") != 0));
          k = end - 1;
        }
        std::vector<size_t> withoutAccess;
        for (size_t base : bases)
        {
          size_t k = text.find_first_not_of(" \t\r\n", base);
          bool access = false;
          for (;;)
          {
            std::string word = text.substr(k, wordEnd(k) - k);
            if (word != "public" && word != "virtual" && word != "private" && word != "protected")
              break;
            access = access || word != "virtual";
            isClass = isClass || word == "private" || word == "protected";
            k = text.find_first_not_of(" \t\r\n", k + word.size());
          }
          if (!access)
            withoutAccess.push_back(k);
          if (text.compare(k, 2, "::") == 0)
            k += 2;
          size_t end = k;
          while (end < text.size() && (isIdentChar(text[end]) || text.compare(end, 2, "::") == 0))
            end += text[end] == ':' ? 2 : 1;
          isClass = isClass || polymorphic(text.substr(k, end - k));
        }
        if (!isClass)
          continue;
        size_t first = text.find_first_not_of(" \t\r\n", open + 1);
        size_t label = first == std::string::npos ? first : text.find_first_not_of(" \t\r\n", wordEnd(first));
        if (first == std::string::npos || text.substr(first, wordEnd(first) - first) != "public" || label == std::string::npos || text[label] != ':')
          text.insert(open + 1, " public:");
        for (size_t k = withoutAccess.size(); k-- > 0;)
          text.insert(withoutAccess[k], "public ");
        text.replace(at, 6, "class");
        counts.add("structs of macro texts written as classes (design.md \"struct and class\")");
        readCode();
      }
      return text;
    }
    // Whether the text at offset stands at namespace or class scope, outside every function body:
    // where kpp reads `T f(...)` as a function (in a body it is an object, and a macro's
    // `Serialiser::TagWriter _(output, "entity", ...)` stays as the printf rewrite reads it). Each
    // `{` is a scope's when its statement names namespace, class, struct, union or enum (or is
    // `extern "C"`), an initializer's after `=`, `(`, `,` or `{` (its enclosing one's), a body's
    // otherwise; inside a body everything is.
    std::vector<uint8_t> tokenInBody;
    bool atDeclarationScope(uint32_t offset)
    {
      if (tokenInBody.empty() && !toks.empty())
      {
        tokenInBody.assign(toks.size(), 0);
        std::vector<uint8_t> stack;
        uint32_t statementStart = 0;
        for (uint32_t k = 0; k < toks.size(); ++k)
        {
          tokenInBody[k] = !stack.empty() && stack.back();
          if (toks[k].is(P::LBrace))
          {
            bool parentBody = !stack.empty() && stack.back();
            bool scope = false;
            for (uint32_t j = statementStart; j < k && !scope; ++j)
              if (toks[j].getKind() == TokenKind::Keyword && !(j > 0 && (toks[j - 1].is(P::Less) || toks[j - 1].is(P::Comma)))) // (not a template parameter's `class T`)
              {
                std::string_view w = spelling(j);
                scope = w == "namespace" || w == "class" || w == "struct" || w == "union" || w == "enum" || w == "extern";
              }
              else if (toks[j].getKind() == TokenKind::Identifier)
              {
                // (a macro that opens a namespace: UnitTest++'s `SUITE(Name) { ... }`, whose TESTs
                // stand at namespace scope)
                auto macro = localMacros.find(std::string(spelling(j)));
                if (macro != localMacros.end())
                  for (const LocalMacro& m : macro->second)
                    scope = scope || m.body.find("namespace") != std::string::npos;
              }
            bool initializer = k > 0 && (toks[k - 1].is(P::Assign) || toks[k - 1].is(P::LParen) || toks[k - 1].is(P::Comma) || toks[k - 1].is(P::LBrace));
            stack.push_back(parentBody || (!scope && !initializer));
            statementStart = k + 1;
          }
          else if (toks[k].is(P::RBrace))
          {
            if (!stack.empty())
              stack.pop_back();
            statementStart = k + 1;
          }
          else if (toks[k].is(P::Semi) || toks[k].getKind() == TokenKind::Directive)
            statementStart = k + 1;
        }
      }
      auto at = std::lower_bound(toks.begin(), toks.end(), offset, [](const Token& t, uint32_t o) { return t.offset < o; });
      return at == toks.end() || !tokenInBody[size_t(at - toks.begin())];
    }
    // The namespaces around the token at offset, outermost first, each as its qualified name's parts (`namespace a::b`
    // two), or nullopt inside any other braces, a class's or a function's (an `extern "C"` block's are its namespace's).
    // Made once per file, a scope per token (tokenScope, into tokenScopes).
    std::vector<uint32_t> tokenScope;
    std::vector<std::optional<std::vector<std::string>>> tokenScopes;
    const std::optional<std::vector<std::string>>& namespacesAt(uint32_t offset)
    {
      if (tokenScope.empty() && !toks.empty())
      {
        tokenScope.assign(toks.size(), 0);
        tokenScopes.push_back(std::vector<std::string>());
        std::vector<uint32_t> stack{0};
        uint32_t statementStart = 0;
        for (uint32_t k = 0; k < toks.size(); ++k)
        {
          tokenScope[k] = stack.back();
          if (toks[k].is(P::LBrace))
          {
            std::optional<std::vector<std::string>> scope;
            const std::optional<std::vector<std::string>>& outer = tokenScopes[stack.back()];
            uint32_t head = statementStart;
            while (head < k && toks[head].getKind() == TokenKind::Keyword && spelling(head) == "inline")
              ++head;
            if (outer && head < k && toks[head].getKind() == TokenKind::Keyword && spelling(head) == "namespace")
            {
              // (`namespace a::b {`; an anonymous namespace's names are its enclosing one's)
              std::vector<std::string> parts = *outer;
              bool named = true;
              for (uint32_t j = head + 1; j < k && named; ++j)
                if (toks[j].getKind() == TokenKind::Identifier)
                  parts.push_back(std::string(spelling(j)));
                else
                  named = toks[j].is(P::ColonColon);
              if (named)
                scope = std::move(parts);
            }
            else if (outer && head + 1 < k && toks[head].getKind() == TokenKind::Keyword && spelling(head) == "extern" &&
                     toks[head + 1].getKind() == TokenKind::String)
              scope = outer;
            tokenScopes.push_back(std::move(scope));
            stack.push_back(uint32_t(tokenScopes.size() - 1));
            statementStart = k + 1;
          }
          else if (toks[k].is(P::RBrace))
          {
            if (stack.size() > 1)
              stack.pop_back();
            statementStart = k + 1;
          }
          else if (toks[k].is(P::Semi) || toks[k].getKind() == TokenKind::Directive)
            statementStart = k + 1;
        }
      }
      static const std::optional<std::vector<std::string>> global = std::vector<std::string>();
      auto at = std::lower_bound(toks.begin(), toks.end(), offset, [](const Token& t, uint32_t o) { return t.offset < o; });
      return at == toks.end() ? global : tokenScopes[tokenScope[size_t(at - toks.begin())]];
    }
    // An object a macro's expansion declares by parentheses, `UnitTest::ListAdder adderX (List,
    // &testX);` (TEST's, at namespace scope, where kpp reads `T f(...)` as a function): braces, when
    // its class is the program's and braces construct it as parentheses do (braceableClasses). A
    // statement's start only (after `;`, `{`, `}` or the text's start), its `)` ending the statement.
    // The class's name as C++ finds it: in the namespaces around the statement (the use's, then those the text opens
    // before it), the innermost first, up to the first that declares it, which must be a braceable class (otherTypeNames:
    // another type or a using-declaration there writes it as it was); a using-declaration of the text's own before it
    // (`using ::fLS::StringFlagDestructor;`) names it. Inside another scope's braces, the name as written only. Until
    // 2026-12-19 the name as written only: gflags' and glog's DEFINE_string, `namespace fLS { ... static
    // StringFlagDestructor d_##name(s_##name[0].s, s_##name[1].s); ... }`, stayed as written, which kpp reads as a
    // function, "expected ')' after parameters (at '.')", 13 times in Blender's conversion.
    std::string bracedObjects(std::string text, uint32_t useOffset)
    {
      if (in.c || !braceableClasses || braceableClasses->empty())
        return text;
      std::optional<std::vector<std::string>> useScope = namespacesAt(useOffset);
      // (the scopes the text opens, from its start up to `scanned`: each a namespace's parts or nullopt; and its
      // using-declarations, by last name)
      std::vector<std::optional<std::vector<std::string>>> textScopes{useScope};
      std::map<std::string, std::string> usings;
      size_t scanned = 0, statementStart = 0;
      auto scanTo = [&](size_t end)
      {
        for (; scanned < end && scanned < text.size(); ++scanned)
        {
          char c = text[scanned];
          if (size_t end = commentEnd(text, scanned); end != std::string::npos)
          {
            scanned = end - 1; // (a comment: no braces, no literals)
            continue;
          }
          if (size_t literal = quotedEnd(text, scanned); literal != std::string::npos)
          {
            scanned = literal - 1;
            continue;
          }
          if (c == '{')
          {
            std::string head = trimmed(text.substr(statementStart, scanned - statementStart));
            if (head.rfind("inline ", 0) == 0)
              head = trimmed(head.substr(7));
            std::optional<std::vector<std::string>> scope;
            const std::optional<std::vector<std::string>>& outer = textScopes.back();
            if (outer && head.rfind("namespace", 0) == 0 && (head.size() == 9 || !isIdentChar(head[9])))
            {
              std::vector<std::string> parts = *outer;
              std::string rest = trimmed(head.substr(9));
              bool named = true;
              for (size_t k = 0; k < rest.size() && named;)
              {
                size_t e = k;
                while (e < rest.size() && isIdentChar(rest[e]))
                  ++e;
                named = e > k;
                parts.push_back(rest.substr(k, e - k));
                k = rest.find_first_not_of(" \t", e);
                if (k != std::string::npos && named)
                {
                  named = rest.compare(k, 2, "::") == 0;
                  k = rest.find_first_not_of(" \t", k + 2);
                }
              }
              if (named)
                scope = std::move(parts);
            }
            else if (outer && head.rfind("extern \"", 0) == 0)
              scope = outer;
            textScopes.push_back(std::move(scope));
            statementStart = scanned + 1;
          }
          else if (c == '}')
          {
            if (textScopes.size() > 1)
              textScopes.pop_back();
            statementStart = scanned + 1;
          }
          else if (c == ';')
          {
            // (`using ::a::B;`, `using a::B;`: B names a::B from here on)
            std::string statement = trimmed(text.substr(statementStart, scanned - statementStart));
            if (statement.rfind("using ", 0) == 0 && statement.find('=') == std::string::npos && statement.find("namespace") == std::string::npos)
            {
              std::string target;
              for (char t : statement.substr(6))
                if (!isspace((unsigned char)t))
                  target += t;
              if (target.rfind("::", 0) == 0)
                target = target.substr(2);
              if (size_t last = target.rfind("::"); last != std::string::npos && last + 2 < target.size())
                usings[target.substr(last + 2)] = target;
            }
            statementStart = scanned + 1;
          }
        }
      };
      // (whether the class type names where it stands, as C++ finds it, is a braceable class of the program)
      auto braceable = [&](const std::string& type)
      {
        const std::optional<std::vector<std::string>>& scope = textScopes.back();
        if (!scope)
          return braceableClasses->count(type) != 0;
        if (type.find("::") == std::string::npos)
          if (auto using_ = usings.find(type); using_ != usings.end())
            return braceableClasses->count(using_->second) != 0;
        for (size_t n = scope->size() + 1; n-- > 0;)
        {
          std::string candidate;
          for (size_t k = 0; k < n; ++k)
            candidate += (*scope)[k] + "::";
          candidate += type;
          if (braceableClasses->count(candidate))
            return true;
          if (otherTypeNames && otherTypeNames->count(candidate))
            return false;
        }
        return false;
      };
      for (size_t i = 0; i < text.size(); ++i)
      {
        if (!(isalpha((unsigned char)text[i]) || text[i] == '_') || (i > 0 && (isIdentChar(text[i - 1]) || text[i - 1] == ':')))
          continue;
        size_t before = text.find_last_not_of(" \t\r\n", i == 0 ? std::string::npos : i - 1);
        if (i > 0 && before != std::string::npos && !strchr(";{}", text[before]))
          continue;
        // (after its specifiers: OpenTTD's AIRPORT_GENERIC, `static const AirportFTAClass _airportfta_ ## name(...);`)
        size_t typeStart = i;
        for (;;)
        {
          size_t wordEnd = typeStart;
          while (wordEnd < text.size() && isIdentChar(text[wordEnd]))
            ++wordEnd;
          std::string_view word = std::string_view(text).substr(typeStart, wordEnd - typeStart);
          size_t next = text.find_first_not_of(" \t", wordEnd);
          if ((word != "static" && word != "const" && word != "constexpr" && word != "inline" && word != "thread_local") || next == std::string::npos ||
              next == wordEnd || !(isalpha((unsigned char)text[next]) || text[next] == '_'))
            break;
          typeStart = next;
        }
        size_t typeEnd = typeStart;
        while (typeEnd < text.size() && (isIdentChar(text[typeEnd]) || (text[typeEnd] == ':' && typeEnd + 1 < text.size() && text[typeEnd + 1] == ':')))
          typeEnd += text[typeEnd] == ':' ? 2 : 1;
        std::string type = text.substr(typeStart, typeEnd - typeStart);
        scanTo(i);
        if (!braceable(type))
          continue;
        size_t name = text.find_first_not_of(" \t", typeEnd);
        if (name == std::string::npos || name == typeEnd || !(isalpha((unsigned char)text[name]) || text[name] == '_'))
          continue;
        size_t nameEnd = name;
        while (nameEnd < text.size() && isIdentChar(text[nameEnd]))
          ++nameEnd;
        size_t open = text.find_first_not_of(" \t", nameEnd);
        if (open == std::string::npos || text[open] != '(')
          continue;
        size_t close = open;
        for (int depth = 0; close < text.size(); ++close)
          if (text[close] == '(')
            ++depth;
          else if (text[close] == ')' && --depth == 0)
            break;
        if (close >= text.size())
          continue;
        size_t after = text.find_first_not_of(" \t", close + 1);
        if (after != std::string::npos && text[after] != ';')
          continue;
        text[open] = '{';
        text[close] = '}';
        text.erase(nameEnd, open - nameEnd); // (`adderX {...}`: no space before the brace)
        i = close - (open - nameEnd);
      }
      return text;
    }
    // C's `assert(c)` where an expression stands (llimits.h's `#define check_exp(c,e)
    // (lua_assert(c), (e))`): kpp's assert is a statement, so the assert goes in a lambda called on
    // the spot, which asserts as the statement does.
    static bool expressionPosition(const std::string& before)
    {
      size_t last = before.find_last_not_of(" \t\n");
      return last != std::string::npos && strchr("(,?=&|!+-*/%<>^~[", before[last]);
    }
    // The `)` of an `assert(...)` at token i that stands where an expression does in the file's own text, as the rescan's in a
    // macro's expansion, or UINT32_MAX: `(assert(n > 0), n)`, `assert(n > 0), ++n;`, and Blender's `static_cast<float *>
    // BM_ELEM_CD_GET_VOID_P(v, offset)`, whose macro, `(BLI_assert(offset != -1), (void *)(...))`, is written out for the
    // parse, which wants the cast's parentheses. Until 2026-12-24 it stayed, "'assert' is not declared".
    uint32_t assertInExpressionEnd(uint32_t i) const
    {
      if (i == 0 || !toks[i + 1].is(P::LParen) || toks[i].getKind() != TokenKind::Identifier || spelling(i) != "assert")
        return UINT32_MAX;
      uint32_t close = i + 1;
      for (int depth = 0; close < toks.size(); ++close)
        if (toks[close].is(P::LParen))
          ++depth;
        else if (toks[close].is(P::RParen) && --depth == 0)
          break;
      if (close + 1 >= toks.size())
        return UINT32_MAX;
      if (toks[close + 1].is(P::Comma))
        return close;
      const Token& before = toks[i - 1];
      for (P p : {P::LParen, P::Comma, P::Question, P::Assign, P::AndAnd, P::OrOr})
        if (before.is(p))
          return close;
      if (!before.is(P::Colon))
        return UINT32_MAX;
      int depth = 0; // (`n ? assert(a) : assert(b);`, no `case 1: assert(n);`)
      for (uint32_t k = i - 1; k-- > 0;)
        if (toks[k].is(P::RParen) || toks[k].is(P::RBracket))
          ++depth;
        else if (toks[k].is(P::LParen) || toks[k].is(P::LBracket))
        {
          if (depth-- == 0)
            break;
        }
        else if (depth == 0 && toks[k].is(P::Question))
          return close;
        else if (depth == 0 && (toks[k].is(P::Semi) || toks[k].is(P::LBrace) || toks[k].is(P::RBrace) || toks[k].is(P::Colon)))
          break;
      return UINT32_MAX;
    }
    // A macro's expansion rescanned as C rescans it (C11 6.10.3.4), as it is written; replaced is the macro's name.
    std::string rescanMacros(std::string result, uint32_t useOffset, const std::string& replaced = std::string())
    {
      std::vector<std::string> disabled;
      if (!replaced.empty())
        disabled.push_back(replaced);
      result = withoutRescanMarks(rescanPainted(std::move(result), useOffset, disabled));
      return in.c ? cMathArgumentsInText(result) : result;
    }
    // Re-scan for nested local macro calls (X-macro pattern: outer expands to inner(args) calls)
    // and for the known function macros (a local macro wrapping SAVING_TAG, for example), which
    // the token-level rewrite does not see inside the expansion's text. Each pass goes one level
    // deeper, until nothing is left to expand: Lua's nest about eight deep (setsvalue2s through
    // checkliveness, righttt and ttypenv to rttype). The names of the macros whose replacement this is, disabled (its
    // own last), C replaces no more, here or in a later rescan (C11 6.10.3.4p2): marked (paintedName) until the expansion
    // is written. An inner macro's expansion is rescanned on its own, with its name disabled; its arguments are text of
    // its use's context, where its name is replaced (`MAX(MAX(a, b), c)`), each rescanned there (useTextOpen). (Until
    // 2026-12-01 each pass replaced every name again, to the 16th: `#define grow(n) grow((n) + 1)` made grow(1) grow(1)
    // with sixteen `+ 1`, and stb_image's `#define stbi__err(x,y) stbi__err(y)` made stbi__err("a", "b") stbi__err().)
    std::string rescanPainted(std::string result, uint32_t useOffset, const std::vector<std::string>& disabled)
    {
      auto inside = [&](const std::string& name)
      {
        std::vector<std::string> names = disabled;
        names.push_back(name);
        return names;
      };
      // (C: a .c file's static of a name another file has too is renamed, a name C replaces no more too)
      auto renamedStatic = [&](const std::string& name, size_t at) -> const std::string*
      {
        if (!in.c || !cStaticRenames || (at > 0 && (result[at - 1] == '.' || result[at - 1] == '>')))
          return nullptr;
        auto renamed = cStaticRenames->find(name);
        return renamed == cStaticRenames->end() ? nullptr : &renamed->second;
      };
      for (int pass = 0; pass < 16; ++pass)
      {
        bool changed = false;
        std::string next;
        for (size_t i = 0; i < result.size();)
        {
          if (result[i] == paintedName)
          {
            size_t j = i + 1;
            while (j < result.size() && isIdentChar(result[j]))
              ++j;
            if (const std::string* renamed = renamedStatic(result.substr(i + 1, j - i - 1), i))
              next += *renamed;
            else
              next.append(result, i, j - i);
            i = j;
            continue;
          }
          if (result[i] == useTextOpen)
          {
            size_t close = i + 1;
            for (int depth = 1; close < result.size(); ++close)
              if (result[close] == useTextOpen)
                ++depth;
              else if (result[close] == useTextClose && --depth == 0)
                break;
            std::vector<std::string> context(disabled.begin(), disabled.end() - (disabled.empty() ? 0 : 1));
            next += rescanPainted(result.substr(i + 1, close - i - 1), useOffset, context);
            changed = true;
            i = std::min(close + 1, result.size());
            continue;
          }
          if (isalpha((unsigned char)result[i]) || result[i] == '_')
          {
            size_t j = i;
            while (j < result.size() && isIdentChar(result[j]))
              ++j;
            std::string name = result.substr(i, j - i);
            // C: a name after `::` is a scoped library's, qualified by the conversion (design.md 16), never a macro's use:
            // opus_types.h's `#define opus_int64 long long` (Windows') in opusfile's `OP_UNLIKELY(pos!=(opus_int64)x)`,
            // whose argument was written `opus::opus_int64`, was written out after the qualifier, `(opus::long long)`.
            if (in.c && i >= 2 && result[i - 1] == ':' && result[i - 2] == ':')
            {
              next += name;
              i = j;
              continue;
            }
            if (name == "assert" && j < result.size() && result[j] == '(' && expressionPosition(next))
            {
              size_t close = closingParen(result, j);
              if (close != std::string::npos)
              {
                next += "([&] { assert(" + result.substr(j + 1, close - j - 1) + "); }())";
                changed = true;
                i = close + 1;
                counts.add("asserts in expressions put in lambdas");
                continue;
              }
            }
            if (std::find(disabled.begin(), disabled.end(), name) != disabled.end())
            {
              const std::string* renamed = renamedStatic(name, i);
              next += renamed ? *renamed : paintedName + name;
              i = j;
              continue;
            }
            // (C: a library's name for C's null pointer as a cast of 0 to void*, nullptr as convertTokens writes it in
            // the text: vulkan_core.h's VK_NULL_HANDLE in SDL3's VULKAN_GLOBAL_FUNCTION)
            if (in.c && !(i > 0 && (result[i - 1] == '.' || result[i - 1] == '>')) && cLibraryNullPointer(name))
            {
              next += "nullptr";
              changed = true;
              i = j;
              continue;
            }
            if (in.c && cWrittenOutMacros && cWrittenOutMacros->count("*") && !cOwnConstant(name))
              if (const std::string* own = cOwnObjectAt(name, useOffset))
              {
                next += rescanPainted(*own, useOffset, inside(name));
                changed = true;
                i = j;
                continue;
              }
            if (in.c && cStaticRenames && cStaticRenames->count(name) && !(i > 0 && (result[i - 1] == '.' || result[i - 1] == '>')))
            {
              next += cStaticRenames->at(name);
              i = j;
              continue;
            }
            if (in.c && !objectMacros.empty())
              if (auto object = objectMacros.find(name); object != objectMacros.end() && macroHoldsAt(object->first, useOffset) && !cOwnConstant(name))
              {
                // C: an object macro inside an expansion too, after `.` as well (`tree[n].Freq` in
                // trees.c's smaller(tree, n, m, depth))
                next += rescanPainted(object->second, useOffset, inside(name));
                changed = true;
                i = j;
                continue;
              }
            if (cMacros && !(i > 0 && (result[i - 1] == '.' || result[i - 1] == '>')))
            {
              // C's macros that are nothing, one keyword or their argument, inside an expansion as
              // in the text (FLUSH_BLOCK's `Tracev((stderr,"[FLUSH]"));`)
              size_t open = j;
              while (open < result.size() && (result[open] == ' ' || result[open] == '\t'))
                ++open;
              bool called = open < result.size() && result[open] == '(';
              size_t close = called ? closingParen(result, open) : std::string::npos;
              if (cMacros->empty.count(name) && !called)
              {
                changed = true;
                i = j;
                continue;
              }
              if (cMacros->noreturn.count(name) && !called)
              {
                next += "[[noreturn]]"; // (CMacros::noreturn)
                changed = true;
                i = j;
                continue;
              }
              if (auto layout = cMacros->layoutAttributes.find(name); layout != cMacros->layoutAttributes.end() && !called)
              {
                next += layout->second; // (smb.h's PACK: `__attribute__((packed))`)
                changed = true;
                i = j;
                continue;
              }
              // (storage words, all of them, and the attributes that lay something out after them, before a keyword
              // macro's one word: vorbis's STIN is `static inline`, as the text writes it, convertTokens)
              if (auto storage = cMacros->storage.find(name); storage != cMacros->storage.end() && !called)
              {
                next += storage->second;
                changed = true;
                i = j;
                continue;
              }
              if (auto keyword = cMacros->keyword.find(name); keyword != cMacros->keyword.end())
              {
                next += keyword->second;
                changed = true;
                i = j;
                continue;
              }
              if (cMacros->emptyCall.count(name) && close != std::string::npos)
              {
                changed = true;
                i = close + 1;
                continue;
              }
              if (cMacros->identity.count(name) && close != std::string::npos)
              {
                next += result.substr(open + 1, close - open - 1);
                changed = true;
                i = close + 1;
                continue;
              }
            }
            const LocalMacro* inner = localMacroAt(name, useOffset); // the definition in force where the outer macro is used
            size_t open = j; // (`NAME (`, as C has it too: glibc's `__FD_SET (fd, fdsetp)`)
            while (open < result.size() && (result[open] == ' ' || result[open] == '\t'))
              ++open;
            // (and the name and its parenthesized arguments put in by two arguments of an outer macro, each its rewritten
            // text between its marks, \x04 and \x05 (expandMacroOnce): Blender's `#define _VA_NARGS_GLUE(x, y) x y`, whose
            // rescan C reads as a call of the name, `_VA_ELEM3 (v, a, b)` in ELEM's expansion when an argument's macro
            // names another macro, `ELEM(type, dndTypePlainText, dndTypeOctetStream)`, which was left a name not declared
            // until 2026-12-12. The call's arguments stay between marks each, and the name's region ends where it stood.)
            bool markedCall = false;
            if (inner && open < result.size() && result[open] == '\x05')
            {
              size_t k = open + 1;
              while (k < result.size() && (result[k] == ' ' || result[k] == '\t'))
                ++k;
              size_t p = k < result.size() && result[k] == '\x04' ? k + 1 : std::string::npos;
              while (p < result.size() && (result[p] == ' ' || result[p] == '\t'))
                ++p;
              if (p < result.size() && result[p] == '(')
              {
                markedCall = true;
                open = p;
              }
            }
            if (inner && open < result.size() && result[open] == '(')
            {
              // Parse arguments from the text.
              size_t k = open + 1;
              int depth = 0;
              std::vector<std::string> innerArgs;
              size_t argStart = k;
              bool closed = false;
              for (; k < result.size(); ++k)
              {
                // An argument an outer macro passed on (taggedArgument), its text and its spelling between the marks, is one
                // argument of this macro, unless its text has a comma outside parentheses: C's rescan reads that as so many
                // arguments (Blender's UNPACK2(v), `((v)[0]), ((v)[1])`, which CLOG_DEBUG passes on to CLOG_AT_LEVEL), and its
                // spelling is no list of them: then its text alone, split at its commas. (Until 2026-12-07 the comma split the
                // marks, and untagged wrote the first part again and again.)
                if (result[k] == '\x01')
                {
                  size_t middle = result.find('\x02', k), end = middle == std::string::npos ? middle : result.find('\x03', middle);
                  if (end != std::string::npos && commaOutsideParentheses(result, k + 1, middle))
                  {
                    result.replace(k, end + 1 - k, result.substr(k + 1, middle - k - 1));
                    --k;
                    continue;
                  }
                  if (end != std::string::npos)
                  {
                    k = end;
                    continue;
                  }
                }
                // (a comment the expansion keeps, as written: an apostrophe in it is no character literal, which took the rest
                // of the line for the argument, the next expansion's call on it too: abseil's ANY_INVOCABLE_IMPL_, whose
                // `ABSL_ASSERT([this]() { /* We checked that this isn't const above ... */ ... }())` ran into the second
                // expansion of the line until 2026-12-20)
                if (size_t end = commentEnd(result, k); end != std::string::npos)
                {
                  k = end - 1;
                  continue;
                }
                if (result[k] == '(' || result[k] == '[' || result[k] == '{')
                  ++depth;
                else if (result[k] == ')' || result[k] == ']' || result[k] == '}')
                {
                  if (depth == 0) { closed = result[k] == ')'; break; }
                  --depth;
                }
                else if (result[k] == ',' && depth == 0)
                {
                  innerArgs.push_back(result.substr(argStart, k - argStart));
                  argStart = k + 1;
                }
                else if (size_t raw = rawStringEnd(result, k); raw != std::string_view::npos)
                  k = raw - 1;
                else if (result[k] == '"' || (result[k] == '\'' && !isDigitSeparator(result, k)))
                {
                  // (a character literal too: Blender's ELEM(*ch, ',', ')'), whose `','` split the argument and whose
                  // `')'` ended the call, until 2026-12-07)
                  char quote = result[k];
                  ++k;
                  while (k < result.size() && result[k] != quote) { if (result[k] == '\\') ++k; ++k; }
                }
              }
              if (closed && (k > argStart || !innerArgs.empty()))
                innerArgs.push_back(result.substr(argStart, k - argStart));
              // Trim whitespace from args.
              for (auto& a : innerArgs)
              {
                while (!a.empty() && isspace((unsigned char)a.front())) a.erase(a.begin());
                while (!a.empty() && isspace((unsigned char)a.back())) a.pop_back();
                if (markedCall && !a.empty())
                  a = "\x04" + a + "\x05";
              }
              // (a marked call: its arguments' region ends right after the `)`, which the call takes with it)
              bool marksClosed = !markedCall || (closed && k + 1 < result.size() && result[k + 1] == '\x05');
              if (closed && marksClosed && argumentsFit(*inner, innerArgs.size()))
              {
                // (the text here is both the arguments and their spelling, but for one an outer macro passed on with
                // both (taggedArgument): one the inner macro passes on to another macro, which may paste or stringize
                // it, is put in with its macros expanded (C11 6.10.3.1), as at a use in the text. curl's CURL_OFF_T_MAX
                // is CURL_OFF_T_C(0x7FFFFFFFFFFFFFFF), which passes CURL_SUFFIX_CURL_OFF_T through
                // CURLINC_OFF_T_C_HLPR1 to HLPR2's `Val ## Suffix`: the macro's name was pasted,
                // `0x7FFFFFFFFFFFFFFFCURL_SUFFIX_CURL_OFF_T`, not its L.)
                std::vector<std::string> rewritten, spelled;
                for (const std::string& a : innerArgs)
                {
                  rewritten.push_back(untagged(a, true));
                  spelled.push_back(withoutRescanMarks(untagged(a, false)));
                }
                if (markedCall)
                  next += '\x05';
                next += rescanPainted(expandMacroOnce(*inner, rewritten, &spelled, useOffset, &disabled), useOffset,
                                      inside(inner->name.empty() ? name : inner->name));
                if (markedCall)
                  ++k;
                changed = true;
                i = k + 1;
                continue;
              }
            }
            const std::string* kf = declaresFunction(name) || ownMacro(name) ? nullptr : knownFunctionMacroFor(name);
            size_t close = kf && j < result.size() && result[j] == '(' ? closingParen(result, j) : std::string::npos;
            if (close != std::string::npos)
            {
              // As in convertTokens: $1 stands for the argument text (`L$1` joins the literal, `_T( "x" )` too).
              const std::string& macro = functionMacroText(name, kf);
              size_t dollar = macro.find("$1");
              std::string argument = result.substr(j + 1, close - j - 1);
              if (dollar != std::string::npos && dollar > 0 && isIdentChar(macro[dollar - 1]))
                argument.erase(0, argument.find_first_not_of(" \t"));
              if (dollar == std::string::npos)
                next += withFileAndLine(macro, useOffset);
              else
                next += withFileAndLine(macro.substr(0, dollar), useOffset) + argument +
                        withFileAndLine(macro.substr(dollar + 2), useOffset);
              changed = true;
              i = close + 1;
              continue;
            }
            const std::string* am = declaresFunction(name) || ownMacro(name) ? nullptr : argumentMacroFor(name);
            close = am && j < result.size() && result[j] == '(' ? closingParen(result, j) : std::string::npos;
            if (close != std::string::npos)
            {
              // The arguments are text here already: $N and #N both come from it.
              std::vector<std::string> args;
              int depth = 0;
              size_t argStart = j + 1;
              for (size_t k = j + 1; k <= close; ++k)
              {
                char c = result[k];
                if (size_t end = commentEnd(result, k); end != std::string::npos && end <= close)
                  k = end - 1; // (a comment: no commas, no literals)
                else if (size_t raw = rawStringEnd(result, k); raw != std::string_view::npos)
                  k = raw - 1;
                else if (c == '"' || (c == '\'' && !isDigitSeparator(result, k)))
                  for (++k; k < close && result[k] != c; ++k)
                    k += result[k] == '\\';
                else if (c == '(' || c == '[' || c == '{')
                  ++depth;
                else if ((c == ')' || c == ']' || c == '}') && depth > 0)
                  --depth;
                else if ((c == ',' && depth == 0) || k == close)
                {
                  std::string a = result.substr(argStart, k - argStart);
                  while (!a.empty() && isspace((unsigned char)a.front()))
                    a.erase(a.begin());
                  while (!a.empty() && isspace((unsigned char)a.back()))
                    a.pop_back();
                  args.push_back(a);
                  argStart = k + 1;
                }
              }
              if (args.size() == arityOf(*am))
              {
                std::vector<std::string> spelled;
                for (const std::string& a : args)
                  spelled.push_back(withoutRescanMarks(a));
                next += expandArguments(*am, args, spelled);
                changed = true;
                i = close + 1;
                continue;
              }
            }
            // A string, name or spliced macro (lstring.h's `luaS_newliteral(L, MEMERRMSG)` gives
            // `"" MEMERRMSG`), which convertTokens writes out at the uses it sees, but not in here.
            // Another name for a function is one before a call too: luaconf.h's lua_number2str is
            // `sprintf(...)`, which override_printf.h's `#define sprintf trio_sprintf` makes trio's
            // in Lua's C++ build (the C runtime's printed 0/0 as `-nan(ind)`, trio `nan`). In C++ any
            // object macro written out is one before a call, where no function-like macro of its name
            // holds, as the preprocessor rescans it and as convertTokens writes such a call in the text:
            // Blender's bmesh_error.hh `#define _BMESH_DUMMY_ABORT abort` (written out: Blender has
            // variables named abort), which BMESH_ASSERT's text calls; until 2026-12-14 its uses in
            // BMESH_ASSERT's expansions stayed `_BMESH_DUMMY_ABORT()`, "not declared" (36 errors). A macro that is another
            // name is one after `.`, `->` and `::` too, as in the text (Blender's list_sort_impl.h: `#define SORT_ARG(n)
            // ((n)->SORT_IMPL_LINKTYPE_DATA)`, which its includers define as a member's name).
            if (const std::string* om = objectMacroUseAt(name, useOffset);
                om && (!(j < result.size() && result[j] == '(') || isAliasMacro(name, *om) || (!in.c && !inner)) &&
                (!(i > 0 && (result[i - 1] == '.' || (result[i - 1] == '>' && i > 1 && result[i - 2] == '-') ||
                             (result[i - 1] == ':' && i > 1 && result[i - 2] == ':'))) ||
                 (!in.c && isPlainName(*om))) &&
                !cOwnConstant(name))
            {
              next += rescanPainted(*om, useOffset, inside(name));
              changed = true;
              i = j;
              continue;
            }
            // The object-like names the converter rewrites (SDL_PRIs64 in a LOG_GRAPHICS_DEBUG
            // argument, FAR, ...), which the token-level rewrite does not see inside the expansion; a built-in's other
            // spelling before its arguments too (Unreal's STRUCT_OFFSET under clang: `__builtin_offsetof(struc, member)`).
            if (auto km = knownMacros.find(name); km != knownMacros.end() &&
                                                     (!(j < result.size() && result[j] == '(') || name.rfind("__builtin_", 0) == 0) &&
                                                     !(in.c && knownMacrosOfTheGamesCpp.count(name)) && !ownMacro(name))
            {
              next += km->second;
              changed = true;
              i = j;
              continue;
            }
            next.append(result, i, j - i);
            i = j;
            continue;
          }
          if (result[i] == '/' && i + 1 < result.size() && (result[i + 1] == '*' || result[i + 1] == '/'))
          {
            // A comment goes as it is: no macro is used inside it, and its words are no literals
            // (DrawQueue's `/* but I'm not sure ... */` took the rest of its expansion for a character
            // literal, and the PUSH_TO_SPRITE_LIST after it stayed unexpanded).
            size_t k = result[i + 1] == '*' ? result.find("*/", i + 2) : result.find('\n', i + 2);
            k = k == std::string::npos ? result.size() : k + (result[i + 1] == '*' ? 2 : 0);
            next.append(result, i, k - i);
            i = k;
            continue;
          }
          if (result[i] == '"' || (result[i] == '\'' && !isDigitSeparator(result, i)))
          {
            // A string or character literal goes as it is: no macro is used inside it.
            size_t k = i + 1;
            if (size_t raw = rawStringEnd(result, i); raw != std::string_view::npos)
              k = raw - 1;
            while (k < result.size() && result[k] != result[i])
              k += result[k] == '\\' ? 2 : 1;
            k = std::min(k + 1, result.size());
            next.append(result, i, k - i);
            i = k;
            continue;
          }
          next += result[i++];
        }
        // (the pass's text, also where it only marked or renamed: the last pass's marks are what keeps a name C replaces no
        // more as it is, in an outer rescan too; until 2026-12-01 a pass that changed nothing else gave back its input
        // unmarked, and an object macro naming itself inside another's expansion, `#define level (level + 1)`, was
        // replaced again in each outer pass, to the 16th)
        result = std::move(next);
        if (!changed)
          break;
      }
      return result;
    }

    // The names of a scoped library in text that never was tokens, qualified as convertTokens
    // qualifies them in code (design.md 16): a function-like macro's body through an alias macro,
    // Lua's `lua_number2str(s,n)` writing `sprintf` that override_printf.h made `trio_sprintf`, is
    // `trio::trio_sprintf`. Literals, members (after `.` or `->`) and qualified names stay.
    std::string qualifyScopedNames(const std::string& s)
    {
      if (!scopedLibraryNames || scopedLibraryNames->empty())
        return s;
      std::string out;
      for (size_t i = 0; i < s.size();)
      {
        char c = s[i];
        if (size_t end = commentEnd(s, i); end != std::string::npos)
        {
          out.append(s, i, end - i); // (a comment as written: no names, no literals)
          i = end;
          continue;
        }
        if (size_t literal = quotedEnd(s, i); literal != std::string::npos)
        {
          out.append(s, i, literal - i);
          i = literal;
          continue;
        }
        if (!(isalpha((unsigned char)c) || c == '_') || (i > 0 && isIdentChar(s[i - 1])))
        {
          out += c;
          ++i;
          continue;
        }
        size_t j = i;
        while (j < s.size() && isIdentChar(s[j]))
          ++j;
        std::string word = s.substr(i, j - i);
        size_t p = out.size();
        while (p > 0 && out[p - 1] == ' ')
          --p;
        bool reached = p > 0 && (out[p - 1] == '.' || (out[p - 1] == '>' && p > 1 && out[p - 2] == '-') || (out[p - 1] == ':' && p > 1 && out[p - 2] == ':'));
        auto library = reached ? scopedLibraryNames->end() : scopedLibraryNames->find(word);
        if (library != scopedLibraryNames->end())
        {
          out += library->second + "::";
          counts.add("names of a scoped library qualified");
        }
        out += word;
        i = j;
      }
      return out;
    }
    // Whether a C++ object macro's text calls a function-like macro that holds at a use (OpenTTD's smallmap_gui.cpp:
    // `#define MKCOLOUR_0000 MKCOLOUR_XXXX(PixelColour{0x00})`, MKCOLOUR_XXXX a function-like macro of the file), or
    // names an object macro the conversion writes out there, another than self (Blender's DEG_depsgraph_query.hh:
    // `#define DEG_OBJECT_ITER_END ITER_END; } ((void)0)`, BLI_iterator.hh's ITER_END the end of the blocks ITER_BEGIN
    // opens; written as it is, the name stayed in the text, which broke the parse of the function and what followed it).
    bool callsLocalMacro(const std::string& body, uint32_t offset, const std::string& self = std::string())
    {
      for (size_t i = 0; i < body.size();)
      {
        if (size_t end = commentEnd(body, i); end != std::string::npos)
        {
          i = end; // (a comment: no names, no literals)
          continue;
        }
        if (size_t literal = quotedEnd(body, i); literal != std::string::npos)
        {
          i = literal;
          continue;
        }
        size_t e = i;
        while (e < body.size() && isIdentChar(body[e]))
          ++e;
        if (e == i)
        {
          ++i;
          continue;
        }
        size_t before = i == 0 ? std::string::npos : body.find_last_not_of(" \t", i - 1);
        bool member = before != std::string::npos &&
                      (body[before] == '.' || (before > 0 && (body.compare(before - 1, 2, "->") == 0 || body.compare(before - 1, 2, "::") == 0)));
        size_t after = body.find_first_not_of(" \t", e);
        if (!isdigit((unsigned char)body[i]) && !member && after != std::string::npos && body[after] == '(' &&
            localMacroAt(body.substr(i, e - i), offset))
          return true;
        if (std::string name = body.substr(i, e - i); !self.empty() && !isdigit((unsigned char)body[i]) && !member &&
            name != self && objectMacroUseAt(name, offset) && !cNamedConstant(name))
          return true;
        i = e;
      }
      return false;
    }
    // C++: an object macro that reads a member or an element (readsMemberOrElement), or calls a function-like macro
    // (callsLocalMacro), written out at a use as the preprocessor rescans it there: the object macros its text names
    // that hold at the use, and a function-like one's call expanded (Squirrel's sqvm.h `#define TARGET
    // _stack._vals[_stackbase+arg0]`, used in sqvm.cpp below its `#define arg0 (_i_._arg0)`; sqvm.cpp's `#define
    // COND_LITERAL (arg3!=0?ci->_literals[arg1]:STK(arg1))`; smallmap_gui.cpp's MKCOLOUR_0000).
    // (expanding: the macros being written out, which the preprocessor does not expand again inside their own text)
    std::string cppWrittenOutObject(const std::string& body, uint32_t offset, std::vector<std::string> expanding, int depth = 0)
    {
      std::string out;
      for (size_t i = 0; i < body.size();)
      {
        char c = body[i];
        if (size_t end = commentEnd(body, i); end != std::string::npos)
        {
          out.append(body, i, end - i); // (a comment as written: no names, no literals)
          i = end;
          continue;
        }
        if (size_t literal = quotedEnd(body, i); literal != std::string::npos)
        {
          out.append(body, i, literal - i);
          i = literal;
          continue;
        }
        if (!(isalpha((unsigned char)c) || c == '_'))
        {
          out += c;
          ++i;
          continue;
        }
        size_t e = i;
        while (e < body.size() && isIdentChar(body[e]))
          ++e;
        std::string name = body.substr(i, e - i);
        i = e;
        size_t p = out.find_last_not_of(" \t");
        bool member = p != std::string::npos && (out[p] == '.' || (p > 0 && out[p] == '>' && out[p - 1] == '-') || (p > 0 && out[p] == ':' && out[p - 1] == ':'));
        bool active = std::find(expanding.begin(), expanding.end(), name) != expanding.end();
        const std::string* inner = member || active || depth >= 8 ? nullptr : objectMacroUseAt(name, offset);
        if (inner && !cNamedConstant(name))
        {
          expanding.push_back(name);
          out += cppWrittenOutObject(*inner, offset, expanding, depth + 1);
          expanding.pop_back();
        }
        else
          out += name;
      }
      if (depth > 0)
        return out;
      // (a function-like macro's expansion names object macros in turn, once more; the arguments it put in with their
      // rewrites, between \x04 and \x05, renamed in their context already, as expandMacro writes them: until 2026-12-07
      // the marks were written out, Blender's ASSERT_SOFT_HARD_LIMITS, which calls CLOG_ERROR with CONTAINER_RNA_ID(cont))
      std::string rescanned = rescanMacros(out, offset);
      return withoutDiagnosticPragmas(
        renameOutsideArguments(rescanned == out ? out : cppWrittenOutObject(rescanned, offset, expanding, 1), offset));
    }
    // The game's classes whose names the library uses, renamed in text that never was tokens; in C,
    // and this file's renamed statics and private names (cStaticRenames) too: trio's math.c names
    // its ieee_double_shape_type in its EXTRACT_WORDS macros, whose expansions are such text.
    std::string renameGameClasses(const std::string& s)
    {
      std::string renamed = qualifyScopedNames(s);
      if (!in.c || !cStaticRenames || cStaticRenames->empty())
        return renamed;
      std::string out;
      for (size_t i = 0; i < renamed.size();)
      {
        char c = renamed[i];
        if (size_t end = commentEnd(renamed, i); end != std::string::npos)
        {
          out.append(renamed, i, end - i); // (a comment as written: no names, no literals)
          i = end;
          continue;
        }
        if (size_t literal = quotedEnd(renamed, i); literal != std::string::npos)
        {
          out.append(renamed, i, literal - i);
          i = literal;
          continue;
        }
        if (!(isalpha((unsigned char)c) || c == '_'))
        {
          out += c;
          ++i;
          continue;
        }
        size_t j = i;
        while (j < renamed.size() && isIdentChar(renamed[j]))
          ++j;
        std::string word = renamed.substr(i, j - i);
        size_t p = out.size();
        while (p > 0 && out[p - 1] == ' ')
          --p;
        bool member = p > 0 && (out[p - 1] == '.' || (out[p - 1] == '>' && p > 1 && out[p - 2] == '-'));
        auto r = member ? cStaticRenames->end() : cStaticRenames->find(word);
        out += r != cStaticRenames->end() ? r->second : word;
        i = j;
      }
      return out;
    }
    // The words of a macro's text, where each starts and ends: not those in its comments and literals, nor in the arguments
    // put in (between \x04 and \x05).
    static std::vector<std::pair<size_t, size_t>> wordsOfText(const std::string& s)
    {
      std::vector<std::pair<size_t, size_t>> words;
      int depth = 0;
      for (size_t i = 0; i < s.size();)
      {
        char c = s[i];
        if (c == '\x04' || c == '\x05')
        {
          depth += c == '\x04' ? 1 : -1;
          ++i;
          continue;
        }
        if (size_t end = literalOrCommentEnd(s, i); end != std::string::npos)
        {
          i = end;
          continue;
        }
        if (!(isalpha((unsigned char)c) || c == '_') || (i > 0 && isIdentChar(s[i - 1])))
        {
          ++i;
          continue;
        }
        size_t j = i;
        while (j < s.size() && isIdentChar(s[j]))
          ++j;
        if (depth == 0)
          words.push_back({i, j});
        i = j;
      }
      return words;
    }
    // Where the comment or the literal that starts at s[i] ends, npos where none does. (A comment the expansion keeps: its
    // words are no names, and a quote in it opens no literal, which took the code after it for a literal and a literal for
    // code: abseil's ANY_INVOCABLE_IMPL_, whose `/*The implementation of a conversion-constructor from "f*/` made its
    // "AnyInvocable use-after-move" `use-after-std::move` until 2026-12-20.)
    static size_t literalOrCommentEnd(const std::string& s, size_t i)
    {
      const size_t end = commentEnd(s, i);
      return end != std::string::npos ? end : quotedEnd(s, i);
    }
    // The text around a place of a macro's text, past spaces, line ends and the arguments' marks: where what is before it
    // ends, where what is after it starts, and the word that ends before it.
    static size_t textBefore(const std::string& s, size_t at)
    {
      while (at > 0 && (isspace((unsigned char)s[at - 1]) || s[at - 1] == '\\' || s[at - 1] == '\x04' || s[at - 1] == '\x05'))
        --at;
      return at;
    }
    static size_t textAfter(const std::string& s, size_t at)
    {
      while (at < s.size() && (isspace((unsigned char)s[at]) || s[at] == '\\' || s[at] == '\x04' || s[at] == '\x05'))
        ++at;
      return at;
    }
    static std::string wordBefore(const std::string& s, size_t at)
    {
      size_t end = textBefore(s, at), start = end;
      while (start > 0 && isIdentChar(s[start - 1]))
        --start;
      return s.substr(start, end - start);
    }
    // Whether a macro's text declares the word from start to end: after a class-key where a block, a `;` or a base list
    // follows, after `using` or `namespace`, or after a type, a pointer or a reference and before what follows a declarator
    // or at the text's end, where the use's `;` follows (ThorVG's tvgInlist.h `#define INLIST_ITEM(T) T* prev; T* next`,
    // whose next was written std::next in each list item's class).
    static bool declaredInText(const std::string& s, size_t start, size_t end)
    {
      static const std::set<std::string> classKeys = {"class", "struct", "union", "enum"};
      static const std::set<std::string> notTypes = {
          "return", "new", "delete", "throw", "case", "sizeof", "alignof", "typeid", "decltype", "co_return", "co_await",
          "co_yield", "else", "do", "not", "and", "or", "xor", "bitand", "bitor", "compl", "operator", "goto", "this",
          "using", "namespace", "typename", "template", "public", "private", "protected", "const", "volatile"};
      std::string previous = wordBefore(s, start);
      size_t b = textBefore(s, start), a = textAfter(s, end);
      char next = a < s.size() ? s[a] : '\0';
      bool colons = next == ':' && a + 1 < s.size() && s[a + 1] == ':';
      if (classKeys.count(previous))
        return next == '{' || next == ';' || (next == ':' && !colons);
      if (previous == "using" || previous == "namespace")
        return true;
      if ((previous.empty() || notTypes.count(previous) || isdigit((unsigned char)previous[0])) &&
          !(b > 0 && (s[b - 1] == '>' || s[b - 1] == '*' || s[b - 1] == '&')))
        return false;
      return next == '(' || next == ';' || next == '=' || next == '{' || next == '[' || next == ',' || next == ')' ||
             (next == ':' && !colons) || next == '\0';
    }
    // The names a removed using-directive finds (directiveRanges), qualified in a macro's text written out at offset as
    // convertTokens qualifies them in code: the directive goes, and its names would be found nowhere, or as another
    // declaration of the name. Blender's gpu_shader_dependency.cc says `using namespace blender::gpu;` in namespace
    // blender, and its SHADER_SOURCE's `new GPUSource(...)` was left bare in each of the 765 uses its source lists make.
    // And a name of the library the place of the use finds bare (stdFoundAt: through a `using namespace std;` or a
    // header's `using std::NAME;` around it), written `std::NAME`, which the file's last step renames as the token pass
    // renames it (stdNamesByText): Cycles' graph/node.h NODE_DECLARE, `static unique_ptr<Node> create(...)`, and
    // NODE_DEFINE, `return make_unique<structname>();`, with util/unique_ptr.h's `using std::unique_ptr;` in namespace
    // ccl, were left bare until 2026-12-08 ("'unique_ptr' is not declared"). So is a name of the file's own `using
    // std::NAME;` before it (stdUsingNames, as the token pass writes the code's): glog's logging.cc says `using
    // std::string;`, and its DEFINE_CHECK_STROP_IMPL's `string* Check##func##expected##Impl(...)` was left bare in each of
    // its four functions until 2026-12-15. Not in the arguments put in (between \x04 and \x05: code, qualified in their
    // context), literals, members (after `.`, `->` or `::`), a destructor's name, nor a name the text declares (`T name
    // =`, `struct Name {`: one of its own, wherever the text names it). A namespace's name before `::` is the one C++'s
    // translation unit finds where the macro is used (namespaceTheUnitFinds).
    std::string qualifyDirectiveNames(const std::string& s, uint32_t offset)
    {
      const bool namespaces = s.find("::") != std::string::npos;
      if (in.c || offset == UINT32_MAX)
        return s;
      const std::vector<std::pair<size_t, size_t>> words = wordsOfText(s);
      if (words.empty())
        return s;
      // (the end of NAME in a qualified name `ns::NAME`, `a::ns::NAME`, whose first name starts at start, where
      // stdQualifierFinds says C++ finds the library's NAME, as stdFoundQualified says of code: Imath's IMATH_ENABLE_IF,
      // `IMATH_INTERNAL_NAMESPACE::enable_if_t<(__VA_ARGS__), int> = 0` with ImathTypeTraits.h's `using
      // std::enable_if_t;` in Imath_3_2, was left `Imath_3_2::enable_if_t` at each of its 50 uses until 2026-12-19; 0
      // otherwise)
      auto stdQualifiedInText = [&](const std::string& text, size_t start) -> size_t
      {
        std::string qualifier, first, name;
        size_t end = start;
        for (size_t p = start;;)
        {
          size_t e = p;
          while (e < text.size() && isIdentChar(text[e]))
            ++e;
          name = text.substr(p, e - p);
          if (first.empty())
            first = name;
          end = e;
          size_t c = textAfter(s, e);
          if (c + 1 >= text.size() || text[c] != ':' || text[c + 1] != ':')
            break;
          size_t next = textAfter(s, c + 2);
          if (next >= text.size() || !(isalpha((unsigned char)text[next]) || text[next] == '_'))
            return size_t(0); // (`a::~b`, `a::operator`, `a::*`: not a name)
          qualifier += name + "::";
          p = next;
        }
        if (qualifier.empty() || text.find_first_of("\x04\x05", start) < end || !stdQualifierFinds(qualifier, first, name, offset))
          return size_t(0); // (nor one with an argument put in: its text is the argument's)
        return end;
      };
      std::set<std::string> declared; // (names of the text's own, wherever it names them)
      for (auto [start, end] : words)
        if (declaredInText(s, start, end))
          declared.insert(s.substr(start, end - start));
      std::string out;
      size_t written = 0;
      bool qualified = false;
      for (auto [start, end] : words)
      {
        std::string name = s.substr(start, end - start);
        size_t b = textBefore(s, start), a = textAfter(s, end);
        bool reached = b > 0 && (s[b - 1] == '.' || (b > 1 && s[b - 1] == '>' && s[b - 2] == '-') || (b > 1 && s[b - 1] == ':' && s[b - 2] == ':'));
        bool destructor = b > 0 && s[b - 1] == '~';
        if (start < written || reached || destructor || declared.count(name) || wordBefore(s, start) == "goto")
          continue;
        bool beforeColons = a + 1 < s.size() && s[a] == ':' && s[a + 1] == ':';
        if (beforeColons)
          findQualifiedBesideLibrarys(s, start, offset);
        if (std::string found = beforeColons && namespaces ? namespaceTheUnitFinds(name, offset) : std::string(); !found.empty())
        {
          out.append(s, written, start - written);
          out += found;
          written = end;
          qualified = true;
          counts.add("namespaces kpp finds elsewhere in the whole program written as C++'s translation unit finds them in a macro's text");
        }
        else if (size_t nameEnd = beforeColons ? stdQualifiedInText(s, start) : 0; nameEnd != 0)
        {
          out.append(s, written, start - written);
          size_t nameStart = nameEnd;
          while (nameStart > 0 && isIdentChar(s[nameStart - 1]))
            --nameStart;
          out += "std::";
          out.append(s, nameStart, nameEnd - nameStart);
          written = nameEnd;
          qualified = true;
          counts.add("std names qualified with a namespace whose header's using-declaration or directive finds them written std's in a macro's text");
        }
        else if (const std::optional<BesideLibrarys> beside = beforeColons ? std::nullopt : foundBesideLibrarys(name, offset);
                 beside && (beside->found.size() != 1 || !beside->found.count("::") || (!beside->librarys.c && !beside->librarys.none)))
          // (functions of the program and of the library, which its arguments choose among: named in the block of the use, as in code)
          nameBesideLibrarys(name, offset, *beside, librarysNameOf(name, false));
        else if (const DirectiveRange* via = directiveFinding(name, offset, beforeColons, true);
            via && via->removed && !beforeColons && !declaredCloser(name, offset, via->at, true, false, true) &&
            staysBare(name, offset, UINT32_MAX, a < s.size() && (s[a] == '(' || s[a] == '<'), *via))
          continue;
        else if (via && (via->removed || (libraryTypes && libraryTypes->count(name)) || globalNamed(name)) && !declaredCloser(name, offset, via->at, true, beforeColons))
        {
          out.append(s, written, start - written);
          out += namespaceWritten(*via, name);
          written = start;
          qualified = true;
          counts.add(via->removed ? "names of a removed using-directive qualified in a macro's text"
                                  : "names clashing with a global one qualified by their namespace in a macro's text");
        }
        else if (std::string to = scopeBeforeHiddenNameInText(name, offset, beforeColons, a < s.size() && (s[a] == '(' || s[a] == '<')); !to.empty())
        {
          out.append(s, written, start - written);
          out += to;
          written = start;
          qualified = true;
        }
        else if (stdFoundAt(name, offset, false))
        {
          // (never as a namespace of the library before `::`, `chrono::seconds`: the last step renames std's names, not
          // its namespaces')
          out.append(s, written, start - written);
          out += "std::";
          written = start;
          qualified = true;
          counts.add("bare std names a using-directive or a header's using-declaration finds qualified in a macro's text");
        }
        else if (auto used = stdUsingNames.find(name); used != stdUsingNames.end() && used->second.begin <= offset &&
                                                         (used->second.end >= toks.size() || offset < toks[used->second.end].offset ||
                                                          used->second.holdsAt(offset)) &&
                                                         !scopeBeforeStdUsing(name, used->second, offset) &&
                                                         !memberBeforeStdUsing(name, used->second, offset) && !localBeforeStdUsing(name, used->second, offset))
        {
          out.append(s, written, start - written);
          out += "std::";
          written = start;
          qualified = true;
          counts.add("bare std names of the file's using-declarations qualified in a macro's text");
        }
      }
      if (!qualified)
        return s;
      out.append(s, written, std::string::npos);
      return out;
    }
    // The arguments of a macro's use whose `(` is at token open, token ranges between top-level commas; the token of its `)`,
    // 0 for none.
    uint32_t macroArguments(uint32_t open, std::vector<std::pair<uint32_t, uint32_t>>& args) const
    {
      uint32_t j = open + 1, argStart = j;
      for (int depth = 0; j < toks.size(); ++j)
      {
        const Token& tj = toks[j];
        if (tj.is(P::LParen) || tj.is(P::LBracket) || tj.is(P::LBrace))
          ++depth;
        else if (tj.is(P::RParen) || tj.is(P::RBracket) || tj.is(P::RBrace))
        {
          if (depth-- > 0)
            continue;
          if (!tj.is(P::RParen))
            return 0;
          if (j > argStart || !args.empty())
            args.push_back({argStart, j});
          return j;
        }
        else if (tj.is(P::Comma) && depth == 0)
        {
          args.push_back({argStart, j});
          argStart = j + 1;
        }
        else if (tj.getKind() == TokenKind::End)
          return 0; // (an argument may hold statements: lvm.c's `vmcase(OP_MOVE, setobjs2s(L, ra, RB(i));)`)
      }
      return 0;
    }
    // A variable that a macro declares by its parameter (param, its index), as `#define EACH(list, cur) for (auto cur =
    // list.head; cur; cur = cur->next)` declares cur, and that is in scope after the macro's text: to the end of the
    // statement after the use where the text ends with the head of one (statement), else to the `}` of its block, with as
    // many blocks in it still open at the text's end as braces says.
    struct MacroLocal
    {
      size_t param;
      bool statement;
      int braces;
    };
    // Those of a macro, read at offset (the macros its text uses are those there).
    const std::vector<MacroLocal>& macroLocalsOf(const LocalMacro& m, uint32_t offset)
    {
      auto [known, added] = macroLocals.try_emplace(&m);
      if (!added) // (or being read: a macro that names itself is no use of it)
        return known->second;
      const std::string& body = m.body;
      std::vector<MacroLocal> locals;
      // The scope of a variable declared at at: to the text's end, or no further than it.
      auto follow = [&](size_t param, size_t at, bool statement, int braces)
      {
        int parens = 0;
        for (size_t p = at; p < body.size();)
        {
          if (size_t end = literalOrCommentEnd(body, p); end != std::string::npos)
          {
            p = end;
            continue;
          }
          char c = body[p++];
          if (c == '(' || c == '[')
            ++parens;
          else if ((c == ')' || c == ']') && --parens < 0)
          {
            statement = true; // (`for (auto cur = ...; ...)`: the statement after its head)
            parens = 0;
          }
          else if (c == '{')
            ++braces;
          else if (c == '}' && (--braces < 0 || (braces == 0 && parens == 0 && statement)))
            return;
          else if (c == ';' && braces == 0 && parens == 0 && statement)
            return;
        }
        locals.push_back({param, statement && braces == 0, braces});
      };
      auto parameter = [&](const std::string& word) { return size_t(std::find(m.params.begin(), m.params.end(), word) - m.params.begin()); };
      for (auto [start, end] : wordsOfText(body))
      {
        const std::string word = body.substr(start, end - start);
        if (size_t param = parameter(word); param < m.params.size())
        {
          if (declaredInText(body, start, end))
            follow(param, end, false, 0);
        }
        else if (size_t open = textAfter(body, end); open < body.size() && body[open] == '(')
          if (const LocalMacro* inner = localMacroAt(word, offset))
          {
            // (declared by a macro that the text uses, given the parameter: `#define EACH_NODE(cur) EACH(nodes, cur)`)
            std::vector<std::string> given{""};
            size_t close = open + 1;
            for (int depth = 0; close < body.size(); ++close)
            {
              char c = body[close];
              if (c == ')' && depth == 0)
                break;
              depth += c == '(' || c == '[' || c == '{' ? 1 : c == ')' || c == ']' || c == '}' ? -1 : 0;
              if (c == ',' && depth == 0)
                given.push_back("");
              else if (!isspace((unsigned char)c) && c != '\\')
                given.back() += c;
            }
            for (const MacroLocal& local : std::vector<MacroLocal>(macroLocalsOf(*inner, offset)))
              if (size_t param = local.param < given.size() ? parameter(given[local.param]) : m.params.size(); param < m.params.size() && close < body.size())
                follow(param, close + 1, local.statement, local.braces);
          }
      }
      return macroLocals[&m] = std::move(locals);
    }
    // The variables that the macros used in the functions' bodies declare by an argument, which the parse sees as a call's: a
    // local from there on (localNames), and the name of a declaration there (declaredNameAt). ThorVG's `INLIST_FOREACH(nodes,
    // pair) {...}`, whose text is `for (auto pair = nodes.head; ...)`, was written `for (auto std::Pair = ...)` until
    // 2026-12-23 where a header says `using namespace std;`, with the loop's body.
    void collectMacroLocals()
    {
      for (uint32_t i = 0; i + 2 < toks.size() && !localMacros.empty(); ++i)
      {
        if (toks[i].getKind() != TokenKind::Identifier || !toks[i + 1].is(P::LParen))
          continue;
        const uint32_t offset = toks[i].offset;
        const LocalMacro* m = localMacroAt(std::string(spelling(i)), offset);
        if (!m)
          m = aliasedFunctionMacroAt(i);
        const std::vector<MacroLocal>* locals = m ? &macroLocalsOf(*m, offset) : nullptr;
        if (!locals || locals->empty() ||
            std::none_of(functionRanges.begin(), functionRanges.end(), [&](const FunctionRange& f) { return f.body <= offset && offset < f.end; }))
          continue;
        std::vector<std::pair<uint32_t, uint32_t>> args;
        const uint32_t close = macroArguments(i + 1, args);
        for (const MacroLocal& local : *locals)
          if (close != 0 && local.param < args.size() && args[local.param].second == args[local.param].first + 1 &&
              toks[args[local.param].first].getKind() == TokenKind::Identifier)
          {
            const uint32_t name = args[local.param].first;
            const uint32_t end = local.statement ? afterStatement(close + 1) : blockEnd(close + 1, local.braces);
            localNames[std::string(spelling(name))].push_back({toks[name].offset, end < toks.size() ? toks[end].offset : uint32_t(text.size())});
            macroDeclaredTokens.insert(name);
          }
      }
    }
    // The braces that a macro's use at token k opens and closes in its text (`#define LOOP_END }`), net.
    int macroBraces(uint32_t k)
    {
      if (toks[k].getKind() != TokenKind::Identifier)
        return 0;
      const std::string name(spelling(k));
      const LocalMacro* m = localMacroAt(name, toks[k].offset);
      const std::string* body = m && k + 1 < toks.size() && toks[k + 1].is(P::LParen) ? &m->body : objectMacroUseAt(name, toks[k].offset);
      int braces = 0;
      for (size_t p = 0; body && p < body->size();)
      {
        size_t end = literalOrCommentEnd(*body, p);
        braces += end != std::string::npos ? 0 : (*body)[p] == '{' ? 1 : (*body)[p] == '}' ? -1 : 0;
        p = end != std::string::npos ? end : p + 1;
      }
      return braces;
    }
    // The token of the `}`, or of the macro's use that writes it, which closes the block around token k with open more
    // blocks open at it.
    uint32_t blockEnd(uint32_t k, int open)
    {
      for (; k < toks.size(); ++k)
        if ((open += toks[k].is(P::LBrace) ? 1 : toks[k].is(P::RBrace) ? -1 : macroBraces(k)) < 0)
          break;
      return k;
    }
    // The token after the statement that starts at token k: a block, a statement after its head (`for (...)`, `if (...)`
    // with its `else`, a macro's use that is one), or up to its `;`.
    uint32_t afterStatement(uint32_t k)
    {
      std::vector<std::pair<uint32_t, uint32_t>> args;
      if (k >= toks.size())
        return k;
      if (toks[k].is(P::LBrace))
        return blockEnd(k + 1, 0) + 1;
      const bool isIf = toks[k].is(Kw::if_);
      if (isIf || toks[k].is(Kw::for_) || toks[k].is(Kw::while_) || toks[k].is(Kw::switch_))
      {
        const uint32_t open = isIf && k + 1 < toks.size() && toks[k + 1].is(Kw::constexpr_) ? k + 2 : k + 1;
        const uint32_t close = open < toks.size() && toks[open].is(P::LParen) ? macroArguments(open, args) : 0;
        const uint32_t after = close != 0 ? afterStatement(close + 1) : k + 1;
        return isIf && after < toks.size() && toks[after].is(Kw::else_) ? afterStatement(after + 1) : after;
      }
      if (toks[k].is(Kw::do_))
        k = afterStatement(k + 1);
      else if (toks[k].getKind() == TokenKind::Identifier && k + 1 < toks.size() && toks[k + 1].is(P::LParen) &&
               localMacroAt(std::string(spelling(k)), toks[k].offset))
        if (uint32_t close = macroArguments(k + 1, args); close != 0 && close + 1 < toks.size() &&
                                                         (toks[close + 1].is(P::LBrace) || toks[close + 1].getKind() == TokenKind::Identifier ||
                                                          toks[close + 1].getKind() == TokenKind::Keyword))
          return afterStatement(close + 1);
      for (int depth = 0; k < toks.size(); ++k)
        if (toks[k].is(P::LParen) || toks[k].is(P::LBracket) || toks[k].is(P::LBrace))
          ++depth;
        else if (toks[k].is(P::RParen) || toks[k].is(P::RBracket) || toks[k].is(P::RBrace))
        {
          if (depth-- == 0)
            return k; // (the block's end: a macro wrote the `;`)
        }
        else if (depth == 0 && toks[k].is(P::Semi))
          return k + 1;
      return k;
    }
    // A macro's expansion with the game's classes renamed in the text that came from its body, not in
    // the arguments put in with their rewrites (between \x04 and \x05, which go): their names had the
    // renames of code, in their context (a std::vector there is the library's Vector already, no
    // game class Vector). At offset, the names a removed using-directive finds are qualified too
    // (qualifyDirectiveNames).
    std::string renameOutsideArguments(const std::string& text, uint32_t offset = UINT32_MAX)
    {
      std::string s = this->qualifyDirectiveNames(text, offset);
      if (s.find('\x04') == std::string::npos)
        return this->renameGameClasses(s);
      std::string out, pending;
      int depth = 0;
      for (char c : s)
        if (c == '\x04' || c == '\x05')
        {
          if (depth == 0 && c == '\x04')
          {
            out += this->renameGameClasses(pending);
            pending.clear();
          }
          depth += c == '\x04' ? 1 : -1;
        }
        else if (depth > 0)
          out += c;
        else
          pending += c;
      return out + this->renameGameClasses(pending);
    }

    bool macroHoldsAt(const std::string& name, uint32_t offset) const
    {
      auto range = ownMacroRanges.find(name);
      return range == ownMacroRanges.end() || (range->second.first <= offset && offset < range->second.second);
    }
    // The text a string, name or spliced macro (objectMacros) writes at offset, or null where it is no macro there:
    // objectMacroAt's in C++, C's as macroHoldsAt has it (C's own objects are cOwnObjects').
    const std::string* objectMacroUseAt(const std::string& name, uint32_t offset) const
    {
      if (!in.c)
        return objectMacroAt(name, offset);
      auto macro = objectMacros.find(name);
      return macro != objectMacros.end() && macroHoldsAt(name, offset) ? &macro->second : nullptr;
    }
    // A name this file defines more than once has the body of the definition that holds at offset: objectMacros' text
    // where it is that one's, else the definition's own where it is a string or a qualified name, the text that needs
    // nothing more (OpenTTD's engines.h: `#define S LandscapeType::Tropic`, later `#define S EngineClass::Steam`), or
    // where its #define line is written out at its uses (OwnMacroDefinition::writtenOut): Blender's GHOST_SystemWayland.cc
    // defines LOG 24 times, `#define LOG (&LOG_WL_POINTER)` and the like, each #undef'd after its section's uses, and until
    // 2026-12-08 only the last one's uses were written out; the others' stayed `LOG`, which named the file's `static
    // CLG_LogRef LOG` of its D-Bus code (133 errors of kpp's check: a CLG_LogRef is no CLG_LogRef*), and would have named
    // a pointer of that name silently. One made a constant (`#define S 5`: `const auto S = 5;`) is no macro there: the
    // use names the constant.
    const std::string* objectMacroAt(const std::string& name, uint32_t offset) const
    {
      auto macro = objectMacros.find(name);
      auto own = ownMacroDefinitions.find(name);
      if (own == ownMacroDefinitions.end() || own->second.size() < 2)
        // (nor another name that holds there for a function-like macro, `#define NOTE CHECK`, which is that macro's use)
        return macro != objectMacros.end() && macroHoldsAt(name, offset) && !localMacroAt(name, offset) ? &macro->second : nullptr;
      for (const OwnMacroDefinition& definition : own->second)
        if (definition.from <= offset && offset < definition.to)
        {
          if (definition.functionLike)
            return nullptr;
          if (macro != objectMacros.end() && collapsedSpaces(macro->second) == definition.body)
            return &macro->second;
          return isStringLiterals(definition.body) || isQualifiedName(definition.body) || definition.writtenOut ? &definition.body : nullptr;
        }
      return nullptr; // (before its first definition, or between an #undef and the next, as macroHoldsAt has it)
    }

    // Whether toks[i] is the first name of a using-directive's namespace, `using namespace shapes::detail;`.
    bool directiveNameAt(uint32_t i) const { return i >= 2 && toks[i - 1].is(Kw::namespace_) && toks[i - 2].is(Kw::using_); }
    // Whether toks[i] is the name a declaration declares rather than one it uses: after a class
    // key, `using`, `namespace` or `goto`, or after a type (a name, `>`, a pointer or reference)
    // and before what follows a declarator (`Set set(...)`: set, not Set). Never a name the parser
    // read in an expression (`Scalar * PerpCW(V)`, `Valid && DistanceSquared(A, B)`: nameExprTokens), nor a using-declaration's
    // qualifier (`using Constants::InputNum;`) or a using-directive's namespace, which a removed directive may find (until
    // 2026-12-22 both stayed as they were written, "'Constants' is not declared": Unreal's PCGFilterByIndexTest.cpp).
    // The last token of `X::current()` where X, qualified or not, is one of the program's aliases of std::source_location and
    // its name starts at token i; UINT32_MAX for any other token.
    uint32_t aliasedCallerLocation(uint32_t i) const
    {
      if (!callerLocations || callerLocations->empty() || (i > 0 && (toks[i - 1].is(P::ColonColon) || toks[i - 1].is(P::Dot) || toks[i - 1].is(P::Arrow))))
        return UINT32_MAX;
      for (uint32_t n = toks[i].is(P::ColonColon) ? i + 1 : i;
           n + 4 < toks.size() && toks[n].getKind() == TokenKind::Identifier && toks[n + 1].is(P::ColonColon); n += 2)
        if (spelling(n + 2) == "current" && toks[n + 3].is(P::LParen))
          return toks[n + 4].is(P::RParen) && callerLocations->count(std::string(spelling(n))) ? n + 4 : UINT32_MAX;
      return UINT32_MAX;
    }

    // Whether the `)` at token i ends a `decltype(...)`, a type.
    bool endsDecltype(uint32_t i) const
    {
      for (uint32_t k = i + 1, depth = 0; k-- > 0;)
        if (toks[k].is(P::RParen))
          ++depth;
        else if (toks[k].is(P::LParen) && --depth == 0)
          return k > 0 && toks[k - 1].is(Kw::decltype_);
      return false;
    }

    bool declaredNameAt(uint32_t i) const
    {
      if (macroDeclaredTokens.count(i))
        return true;
      if (i == 0 || nameExprTokens.count(i) || directiveNameAt(i) || (toks[i - 1].is(Kw::using_) && i + 1 < toks.size() && toks[i + 1].is(P::ColonColon)))
        return false;
      const Token& before = toks[i - 1];
      if (before.is(Kw::class_) || before.is(Kw::struct_) || before.is(Kw::union_) || before.is(Kw::enum_) || before.is(Kw::using_) ||
          before.is(Kw::namespace_) || before.is(Kw::goto_))
        return true;
      bool afterType = before.getKind() == TokenKind::Identifier || before.is(P::Greater) || before.is(P::Shr) || before.is(P::Star) ||
                       before.is(P::Amp) || before.is(P::AndAnd) ||
                       (before.getKind() == TokenKind::Keyword &&
                        (before.is(Kw::void_) || before.is(Kw::bool_) || before.is(Kw::char_) || before.is(Kw::char8_t_) || before.is(Kw::char16_t_) ||
                         before.is(Kw::char32_t_) || before.is(Kw::wchar_t_) || before.is(Kw::short_) || before.is(Kw::int_) || before.is(Kw::long_) ||
                         before.is(Kw::float_) || before.is(Kw::double_) || before.is(Kw::signed_) || before.is(Kw::unsigned_) || before.is(Kw::auto_)));
      return (afterType || before.is(P::RParen)) && i + 1 < toks.size() &&
             (toks[i + 1].is(P::LParen) || toks[i + 1].is(P::Semi) || toks[i + 1].is(P::Assign) || toks[i + 1].is(P::LBrace) ||
              toks[i + 1].is(P::LBracket) || toks[i + 1].is(P::Comma) || toks[i + 1].is(P::Colon) || toks[i + 1].is(P::RParen)) &&
             (afterType || endsDecltype(i - 1)); // (`decltype(auto) fmax(...)`, until 2026-12-22 written `::fmax`, as a call of C's)
    }
    // Whether the name at token n is `remove` called with one argument, `remove(path)`: C's of <cstdio>, where <algorithm>'s
    // takes three, which kpp's `std::remove` is alone.
    bool cRemoveAt(uint32_t n) const
    {
      if (n + 2 >= toks.size() || spelling(n) != "remove" || !toks[n + 1].is(P::LParen))
        return false;
      uint32_t j = n + 2;
      for (int depth = 0; j < toks.size(); ++j)
        if (uint32_t end = templateListEnd(j); end != UINT32_MAX)
          j = end;
        else if (toks[j].is(P::LParen) || toks[j].is(P::LBrace) || toks[j].is(P::LBracket))
          ++depth;
        else if ((toks[j].is(P::RParen) || toks[j].is(P::RBrace) || toks[j].is(P::RBracket)) && depth-- == 0)
          break;
        else if (depth == 0 && toks[j].is(P::Comma))
          return false;
      return j > n + 2;
    }
    // The name at token i is a member reached through `.`, or a method called through `->`
    // (`immediateContext->Map(...)`, a COM method): not the game's class of that name, so none of the
    // renames for those apply. (After `->` a name not called is a trailing return type, `-> Vector`.)
    // C has no trailing return types: there a name after `->` is a member, called or not (OpenSSL's hashtable.c
    // `new->config.ht_free_fn`, whose member the rename of C's `config` took for a name of its own, `new_->config_`,
    // until 2026-12-08: cppinput/c_member_named_config_through_an_arrow).
    bool memberAccessAt(uint32_t i) const
    {
      return i > 0 && (toks[i - 1].is(P::Dot) ||
                       (toks[i - 1].is(P::Arrow) && (in.c || (i + 1 < toks.size() && toks[i + 1].is(P::LParen)))));
    }
    // Whether the token at i follows a `->` as a member's name does (`node->next`), not as the first name of a trailing
    // return type does (trailingReturnTypes: `auto name() const -> string`, `[&](int i) -> string {`), which is a type's
    // name in code. Until 2026-12-15 a trailing return type's was taken for a member everywhere: Blender's shader_tool
    // lambdas `[&](const Member &m) -> string {` under `using namespace std;` stayed `-> string` ("'string' is not
    // declared"), and so did a name that a removed using-directive finds, silently where kpp finds another of the name:
    // `auto make() -> Thing` under `using namespace shapes;` took another file's global Thing (cppinput
    // a_trailing_return_type_names_the_type_cpp_finds).
    bool afterMemberArrow(uint32_t i) const { return i > 0 && toks[i - 1].is(P::Arrow) && !trailingReturnTypes.count(i); }
    // Whether the name at token i is looked up in a class or a scope that is written before it: after `.`, `->` or `::`, with
    // the word `template` between them or not (`rightmost_.template get<0>()`: until 2026-12-23 std's `get`, where a header
    // says `using std::get;`, 105 errors in abseil's trees and hash tables).
    bool foundInWrittenScope(uint32_t i) const
    {
      const uint32_t name = i > 1 && toks[i - 1].is(Kw::template_) ? i - 1 : i;
      return name > 0 && (toks[name - 1].is(P::Dot) || afterMemberArrow(name) || toks[name - 1].is(P::ColonColon));
    }
    // Whether the name that starts at token i is an argument of a conjunction, disjunction or negation (std's, or one a
    // namespace takes from std by name, abseil's `conjunction<std::is_integral<T>, ...>` in namespace absl): the name before
    // the `<` that encloses it, back over the template arguments before it (no `;` or braces between).
    bool argumentOfLogicTrait(uint32_t i) const
    {
      for (int depth = 0; i > 0; --i)
      {
        const Token& t = toks[i - 1];
        if (t.is(P::Semi) || t.is(P::LBrace) || t.is(P::RBrace))
          return false;
        if (t.is(P::Greater))
          ++depth;
        else if (t.is(P::Shr))
          depth += 2;
        else if (t.is(P::Less) && depth-- == 0)
        {
          if (i < 2 || toks[i - 2].getKind() != TokenKind::Identifier)
            return false;
          std::string_view name = spelling(i - 2);
          return name == "conjunction" || name == "disjunction" || name == "negation" || name == "conjunction_v" ||
                 name == "disjunction_v" || name == "negation_v";
        }
      }
      return false;
    }
    // Whether the name that starts at token i is a base of a class, in its head's list after the `:` (`struct is_float_like
    // : public std::is_floating_point<T> {}`, `class Node : Base<int>, std::is_x<T>`): what is before it, back to the
    // class's `struct`, `class` or `union`, is base specifiers (outside template arguments, no `;`, braces, parentheses,
    // `=` or `?`), and there is a `:` between.
    bool baseSpecifierAt(uint32_t i) const
    {
      bool colon = false;
      int depth = 0; // (template arguments, read backwards)
      for (uint32_t k = i; k-- > 0;)
      {
        const Token& t = toks[k];
        if (t.is(P::Greater))
          ++depth;
        else if (t.is(P::Shr))
          depth += 2;
        else if (t.is(P::Less) && depth > 0)
          --depth;
        else if (depth > 0)
          continue;
        else if (t.is(P::Colon))
          colon = true;
        else if (t.is(Kw::struct_) || t.is(Kw::class_) || t.is(Kw::union_))
          return colon;
        else if (t.is(P::Semi) || t.is(P::LBrace) || t.is(P::RBrace) || t.is(P::LParen) || t.is(P::RParen) || t.is(P::Assign) ||
                 t.is(P::Question) || t.is(P::Less) || t.getKind() == TokenKind::End)
          return false;
      }
      return false;
    }
    // One of std's traits that give a type, named as the class it is and not by its `::type`, its name's first token i and the
    // end of its arguments close: `struct ForwardT : std::conditional<c, T, T&&> {};` (abseil's function_ref.h), `template
    // <bool C, typename T> using conj_expr_if = std::conditional<!C, const T&, T*>;` (Eigen), whose users write
    // `ForwardT<T>::type` and `conj_expr_if<C, T>::type`. The library's trait is the type itself (std::Conditional<c, A, B> is
    // A or B) or has another member (std::TupleElement's Type), so that `type` was no member there, or, silently, the chosen
    // type's own, until 2026-12-22. A struct with that member is written, `struct ForwardT { using type =
    // std::Conditional<c, T, T&&>; };`, for the base and for the alias. False, and nothing written, elsewhere.
    bool traitClassAsStruct(uint32_t i, uint32_t close)
    {
      if (i == 0 || close + 1 >= toks.size())
        return false;
      const uint32_t before = i - 1;
      if (before >= 2 && toks[before].is(P::Assign) && toks[before - 1].getKind() == TokenKind::Identifier && toks[before - 2].is(Kw::using_) &&
          toks[close + 1].is(P::Semi))
      {
        replace(toks[before - 2].offset, endOffset(before - 2) - toks[before - 2].offset, "struct");
        replace(toks[before].offset, endOffset(before) - toks[before].offset, "{ using type =");
        insert(endOffset(close + 1), " };");
        counts.add("aliases of a trait's class written as a struct with the trait's type");
        return true;
      }
      const uint32_t colon = toks[before].is(Kw::public_) && before > 0 ? before - 1 : before;
      if (!toks[colon].is(P::Colon) || !toks[close + 1].is(P::LBrace) || !baseSpecifierAt(i))
        return false;
      uint32_t head = colon;
      while (head > 0 && !toks[head].is(Kw::struct_) && !toks[head].is(Kw::class_) && !toks[head].is(Kw::union_))
        --head;
      if (!toks[head].is(Kw::struct_))
        return false;
      replace(toks[colon].offset, endOffset(before) - toks[colon].offset, "{ using type =");
      const bool empty = close + 2 < toks.size() && toks[close + 2].is(P::RBrace) && toks[close + 2].offset == endOffset(close + 1);
      replace(endOffset(close), endOffset(close + 1) - endOffset(close), empty ? "; " : ";");
      counts.add("structs derived from a trait's class given the trait's type");
      return true;
    }
    // A view class's first template argument from token j, written out by C++ as `std::ranges::ref_view<R>` (the view of
    // a container R by reference, which std::views::all makes of one): R without its const, which the library's view
    // class takes for its range and refers to (Views.kpp's ViewedRange), the type that `items | transformView(f)` has.
    // The `std::ranges::ref_view<` and its `>` are removed; gives the last token removed before R (or UINT32_MAX when the
    // argument is no ref_view). A ref_view anywhere else stays as written, undeclared: a container in its place would be
    // a copy of the container.
    uint32_t unwrapRefViewArgument(uint32_t j)
    {
      if (!(j + 6 < toks.size() && spelling(j) == "std" && toks[j + 1].is(P::ColonColon) && spelling(j + 2) == "ranges" &&
            toks[j + 3].is(P::ColonColon) && spelling(j + 4) == "ref_view" && toks[j + 5].is(P::Less)))
        return UINT32_MAX;
      // (the `>` that closes it, or the `>>` of which one `>` does: closing its argument's own list, or the view class's)
      uint32_t k = j + 6;
      for (int depth = 0; k < toks.size(); ++k)
      {
        if (toks[k].is(P::Less))
          ++depth;
        else if ((toks[k].is(P::Greater) && depth-- == 0) || (toks[k].is(P::Shr) && (depth -= 2) < 0))
          break;
        else if (toks[k].is(P::Semi) || toks[k].is(P::LBrace) || toks[k].is(P::RParen) || toks[k].getKind() == TokenKind::End)
          return UINT32_MAX;
      }
      uint32_t first = toks[j + 6].is(Kw::const_) ? j + 7 : j + 6;
      if (k >= toks.size() || first >= k)
        return UINT32_MAX;
      remove(toks[j].offset, toks[first].offset - toks[j].offset);
      // (one `>`, with a const written after the type: `ref_view<Vector<int> const>`)
      uint32_t from = toks[k - 1].is(Kw::const_) && k - 1 > first ? endOffset(k - 2) : toks[k].offset;
      remove(from, toks[k].offset + 1 - from);
      return first - 1;
    }
    // Whether the bare name at token i is the library's, which C++ finds through a `using namespace std;`
    // (stdDirectiveRanges, or a header's in headerStdNames) or a header's `using std::NAME;` in a namespace around it
    // (headerStdNames): a name std has under a kpp name of the library (stdNames), or one of its namespaces the
    // conversion knows before `::` (`chrono::seconds`), that nothing the program declares hides there: a local or
    // parameter, a member of a class or namespace around it, a function a namespace around it declares (Mantaflow's own
    // min would be called), a name declared here, a member reached through `.` or `->`. A directive's names are found as
    // if declared in the global namespace ([namespace.udir] 2), so the program's global name of that name is found too
    // and stays the program's. Freestyle's headers say `using namespace std;`, Cycles' util/string.h `using std::string;`
    // in namespace ccl: until 2026-12-07 their names stayed bare, "not declared" (3,800 errors of kpp's check of Blender).
    bool stdFoundBare(uint32_t i) const
    {
      if (stdDirectiveRanges.empty() && !headerStdNames)
        return false;
      if (toks[i].getKind() != TokenKind::Identifier ||
          foundInWrittenScope(i) || (i > 0 && toks[i - 1].is(P::Tilde)))
        return false;
      return stdFoundAt(std::string(spelling(i)), toks[i].offset, i + 1 < toks.size() && toks[i + 1].is(P::ColonColon), i);
    }
    // Whether a class derives from a stream of the library (`class fstream : public std::fstream`, or `: public fstream`
    // after `using namespace std;`, the name declared by nothing of the program), directly or through classes of the
    // program.
    bool derivesFromStdStream(const ClassDecl* c, int depth) const
    {
      static const std::set<std::string_view> streams = {
        "ios_base", "ios", "basic_ios", "istream", "ostream", "iostream", "basic_istream", "basic_ostream", "basic_iostream",
        "ifstream", "ofstream", "fstream", "basic_ifstream", "basic_ofstream", "basic_fstream", "istringstream",
        "ostringstream", "stringstream", "basic_istringstream", "basic_ostringstream", "basic_stringstream"};
      if (!c || depth > 16)
        return false;
      for (const ClassDecl::Base& b : c->bases)
      {
        if (!b.type || b.type->kind != NodeKind::NamedType)
          continue;
        auto* named = static_cast<const NamedType*>(b.type);
        const QualifiedName& name = named->name;
        if (name.empty() || name.last().symbol == UINT32_MAX)
          continue;
        bool written = name.parts.size() == 1 && !named->resolved;
        if (name.parts.size() == 2 && name.parts[0].symbol != UINT32_MAX && symbols.name(name.parts[0].symbol) == "std")
          written = true;
        if (written && streams.count(symbols.name(name.last().symbol)))
          return true;
        if (named->resolved)
          if (Decl* def = global.definitionOf(named->resolved); def && def->kind == NodeKind::ClassDecl &&
                                                                 derivesFromStdStream(static_cast<const ClassDecl*>(def), depth + 1))
            return true;
      }
      return false;
    }
    // (run's walk, for each node: streamClassRanges)
    void collectStreamClassRange(Node* n)
    {
      if (in.c || (n->kind != NodeKind::ClassDecl && n->kind != NodeKind::FunctionDecl) || static_cast<Decl*>(n)->endToken == 0)
        return;
      const ClassDecl* cls = nullptr;
      if (n->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(n)->isDefinition)
        cls = static_cast<ClassDecl*>(n);
      else if (n->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(n)->name.parts.size() >= 2)
        if (Decl* owner = global.owningClass(static_cast<Decl*>(n)))
          if (Decl* def = global.definitionOf(owner); def && def->kind == NodeKind::ClassDecl)
            cls = static_cast<const ClassDecl*>(def);
      if (cls && derivesFromStdStream(cls, 0))
        streamClassRanges.push_back({n->token, static_cast<Decl*>(n)->endToken});
    }
    // Whether the bare `ios_base` at token i is the library's, as C++ finds it in a class derived from a stream of the
    // library and in that class's member functions defined outside it: the injected name of the stream's base std::ios_base
    // ([class.pre] 2), which kpp's class (std::FileStream, ...) has not. Blender's blenlib fstream, derived from
    // std::fstream, writes `ios_base::openmode mode = ios_base::in | ios_base::out` (4 "not declared" until 2026-12-21).
    // Not where a local, or a member of the class, of the name hides it; a namespace's ios_base around the class does not,
    // as C++ looks in the class and its bases first.
    bool streamBaseNameAt(uint32_t i) const
    {
      if (streamClassRanges.empty() || toks[i].getKind() != TokenKind::Identifier || spelling(i) != "ios_base" ||
          foundInWrittenScope(i) || (i > 0 && toks[i - 1].is(P::Tilde)))
        return false;
      if (!std::any_of(streamClassRanges.begin(), streamClassRanges.end(), [&](const auto& r) { return r.first <= i && i < r.second; }))
        return false;
      uint32_t offset = toks[i].offset;
      for (const auto* locals : {&localNames, &localTypeNames})
        if (auto l = locals->find("ios_base"); l != locals->end())
          for (auto [declared, end] : l->second)
            if (declared <= offset && offset < end)
              return false;
      return !declaredNameAt(i) && !classMemberNamedAt("ios_base", offset);
    }
    // stdNames' entry of std's NAME: its own, or that of its NAME_t for a trait that the library has as its type alone,
    // `typename make_unsigned<T>::type` (std::MakeUnsigned<T>). Until 2026-12-22 such a trait's bare name after a header's
    // `using std::make_unsigned;` stayed, "not declared" (Eigen's MathFunctions.h). Not `void`, the one keyword so named: a
    // macro's text is asked by its words (qualifyDirectiveNames), and std has void_t.
    static std::map<std::string, std::string>::const_iterator libraryNameOf(const std::string& name)
    {
      auto mapped = stdNames.find(name);
      return mapped != stdNames.end() || name == "void" ? mapped : stdNames.find(name + "_t");
    }
    // stdFoundBare's rules for a bare name at offset, before `::` or not: those of its place, and with token, the name's
    // token, those of the token too (a name declared there, a member reached through `.` or `->`, offsetof's member). A
    // name in a macro's text written out at offset has no token (qualifyDirectiveNames, which looks at the text itself).
    bool stdFoundAt(const std::string& name, uint32_t offset, bool beforeColons, uint32_t token = UINT32_MAX) const
    {
      if (stdDirectiveRanges.empty() && !headerStdNames)
        return false;
      auto mapped = libraryNameOf(name);
      bool namespaceOfStd = (name == "chrono" || name == "views" || name == "ranges" || name == "regex_constants") && beforeColons;
      if (!namespaceOfStd && (mapped == stdNames.end() || mapped->second.compare(0, 5, "std::") != 0))
        return false;
      bool directive = false, declaration = false;
      for (auto [begin, end] : stdDirectiveRanges)
        if (begin <= offset && offset < end)
          directive = true;
      if (headerStdNames)
      {
        std::string around = namespaceAround(offset);
        for (const StdNamesFound& found : *headerStdNames)
          if (around.compare(0, found.key.size(), found.key) == 0)
          {
            if (found.all)
              directive = true;
            else if (found.names.count(name))
              declaration = true;
          }
      }
      if (!directive && !declaration)
        return false;
      // (nor a member's name in offsetof's designator, which C++ looks up in the class alone: Mantaflow's pvec3.cpp
      // `offsetof(PbVec3, data)` after its headers' `using namespace std;` was written `offsetof(PbVec3, std::data)`
      // until 2026-12-08, where no global of the program was named data)
      if (token != UINT32_MAX && (declaredNameAt(token) || memberAccessAt(token) || offsetofMemberAt(token) || labelTokens.count(token)))
        return false;
      // (nor a member of the class whose member function the name is in, which C++ finds first: classMemberNamedAt)
      if (classMemberNamedAt(name, offset))
        return false;
      // (in the program's own block of namespace std, a class template of the library is std's, whatever names it there: the
      // program's specializations of it declare no template of their own. Eigen's Half.h and abseil's int128.h derive one
      // from another, `struct numeric_limits<const Eigen::half> : numeric_limits<Eigen::half> {};`, a base "not declared"
      // until 2026-12-20)
      if (mapped != stdNames.end() && mapped->second.size() > 5 && isupper((unsigned char)mapped->second[5]) &&
          std::any_of(ownStdBlocks.begin(), ownStdBlocks.end(), [&](const auto& b) { return b.first <= offset && offset < b.second; }))
        for (const auto* locals : {&localNames, &localTypeNames})
        {
          auto l = locals->find(name);
          if (l != locals->end() && std::any_of(l->second.begin(), l->second.end(),
                                                [&](const auto& d) { return d.first <= offset && offset < d.second; }))
            return false;
          if (locals == &localTypeNames)
            return true;
        }
      // (nor a call of a function of the program C++ finds by an argument: argumentFoundFunction)
      if (shadowedAt(name, offset, true) || programFunctionFoundAt(name, offset) || (token != UINT32_MAX && argumentFoundFunction(name, token)))
        return false;
      return declaration || !scopeNames || !globalNamed(name);
    }
    // The library's name of the class, without its `std::`, where the token i is the class's own name in a specialization
    // that the program's namespace std holds, or in a definition of one of its members (ownStdSpecializations): `hash() =
    // default;`, `~hash()`, `hash &operator=(const hash &)` in its hash<Box<T>>, which kpp's std::Hash<Box<T>> has as Hash.
    // Empty for any other token: before `<` the name is the template's, and a local or a member may have it (`size_t hash =
    // 17;`).
    std::string ownStdClassNameAt(uint32_t i) const
    {
      for (const OwnStdSpecialization& s : ownStdSpecializations)
      {
        if (toks[i].id != s.name || i < s.first || i >= s.end || (i + 1 < toks.size() && toks[i + 1].is(P::Less)) ||
            memberAccessAt(i) ||
            (toks[i - 1].is(P::ColonColon) && !(i > 1 && (toks[i - 2].is(P::Greater) || toks[i - 2].is(P::Shr)))))
          continue;
        auto l = localNames.find(std::string(spelling(i)));
        const uint32_t offset = toks[i].offset;
        if (l == localNames.end() || std::none_of(l->second.begin(), l->second.end(), [&](const auto& d)
                                                  { return d.first <= offset && offset < d.second; }))
          return s.libraryName;
      }
      return std::string();
    }
    // The token of NAME in a qualified name `ns::NAME` (`a::ns::NAME`) starting at token i, where the namespace it names
    // has a header's `using std::NAME;` or `using namespace std;` (headerStdNames) and declares no NAME of its own, so that
    // C++ finds the library's NAME there ([namespace.qual] 2); UINT32_MAX otherwise. toml11's `namespace cxx { using
    // std::enable_if_t; using std::negation; }` and its `cxx::enable_if_t<cxx::negation<...>::value, std::nullptr_t> =
    // nullptr`, nlohmann json's `detail::enable_if_t`: until 2026-12-08 left as written while the using-declaration went
    // (230 "not declared" of kpp's check of Blender). The qualifier is looked up as C++ does, from the namespace it is
    // written in outwards, the first namespace around that declares its first name ending the search; a namespace is named
    // through the inline namespaces it is in too (toml's `toml::cxx::` of `toml::toml11_4_4_0::cxx::`: StdNamesFound's
    // visible). Only a name std has under a kpp name of the library, as stdFoundAt's; not one after `::`, `.` or `->`.
    // Of a longer name the NAME may qualify the rest, a member of the library's class (abseil's compare.h, `using
    // std::strong_ordering;`, and int128.h's `absl::strong_ordering::less`, left as written until 2026-12-22). A name after a
    // `::` of its own is looked up in the global namespace alone (`::lib::string`).
    uint32_t stdFoundQualified(uint32_t i) const
    {
      const bool global = fromGlobalNamespace(i);
      if (!headerStdNames || headerStdNames->empty() || toks[i].getKind() != TokenKind::Identifier ||
          (foundInWrittenScope(i) && !global) || (i > 0 && toks[i - 1].is(P::Tilde)))
        return UINT32_MAX;
      if (spelling(i) == "std")
        return UINT32_MAX;
      std::string qualifier;
      uint32_t n = i;
      while (n + 2 < toks.size() && toks[n].getKind() == TokenKind::Identifier && toks[n + 1].is(P::ColonColon) &&
             toks[n + 2].getKind() == TokenKind::Identifier)
      {
        qualifier += std::string(spelling(n)) + "::";
        n += 2;
        if (stdQualifierFinds(qualifier, std::string(spelling(i)), std::string(spelling(n)), toks[i].offset, global))
          return n;
      }
      return UINT32_MAX;
    }
    // Whether the name at token i is the first after a `::` that nothing qualifies, `return ::lib::f();`.
    bool fromGlobalNamespace(uint32_t i) const
    {
      return i > 0 && toks[i - 1].is(P::ColonColon) &&
             (i == 1 || !(toks[i - 2].getKind() == TokenKind::Identifier || toks[i - 2].is(P::Greater) ||
                          toks[i - 2].is(P::Shr) || toks[i - 2].is(P::RParen)));
    }
    // The token of NAME in the using-declaration at token i, `using std::NAME;` or one of another namespace's `using
    // std::NAME;` (`using detail::enable_if_t;`), which names the library's, or in `using ::int64_t;`, a number type's;
    // UINT32_MAX for another. (`using ::std::int64_t;` too: until 2026-12-29 written `using i64;`, a parse error.)
    uint32_t stdNameOfUsing(uint32_t i) const
    {
      if (!toks[i].is(Kw::using_) || i + 4 >= toks.size())
        return UINT32_MAX;
      const uint32_t first = toks[i + 1].is(P::ColonColon) ? i + 2 : i + 1;
      uint32_t name = UINT32_MAX;
      if (spelling(first) == "std" && first + 2 < toks.size() && toks[first + 1].is(P::ColonColon) &&
          toks[first + 2].getKind() == TokenKind::Identifier)
        name = first + 2;
      else if (first == i + 2 && isNumberNameOfC(spelling(first)))
        name = first;
      else
        name = stdFoundQualified(first);
      return name != UINT32_MAX && name + 1 < toks.size() && toks[name + 1].is(P::Semi) ? name : UINT32_MAX;
    }
    // Whether NAME qualified with qualifier (`cxx::`, `a::cxx::`; first is its first name), written at offset, is the
    // library's name as stdFoundQualified says, for a qualified name in code and in a macro's text alike. C's names, which
    // std has too, are among them (`math::sqrt`, `lib::int64_t`: until 2026-12-29 as written, "not declared"). global: a
    // name of the global namespace's.
    bool stdQualifierFinds(const std::string& qualifier, const std::string& first, const std::string& name, uint32_t offset,
                           bool global = false) const
    {
      if (!headerStdNames || headerStdNames->empty() || first == "std")
        return false;
      const bool known = libraryNameOf(name) != stdNames.end() || cStandardLibraryName(name);
      for (std::string around = global ? std::string() : namespaceAround(offset);;)
      {
        std::string candidate = around + qualifier;
        for (const StdNamesFound& found : *headerStdNames)
          if ((found.key == candidate || found.visible == candidate) && ((found.all && known) || found.names.count(name)))
          {
            auto own = scopeNames ? scopeNames->find(found.key) : ScopeNames::const_iterator();
            return !(scopeNames && own != scopeNames->end() && own->second.count(name));
          }
        if (scopeNames)
          if (auto declared = scopeNames->find(around.empty() ? "(global)" : around); declared != scopeNames->end() && declared->second.count(first))
            return false; // (the first name is a namespace or class here: C++'s lookup ends at it)
        if (around.empty())
          return false;
        size_t cut = around.size() < 3 ? std::string::npos : around.rfind("::", around.size() - 3);
        around = cut == std::string::npos ? std::string() : around.substr(0, cut + 2);
      }
    }
    // The text of a namespace's name at token i as C++'s translation unit finds it, where kpp finds another, empty where
    // they agree: the first name of a qualified name (C++ looks it up among namespaces and types alone, [basic.lookup.qual]
    // 1), a using-directive's or a namespace alias's namespace. kpp sees every file's namespaces, so where a namespace around
    // the code declares a namespace of the name that the file and the headers it includes do not (nestedNamespaces,
    // visibleNamespaces: Blender's blender::ed::animrig, which editors/animation's own files declare), kpp found that one
    // where C++ finds the one further out that the translation unit declares (blender::animrig): `animrig::
    // autokeyframe_property` in blender::ed::object was "not declared" in kpp's check (about 250 such errors in Blender's),
    // and a name that the inner one declares too was the inner one's, silently. So where a using-directive finds one that only
    // other files have, beside the one that C++ finds or closer. Written as the whole namespace C++ finds
    // (`blender::animrig`), from the global namespace where a namespace around the code declares its first name.
    std::string namespaceAsTranslationUnitFinds(uint32_t i) const
    {
      if (!namespaceFiles || !scopeNames || in.c || toks[i].getKind() != TokenKind::Identifier ||
          foundInWrittenScope(i) || (i > 0 && toks[i - 1].is(P::Tilde)))
        return {};
      bool qualifier = i + 1 < toks.size() && toks[i + 1].is(P::ColonColon);
      bool directive = i >= 2 && toks[i - 1].is(Kw::namespace_) && toks[i - 2].is(Kw::using_);
      bool alias = i >= 3 && toks[i - 1].is(P::Assign) && toks[i - 2].getKind() == TokenKind::Identifier && toks[i - 3].is(Kw::namespace_);
      if ((!qualifier && !directive && !alias) || (!directive && i > 0 && toks[i - 1].is(Kw::namespace_)))
        return {}; // (`namespace a::b {` declares)
      return namespaceTheUnitFinds(std::string(spelling(i)), toks[i].offset, !qualifier);
    }
    // The same for a namespace's name written at offset, before `::`: a macro's text has it where the macro is used
    // (qualifyDirectiveNames; until 2026-12-22 it stayed as the macro has it: ED_armature.hh's EBONE_SELECTABLE,
    // `(animrig::bone_is_visible(arm, ebone) && ...)`, used in blender::ed::object). alone: the name of a using-directive or
    // of an alias's namespace, for which C++ looks among namespaces alone ([basic.lookup.udir] 1), before `::` among types too.
    std::string namespaceTheUnitFinds(const std::string& name, uint32_t offset, bool alone = false) const
    {
      if (!namespaceFiles || !scopeNames || in.c || !sharedNamespaceNames || !sharedNamespaceNames->count(name))
        return {};
      // (a block's or a class's own, an alias of a namespace too)
      for (const auto* locals : {&localTypeNames, &localClassMembers})
        if (auto l = locals->find(name); l != locals->end())
          for (auto [declared, end] : l->second)
            if (declared <= offset && offset < end)
              return {};
      if (!alone && classMemberNamedAt(name, offset))
        return {};
      // What one level of the lookup has, the namespaces and the types of the name, by their ScopeNames keys: kpp's, and those that
      // C++'s translation unit has.
      std::set<std::string> kpp, cpp;
      bool type = false; // (one of cpp)
      auto look = [&](const std::string& space, const std::string& around, bool read)
      {
        const std::string scope = space.empty() ? std::string("(global)") : space;
        const auto files = namespaceFiles->find(space + name + "::");
        const bool isType = files == namespaceFiles->end();
        if (isType && (alone || !scopeNamed(scope, name) || !typeNamedIn(scope, name)))
          return;
        const bool unit = isType ? unitDeclares(scope, name) : std::any_of(files->second.begin(), files->second.end(), [&](uint32_t f) { return unitReads(f); });
        if (!unit && space.compare(0, 2, "::") == 0) // (another file's own)
          return;
        kpp.insert(around + name + "::");
        if (!unit || !read)
          return;
        cpp.insert(around + name + "::");
        type = type || isType;
      };
      auto lookWithin = [&](const std::string& space, bool read) // (an inline namespace's are the one's around it)
      {
        look(space, space, read);
        if (!space.empty())
          for (const std::string& within : inlineNamespacesOf(space))
            look(within, space, read);
      };
      auto lookThrough = [&](const std::string& key, bool read) // (what a using-directive naming the namespace of the key finds)
      {
        std::vector<std::string> pending{key};
        for (std::set<std::string> seen{key}; !pending.empty();)
        {
          const std::string space = std::move(pending.back());
          pending.pop_back();
          lookWithin(space, read);
          if (namespaceDirectives)
            if (auto nominated = namespaceDirectives->find(space); nominated != namespaceDirectives->end())
              for (const std::string& next : nominated->second)
                if (seen.insert(next).second)
                  pending.push_back(next);
        }
      };
      std::set<std::string> first; // (what kpp finds, at the innermost level that has any)
      std::vector<std::string> levels = namespacesAround(offset);
      levels.push_back(std::string());
      for (const std::string& scope : levels)
      {
        kpp.clear();
        lookWithin(scope, true);
        if (scope.empty())
          look("::", scope, true); // (the unnamed namespace at the file's top)
        for (const LeakedRange& r : readRanges)
          if (r.begin <= offset && offset < r.end && r.at == scope)
            lookThrough(r.key, true);
        for (const LeakedRange& r : leakedRanges)
          if (r.begin <= offset && offset < r.end && r.at == scope)
            lookThrough(r.key, false);
        if (scope.empty() && fileScopeDirectives)
          for (const std::string& key : *fileScopeDirectives)
            lookThrough(key, true);
        if (first.empty())
          first = kpp;
        if (!cpp.empty())
          break;
      }
      // (a type is scopeBeforeHiddenName's)
      if (cpp.size() != 1 || type || first == cpp)
        return {};
      const std::string key = cpp.begin()->substr(0, cpp.begin()->size() - 2);
      return key == name ? "::" + key : writtenAt(key, offset);
    }
    // The namespace that C++ finds the name of a qualified name `ns::NAME` (`a::ns::NAME`) starting at token i in, where
    // ns, as this file's translation unit has it, declares no NAME, so that C++ looks the name up in the namespaces that
    // ns's using-directives before it nominate ([namespace.qual] 2), and one of them is this file's, which the conversion
    // removes: written (its ScopeNames key, `::` before it where a namespace around the code declares its first name) to
    // replace the qualifier up to NAME's token, which n is set to; empty where kpp finds what C++ finds, where two of the
    // directives find the name (C++'s lookup is ambiguous) or one that stays (a header's) finds it too, and where ns
    // declares the name with a using-declaration. The qualifier is looked up as C++ does, from the namespace the code is
    // in outwards, a class around the code or a local type that declares its first name ending the search. Blender's
    // paint_image_3d.cc says `using namespace blender::bke::image;` in namespace blender::ed::sculpt_paint::image and
    // names bke::image's `image::TileNumber` there. (Until 2026-12-15 written as it was: kpp found another file's NAME of
    // ns where one declares it, silently, and none otherwise: 10 "'image::TileNumber' is not declared" of kpp's check of
    // Blender's conversion.)
    std::string removedDirectiveFindsQualified(uint32_t i, uint32_t& n) const
    {
      if (removedDirectivesIn.empty() || !scopeNames || toks[i].getKind() != TokenKind::Identifier || i + 2 >= toks.size() ||
          !toks[i + 1].is(P::ColonColon) || toks[i + 2].getKind() != TokenKind::Identifier || spelling(i) == "std" ||
          foundInWrittenScope(i) || (i > 0 && (toks[i - 1].is(P::Tilde) || toks[i - 1].is(Kw::namespace_) || toks[i - 1].is(Kw::template_))))
        return {};
      const uint32_t offset = toks[i].offset;
      const std::string first(spelling(i));
      if (auto l = localTypeNames.find(first); l != localTypeNames.end())
        for (auto [declared, end] : l->second)
          if (declared <= offset && offset < end)
            return {};
      for (const ScopeRange& r : scopeRanges)
        if (!r.namespaceBlock && r.begin <= offset && offset < r.end)
          if (auto it = scopeNames->find(r.key); it != scopeNames->end() && it->second.count(first))
            return {};
      std::string space;
      for (std::string around = namespaceAround(offset);;)
      {
        if (around.empty())
        {
          if (!globalNamed(first))
            space = first + "::";
          break;
        }
        if (auto declared = scopeNames->find(around); declared != scopeNames->end() && declared->second.count(first))
        {
          space = around + first + "::";
          break;
        }
        size_t cut = around.size() < 3 ? std::string::npos : around.rfind("::", around.size() - 3);
        around = cut == std::string::npos ? std::string() : around.substr(0, cut + 2);
      }
      if (space.empty())
        return {};
      n = i + 2;
      while (n + 2 < toks.size() && toks[n + 1].is(P::ColonColon) && toks[n + 2].getKind() == TokenKind::Identifier &&
             scopeNames->count(space + std::string(spelling(n)) + "::"))
      {
        space += std::string(spelling(n)) + "::";
        n += 2;
      }
      auto directives = removedDirectivesIn.find(space);
      if (directives == removedDirectivesIn.end())
        return {};
      const std::string name(spelling(n));
      const bool beforeColons = n + 1 < toks.size() && toks[n + 1].is(P::ColonColon);
      if (auto own = scopeNames->find(space); own != scopeNames->end() && own->second.count(name) && unitDeclares(space, name))
        return {};
      if (usingDeclarationNames)
        if (auto declared = usingDeclarationNames->find(space); declared != usingDeclarationNames->end() && declared->second.count(name))
          return {};
      std::string found;
      for (const auto& [at, key] : directives->second)
        if (at < offset && key != found && namespaceFinds(key, name, beforeColons, true))
        {
          if (!found.empty())
            return {};
          found = key;
        }
      if (found.empty())
        return {};
      if (namespaceDirectives)
        if (auto kept = namespaceDirectives->find(space); kept != namespaceDirectives->end())
          for (const std::string& key : kept->second)
          {
            bool removed = std::any_of(directives->second.begin(), directives->second.end(), [&](const auto& d) { return d.second == key; });
            if (!removed && key != found && namespaceFinds(key, name, beforeColons, true))
              return {};
          }
      const std::string foundFirst = found.substr(0, found.find("::"));
      for (const ScopeRange& r : scopeRanges)
        if (r.begin <= offset && offset < r.end)
          if (auto it = scopeNames->find(r.key); it != scopeNames->end() && it->second.count(foundFirst))
            return "::" + found;
      return found;
    }
    // Whether the name at token i is the enumeration's of a `using enum Level;`, for which C++ looks among types alone too
    // ([enum.udecl] 1).
    bool usingEnumNameAt(uint32_t i) const { return i > 1 && toks[i - 1].is(Kw::enum_) && toks[i - 2].is(Kw::using_); }
    // Whether the name at token i after its class-key is a use of the class (`struct Brush *brush`, `sizeof(struct
    // Brush)`), not a declaration of one (`struct Brush {`, `struct Brush;`, `struct Brush : Base`, `struct Brush<T>`). (A `using
    // enum Level;` names one too: until 2026-12-29 it was taken for a declaration, and Level was left as written.)
    bool elaboratedTypeUseAt(uint32_t i) const
    {
      if (usingEnumNameAt(i))
        return true;
      if (i == 0 || i + 1 >= toks.size() ||
          !(toks[i - 1].is(Kw::class_) || toks[i - 1].is(Kw::struct_) || toks[i - 1].is(Kw::union_) || toks[i - 1].is(Kw::enum_)))
        return false;
      const Token& next = toks[i + 1];
      return !next.is(P::LBrace) && !next.is(P::Semi) && !next.is(P::Colon) && !next.is(P::Less) && spelling(i + 1) != "final";
    }
    // C: whether toks[i], in a struct's or union's body, is the name of a member it declares, not a type or a value it
    // names: `ring_buf` after the type in `struct ring_buf ring_buf;`, `*ring_buf, count;`, `(*ring_buf)(void)`, and
    // after a nested struct's body, `struct { ... } ring_buf;`. A name after `struct`, `union` or `enum` is a tag.
    bool cMemberNameAt(uint32_t i) const
    {
      if (i == 0 || toks[i - 1].is(Kw::struct_) || toks[i - 1].is(Kw::union_) || toks[i - 1].is(Kw::enum_))
        return false;
      return declaredNameAt(i) ||
             (toks[i - 1].is(P::RBrace) && i + 1 < toks.size() &&
              (toks[i + 1].is(P::Semi) || toks[i + 1].is(P::Comma) || toks[i + 1].is(P::LBracket) || toks[i + 1].is(P::Colon)));
    }
    // Whether token i is in offsetof's member designator (`offsetof(struct Brush, id)`, `offsetof(S, a.b)`): a member's
    // name, which C++ never looks up where offsetof is written. Not an index in it (`offsetof(S, items[count])`).
    bool offsetofMemberAt(uint32_t i) const
    {
      int depth = 0;
      uint32_t open = UINT32_MAX;
      for (uint32_t j = i; j-- > 0 && open == UINT32_MAX;)
      {
        if (toks[j].is(P::RParen) || toks[j].is(P::RBracket))
          ++depth;
        else if (toks[j].is(P::LParen) || toks[j].is(P::LBracket))
        {
          if (depth == 0)
            open = j;
          --depth;
        }
        else if (toks[j].is(P::Semi) || toks[j].is(P::LBrace) || toks[j].is(P::RBrace))
          return false;
      }
      if (open == UINT32_MAX || open == 0 || !toks[open].is(P::LParen) ||
          (spelling(open - 1) != "offsetof" && spelling(open - 1) != "__builtin_offsetof"))
        return false;
      // (after the comma that ends the type, whose template arguments' commas are inside angle brackets)
      int nesting = 0;
      for (uint32_t j = open + 1; j < i; ++j)
        if (toks[j].is(P::LParen) || toks[j].is(P::LBracket) || toks[j].is(P::Less))
          ++nesting;
        else if (toks[j].is(P::RParen) || toks[j].is(P::RBracket) || toks[j].is(P::Greater))
          --nesting;
        else if (toks[j].is(P::Shr))
          nesting -= 2;
        else if (nesting == 0 && toks[j].is(P::Comma))
          return true;
      return false;
    }

    // std::chrono's names, as the library's time types and functions (Time.kpp, docs/stdlib/time.md): what
    // `std::chrono::NAME` is written as, and a bare NAME after `using namespace std::chrono;`.
    static const std::map<std::string_view, std::string>& chronoNames()
    {
      static const std::map<std::string_view, std::string> names = {
        {"nanoseconds", "Nanoseconds"}, {"microseconds", "Microseconds"}, {"milliseconds", "Milliseconds"},
        {"seconds", "Seconds"}, {"minutes", "Minutes"}, {"hours", "Hours"}, {"days", "Days"},
        {"weeks", "Weeks"}, {"months", "Months"}, {"years", "Years"},
        {"duration", "Duration"}, {"time_point", "TimePoint"}, {"steady_clock", "SteadyClock"},
        {"system_clock", "SystemClock"}, {"high_resolution_clock", "HighResolutionClock"}, {"file_clock", "FileClock"},
        {"hh_mm_ss", "HoursMinutesSeconds"}, {"duration_cast", "durationCast"}, {"time_point_cast", "timePointCast"},
        {"floor", "floor"}, {"ceil", "ceil"}, {"round", "round"}, {"abs", "abs"}};
      return names;
    }

    // A printf-style format's conversions, in the order of the arguments they read: the conversion
    // character ('*' for a width or precision given as an argument) and whether it reads a 64-bit
    // integer (the z, j, t, ll and I64 sizes of d i u x X o).
    struct FormatConversion
    {
      char conversion;
      bool wide;
    };
    static std::vector<FormatConversion> formatConversions(const std::string& format)
    {
      std::vector<FormatConversion> out;
      for (size_t k = 0; k < format.size(); ++k)
      {
        if (format[k] != '%')
          continue;
        if (++k < format.size() && format[k] == '%')
          continue;
        while (k < format.size() && strchr("-+ #0'", format[k]))
          ++k;
        for (int part = 0; part < 2; ++part) // the width, then the precision after a `.`
        {
          if (part == 1 && !(k < format.size() && format[k] == '.'))
            break;
          if (part == 1)
            ++k;
          if (k < format.size() && format[k] == '*')
          {
            out.push_back({'*', false});
            ++k;
          }
          while (k < format.size() && isdigit((unsigned char)format[k]))
            ++k;
        }
        bool isWide = false;
        if (format.compare(k, 3, "I64") == 0)
          isWide = true, k += 3;
        else if (format.compare(k, 3, "I32") == 0)
          k += 3;
        else if (format.compare(k, 2, "ll") == 0)
          isWide = true, k += 2;
        else if (k < format.size() && strchr("zjt", format[k]))
          isWide = true, ++k;
        else
          while (k < format.size() && strchr("hlLqI", format[k]))
            ++k;
        if (k >= format.size())
          break;
        out.push_back({format[k], isWide && strchr("diuxXo", format[k]) != nullptr});
      }
      return out;
    }
    // The format at token i: adjacent literals and the string macros between them (`"%s "
    // UTF8_MULTIPLY " %zu"`), into format; returns its last token.
    uint32_t formatAt(uint32_t i, std::string& format)
    {
      uint32_t last = i;
      for (; last < toks.size(); ++last)
        if (toks[last].getKind() == TokenKind::String)
          format += spelling(last);
        else if (const std::string* macro =
                   toks[last].getKind() == TokenKind::Identifier ? objectMacroUseAt(std::string(spelling(last)), toks[last].offset)
                                                                 : nullptr;
                 macro && isStringLiterals(*macro))
          format += *macro;
        else
          break;
      return last - 1;
    }
    // The `>` that ends the template argument list, or the lambda's template parameters, whose `<` is token k, as the parse of
    // the file read it; UINT32_MAX where that `<` compares.
    uint32_t templateListEnd(uint32_t k) const
    {
      if (!toks[k].is(P::Less))
        return UINT32_MAX;
      if (templateListEnds.empty())
        for (const ParsedFile::TemplateList& list : in.parsed->templateLists)
          templateListEnds.emplace(list.open, list.close);
      auto list = templateListEnds.find(k);
      return list != templateListEnds.end() ? list->second : UINT32_MAX;
    }
    mutable std::unordered_map<uint32_t, uint32_t> templateListEnds;
    // The token ranges [first, end) of the arguments from token at to the call's closing
    // parenthesis, by depth; the last range's end is that parenthesis. (Until 2026-12-29 the commas of a template argument list
    // were the call's: `printf("%d %lld\n", digits<4, 2>(), a)` became `printf("%d %lld\n", digits<4, i64(2>()), a)`.)
    std::vector<std::pair<uint32_t, uint32_t>> argumentRanges(uint32_t at)
    {
      std::vector<std::pair<uint32_t, uint32_t>> out;
      while (at < toks.size())
      {
        uint32_t end = at;
        for (int depth = 0; end < toks.size(); ++end)
          if (uint32_t close = templateListEnd(end); close != UINT32_MAX)
            end = close;
          else if (toks[end].is(P::LParen) || toks[end].is(P::LBracket) || toks[end].is(P::LBrace))
            ++depth;
          else if (toks[end].is(P::RParen) || toks[end].is(P::RBracket) || toks[end].is(P::RBrace))
          {
            if (depth-- == 0)
              break;
          }
          else if (toks[end].is(P::Comma) && depth == 0)
            break;
        if (end == at || end >= toks.size())
          break;
        out.push_back({at, end});
        if (!toks[end].is(P::Comma))
          break;
        at = end + 1;
      }
      return out;
    }
    // Writes the argument [first, end) as `type(argument)`, whose tokens keep their own rewrites: a member's `this->`, a
    // macro's text, `std::ptrdiff_t(a) - b`'s i64. (Until 2026-12-29 the first and the last token were written anew with the
    // parentheses: a member alone was `size_t(limit)`, `f("%zd", std::ptrdiff_t(n))` got one `)` more than `(`.)
    void castArgument(uint32_t first, uint32_t end, const std::string& type)
    {
      insertBefore(toks[first].offset, type + "(");
      insertClosing(endOffset(end - 1), ")");
    }
    // Whether the argument [first, end) is a literal, and no integer: texts, one floating number (after a sign or none) or
    // nullptr.
    bool literalOfNoInteger(uint32_t first, uint32_t end)
    {
      if (std::string text; formatAt(first, text) + 1 == end)
        return true;
      uint32_t at = first + (toks[first].is(P::Minus) || toks[first].is(P::Plus));
      if (at + 1 != end)
        return false;
      std::string_view s = spelling(at);
      if (toks[at].getKind() != TokenKind::Number)
        return s == "nullptr";
      bool hexadecimal = s.size() > 1 && (s[1] == 'x' || s[1] == 'X');
      return s.find_first_of(hexadecimal ? ".pP" : ".eE") != std::string_view::npos;
    }
    // The arguments after each text that a call or a construction is given, by the text's token.
    struct ArgumentsAfterText { Span<Expr*> args; size_t text; };
    std::unordered_map<uint32_t, ArgumentsAfterText> argumentsAfterTexts;
    void noteArgumentsAfterTexts(Span<Expr*> args)
    {
      for (size_t k = 0; k + 1 < args.size(); ++k)
        if (args[k] && args[k]->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(args[k])->literalKind == TokenKind::String)
          argumentsAfterTexts.emplace(args[k]->token, ArgumentsAfterText{args, k});
    }
    // What a value in kpp carries of the one that C++ has: Same, all of it (64 bits, or no integer); Signed and Unsigned, an integer of
    // fewer bits in both; Size, a container's size or a value made of one, a size_t in C++ and an int in kpp's library; Unknown where the
    // declarations do not tell.
    enum class Carried : uint8_t { Unknown, Size, Signed, Unsigned, Same };
    Carried carriedBy(Type* type, int depth = 0)
    {
      while (type && (type->kind == NodeKind::ConstType || type->kind == NodeKind::LRefType || type->kind == NodeKind::RRefType))
        type = type->kind == NodeKind::ConstType ? static_cast<ConstType*>(type)->inner
             : type->kind == NodeKind::LRefType  ? static_cast<LRefType*>(type)->referenced
                                                 : static_cast<RRefType*>(type)->referenced;
      if (!type || depth > 8)
        return Carried::Unknown;
      if (std::string exact = exactIntegerName(type); !exact.empty())
        return exact == "size_t" || exact.find("64") != std::string::npos || exact.find("long") != std::string::npos ? Carried::Same
               : exact[0] == 'u'                                                                                    ? Carried::Unsigned
                                                                                                                    : Carried::Signed;
      if (type->kind == NodeKind::PointerType)
        return Carried::Same;
      if (type->kind == NodeKind::BuiltinType)
      {
        auto* b = static_cast<BuiltinType*>(type);
        return b->keyword == Kw::char_ ? (b->isUnsigned ? Carried::Unsigned : Carried::Signed)
               : b->keyword == Kw::bool_ || b->keyword == Kw::float_ || b->keyword == Kw::double_ ? Carried::Same
                                                                                                  : Carried::Unknown;
      }
      if (type->kind != NodeKind::NamedType)
        return Carried::Unknown;
      auto* named = static_cast<NamedType*>(type);
      Decl* d = named->resolved;
      if (d && d->kind == NodeKind::UsingAliasDecl)
        return carriedBy(static_cast<UsingAliasDecl*>(d)->type, depth + 1);
      if (d && d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
        return carriedBy(static_cast<VariableDecl*>(d)->type, depth + 1);
      // (`std::vector<int>::size_type`, which the C++ parse does not resolve)
      std::string_view last = named->name.parts.empty() || named->name.last().symbol == UINT32_MAX ? std::string_view() : symbols.name(named->name.last().symbol);
      return !d && (last == "size_type" || last == "difference_type")            ? Carried::Size
             : (d && d->kind == NodeKind::ClassDecl) || isWideIntegerType(type) ? Carried::Same
                                                                                 : Carried::Unknown;
    }
    Carried carriedBy(Expr* e, int depth = 0)
    {
      while (e && e->kind == NodeKind::ParenExpr)
        e = static_cast<ParenExpr*>(e)->inner;
      if (!e || depth > 16)
        return Carried::Unknown;
      if (isStdSizeCall(e))
        return Carried::Size;
      auto together = [&](Expr* a, Expr* b)
      {
        const Carried of = carriedBy(a, depth + 1), other = carriedBy(b, depth + 1);
        return of == Carried::Unknown || other == Carried::Unknown   ? Carried::Unknown
               : of == Carried::Size || other == Carried::Size         ? Carried::Size
               : of == Carried::Same || other == Carried::Same         ? Carried::Same
               : of == Carried::Unsigned || other == Carried::Unsigned ? Carried::Unsigned
                                                                       : Carried::Signed;
      };
      switch (e->kind)
      {
        case NodeKind::LiteralExpr:
        {
          if (static_cast<LiteralExpr*>(e)->literalKind != TokenKind::Number)
            return Carried::Unknown;
          std::string_view s = spelling(e->token);
          return isWideInteger(e) ? Carried::Same : s.find_first_of("uU") != std::string_view::npos ? Carried::Unsigned : Carried::Signed;
        }
        case NodeKind::BinaryExpr:
        {
          auto* binary = static_cast<BinaryExpr*>(e);
          if (binary->isKeyword)
            return Carried::Unknown;
          switch (P(binary->op))
          {
            case P::Plus: case P::Minus: case P::Star: case P::Slash: case P::Percent: case P::Amp: case P::Pipe: case P::Caret:
              return together(binary->lhs, binary->rhs);
            case P::Shl: case P::Shr: return carriedBy(binary->lhs, depth + 1);
            default: return Carried::Unknown;
          }
        }
        case NodeKind::UnaryExpr:
        {
          auto* unary = static_cast<UnaryExpr*>(e);
          if (!unary->isKeyword && (P(unary->op) == P::Minus || P(unary->op) == P::Tilde || P(unary->op) == P::Plus || P(unary->op) == P::PlusPlus ||
                                    P(unary->op) == P::MinusMinus))
            return carriedBy(unary->operand, depth + 1);
          break;
        }
        case NodeKind::ConditionalExpr:
          if (auto* c = static_cast<ConditionalExpr*>(e); c->then)
            return together(c->then, c->else_);
          return Carried::Unknown;
        case NodeKind::CallExpr:
          // (`std::ptrdiff_t(n)`: a type that the C++ parse does not declare, read as a function)
          if (auto* callee = static_cast<CallExpr*>(e)->callee; callee->kind == NodeKind::NameExpr && !static_cast<NameExpr*>(callee)->resolved)
          {
            NamedType written;
            written.kind = NodeKind::NamedType;
            written.token = callee->token;
            written.name = static_cast<NameExpr*>(callee)->name;
            return carriedBy(&written);
          }
          break;
        case NodeKind::SizeofExpr: return Carried::Same;
        default: break;
      }
      return carriedBy(plainTypeOf(e));
    }
    // The type that an argument is cast to where a 64-bit conversion of the text at token i reads it, the n-th of count; "" where it stays.
    std::string wideCastOf(uint32_t i, size_t n, size_t count, uint32_t first, uint32_t end, char conversion)
    {
      if (literalOfNoInteger(first, end) || toks[first].is(P::Amp) || toks[first].is(P::LBracket) || (first + 1 == end && spelling(first) == "this"))
        return {};
      // (of a macro's text, or where a template argument list's comma parts the tokens, no expression is known)
      auto known = argumentsAfterTexts.find(i);
      Expr* e = known != argumentsAfterTexts.end() && known->second.args.size() - known->second.text - 1 == count ? known->second.args[known->second.text + 1 + n] : nullptr;
      switch (carriedBy(e))
      {
        case Carried::Same: return {};
        case Carried::Signed: return "int64_t";
        case Carried::Unsigned: case Carried::Size: return "size_t";
        default: return strchr("di", conversion) ? "int64_t" : "size_t";
      }
    }
    // A printf-style format at token i (a string literal, or adjacent ones, that is an argument and
    // has a `%`): an argument a 64-bit conversion reads (%zu, %llu, %I64u and their d/x kin) is
    // written size_t(...) where it is a container's size, the size_t C++ passes there, which the
    // size's int (kpp's library) is not: the vararg would carry 32 bits where printf reads 64. An
    // integer of fewer bits is given 64, of its value (int64_t(...) of a signed one), and one of
    // which the declarations do not tell (templates' instances, fixtures' members) by the
    // conversion. All else keeps the type that C++ passes, since the function may be no printf and
    // go by it: until 2026-12-29 each was size_t(...), so that a template printing its argument by
    // its type wrote 18446744073709551611 for the -5 of its `%lld`, and `Record("%s:%d %lld", file,
    // line, &dynamic)` was given a number for its pointer. Returns the last token of the literal.
    uint32_t widenFormatArguments(uint32_t i)
    {
      std::string format;
      uint32_t last = formatAt(i, format);
      if (format.find('%') == std::string::npos || last + 1 >= toks.size() || !toks[last + 1].is(P::Comma))
        return last;
      std::vector<FormatConversion> conversions = formatConversions(format);
      std::vector<std::pair<uint32_t, uint32_t>> arguments = argumentRanges(last + 2);
      for (size_t n = 0; n < conversions.size() && n < arguments.size(); ++n)
      {
        auto [at, end] = arguments[n];
        bool cast = toks[at].getKind() == TokenKind::Identifier && spelling(at) == "size_t" && toks[at + 1].is(P::LParen);
        if (std::string to = conversions[n].wide && !cast ? wideCastOf(i, n, arguments.size(), at, end, conversions[n].conversion) : std::string(); !to.empty())
        {
          { size_t before = edits.size(); castArgument(at, end, to); for (size_t e = before; e < edits.size(); ++e) widenedFormats[i].push_back(e); }
          counts.add("64-bit printf arguments written size_t or int64_t");
        }
      }
      return last;
    }
    // Whether the declarations say an expression is a 64-bit integer: a variable, member, parameter
    // or function result of such a type (size_t, int64_t, uint64_t, long long, and aliases of them:
    // UnitNumber), arithmetic with one, a cast to one, a literal suffixed so.
    bool isWideIntegerType(Type* type, int depth = 0)
    {
      while (type && (type->kind == NodeKind::ConstType || type->kind == NodeKind::LRefType || type->kind == NodeKind::RRefType))
        type = type->kind == NodeKind::ConstType ? static_cast<ConstType*>(type)->inner
             : type->kind == NodeKind::LRefType  ? static_cast<LRefType*>(type)->referenced
                                                 : static_cast<RRefType*>(type)->referenced;
      if (!type || depth > 8)
        return false;
      if (type->kind == NodeKind::BuiltinType)
        return static_cast<BuiltinType*>(type)->longCount >= 2;
      if (type->kind != NodeKind::NamedType)
        return false;
      auto* named = static_cast<NamedType*>(type);
      const QualifiedName& name = named->name;
      if (!name.parts.empty() && name.last().symbol != UINT32_MAX)
      {
        static const std::set<std::string_view> wide = {"size_t",  "int64_t", "uint64_t", "ptrdiff_t", "intptr_t", "uintptr_t", "intmax_t",
                                                        "uintmax_t", "ssize_t", "time_t"};
        if (wide.count(symbols.name(name.last().symbol)))
          return true;
      }
      Decl* d = named->resolved;
      // `typename container_type::size_type` (FlatSet's, over a std::vector) and the like, which the
      // C++ parse does not resolve: a std container's size_type is size_t, its difference_type
      // ptrdiff_t, whatever width the library's sizes have.
      if (!d && name.parts.size() >= 2 && name.last().symbol != UINT32_MAX)
      {
        std::string_view last = symbols.name(name.last().symbol);
        if (last == "size_type" || last == "difference_type")
          return true;
      }
      if (d && d->kind == NodeKind::UsingAliasDecl)
        return isWideIntegerType(static_cast<UsingAliasDecl*>(d)->type, depth + 1);
      if (d && d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
        return isWideIntegerType(static_cast<VariableDecl*>(d)->type, depth + 1);
      return false;
    }
    bool isWideInteger(Expr* e, int depth = 0)
    {
      while (e && e->kind == NodeKind::ParenExpr)
        e = static_cast<ParenExpr*>(e)->inner;
      if (!e || depth > 16)
        return false;
      switch (e->kind)
      {
        case NodeKind::LiteralExpr:
        {
          std::string_view text = spelling(e->token);
          return static_cast<LiteralExpr*>(e)->literalKind == TokenKind::Number &&
                 (text.find("ll") != std::string_view::npos || text.find("LL") != std::string_view::npos || text.find("i64") != std::string_view::npos);
        }
        case NodeKind::NameExpr:
        case NodeKind::MemberExpr:
          return isWideIntegerType(typeOfExpr(e, 0).type);
        case NodeKind::CallExpr:
        {
          // A std container's size, a size_t in C++ (TestLuaEvents' `%u` of getChunks().size()):
          // written uint32_t(...), as C++ reads it, whichever width the library's sizes have.
          if (isStdSizeCall(e))
            return true;
          Expr* callee = static_cast<CallExpr*>(e)->callee;
          Decl* f = callee->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(callee)->resolved
                  : callee->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(callee)->resolved
                                                         : nullptr;
          return f && f->kind == NodeKind::FunctionDecl && isWideIntegerType(static_cast<FunctionDecl*>(f)->returnType);
        }
        case NodeKind::BinaryExpr:
        {
          auto* binary = static_cast<BinaryExpr*>(e);
          if (binary->isKeyword)
            return false;
          switch (P(binary->op))
          {
            case P::Plus: case P::Minus: case P::Star: case P::Slash: case P::Percent: case P::Amp: case P::Pipe: case P::Caret:
              return isWideInteger(binary->lhs, depth + 1) || isWideInteger(binary->rhs, depth + 1);
            case P::Shl: case P::Shr: case P::Assign: case P::PlusAssign: case P::MinusAssign:
              return isWideInteger(binary->lhs, depth + 1);
            default:
              return false;
          }
        }
        case NodeKind::UnaryExpr:
        {
          auto* unary = static_cast<UnaryExpr*>(e);
          return !unary->isKeyword && (P(unary->op) == P::Minus || P(unary->op) == P::Tilde || P(unary->op) == P::Plus ||
                                       P(unary->op) == P::PlusPlus || P(unary->op) == P::MinusMinus) && isWideInteger(unary->operand, depth + 1);
        }
        case NodeKind::ConditionalExpr:
        {
          auto* c = static_cast<ConditionalExpr*>(e);
          return (c->then && isWideInteger(c->then, depth + 1)) || isWideInteger(c->else_, depth + 1);
        }
        case NodeKind::CastExpr: return isWideIntegerType(static_cast<CastExpr*>(e)->type);
        case NodeKind::NamedCastExpr: return isWideIntegerType(static_cast<NamedCastExpr*>(e)->type);
        case NodeKind::FunctionalCastExpr: return isWideIntegerType(static_cast<FunctionalCastExpr*>(e)->type);
        default: return false;
      }
    }
    // design.md 14's printf rewrite: a call of ssprintf, or a printf statement, with a literal format
    // becomes toString(...) or print(...) of pieces, the text C printed: the format's text between
    // its conversions as literals, each conversion its argument as the piece that writes it so
    // (`%u` uint32_t(x), the 32 bits printf reads; `%s` p itself (C text is a piece), or the String a c_str() came
    // from; `%5.2f` alignRight(fixed(x, 2), 5); `%08x` hex(x, 8); `%#06x` zeroPadded(withPrefix(hex(x)), 6);
    // `% d` withSpace(x); `%.4d` minDigits(x, 4); `%.8s` counted(p, 8); `%lc` wideChar(x); `%p` address(p)). A
    // conversion outside that leaves the call as it is (counted): the ' flag, `#` on a floating conversion, %E %G
    // %a %n, long double. A `*` width or precision is the argument before the value, which the piece takes after it
    // (LuaHelper's `%*c`, Unreal's `"%*ls%ls", Depth * 2, TEXT(""), *Name`).
    struct PrintfConversion
    {
      std::string flags, length;
      int width = -1, precision = -1;
      bool starWidth = false; // the width is an argument (`%*c`), read before the value
      // `%.*s`: the precision is an argument, read before the value (after a `*` width), the most characters of the text
      // written: std::counted(text, precision) (kovarex, 2026-11-22; Unreal's `"%.*s", View.Len(), View.GetData()`)
      bool starPrecision = false;
      std::string precisionText; // that argument's text
      char conversion = 0;
      bool flag(char f) const { return flags.find(f) != std::string::npos; }
      // Whether trio, the game's formatter, is not known to write the form as C does: a call with one is left to it.
      bool notTrios() const
      {
        return flag(' ') || flag('#') || (flag('0') && starWidth) || (length == "l" && conversion == 'c') || (precision >= 0 && strchr("diuxXos", conversion)) ||
               (starPrecision && conversion != 's') || (flag('+') && !strchr("difeg", conversion));
      }
      std::string form() const // as the format has it, but for its numbers
      {
        return "%" + flags + (starWidth ? "*" : width >= 0 ? "N" : "") + (starPrecision ? ".*" : precision >= 0 ? ".N" : "") + length + conversion;
      }
    };
    // The format's raw text (its literals' contents, escapes as written) cut at its conversions:
    // segments[k] before conversions[k], the last after the last. False when it holds a conversion
    // the rewrite does not write (unsupported names it).
    static bool splitPrintfFormat(const std::string& raw, bool rawLiteral, std::vector<std::string>& segments, std::vector<PrintfConversion>& conversions,
                                  std::string& unsupported)
    {
      std::string segment;
      for (size_t k = 0; k < raw.size(); ++k)
      {
        if (raw[k] == '\\' && k + 1 < raw.size() && !rawLiteral)
        {
          segment += raw.substr(k, 2);
          ++k;
          continue;
        }
        if (raw[k] != '%')
        {
          segment += raw[k];
          continue;
        }
        if (k + 1 < raw.size() && raw[k + 1] == '%')
        {
          segment += '%';
          ++k;
          continue;
        }
        PrintfConversion c;
        size_t p = k + 1;
        while (p < raw.size() && strchr("-+ #0'", raw[p]))
          c.flags += raw[p++];
        if (p < raw.size() && raw[p] == '*')
        {
          c.starWidth = true;
          ++p;
        }
        if (p < raw.size() && isdigit((unsigned char)raw[p]))
        {
          c.width = 0;
          while (p < raw.size() && isdigit((unsigned char)raw[p]))
            c.width = c.width * 10 + (raw[p++] - '0');
        }
        if (p < raw.size() && raw[p] == '.')
        {
          ++p;
          if (p < raw.size() && raw[p] == '*')
          {
            c.starPrecision = true;
            ++p;
          }
          else
            c.precision = 0;
          while (p < raw.size() && isdigit((unsigned char)raw[p]))
            c.precision = c.precision * 10 + (raw[p++] - '0');
        }
        for (const char* length : {"I64", "I32", "hh", "ll", "h", "l", "z", "j", "t", "L", "q"})
          if (raw.compare(p, strlen(length), length) == 0)
          {
            c.length = length;
            p += strlen(length);
            break;
          }
        if (p >= raw.size())
        {
          unsupported = "a format ending in a conversion's middle";
          return false;
        }
        c.conversion = raw[p];
        k = p;
        // (`#` of a floating conversion keeps the zeros %g drops; of `*` or no digits, C's text of a 0 is another; a
        // precision of %c and %p C does not define)
        if (!strchr("diuxXocsfegp", c.conversion) || c.flag('\'') || c.length == "L" || (c.flag('#') && strchr("fegp", c.conversion)) ||
            (c.flag('#') && strchr("xXo", c.conversion) && (c.starPrecision || c.precision == 0)) ||
            ((c.precision >= 0 || c.starPrecision) && strchr("cp", c.conversion)) || (c.flag('0') && c.starPrecision && strchr("diuxXo", c.conversion)))
        {
          unsupported = c.form();
          return false;
        }
        segments.push_back(segment);
        segment.clear();
        conversions.push_back(c);
      }
      segments.push_back(segment);
      return true;
    }
    // An integer type's exact name, when the declarations give it: int32_t for int, uint32_t for
    // unsigned or uint32_t, int64_t for long long, long and unsigned long for C's long (32 bits on
    // Windows, 64 on Linux and FreeBSD), char for char ("" otherwise or when unknown).
    std::string exactIntegerName(Type* type, int depth = 0) const
    {
      while (type && (type->kind == NodeKind::ConstType || type->kind == NodeKind::LRefType || type->kind == NodeKind::RRefType))
        type = type->kind == NodeKind::ConstType ? static_cast<ConstType*>(type)->inner
             : type->kind == NodeKind::LRefType  ? static_cast<LRefType*>(type)->referenced
                                                 : static_cast<RRefType*>(type)->referenced;
      if (!type || depth > 8)
        return {};
      if (type->kind == NodeKind::BuiltinType)
      {
        auto* b = static_cast<BuiltinType*>(type);
        bool isUnsigned = b->isUnsigned || b->keyword == Kw::unsigned_;
        if (b->keyword == Kw::char_)
          return b->isUnsigned || b->isSigned ? std::string() : "char";
        if (b->keyword == Kw::short_)
          return isUnsigned ? "uint16_t" : "int16_t";
        if (b->keyword == Kw::int_ || b->keyword == Kw::unsigned_ || b->keyword == Kw::signed_ || b->keyword == Kw::long_)
        {
          if (b->longCount == 1)
            return isUnsigned ? "unsigned long" : "long";
          return std::string(isUnsigned ? "uint" : "int") + (b->longCount >= 2 ? "64_t" : "32_t");
        }
        return {};
      }
      if (type->kind != NodeKind::NamedType)
        return {};
      auto* named = static_cast<NamedType*>(type);
      if (!named->name.parts.empty() && named->name.last().symbol != UINT32_MAX)
      {
        static const std::map<std::string_view, std::string> names = {
          {"int8_t", "int8_t"},   {"uint8_t", "uint8_t"},   {"int16_t", "int16_t"}, {"uint16_t", "uint16_t"}, {"int32_t", "int32_t"},
          {"uint32_t", "uint32_t"}, {"int64_t", "int64_t"}, {"uint64_t", "uint64_t"}, {"size_t", "size_t"},
          {"intmax_t", "int64_t"},  {"uintmax_t", "uint64_t"}};
        if (auto n = names.find(symbols.name(named->name.last().symbol)); n != names.end())
          return n->second;
      }
      Decl* d = named->resolved;
      if (d && d->kind == NodeKind::UsingAliasDecl)
        return exactIntegerName(static_cast<UsingAliasDecl*>(d)->type, depth + 1);
      if (d && d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
        return exactIntegerName(static_cast<VariableDecl*>(d)->type, depth + 1);
      return {};
    }
    // wchar_t, also by a typedef or alias of it (Unreal's TCHAR)
    bool isWideChar(Type* type, int depth = 0)
    {
      while (type && type->kind == NodeKind::ConstType)
        type = static_cast<ConstType*>(type)->inner;
      if (!type || depth > 8)
        return false;
      if (type->kind == NodeKind::BuiltinType)
        return static_cast<BuiltinType*>(type)->keyword == Kw::wchar_t_;
      if (type->kind != NodeKind::NamedType)
        return false;
      Decl* d = static_cast<NamedType*>(type)->resolved;
      if (d && d->kind == NodeKind::UsingAliasDecl)
        return isWideChar(static_cast<UsingAliasDecl*>(d)->type, depth + 1);
      if (d && d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
        return isWideChar(static_cast<VariableDecl*>(d)->type, depth + 1);
      return false;
    }
    // `%s` of the game's `toCStr(x)`, which convertTokens wrote `toStr(x).c_str()`: the String is
    // the piece, `toStr(x)`, and x itself where its type prints what toStr writes (an integer's
    // decimal digits, a std::string's text), so no `StringView((const char*)(...))` around it.
    bool toCStrPiece(Expr* plain, uint32_t argEnd)
    {
      if (!plain || plain->kind != NodeKind::CallExpr || argEnd < 1 || !toks[argEnd - 1].is(P::RParen))
        return false;
      auto* call = static_cast<CallExpr*>(plain);
      if (call->args.size() != 1 || call->callee->kind != NodeKind::NameExpr)
        return false;
      auto* callee = static_cast<NameExpr*>(call->callee);
      if (callee->name.parts.size() != 1 || callee->name.parts[0].symbol == UINT32_MAX || symbols.name(callee->name.parts[0].symbol) != "toCStr")
        return false;
      uint32_t nameAt = toks[callee->token].offset, closeAt = toks[argEnd - 1].offset;
      Edit* open = nullptr;
      Edit* close = nullptr;
      for (Edit& e : edits)
        if (e.offset == nameAt && e.length > 0 && e.text == "toStr(")
          open = &e;
        else if (e.offset == closeAt && e.length == 1 && e.text == ").c_str()")
          close = &e;
      if (!open || !close)
        return false;
      Type* type = plainTypeOf(call->args[0]);
      std::string exact = exactIntegerName(type);
      if ((!exact.empty() && exact != "char") || (type && isStdStringType(type)))
      {
        open->text.clear();
        close->text.clear();
        counts.add("printf %s of toCStr(x) written x, whose text is toStr's");
      }
      else
      {
        close->text = ")";
        counts.add("printf %s of toCStr(x) written toStr(x)");
      }
      return true;
    }
    // The opening and closing text around an argument that make it the piece a conversion writes;
    // longDecides: whether its cast is C's long's choice, one where long has 32 bits and another where
    // it has 64 (`%lu` of a size_t).
    bool printfPiece(const PrintfConversion& c, Expr* arg, uint32_t argEnd, bool trio, std::string& open, std::string& close, uint32_t& cStrDot,
                     const std::string& widthText = std::string(), bool* longDecides = nullptr)
    {
      // (a `*` width or precision: its argument's text)
      if ((c.starWidth && widthText.empty()) || (c.starPrecision && c.precisionText.empty()) || (trio && c.notTrios()))
        return false;
      // (an integer's precision, its fewest digits, which turns the `0` flag off: C17 7.21.6.1)
      std::string digits = c.starPrecision ? c.precisionText : c.precision >= 0 ? std::to_string(c.precision) : std::string();
      bool zeros = c.flag('0') && !c.flag('-') && (digits.empty() || !strchr("diuxXo", c.conversion));
      Expr* plain = arg;
      while (plain && plain->kind == NodeKind::ParenExpr)
        plain = static_cast<ParenExpr*>(plain)->inner;
      std::string exact = arg ? exactIntegerName(plainTypeOf(arg)) : std::string();
      // (`int32_t(value)`, which the parse reads as a call of the type's name)
      if (exact.empty() && plain && plain->kind == NodeKind::CallExpr && static_cast<CallExpr*>(plain)->args.size() == 1 &&
          static_cast<CallExpr*>(plain)->callee->kind == NodeKind::NameExpr)
      {
        auto* typeName = static_cast<NameExpr*>(static_cast<CallExpr*>(plain)->callee);
        if (!typeName->resolved || typeName->resolved->kind != NodeKind::FunctionDecl)
        {
          NamedType named{};
          named.kind = NodeKind::NamedType;
          named.name = typeName->name;
          named.resolved = typeName->resolved;
          exact = exactIntegerName(&named);
        }
      }
      bool literalInteger = plain && plain->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(plain)->literalKind == TokenKind::Number &&
                            isdigit((unsigned char)spelling(plain->token)[0]) && spelling(plain->token).find('.') == std::string_view::npos;
      // (l is C's long, as printf reads it: 32 bits on Windows, 64 on Linux and FreeBSD (LP64). Until 2026-11-30 it
      // was 32 bits everywhere, so on Linux `%lu` of a 64-bit value, glibc's PRIu64, printed its low 32 bits.)
      auto integerType = [&](bool isSigned)
      {
        if (c.length == "l")
          return std::string(isSigned ? "long" : "unsigned long");
        std::string bits = c.length == "ll" || c.length == "I64" || c.length == "j" || c.length == "q" || c.length == "z" || c.length == "t" ? "64"
                         : c.length == "h"                                                                                                 ? "16"
                         : c.length == "hh"                                                                                                ? "8"
                                                                                                                                           : "32";
        if (c.length == "z" && !isSigned)
          return std::string("size_t");
        return std::string(isSigned ? "int" : "uint") + bits + "_t";
      };
      // (a C long's cast as C writes it, on every platform: `unsigned long(x)` is no functional cast)
      auto castOpen = [](const std::string& type) { return type == "long" || type == "unsigned long" ? "(" + type + ")(" : type + "("; };
      // (the bits of an exact name where C's long has longWidth bits, 0 for char or none; longBits is
      // the platform's)
      auto bits = [](const std::string& name, int longWidth)
      {
        if (name == "long" || name == "unsigned long")
          return longWidth;
        return name == "size_t" ? 64 : name.size() > 4 ? atoi(name.c_str() + (name[0] == 'u' ? 4 : 3)) : 0;
      };
      int longBits = convertPlatform != "windows" || convertPredefines.count("__LP64__") ? 64 : 32;
      auto isUnsigned = [](const std::string& name) { return !name.empty() && (name[0] == 'u' || name == "size_t"); };
      std::string valueOpen, valueClose;
      switch (c.conversion)
      {
        case 'd':
        case 'i':
        case 'u':
        {
          // (no cast where the value's own type prints the same text: an unsigned type no wider than
          // the conversion's, or for a signed conversion a signed one no wider or an unsigned one
          // narrower; `%u` of a u16 is the u16, `%d` of a u8 the u8, `%lu` of a u64 where C's long has 64
          // bits, so glibc's PRIu64 is written as Windows' `%llu` is and the platforms' texts are one. A
          // value C passes otherwise than printf reads it on one platform only, `%lu` of a size_t, is cast
          // there alone: longDecides, for rewritePrintfCall's marks.)
          std::string type = integerType(c.conversion != 'u');
          auto cast = [&](int longWidth)
          {
            int value = bits(exact, longWidth), of = bits(type, longWidth);
            bool printsSame = value > 0 && (isUnsigned(exact) ? value < of || (isUnsigned(type) && value == of) : !isUnsigned(type) && value <= of);
            return exact != type && !printsSame &&
                   !(literalInteger && (type == "int32_t" || type == "uint32_t" || type == "long" || type == "unsigned long"));
          };
          if (longDecides)
            *longDecides = cast(32) != cast(64);
          if (cast(longBits))
            valueOpen = castOpen(type), valueClose = ")";
          if (!digits.empty())
            valueOpen = "std::minDigits(" + valueOpen, valueClose += ", " + digits + ")";
          break;
        }
        case 'x':
        case 'X':
        case 'o':
        {
          std::string type = integerType(false);
          std::string name = c.conversion == 'x' ? "std::hex(" : c.conversion == 'X' ? "std::hexUpper(" : "std::octal(";
          // (no cast for an unsigned value as wide as the conversion's type: `%lx` of a u64 where C's long has 64 bits)
          auto asItIs = [&](int longWidth)
          {
            int value = bits(exact, longWidth);
            return exact == type || literalInteger || (isUnsigned(exact) && value > 0 && value == bits(type, longWidth));
          };
          if (longDecides)
            *longDecides = asItIs(32) != asItIs(64);
          bool same = asItIs(longBits);
          valueOpen = name + (same ? "" : castOpen(type));
          valueClose = std::string(same ? "" : ")");
          // (hex(x, digits), its zeros counted as digits: the `0` flag's width where no prefix is among them)
          if (zeros && c.width > 0 && !c.flag('#'))
          {
            valueClose += ", " + std::to_string(c.width) + ")";
            open = valueOpen, close = valueClose;
            return true;
          }
          if (c.precision > 0)
            valueClose += ", " + digits;
          valueClose += ")";
          if (c.starPrecision || c.precision == 0)
            valueOpen = "std::minDigits(" + valueOpen, valueClose += ", " + digits + ")";
          if (c.flag('#'))
            valueOpen = "std::withPrefix(" + valueOpen, valueClose += ")";
          break;
        }
        case 'c':
          if (c.length == "l")
            valueOpen = "std::wideChar(", valueClose = ")";
          else if (exact != "char")
            valueOpen = "char(", valueClose = ")";
          break;
        case 's':
          if (!digits.empty())
          {
            valueOpen = "std::counted(", valueClose = ", " + digits + ")";
            break;
          }
          // (`%ls`, wide C text: a wchar_t pointer is a piece itself, as a char pointer is; another type fails to compile)
          if (c.length == "l")
            break;
          if (plain && plain->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(plain)->literalKind == TokenKind::String)
            break;
          if (toCStrPiece(plain, argEnd))
            break;
          if (plain && plain->kind == NodeKind::CallExpr && static_cast<CallExpr*>(plain)->args.empty() &&
              static_cast<CallExpr*>(plain)->callee->kind == NodeKind::MemberExpr)
          {
            auto* m = static_cast<MemberExpr*>(static_cast<CallExpr*>(plain)->callee);
            if (m->op == P::Dot && !m->member.parts.empty() && m->member.parts[0].symbol != UINT32_MAX &&
                symbols.name(m->member.parts[0].symbol) == "c_str" && isStdStringType(plainTypeOf(m->base)))
            {
              // (the String itself: the argument's own `.c_str()`, its last tokens, goes)
              uint32_t dot = argEnd >= 4 ? argEnd - 4 : 0;
              if (argEnd >= 4 && toks[dot].is(P::Dot) && spelling(dot + 1) == "c_str" && toks[dot + 2].is(P::LParen) && toks[dot + 3].is(P::RParen))
              {
                cStrDot = dot;
                break;
              }
            }
          }
          {
            // (a char pointer, or the converter knows no type: `(const char*)` as printf read it,
            // glGetString's `const GLubyte*`)
            Type* type = arg ? plainTypeOf(arg) : nullptr;
            while (type && type->kind == NodeKind::ConstType)
              type = static_cast<ConstType*>(type)->inner;
            bool charPointer = false;
            if (type && type->kind == NodeKind::PointerType)
            {
              Type* pointee = static_cast<PointerType*>(type)->pointee;
              while (pointee && pointee->kind == NodeKind::ConstType)
                pointee = static_cast<ConstType*>(pointee)->inner;
              charPointer = (pointee && pointee->kind == NodeKind::BuiltinType && static_cast<BuiltinType*>(pointee)->keyword == Kw::char_ &&
                             !static_cast<BuiltinType*>(pointee)->isUnsigned && !static_cast<BuiltinType*>(pointee)->isSigned) ||
                            isWideChar(pointee); // (a wchar_t pointer is wide C text, a piece too: `(const char*)` of it printed its first character)
            }
            // (`x.c_str()` and `e.what()` are C text whatever x's class: a wide one fails to compile)
            bool cText = plain && plain->kind == NodeKind::CallExpr && static_cast<CallExpr*>(plain)->callee->kind == NodeKind::MemberExpr &&
                         !static_cast<MemberExpr*>(static_cast<CallExpr*>(plain)->callee)->member.parts.empty() &&
                         static_cast<MemberExpr*>(static_cast<CallExpr*>(plain)->callee)->member.parts[0].symbol != UINT32_MAX &&
                         (symbols.name(static_cast<MemberExpr*>(static_cast<CallExpr*>(plain)->callee)->member.parts[0].symbol) == "c_str" ||
                          symbols.name(static_cast<MemberExpr*>(static_cast<CallExpr*>(plain)->callee)->member.parts[0].symbol) == "what");
            bool text = charPointer || cText || (type && isStdStringType(type)) || (plain && plain->kind == NodeKind::ConditionalExpr);
            // (C text is a piece itself, design.md 14, kpp 0.2.1513: no StringView around it)
            if (arg && !text)
            {
              valueOpen = "(const char*)(", valueClose = ")";
              counts.add("printf %s of a pointer of another or unknown type written (const char*)(x)");
            }
          }
          break;
        case 'f':
        case 'e':
        case 'g':
        {
          // (a `*` one as it is: below 0 it is 6, as C has it)
          int precision = c.precision < 0 ? 6 : c.precision;
          if (c.conversion == 'g' && precision == 0)
            precision = 1;
          std::string decimals = c.starPrecision ? digits : std::to_string(precision);
          // (ssprintf's text is trio's, CommonUtil's StringUtil.cpp: the game's TrioPieces.kpp)
          if (trio)
            valueOpen = std::string(c.conversion == 'f' ? "trioFixed(" : c.conversion == 'e' ? "trioScientific(" : "trioSignificant(");
          else
            valueOpen = std::string(c.conversion == 'f' ? "std::fixed(" : c.conversion == 'e' ? "std::scientific(" : "std::significant(");
          valueClose = ", " + decimals + ")";
          break;
        }
        case 'p':
          valueOpen = "std::address(", valueClose = ")";
          break;
        default: return false;
      }
      // (the flags of a signed conversion alone, `+` before ` `: any other ignores them)
      if ((c.flag('+') || c.flag(' ')) && strchr("difeg", c.conversion))
        valueOpen = (c.flag('+') ? "std::withSign(" : "std::withSpace(") + valueOpen, valueClose += ")";
      // (a `*` width's argument as the width: negative, it aligns left, as printf's does)
      std::string width = c.starWidth ? widthText : c.width > 0 ? std::to_string(c.width) : std::string();
      if (!width.empty())
      {
        if (c.flag('-'))
          valueOpen = "std::alignLeft(" + valueOpen, valueClose += ", " + width + ")";
        else if (zeros && strchr("diufegxXo", c.conversion))
          valueOpen = "std::zeroPadded(" + valueOpen, valueClose += ", " + width + ")";
        else
          valueOpen = "std::alignRight(" + valueOpen, valueClose += ", " + width + ")";
      }
      open = valueOpen, close = valueClose;
      return true;
    }
    // The printf rewrite in a macro's expansion (a local macro's text, written at its use), where
    // there are no expressions: the calls of ssprintf and of the game's format functions found by
    // name, each value written with its type (`int32_t(x)` for %d, p itself for %s).
    std::string rewritePrintfText(const std::string& t, int depth = 0)
    {
      if (depth > 8 || (t.find("ssprintf") == std::string::npos && t.find("Logging::") == std::string::npos && t.find("printf") == std::string::npos &&
                                t.find("addDebugProperty") == std::string::npos && t.find("makeProperty") == std::string::npos &&
                                t.find("AbortException::make") == std::string::npos && t.find("TagWriter") == std::string::npos))
        return t;
      // a literal's end from its opening quote (raw ones too)
      auto literalEnd = [&](size_t q) -> size_t
      {
        if (t[q] == 'R' && q + 1 < t.size() && t[q + 1] == '"')
        {
          size_t open = t.find('(', q + 2);
          if (open == std::string::npos)
            return std::string::npos;
          std::string delimiter = t.substr(q + 2, open - q - 2);
          size_t close = t.find(")" + delimiter + "\"", open);
          return close == std::string::npos ? close : close + delimiter.size() + 2;
        }
        size_t e = q + 1;
        while (e < t.size() && t[e] != t[q])
          e += t[e] == '\\' ? 2 : 1;
        return e < t.size() ? e + 1 : std::string::npos;
      };
      std::string out;
      for (size_t i = 0; i < t.size();)
      {
        char c = t[i];
        // (a comment as written: its words are no calls, and a quote in it opens no literal, which took the code after it
        // for a literal and a literal after it for code, a `printf(` in its text rewritten)
        if (size_t end = commentEnd(t, i); end != std::string::npos)
        {
          out.append(t, i, end - i);
          i = end;
          continue;
        }
        if (c == '"' || (c == '\'' && !isDigitSeparator(t, i)) || (c == 'R' && i + 1 < t.size() && t[i + 1] == '"' && !(i > 0 && isIdentChar(t[i - 1]))))
        {
          size_t e = literalEnd(i);
          if (e == std::string::npos)
            return t;
          out += t.substr(i, e - i);
          i = e;
          continue;
        }
        if (!(isalpha((unsigned char)c) || c == '_') || (i > 0 && isIdentChar(t[i - 1])))
        {
          out += c;
          ++i;
          continue;
        }
        size_t j = i;
        while (j < t.size() && isIdentChar(t[j]))
          ++j;
        std::string word = t.substr(i, j - i);
        size_t open = j;
        while (open < t.size() && t[open] == ' ')
          ++open;
        auto preceded = [&](const std::string& qualifier)
        { return out.size() >= qualifier.size() && out.compare(out.size() - qualifier.size(), qualifier.size(), qualifier) == 0; };
        size_t formatIndex = SIZE_MAX;
        bool member = out.size() >= 1 && (out.back() == '.' || (out.size() >= 2 && out.compare(out.size() - 2, 2, "->") == 0));
        // (printf and fprintf print through the C runtime, not trio; zstd's DISPLAY macro's
        // `fprintf(stderr, ...)`)
        bool printLike = (word == "printf" || word == "fprintf") && !member && !preceded("::");
        if (in.c && !printLike)
          formatIndex = SIZE_MAX;
        else if (printLike)
          formatIndex = word == "fprintf" ? 1 : 0;
        else if (word == "ssprintf" && !member)
          formatIndex = 0;
        else if ((word == "log" || word == "logVerbose" || word == "logAndAbortOrThrow") && preceded("Logging::"))
          formatIndex = 3;
        else if (word == "addDebugProperty" && member)
          formatIndex = 1;
        else if (word == "makeProperty" && preceded("PropertyItem::"))
          formatIndex = 1;
        else if (word == "make" && preceded("AbortException::"))
          formatIndex = 0;
        else if (word == "_" && preceded("TagWriter "))
          formatIndex = 2; // (SAVING_TAG's `Serialiser::TagWriter _(output, "tag", format, ...)`)
        if (formatIndex == SIZE_MAX || open >= t.size() || t[open] != '(')
        {
          out += word;
          i = j;
          continue;
        }
        // the arguments, at depth 0 of the call
        std::vector<std::pair<size_t, size_t>> args;
        size_t k = open + 1, start = k;
        int nest = 0;
        for (; k < t.size(); ++k)
        {
          char d = t[k];
          if (size_t end = commentEnd(t, k); end != std::string::npos)
            k = end - 1; // (a comment: no commas, no literals)
          else if (d == '"' || (d == '\'' && !isDigitSeparator(t, k)) ||
                   (d == 'R' && k + 1 < t.size() && t[k + 1] == '"' && !(k > 0 && isIdentChar(t[k - 1]))))
          {
            size_t e = literalEnd(k);
            if (e == std::string::npos)
              return t;
            k = e - 1;
          }
          else if (d == '(' || d == '[' || d == '{')
            ++nest;
          else if (d == ')' || d == ']' || d == '}')
          {
            if (nest-- == 0)
              break;
          }
          else if (d == ',' && nest == 0)
          {
            args.push_back({start, k});
            start = k + 1;
          }
        }
        if (k >= t.size())
          return t;
        if (k > start || !args.empty())
          args.push_back({start, k});
        auto trimmed = [&](std::pair<size_t, size_t> a)
        {
          size_t b = a.first, e = a.second;
          while (b < e && isspace((unsigned char)t[b]))
            ++b;
          while (e > b && isspace((unsigned char)t[e - 1]))
            --e;
          return std::pair<size_t, size_t>{b, e};
        };
        // the call's arguments, each rewritten inside first
        std::vector<std::string> texts;
        for (auto a : args)
        {
          auto [b, e] = trimmed(a);
          texts.push_back(rewritePrintfText(t.substr(b, e - b), depth + 1));
        }
        std::string callee = word == "ssprintf" ? "std::toString" : printLike ? "std::print" : word;
        std::string rewritten;
        bool done = false;
        // (print returns no count: only a statement's printf, after `;`, `{`, `}` or `)` and before `;`)
        if (printLike)
        {
          size_t before = out.find_last_not_of(" \t\r\n"), after = t.find_first_not_of(" \t", k + 1);
          bool statement = (before == std::string::npos || strchr(";{}):", out[before])) && after != std::string::npos && t[after] == ';';
          if (!statement)
          {
            counts.add("printf calls in macro expansions left as they are (no statement)");
            formatIndex = SIZE_MAX;
          }
        }
        if (formatIndex < texts.size())
        {
          // the format: literals only (raw ones of one delimiter)
          const std::string& f = texts[formatIndex];
          std::string raw, rawDelimiter;
          int rawLiterals = 0;
          bool literals = !f.empty();
          for (size_t q = 0; q < f.size() && literals;)
          {
            if (isspace((unsigned char)f[q]))
            {
              ++q;
              continue;
            }
            if (f[q] == 'R' && q + 1 < f.size() && f[q + 1] == '"')
            {
              size_t o = f.find('(', q + 2);
              std::string delimiter = o == std::string::npos ? std::string() : f.substr(q + 2, o - q - 2);
              size_t close = o == std::string::npos ? o : f.find(")" + delimiter + "\"", o);
              if (close == std::string::npos || (rawLiterals == 0 && !raw.empty()) || (rawLiterals > 0 && delimiter != rawDelimiter))
              {
                literals = false;
                break;
              }
              rawDelimiter = delimiter;
              raw += f.substr(o + 1, close - o - 1);
              q = close + delimiter.size() + 2;
              ++rawLiterals;
              continue;
            }
            if (f[q] != '"' || rawLiterals > 0)
            {
              literals = false;
              break;
            }
            size_t e = q + 1;
            while (e < f.size() && f[e] != '"')
              e += f[e] == '\\' ? 2 : 1;
            raw += f.substr(q + 1, e - q - 1);
            q = e + 1;
          }
          std::vector<std::string> segments;
          std::vector<PrintfConversion> conversions;
          std::string unsupported;
          size_t following = texts.size() - formatIndex - 1;
          size_t starsHere = 0;
          auto literal = [&](const std::string& x)
          { return rawLiterals > 0 ? "R\"" + rawDelimiter + "(" + x + ")" + rawDelimiter + "\"" : "\"" + x + "\""; };
          if (literals && splitPrintfFormat(raw, rawLiterals > 0, segments, conversions, unsupported) &&
              conversions.size() + (starsHere = size_t(std::count_if(conversions.begin(), conversions.end(), [](const PrintfConversion& c) { return c.starWidth; })) +
                                    size_t(std::count_if(conversions.begin(), conversions.end(), [](const PrintfConversion& c) { return c.starPrecision; }))) == following &&
              !(word != "ssprintf" && !printLike && conversions.empty() && following == 0 && raw.find('%') == std::string::npos))
          {
            std::vector<std::string> pieces;
            bool ok = true;
            for (size_t n = 0, a = formatIndex + 1; n < conversions.size() && ok; ++n)
            {
              std::string o, cl;
              uint32_t noDot = UINT32_MAX;
              std::string widthText = conversions[n].starWidth ? texts[a++] : std::string();
              std::string precisionText = conversions[n].starPrecision ? texts[a++] : std::string();
              const std::string& value = texts[a++];
              PrintfConversion conversion = conversions[n];
              conversion.precisionText = precisionText;
              // (C text, a literal or a pointer, is a piece itself)
              ok = printfPiece(conversion, nullptr, 0, !printLike && scopedLibraries && scopedLibraries->count("trio"), o, cl, noDot, widthText);
              if (ok)
              {
                if (!segments[n].empty())
                  pieces.push_back(literal(segments[n]));
                pieces.push_back(o + value + cl);
              }
            }
            if (ok)
            {
              if (!segments.back().empty() || pieces.empty())
                pieces.push_back(literal(segments.back()));
              for (size_t a = 0; a < formatIndex; ++a)
                rewritten += texts[a] + ", ";
              for (size_t n = 0; n < pieces.size(); ++n)
                rewritten += (n ? ", " : "") + pieces[n];
              done = true;
              counts.add("printf calls in macro expansions written with pieces");
            }
          }
          else if (!literals && word != "ssprintf" && !printLike)
          {
            // (a run-time format, as rewritePrintfCall writes it)
            for (size_t a = 0; a < formatIndex; ++a)
              rewritten += texts[a] + ", ";
            if (following == 0)
              rewritten += f;
            else
            {
              rewritten += "ssprintf(" + f;
              for (size_t a = formatIndex + 1; a < texts.size(); ++a)
                rewritten += ", " + texts[a];
              rewritten += ")";
            }
            done = true;
            counts.add("format function calls of a run-time format in macro expansions written ssprintf(format, ...)");
          }
        }
        if (!done)
        {
          callee = word;
          rewritten.clear();
          for (size_t a = 0; a < texts.size(); ++a)
            rewritten += (a ? ", " : "") + texts[a];
          if (printLike)
            counts.add("printf calls in macro expansions left as they are");
          else if (word != "ssprintf")
            counts.add("format function calls in macro expansions left as they are");
        }
        out += callee + t.substr(j, open - j) + "(" + rewritten + ")";
        i = k + 1;
      }
      return out;
    }
    std::vector<Edit> backEdits; // inserts that go after every other edit at their offset
    std::map<uint32_t, std::vector<size_t>> widenedFormats; // a format's token: the edits widenFormatArguments made for it
    std::set<CallExpr*> printfRewritten;
    // The game's own format functions (`..., const char* format, ...)` formatting through
    // CommonUtil's vssprintf): each takes a Text instead (convertFormatFunction), its calls the
    // pieces. Recognized alike in every file: C-variadic, the last named parameter `format`, a name of
    // these.
    static bool isFormatFunctionName(std::string_view name)
    {
      static const std::set<std::string_view> names = {"log", "logVerbose", "logAndAbortOrThrow", "addDebugProperty", "makeProperty",
                                                       "make", "printf", "TagWriter"};
      return names.count(name) > 0;
    }
    // (Not a function of C's linkage, `extern "C" int printf(const char* format, ...);`, whose caller or definition may be C's:
    // until 2026-12-29 its declaration took a std::Text, which kpp passes to no C function.)
    bool isFormatFunction(Decl* d) const
    {
      if (!d || d->kind != NodeKind::FunctionDecl || !(d->flags & DF_Variadic) || (d->flags & DF_ExternC))
        return false;
      auto* f = static_cast<FunctionDecl*>(d);
      if (f->name.empty() || f->name.last().symbol == UINT32_MAX || f->params.empty() || !isFormatFunctionName(symbols.name(f->name.last().symbol)))
        return false;
      Decl* last = f->params[f->params.size() - 1];
      return last->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(last)->name != UINT32_MAX &&
             symbols.name(static_cast<ParamDecl*>(last)->name) == "format" && formatsThroughVssprintf(f);
    }
    // Whether a format function's definition, where the conversion has one, gives its format to vssprintf, as each of the
    // game's does (convertFormatFunction's `vssprintf(format, args)`). Another code's function of such a name and shape is no
    // format function of the game's but a C-variadic one as written: Unreal Navmesh's rcContext::log, `(const rcLogCategory
    // category, const char* format, ...)` formatting through FCStringAnsi::GetVarArgs (until 2026-12-02 a Text, its body a
    // todo: "'ap' is not declared").
    bool formatsThroughVssprintf(FunctionDecl* f) const
    {
      Decl* definition = f->body ? f : global.definitionOf(f);
      auto* d = definition && definition->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(definition) : nullptr;
      if (!d || !d->body || !d->file || !d->file->tokens)
        return true; // (no definition here: as its name and parameters say)
      const std::vector<Token>& tokens = *d->file->tokens;
      auto spelled = [&](uint32_t k) { return d->file->text.substr(tokens[k].offset, tokens[k].length); };
      for (uint32_t k = d->body->token; k + 2 < d->endToken && k + 2 < tokens.size(); ++k)
        if (tokens[k].getKind() == TokenKind::Identifier && spelled(k) == "vssprintf" && tokens[k + 1].is(P::LParen) &&
            tokens[k + 2].getKind() == TokenKind::Identifier && spelled(k + 2) == "format")
          return true;
      return false;
    }
    // A format function's declaration or definition (isFormatFunction): `const char* format, ...` is
    // `Text text`, and its body's `va_list args; va_start(args, format); X = vssprintf(format, args);
    // va_end(args);` is `X = toString(text);`, where it was (TagWriter's after its early return: the
    // text is written only where the C++ wrote it). Another use of the format or its va_list is an
    // error, not a silent fallback.
    void convertFormatFunction(FunctionDecl* f)
    {
      uint32_t open = f->token;
      while (open < toks.size() && !toks[open].is(P::LParen))
        ++open;
      uint32_t ellipsis = UINT32_MAX, lastComma = UINT32_MAX, beforeFormat = open;
      for (uint32_t k = open, depth = 0; k < toks.size(); ++k)
      {
        if (toks[k].is(P::LParen))
          ++depth;
        else if (toks[k].is(P::RParen) && --depth == 0)
          break;
        else if (depth == 1 && toks[k].is(P::Comma))
        {
          if (lastComma != UINT32_MAX)
            beforeFormat = lastComma;
          lastComma = k;
        }
        else if (depth == 1 && toks[k].is(P::Ellipsis))
        {
          ellipsis = k;
          break;
        }
      }
      if (ellipsis == UINT32_MAX || lastComma == UINT32_MAX)
      {
        todo(toks[f->token].offset, "a format function whose `format, ...` the converter cannot find");
        return;
      }
      replace(toks[beforeFormat + 1].offset, endOffset(ellipsis) - toks[beforeFormat + 1].offset, "std::Text text");
      counts.add("format functions taking a Text");
      if (!f->body || f->endToken <= f->body->token || f->endToken > toks.size())
        return;
      uint32_t first = f->body->token, end = f->endToken;
      // the statements: va_list NAME; va_start(NAME, format); va_end(NAME);
      std::string list;
      auto removeStatement = [&](uint32_t from, uint32_t semicolon)
      {
        uint32_t start = toks[from].offset, stop = endOffset(semicolon);
        size_t lineStart = text.rfind('\n', start == 0 ? 0 : start - 1);
        lineStart = lineStart == std::string_view::npos ? 0 : lineStart + 1;
        if (text.substr(lineStart, start - lineStart).find_first_not_of(" \t") == std::string_view::npos)
        {
          size_t lineEnd = text.find('\n', stop);
          if (lineEnd != std::string_view::npos && text.substr(stop, lineEnd - stop).find_first_not_of(" \t\r") == std::string_view::npos)
            start = uint32_t(lineStart), stop = uint32_t(lineEnd + 1);
        }
        remove(start, stop - start);
      };
      bool replaced = false;
      std::set<uint32_t> handled;
      for (uint32_t k = first; k + 1 < end; ++k)
      {
        std::string_view word = spelling(k);
        if (word == "va_list" && k + 2 < end && toks[k + 2].is(P::Semi))
        {
          list = std::string(spelling(k + 1));
          removeStatement(k, k + 2);
          for (uint32_t h = k; h <= k + 2; ++h)
            handled.insert(h);
        }
        else if ((word == "va_start" || word == "va_end") && toks[k + 1].is(P::LParen))
        {
          uint32_t semicolon = k + 1;
          while (semicolon < end && !toks[semicolon].is(P::Semi))
            ++semicolon;
          removeStatement(k, semicolon);
          for (uint32_t h = k; h <= semicolon; ++h)
            handled.insert(h);
        }
        else if (word == "vssprintf" && k + 5 < end && toks[k + 1].is(P::LParen) && spelling(k + 2) == "format" && toks[k + 3].is(P::Comma) &&
                 spelling(k + 4) == list && toks[k + 5].is(P::RParen))
        {
          replace(toks[k].offset, endOffset(k + 5) - toks[k].offset,
                  "std::toString(text)");
          replaced = true;
          for (uint32_t h = k; h <= k + 5; ++h)
            handled.insert(h);
        }
      }
      for (uint32_t k = first; k < end; ++k)
        if (!handled.count(k) && toks[k].getKind() == TokenKind::Identifier && (spelling(k) == "format" || (!list.empty() && spelling(k) == list)))
        {
          todo(toks[k].offset, "a format function's body that uses its format otherwise than through vssprintf");
          return;
        }
      if (!replaced)
        todo(toks[f->token].offset, "a format function's body without its vssprintf");
    }
    // design.md "struct and class" (option 3, kovarex 2026-11-01): a struct is a public value type. A
    // struct of the C++ with a private or protected member, a base that is not public, a virtual
    // function or a polymorphic base is a class: `class`, then `public:` first so that its members
    // keep the C++'s access, and `public` before each base written without an access (a class's bases
    // start private). Its friends stay.
    // (a function virtual by a macro too, virtualByMacro: Bullet's ICollide, whose functions DBVT_VIRTUAL makes virtual)
    bool declaresVirtualFunction(const ClassDecl* c) const
    {
      for (Decl* m : c->members)
        if (m && m->kind == NodeKind::FunctionDecl &&
            ((m->flags & (DF_Virtual | DF_Override | DF_Final | DF_Pure)) || virtualByMacro(m)))
          return true;
      return false;
    }
    // (a base that no input declares is one by its name: GoogleTest's Test, polymorphicClasses)
    bool polymorphicLibraryClass(const Type* base) const
    {
      return base && base->kind == NodeKind::NamedType && !static_cast<const NamedType*>(base)->resolved && polymorphicClasses &&
             polymorphicClasses->count(nameText(static_cast<const NamedType*>(base)->name, symbols));
    }
    bool polymorphicClass(const ClassDecl* c, int depth)
    {
      if (!c || depth > 16)
        return false;
      if (declaresVirtualFunction(c))
        return true;
      for (const ClassDecl::Base& b : c->bases)
        if (polymorphicLibraryClass(b.type))
          return true;
        else if (b.type && b.type->kind == NodeKind::NamedType)
          if (Decl* d = static_cast<NamedType*>(b.type)->resolved)
          {
            Decl* def = global.definitionOf(d);
            if (def && def->kind == NodeKind::ClassDecl && polymorphicClass(static_cast<ClassDecl*>(def), depth + 1))
              return true;
          }
      return false;
    }
    // A struct that stays one: its `private:` and `protected:` labels, which only friend declarations follow (a friend is
    // no member, and no access applies to it), go, as kpp refuses any in a struct ("a struct's members are all public").
    // Unreal's FDataDrivenPlatformInfo, `private: friend struct FDataDrivenPlatformInfoRegistry;`.
    void dropStructAccessLabels(ClassDecl* c)
    {
      uint32_t k = c->token;
      while (k < toks.size() && k < c->endToken && !toks[k].is(P::LBrace))
        ++k;
      int depth = 0;
      for (; k < toks.size() && k < c->endToken; ++k)
      {
        if (toks[k].is(P::LBrace))
          ++depth;
        else if (toks[k].is(P::RBrace) && --depth == 0)
          break;
        else if (depth == 1 && (toks[k].is(Kw::private_) || toks[k].is(Kw::protected_)) && k + 1 < toks.size() && toks[k + 1].is(P::Colon))
        {
          removeWholeLine(toks[k].offset, endOffset(k + 1));
          counts.add("access labels of structs followed by friends only removed");
        }
      }
    }

    // The use of one of the file's function-like macros that starts at offset at, if one does.
    const LocalMacroUse* macroUseAt(uint32_t at) const
    {
      auto use = std::lower_bound(localMacroUses.begin(), localMacroUses.end(), at,
                                  [](const LocalMacroUse& u, uint32_t offset) { return u.begin < offset; });
      return use != localMacroUses.end() && use->begin == at ? &*use : nullptr;
    }

    // Whether the use of the file's function-like macro at offset at, among a class's members, writes a `private:` or
    // `protected:` label: its text does, or that of a macro it names (ThorVG's `_TVG_DECLARE_PRIVATE_BASE(Saver);`, whose
    // text calls _TVG_DECLARE_PRIVATE, `protected: A(const A&) = delete; ...`). The parse keeps the use whole, so the
    // members after the label are not known to be protected.
    bool macroUseWritesAccessLabel(uint32_t at) const
    {
      const LocalMacroUse* use = macroUseAt(at);
      if (!use)
        return false;
      std::set<std::string> seen;
      std::function<bool(const std::string&)> writes = [&](const std::string& body)
      {
        for (size_t k = 0; k < body.size();)
        {
          if (!isIdentChar(body[k]))
          {
            ++k;
            continue;
          }
          size_t e = k;
          while (e < body.size() && isIdentChar(body[e]))
            ++e;
          std::string word = body.substr(k, e - k);
          size_t next = body.find_first_not_of(" \t\r\n\\", e);
          if ((word == "private" || word == "protected") && next != std::string::npos && body[next] == ':' &&
              body.compare(next, 2, "::") != 0)
            return true;
          if (auto named = localMacros.find(word); named != localMacros.end() && seen.insert(word).second)
            for (const LocalMacro& m : named->second)
              if (writes(m.body))
                return true;
          k = e;
        }
        return false;
      };
      seen.insert(use->macro->name);
      return writes(use->macro->body);
    }

    void structAsClass(ClassDecl* c)
    {
      if (in.c || c->keyword != Kw::struct_ || !c->isDefinition || c->isClosure || (c->flags & DF_Friend))
        return;
      bool privateMember = false, privateBase = false, polymorphicBase = false;
      for (Decl* m : c->members)
        privateMember = privateMember ||
                        (m && !(m->flags & DF_Friend) && (m->access == Access::Private || m->access == Access::Protected)) ||
                        (m && m->kind == NodeKind::MacroDecl && macroUseWritesAccessLabel(toks[m->token].offset));
      for (const ClassDecl::Base& b : c->bases)
      {
        privateBase = privateBase || b.access == Access::Private || b.access == Access::Protected;
        polymorphicBase = polymorphicBase || polymorphicLibraryClass(b.type);
        if (b.type && b.type->kind == NodeKind::NamedType)
          if (Decl* d = static_cast<NamedType*>(b.type)->resolved)
            if (Decl* def = global.definitionOf(d); def && def->kind == NodeKind::ClassDecl)
              polymorphicBase = polymorphicBase || polymorphicClass(static_cast<ClassDecl*>(def), 1);
      }
      bool isVirtual = declaresVirtualFunction(c);
      if (!privateMember && !privateBase && !isVirtual && !polymorphicBase)
      {
        dropStructAccessLabels(c);
        return;
      }
      // The keyword, after any `template<...>`.
      uint32_t k = c->token;
      while (k < toks.size() && !toks[k].is(Kw::struct_) && !toks[k].is(P::LBrace))
        ++k;
      if (k >= toks.size() || !toks[k].is(Kw::struct_))
        return;
      // The bases written without an access, and the body's `{`.
      uint32_t brace = k;
      bool inBases = false;
      for (int depth = 0; ++brace < toks.size();)
      {
        const Token& t = toks[brace];
        if (t.is(P::LParen) || t.is(P::LBracket) || t.is(P::Less))
          ++depth;
        else if (t.is(P::RParen) || t.is(P::RBracket) || t.is(P::Greater))
          --depth;
        else if (t.is(P::Shr))
          depth -= 2;
        else if (depth <= 0 && t.is(P::LBrace))
          break;
        else if (depth <= 0 && (t.is(P::Colon) || (inBases && t.is(P::Comma))))
        {
          inBases = true;
          uint32_t first = brace + 1;
          while (first < toks.size() && toks[first].is(Kw::virtual_))
            ++first;
          if (first < toks.size() && !toks[first].is(Kw::public_) && !toks[first].is(Kw::private_) && !toks[first].is(Kw::protected_))
          {
            // (before the namespace that the token pass qualified the base's name with: until 2026-12-22 Unreal's
            // `struct FMyTask final : ITaskContext` under a using-directive was `: UE::MovieScene::public ITaskContext`; and
            // before what is written for the base's name or a part of it, which until then dropped it, silently: `struct
            // Const : std::conditional_t<..., Value<T>, T>` was a class whose base is private)
            uint32_t last = first;
            for (int inner = 0; last + 1 < toks.size(); ++last)
            {
              const Token& next = toks[last + 1];
              if (next.is(P::LParen) || next.is(P::LBracket) || next.is(P::Less))
                ++inner;
              else if (next.is(P::RParen) || next.is(P::RBracket) || next.is(P::Greater))
                --inner;
              else if (next.is(P::Shr))
                inner -= 2;
              else if (inner <= 0 && (next.is(P::LBrace) || next.is(P::Comma)))
                break;
            }
            insertFirst(toks[first].offset, endOffset(last) - toks[first].offset, "public ");
            counts.add("struct bases written public (structs written as classes)");
          }
        }
      }
      if (brace >= toks.size())
        return;
      // What was inserted before the keyword goes into its rewrite, which would drop it (each insertion left empty, not
      // erased: widenedFormats holds edits by their index): writePrivate's `private ` of a struct of an anonymous
      // namespace, until 2026-12-12 lost, so that the class was global (Blender's libmv frame_accessor.cc's
      // LibmvFrameAccessor, whose base a private using-declaration names).
      std::string inserted;
      for (Edit& e : edits)
        if (e.offset == toks[k].offset && e.length == 0 && !e.before && !e.firstOf)
        {
          inserted += e.text;
          e.text.clear();
        }
      replace(toks[k].offset, toks[k].length, inserted + "class");
      if (!(brace + 2 < toks.size() && toks[brace + 1].is(Kw::public_) && toks[brace + 2].is(P::Colon)))
      {
        size_t lineStart = text.rfind('\n', toks[k].offset);
        lineStart = lineStart == std::string_view::npos ? 0 : lineStart + 1;
        size_t indentEnd = text.find_first_not_of(" \t", lineStart);
        std::string indent(text.substr(lineStart, indentEnd - lineStart));
        insert(endOffset(brace), "\n" + indent + "public:");
      }
      counts.add(std::string("structs written as classes (design.md \"struct and class\"): ") +
                 (isVirtual ? "a virtual function" : privateMember ? "a private or protected member" : privateBase ? "a base that is not public" : "a polymorphic base"));
    }

    // How std::to_string writes a value of a type, by the overload C++ calls for it: 'i' an integer's
    // digits, as kpp's toString writes them; 'f' a floating value; '?' a bool, a plain char, an
    // enumeration (each promoted to int, where kpp's toString writes true, the character, the
    // enumerator's name) or a type the declarations do not resolve.
    char toStringKind(Type* type, int depth = 0)
    {
      while (type && (type->kind == NodeKind::ConstType || type->kind == NodeKind::LRefType || type->kind == NodeKind::RRefType))
        type = type->kind == NodeKind::ConstType ? static_cast<ConstType*>(type)->inner
             : type->kind == NodeKind::LRefType  ? static_cast<LRefType*>(type)->referenced
                                                 : static_cast<RRefType*>(type)->referenced;
      if (!type || depth > 8)
        return '?';
      if (type->kind == NodeKind::BuiltinType)
      {
        auto* builtin = static_cast<BuiltinType*>(type);
        if (builtin->keyword == Kw::float_ || builtin->keyword == Kw::double_)
          return 'f';
        if (builtin->keyword == Kw::char_ && !builtin->isSigned && !builtin->isUnsigned)
          return '?';
        return builtin->keyword == Kw::int_ || builtin->keyword == Kw::char_ || builtin->keyword == Kw::short_ || builtin->keyword == Kw::long_ ||
                   builtin->keyword == Kw::signed_ || builtin->keyword == Kw::unsigned_
                 ? 'i'
                 : '?';
      }
      if (type->kind != NodeKind::NamedType)
        return '?';
      Decl* d = static_cast<NamedType*>(type)->resolved;
      if (d && d->kind == NodeKind::UsingAliasDecl)
        return toStringKind(static_cast<UsingAliasDecl*>(d)->type, depth + 1);
      if (d && d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
        return toStringKind(static_cast<VariableDecl*>(d)->type, depth + 1);
      return '?';
    }
    // std::to_string(x) by x's type (toStringKind): an integer's is toString(x) (the std:: rename); a
    // floating value's is C's %f, six decimals (`0.100000`), where kpp's toString is the shortest
    // text (docs/stdlib/text.md), so toString(fixed(x, 6)), the fixed inside the call's own
    // parentheses; the rest's is toStringAsStd(x), which picks among those by the type the compiler knows, a function that
    // the conversion writes into the program (to-string-as-std.kpp) where no file of overrides/added/ has it (the game's
    // CommonUtil/ToStringAsStd.kpp). A call without `std::` is the library's too where a
    // using-declaration, a using-directive or another namespace brings the name: where the rename has written
    // `std::toString` for it. (Until 2026-12-24 only `std::to_string` was read: Blender's Mantaflow says `using
    // std::to_string;`, and its scripts got a time step of 0.104166664 where C++ gives them 0.104167.)
    void stdToString(CallExpr* call)
    {
      if (in.c || call->args.size() != 1 || call->callee->kind != NodeKind::NameExpr)
        return;
      const QualifiedName& name = static_cast<NameExpr*>(call->callee)->name;
      if (name.empty() || name.last().symbol == UINT32_MAX || symbols.name(name.last().symbol) != "to_string")
        return;
      uint32_t first = firstTokenOf(call->callee);
      auto rename = std::find_if(edits.begin(), edits.end(),
                                 [&](const Edit& e) { return e.offset == toks[first].offset && e.length && e.text == "std::toString"; });
      if (rename == edits.end() && !(name.parts.size() == 2 && name.parts[0].symbol != UINT32_MAX && symbols.name(name.parts[0].symbol) == "std"))
        return;
      char kind = toStringKind(plainTypeOf(call->args[0]));
      if (kind == 'i')
      {
        counts.add("std::to_string of an integer written toString(x)");
        return;
      }
      uint32_t open = first;
      while (open < toks.size() && !toks[open].is(P::LParen))
        ++open;
      std::vector<std::pair<uint32_t, uint32_t>> ranges = open < toks.size() ? argumentRanges(open + 1) : std::vector<std::pair<uint32_t, uint32_t>>();
      if (ranges.size() != 1 || !toks[ranges[0].second].is(P::RParen))
      {
        todo(toks[first].offset, "std::to_string whose argument the converter does not find");
        return;
      }
      if (kind == 'f')
      {
        replace(toks[open].offset, toks[open].length, "(std::fixed(");
        replace(toks[ranges[0].second].offset, toks[ranges[0].second].length, ", 6))");
        counts.add("std::to_string of a floating value written toString(fixed(x, 6))");
        return;
      }
      if (rename == edits.end())
      {
        todo(toks[first].offset, "std::to_string without the std:: rename's edit");
        return;
      }
      rename->text = "toStringAsStd"; // (the program's name for the library's)
      callsToStringAsStd = true;
      counts.add("std::to_string of a bool, char, enumeration or unknown type written toStringAsStd(x)");
    }
    // C: whether the name at token i is a macro where it is used, the file's own object-like one, a header's the
    // conversion writes out or a function-like one: a call of it is the macro's, not of the C library's function of
    // that name.
    bool cMacroNameAt(uint32_t i)
    {
      if (i >= toks.size() || toks[i].getKind() != TokenKind::Identifier)
        return false;
      std::string name(spelling(i));
      uint32_t offset = toks[i].offset;
      if (cOwnObjectAt(name, offset))
        return true;
      if (auto macro = objectMacros.find(name); macro != objectMacros.end() && macroHoldsAt(macro->first, offset))
        return true;
      return localMacroAt(name, offset) != nullptr;
    }
    // A path's native() given to a parameter of a narrow string (std::string_view, std::string) is its string(): C++'s
    // path off Windows is narrow, its native() the string string() gives, where kpp's path is wide on every target, its
    // native() a WString (docs/stdlib-conformance.md). OpenTTD's `FS2OTTD(dir_entry.path().filename().native())`, its
    // FS2OTTD taking a std::string_view off Windows (14 calls); on Windows FS2OTTD takes a std::wstring_view, and the
    // call stays. A member the program declares is no path's (`handle.native()`), nor one given to any other parameter.
    void pathNativeAsString(CallExpr* call)
    {
      if (in.c || call->callee->kind != NodeKind::NameExpr)
        return;
      Decl* f = static_cast<NameExpr*>(call->callee)->resolved;
      if (!f || f->kind != NodeKind::FunctionDecl)
        return;
      auto* function = static_cast<FunctionDecl*>(f);
      auto narrowString = [&](const Type* t)
      {
        while (t && (t->kind == NodeKind::ConstType || t->kind == NodeKind::LRefType))
          t = t->kind == NodeKind::ConstType ? static_cast<const ConstType*>(t)->inner : static_cast<const LRefType*>(t)->referenced;
        if (!t || t->kind != NodeKind::NamedType)
          return false;
        const QualifiedName& n = static_cast<const NamedType*>(t)->name;
        return n.parts.size() == 2 && !n.parts[0].hasTemplateArgs && !n.parts[1].hasTemplateArgs && n.parts[0].symbol != UINT32_MAX &&
               n.parts[1].symbol != UINT32_MAX && symbols.name(n.parts[0].symbol) == "std" &&
               (symbols.name(n.parts[1].symbol) == "string_view" || symbols.name(n.parts[1].symbol) == "string");
      };
      for (size_t i = 0; i < call->args.size() && i < function->params.size(); ++i)
      {
        Expr* a = call->args[i];
        if (!a || a->kind != NodeKind::CallExpr || !static_cast<CallExpr*>(a)->args.empty() || !static_cast<CallExpr*>(a)->callee ||
            static_cast<CallExpr*>(a)->callee->kind != NodeKind::MemberExpr)
          continue;
        auto* m = static_cast<MemberExpr*>(static_cast<CallExpr*>(a)->callee);
        const QualifiedName& member = m->member;
        if ((m->resolved && !(m->resolved->file && m->resolved->file->isLibrary)) || member.parts.size() != 1 || member.parts[0].hasTemplateArgs ||
            member.parts[0].special != 0 || member.parts[0].symbol == UINT32_MAX || symbols.name(member.parts[0].symbol) != "native")
          continue;
        if (function->params[i]->kind != NodeKind::ParamDecl || !narrowString(static_cast<ParamDecl*>(function->params[i])->type))
          continue;
        uint32_t name = m->token + 1; // (a member's token is its `.` or `->`)
        if (name >= toks.size() || spelling(name) != "native")
          continue;
        replace(toks[name].offset, toks[name].length, "string");
        counts.add("a path's native() given to a narrow string parameter written string() (kpp's path is wide on every target)");
      }
    }
    // A std::list's or std::forward_list's remove_if is the library's removeIf (std::List's, std::ForwardList's), where
    // the declarations say the object is one (`this->items.remove_if(...)` of a `std::list<IniItem> items`, through a
    // pointer, an alias or a class deriving from one): OpenTTD's ini_load.cpp, until 2026-12-02 "std::List<IniItem> has no
    // member 'remove_if'". A remove_if of a class of the program, or of an object whose type the converter cannot tell,
    // stays.
    void stdListRemoveIf(CallExpr* call)
    {
      if (in.c || call->callee->kind != NodeKind::MemberExpr)
        return;
      auto* m = static_cast<MemberExpr*>(call->callee);
      const QualifiedName& member = m->member;
      if (member.parts.size() != 1 || member.parts[0].hasTemplateArgs || member.parts[0].special != 0 || member.parts[0].symbol == UINT32_MAX ||
          symbols.name(member.parts[0].symbol) != "remove_if")
        return;
      SeenType object = typeOfExpr(m->base, 0);
      Type* type = object.iterator || object.first ? nullptr : object.type;
      if (m->op == P::Arrow)
      {
        while (type && type->kind == NodeKind::ConstType)
          type = static_cast<ConstType*>(type)->inner;
        type = type && type->kind == NodeKind::PointerType ? static_cast<PointerType*>(type)->pointee : nullptr;
      }
      NamedType* named = stdTemplateOf(type, 0);
      if (!named || (stdTemplateName(named) != "list" && stdTemplateName(named) != "forward_list"))
        return;
      uint32_t name = m->token + 1; // (a member's token is its `.` or `->`)
      if (name >= toks.size() || spelling(name) != "remove_if")
        return;
      replace(toks[name].offset, toks[name].length, "removeIf");
      counts.add("a std::list's remove_if written removeIf");
    }
    // std::bind(f, args...) is a lambda, since kpp's library has no std::bind: `[bound0 = f, bound1 = a, ...](auto&& arg1,
    // ..., auto&&...) mutable -> decltype(auto) { return std::invoke(bound0, bound1, ..., std::forward<decltype(arg1)>(arg1),
    // ...); }`. As bind does, the callable and the bound arguments are copied where the bind is and given to it as lvalues,
    // a call's arguments go where std::placeholders::_1, _2, ... stand, and the call's other arguments are not used
    // (OpenTTD's gfxinit.cpp: `QueueOnMainThread(std::bind(&RealChangeBlitter, replacement_blitter.name))`, until
    // 2026-12-04 "'std::bind' is not declared"). A bind whose arguments hold another bind, a std::ref or std::cref (which bind
    // gives as references) or a placeholder inside an expression stays as written, an error.
    void stdBind(CallExpr* call)
    {
      if (in.c || call->args.empty() || call->callee->kind != NodeKind::NameExpr)
        return;
      const QualifiedName& name = static_cast<NameExpr*>(call->callee)->name;
      if (name.parts.size() != 2 || name.parts[0].symbol == UINT32_MAX || name.parts[1].symbol == UINT32_MAX || name.parts[1].hasTemplateArgs ||
          symbols.name(name.parts[0].symbol) != "std" || symbols.name(name.parts[1].symbol) != "bind")
        return;
      // A placeholder's number (`std::placeholders::_2`, `placeholders::_2`, `_2`), or 0.
      auto placeholder = [&](Expr* e) -> int {
        if (!e || e->kind != NodeKind::NameExpr)
          return 0;
        const QualifiedName& n = static_cast<NameExpr*>(e)->name;
        if (n.parts.empty() || n.last().symbol == UINT32_MAX || n.last().hasTemplateArgs)
          return 0;
        for (size_t i = 0; i + 1 < n.parts.size(); ++i)
          if (n.parts[i].symbol == UINT32_MAX || (symbols.name(n.parts[i].symbol) != "std" && symbols.name(n.parts[i].symbol) != "placeholders"))
            return 0;
        std::string_view s = symbols.name(n.last().symbol);
        if (s.size() < 2 || s[0] != '_' || s[1] < '1' || s[1] > '9' || s.find_first_not_of("0123456789", 1) != std::string_view::npos)
          return 0;
        return std::stoi(std::string(s.substr(1)));
      };
      // Whether an expression holds what bind treats otherwise than as a value: another bind, std::ref, std::cref, a
      // placeholder.
      auto special = [&](Expr* e) {
        bool found = false;
        uint32_t first = firstTokenOf(e);
        for (uint32_t k = first; k < toks.size() && !found; ++k)
        {
          if (toks[k].is(P::Comma) || toks[k].is(P::RParen) || toks[k].is(P::RBracket) || toks[k].is(P::RBrace))
            break; // (a top-level argument's end; an inner list's commas are skipped below)
          if (toks[k].is(P::LParen) || toks[k].is(P::LBracket) || toks[k].is(P::LBrace))
          {
            int depth = 0;
            for (; k < toks.size(); ++k)
            {
              if (toks[k].is(P::LParen) || toks[k].is(P::LBracket) || toks[k].is(P::LBrace))
                ++depth;
              else if ((toks[k].is(P::RParen) || toks[k].is(P::RBracket) || toks[k].is(P::RBrace)) && --depth == 0)
                break;
              else if (toks[k].getKind() == TokenKind::Identifier)
              {
                std::string_view s = spelling(k);
                found = found || s == "bind" || s == "ref" || s == "cref" || s == "placeholders" ||
                        (s.size() >= 2 && s[0] == '_' && s[1] >= '1' && s[1] <= '9' && s.find_first_not_of("0123456789", 1) == std::string_view::npos);
              }
            }
            continue;
          }
          if (toks[k].getKind() == TokenKind::Identifier)
          {
            std::string_view s = spelling(k);
            found = s == "bind" || s == "ref" || s == "cref" || s == "placeholders" ||
                    (s.size() >= 2 && s[0] == '_' && s[1] >= '1' && s[1] <= '9' && s.find_first_not_of("0123456789", 1) == std::string_view::npos);
          }
        }
        return found;
      };
      uint32_t first = firstTokenOf(call->callee);
      uint32_t open = first;
      while (open < toks.size() && !toks[open].is(P::LParen))
        ++open;
      uint32_t close = open;
      for (int depth = 0; close < toks.size(); ++close)
        if (toks[close].is(P::LParen) || toks[close].is(P::LBracket) || toks[close].is(P::LBrace))
          ++depth;
        else if ((toks[close].is(P::RParen) || toks[close].is(P::RBracket) || toks[close].is(P::RBrace)) && --depth == 0)
          break;
      if (close >= toks.size() || !toks[close].is(P::RParen))
        return;
      // Each argument's first token, and the comma before it (none before the callable).
      std::vector<int> number(call->args.size(), 0);
      int highest = 0;
      for (size_t i = 0; i < call->args.size(); ++i)
      {
        uint32_t at = firstTokenOf(call->args[i]);
        if (at <= open || at >= close || (i > 0 && !toks[at - 1].is(P::Comma)) || (i == 0 && at != open + 1))
          return;
        number[i] = placeholder(call->args[i]);
        if (i == 0 ? number[i] != 0 || special(call->args[i]) : number[i] == 0 && special(call->args[i]))
        {
          counts.add("std::bind left as written: another bind, std::ref or std::cref, or a placeholder in an expression");
          return;
        }
        highest = std::max(highest, number[i]);
      }
      replace(toks[first].offset, toks[open].offset + toks[open].length - toks[first].offset, "[bound0 = ");
      std::string invoked = "bound0";
      for (size_t i = 1; i < call->args.size(); ++i)
      {
        uint32_t at = firstTokenOf(call->args[i]);
        if (number[i])
        {
          // (the placeholder and the comma before it: a call's argument, no capture)
          uint32_t end = at;
          while (end < close && !toks[end].is(P::Comma))
            ++end;
          remove(toks[at - 1].offset, toks[end].offset - toks[at - 1].offset);
          invoked += ", std::forward<decltype(arg" + std::to_string(number[i]) + ")>(arg" + std::to_string(number[i]) + ")";
          continue;
        }
        // (an expansion's values each a capture of its own, `std::bind(std::forward<T>(t), std::forward<Args>(args)...)` of
        // audaspace's ThreadPool: `...bound1 = std::forward<Args>(args)`; until 2026-12-22 `bound1 = ...(args)...`, no kpp)
        bool expansion = call->args[i]->kind == NodeKind::UnaryExpr && static_cast<UnaryExpr*>(call->args[i])->op == uint32_t(P::Ellipsis);
        if (expansion)
        {
          uint32_t end = argumentRanges(at).front().second;
          while (end > at && !toks[end].is(P::Ellipsis)) // (its `...`, the last token of the argument)
            --end;
          remove(endOffset(end - 1), endOffset(end) - endOffset(end - 1));
        }
        replace(toks[at - 1].offset, toks[at].offset - toks[at - 1].offset, std::string(expansion ? ", ...bound" : ", bound") + std::to_string(i) + " = "); // (and the space after the comma)
        invoked += ", bound" + std::to_string(i) + (expansion ? "..." : "");
      }
      // (a placeholder's parameter is named where the bind uses it, `auto&&` alone where only a later one is: a call's
      // argument the callable is not given)
      std::string parameters;
      for (int n = 1; n <= highest; ++n)
        parameters += std::find(number.begin(), number.end(), n) != number.end() ? "auto&& arg" + std::to_string(n) + ", " : "auto&&, ";
      replace(toks[close].offset, toks[close].length, "](" + parameters + "auto&&...) mutable -> decltype(auto) { return std::invoke(" + invoked + "); }");
      counts.add("std::bind written as a lambda");
    }
    // The `*` widths and precisions of printf calls that are expressions (`"%*s", depth * 2, ""`), [begin, end) offsets:
    // a piece takes them after its value, so its closing text has a mark, `\x01INDEX\x01`, that applyPrintfStars writes
    // the argument's converted text for.
    std::vector<std::pair<uint32_t, uint32_t>> printfStars;
    // The marks' texts, now that the rewrites inside those arguments are known (run() calls it): the innermost first, as
    // a printf call inside another's `*` argument is part of that argument's text.
    void applyPrintfStars()
    {
      std::vector<size_t> order(printfStars.size());
      for (size_t k = 0; k < order.size(); ++k)
        order[k] = k;
      std::stable_sort(order.begin(), order.end(),
                       [&](size_t a, size_t b) { return printfStars[a].second - printfStars[a].first < printfStars[b].second - printfStars[b].first; });
      for (size_t index : order)
      {
        std::string mark = "\x01" + std::to_string(index) + "\x01", written;
        bool applied = false;
        for (Edit& e : edits)
          for (size_t at = e.text.find(mark); at != std::string::npos; at = e.text.find(mark, at + written.size()))
          {
            if (!applied)
              written = applyEdits(edits, printfStars[index].first, printfStars[index].second, true), applied = true;
            e.text.replace(at, mark.size(), written);
          }
      }
    }
    bool rewritePrintfCall(CallExpr* call)
    {
      if (call->args.empty())
        return false;
      // the callee: ssprintf, a printf statement, a Log macro or SAVING_TAG, or a format function
      Decl* resolved = call->callee->kind == NodeKind::NameExpr     ? static_cast<NameExpr*>(call->callee)->resolved
                     : call->callee->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(call->callee)->resolved
                                                                  : nullptr;
      std::string_view name;
      if (call->callee->kind == NodeKind::NameExpr && static_cast<NameExpr*>(call->callee)->name.parts.size() == 1 &&
          static_cast<NameExpr*>(call->callee)->name.parts[0].symbol != UINT32_MAX)
        name = symbols.name(static_cast<NameExpr*>(call->callee)->name.parts[0].symbol);
      static const std::map<std::string_view, size_t> formatMacros = {
        {"LOG_INFO", 0},    {"LOG_NOTICE", 0}, {"LOG_WARNING", 0}, {"LOG_ERROR", 0}, {"LOG_DATA", 0},     {"LOG_GRAPHICS", 0}, {"LOG_FUTURE", 0},
        {"LOG_VERBOSE", 0}, {"LOG_AND_ABORT", 0}, {"LOG_AND_ABORT_NEVER_THROW", 0}, {"LOG", 1}, {"SAVING_TAG", 2}};
      std::string to;
      size_t formatIndex = 0;
      // (formatted through CommonUtil's vssprintf: trio's floating text, where the program has trio, the game's
      // `--convert-library trio`; elsewhere, Unreal Engine's, printf's, the library's fixed and significant)
      bool trio = scopedLibraries && scopedLibraries->count("trio");
      // (C: printf and fprintf, the converted C libraries' too; their own variadic interfaces,
      // trio's, gzprintf, stb's writef, keep C's `...`, and a write into a buffer, snprintf and its
      // relatives, has no piece)
      if (in.c && name != "printf" && name != "fprintf")
        return false;
      // (C: a printf or fprintf that is a macro of the library where it is called, curl's `#define fprintf
      // curl_mfprintf` (curl_printf.h) or SDL3's `#define printf SDL_Log`, calls the macro's function, which reads the
      // format itself: the call stays as C has it, the macro written out. Rewritten, the pieces were that function's
      // arguments, the first its format: curl's cookie jar lines lost their line end, and a cookie's % was read as a
      // conversion.)
      if (in.c && call->callee->kind == NodeKind::NameExpr && cMacroNameAt(firstTokenOf(call->callee)))
        return false;
      if (name == "ssprintf")
        to = "std::toString";
      else if (name == "printf" && !resolved)
        to = "std::print", trio = false;
      else if (name == "fprintf" && !resolved)
        to = "std::print", trio = false, formatIndex = 1; // print(stream, pieces...), as C++23's std::print(FILE*, ...)
      else if (auto macro = !resolved && !name.empty() ? formatMacros.find(name) : formatMacros.end(); macro != formatMacros.end())
        formatIndex = macro->second;
      else if (isFormatFunction(resolved))
        formatIndex = static_cast<FunctionDecl*>(resolved)->params.size() - 1;
      else
        return false;
      if (formatIndex >= call->args.size())
        return false;
      // (a format function's call with a format of no conversion and nothing after it: as it is,
      // the overload of a string takes it)
      Expr* format = call->args[formatIndex];
      const std::string* formatMacro = format->kind == NodeKind::NameExpr && format->token < toks.size() &&
                                           toks[format->token].getKind() == TokenKind::Identifier
                                         ? objectMacroUseAt(std::string(spelling(format->token)), toks[format->token].offset) : nullptr;
      bool stringMacroFirst = formatMacro && isStringLiterals(*formatMacro);
      // A format function's (or macro's) format the pieces do not write: one chosen at run time
      // (TagWriter's `this->statistics ? "true" : "false"`), or literals the rewrite cannot read (a C
      // header's string macro among them, SDL_HINT_AUDIO_DRIVER's): its text as C++ wrote it,
      // ssprintf's (trio's) at run time, one piece; with nothing after it, the text itself.
      auto runtimeFormat = [&]() -> bool
      {
        if (!to.empty())
          return false;
        // (a std::string there is no format: `LOG_AND_ABORT(ssprintf(...))` took the overload of a
        // string in C++, as it does here)
        if (isStdStringExpr(format))
          return false;
        uint32_t formatFirst = cFirstToken(format);
        std::vector<std::pair<uint32_t, uint32_t>> all = argumentRanges(formatFirst);
        if (all.size() != call->args.size() - formatIndex)
          return false;
        uint32_t paren = all.back().second;
        if (paren >= toks.size() || !toks[paren].is(P::RParen))
          return false;
        bool alone = all.size() == 1;
        if (alone && format->kind == NodeKind::LiteralExpr)
          return false;
        if (alone)
        {
          // (the format alone is C text, a piece itself: design.md 14, kpp 0.2.1513)
          printfRewritten.insert(call);
          counts.add("format function calls of a run-time format alone written as they are (C text is a piece)");
          return true;
        }
        // (before the format, not at it: a rewrite of the format itself, ssprintf's of a run-time
        // format inside, replaces it and would cancel an insertion there)
        if (formatFirst == 0)
          return false;
        uint32_t after = endOffset(formatFirst - 1);
        Edit* ending = nullptr; // (a rewrite of the token before, a Log macro's name and `(`: the opening goes into its text)
        for (Edit& e : edits)
          if (e.length > 0 && e.offset < after && e.offset + e.length == after)
            ending = &e;
        if (ending)
          ending->text += "ssprintf(";
        else if (after < toks[formatFirst].offset)
          replace(after, toks[formatFirst].offset - after, " ssprintf(");
        else
          insert(after, "ssprintf(");
        uint32_t at = endOffset(paren - 1);
        Edit* parenRewrite = nullptr;
        for (Edit& e : edits)
          if (e.offset == toks[paren].offset && e.length > 0)
            parenRewrite = &e;
        if (parenRewrite && at == toks[paren].offset)
          parenRewrite->text = ")" + parenRewrite->text;
        else
          backEdits.push_back({at, 0, ")"});
        printfRewritten.insert(call);
        counts.add("format function calls of a run-time format written ssprintf(format, ...)");
        return true;
      };
      if (!stringMacroFirst && (format->kind != NodeKind::LiteralExpr || static_cast<LiteralExpr*>(format)->literalKind != TokenKind::String))
        return runtimeFormat();
      // the raw text of the format's literals (and of string macros among them, whose text may be
      // another on another platform: formatOfMacros)
      std::string raw, rawDelimiter;
      int rawLiterals = 0;
      bool formatOfMacros = false;
      uint32_t last = format->token;
      for (; last < toks.size(); ++last)
      {
        std::string piece;
        const std::string* blanked = nullptr; // (a C header's string macro the parse read as its text: SDL_HINT_AUDIO_DRIVER)
        std::string blankedText;
        if (preprocessed && toks[last].getKind() == TokenKind::Identifier)
          for (const Preprocessed::Blank& b : preprocessed->blanked)
            if (b.offset == toks[last].offset && b.length >= toks[last].length)
            {
              size_t x = b.replacement.find_first_not_of(" \t"), y = b.replacement.find_last_not_of(" \t");
              if (x != std::string::npos && isStringLiterals(b.replacement.substr(x, y - x + 1)))
                blankedText = b.replacement.substr(x, y - x + 1), blanked = &blankedText;
            }
        if (toks[last].getKind() == TokenKind::String)
          piece = std::string(spelling(last));
        else if (blanked)
          piece = *blanked, formatOfMacros = true;
        else if (const std::string* macro =
                   toks[last].getKind() == TokenKind::Identifier ? objectMacroUseAt(std::string(spelling(last)), toks[last].offset)
                                                                 : nullptr;
                 macro && isStringLiterals(*macro))
          piece = *macro, formatOfMacros = true;
        else
          break;
        for (size_t q = 0; q < piece.size();)
        {
          if (piece[q] == ' ' || piece[q] == '\t' || piece[q] == '\n' || piece[q] == '\r')
          {
            ++q;
            continue;
          }
          if (piece[q] == 'R' && q + 1 < piece.size() && piece[q + 1] == '"')
          {
            // a raw literal (`R"(...)"`, the tests' Lua): its pieces are raw literals of its delimiter
            size_t open = piece.find('(', q + 2);
            if (open == std::string::npos || (rawLiterals == 0 && !raw.empty()) || (rawLiterals > 0 && piece.substr(q + 2, open - q - 2) != rawDelimiter))
            {
              if (runtimeFormat())
                return true;
              counts.add("printf calls left as they are (raw and plain literals together)");
              return false;
            }
            rawDelimiter = piece.substr(q + 2, open - q - 2);
            size_t closeAt = piece.find(")" + rawDelimiter + "\"", open + 1);
            if (closeAt == std::string::npos)
              return false;
            raw += piece.substr(open + 1, closeAt - open - 1);
            q = closeAt + rawDelimiter.size() + 2;
            ++rawLiterals;
            continue;
          }
          if (piece[q] != '"' || rawLiterals > 0)
          {
            if (runtimeFormat())
              return true;
            counts.add(rawLiterals > 0 ? "printf calls left as they are (raw and plain literals together)" : "printf calls left as they are (a prefixed literal)");
            return false;
          }
          size_t e = q + 1;
          while (e < piece.size() && piece[e] != '"')
            e += piece[e] == '\\' ? 2 : 1;
          raw += piece.substr(q + 1, e - q - 1);
          q = e + 1;
        }
      }
      --last;
      std::vector<std::string> segments;
      std::vector<PrintfConversion> conversions;
      std::string unsupported;
      if (!splitPrintfFormat(raw, rawLiterals > 0, segments, conversions, unsupported))
      {
        if (runtimeFormat())
          return true;
        counts.add("printf calls left as they are (" + unsupported + ")");
        return false;
      }
      std::vector<std::pair<uint32_t, uint32_t>> ranges =
        last + 1 < toks.size() && toks[last + 1].is(P::Comma) ? argumentRanges(last + 2) : std::vector<std::pair<uint32_t, uint32_t>>();
      if (to.empty() && conversions.empty() && ranges.empty() && raw.find('%') == std::string::npos && call->args.size() == formatIndex + 1)
        return false;
      // (a `*` width or precision reads an argument before its value: the value's range, and that argument's text, which
      // the piece takes: a number as it is, another expression a mark that applyPrintfStars writes the converted text
      // for: a member named alone gets its `this.` too)
      size_t stars = 0;
      for (const PrintfConversion& c : conversions)
        stars += c.starWidth + c.starPrecision;
      std::vector<std::pair<uint32_t, uint32_t>> all = ranges;
      std::vector<size_t> valueArgument(conversions.size());
      std::vector<std::string> widthTexts(conversions.size());
      bool widthsKnown = all.size() == conversions.size() + stars;
      if (stars && widthsKnown)
      {
        ranges.clear();
        for (size_t k = 0, r = 0; k < conversions.size(); ++k)
        {
          for (std::string* star : {conversions[k].starWidth ? &widthTexts[k] : nullptr, conversions[k].starPrecision ? &conversions[k].precisionText : nullptr})
          {
            if (!star)
              continue;
            auto [b, e] = all[r++];
            if (e == b)
              widthsKnown = false;
            else if (e == b + 1 && toks[b].getKind() == TokenKind::Number)
              *star = std::string(spelling(b));
            else if (e == b + 2 && toks[b].is(P::Minus) && toks[b + 1].getKind() == TokenKind::Number)
              *star = "-" + std::string(spelling(b + 1));
            else
            {
              *star = "\x01" + std::to_string(printfStars.size()) + "\x01";
              printfStars.push_back({toks[b].offset, endOffset(e - 1)});
            }
          }
          valueArgument[k] = r;
          ranges.push_back(all[r++]);
        }
      }
      else
        for (size_t k = 0; k < conversions.size(); ++k)
          valueArgument[k] = k;
      if (all.size() != call->args.size() - 1 - formatIndex || !widthsKnown || conversions.size() != ranges.size())
      {
        if (runtimeFormat())
          return true;
        counts.add("printf calls left as they are (arguments not one per conversion, or a macro's)");
        return false;
      }
      if (to == "std::print")
      {
        // (a statement: print returns no count)
        uint32_t first = firstTokenOf(call->callee), close = ranges.empty() ? last + 1 : ranges.back().second;
        if (first == 0 || !(toks[first - 1].is(P::Semi) || toks[first - 1].is(P::LBrace) || toks[first - 1].is(P::RBrace) || toks[first - 1].is(P::RParen) ||
                            toks[first - 1].is(Kw::else_) || toks[first - 1].is(P::Colon)) ||
            !(close < toks.size() && toks[close].is(P::RParen) && close + 1 < toks.size() && toks[close + 1].is(P::Semi)))
          return false;
      }
      std::vector<std::string> opens(conversions.size()), closes(conversions.size());
      std::vector<uint32_t> cStrDots(conversions.size(), UINT32_MAX);
      for (size_t k = 0; k < conversions.size(); ++k)
      {
        bool longDecides = false;
        if (!printfPiece(conversions[k], call->args[valueArgument[k] + 1 + formatIndex], ranges[k].second, trio, opens[k], closes[k], cStrDots[k],
                         widthTexts[k], &longDecides))
        {
          if (runtimeFormat())
            return true;
          counts.add("printf calls left as they are (" + conversions[k].form() + ")");
          return false;
        }
        // A piece whose cast C's long chooses (`%lu` of a size_t: cast to Windows' 32-bit long, as it is
        // where long has 64 bits), in a format of literals, one text on every platform: marked
        // (--convert-marks), as a macro's use is, so the platforms' merge writes the statement for each.
        // A format with a macro's text may be another on another platform (PRIu64, `%llu` on Windows and
        // `%lu` on Linux, whose piece is the u64 as it is on both): unmarked, its pieces as the platform
        // writes them, which the merge takes when they are one text and refuses otherwise.
        if (longDecides && convertMarks && !formatOfMacros)
        {
          std::string id = in.path.filename().string() + ":@" + std::to_string(toks[ranges[k].first].offset) + ":l";
          opens[k] = "/*kpp:if " + id + "*/" + opens[k];
          closes[k] += "/*kpp:endif " + id + "*/";
          counts.add("printf pieces C's long casts on one platform marked for the platforms' merge");
        }
      }
      // widenFormatArguments' casts for this format go: the pieces say the width. Each is no edit at all, so that another
      // rewrite of the argument's token, which the cast's replacement of it took, stands: a macro written out at its uses
      // (`printf("%zu", SIZE_LIMIT)` was `usize(SIZE_LIMIT)`, the token as it was written, "'SIZE_LIMIT' is not declared"
      // until 2026-12-02).
      if (auto widened = widenedFormats.find(format->token); widened != widenedFormats.end())
        for (size_t index : widened->second)
        {
          Edit& e = edits[index];
          e.length = 0;
          e.text.clear();
        }
      auto literal = [&](const std::string& s) { return rawLiterals > 0 ? "R\"" + rawDelimiter + "(" + s + ")" + rawDelimiter + "\"" : "\"" + s + "\""; };
      // (the library's names, `::toString` where the program's own hides it: NoiseProgram's
      // toString(), Color's hex(), DebugTools' parameter toString)
      uint32_t callAt = toks[firstTokenOf(call->callee)].offset;
      auto qualified = [&](std::string text)
      {
        static const char* names[] = {"trioFixed", "trioSignificant", "trioScientific"};
        for (const char* name : names)
          for (size_t at = text.find(name); at != std::string::npos; at = text.find(name, at + 1))
          {
            size_t end = at + strlen(name);
            if ((at > 0 && (isIdentChar(text[at - 1]) || text[at - 1] == ':')) || end >= text.size() || text[end] != '(')
              continue;
            if (shadowedAt(name, callAt))
            {
              text.insert(at, "::");
              at += 2;
            }
          }
        return text;
      };
      if (!to.empty())
      {
        to = qualified(to + "(");
        to.pop_back();
      }
      for (std::string& open : opens)
        open = qualified(open);
      // the callee (also written `::printf`: InteractiveTestSelect has a printf of its own); a
      // format function's and a macro's stay
      if (!to.empty())
      {
        uint32_t calleeFirst = firstTokenOf(call->callee), calleeLast = calleeFirst;
        while (calleeLast + 1 < toks.size() && !toks[calleeLast + 1].is(P::LParen))
          ++calleeLast;
        replace(toks[calleeFirst].offset, endOffset(calleeLast) - toks[calleeFirst].offset, to);
      }
      // The format and the comma and spaces after it become its first segment and the first piece's
      // opening; each later comma the segment before its piece and that piece's opening. (Before
      // the argument, not at it: a rewrite of the argument itself, a macro written out or a
      // variant's access, replaces it and would cancel an insertion there.)
      uint32_t formatStart = toks[format->token].offset, formatEnd = endOffset(last);
      if (conversions.empty())
        replace(formatStart, formatEnd - formatStart, literal(segments[0]));
      else
        replace(formatStart, toks[ranges[0].first].offset - formatStart, (segments[0].empty() ? std::string() : literal(segments[0]) + ", ") + opens[0]);
      for (size_t k = 0; k < conversions.size(); ++k)
      {
        if (k > 0)
        {
          uint32_t comma = toks[ranges[k - 1].second].offset;
          replace(comma, toks[ranges[k].first].offset - comma,
                  closes[k - 1] + ", " + (segments[k].empty() ? std::string() : literal(segments[k]) + ", ") + opens[k]);
        }
        // (the last piece's closing after its argument; the others' are in the next comma's text)
        std::string after = closes[k] + (!segments[k + 1].empty() ? ", " + literal(segments[k + 1]) : std::string());
        if (k + 1 == conversions.size() && !after.empty())
        {
          // (before the call's `)`, which a macro's rewrite may replace: `LOG_ERROR(...)`'s is the
          // expansion's, which would cancel an insertion there; then into its text)
          uint32_t at = endOffset(ranges[k].second - 1), paren = toks[ranges[k].second].offset;
          Edit* parenRewrite = nullptr;
          for (Edit& e : edits)
            if (e.offset == paren && e.length > 0)
              parenRewrite = &e;
          if (parenRewrite && at == paren)
            parenRewrite->text = after + parenRewrite->text;
          else
            backEdits.push_back({at, 0, after});
        }
        if (cStrDots[k] != UINT32_MAX)
          remove(toks[cStrDots[k]].offset, endOffset(cStrDots[k] + 3) - toks[cStrDots[k]].offset);
      }
      printfRewritten.insert(call);
      counts.add(name == "ssprintf" ? "ssprintf calls written toString(pieces)"
                 : to == "std::print" ? "printf statements written print(pieces)"
                 : !resolved         ? "Log and SAVING_TAG macro calls written with pieces"
                                     : "calls of the game's format functions written with pieces");
      return true;
    }
    // Factorio's own format mismatches, made explicit as C++ prints them on x64: an argument the
    // declarations say is 64-bit, read by a 32-bit conversion (`%u` of a UnitNumber or a size_t
    // index, `#%ull`), is written uint32_t(...) (int32_t for %d and %i), the 32 bits printf reads
    // of it; arguments after the last ssprintf's format reads are dropped (C++ evaluates and ignores
    // them; the one the game has, a toUint32(), has no effect).
    void narrowFormatArguments(CallExpr* call)
    {
      // A C-variadic function's call whose last named parameter is the format (ssprintf, printf,
      // snprintf), as kpp checks them: no other call's literal is a format.
      Expr* callee = call->callee;
      Decl* d = callee->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(callee)->resolved
              : callee->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(callee)->resolved
                                                     : nullptr;
      // The C library's, which the C++ parse does not declare: by name, with the format's place.
      static const std::map<std::string_view, size_t> cFunctions = {{"printf", 0}, {"sprintf", 1}, {"snprintf", 2}, {"fprintf", 1}};
      // (a name's last part, if a plain name: an operator's has no symbol, as in Unreal's
      // `return !operator==(Lhs, Rhs);` naming a friend operator, which no lookup resolves)
      auto plainName = [&](const QualifiedName& name) -> std::string_view {
        return !name.parts.empty() && name.last().special == 0 && name.last().symbol != UINT32_MAX ? symbols.name(name.last().symbol) : std::string_view();
      };
      size_t formatIndex;
      std::string_view calleeName;
      if (d && d->kind == NodeKind::FunctionDecl && (d->flags & DF_Variadic) && !static_cast<FunctionDecl*>(d)->params.empty())
      {
        formatIndex = static_cast<FunctionDecl*>(d)->params.size() - 1;
        calleeName = plainName(static_cast<FunctionDecl*>(d)->name);
      }
      else if (auto c = !d && callee->kind == NodeKind::NameExpr && static_cast<NameExpr*>(callee)->name.parts.size() == 1
                          ? cFunctions.find(plainName(static_cast<NameExpr*>(callee)->name))
                          : cFunctions.end();
               c != cFunctions.end())
      {
        formatIndex = c->second;
        calleeName = c->first;
      }
      else
        return;
      for (size_t a = formatIndex; a < call->args.size() && a == formatIndex; ++a)
      {
        Expr* arg = call->args[a];
        if (!arg || arg->kind != NodeKind::LiteralExpr || static_cast<LiteralExpr*>(arg)->literalKind != TokenKind::String)
          continue;
        std::string format;
        uint32_t last = formatAt(arg->token, format);
        if (format.find('%') == std::string::npos && !(last + 1 < toks.size() && toks[last + 1].is(P::Comma)))
          return;
        std::vector<FormatConversion> conversions = formatConversions(format);
        std::vector<std::pair<uint32_t, uint32_t>> ranges =
          last + 1 < toks.size() && toks[last + 1].is(P::Comma) ? argumentRanges(last + 2) : std::vector<std::pair<uint32_t, uint32_t>>();
        size_t following = call->args.size() - a - 1;
        if (ranges.size() != following)
          return; // the tokens are not the call's arguments (a macro's): leave them
        for (size_t n = 0; n < conversions.size() && n < following; ++n)
          if (!conversions[n].wide && strchr("diuxXoc", conversions[n].conversion) && isWideInteger(call->args[a + 1 + n]))
          {
            castArgument(ranges[n].first, ranges[n].second, strchr("di", conversions[n].conversion) ? "int32_t" : "uint32_t");
            counts.add("64-bit printf arguments read as 32 bits written so");
          }
        if (following > 0 && format.find('%') == std::string::npos && callee->kind == NodeKind::NameExpr && calleeName == "ssprintf")
        {
          // A format that reads nothing: `ssprintf("text", x)` is the text (ssprintf without
          // arguments is deleted: CommonUtil's StringUtil.hpp).
          replace(toks[firstTokenOf(callee)].offset, toks[arg->token].offset - toks[firstTokenOf(callee)].offset, "std::String(");
          remove(toks[last + 1].offset, toks[ranges.back().second].offset - toks[last + 1].offset);
          counts.add("printf arguments the format does not read dropped");
        }
        // (Only ssprintf's: another variadic function may read its own format, stb_image_write's `stbiw__writef(s, "111 221
        // 2222 11", 0, 0, format, ...)`, or its last named parameter may be none, Blender's `GPU_link(mat,
        // "node_output_material_surface", in[0].link, &outlink_surface)`, and the arguments are its data. Until 2026-12-22
        // C++'s lost them, SILENTLY: the call was `GPU_link(mat, "node_output_material_surface")`, with those of BMesh's
        // operators, whose format has conversions of its own, 140 of Blender's calls.)
        else if (following > conversions.size() && calleeName == "ssprintf")
        {
          uint32_t from = conversions.empty() ? last + 1 : ranges[conversions.size() - 1].second;
          remove(toks[from].offset, toks[ranges.back().second].offset - toks[from].offset);
          counts.add("printf arguments the format does not read dropped");
        }
        return;
      }
    }

    // C: an object-like macro whose body names a function-like macro, used with `(` after it, is a use of
    // that macro, as the preprocessor rescans the name with the arguments after it (opus's SigProc_FIX.h
    // `#define silk_LIMIT_32 silk_LIMIT`, called `silk_LIMIT_32(r_Q10, -(31 << 10), 30 << 10)`): written out
    // alone, it left a call of silk_LIMIT, which kpp has no function of. Through an alias of an alias too.
    const LocalMacro* aliasedFunctionMacroAt(uint32_t i)
    {
      if (!in.c || localMacros.empty() || toks[i].getKind() != TokenKind::Identifier || i + 1 >= toks.size() || !toks[i + 1].is(P::LParen) ||
          (i > 0 && (toks[i - 1].is(P::Dot) || toks[i - 1].is(P::Arrow) || toks[i - 1].is(P::ColonColon))))
        return nullptr;
      std::string name(spelling(i));
      for (int hop = 0; hop < 8; ++hop) // (a cycle of names ends here)
      {
        const std::string* body = cOwnObjectAt(name, toks[i].offset);
        if (!body)
          if (auto macro = objectMacros.find(name); macro != objectMacros.end() && macroHoldsAt(macro->first, toks[i].offset))
            body = &macro->second;
        if (!body)
          return nullptr;
        std::string target = directiveWithoutComments(*body);
        size_t a = target.find_first_not_of(" \t\r\n"), b = target.find_last_not_of(" \t\r\n");
        if (a == std::string::npos)
          return nullptr;
        target = target.substr(a, b - a + 1);
        if (!(isalpha((unsigned char)target[0]) || target[0] == '_'))
          return nullptr;
        for (char c : target)
          if (!(isalnum((unsigned char)c) || c == '_'))
            return nullptr;
        if (const LocalMacro* lm = localMacroAt(target, toks[i].offset))
          return lm;
        name = target;
      }
      return nullptr;
    }

    // `a < b >> c`, C++'s `a < (b >> c)`: kpp reads `name<... >` after an identifier as a template-id
    // (design.md 22), so `x < source->width >> (mip + 1)` was `x<source->width>` compared with
    // `(mip + 1)`, a silent wrong answer (Atlas's mipmaps, stb_image's vertical flip; C++'s own parse
    // here made the same template-id). Where a `<` after a name, `)` or `]`, with space before it,
    // has a `>>` at its level before what ends a relational operator's right side (`;`, `,`, `)`, `?`,
    // `&&`, a `<` or `>` ...), that right side is written in parentheses: a template-id's inner `<` or `,` ends the
    // scan first (`Vector<Vector<i32>>`), and one whose argument shifts stays C++ in them. C has no template-ids:
    // its every such `<` is a comparison, written with space or not (opus's `for (i=1;i<len>>1;i++)`). One after a constant
    // parameter of a template is a comparison to kpp too (ParsedFile::constantComparisons), and the `>>` in its list may
    // close the lists around it: `std::conditional_t<Index < 0, A, std::conditional_t<Index == 0, B, C<Index - 1>>>`.
    void parenthesizeShiftsAfterLess()
    {
      const std::set<uint32_t> known(in.parsed->constantComparisons.begin(), in.parsed->constantComparisons.end());
      std::set<uint32_t> wrappedArguments; // (by their first token: one `<` before another wraps them once)
      for (uint32_t op = 1; op + 1 < toks.size(); ++op)
      {
        // (a `<` with space before it, as an operator is written: a template-id's is not, `V<V<i32>>`)
        if (!toks[op].is(P::Less) || (!in.c && toks[op].offset == toks[op - 1].offset + toks[op - 1].length) ||
            !(toks[op - 1].getKind() == TokenKind::Identifier || toks[op - 1].is(P::RParen) || toks[op - 1].is(P::RBracket)) || known.count(op))
          continue;
        // (nor after a class template's or an alias template's name, whose `<` C++ reads as its template arguments'
        // however it is spaced: Unreal's AnalyticsProviderCSV.h, `using TArchives = TMap < FString, TSharedPtr<FArchive>>;`,
        // whose second argument was written in parentheses, a parse error; not a value of the name, a local's or a member's)
        if (toks[op - 1].getKind() == TokenKind::Identifier && programNames && programNames->templateNames.count(std::string(spelling(op - 1))) &&
            !valueNamedAt(std::string(spelling(op - 1)), toks[op - 1].offset) && !(op >= 2 && (toks[op - 2].is(P::Dot) || toks[op - 2].is(P::Arrow))))
          continue;
        // (nor after a name of the standard library's, a template's before a `<`: ceres's `struct CompatibleJetOperands :
        // std::integral_constant` with its `<` on a line of its own, whose last `0>>` was written `(0>>`, a parse error)
        if (op >= 3 && toks[op - 1].getKind() == TokenKind::Identifier && toks[op - 2].is(P::ColonColon) && spelling(op - 3) == "std")
          continue;
        bool shift = false;
        uint32_t end = op + 1;
        for (int depth = 0; end < toks.size(); ++end)
        {
          const Token& k = toks[end];
          if (k.getKind() == TokenKind::End || k.getKind() == TokenKind::Directive)
            break;
          // (a `>>` the parse split into two `>`, closing the template-id it read)
          if (depth == 0 && k.is(P::Greater) && end + 1 < toks.size() && toks[end + 1].is(P::Greater) && toks[end + 1].offset == k.offset + 1)
          {
            shift = true;
            ++end;
            continue;
          }
          if (k.is(P::LParen) || k.is(P::LBracket) || k.is(P::LBrace))
            ++depth;
          else if (k.is(P::RParen) || k.is(P::RBracket) || k.is(P::RBrace))
          {
            if (depth-- == 0)
              break;
          }
          else if (depth == 0 && (k.is(P::Semi) || k.is(P::Comma) || k.is(P::Question) || k.is(P::Colon) || k.is(P::AndAnd) ||
                                  k.is(P::OrOr) || k.is(P::EqEq) || k.is(P::NotEq) || k.is(P::Less) || k.is(P::LessEq) ||
                                  k.is(P::Greater) || k.is(P::GreaterEq) || k.is(P::Amp) || k.is(P::Pipe) || k.is(P::Caret) ||
                                  k.is(P::Assign) || k.is(P::ShrAssign) || k.is(P::ColonColon) || k.is(P::LBrace)))
            break;
          else if (depth == 0 && k.is(P::Shr))
            shift = true;
        }
        // (a comparison that is one argument of a list: a later argument's `>>` would close `name<...`, read as a
        // template-id's arguments, Unreal's `checkf(Block < MaxBlocks, TEXT("..."), MaxBlocks * Size >> 20)`; each
        // such argument goes in parentheses, which no template-id's argument list closes)
        if (!shift && end < toks.size() && toks[end].is(P::Comma))
        {
          uint32_t item = end;
          bool itemShift = false;
          for (int depth = 0; end < toks.size(); ++end)
          {
            const Token& k = toks[end];
            if (k.getKind() == TokenKind::End || k.getKind() == TokenKind::Directive)
              break;
            bool split = k.is(P::Greater) && end + 1 < toks.size() && toks[end + 1].is(P::Greater) && toks[end + 1].offset == k.offset + 1;
            bool close = k.is(P::RParen) || k.is(P::RBracket) || k.is(P::RBrace);
            if (depth == 0 && (k.is(P::Comma) || close || k.is(P::Semi)))
            {
              if (itemShift && end > item + 1 && wrappedArguments.insert(item).second)
              {
                uint32_t after = toks[item].offset + toks[item].length;
                if (after < text.size() && text[after] == ' ')
                  replace(after, 1, " (");
                else
                  insert(after, "(");
                insert(toks[end - 1].offset + toks[end - 1].length, ")");
                counts.add("arguments with a >> after a < in their list written in parentheses");
              }
              if (!k.is(P::Comma))
                break;
              item = end;
              itemShift = false;
              continue;
            }
            if (k.is(P::LParen) || k.is(P::LBracket) || k.is(P::LBrace))
              ++depth;
            else if (close)
              --depth;
            else if (depth == 0 && (k.is(P::Shr) || split))
            {
              itemShift = true;
              end += split;
            }
          }
          continue;
        }
        if (!shift || end >= toks.size() || end <= op + 1)
          continue;
        // (at the `<`'s end and the right side's last token's end: no other edit starts there)
        uint32_t after = toks[op].offset + toks[op].length;
        if (after < text.size() && text[after] == ' ')
          replace(after, 1, " ("); // (`x < (w >> 1)`)
        else
          insert(after, toks[op].offset == toks[op - 1].offset + toks[op - 1].length ? "(" : " ("); // (C's `i<(len>>1)` as it was spaced)
        insert(toks[end - 1].offset + toks[end - 1].length, ")");
        counts.add("right sides of < with a >> written in parentheses");
      }
    }

    // The arguments of a template argument list with `&&` or `||` at their top level, which kpp reads as a comparison
    // (design.md 22) and C++, which knows the template, as its arguments (ParsedFile::TemplateList::logical): in parentheses,
    // as rtm's vector4f.h `rtm_impl::static_condition<(comp0 == mix4::a || comp0 == mix4::x) && (comp1 == mix4::b || ...)>::test()`
    // is, 17 "'test' is not declared" of kpp's check of Unreal until 2026-12-22.
    void parenthesizeLogicalTemplateArguments()
    {
      for (const auto& [open, end, isLogical] : in.parsed->templateLists)
      {
        if (!isLogical)
          continue;
        uint32_t close = open > 0 ? templateArgumentsEnd(open) : UINT32_MAX;
        bool logical = false;
        for (uint32_t k = open + 1, first = k, nested = 0, angle = 0; close != UINT32_MAX && k <= close; ++k)
        {
          const Token& t = toks[k];
          if (k == close || (nested == 0 && angle == 0 && t.is(P::Comma)))
          {
            if (logical)
            {
              insertBefore(toks[first].offset, "(");
              insert(endOffset(k - 1), ")");
              counts.add("template arguments with && or || written in parentheses");
            }
            first = k + 1;
            logical = false;
          }
          else if (t.is(P::LParen) || t.is(P::LBracket) || t.is(P::LBrace))
            ++nested;
          else if (t.is(P::RParen) || t.is(P::RBracket) || t.is(P::RBrace))
            --nested;
          else if (nested > 0)
            continue;
          else if (t.is(P::Less))
            ++angle;
          else if (t.is(P::Greater))
            --angle;
          else if (t.is(P::Shr))
            angle -= 2;
          else if (angle == 0 && (t.is(P::AndAnd) || t.is(P::OrOr)))
            logical = true;
        }
      }
    }

    // A variable template's value with an operator after it that kpp's parse takes for a comparison's
    // (`TVariantSize_V<Variant0> * EncodeIndices(Rest...)`, Unreal's TVariantMeta.h: `a < b > *c`, design.md 22;
    // C++ knows the name for a template's, kpp's parse reads no declarations): in parentheses, after which the
    // `>` ends the template-id. By the names the program declares variable templates by.
    void parenthesizeVariableTemplatesBeforeOperators()
    {
      if (!variableTemplateNames || variableTemplateNames->empty())
        return;
      for (uint32_t i = 0; i + 1 < toks.size(); ++i)
      {
        if (toks[i].getKind() != TokenKind::Identifier || !toks[i + 1].is(P::Less) || (i > 0 && (toks[i - 1].is(P::Dot) || toks[i - 1].is(P::Arrow))) ||
            !variableTemplateNames->count(std::string(spelling(i))))
          continue;
        uint32_t start = i;
        while (start >= 2 && toks[start - 1].is(P::ColonColon) && toks[start - 2].getKind() == TokenKind::Identifier)
          start -= 2;
        if (start >= 1 && toks[start - 1].is(P::ColonColon))
          --start;
        uint32_t close = templateIdEnd(start);
        if (close == UINT32_MAX || close + 1 >= toks.size() || templateIdEnd(i) != close)
          continue;
        // (not a fold's `(width<Ts> + ...)`, which kpp's parse reads as one)
        const Token& next = toks[close + 1];
        if ((next.is(P::Star) || next.is(P::Plus) || next.is(P::Minus) || next.is(P::Amp) || next.is(P::GreaterEq)) &&
            !(close + 2 < toks.size() && toks[close + 2].is(P::Ellipsis)))
        {
          // (before a rewrite of the name's start too, `std::numbers::pi_v<float>`'s std::Numbers, which dropped it alone)
          insertBefore(toks[start].offset, "(");
          insert(endOffset(close), ")");
          counts.add("variable templates' values before an operator written in parentheses");
        }
        i = close;
      }
    }

    // parenthesizeShiftsAfterLess on a macro's expansion, which is no token of the file (monocypher-ed25519.cpp's `#define
    // FOR(i, min, max) for (size_t i = min; i < max; i++)` used as `FOR (i, 0, message_size >> 7)`, so `i < message_size
    // >> 7`, which kpp reads two ways: "`a < b >> c` reads two ways", design.md 22). The same rule on its text: where a
    // `<` with space before it after a name, `)` or `]` has a `>>` at its level before what ends a relational operator's
    // right side, that side is written in parentheses, which C++ reads the same.
    std::string parenthesizeShiftsAfterLessText(std::string text)
    {
      auto skipLiteral = [&](size_t q) -> size_t
      {
        if (size_t raw = rawStringEnd(text, q); raw != std::string_view::npos)
          return raw;
        if (text[q] != '"' && (text[q] != '\'' || isDigitSeparator(text, q)))
          return q;
        size_t e = q + 1;
        while (e < text.size() && text[e] != text[q] && text[e] != '\n')
          e += text[e] == '\\' ? 2 : 1;
        return std::min(e + 1, text.size());
      };
      for (size_t p = 1; p < text.size(); ++p)
      {
        if (size_t skipped = skipLiteral(p); skipped != p)
        {
          p = skipped - 1;
          continue;
        }
        if (text[p] != '<' || text[p - 1] != ' ' || (p + 1 < text.size() && (text[p + 1] == '<' || text[p + 1] == '=')))
          continue;
        size_t before = text.find_last_not_of(" \t", p - 1);
        if (before == std::string::npos || !(isIdentChar(text[before]) || text[before] == ')' || text[before] == ']'))
          continue;
        bool shift = false;
        size_t end = p + 1;
        for (int depth = 0; end < text.size(); ++end)
        {
          if (size_t skipped = skipLiteral(end); skipped != end)
          {
            end = skipped - 1;
            continue;
          }
          char c = text[end];
          char next = end + 1 < text.size() ? text[end + 1] : 0;
          if (c == '(' || c == '[' || c == '{')
            ++depth;
          else if (c == ')' || c == ']' || c == '}')
          {
            if (depth-- == 0)
              break;
          }
          else if (depth > 0)
            continue;
          else if ((c == '-' && next == '>') || (c == ':' && next == ':'))
            ++end; // (`->`, `::`: no operator that ends the side)
          else if (c == '>' && next == '>' && !(end + 2 < text.size() && text[end + 2] == '='))
          {
            shift = true;
            ++end;
          }
          else if (c == ';' || c == ',' || c == '?' || c == ':' || c == '<' || c == '>' || c == '=' || c == '&' || c == '|' || c == '^' ||
                   (c == '!' && next == '=') || c == '\n')
            break;
        }
        if (!shift)
          continue;
        size_t from = text.find_first_not_of(" \t", p + 1);
        size_t to = text.find_last_not_of(" \t", end - 1) + 1;
        if (from == std::string::npos || from >= to)
          continue;
        text.insert(to, ")");
        text.insert(from, "(");
        counts.add("comparisons with a shift in a macro's expansion written in parentheses (`i < (n >> 7)`)");
        p = from;
      }
      return text;
    }

    // The `std` token of `std::views::reverse` (or `::std::views::reverse`) written right after the `|` token at pipe and
    // ending its right side (no call, no `::` after it), or UINT32_MAX: C++'s range adaptor closure object, which `|`
    // applies to the range on its left (reversePipes).
    uint32_t reverseAdaptorAt(uint32_t pipe) const
    {
      uint32_t k = pipe + 1;
      if (k < toks.size() && toks[k].is(P::ColonColon))
        ++k;
      if (k + 5 >= toks.size() || spelling(k) != "std" || !toks[k + 1].is(P::ColonColon) || spelling(k + 2) != "views" ||
          !toks[k + 3].is(P::ColonColon) || spelling(k + 4) != "reverse" || toks[k + 5].is(P::LParen) ||
          toks[k + 5].is(P::ColonColon) || toks[k + 5].is(P::Less))
        return UINT32_MAX;
      return k;
    }

    void convertTokens()
    {
      if (((fileScopeDirectives && !fileScopeDirectives->empty()) || (fileScopeUsings && !fileScopeUsings->empty())) && !toks.empty())
      {
        // (a header's using-directives and using-declarations at file scope, private to it: this file's own too, where its
        // translation units read the header before it)
        std::string declared;
        if (fileScopeDirectives)
          for (const std::string& key : *fileScopeDirectives)
            declared += "private using namespace " + key.substr(0, key.size() - 2) + ";\n";
        if (fileScopeUsings)
          for (const std::string& text : *fileScopeUsings)
          {
            // (not one of another namespace's `using std::NAME;`: the library's name, written so where the file uses it)
            size_t last = text.rfind("::");
            if (last == std::string::npos || !stdQualifierFinds(text.substr(0, last + 2), text.substr(0, text.find("::")), text.substr(last + 2), 0))
              declared += "private using " + text + ";\n";
          }
        uint32_t lineStart = toks[0].offset; // (the first token's line, its indentation after what is written)
        while (lineStart > 0 && text[lineStart - 1] != '\n')
          --lineStart;
        insertBefore(lineStart, declared);
        counts.add("a header's using-directives and using-declarations at file scope declared private in a file that reads it",
                   int((fileScopeDirectives ? fileScopeDirectives->size() : 0) + (fileScopeUsings ? fileScopeUsings->size() : 0)));
      }
      parenthesizeShiftsAfterLess();
      parenthesizeLogicalTemplateArguments();
      parenthesizeVariableTemplatesBeforeOperators();
      for (uint32_t i = 0; i + 2 < toks.size(); ++i)
      {
        const Token& t = toks[i];
        if (uint32_t close = assertInExpressionEnd(i); close != UINT32_MAX)
        {
          insert(t.offset, "([&] { ");
          insert(endOffset(close), "; }())");
          counts.add("asserts in expressions put in lambdas");
          continue;
        }
        if (!in.c && t.is(P::Amp) && i > 0)
        {
          // `(state & std::ios::failbit) == 0` and `!= 0`: a stream's flags (FormatFlags, IoState, OpenMode) are a `flags`
          // type, which has no comparison with an integer (design.md, Flags), so the test is the set's own:
          // `!(state).hasAny(std::Ios::failbit)` and `(state).hasAny(std::Ios::failbit)`. The parenthesis must hold the `&`
          // and be no call's. Another form of a flags test against an integer stays an error.
          uint32_t ios = toks[i + 1].getKind() == TokenKind::Identifier && spelling(i + 1) == "std" && toks[i + 2].is(P::ColonColon) ? i + 3 : i + 1;
          uint32_t close = ios + 3;
          if (close + 2 < toks.size() && (spelling(ios) == "ios" || spelling(ios) == "ios_base") && toks[ios + 1].is(P::ColonColon) &&
              toks[ios + 2].getKind() == TokenKind::Identifier && toks[close].is(P::RParen) &&
              (toks[close + 1].is(P::EqEq) || toks[close + 1].is(P::NotEq)) && spelling(close + 2) == "0" && (ios == i + 3 || stdFoundBare(ios)))
          {
            uint32_t open = i - 1;
            for (int depth = 0; open > 0; --open)
              if (toks[open].is(P::RParen))
                ++depth;
              else if (toks[open].is(P::LParen) && depth-- == 0)
                break;
            bool call = open > 0 && (toks[open - 1].getKind() == TokenKind::Identifier || toks[open - 1].is(P::RParen) ||
                                     toks[open - 1].is(P::RBracket) || toks[open - 1].is(P::Greater));
            if (toks[open].is(P::LParen) && open < i - 1 && !call)
            {
              if (toks[close + 1].is(P::EqEq))
                insert(toks[open].offset, "!");
              replace(endOffset(i - 1), endOffset(close + 2) - endOffset(i - 1), ").hasAny(std::Ios::" + std::string(spelling(ios + 2)) + ")");
              counts.add("tests of a stream's flags against 0 written as hasAny");
              i = close + 2;
              continue;
            }
          }
        }
        if (in.c && t.getKind() == TokenKind::Keyword && spelling(i) != keywordSpelling(Kw(t.id)))
        {
          // A C macro of one keyword (zutil.h's `local`, static): the keyword. One of storage words that
          // the parse read as its first (vorbis's STIN, `static __inline`): all of them.
          auto storage = cMacros ? cMacros->storage.find(std::string(spelling(i))) : decltype(cMacros->storage.end()){};
          if (cMacros && storage != cMacros->storage.end())
          {
            replace(t.offset, t.length, storage->second);
            counts.add("C macros of storage words written as them");
            continue;
          }
          replace(t.offset, t.length, std::string(keywordSpelling(Kw(t.id))));
          counts.add("C macros of one keyword written as it");
          continue;
        }
        if (in.c && preprocessed && t.getKind() == TokenKind::Identifier && spelling(i).size() >= 4 &&
            spelling(i).substr(spelling(i).size() - 4) == "NULL" && !memberAccessAt(i))
          if (auto macro = preprocessed->defined.find(std::string(spelling(i))); macro != preprocessed->defined.end() && macro->second == "0")
          {
            // C's null pointer by another name (zlib.h's `#define Z_NULL 0`): kpp imports the macro
            // as an int constant, which is no null pointer.
            replace(t.offset, t.length, "nullptr");
            counts.add("C null pointer macros written as nullptr");
            continue;
          }
        if (in.c && t.getKind() == TokenKind::Identifier && !memberAccessAt(i) && cLibraryNullPointer(std::string(spelling(i))))
          {
            // A library's name for C's null pointer as a cast of 0 to void* (vulkan_core.h's `#define VK_NULL_HANDLE
            // ((void*)0)`, which SDL3's Vulkan code gives its handles, pointers to structs: `rendererData->swapchain =
            // VK_NULL_HANDLE`): nullptr, which kpp converts to any pointer, where the expansion is a void* that does not
            // convert to the handle's type without a cast (cLibraryNullPointer; inside an expansion too, rescanPainted).
            replace(t.offset, t.length, "nullptr");
            counts.add("C null pointer macros written as nullptr");
            continue;
          }
        if (in.c && t.getKind() == TokenKind::Identifier && !memberAccessAt(i))
        {
          // Windows' TCHAR names, macros of its headers for the narrow or the wide function: the
          // narrow one, as the C libraries are built without UNICODE (minizip's iowin32.c).
          static const std::map<std::string_view, std::string_view> tcharNames = {
            {"CreateFile", "CreateFileA"}, {"DeleteFile", "DeleteFileA"}, {"MoveFile", "MoveFileA"}, {"GetFileAttributes", "GetFileAttributesA"},
            {"GetFileAttributesEx", "GetFileAttributesExA"}, {"FindFirstFile", "FindFirstFileA"}, {"FindNextFile", "FindNextFileA"},
            {"GetModuleFileName", "GetModuleFileNameA"}, {"GetModuleHandle", "GetModuleHandleA"}, {"LoadLibrary", "LoadLibraryA"},
            {"GetFullPathName", "GetFullPathNameA"}, {"CreateDirectory", "CreateDirectoryA"}, {"RemoveDirectory", "RemoveDirectoryA"},
            {"GetTempPath", "GetTempPathA"}, {"FormatMessage", "FormatMessageA"}, {"OutputDebugString", "OutputDebugStringA"},
            {"GetEnvironmentVariable", "GetEnvironmentVariableA"}, {"_tcslen", "strlen"}, {"_tcsncpy", "strncpy"}, {"_tcscpy", "strcpy"},
            {"_tcscat", "strcat"}, {"_tcschr", "strchr"}, {"_tcsrchr", "strrchr"}, {"_tcscmp", "strcmp"}, {"_tcsicmp", "_stricmp"},
            {"_sntprintf", "_snprintf"}, {"_stprintf", "sprintf"}, {"_tfopen", "fopen"}, {"_topen", "_open"}, {"_tstat", "_stat"}};
          if (auto narrow = tcharNames.find(spelling(i)); narrow != tcharNames.end())
          {
            replace(t.offset, t.length, std::string(narrow->second));
            counts.add("Windows' TCHAR names written as the narrow ones (C)");
            continue;
          }
        }
        // (A private name, private-names.txt's, is a type too: also in a class body, stb_truetype's
        // `struct stbrp_rect { stbrp_coord x,y; ... }`, and so is a struct each driver defines, cDriverTags, and an
        // enumerator of two headers is a value there, `VkShaderModule vertexShaderModules[NUM_SHADERS];`. Not a member's
        // own name spelled so, which its uses reach through `.` and `->`: OpenSSL's quic_sstream.c `struct ring_buf
        // ring_buf;`, whose struct is one of two the library defines, internal/ring_buf.h's and bss_dgram_pair.c's, was
        // `struct internal_ring_buf internal_ring_buf;` and `qss->ring_buf` named no member, until 2026-12-08:
        // cppinput/c_member_named_like_a_struct_two_files_define.)
        if (in.c && cStaticRenames && t.getKind() == TokenKind::Identifier && !memberAccessAt(i) &&
            (!inClassBody(t.offset) ||
             (!cMemberNameAt(i) && ((cPrivateNames && cPrivateNames->count(std::string(spelling(i)))) ||
                                    (cDriverTags && cDriverTags->count(std::string(spelling(i)))) ||
                                    (cDriverTagAliases && cDriverTagAliases->count(std::string(spelling(i)))) ||
                                    (cRenamedEnumerators && cRenamedEnumerators->count(std::string(spelling(i))))))))
          if (auto renamed = cStaticRenames->find(std::string(spelling(i))); renamed != cStaticRenames->end())
          {
            replace(t.offset, t.length, renamed->second);
            bool driver = cDriverTags && cDriverTags->count(renamed->first);
            bool enumerator = cRenamedEnumerators && cRenamedEnumerators->count(renamed->first);
            counts.add(driver       ? "C structs each driver defines named after its directory (C)"
                       : enumerator ? "C enumerators two headers declare named after their header's directory (C)"
                                    : "C statics another file declares too renamed with their file's name");
            continue;
          }
        // A name of a scoped library the program uses (--convert-library), qualified by the library:
        // `zstd::ZSTD_compress(...)`, `zstd::ZSTD_inBuffer in = {}` (design.md 16).
        // (a global one, C++'s `::stbi_write_png_compression_level` in MemoryBitmap.cpp, is the
        // library's too: `stb_image::stbi_write_png_compression_level`)
        bool globalQualifier = i > 0 && toks[i - 1].is(P::ColonColon) &&
                               (i < 2 || !(toks[i - 2].getKind() == TokenKind::Identifier || toks[i - 2].is(P::Greater)));
        if (scopedLibraryNames && !scopedLibraryNames->empty() && t.getKind() == TokenKind::Identifier &&
            !(i > 0 && (toks[i - 1].is(P::Dot) || afterMemberArrow(i) || (toks[i - 1].is(P::ColonColon) && !globalQualifier))))
          if (auto library = scopedLibraryNames->find(std::string(spelling(i)));
              library != scopedLibraryNames->end() && !shadowedAt(library->first, t.offset, true)) // (a local `compress`, BitmapUtil's)
          {
            // (`tap::TAP_kind(&name) = 5;`, a macro's object, the call in parentheses)
            if (const uint32_t close = callReadAsDeclaration(i); close != UINT32_MAX)
            {
              insertBefore(t.offset, "(");
              insert(endOffset(close), ")");
              counts.add("calls through a qualified or a template name that kpp's grammar reads as a declaration written in parentheses");
            }
            if (globalQualifier)
              replace(toks[i - 1].offset, t.offset + t.length - toks[i - 1].offset, library->second + "::" + library->first);
            else
              replace(t.offset, t.length, library->second + "::" + library->first);
            counts.add("names of a scoped library qualified");
            continue;
          }
        if (in.c && t.getKind() == TokenKind::Identifier && spelling(i) == "config" && !memberAccessAt(i) && !inClassBody(t.offset))
        {
          // kpp's build configuration is the namespace `config` (config::debug): zlib's
          // `typedef struct config_s {...} config;` and opus's locals named so are renamed. A member
          // keeps its name (it is reached through `.` or `->`).
          replace(t.offset, t.length, "config_");
          counts.add("C names `config` renamed (kpp's configuration namespace)");
          continue;
        }
        if (t.getKind() == TokenKind::Identifier && spelling(i) == "This")
        {
          // `This` is kpp's name of the class the code is in (design.md 23c): a C++ name spelled so (Unreal's locals
          // `FConsoleVariable<T>* This = (FConsoleVariable<T>*)this;`) is renamed, everywhere it is written.
          replace(t.offset, t.length, "This_");
          counts.add("C++ names `This` renamed (kpp's keyword)");
          continue;
        }
        if (!in.c && t.getKind() == TokenKind::Identifier && spelling(i) == "when")
        {
          // `when` is kpp's conditional compilation (design.md 19) and no word of C++'s (cppKeywordsAsNames): OpenEXR's
          // `void mathExcOn (int when)` is renamed, everywhere the name is written, as a C file's is.
          replace(t.offset, t.length, "when_");
          counts.add("C++ names `when` renamed (kpp's keyword)");
          continue;
        }
        if (t.getKind() == TokenKind::Identifier && kppNumberName(spelling(i)) &&
            !(i > 0 && (toks[i - 1].is(P::Dot) || toks[i - 1].is(P::Arrow) || toks[i - 1].is(P::ColonColon))))
          if (auto l = localNames.find(std::string(spelling(i))); l != localNames.end())
            if (std::any_of(l->second.begin(), l->second.end(), [&](auto range) { return range.first <= t.offset && t.offset < range.second; }))
            {
              // A local or parameter named as one of kpp's number types (Monocypher's `size_t i16 = 0;`), which are built in:
              // only a data member, member function or enumerator may take one's name (design.md 13). Renamed, where it is in
              // scope (to its function's end).
              replace(t.offset, t.length, std::string(spelling(i)) + "_");
              counts.add("locals and parameters named as a kpp number type renamed (`i16` is i16_)");
              continue;
            }
        if (in.c && t.getKind() == TokenKind::Identifier && lookupKeyword(spelling(i)) != UINT32_MAX)
        {
          // A C name that is a C++ keyword (trio's `class`, curl's `new`): kpp has the keyword.
          replace(t.offset, t.length, std::string(spelling(i)) + "_");
          counts.add("C names that are C++ keywords renamed");
          continue;
        }
        // (Not in C: its 64-bit arguments have their C types, and a scanf's are pointers, trio's
        // `trio_sscanf(buffer, "%lld", &value)`.)
        if (!in.c && t.getKind() == TokenKind::String && i > 0 && (toks[i - 1].is(P::LParen) || toks[i - 1].is(P::Comma)) &&
            !(i > 0 && toks[i - 1].getKind() == TokenKind::String))
          widenFormatArguments(i);
        if (t.getKind() == TokenKind::Identifier && !fixtureBodies.empty())
          if (const FixtureBody* body = fixtureBodyAt(i))
          {
            std::string name(spelling(i));
            bool qualified = i > 0 && (toks[i - 1].is(P::Dot) || toks[i - 1].is(P::Arrow) || toks[i - 1].is(P::ColonColon));
            // (A name before a name is a declaration's type.)
            if (!qualified && !toks[i + 1].is(P::ColonColon) && toks[i + 1].getKind() != TokenKind::Identifier && body->members.count(name) &&
                !isFixtureLocal(*body, name, i))
            {
              insert(t.offset, "this->");
              counts.add("this-> added in fixture test bodies");
            }
          }
        // C's parenthesized declarator name, lua.h's `LUA_API int (lua_gettop) (lua_State *L);`
        // (written so that a function-like macro of the same name does not expand): the name alone,
        // in a declaration outside any function body, a definition's too. `(f)(x)` in an expression is a call and stays,
        // also in a declaration's expression (inDeclarationExpression): Unreal's Async's trailing return type
        // `TFuture<decltype(Forward<CallableType>(Callable)())>` was `Forward<CallableType>Callable()` until 2026-12-07.
        // In C, a macro in capitals may stand before the name, which the parse reads as nothing, as it does one outside
        // parentheses (libpng's `png_uint_32 (PNGAPI png_get_uint_32)(png_const_bytep buf)`, its calling convention:
        // nothing on Linux, `__cdecl` on Windows, which means nothing on x64): it goes too.
        uint32_t macro = in.c && t.is(P::LParen) && i + 4 < toks.size() && toks[i + 1].getKind() == TokenKind::Identifier &&
                                 isAllCapsName(spelling(i + 1)) && toks[i + 2].getKind() == TokenKind::Identifier ? 1 : 0;
        // (a qualified name too, a member function's defined outside its class: `template<typename T> T (Limits<T>::max)()`)
        uint32_t close = i + 2 + macro;
        if (!in.c && t.is(P::LParen))
          while (close + 2 < toks.size() && (toks[close].is(P::ColonColon) || toks[close].is(P::Less)))
          {
            if (toks[close].is(P::Less))
            {
              uint32_t end = ::closingAngle(toks, close);
              if (end >= toks.size() - 1 || !toks[end + 1].is(P::ColonColon))
                break;
              close = end + 1;
            }
            if (toks[close + 1].getKind() != TokenKind::Identifier)
              break;
            close += 2;
          }
        // (an operator's: Eigen's EIGEN_MAKE_CWISE_BINARY_OP writes `(METHOD)(` with METHOD `operator-`)
        bool named = i + 1 + macro < toks.size() && toks[i + 1 + macro].getKind() == TokenKind::Identifier;
        if (!in.c && t.is(P::LParen) && i + 5 < toks.size() && toks[i + 1].getKind() == TokenKind::Keyword && spelling(i + 1) == "operator" &&
            toks[i + 2].getKind() == TokenKind::Punctuator)
        {
          named = true;
          close = i + (toks[i + 2].is(P::LParen) || toks[i + 2].is(P::LBracket) ? 4 : 3);
        }
        if (t.is(P::LParen) && i > 0 && close + 1 < toks.size() && named &&
            toks[close].is(P::RParen) && toks[close + 1].is(P::LParen) && !inFunctionBody(t.offset) && !inDeclarationExpression(i))
        {
          static const std::set<std::string_view> typeWords = {"void", "char", "short", "int", "long", "float", "double", "bool", "signed",
                                                               "unsigned", "const", "volatile", "auto"};
          const Token& before = toks[i - 1];
          if (before.getKind() == TokenKind::Identifier || (before.getKind() == TokenKind::Keyword && typeWords.count(spelling(i - 1))) ||
              before.is(P::Star) || before.is(P::Amp) || before.is(P::AndAnd) || before.is(P::Greater))
          {
            // (a space where nothing stood between the type and the parenthesis, SDL3's `typedef void(k_handler_fn)(...)`,
            // which was `voidk_handler_fn`)
            if (t.offset > 0 && isIdentChar(text[t.offset - 1]))
              replace(t.offset, t.length, " ");
            else
              remove(t.offset, t.length);
            if (macro)
              remove(toks[i + 1].offset, toks[i + 1].length);
            remove(toks[close].offset, toks[close].length);
            counts.add("parenthesized declarator names unwrapped");
            if (close == i + 2 + macro) // (a qualified name's parts and an operator's are converted as they are outside parentheses)
              i = close;
            continue;
          }
        }
        if (t.getKind() == TokenKind::Identifier && spelling(i) == "__uuidof" && i + 3 < toks.size() && toks[i + 1].is(P::LParen) &&
            toks[i + 2].getKind() == TokenKind::Identifier && toks[i + 3].is(P::RParen) && i > 2 && (toks[i - 1].is(P::EqEq) || toks[i - 1].is(P::NotEq)) &&
            toks[i - 2].getKind() == TokenKind::Identifier &&
            !(toks[i - 3].is(P::Dot) || toks[i - 3].is(P::Arrow) || toks[i - 3].is(P::ColonColon)))
        {
          // `iid == __uuidof(IUnknown)` with iid a REFIID (a pointer, above): C++ compares the ids'
          // values (guiddef.h's operator==, a memcmp), as C's IsEqualIID does.
          insert(toks[i - 2].offset, "(memcmp(");
          replace(toks[i - 1].offset, endOffset(i + 3) - toks[i - 1].offset,
                  ", &IID_" + std::string(spelling(i + 2)) + ", sizeof(IID)) " + std::string(spelling(i - 1)) + " 0)");
          counts.add("interface ids compared by value");
          i += 3;
          continue;
        }
        if (t.getKind() == TokenKind::Identifier && (spelling(i).rfind("IID_", 0) == 0 || spelling(i).rfind("CLSID_", 0) == 0) && i > 2 &&
            (toks[i - 1].is(P::EqEq) || toks[i - 1].is(P::NotEq)) && toks[i - 2].getKind() == TokenKind::Identifier &&
            !(toks[i - 3].is(P::Dot) || toks[i - 3].is(P::Arrow) || toks[i - 3].is(P::ColonColon)) && i + 1 < toks.size() &&
            !(toks[i + 1].is(P::LParen) || toks[i + 1].is(P::Dot) || toks[i + 1].is(P::Arrow) || toks[i + 1].is(P::ColonColon) || toks[i + 1].is(P::LBracket)))
        {
          // `riid == IID_IUnknown`, the id named as the SDK declares it (Unreal's FNLMEventListener::QueryInterface):
          // compared by value as `iid == __uuidof(IUnknown)` is, riid a REFIID (a pointer, above).
          insert(toks[i - 2].offset, "(memcmp(");
          replace(toks[i - 1].offset, endOffset(i) - toks[i - 1].offset, ", &" + std::string(spelling(i)) + ", sizeof(IID)) " + std::string(spelling(i - 1)) + " 0)");
          counts.add("interface ids compared by value");
          continue;
        }
        if (t.getKind() == TokenKind::Identifier && spelling(i) == "__uuidof" && i + 3 < toks.size() && toks[i + 1].is(P::LParen) &&
            toks[i + 2].getKind() == TokenKind::Identifier && toks[i + 3].is(P::RParen))
        {
          // MSVC's `__uuidof(IFoo)`: the interface's IID, which the SDK declares as IID_IFoo (in C,
          // a REFIID is a pointer to it; kpp_directx.h declares the generated interfaces' IIDs).
          replace(t.offset, endOffset(i + 3) - t.offset, "&IID_" + std::string(spelling(i + 2)));
          counts.add("__uuidof to IID");
          i += 3;
          continue;
        }
        if (t.getKind() == TokenKind::Identifier && i + 1 < toks.size() && toks[i + 1].is(P::LParen) && spelling(i).rfind("__is_", 0) == 0)
        {
          // Clang's and MSVC's type trait built-ins (Unreal's Templates: `enum { Value = __is_enum(T) };`, `__is_polymorphic(T)`,
          // `__is_constructible(T, Args...)`, TIsPODType's `__is_pod(T)`, UE_ARRAY_COUNT's `requires (__is_array(T))` under
          // clang): kpp's trait of each, as std::is_enum_v converts to. One kpp has no trait of (`__is_union`) stays, an error
          // where it is used, a requires clause's too. (`__is_array` and the other one-type traits since 2026-12-07: Unreal's
          // UEArrayCountHelper, which the Linux build declares by clang's branch, took no array.)
          static const std::map<std::string, std::string, std::less<>> builtinTraits = {
            {"__is_abstract", "std::isAbstract"}, {"__is_aggregate", "std::isAggregate"}, {"__is_arithmetic", "std::isArithmetic"},
            {"__is_array", "std::isArray"}, {"__is_base_of", "std::isBaseOf"}, {"__is_class", "std::isClass"}, {"__is_const", "std::isConst"},
            {"__is_constructible", "std::isConstructible"}, {"__is_convertible", "std::isConvertible"}, {"__is_convertible_to", "std::isConvertible"},
            {"__is_empty", "std::isEmpty"}, {"__is_enum", "std::isEnum"}, {"__is_final", "std::isFinal"}, {"__is_floating_point", "std::isFloatingPoint"},
            {"__is_function", "std::isFunction"}, {"__is_fundamental", "std::isFundamental"}, {"__is_integral", "std::isIntegral"},
            {"__is_lvalue_reference", "std::isLvalueReference"}, {"__is_member_function_pointer", "std::isMemberFunctionPointer"},
            {"__is_member_object_pointer", "std::isMemberObjectPointer"}, {"__is_member_pointer", "std::isMemberPointer"},
            {"__is_object", "std::isObject"}, {"__is_pointer", "std::isPointer"}, {"__is_polymorphic", "std::isPolymorphic"},
            {"__is_pod", "std::isPod"}, {"__is_reference", "std::isReference"}, {"__is_rvalue_reference", "std::isRvalueReference"},
            {"__is_same", "std::isSame"}, {"__is_scalar", "std::isScalar"}, {"__is_signed", "std::isSigned"},
            {"__is_standard_layout", "std::isStandardLayout"}, {"__is_trivial", "std::isTrivial"},
            {"__is_trivially_copyable", "std::isTriviallyCopyable"}, {"__is_trivially_destructible", "std::isTriviallyDestructible"},
            {"__is_unsigned", "std::isUnsigned"}, {"__is_void", "std::isVoid"}, {"__is_volatile", "std::isVolatile"},
            {"__is_union", "std::isUnion"}, {"__is_scoped_enum", "std::isScopedEnum"}, {"__is_compound", "std::isCompound"},
            {"__is_bounded_array", "std::isBoundedArray"}, {"__is_unbounded_array", "std::isUnboundedArray"},
            {"__is_destructible", "std::isDestructible"}, {"__is_nothrow_destructible", "std::isNothrowDestructible"},
            {"__has_virtual_destructor", "std::hasVirtualDestructor"},
            {"__has_unique_object_representations", "std::hasUniqueObjectRepresentations"},
            {"__is_trivially_constructible", "std::isTriviallyConstructible"},
            {"__is_nothrow_constructible", "std::isNothrowConstructible"}, {"__is_nothrow_assignable", "std::isNothrowAssignable"}};
          if (auto trait = builtinTraits.find(spelling(i)); trait != builtinTraits.end())
            if (uint32_t close = closingParenToken(i + 1); close != UINT32_MAX)
            {
              replace(t.offset, endOffset(i + 1) - t.offset, trait->second + "<");
              replace(toks[close].offset, toks[close].length, ">");
              counts.add("type trait built-ins to kpp's traits");
              ++i; // (the arguments are converted as any types are)
              continue;
            }
        }
        if (t.getKind() == TokenKind::Identifier && i > 1 && (toks[i - 1].is(P::Comma) || (toks[i - 1].is(P::LParen) && (toks[i - 2].getKind() == TokenKind::Identifier || toks[i - 2].is(P::Greater)))) &&
            (toks[i + 1].is(P::Comma) || toks[i + 1].is(P::RParen)) && (spelling(i).rfind("CLSID_", 0) == 0 || spelling(i).rfind("IID_", 0) == 0))
        {
          // A class or interface id passed by name (`CoCreateInstance(CLSID_WbemLocator, ...,
          // IID_IWbemLocator, ...)`): C++ binds it to a REFCLSID or REFIID reference, which C's (and
          // so the import's, and the converted functions') is a pointer to it.
          insert(t.offset, "&");
          counts.add("class and interface ids passed by address");
          continue;
        }
        // A type's plain name before a declarator that kpp's grammar reads as a call (`uint (*tris)[3] = nullptr;`): the
        // qualifier of its declaration (noteDeclarationReadAsCall), before whatever else writes the name (a renamed alias).
        if (t.getKind() == TokenKind::Identifier && !declarationTypeQualifiers.empty())
          if (auto q = declarationTypeQualifiers.find(i); q != declarationTypeQualifiers.end())
          {
            insertBefore(t.offset, q->second);
            counts.add("types' plain names before a declarator that kpp's grammar reads as a call written qualified");
          }
        // A function's name that the program and the library both have (writeBesideLibrarys). programs: the program's, which no step below
        // may write as the library's.
        bool programs = false;
        if (functionsNamedAsLibrarys && t.getKind() == TokenKind::Identifier && nameExprTokens.count(i) &&
            functionsNamedAsLibrarys->count(std::string(spelling(i))) && !(i + 1 < toks.size() && toks[i + 1].is(P::ColonColon)) &&
            !foundInWrittenScope(i) && !memberAccessAt(i) && !offsetofMemberAt(i) && !declaredNameAt(i) && !enumeratorTokens.count(i) &&
            writeBesideLibrarys(i, programs))
          continue;
        if (functionsNamedAsLibrarys && t.getKind() == TokenKind::Identifier && i + 2 < toks.size() && toks[i + 1].is(P::ColonColon) &&
            (i > 0 && toks[i - 1].is(P::ColonColon) ? nameExprTokens.count(i - 1) != 0 : nameExprTokens.count(i) != 0) && writeQualifiedBesideLibrarys(i))
          continue;
        // (In C++ not where a macro of the name holds, whose text is written below, as the preprocessor replaces it before
        // the name means anything: Blender's list_sort_impl.h, written in place in each file that sorts a list, declares
        // `typedef int (*CompareFn)(...)` under `#define CompareFn _BLI_LIST_SORT_PREFIX(CompareFn)`, a name of its own,
        // linklist_sort_fn_CompareFn, for each sort.)
        if (t.getKind() == TokenKind::Identifier && !fileAliasRenames.empty() &&
            !foundInWrittenScope(i))
          if (auto rename = fileAliasRenames.find(std::string(spelling(i)));
              rename != fileAliasRenames.end() && (in.c || !objectMacroUseAt(rename->first, t.offset)) &&
              !fileAliasHiddenAt(rename->first, t.offset, i + 1 < toks.size() && toks[i + 1].is(P::ColonColon)))
          {
            replace(t.offset, t.length, rename->second);
            counts.add("file-local aliases renamed");
            continue;
          }
        if (t.getKind() == TokenKind::Identifier && i > 0 && toks[i - 1].is(P::ColonColon) && fileAliasRenames.count(std::string(spelling(i))) &&
            (in.c || !objectMacroUseAt(std::string(spelling(i)), t.offset)))
          if (std::optional<std::string> qualifier = namespaceWrittenBefore(i - 1))
            if (const std::string* renamed = fileAliasRenamedIn(*qualifier, std::string(spelling(i)), t.offset))
            {
              replace(t.offset, t.length, *renamed);
              counts.add("file-local aliases renamed behind their namespace's name");
              continue;
            }
        if (t.is(P::LParen) && i + 4 < toks.size() && toks[i + 1].getKind() == TokenKind::Identifier && isAllCapsName(spelling(i + 1)) &&
            toks[i + 2].is(P::RParen) && (toks[i + 3].is(P::Amp) || toks[i + 3].is(P::Star)) && toks[i + 4].getKind() == TokenKind::Identifier &&
            !(i > 0 && (toks[i - 1].getKind() == TokenKind::Identifier || toks[i - 1].is(P::RParen) || toks[i - 1].is(P::RBracket) ||
                        toks[i - 1].is(P::Greater) || callsWithParenthesis(i - 1))) &&
            !valueNamedAt(std::string(spelling(i + 1)), toks[i + 1].offset))
        {
          // `(LPWSTR)&msg`, a C type's cast of an address or a dereference: kpp reads `(NAME) & x`
          // without knowing that NAME is a type, as a binary `&`, so the operand is parenthesized,
          // `(LPWSTR)(&msg)`, which is a cast. A name in capitals is taken for a C type (the
          // Windows typedefs), as C++ code does not write `(CONSTANT) & x`; not a value's that C++
          // finds there, a local's or a constant's (`(D0) * N[D[1][Dim]]`, a product in Unreal's
          // GridBoxMeshGenerator.h, became the call `(D0)(* N[...])`).
          uint32_t end = i + 4;
          for (;;)
          {
            if (end + 2 < toks.size() && (toks[end + 1].is(P::Dot) || toks[end + 1].is(P::Arrow) || toks[end + 1].is(P::ColonColon)) &&
                toks[end + 2].getKind() == TokenKind::Identifier)
              end += 2;
            else if (end + 1 < toks.size() && (toks[end + 1].is(P::LBracket) || toks[end + 1].is(P::LParen)))
            {
              int depth = 0;
              uint32_t k = end + 1;
              for (; k < toks.size(); ++k)
              {
                if (toks[k].is(P::LBracket) || toks[k].is(P::LParen))
                  ++depth;
                else if ((toks[k].is(P::RBracket) || toks[k].is(P::RParen)) && --depth == 0)
                  break;
              }
              if (k == toks.size())
                break;
              end = k;
            }
            else
              break;
          }
          insert(toks[i + 3].offset, "(");
          insert(endOffset(end), ")");
          counts.add("casts of an address parenthesized");
        }
        if (t.is(P::LParen) && i + 4 < toks.size() && toks[i + 1].getKind() == TokenKind::Identifier && isAllCapsName(spelling(i + 1)) &&
            toks[i + 2].is(P::RParen) && toks[i + 3].is(P::Minus) && toks[i + 4].getKind() == TokenKind::Number &&
            !(i > 0 && (toks[i - 1].getKind() == TokenKind::Identifier || toks[i - 1].is(P::RParen) || toks[i - 1].is(P::RBracket) ||
                        toks[i - 1].is(P::Greater) || callsWithParenthesis(i - 1))) &&
            !valueNamedAt(std::string(spelling(i + 1)), toks[i + 1].offset))
        {
          // `(HANDLE) -1`, a C type's cast of a negative number (StackWalker's invalid snapshot
          // handle), which kpp reads as a subtraction from NAME, as above: `(HANDLE)(-1)`; not a
          // value's subtraction (`(N) - 1` of a local N).
          insert(toks[i + 3].offset, "(");
          insert(endOffset(i + 4), ")");
          counts.add("casts of a negative number parenthesized");
        }
        // `X::value_type` (reference, pointer, difference_type, iterator_category) of an iterator type
        // X is IteratorTraits<X>'s, as std::iterator_traits gives them: CreatableEntityTypeIterator's
        // `using value_type = ListIterator::value_type;` with ListIterator a std::vector's const_iterator,
        // a pointer in kpp; and an iterator class's of the iterator it wraps, a parameter of its template
        // (OpenTTD's AlternatingIterator<Titer>).
        static const std::set<std::string_view> iteratorMemberTypes = {"value_type", "reference", "pointer", "difference_type", "iterator_category"};
        if (t.getKind() == TokenKind::Identifier && i + 2 < toks.size() && toks[i + 1].is(P::ColonColon) && iteratorMemberTypes.count(spelling(i + 2)) &&
            !toks[i + 3].is(P::ColonColon) && !(i > 0 && (toks[i - 1].is(P::ColonColon) || toks[i - 1].is(P::Dot) || afterMemberArrow(i))) &&
            (iteratorClassParameterAt(i) || namesIteratorType(std::string(spelling(i)))))
        {
          insert(t.offset, "std::IteratorTraits<");
          insert(endOffset(i), ">");
          counts.add("iterator member types through IteratorTraits");
          i += 2;
          continue;
        }
        // The same of a container's iterator named through the container, `WidgetArray::iterator::reference`
        // (agui::Widget::visible_iterator, WidgetArray a Vector): IteratorTraits<WidgetArray::iterator>.
        if (t.getKind() == TokenKind::Identifier && i >= 2 && i + 2 < toks.size() && toks[i - 1].is(P::ColonColon) &&
            toks[i - 2].getKind() == TokenKind::Identifier && toks[i + 1].is(P::ColonColon) && iteratorMemberTypes.count(spelling(i + 2)) &&
            !toks[i + 3].is(P::ColonColon) && spelling(i).size() >= 8 && spelling(i).substr(spelling(i).size() - 8) == "iterator")
        {
          uint32_t start = i - 2;
          while (start >= 2 && toks[start - 1].is(P::ColonColon) && toks[start - 2].getKind() == TokenKind::Identifier)
            start -= 2;
          if (!(start > 0 && (toks[start - 1].is(P::ColonColon) || toks[start - 1].is(P::Greater) || toks[start - 1].is(P::Dot) || toks[start - 1].is(P::Arrow))))
          {
            insert(toks[start].offset, "std::IteratorTraits<");
            insert(endOffset(i), ">");
            counts.add("iterator member types through IteratorTraits");
            i += 2;
            continue;
          }
        }
        // C: a constant's name, its own file's or the library's interface's, is marked as a macro written out is
        // (--convert-marks): another platform's build may define that macro as no number, and write it out here (OpenSSL's
        // CRYPTO_ONCE_STATIC_INIT, 0 on Windows and pthread.h's PTHREAD_ONCE_INIT elsewhere).
        if (convertMarks && in.c && t.getKind() == TokenKind::Identifier && !(i > 0 && toks[i - 1].is(P::ColonColon)) && !aliasedFunctionMacroAt(i))
          if (const std::string name(spelling(i)); cNamedConstant(name) && (cOwnObjectAt(name, t.offset) || objectMacroUseAt(name, t.offset)))
          {
            replace(t.offset, t.length, marked(t.offset, name));
            continue;
          }
        // A string macro or a macro that is a qualified name is its text wherever it is used: macros
        // know no scopes (the constant the conversion makes of UTF8_BULLET is inside StringUtil's
        // namespace), and only literals concatenate (`"\n" UTF8_BULLET " "`).
        if (in.c && cWrittenOutMacros && cWrittenOutMacros->count("*") && t.getKind() == TokenKind::Identifier && !(i > 0 && toks[i - 1].is(P::ColonColon)) &&
            !cNamedConstant(std::string(spelling(i))) && !aliasedFunctionMacroAt(i))
          if (const std::string* own = cOwnObjectAt(std::string(spelling(i)), t.offset))
          {
            // C: this file's own macro in force here (one of several definitions of the name);
            // marked, as a macro's use is (--convert-marks: zlib's z_off64_t, `__int64` on Windows
            // and `long long` on Linux, is a group the platforms' merge chooses between). A scoped
            // library's names in it are qualified as in code (design.md 16): opusfile's
            // `#define OP_CHUNK_SIZE_MAX (1024*(opus_int32)1024)`, in an argument of its OP_MIN, which
            // takes its arguments' rewrites as they are, kept `opus_int32` bare. With the use's file, line and function, as
            // a function-like macro's expansion has them (SDL3's CHECK_COMMAND_BUFFER calls SDL_assert_release, which
            // reports `SDL_FUNCTION, SDL_FILE, SDL_LINE`).
            // (Without the marks that its function-like macros put around an argument they rewrote, as an expansion is
            // written: dsa_sig.c's `#define DSA_COMMON_SETTABLE_CTX_PARAMS OSSL_PARAM_uint(..., NULL), ...`, whose NULL is
            // a system header's `((void*)0)`, was written `\x04(nullptr)\x05` until 2026-12-08, which no lexer reads.)
            std::string expanded = withoutProtection(rescanMacros(cExpandedObject(*own, t.offset), t.offset, std::string(spelling(i))));
            nameFunctionAsWritten(t.offset, expanded);
            std::string written = fileRenamesIn(expanded, t.offset);
            written = qualifyScopedNames(withFileAndLine(written, t.offset));
            // (labels, where it is used as a label: joined into one, joinedMacroLabels)
            if (labelsWrittenBy(*own, i, i))
            {
              written = joinedMacroLabels(written);
              counts.add("label macros written out at their uses as labels");
            }
            if (convertMarks && !isStringLiterals(*own))
              written = marked(t.offset, written);
            // (right after a literal or before one, `"member='"NAME"'"` (cLiteralSuffixesAsNames): a space between them, as
            // between the pieces of a concatenation)
            if (t.offset > 0 && (text[t.offset - 1] == '"' || text[t.offset - 1] == '\''))
              written = " " + written;
            if (t.offset + t.length < text.size() && (text[t.offset + t.length] == '"' || text[t.offset + t.length] == '\''))
              written += " ";
            replace(t.offset, t.length, written);
            counts.add("C macro constants written out at their uses");
            continue;
          }
        // (In C a macro is one after `.` too: zlib's `tree[n].Freq` is `tree[n].fc.freq`. In C++ a macro that is another
        // name (isPlainName) is one after `.`, `->` and `::` too, as the preprocessor has it and as it is where the name
        // is declared: OpenTTD's stdafx.h on macOS, `#define GetString OTTD_GetString` (the SDK declares a GetString of its
        // own), renames NWidgetCore's GetString, and so `widget->GetString()` and `::GetString(id)` with it; until
        // 2026-12-05 those stayed as written, naming what was declared no more: "has no member", "not declared". After
        // `.`, `->` or a class's `::` the name is written bare, never qualified by its scoped library.)
        bool afterMember = i > 0 && (toks[i - 1].is(P::Dot) || toks[i - 1].is(P::Arrow));
        bool afterScope = i > 0 && toks[i - 1].is(P::ColonColon);
        bool afterQualifier =
          afterScope && i >= 2 && (toks[i - 2].getKind() == TokenKind::Identifier || toks[i - 2].is(P::Greater));
        if (t.getKind() == TokenKind::Identifier && !objectMacros.empty() && !(in.c && afterScope))
          if (const std::string* body = objectMacroUseAt(std::string(spelling(i)), t.offset);
              body && (in.c || !(afterMember || afterScope) || isPlainName(*body)) &&
              !cNamedConstant(std::string(spelling(i))) && !aliasedFunctionMacroAt(i))
          {
            std::string name(spelling(i));
            bool readsMember = !in.c && readsMemberOrElement(*body) && !isSplicedMacroBody(*body); // (not a member's path alone)
            bool callsMacro = !in.c && !readsMember && callsLocalMacro(*body, t.offset, name);
            // (with the use's file and line, as a function-like macro's expansion has them; re2's LOG_FATAL is
            // `LogMessageFatal(__FILE__, __LINE__)`; in C also those of a function-like macro its body calls)
            std::string expanded = in.c ? withoutProtection(rescanMacros(cExpandedObject(*body, t.offset), t.offset, name)) : std::string();
            if (in.c)
              nameFunctionAsWritten(t.offset, expanded);
            // (this file's renamed names renamed in it, as in its code: in C++ its aliases, fileRenamesIn)
            std::string written = fileRenamesIn(in.c                        ? expanded
                                                : readsMember || callsMacro ? cppWrittenOutObject(*body, t.offset, {name})
                                                                            : *body,
                                                t.offset);
            written = withFileAndLine(written, t.offset);
            // (in C++ the {fmt} calls in its text, rewritten as a function-like macro's expansion has them: Blender's
            // rna_color.cc COLRAMP_GETPATH, a block whose `path = fmt::format("{}.elements[{}]", texture_path, index);`
            // stayed as written, "'fmt' is not declared")
            if (!in.c)
            {
              noteFmtMacroArguments({}, {});
              written = rewriteFmtText(written);
            }
            if (in.c)
              written = qualifyScopedNames(written);
            else if (!readsMember && !callsMacro && !afterMember && !afterQualifier)
              written = qualifyDirectiveNames(scopedQualified(written), t.offset);
            // (labels, where it is used as a label: joined into one, joinedMacroLabels)
            bool labels = labelsWrittenBy(*body, i, i);
            if (labels)
              written = joinedMacroLabels(written);
            // (C++'s fallthrough attribute, the statement kpp writes `fallthrough;`: re2's `FALLTHROUGH_INTENDED;`, which
            // walkSwitchBody takes for C++'s `[[fallthrough]];`)
            if (!in.c && isFallthroughAttribute(*body))
            {
              replace(t.offset, t.length, "fallthrough");
              counts.add("fallthrough macros written as fallthrough");
              continue;
            }
            // Marked (--convert-marks) as a macro's use is, with the literals it joins: a string
            // macro may be defined otherwise on another platform or configuration (InputState's
            // `"left-" WIN_KEY_NAME`, "windows" or "super"), and the merge chooses between the whole
            // literals, `(config::platform == Platform::Windows ? "left-" "windows" : "left-" "super")`.
            // Another name (FileOperations' ftello64, `_ftelli64` on Windows and `ftello` on Linux)
            // is marked alone: a use whose names differ is merged as the statement around it.
            if (convertMarks && !isStringLiterals(*body) && (in.c || isQualifiedName(*body) || isAliasMacro(name, *body)))
              written = marked(t.offset, written);
            if (convertMarks && !in.c && isStringLiterals(*body))
            {
              auto stringMacro = [&](uint32_t k)
              {
                if (toks[k].getKind() != TokenKind::Identifier || (k > 0 && toks[k - 1].is(P::ColonColon)))
                  return false;
                const std::string* m = objectMacroUseAt(std::string(spelling(k)), toks[k].offset);
                return m && !cNamedConstant(std::string(spelling(k))) && isStringLiterals(*m);
              };
              auto joined = [&](uint32_t k) { return toks[k].getKind() == TokenKind::String || stringMacro(k); };
              uint32_t first = i, last = i;
              while (first > 0 && joined(first - 1))
                --first;
              while (last + 1 < toks.size() && joined(last + 1))
                ++last;
              bool firstMacro = true, lastMacro = true;
              for (uint32_t k = first; k < i; ++k)
                firstMacro = firstMacro && !stringMacro(k);
              for (uint32_t k = i + 1; k <= last; ++k)
                lastMacro = lastMacro && !stringMacro(k);
              std::string id = in.path.filename().string() + ":@" + std::to_string(toks[first].offset);
              // (a mark right after `/` would make `//`, a line comment)
              std::string open = "/*kpp:if " + id + "*/", close = "/*kpp:endif " + id + "*/";
              if (firstMacro)
              {
                if (toks[first].offset > 0 && text[toks[first].offset - 1] == '/')
                  open = " " + open;
                if (first == i)
                  written = open + written;
                else
                  insert(toks[first].offset, open);
              }
              if (lastMacro)
              {
                if (last == i)
                  written += close;
                else
                  insert(endOffset(last), close);
              }
            }
            replace(t.offset, t.length, written);
            counts.add(labels                                                ? "label macros written out at their uses as labels"
                       : isStringLiterals(*body)                             ? "string macros written out"
                       : isQualifiedName(*body) || isAliasMacro(name, *body) ? "name macros written out"
                       : readsMember                                         ? "macros reading a member or an element written out"
                       : callsMacro                                          ? "macros calling a function-like macro written out"
                                                                             : "spliced macros written out");
            continue;
          }
        if (t.getKind() == TokenKind::Identifier && headerAliases && !headerAliases->empty() &&
            !foundInWrittenScope(i))
          // (a known macro's spelling stands for every platform's: SDL_stdinc.h's alloca is
          // `__builtin_alloca` on Linux and `_alloca` on Windows, `__builtin_alloca` on both)
          if (auto alias = headerAliases->find(std::string(spelling(i)));
              alias != headerAliases->end() && (!knownMacros.count(alias->first) || ownMacro(alias->first)) &&
              !aliasedFunctionMacroAt(i))
          {
            replace(t.offset, t.length, scopedQualified(alias->second));
            counts.add("C header alias macros expanded");
            continue;
          }
        if (t.getKind() == TokenKind::Identifier && toks[i + 1].is(P::LParen) && !localMacros.empty())
        {
          const LocalMacro* lm = localMacroAt(std::string(spelling(i)), t.offset);
          if (!lm)
            lm = aliasedFunctionMacroAt(i);
          if (lm)
          {
            std::vector<std::pair<uint32_t, uint32_t>> args;
            if (uint32_t j = macroArguments(i + 1, args); j != 0)
            {
              if (argumentsFit(*lm, args.size()))
              {
                std::vector<std::string> argText;
                for (auto [a0, a1] : args)
                  argText.push_back(a1 > a0 ? std::string(text.substr(toks[a0].offset, endOffset(a1 - 1) - toks[a0].offset)) : std::string());
                if (uint32_t close = leftOutTests && !leftOutTests->empty() && toks[j + 1].is(P::LBrace) ? closingBrace(j + 1) : 0)
                {
                  // A test's name is its macro's last argument (TEST(Name), TEST_FIXTURE(Fixture, Name),
                  // TEST_PARAMETRISED_FIXTURE(Fixture, Parameter, Name)), its suite the innermost SUITE
                  // block around it.
                  std::string name(spelling(i));
                  if (name == "SUITE" && argText.size() == 1)
                  {
                    suiteBlocks.push_back({argText[0], j + 1, close});
                    suitesConverted->insert(argText[0]);
                  }
                  else if ((name == "TEST" || name.rfind("TEST_", 0) == 0) && !argText.empty())
                  {
                    std::string suite;
                    for (const SuiteBlock& s : suiteBlocks)
                      if (s.open < i && i < s.close)
                        suite = s.name;
                    if (auto left = leftOutTests->find(suite + "/" + argText.back()); left != leftOutTests->end())
                    {
                      replace(t.offset, endOffset(close) - t.offset, "// " + left->first + " is left out (overrides/left-out-tests.txt): " + left->second);
                      leftOutTestsFound->insert(left->first);
                      counts.add("tests left out");
                      i = close;
                      continue;
                    }
                  }
                }
                // (The fixture class a TEST_FIXTURE's expansion names, for its body's this->.)
                if (j + 1 < toks.size() && toks[j + 1].is(P::LBrace))
                  noteFixtureBody(expandMacro(*lm, argText, t.offset), j + 1);
                LocalMacroUse use{t.offset, endOffset(j), {}, lm};
                for (auto [a0, a1] : args)
                  use.args.push_back(a1 > a0 ? std::pair(toks[a0].offset, endOffset(a1 - 1)) : std::pair(toks[a0].offset, toks[a0].offset));
                macroUseEnds[use.begin] = use.end;
                localMacroUses.push_back(std::move(use));
                counts.add(lm->system ? "C system header macro expanded"
                           : lm->from == 0 && lm->to == UINT32_MAX && headerMacros && headerMacros->count(std::string(spelling(i))) ? "C header macro expanded"
                                                                                                                                       : "local macro expanded");
                ++i; // on to the arguments: run() expands the use
                continue;
              }
            }
          }
        }
        if (t.getKind() == TokenKind::Identifier && i + 4 < toks.size() && toks[i + 1].is(P::LParen) && !in.c && spelling(i).size() >= 6 &&
            spelling(i).substr(spelling(i).size() - 2) == "_C" && !ownMacro(std::string(spelling(i))))
        {
          // <stdint.h>'s macros of a constant, `UINT64_C(1) << bit`: the number with the suffix they give it, `1ull`.
          static const std::map<std::string_view, const char*> suffixOf = {
            {"INT8_C", ""}, {"INT16_C", ""}, {"INT32_C", ""}, {"UINT8_C", ""}, {"UINT16_C", ""}, {"UINT32_C", "u"},
            {"INT64_C", "ll"}, {"INTMAX_C", "ll"}, {"UINT64_C", "ull"}, {"UINTMAX_C", "ull"}};
          uint32_t number = toks[i + 2].is(P::Minus) ? i + 3 : i + 2;
          if (auto suffix = suffixOf.find(spelling(i)); suffix != suffixOf.end() && toks[number].getKind() == TokenKind::Number && toks[number + 1].is(P::RParen))
          {
            replace(t.offset, endOffset(number + 1) - t.offset, (number == i + 2 ? "" : "-") + std::string(spelling(number)) + suffix->second);
            counts.add("<stdint.h>'s macros of a constant written as the number with its suffix");
            i = number + 1;
            continue;
          }
        }
        if (t.getKind() == TokenKind::Number)
        {
          // A std::chrono literal (`10ms`, `1.5s`): the library's duration of that count, in double
          // for a fractional one.
          static const std::tuple<const char*, const char*, const char*> suffixes[] = {
            {"ns", "std::Nanoseconds", "std::Duration<double, std::Nano>"}, {"us", "std::Microseconds", "std::Duration<double, std::Micro>"},
            {"ms", "std::Milliseconds", "std::Duration<double, std::Milli>"}, {"min", "std::Minutes", "std::Duration<double, std::Ratio<60>>"},
            {"s", "std::Seconds", "std::Duration<double>"}, {"h", "std::Hours", "std::Duration<double, std::Ratio<3600>>"}};
          std::string_view number = spelling(i);
          size_t digits = 0;
          while (digits < number.size() && (isdigit((unsigned char)number[digits]) || number[digits] == '.' || number[digits] == '\''))
            ++digits;
          std::string_view suffix = number.substr(digits);
          bool replaced = false;
          for (const auto& [name, integral, floating] : suffixes)
            if (digits > 0 && suffix == name)
            {
              std::string count;
              for (char c : number.substr(0, digits))
                if (c != '\'')
                  count += c;
              bool fractional = count.find('.') != std::string::npos;
              replace(t.offset, t.length, std::string(fractional ? floating : integral) + "(" + count + ")");
              counts.add("chrono literal");
              replaced = true;
              break;
            }
          if (replaced)
            continue;
        }
        if (t.is(Kw::using_) && toks[i + 1].is(Kw::namespace_) && spelling(i + 2) == "std")
        {
          // `using namespace std;` (kpp has none: UnitTest++'s AssertException, whose names are C's), or std::chrono,
          // std::literals, std::chrono_literals, std::literals::string_literals ..., whose literals are rewritten where they
          // are written (`10ms`) or kpp's own (`"text"sv`, design.md 4).
          uint32_t j = i + 2;
          std::string path;
          for (; j < toks.size() && !toks[j].is(P::Semi); ++j)
            path += std::string(spelling(j));
          if (j < toks.size() && (path == "std" || path == "std::chrono" || (path.starts_with("std::") && path.ends_with("literals"))))
          {
            removeWholeLine(t.offset, endOffset(j));
            counts.add("using namespace std or of a part of it removed");
            if (path == "std::chrono")
            {
              // Its names are found bare to the end of the block it is in (OpenTTD's framerate_gui.cpp:
              // `using namespace std::chrono;` in a function, then `time_point_cast<microseconds>(high_resolution_clock::now())`):
              // written as `std::chrono::NAME` is (chronoUsingEnd).
              uint32_t end = j + 1;
              for (int depth = 0; end < toks.size(); ++end)
                if (toks[end].is(P::LBrace))
                  ++depth;
                else if (toks[end].is(P::RBrace) && depth-- == 0)
                  break;
              chronoUsingEnd = std::max(chronoUsingEnd, end);
            }
            i = j;
            continue;
          }
        }
        if (uint32_t stdName = stdNameOfUsing(i); stdName != UINT32_MAX)
        {
          // `using std::ostream;`: the declaration goes and the name's later uses, to the end of the block it is in
          // (the file's end at file scope), are written as the library's (std::OutStream). A name that stdNames has not, and
          // that is not C's (below), is written as `std::NAME` itself is, as it stands: kpp's library may have it (midpoint,
          // until 2026-12-22 written bare or `::midpoint`, which nothing declares), else the error names it.
          std::string name(spelling(stdName));
          auto known = stdNames.find(name);
          if (known == stdNames.end())
            todo(t.offset, "using std::" + name + ": a std name the converter has no kpp name for; the declaration is removed");
          if (const std::string library = known != stdNames.end() ? known->second : cStandardLibraryName(name) ? std::string() : "std::" + name; !library.empty())
          {
            uint32_t end = stdName + 2;
            for (int depth = 0; end < toks.size(); ++end)
              if (toks[end].is(P::LBrace))
                ++depth;
              else if (toks[end].is(P::RBrace) && depth-- == 0)
                break;
            StdUsingName& used = stdUsingNames[name];
            used.kppName = library;
            used.begin = std::min(used.begin, t.offset);
            used.last = t.offset;
            used.lastEnd = end < toks.size() ? toks[end].offset : UINT32_MAX;
            used.end = std::max(used.end, end);
            if (auto place = usingDeclarationPlaces.find(t.offset); place != usingDeclarationPlaces.end())
              used.places.push_back(&place->second);
            // (Kept in a function's block where a call below it may find a function of the program by an argument, as C++
            // looks for one: leftToArguments.)
            bool kept = false;
            if (spelling(i + 1) == "std" && library == "std::" + name &&
                std::any_of(bodyBlocks.begin(), bodyBlocks.end(), [&](const BodyBlock& b) { return b.begin < t.offset && t.offset < b.end; }))
              for (uint32_t k = stdName + 2; k < end && !kept; ++k)
                kept = toks[k].getKind() == TokenKind::Identifier && spelling(k) == name && !cRemoveAt(k) &&
                       (mayFindByArgument(name, k) || foundBesideMember(name, k));
            else if (spelling(i + 1) == "std" && library == "std::" + name)
              for (uint32_t k = stdName + 2; k < end && !kept; ++k)
                kept = toks[k].getKind() == TokenKind::Identifier && spelling(k) == name && !cRemoveAt(k) && !foundInWrittenScope(k) && !memberAccessAt(k) &&
                       !declaredNameAt(k) && keepsNamespacesUsing(name, t.offset, k);
            if (kept)
              keptStdUsings.push_back({name, t.offset, used.lastEnd});
            else
              removeWholeLine(t.offset, endOffset(stdName + 1));
            counts.add(kept ? "using-declarations of std names kept, for calls that may find a function of the program by an argument"
                            : "using-declarations of std names removed");
            i = stdName + 1;
            continue;
          }
          // One of C's goes too, and its uses are written as `std::NAME` is: NAME, or `::NAME` where a closer declaration of
          // the name would find another (shadowedAt), so that they find the global of the name, kpp's std having <cmath>'s
          // as C's (`using std::ldexp; return ldexp(x, e);` in Eigen's numext, beside its own template ldexp, which a bare
          // call would be, calling itself). (Until 2026-12-19 it was kept, and the token pass wrote `using std::NAME;` as
          // `using NAME;`, a using-declaration of nothing, which made NAME count as declared in every file of the program.)
          uint32_t end = stdName + 2;
          for (int depth = 0; end < toks.size(); ++end)
            if (toks[end].is(P::LBrace))
              ++depth;
            else if (toks[end].is(P::RBrace) && depth-- == 0)
              break;
          StdUsingName& used = stdUsingNames[name];
          used.kppName = name;
          used.global = true;
          used.begin = std::min(used.begin, t.offset);
          used.last = t.offset;
          used.lastEnd = end < toks.size() ? toks[end].offset : UINT32_MAX;
          used.end = std::max(used.end, end);
          if (auto place = usingDeclarationPlaces.find(t.offset); place != usingDeclarationPlaces.end())
            used.places.push_back(&place->second);
          removeWholeLine(t.offset, endOffset(stdName + 1));
          counts.add("using-declarations of std names with no kpp name removed");
          i = stdName + 1;
          continue;
        }
        if (i < chronoUsingEnd && t.getKind() == TokenKind::Identifier &&
            !foundInWrittenScope(i))
          if (auto c = chronoNames().find(spelling(i)); c != chronoNames().end())
          {
            // A name `using namespace std::chrono;` finds, as the global namespace's: std::chrono's, unless something closer
            // has the name, a local (`int hours = 2;`, from there on), a member or a parameter (Blender's timeit.cc,
            // `static void format_duration(Nanoseconds duration)`, whose uses of it in a body that starts with the directive
            // were std::Duration until 2026-12-23). floor, ceil and round are chrono's with a template argument
            // (`floor<seconds>(d)`; `floor(x)` is the C library's, as C++ finds it), and abs is left as it is written:
            // chrono's takes a duration, which the call's argument says, not the name.
            std::string name(spelling(i));
            if (!declaredNameAt(i) && !shadowedAt(name, t.offset, true) && name != "abs" &&
                (!(name == "floor" || name == "ceil" || name == "round") || toks[i + 1].is(P::Less)))
            {
              replace(t.offset, t.length, "std::" + c->second);
              counts.add("std::chrono names after using namespace std::chrono renamed");
              continue;
            }
          }
        if (t.getKind() == TokenKind::Identifier && !stdUsingNames.empty() && !programs &&
            !foundInWrittenScope(i) &&
            !(i > 1 && toks[i - 1].is(P::Tilde) && (toks[i - 2].is(P::Dot) || toks[i - 2].is(P::Arrow)))) // (`s->~string()`: below)
          if (auto used = stdUsingNames.find(std::string(spelling(i)));
              used != stdUsingNames.end() && (i < used->second.end || used->second.holdsAt(t.offset)) && !declaredNameAt(i) &&
              !memberBeforeStdUsing(std::string(spelling(i)), used->second, t.offset) &&
              !scopeBeforeStdUsing(std::string(spelling(i)), used->second, t.offset) &&
              !localBeforeStdUsing(std::string(spelling(i)), used->second, t.offset))
          {
            // (A declaration of the name is its own, as atomic_queue's `friend void swap(AtomicQueueB& a, AtomicQueueB& b)`
            // after the member swap whose body says `using std::swap;`. So is a call C++ makes of the program's function
            // of the name, which it finds by an argument: `using std::swap; swap(a, b);` of a class whose namespace
            // declares its swap, until 2026-12-12 std::swap, silently: argumentFoundFunction.)
            if (argumentFoundFunction(std::string(spelling(i)), i))
            {
              // (Beside a member function of the name the using-declaration, which hides it, stays: foundBesideMember. The
              // call would be the member's without one, `this->swap(a, b)`: an error where none can stand.)
              const std::string scope = scopeBefore(used->second.kppName, spelling(i));
              if (foundBesideMember(std::string(spelling(i)), i) && (scope.empty() || !stdUsingWrittenAt(std::string(spelling(i)), t.offset, scope)))
                error(t.offset, "'" + std::string(spelling(i)) + "' here is, as C++ finds it by an argument, a function of the program beside "
                                "a member function of its name, which kpp's call would be: write the function's namespace before it");
              counts.add("calls of the program's function found by an argument beside a std using-declaration left bare");
              keepBare(i);
              continue;
            }
            const bool cRemove = cRemoveAt(i); // (`using std::remove; remove(path);`: C's)
            if (used->second.global || cRemove)
            {
              const std::string global(spelling(i));
              if (shadowedAt(global, t.offset) || (cRemove && stdUsingHoldsAt(global, t.offset)))
              {
                if (!cRemove && leftToArguments(global, i, "::"))
                  continue;
                replace(t.offset, t.length, "::" + global);
                counts.add("std names of using-declarations with no kpp name qualified as global");
              }
              continue;
            }
            if (const std::string scope = scopeBefore(used->second.kppName, spelling(i)); !scope.empty() && leftToArguments(std::string(spelling(i)), i, scope))
              continue;
            replace(t.offset, t.length, used->second.kppName);
            counts.add("std names of using-declarations renamed");
            continue;
          }
        if (libraryDirectives.count(i) && privateStandsAt(t.offset))
        {
          insertBefore(t.offset, "private ");
          counts.add("using-directives of a library's namespace written private");
        }
        if (t.is(Kw::using_) && toks[i + 1].is(Kw::namespace_) && !directiveRanges.empty())
        {
          auto removed = std::find_if(directiveRanges.begin(), directiveRanges.end(), [&](const DirectiveRange& r) { return r.begin == t.offset && r.removed; });
          if (auto own = std::find_if(directiveRanges.begin(), directiveRanges.end(), [&](const DirectiveRange& r) { return r.begin == t.offset && r.filePrivate; });
              own != directiveRanges.end())
          {
            // (a header's at file scope: its own and its readers', fileScopeDirectives, as C++'s translation units have it)
            insertBefore(t.offset, "private ");
            counts.add("using-directives of a header at file scope written private, and in the files that read it");
          }
          if (removed != directiveRanges.end())
          {
            if (removed->end == UINT32_MAX)
              counts.add("file-scope using-directives replaced by qualified names");
            else
              counts.add("using-directives in a source file's namespace blocks replaced by qualified names");
            while (i + 1 < toks.size() && !toks[i].is(P::Semi))
              ++i;
            std::string kept;
            for (const std::string& name : operatorsOfDirective(*removed))
            {
              if (!kept.empty())
                kept += "\n" + std::string(t.offset - (text.rfind('\n', t.offset) + 1), ' ');
              kept += "private using " + name + ";";
              counts.add("operators of a removed using-directive named by a using-declaration");
            }
            if (kept.empty())
              removeStatementText(t.offset, endOffset(i));
            else
              replace(t.offset, endOffset(i) - t.offset, kept);
            removedDirectives.push_back({t.offset, endOffset(i), kept, edits.back().offset, edits.back().length});
            continue;
          }
        }
        if (t.getKind() == TokenKind::Identifier && !directiveRanges.empty() && !(i > 0 && (toks[i - 1].is(P::ColonColon) || afterMemberArrow(i))) &&
            !memberAccessAt(i) && !offsetofMemberAt(i) && !(toks[i + 1].is(P::LParen) && spelling(i) == "assert") && // (C's macro, below)
            !(i > 1 && toks[i - 1].is(P::Tilde) && (toks[i - 2].is(P::ColonColon) || toks[i - 2].is(P::Dot) || toks[i - 2].is(P::Arrow))))
        {
          // A name a using-directive finds: qualified where the directive goes, and where a global
          // class, alias or variable of the name would be found beside it, the library's or the
          // program's (Lua's `Token` beside MathExpressions' in its tests: C++ never had both in one
          // translation unit). Not a destructor's name after its class (`FMesh::~FMesh()`, `p->~FMesh()`),
          // nor offsetof's member; a class's name after its class-key where it is a use (`struct Brush *`). Nor `assert(x)`,
          // which the preprocessor takes before any lookup: Blender's shader tool has an enumerator `assert` beside its uses, and
          // until 2026-12-22 they were `metadata::assert(x)`, a call of the number.
          std::string name(spelling(i));
          const bool beforeColons = directiveNameAt(i) || (i + 1 < toks.size() && toks[i + 1].is(P::ColonColon));
          const DirectiveRange* via = directiveFinding(name, t.offset, beforeColons, true);
          if (via && ((declaredNameAt(i) && !elaboratedTypeUseAt(i)) || declarationTypeQualifiers.count(i) || enumeratorTokens.count(i)))
            via = nullptr; // (qualified so above; an enumerator's own name)
          if (via && via->removed && !beforeColons && !declaredCloser(name, t.offset, via->at, true, false, true) &&
              staysBare(name, t.offset, i, bareCallAt.count(i) != 0, *via))
          {
            keepBare(i);
            continue;
          }
          if (via && (via->removed || (libraryTypes && libraryTypes->count(name)) || globalNamed(name)) &&
              !declaredCloser(name, t.offset, via->at, true, beforeColons))
          {
            directiveNamesQualified.insert(t.offset);
            insert(t.offset, writtenAt(namespaceWritten(*via, name), t.offset));
            counts.add(via->removed ? "names of a removed using-directive qualified" : "names clashing with a global one qualified by their namespace");
            continue;
          }
        }
        if (t.getKind() == TokenKind::Identifier &&
            (!readRanges.empty() || laterNames().count(std::string(spelling(i))) || (namesDeclaredAround && namesDeclaredAround->count(std::string(spelling(i))))) &&
            !foundInWrittenScope(i) &&
            !memberAccessAt(i) && !offsetofMemberAt(i) && (!declaredNameAt(i) || elaboratedTypeUseAt(i)) && !declarationTypeQualifiers.count(i) &&
            !enumeratorTokens.count(i) &&
            !(i > 1 && toks[i - 1].is(P::Tilde) && (toks[i - 2].is(P::ColonColon) || toks[i - 2].is(P::Dot) || toks[i - 2].is(P::Arrow))))
        {
          // A name that C++ finds through a header's using-directive, where kpp finds another file's declaration of the
          // name before it (hiddenDirectiveFinding): qualified by the directive's namespace. Not a name C++ finds as the
          // library's (stdFoundBare), which stays as written, and the report counts it; a bare call's is
          // hiddenFunctionFinding's.
          std::string name(spelling(i));
          if (std::string to = bareCallAt.count(i) ? std::string()
                                                   : hiddenDirectiveFinding(name, t.offset, directiveNameAt(i) || (i + 1 < toks.size() && toks[i + 1].is(P::ColonColon)));
              !to.empty())
          {
            if (to == "?" || stdFoundBare(i))
              counts.add("names a header's using-directive finds where kpp finds another file's declaration before them, left as written: "
                         "what C++ finds there the conversion does not know");
            else
            {
              insert(t.offset, writtenAt(to, t.offset));
              counts.add("names a header's using-directive finds where kpp finds another file's declaration before them, qualified by its namespace");
              continue;
            }
          }
          // Or that a namespace around it declares only further down in the file, or only another file does there, where C++ finds
          // an outer one: qualified by that one's. (A friend class that is not declared yet is the namespace's own,
          // [namespace.memdef] 3.)
          else if (bool later = false; !bareCallAt.count(i) && !(i > 1 && toks[i - 2].is(Kw::friend_)))
            if (to = scopeBeforeHiddenName(i, later); !to.empty())
            {
              const std::string which = later ? "names that a namespace around them declares only further down in the file, "
                                              : "names hidden by a declaration that only another file has in a namespace around them, ";
              if (to == "?" || stdFoundBare(i))
                counts.add(which + "left as written: what C++ finds there the conversion does not know");
              else
              {
                insert(t.offset, writtenAt(to, t.offset));
                counts.add(which + "qualified by the namespace C++ finds them in");
                continue;
              }
            }
        }
        bool besideAnothers = false; // (a call that stays bare: HiddenFunction::Found::BesideIt)
        if (t.getKind() == TokenKind::Identifier && bareCallAt.count(i))
        {
          // A bare call of a function that kpp would find another file's declaration before (hiddenFunctionFinding):
          // qualified as C++ finds it, or, where an argument may find another in C++, which the qualified name would lose,
          // left bare below a using-declaration in its block; one in no block is an error. A call the converter does not know
          // that for stays as written, and is counted.
          const std::string name(spelling(i));
          const HiddenFunction hidden = hiddenFunctionFinding(name, i);
          besideAnothers = hidden.found == HiddenFunction::Found::BesideIt;
          if (hidden.found == HiddenFunction::Found::Unknown)
            undecidedCalls.push_back(t.offset);
          else if (hidden.found == HiddenFunction::Found::Elsewhere)
          {
            if (!hidden.byArgument)
            {
              insert(t.offset, writtenAt(hidden.scope, t.offset));
              counts.add("bare calls of a function hidden by a declaration that only another file has in a namespace around them, qualified");
            }
            else if (const BodyBlock* block = blockForUsing(name, t.offset))
            {
              hiddenFunctionUsings.push_back({*block, name, writtenAt(hidden.scope, t.offset)});
              for (const std::string& other : hidden.others)
                hiddenFunctionUsings.push_back({*block, name, writtenAt(other, t.offset)});
              counts.add("bare calls of a function hidden by a declaration that only another file has in a namespace around them, "
                         "which a using-declaration in their block names");
            }
            else
              error(t.offset, "this call of " + name + " is, in C++, of " + (hidden.scope == "::" ? "the global one" : hidden.scope + name) +
                              " or of one that " + (hidden.others.empty() ? "an argument" : "another using-directive") + " finds: kpp finds " +
                              hidden.hiding + name + " too, which no file that this one's "
                              "translation unit reads declares. In a function's body the conversion writes `using " + hidden.scope + name +
                              ";` for it; here it has no place for one");
            continue;
          }
          if (const std::string space = besideLibrarys(name, i); !space.empty())
          {
            insert(t.offset, space);
            counts.add("bare calls of a function named as one of the library's, which an argument of std's finds too, qualified");
            continue;
          }
        }
        if (t.getKind() == TokenKind::Identifier && i + 2 < toks.size() && toks[i + 1].is(P::LParen) && toks[i + 2].is(P::RParen) &&
            (spelling(i) == "__builtin_LINE" || spelling(i) == "__builtin_FILE" || spelling(i) == "__builtin_COLUMN" || spelling(i) == "__builtin_FUNCTION"))
        {
          // Clang's and MSVC's source location built-ins. A parameter's default (`const uint32 InLine = __builtin_LINE()`,
          // Unreal's FSourceLocation): the call site's, kpp's `caller` (kovarex, 2026-11-22); anywhere else: this place's,
          // as __LINE__ (Unreal's UE_LOG records, `LOG_Static(L"...", __builtin_FILE(), __builtin_LINE(), nullptr)`).
          std::string name(spelling(i));
          bool parameterDefault = i > 0 && toks[i - 1].is(P::Assign) && i + 3 < toks.size() && (toks[i + 3].is(P::Comma) || toks[i + 3].is(P::RParen));
          std::string to;
          if (parameterDefault)
            to = name == "__builtin_LINE" ? "caller.line()" : name == "__builtin_FILE" ? "caller.file_name()" : name == "__builtin_COLUMN" ? "caller.column()" : "caller.function_name()";
          else if (name == "__builtin_LINE" || name == "__builtin_FILE")
            to = withFileAndLine(name == "__builtin_LINE" ? "__LINE__" : "__FILE__", t.offset);
          else if (name == "__builtin_FUNCTION" && functionNameAt(t.offset))
            to = withFileAndLine("__FUNCTION__", t.offset);
          if (!to.empty())
          {
            replace(t.offset, endOffset(i + 2) - t.offset, to);
            counts.add(parameterDefault ? "source location built-ins as a default: the caller's" : "source location built-ins: this place's");
            i += 2;
            continue;
          }
        }
        if (t.getKind() == TokenKind::Identifier &&
            (spelling(i) == "__FILE__" || spelling(i) == "__LINE__" || ((spelling(i) == "__FUNCTION__" || spelling(i) == "__func__") && functionNameAt(t.offset))))
        {
          // The preprocessor's file name and line: the literal values, since kpp has no preprocessor.
          replace(t.offset, endOffset(i) - t.offset, withFileAndLine(std::string(spelling(i)), t.offset));
          counts.add("__FILE__, __LINE__, __FUNCTION__ replaced");
          continue;
        }
        if (programs && cMathClassification(std::string(spelling(i))))
          keepBare(i);
        if (t.getKind() == TokenKind::Identifier && i + 1 < toks.size() && toks[i + 1].is(P::LParen) && !programs &&
            !(i > 0 && (toks[i - 1].is(P::Dot) || toks[i - 1].is(P::Arrow) || toks[i - 1].is(P::ColonColon) || toks[i - 1].getKind() == TokenKind::Identifier ||
                        toks[i - 1].is(Kw::int_) || toks[i - 1].is(Kw::float_) || toks[i - 1].is(Kw::double_) || toks[i - 1].is(Kw::long_))))
        {
          // `abs(x)` after <cmath>, written bare: the library's overloads, std::abs of a double. Bare in kpp it would
          // be C's alone once the bridge goes, abs(int) of the C import, with no error (design.md 16). C's call is C's
          // (sqrt of a float is the double function, not std::sqrt's float overload): bare (cMathArguments). Not where the
          // program declares a function of the name in a namespace around the call, which C++ calls (OpenTTD's
          // `template <typename T> constexpr T abs(const T a)`, of its OverflowSafeInt money: until 2026-12-02 written
          // std::abs, which takes none; cppinput bare_call_of_a_program_function_named_as_cmath), nor where C++ finds the
          // program's function of the name by an argument (argumentFoundFunction: until 2026-12-12 written std::, which
          // took the argument through its conversion silently; cppinput call_found_by_its_argument_stays_the_programs).
          if (!in.c && cMathWrittenStd().count(spelling(i)) && !shadowedAt(std::string(spelling(i)), t.offset, true) &&
              !programFunctionFoundAt(std::string(spelling(i)), t.offset))
          {
            if (argumentFoundFunction(std::string(spelling(i)), i))
            {
              counts.add("bare <cmath> calls of the program's function found by an argument left bare");
              continue;
            }
            if (leftToArguments(std::string(spelling(i)), i, "std::"))
              continue;
            insert(t.offset, "std::");
            counts.add("bare <cmath> calls written std::");
            continue;
          }
          // (`isnan(x)`: the last step writes the library's, cMathNames)
          if (const std::string name(spelling(i)); !in.c && cMathClassification(name))
          {
            if (shadowedAt(name, t.offset, true) || programFunctionFoundAt(name, t.offset) || argumentFoundFunction(name, i))
            {
              keepBare(i);
              continue;
            }
            if (leftToArguments(name, i, "std::"))
              continue;
          }
        }
        if (t.getKind() == TokenKind::Identifier && i + 2 < toks.size() && !programs && !foundInWrittenScope(i) &&
            !(i > 0 && toks[i - 1].getKind() == TokenKind::Identifier) && !shadowedAt(std::string(spelling(i)), t.offset, true))
        {
          // What C++ finds by its argument and kpp's std would too only for a class: `begin(cells)` of an array,
          // `get<Component>(chunk)` with its template arguments, `make_error_code(errc)` (design.md 16). With an argument:
          // a bare `begin()` is a member's. And where the program has no function of the name that the call finds
          // (nlohmann::json's `get<N>(std::declval<iteration_proxy_value<IteratorType>>())` calls detail::get).
          std::string name(spelling(i));
          bool call = toks[i + 1].is(P::LParen) && !toks[i + 2].is(P::RParen) && (name == "begin" || name == "end" || name == "make_error_code");
          bool getOf = name == "get" && toks[i + 1].is(P::Less);
          if ((call || getOf) && !programFunctionFoundAt(name, t.offset) && !argumentFoundFunction(name, i))
          {
            if (leftToArguments(name, i, "std::"))
              continue;
            insert(t.offset, "std::");
            counts.add("bare calls of the library's functions found by their argument written std::");
            continue;
          }
          // And any function that the library has under a name of its own, which kpp finds by no argument: `return
          // regex_match(path, reg);` of a std::regex (OpenColorIO), `back_inserter(solution)` of a std::vector (clipper),
          // called with no using-declaration. Named as the library has it, where the program declares nothing of the name
          // that the call finds and C has no function of it.
          if (!in.c && toks[i + 1].is(P::LParen) && !toks[i + 2].is(P::RParen) && name.find('_') != std::string::npos && !cStandardLibraryName(name))
            if (auto to = stdNames.find(name); to != stdNames.end() && to->second.size() > 5 && to->second.compare(0, 5, "std::") == 0 &&
                                               islower((unsigned char)to->second[5]) && !ownMacro(name) && !declaredNameAt(i) &&
                                               !classMemberNamedAt(name, t.offset) && !globalNamed(name) && !programFunctionFoundAt(name, t.offset) &&
                                               !argumentFoundFunction(name, i))
            {
              replace(t.offset, t.length, to->second);
              counts.add("bare calls of the library's functions found by their argument written std::");
              continue;
            }
        }
        if (t.getKind() == TokenKind::Identifier && i >= 2 && toks[i - 1].is(P::Tilde) && (toks[i - 2].is(P::Dot) || toks[i - 2].is(P::Arrow)) &&
            i + 1 < toks.size() && (toks[i + 1].is(P::LParen) || toks[i + 1].is(P::Less)))
        {
          // `value.~vector()`: the destructor of a std class, by the class's kpp name (std::string's by its template's
          // name too, `text.~basic_string()`, blenlib's linear allocator's test: until 2026-12-22 left as written).
          std::string name(spelling(i));
          auto it = stdNames.find(name == "basic_string" ? "string" : name);
          if (it != stdNames.end() && isupper((unsigned char)lastComponent(it->second)[0]))
          {
            replace(t.offset, endOffset(i) - t.offset, lastComponent(it->second));
            counts.add("std renamed");
          }
        }
        if (t.is(Kw::using_) && i + 4 < toks.size() && toks[i + 1].getKind() == TokenKind::Identifier && spelling(i + 1) != "std" &&
            toks[i + 2].is(P::ColonColon) && toks[i + 3].getKind() == TokenKind::Identifier && toks[i + 4].is(P::Semi))
        {
          // `using BaseClass::vector;` with `using BaseClass = std::vector<T, A>;` (Cycles' ccl::vector): the constructors
          // of the alias's std class by the class's name, which the library's class has under its kpp name: `using
          // BaseClass::Vector;`. The alias is the nearest declaration of its name before it in the file, `using BaseClass =
          // std::...` or `typedef std::... BaseClass;`. (Until 2026-12-15 kept as C++ wrote it, a name the class has no
          // member of, which kpp's check then let pass: ccl::vector inherited no constructor.)
          auto it = stdNames.find(std::string(spelling(i + 3)));
          auto aliasedStdName = [&]() -> std::string_view
          {
            std::string_view alias = spelling(i + 1);
            for (uint32_t k = i; k-- > 0;)
            {
              if (toks[k].is(Kw::using_) && k + 5 < i && spelling(k + 1) == alias && toks[k + 2].is(P::Assign))
              {
                uint32_t s = toks[k + 3].is(Kw::typename_) ? k + 4 : k + 3;
                return s + 2 < i && spelling(s) == "std" && toks[s + 1].is(P::ColonColon) ? spelling(s + 2) : std::string_view();
              }
              if (toks[k].is(P::Semi) && k > 0 && toks[k - 1].getKind() == TokenKind::Identifier && spelling(k - 1) == alias)
              {
                // (the statement's `typedef`, after an access specifier's `public:` too)
                uint32_t s = k - 1;
                while (s > 0 && !toks[s].is(Kw::typedef_) && !toks[s - 1].is(P::Semi) && !toks[s - 1].is(P::LBrace) && !toks[s - 1].is(P::RBrace))
                  --s;
                if (toks[s].is(Kw::typedef_))
                {
                  uint32_t q = toks[s + 1].is(Kw::typename_) ? s + 2 : s + 1;
                  return q + 2 < k && spelling(q) == "std" && toks[q + 1].is(P::ColonColon) ? spelling(q + 2) : std::string_view();
                }
              }
            }
            return {};
          };
          if (it != stdNames.end() && it->second.compare(0, 5, "std::") == 0 && isupper((unsigned char)lastComponent(it->second)[0]) &&
              aliasedStdName() == spelling(i + 3))
          {
            replace(toks[i + 3].offset, toks[i + 3].length, lastComponent(it->second));
            counts.add("std constructor name renamed");
          }
        }
        if (t.getKind() == TokenKind::Identifier && spelling(i) == "std" && i + 5 < toks.size() && toks[i + 1].is(P::ColonColon) &&
            spelling(i + 2) == "pair" && toks[i + 3].is(P::Less) && toks[i + 4].is(Kw::const_))
        {
          // `std::pair<const K, V>`, a map's entry as C++ spells it (AsteroidCollectorNavmesh's
          // `for (const std::pair<const ChunkPosition, std::unique_ptr<...>>& entry : records)`): a
          // kpp Map's entries are Pair<K, V> (docs/stdlib/map.md), so the key's const goes. A const
          // that belongs to a pointer's or a reference's target (`std::pair<const T*, float>`) stays.
          uint32_t k = i + 5;
          for (int depth = 0; k < toks.size(); ++k)
          {
            if (toks[k].is(P::Less) || toks[k].is(P::LParen))
              ++depth;
            else if (toks[k].is(P::Greater) || toks[k].is(P::RParen))
              --depth;
            else if (toks[k].is(P::Shr))
              depth -= 2;
            if (depth < 0 || (depth == 0 && (toks[k].is(P::Comma) || toks[k].is(P::Semi))))
              break;
          }
          if (k < toks.size() && toks[k].is(P::Comma) && !(toks[k - 1].is(P::Star) || toks[k - 1].is(P::Amp) || toks[k - 1].is(P::AndAnd)))
          {
            remove(toks[i + 4].offset, toks[i + 5].offset - toks[i + 4].offset);
            counts.add("const keys of map entries dropped");
          }
        }
        // {fmt}'s memory buffer and the output iterator that appends to it (Blender's `fmt::memory_buffer buf;
        // fmt::format_to(fmt::appender(buf), ...)`, dna_genfile.cc's `fmt::appender dst{buf};`, dupli_persistent_id.cc's
        // `fmt::basic_memory_buffer<char, 64> buf;`): a String and its std::BackInsertIterator, std::formatTo's output
        // (design.md 14), whose characters data() and size() read as a buffer's.
        if (!in.c && t.getKind() == TokenKind::Identifier && spelling(i) == "fmt" && i + 2 < toks.size() && toks[i + 1].is(P::ColonColon) &&
            !(i > 0 && (toks[i - 1].is(P::ColonColon) || toks[i - 1].is(P::Dot) || toks[i - 1].is(P::Arrow))))
        {
          std::string_view name = spelling(i + 2);
          uint32_t last = i + 2;
          // The run-time format's types (docs/stdlib/text.md, Run-time formats): the error it throws, and the text a
          // format is where a function takes one chosen at run time (Blender's Format String node's
          // `format_with_fmt(const fmt::runtime_format_string<> format, ...)`), its template arguments with it.
          if (name == "format_error" || name == "runtime_format_string")
          {
            if (name == "runtime_format_string" && i + 3 < toks.size() && toks[i + 3].is(P::Less))
            {
              for (last = i + 4; last < toks.size() && !toks[last].is(P::Greater) && !toks[last].is(P::Semi); ++last)
                ;
              if (last >= toks.size() || !toks[last].is(P::Greater))
                last = i + 2;
            }
            replace(t.offset, endOffset(last) - t.offset, name == "format_error" ? "std::FormatError" : "std::StringView");
            counts.add(name == "format_error" ? "fmt::format_error written std::FormatError" : "fmt::runtime_format_string written std::StringView");
            i = last;
            continue;
          }
          if (name == "basic_memory_buffer" && i + 5 < toks.size() && toks[i + 3].is(P::Less) && toks[i + 4].is(Kw::char_))
          {
            // (its arguments go with it: a String keeps a short text in place)
            for (last = i + 5; last < toks.size() && !toks[last].is(P::Greater) && !toks[last].is(P::Semi); ++last)
              ;
            if (last >= toks.size() || !toks[last].is(P::Greater))
              last = i + 2;
          }
          if (name == "memory_buffer" || name == "appender" || (name == "basic_memory_buffer" && last > i + 2))
          {
            replace(t.offset, endOffset(last) - t.offset, name == "appender" ? "std::BackInsertIterator<std::String>" : "std::String");
            counts.add(name == "appender" ? "fmt::appender written std::BackInsertIterator<std::String>" : "fmt::memory_buffer written std::String");
            i = last;
            continue;
          }
        }
        if (std::string found = namespaceAsTranslationUnitFinds(i); !found.empty())
        {
          replace(t.offset, endOffset(i) - t.offset, found);
          counts.add("namespaces kpp finds elsewhere in the whole program written as C++'s translation unit finds them");
          continue;
        }
        // A qualified name that C++ finds through a using-directive of its namespace that this file writes and the
        // conversion removes, written with the directive's namespace (removedDirectiveFindsQualified); not one that a
        // header's `using std::NAME;` in the namespace makes the library's (stdFoundQualified, below).
        if (uint32_t named = 0; !declarationTypeQualifiers.count(i))
          if (std::string found = removedDirectiveFindsQualified(i, named); !found.empty() && stdFoundQualified(i) == UINT32_MAX)
          {
            replace(t.offset, toks[named].offset - t.offset, found);
            counts.add("qualified names that a removed using-directive of their namespace finds written with its namespace");
            i = named - 1;
            continue;
          }
        if (!leakedRanges.empty() && t.getKind() == TokenKind::Identifier && nameExprTokens.count(i) &&
            !foundInWrittenScope(i) &&
            !(i + 1 < toks.size() && toks[i + 1].is(P::ColonColon)) && !memberAccessAt(i) && !offsetofMemberAt(i))
        {
          // A name in an expression (a call's, a value's: the parse's names, not a declaration's, nor one in code the parse
          // did not read) that a header's using-directive finds in kpp, where this file's translation units never read the
          // header: written as C++ finds it (leakedDirectiveFinding). Not a call of a function of the program that C++
          // finds by an argument (argumentFoundFunction), which kpp finds by it too, nor one where an argument may find in
          // C++ what the directive finds in kpp (besideAnothers), nor a name C++ finds as the library's through a `using
          // namespace std;` or a header's `using std::NAME;` (stdFoundBare, below).
          std::string name(spelling(i));
          if (std::string to = besideAnothers ? std::string() : leakedDirectiveFinding(name, t.offset);
              !to.empty() && !argumentFoundFunction(name, i) && !stdFoundBare(i))
          {
            if (to == "?")
              counts.add("names a header's using-directive finds where the file's translation units do not read it, left as written: "
                         "what C++ finds there the conversion does not know");
            else
            {
              if (to.size() >= 2 && to.compare(to.size() - 2, 2, "::") == 0)
                insert(t.offset, to);
              else
                replace(t.offset, t.length, to);
              counts.add("names a header's using-directive finds where the file's translation units do not read it written as C++ finds them");
              continue;
            }
          }
        }
        // `cxx::source_location::current()` through an alias of std::source_location (toml11's `using source_location =
        // std::source_location;`): the caller's location, as of std's name below. Until 2026-12-22 left as written, a function
        // that kpp's CallerLocation does not have: "a call that did not resolve".
        if (uint32_t last = aliasedCallerLocation(i); last != UINT32_MAX)
        {
          replace(t.offset, endOffset(last) - t.offset, "caller");
          counts.add("source_location::current() to caller");
          i = last;
          continue;
        }
        if (t.getKind() == TokenKind::Identifier && !ownStdSpecializations.empty())
          if (std::string own = ownStdClassNameAt(i); !own.empty())
          {
            replace(t.offset, t.length, own);
            counts.add("own names of the program's specializations in its namespace std written as the library's class");
            continue;
          }
        // `std::NAME`, or a bare NAME that C++ finds as the library's (stdFoundBare: after `using namespace std;`, a
        // header's `using std::string;`), or one qualified with a namespace whose header's using-declaration or directive
        // makes it the library's (stdFoundQualified: toml11's `cxx::enable_if_t`), which is converted as if `std::` were
        // written: n is the name's token, i the first one written (the `std`, the qualifier's first name, or the name).
        bool qualifiedStd = t.getKind() == TokenKind::Identifier && spelling(i) == "std" && toks[i + 1].is(P::ColonColon) &&
                            toks[i + 2].getKind() == TokenKind::Identifier;
        uint32_t qualifiedOther = qualifiedStd ? UINT32_MAX : stdFoundQualified(i);
        if (qualifiedStd || qualifiedOther != UINT32_MAX || (!programs && stdFoundBare(i)) || streamBaseNameAt(i))
        {
          const uint32_t n = qualifiedStd ? i + 2 : qualifiedOther != UINT32_MAX ? qualifiedOther : i;
          std::string name(spelling(n));
          // (a call that may find a function of the program by an argument beside the library's: leftToArguments)
          if (auto known = n == i && !cRemoveAt(n) ? stdNames.find(name) : stdNames.end(); known != stdNames.end())
            if (const std::string scope = scopeBefore(known->second, name); !scope.empty() && leftToArguments(name, i, scope))
              continue;
          if (qualifiedOther != UINT32_MAX)
            counts.add("std names qualified with a namespace whose header's using-declaration or directive finds them converted as the library's");
          else if (!qualifiedStd && streamBaseNameAt(i))
            counts.add("bare ios_base in classes derived from a stream of the library converted as the library's");
          else if (!qualifiedStd)
            counts.add("bare std names a using-directive or a header's using-declaration finds converted as the library's");
          if (qualifiedOther != UINT32_MAX && fromGlobalNamespace(i))
            remove(toks[i - 1].offset, toks[i - 1].length);
          if (qualifiedStd && variants && !variants->all.empty() && (name == "get" || name == "holds_alternative" || name == "get_if" || name == "visit"))
            recordVariantUse(name, i);
          if (name == "source_location" && n + 4 < toks.size() && toks[n + 1].is(P::ColonColon) && spelling(n + 2) == "current" &&
              toks[n + 3].is(P::LParen) && toks[n + 4].is(P::RParen))
          {
            // `std::source_location loc = std::source_location::current()` as a default argument:
            // kpp's caller location, which the compiler fills at each call (design.md section 7).
            replace(t.offset, endOffset(n + 4) - t.offset, "caller");
            counts.add("source_location::current() to caller");
            i = n + 4;
            continue;
          }
          if (auto pipe = reversePipes.find(i); qualifiedStd && pipe != reversePipes.end())
          {
            // C++'s `range | std::views::reverse`: std::views::reverse is an object, its range adaptor closure, which `|`
            // applies to the range on its left; the library's reverseView is a function and has no `|` form
            // (docs/stdlib/views.md), so the range is its argument, `std::reverseView(range)` (Blender's `for (Button &but
            // : block.buttons() | std::views::reverse)`). The opening goes before whatever the range's first token is
            // written as; the closing replaces the `|` and the name, with the space before the `|`.
            const ReversePipe& r = pipe->second;
            insertBefore(toks[r.rangeFirst].offset, "std::reverseView(");
            uint32_t from = endOffset(r.pipe - 1);
            if (text.substr(from, toks[r.pipe].offset - from).find_first_not_of(" \t") != std::string::npos)
              from = toks[r.pipe].offset;
            replace(from, endOffset(r.last) - from, ")");
            counts.add("`range | std::views::reverse` written std::reverseView(range)");
            i = r.last;
            continue;
          }
          if ((name == "views" || name == "ranges") && n + 2 < toks.size() && toks[n + 1].is(P::ColonColon) && toks[n + 2].getKind() == TokenKind::Identifier)
          {
            // A view's class that C++ writes out with its template arguments (Blender's Block::buttons() returns
            // `std::ranges::transform_view<std::ranges::ref_view<const Vector<std::unique_ptr<Button>>>, Button
            // &(*)(const std::unique_ptr<Button> &)>`) is the library's class of the view, whose range is the container
            // itself where C++ names a ref_view of it (unwrapRefViewArgument). Until 2026-12-15 it stayed as written,
            // "'ranges' is not declared", and Blender's loops over buttons() were checked against no type. Without
            // template arguments, the class's name constructs its view, `std::ranges::take_view(range, 3)`: the
            // library's function of the view (viewNames).
            static const std::map<std::string, std::string> viewClasses = {
              {"transform_view", "std::TransformView"}, {"take_view", "std::TakeView"}, {"drop_view", "std::DropView"},
              {"filter_view", "std::FilterView"}, {"reverse_view", "std::ReverseView"}};
            auto c = viewClasses.end();
            if (name == "ranges" && n + 3 < toks.size() && toks[n + 3].is(P::Less))
              c = viewClasses.find(std::string(spelling(n + 2)));
            if (c != viewClasses.end())
            {
              replace(t.offset, endOffset(n + 2) - t.offset, c->second);
              counts.add("std::ranges view classes written as the library's");
              uint32_t unwrapped = unwrapRefViewArgument(n + 4);
              if (unwrapped != UINT32_MAX)
                counts.add("std::ranges::ref_view of a view class's container written as the container");
              i = unwrapped != UINT32_MAX ? unwrapped : n + 3;
              continue;
            }
            // std::views and std::ranges::subrange are the library's views, and std::ranges::view_interface and
            // viewable_range what a program's own view derives from and takes (Views.kpp, docs/stdlib/views.md);
            // std::ranges' algorithms over a whole range, their results and dangling are the library's std::ranges
            // (Ranges.kpp, algorithms.md), in its names: as in C++, argument-dependent lookup does not find them, so
            // that a program's own find(v, x) or distance(path) stays the program's; a projection stays the last
            // argument, as the library takes it. Its range access is std's.
            static const std::map<std::string, std::string> viewNames = {
              {"views::iota", "std::iotaView"}, {"views::transform", "std::transformView"}, {"views::reverse", "std::reverseView"},
              {"views::take", "std::takeView"}, {"views::drop", "std::dropView"}, {"views::filter", "std::filterView"},
              {"ranges::reverse_view", "std::reverseView"}, {"ranges::transform_view", "std::transformView"},
              {"ranges::take_view", "std::takeView"}, {"ranges::drop_view", "std::dropView"}, {"ranges::filter_view", "std::filterView"},
              {"ranges::subrange", "std::Subrange"}, {"ranges::find", "std::ranges::find"}, {"ranges::find_if", "std::ranges::findIf"},
              {"ranges::find_if_not", "std::ranges::findIfNot"}, {"ranges::count", "std::ranges::count"},
              {"ranges::count_if", "std::ranges::countIf"}, {"ranges::all_of", "std::ranges::allOf"}, {"ranges::any_of", "std::ranges::anyOf"},
              {"ranges::none_of", "std::ranges::noneOf"}, {"ranges::for_each", "std::ranges::forEach"},
              {"ranges::min_element", "std::ranges::minElement"}, {"ranges::max_element", "std::ranges::maxElement"},
              {"ranges::minmax", "std::ranges::minmax"}, {"ranges::equal", "std::ranges::equal"},
              {"ranges::lexicographical_compare", "std::ranges::lexicographicalCompare"},
              {"ranges::lower_bound", "std::ranges::lowerBound"}, {"ranges::upper_bound", "std::ranges::upperBound"},
              {"ranges::equal_range", "std::ranges::equalRange"}, {"ranges::binary_search", "std::ranges::binarySearch"},
              {"ranges::sort", "std::ranges::sort"}, {"ranges::stable_sort", "std::ranges::stableSort"}, {"ranges::reverse", "std::ranges::reverse"},
              {"ranges::fill", "std::ranges::fill"}, {"ranges::replace", "std::ranges::replace"}, {"ranges::replace_if", "std::ranges::replaceIf"},
              {"ranges::copy", "std::ranges::copy"}, {"ranges::copy_if", "std::ranges::copyIf"}, {"ranges::transform", "std::ranges::transform"},
              {"ranges::distance", "std::ranges::distance"}, {"ranges::next", "std::ranges::next"}, {"ranges::begin", "std::begin"},
              {"ranges::end", "std::end"}, {"ranges::size", "std::size"}, {"ranges::empty", "std::empty"}, {"ranges::data", "std::data"},
              {"ranges::dangling", "std::ranges::Dangling"}, {"ranges::in_out_result", "std::ranges::InOutResult"},
              {"ranges::in_fun_result", "std::ranges::InFunResult"}, {"ranges::min_max_result", "std::ranges::MinMaxResult"},
              {"ranges::view_interface", "std::ViewInterface"}, {"ranges::viewable_range", "std::ViewableRange"}};
            auto v = viewNames.find(name + "::" + std::string(spelling(n + 2)));
            if (v != viewNames.end())
            {
              replace(t.offset, endOffset(n + 2) - t.offset, v->second);
              bool view = name == "views" || v->second == "std::Subrange" || v->second == "std::reverseView" || v->second == "std::transformView" ||
                          v->second == "std::takeView" || v->second == "std::dropView" || v->second == "std::filterView" ||
                          v->second == "std::ViewInterface" || v->second == "std::ViewableRange";
              counts.add(view ? "std::views renamed" : "std::ranges algorithms renamed");
              i = n + 2;
              continue;
            }
            counts.add("std::" + name + "::" + std::string(spelling(n + 2)) + " (no mapping)");
          }
          if (name == "locale" && n + 11 < toks.size() && toks[n + 1].is(P::ColonColon) && spelling(n + 2) == "global" && toks[n + 3].is(P::LParen) &&
              spelling(n + 4) == "std" && spelling(n + 6) == "locale" && spelling(n + 8) == "classic" && toks[n + 9].is(P::LParen) &&
              toks[n + 10].is(P::RParen) && toks[n + 11].is(P::RParen) && n + 12 < toks.size() && toks[n + 12].is(P::Semi))
          {
            // `std::locale::global(std::locale::classic());` (Main.cpp): the library's text conversion is
            // the classic ("C") locale's always, so making it the global one changes nothing.
            replace(t.offset, endOffset(n + 12) - t.offset, "/* std::locale::global(std::locale::classic()): kpp converts text as the classic locale */");
            counts.add("std::locale::global(classic) removed");
            i = n + 12;
            continue;
          }
          if ((name == "in_place_type_t" || name == "in_place_type") && n + 1 < toks.size() && toks[n + 1].is(P::Less) &&
              !(i > 1 && (toks[i - 1].is(P::LParen) || toks[i - 1].is(P::LBrace)) && toks[i - 2].getKind() == TokenKind::Identifier &&
                isVariantUnionName(spelling(i - 2))))
          {
            // (the `>` that closes its argument, or the `>>` that closes it and the argument's own last list)
            uint32_t j = n + 2;
            for (int depth = 0; j < toks.size(); ++j)
            {
              if (toks[j].is(P::Less))
                ++depth;
              else if (toks[j].is(P::Greater) && depth-- == 0)
                break;
              else if (toks[j].is(P::Shr) && (depth -= 2) < 0)
              {
                if (depth < -1)
                  j = uint32_t(toks.size());
                break;
              }
              else if (toks[j].is(P::Semi) || toks[j].getKind() == TokenKind::End)
                break;
            }
            bool closed = j < toks.size() && (toks[j].is(P::Greater) || toks[j].is(P::Shr));
            // std::in_place_type_t<T> is the tag's value only where `()` or `{}` follow it; elsewhere it is the tag's type,
            // a parameter's (BLI_any.hh's `explicit Any(std::in_place_type_t<T> /*tag*/, Args &&...args)`), which the
            // library names std::InPlaceType<T> (until 2026-12-14 the construction below took that parameter list for a
            // call's arguments, and wrote `Any(T(Args &&...args))`, a parse error).
            uint32_t after = j + 1;
            bool value = name == "in_place_type";
            if (closed && !value && after + 1 < toks.size() &&
                ((toks[after].is(P::LParen) && toks[after + 1].is(P::RParen)) || (toks[after].is(P::LBrace) && toks[after + 1].is(P::RBrace))))
            {
              value = true;
              after += 2;
            }
            if (closed && value)
            {
              // What takes the tag: the name before the `(` or `{` that it opens, a function's, a class's or an alias's,
              // or where they initialize a variable, the type before the variable's name (`Box b(std::in_place_type<T>,
              // 1)`), past its template arguments.
              bool opens = i > 1 && (toks[i - 1].is(P::LParen) || toks[i - 1].is(P::LBrace));
              std::string_view taker;
              if (opens)
              {
                uint32_t k = i - 2;
                if (toks[k].getKind() == TokenKind::Identifier && k > 0 &&
                    (toks[k - 1].getKind() == TokenKind::Identifier || toks[k - 1].is(P::Greater) || toks[k - 1].is(P::Shr)))
                  --k;
                if (toks[k].is(P::Greater) || toks[k].is(P::Shr))
                {
                  for (int depth = 0; k > 0; --k)
                    if (toks[k].is(P::Greater) || toks[k].is(P::Shr))
                      depth += toks[k].is(P::Shr) ? 2 : 1;
                    else if (toks[k].is(P::Less) && --depth == 0)
                    {
                      --k;
                      break;
                    }
                }
                if (toks[k].getKind() == TokenKind::Identifier)
                  taker = spelling(k);
              }
              bool takesTag = !taker.empty() && variants && variants->inPlaceClasses.count(std::string(taker));
              uint32_t close = opens && toks[i - 1].is(P::LParen) ? closingParenToken(i - 1) : UINT32_MAX;
              if (!takesTag && close != UINT32_MAX && after <= close && (toks[after].is(P::Comma) || after == close))
              {
                // `f(std::in_place_type_t<T>(), a, b)`, a std::variant built in place as its alternative T
                // (DrawCommandBatch's batches.emplace_back): the alternative's own constructor, `f(T(a, b))`, which sets
                // the typed union's alternative from the value. (Not in a construction of the variant itself,
                // `V(std::in_place_type<T>, a)`, which variantConstruction writes `V(V::T, a)`, nor in a call of what
                // takes the tag itself, below.) An alternative that is a pointer or const, which C++'s grammar does not
                // take before parentheses, is a cast of its one argument: FN_multi_function_params.hh's
                // `append_unchecked_as(std::in_place_type<const GVVectorArray *>, &ref)` (until 2026-12-14 `const
                // GVVectorArray *(&ref)`, a parse error).
                uint32_t typeEnd = toks[j].is(P::Shr) ? toks[j].offset + 1 : toks[j].offset; // (a `>>`'s first `>` is the argument's)
                bool cast = false;
                for (uint32_t k = n + 2, depth = 0; k < j && after < close; ++k)
                  if (toks[k].is(P::Less))
                    ++depth;
                  else if (toks[k].is(P::Greater) && depth > 0)
                    --depth;
                  else if (toks[k].is(P::Shr) && depth > 0)
                    depth -= std::min(depth, 2u);
                  else if (depth == 0 && (toks[k].is(P::Star) || toks[k].is(P::Amp) || toks[k].is(P::AndAnd) || toks[k].is(Kw::const_) ||
                                          toks[k].is(Kw::volatile_)))
                    cast = true;
                if (cast && after < close && argumentRanges(after + 1).size() > 1)
                  cast = false; // (more than one argument: C++ refuses it, and so does kpp what is written below)
                if (cast)
                {
                  replace(t.offset, endOffset(n + 1) - t.offset, "static_cast<");
                  replace(typeEnd + 1, toks[after + 1].offset - (typeEnd + 1), "(");
                  insert(toks[close].offset, ")");
                  counts.add("std::in_place_type of a pointer or const alternative to a cast of its argument");
                  i = j;
                  continue;
                }
                remove(t.offset, endOffset(n + 1) - t.offset); // `std::in_place_type_t<`
                if (after == close)
                  replace(typeEnd, toks[close].offset - typeEnd, "()");
                else
                {
                  replace(typeEnd, toks[after + 1].offset - typeEnd, "(");
                  insert(toks[close].offset, ")");
                }
                counts.add("std::in_place_type to the alternative's constructor");
                i = j;
                continue;
              }
              // The tag itself, the value std::InPlaceType<T>(), where what is called takes it (BLI_any.hh's `Any(T &&value)
              // : Any(std::in_place_type<T>, std::forward<T>(value))`, its `new (this) Any(std::in_place_type<DecayT>,
              // ...)`, BLI_task.hh's `ReduceValue(std::in_place_type<Value>, identity)`, ED_anim_filter's
              // `ChannelArenaMaybeOwner{std::in_place_type<ChannelArena>, std::move(arena)}`), and wherever else the
              // construction above does not take it. Until 2026-12-14 that construction took a class's tag too:
              // `Any(T(std::forward<T>(value)))`, which in Any(T &&value) itself is a call of Any(T &&value), and the
              // tag stayed elsewhere, "'std::in_place_type' is not declared".
              replace(t.offset, endOffset(n) - t.offset, "std::InPlaceType");
              if (name == "in_place_type")
                insert(endOffset(j), "()");
              counts.add("std::in_place_type where what is called takes the tag written std::InPlaceType<T>()");
              i = n; // (its template argument's tokens are converted as written)
              continue;
            }
          }
          if (n + 2 < toks.size() && toks[n + 1].is(P::ColonColon) && spelling(n + 2) == "traits_type" && isTextClassOfStd(name))
          {
            // The characters' traits by a stream's or a string's name, `file.peek() == std::ifstream::traits_type::eof()`:
            // the library's CharTraits (until 2026-12-29 "std::InStream has no member 'traits_type'").
            replace(t.offset, endOffset(n + 2) - t.offset, name[0] == 'w' ? "std::CharTraits<wchar_t>" : "std::CharTraits<char>");
            counts.add("traits_type of a stream or a string written std::CharTraits");
            i = n + 2;
            continue;
          }
          if (name == "thread" && n + 2 < toks.size() && toks[n + 1].is(P::ColonColon) && spelling(n + 2) == "hardware_concurrency")
          {
            // A static member whose library name differs: std::thread::hardware_concurrency().
            replace(t.offset, endOffset(n + 2) - t.offset, "std::Thread::hardwareConcurrency");
            counts.add("std static member renamed");
            i = n + 2;
            continue;
          }
          if ((name == "basic_string" || name == "basic_string_view") && n + 3 < toks.size() && toks[n + 1].is(P::Less))
          {
            // The string class template of char's or wchar_t's, `std::basic_string<char>` (and with `std::char_traits<char>`,
            // `std::allocator<char>`, as std::string is it): the library's String, WString and their views. A macro that is
            // the character type is it (pugixml's `typedef std::basic_string<PUGIXML_CHAR, std::char_traits<PUGIXML_CHAR>,
            // std::allocator<PUGIXML_CHAR> > string_t;`). Another character type's, traits or an allocator that is a
            // template's parameter keeps its `std::`, an error that names it.
            auto character = [&](uint32_t k) -> std::string_view
            {
              if (k >= toks.size())
                return {};
              if (toks[k].getKind() == TokenKind::Identifier)
                if (const std::string* body = objectMacroUseAt(std::string(spelling(k)), toks[k].offset))
                  return *body == "char" ? "char" : *body == "wchar_t" ? "wchar_t" : std::string_view();
              return toks[k].is(Kw::char_) ? "char" : toks[k].is(Kw::wchar_t_) ? "wchar_t" : std::string_view();
            };
            std::string_view of = character(n + 2);
            // (past `, std::NAME<C>` at k: the token after it, with half, the first `>` of a `>>` alone, set where that
            // `>>` closes the outer template too; 0 where something else stands there)
            bool half = false;
            auto argumentEnd = [&](uint32_t k, std::string_view argument) -> uint32_t
            {
              if (k + 6 >= toks.size() || !toks[k].is(P::Comma) || spelling(k + 1) != "std" || !toks[k + 2].is(P::ColonColon) ||
                  spelling(k + 3) != argument || !toks[k + 4].is(P::Less) || character(k + 5) != of)
                return 0;
              half = toks[k + 6].is(P::Shr);
              return toks[k + 6].is(P::Greater) ? k + 7 : half ? k + 6 : 0;
            };
            uint32_t close = of.empty() ? 0 : n + 3;
            if (close && toks[close].is(P::Comma))
              close = argumentEnd(close, "char_traits");
            if (close && !half && toks[close].is(P::Comma) && name == "basic_string")
              close = argumentEnd(close, "allocator");
            if (close && close < toks.size() && (toks[close].is(P::Greater) || toks[close].is(P::Shr)))
            {
              // (a `>>` whose second `>` closes the template around it keeps that one)
              bool both = toks[close].is(P::Greater) || half;
              std::string written = std::string("std::") + (of == "char" ? "" : "W") + (name == "basic_string" ? "String" : "StringView");
              replace(t.offset, (both ? endOffset(close) : toks[close].offset + 1) - t.offset, written);
              counts.add("std string class templates of char and wchar_t written as the library's strings");
              i = close;
              continue;
            }
          }
          if (name.compare(0, 6, "basic_") == 0 && n + 3 < toks.size() && toks[n + 1].is(P::Less) && toks[n + 2].is(Kw::char_))
          {
            // A stream class template of char's, `std::basic_ostream<char>` (and `<char, std::char_traits<char>>`): the
            // library's stream of it (docs/stdlib/streams.md). Another character type's (`basic_ostream<CharT>`,
            // `basic_ostream<wchar_t>`) keeps its `std::`: kpp has no wide streams, and that stays an error naming it.
            static const std::map<std::string_view, std::string_view> charStreams = {
              {"basic_ios", "std::Ios"}, {"basic_istream", "std::InStream"}, {"basic_ostream", "std::OutStream"},
              {"basic_iostream", "std::IoStream"}, {"basic_stringstream", "std::StringStream"},
              {"basic_istringstream", "std::InStringStream"}, {"basic_ostringstream", "std::OutStringStream"},
              {"basic_ifstream", "std::InFileStream"}, {"basic_ofstream", "std::OutFileStream"}, {"basic_fstream", "std::FileStream"}};
            auto stream = charStreams.find(name);
            // (the token that closes the arguments: `>` after char, or the traits' `>>` or `> >`)
            uint32_t close = UINT32_MAX;
            if (toks[n + 3].is(P::Greater))
              close = n + 3;
            else if (n + 10 < toks.size() && toks[n + 3].is(P::Comma) && spelling(n + 4) == "std" && toks[n + 5].is(P::ColonColon) &&
                     spelling(n + 6) == "char_traits" && toks[n + 7].is(P::Less) && toks[n + 8].is(Kw::char_))
            {
              if (toks[n + 9].is(P::Shr))
                close = n + 9;
              else if (toks[n + 9].is(P::Greater) && toks[n + 10].is(P::Greater))
                close = n + 10;
            }
            if (stream != charStreams.end() && close != UINT32_MAX)
            {
              replace(t.offset, endOffset(close) - t.offset, std::string(stream->second));
              counts.add("std stream class templates of char written as the library's streams");
              i = close;
              continue;
            }
          }
          if (name == "regex_constants" && n + 2 < toks.size() && toks[n + 1].is(P::ColonColon))
          {
            // std::regex_constants' types, in the library's names (Regex.kpp, docs/stdlib/regex.md); its constants keep
            // theirs, in std::regexConstants (stdNames).
            static const std::map<std::string_view, std::string_view> regexTypes = {
              {"syntax_option_type", "SyntaxOptionType"}, {"match_flag_type", "MatchFlagType"}, {"error_type", "ErrorType"}};
            auto r = regexTypes.find(spelling(n + 2));
            if (r != regexTypes.end())
            {
              replace(t.offset, endOffset(n + 2) - t.offset, "std::regexConstants::" + std::string(r->second));
              counts.add("std::regex_constants types renamed");
              i = n + 2;
              continue;
            }
          }
          if (name == "chrono" && n + 2 < toks.size() && toks[n + 1].is(P::ColonColon) && toks[n + 2].getKind() == TokenKind::Identifier)
          {
            auto c = chronoNames().find(spelling(n + 2));
            if (c != chronoNames().end())
            {
              replace(t.offset, endOffset(n + 2) - t.offset, "std::" + c->second);
              counts.add("std::chrono renamed");
              i = n + 2;
              continue;
            }
            counts.add("std::chrono::" + std::string(spelling(n + 2)) + " (no mapping)");
          }
          if (cRemoveAt(n))
          {
            // `std::remove(path)`: C's remove, which kpp's library declares as C's (clib/CStdio.kpp), `::remove` where a
            // nearer declaration of the name would be found (until 2026-12-22 bare there too: `bool remove(const std::string&
            // path) { return std::remove(path.c_str()) == 0; }` in a namespace called itself without an end, silently).
            const std::string to = shadowedAt(name, t.offset) || stdUsingHoldsAt(name, t.offset) ? "::remove" : "remove";
            replace(t.offset, endOffset(n) - t.offset, to);
            counts.add("std::remove of one argument written as C's remove");
            i = n;
            continue;
          }
          auto it = stdNames.find(name);
          // (A name stdNames has not keeps its `std::`, unless it is C's (cStandardLibraryName): written bare, it took a
          // declaration of the program's own of that name, SILENTLY (abseil's std::make_unsigned beside its own; cppinput
          // an_unmapped_std_name_keeps_its_std).)
          std::string to = it != stdNames.end() ? it->second : cStandardLibraryName(name) ? name : "std::" + name;
          static const std::map<std::string, size_t> containerArguments = {
            {"vector", 1}, {"deque", 1}, {"list", 1}, {"forward_list", 1}, {"set", 2}, {"multiset", 2}, {"map", 3}, {"multimap", 3},
            {"unordered_set", 3}, {"unordered_multiset", 3}, {"unordered_map", 4}, {"unordered_multimap", 4}};
          auto ca = containerArguments.find(name);
          if (ca != containerArguments.end() && n + 1 < toks.size() && toks[n + 1].is(P::Less))
          {
            // `std::vector<T, Allocate>`: the library's containers have no allocator parameter, so the
            // argument goes (CommonUtil's eraseIf overloads); a template parameter used only there
            // goes from its template header too (dropAllocatorParameters).
            std::vector<std::pair<uint32_t, uint32_t>> args; // token ranges of the arguments
            uint32_t j = n + 2, argStart = j;
            uint32_t close = UINT32_MAX; // offset of the `>` that closes the container's arguments
            int angle = 0, paren = 0;
            for (; j < toks.size(); ++j)
            {
              if (toks[j].is(P::LParen))
                ++paren;
              else if (toks[j].is(P::RParen))
              {
                if (--paren < 0)
                  break;
              }
              else if (paren > 0)
                continue;
              else if (toks[j].is(P::Less))
                ++angle;
              else if (toks[j].is(P::Greater) || toks[j].is(P::Shr))
              {
                // `>>` one level in closes the last argument's own arguments and then the container's.
                if (angle == 0 || (angle == 1 && toks[j].is(P::Shr)))
                {
                  close = toks[j].offset + angle;
                  break;
                }
                angle -= toks[j].is(P::Shr) ? 2 : 1;
              }
              else if (toks[j].is(P::Comma) && angle == 0)
              {
                args.push_back({argStart, j});
                argStart = j + 1;
              }
              else if (toks[j].is(P::Semi) || toks[j].is(P::LBrace) || toks[j].getKind() == TokenKind::End)
                break;
            }
            if (close != UINT32_MAX)
            {
              args.push_back({argStart, j});
              if (args.size() > ca->second)
              {
                // From the end of the last argument kept to the closing `>` (the first of a `>>`).
                uint32_t from = endOffset(args[ca->second - 1].second - 1);
                remove(from, close - from);
                for (size_t a = ca->second; a < args.size(); ++a)
                  for (uint32_t k = args[a].first; k < args[a].second; ++k)
                    if (toks[k].getKind() == TokenKind::Identifier)
                      droppedAllocators[toks[k].offset] = std::string(spelling(k));
                counts.add("allocator arguments dropped");
              }
            }
          }
          if ((name == "unique_ptr" || name == "make_unique" || name == "make_unique_for_overwrite") && n + 1 < toks.size() && toks[n + 1].is(P::Less))
          {
            // `unique_ptr<T[]>`, `make_unique<T[]>(n)` and `make_unique_for_overwrite<T[]>(n)`: the
            // array form is its own class.
            uint32_t j = n + 2;
            int depth = 0;
            for (; j < toks.size(); ++j)
            {
              if (toks[j].is(P::Less))
                ++depth;
              else if (toks[j].is(P::Greater) || toks[j].is(P::Shr))
              {
                if (depth == 0)
                  break;
                depth -= toks[j].is(P::Shr) ? 2 : 1;
                if (depth < 0)
                  break;
              }
              else if (toks[j].is(P::Semi) || toks[j].getKind() == TokenKind::End)
                break;
            }
            if (j < toks.size() && j >= n + 4 && toks[j - 1].is(P::RBracket) && toks[j - 2].is(P::LBracket))
            {
              to = name == "unique_ptr" ? "std::UniqueArray" : name == "make_unique" ? "std::makeUniqueArray" : "std::makeUniqueArrayForOverwrite";
              remove(toks[j - 2].offset, endOffset(j - 1) - toks[j - 2].offset);
              counts.add("unique_ptr<T[]> to UniqueArray");
            }
          }
          auto variable = stdNames.find(name + "_v");
          auto alias = stdNames.find(name + "_t");
          if (alias != stdNames.end() && n + 1 < toks.size() && toks[n + 1].is(P::Less))
          {
            // `std::make_unsigned<T>::type`: the trait's type, which is the library's MakeUnsigned<T>
            // (what std::make_unsigned_t<T> converts to). `std::conditional<sizeof(A) < sizeof(B), A, B>::type` too, whose
            // `::type` stayed until 2026-12-22, a member of the type itself (Eigen, TBB).
            uint32_t j = templateArgumentsEnd(n + 1);
            if (j != UINT32_MAX && j + 2 < toks.size() && toks[j + 1].is(P::ColonColon) && spelling(j + 2) == "type")
            {
              to = alias->second;
              it = alias;
              remove(toks[j + 1].offset, endOffset(j + 2) - toks[j + 1].offset);
              counts.add("trait class to its type");
            }
            // (enable_if, common_type, invoke_result and result_of may have no type: no member that is always there)
            else if (j != UINT32_MAX && name != "enable_if" && name != "common_type" && name != "invoke_result" && name != "result_of" &&
                     traitClassAsStruct(i, j))
            {
              to = alias->second;
              it = alias;
            }
          }
          if (name.compare(0, 3, "is_") == 0 && variable != stdNames.end() && n + 1 < toks.size() && toks[n + 1].is(P::Less))
          {
            // `std::is_const<T>::value`: the trait's value, the compiler's isConst<T>; and `std::is_const<T>()` the same
            // where the trait has no class form (stdNames: std::IsConst).
            uint32_t j = n + 2;
            int depth = 0;
            uint32_t closeEnd = UINT32_MAX; // (the end of the `>` that closes the trait's arguments, the first of a `>>`)
            for (; j < toks.size(); ++j)
            {
              if (toks[j].is(P::Less))
                ++depth;
              else if (toks[j].is(P::Greater) || toks[j].is(P::Shr))
              {
                if (depth == 0)
                {
                  closeEnd = toks[j].offset + 1;
                  break;
                }
                depth -= toks[j].is(P::Shr) ? 2 : 1;
                if (depth < 0)
                {
                  closeEnd = endOffset(j);
                  break;
                }
              }
              else if (toks[j].is(P::Semi) || toks[j].getKind() == TokenKind::End)
                break;
            }
            // A base of a class (`struct is_float_like : public std::is_floating_point<T> {};`, Imath's ImathTypeTraits.h):
            // the trait's class, whose `{}` after it is the class's body, not a value of the trait.
            bool base = baseSpecifierAt(i);
            bool call = !base && j + 2 < toks.size() &&
                        ((toks[j + 1].is(P::LParen) && toks[j + 2].is(P::RParen)) || (toks[j + 1].is(P::LBrace) && toks[j + 2].is(P::RBrace)));
            bool value = j + 2 < toks.size() && toks[j + 1].is(P::ColonColon) && spelling(j + 2) == "value";
            // (a call, `std::is_integral<T>()`, of a trait that has a class form stays the class's object, as C++'s: a
            // template's `f(U)` takes it before `f(std::true_type)`, which a bool would not reach)
            if (value || (call && it == stdNames.end()))
            {
              to = variable->second;
              it = variable;
              remove(toks[j + 1].offset, endOffset(j + 2) - toks[j + 1].offset);
              counts.add("trait class to its value");
            }
            else if (base && it == stdNames.end() && j < toks.size() && (toks[j].is(P::Greater) || toks[j].is(P::Shr)))
            {
              // kpp has no class form of this trait (it has std::IsEnum, std::IsSame, ...: stdNames): the base is the
              // library's BoolConstant of the trait's value, which has its ::value and its conversion to bool.
              to = "std::BoolConstant<" + variable->second;
              it = variable;
              insert(endOffset(j), ">");
              counts.add("trait class as a base to BoolConstant of its value");
            }
            else if (!base && it == stdNames.end() && closeEnd != UINT32_MAX &&
                     ((closeEnd == endOffset(j) && j + 1 < toks.size() && toks[j + 1].is(P::ColonColon)) || argumentOfLogicTrait(i)))
            {
              // Where a type stands, kpp having no class form of the trait, in two places: an argument of std::conjunction,
              // disjunction or negation (`std::conjunction<std::is_integral<T>, ...>`, abseil's hash.h; `std::disjunction<
              // std::is_invocable_r<R, F, P...>, ...>`, its any_invocable.h), and before `::` (`typename
              // std::is_signed<T>::type`): the library's BoolConstant of the trait's value, as C++'s class is derived from
              // std::bool_constant of it, with its ::value, ::type and conversion to bool. Not elsewhere, where the trait's
              // own class may be what is matched (a partial specialization `F<std::is_integral<T>>` deduces T from it, from
              // BoolConstant nothing): there the name stays, an error. Until 2026-12-20 it stayed everywhere, "'std::is_integral'
              // is not declared".
              to = "std::BoolConstant<" + variable->second;
              it = variable;
              insert(closeEnd, ">");
              counts.add("trait class to BoolConstant of its value");
            }
          }
          counts.add(it == stdNames.end() ? "std::" + name + " (no mapping)" : "std renamed");
          if (to.find("::") == std::string::npos &&
              ((qualifiedStd && functionsNamedAsLibrarys && functionsNamedAsLibrarys->count(name)) || shadowedAt(to, t.offset)))
          {
            // `std::string` inside a class or namespace with its own String, `std::next(source)` in
            // a class whose base has a `next` member (Loader through UpdatableEntity's list hook), `std::strcmp(a, b)` where a
            // using-declaration of the program's own strcmp may reach it.
            to = "::" + to;
            counts.add("std name qualified as global");
          }
          replace(t.offset, endOffset(n) - t.offset, to);
          if (it != stdNames.end() && n + 2 < toks.size() && toks[n + 1].is(P::ColonColon) && spelling(n + 2) == name &&
              isIdentChar(to.back()))
          {
            // The class's constructors by its name: `using std::string::string;` inherits them
            // (TestFlatMap's MoveOnlyString), `using String::String;` in kpp.
            replace(toks[n + 2].offset, toks[n + 2].length, to.substr(to.rfind(':') == std::string::npos ? 0 : to.rfind(':') + 1));
            counts.add("std constructor name renamed");
            i = n + 2;
            continue;
          }
          if (it != stdNames.end() && i > 0 && toks[i - 1].is(Kw::using_) && n + 1 < toks.size() && toks[n + 1].is(P::Less) &&
              isupper((unsigned char)lastComponent(to)[0]))
          {
            // `using std::unique_ptr<T>::unique_ptr;`, the constructors of the base's class by its name after its arguments
            // (Freestyle's AutoPtr), as above: `using std::UniquePtr<T>::UniquePtr;`. (Until 2026-12-15 kept as C++ wrote
            // it, a name the class has no member of, which kpp's check then let pass.)
            uint32_t close = n + 2;
            for (int depth = 0; close < toks.size(); ++close)
            {
              if (toks[close].is(P::Less))
                ++depth;
              else if (toks[close].is(P::Greater) || toks[close].is(P::Shr))
              {
                depth -= toks[close].is(P::Shr) ? 2 : 1;
                if (depth < 0)
                  break;
              }
              else if (toks[close].is(P::Semi) || toks[close].is(P::LBrace) || toks[close].getKind() == TokenKind::End)
                break;
            }
            // (a `>>` that closes an argument's arguments and the class's: depth -2)
            if (close + 3 < toks.size() && (toks[close].is(P::Greater) || toks[close].is(P::Shr)) && toks[close + 1].is(P::ColonColon) &&
                spelling(close + 2) == name && toks[close + 3].is(P::Semi))
            {
              replace(toks[close + 2].offset, toks[close + 2].length, lastComponent(to));
              counts.add("std constructor name renamed");
            }
          }
          i = n;
          continue;
        }
        // (kept where it starts a requires-expression's type requirement, `{ typename T::x; }`, `{ typename Decay<T>::x; }`:
        // without it a member that is a value meets the requirement too)
        auto typeRequirement = [&]
        {
          if (i == 0 || !(toks[i - 1].is(P::LBrace) || toks[i - 1].is(P::Semi)))
            return false;
          size_t j = i + 1;
          while (j + 1 < toks.size())
          {
            if (toks[j].is(Kw::template_)) // `typename T::template Rebind<U>;`
              ++j;
            if (toks[j].getKind() != TokenKind::Identifier)
              return false;
            if (toks[++j].is(P::Less))
            {
              const uint32_t close = ::closingAngle(toks, uint32_t(j));
              if (close == UINT32_MAX)
                return false;
              j = close + 1;
            }
            if (j >= toks.size() || !toks[j].is(P::ColonColon))
              break;
            ++j;
          }
          return j < toks.size() && toks[j].is(P::Semi);
        };
        if (t.is(Kw::typename_) && toks[i + 1].getKind() == TokenKind::Identifier && toks[i + 2].is(P::ColonColon) && !typeRequirement())
        {
          remove(t.offset, toks[i + 1].offset - t.offset); // `typename T::x` -> `T::x`
          counts.add("typename dropped");
          continue;
        }
        if (t.is(Kw::template_) && i > 0 && (toks[i - 1].is(P::Dot) || toks[i - 1].is(P::Arrow) || toks[i - 1].is(P::ColonColon)))
        {
          remove(t.offset, toks[i + 1].offset - t.offset); // `x.template f<T>()` -> `x.f<T>()`
          counts.add("template keyword dropped");
          continue;
        }
        if (t.getKind() == TokenKind::Identifier && toks[i + 1].is(P::LParen))
        {
          // Members of std types whose library spelling differs and that no game class declares:
          // std::type_info's hash_code is TypeInfo's hashCode. (Optional has std's value_or: the
          // game's OptionalFundamental declares one of its own.)
          static const std::map<std::string_view, std::string> memberRenames = {{"hash_code", "hashCode"}};
          auto mr = memberRenames.find(spelling(i));
          if (mr != memberRenames.end() && i > 0 && (toks[i - 1].is(P::Dot) || toks[i - 1].is(P::Arrow)))
          {
            replace(t.offset, t.length, mr->second);
            counts.add("std member renamed");
            continue;
          }
        }
        if (t.getKind() == TokenKind::Identifier && i > 0 && (toks[i - 1].is(P::Dot) || toks[i - 1].is(P::Arrow)))
        {
          // The C headers' macros that name a member path (in_addr's `#define s_addr S_un.S_addr`,
          // in6_addr's s6_addr, whose `_S6_un._S6_u8` are macros too): the import has the structs' own
          // members, so a use gets the path.
          // Each platform's own (winsock2.h's on Windows; glibc's s6_addr, sigaction's sa_handler,
          // stat's st_mtime and ifaddrs' ifa_broadaddr on Linux), marked as a macro's use: a statement
          // that uses one is each platform's (design.md 12).
          static const std::map<std::string_view, std::string> windowsMemberMacros = {{"s_addr", "S_un.S_addr"}, {"s6_addr", "u.Byte"}};
          static const std::map<std::string_view, std::string> linuxMemberMacros = {
            {"s6_addr", "__in6_u.__u6_addr8"},           {"sa_handler", "__sigaction_handler.sa_handler"},
            {"sa_sigaction", "__sigaction_handler.sa_sigaction"}, {"st_atime", "st_atim.tv_sec"},
            {"st_mtime", "st_mtim.tv_sec"},                {"st_ctime", "st_ctim.tv_sec"},
            {"ifa_broadaddr", "ifa_ifu.ifu_broadaddr"},    {"ifa_dstaddr", "ifa_ifu.ifu_dstaddr"}};
          // (a name either platform rewrites is marked on both, as it is or rewritten)
          // (FreeBSD's: sys/signal.h's sa_handler, netinet6/in6.h's s6_addr, ifaddrs.h's ifa_broadaddr)
          static const std::map<std::string_view, std::string> freebsdMemberMacros = {
            {"s6_addr", "__u6_addr.__u6_addr8"},        {"sa_handler", "__sigaction_u.__sa_handler"},
            {"sa_sigaction", "__sigaction_u.__sa_sigaction"}, {"st_atime", "st_atim.tv_sec"},
            {"st_mtime", "st_mtim.tv_sec"},             {"st_ctime", "st_ctim.tv_sec"},
            {"ifa_broadaddr", "ifa_dstaddr"}};
          // (macOS's: FreeBSD's sigaction, in6_addr and ifaddrs names, which are BSD's, but sys/stat.h's times are its
          // timespecs st_atimespec, st_mtimespec and st_ctimespec)
          static const std::map<std::string_view, std::string> macMemberMacros = {
            {"s6_addr", "__u6_addr.__u6_addr8"},        {"sa_handler", "__sigaction_u.__sa_handler"},
            {"sa_sigaction", "__sigaction_u.__sa_sigaction"}, {"st_atime", "st_atimespec.tv_sec"},
            {"st_mtime", "st_mtimespec.tv_sec"},        {"st_ctime", "st_ctimespec.tv_sec"},
            {"ifa_broadaddr", "ifa_dstaddr"}};
          const auto& memberMacros = convertPlatform == "linux"     ? linuxMemberMacros
                                     : convertPlatform == "freebsd" ? freebsdMemberMacros
                                     : convertPlatform == "mac"     ? macMemberMacros
                                                                    : windowsMemberMacros;
          if (windowsMemberMacros.count(spelling(i)) || linuxMemberMacros.count(spelling(i)) || freebsdMemberMacros.count(spelling(i)) ||
              macMemberMacros.count(spelling(i)))
          {
            auto mm = memberMacros.find(spelling(i));
            std::string written = mm != memberMacros.end() ? mm->second : std::string(spelling(i));
            if (convertMarks)
              written = marked(t.offset, written);
            replace(t.offset, t.length, written);
            counts.add("C member macros expanded");
            continue;
          }
        }
        if (t.getKind() == TokenKind::Identifier)
        {
          std::string name(spelling(i));
          auto km = knownMacros.find(name);
          // (a C file keeps a name that only the game's C++ writes otherwise: stb_dxt's own, converted as C)
          if (km != knownMacros.end() && !(in.c && knownMacrosOfTheGamesCpp.count(name)) && !ownMacro(name))
          {
            if (km->second.empty() && toks[i + 1].is(P::LParen) && (name == "FORMAT_ATTR" || name == "TAG_FORMAT_ATTR"))
            {
              // `FORMAT_ATTR(4, 5)` after a parameter list: the attribute macro and its arguments go.
              int depth = 0;
              uint32_t j = i + 1;
              for (; j < toks.size(); ++j)
              {
                if (toks[j].is(P::LParen))
                  ++depth;
                else if (toks[j].is(P::RParen) && --depth == 0)
                  break;
              }
              if (j < toks.size())
              {
                remove(t.offset, endOffset(j) - t.offset);
                counts.add("macro use rewritten");
                i = j;
                continue;
              }
            }
            replace(t.offset, t.length, km->second);
            counts.add("macro use rewritten");
            continue;
          }
          if (name == "__try")
          {
            // Structured exception handling: kpp's exceptions are SEH underneath, so `try` catches
            // what `__try` did; the filter expression is lost (a todo).
            replace(t.offset, t.length, "try");
            counts.add("SEH __try to try");
            continue;
          }
          if (name == "__except" && toks[i + 1].is(P::LParen))
          {
            int depth = 0;
            uint32_t j = i + 1;
            for (; j < toks.size(); ++j)
            {
              if (toks[j].is(P::LParen))
                ++depth;
              else if (toks[j].is(P::RParen) && --depth == 0)
                break;
            }
            if (j < toks.size())
            {
              todo(t.offset, "SEH __except filter dropped: " + std::string(text.substr(toks[i + 1].offset, endOffset(j) - toks[i + 1].offset)));
              replace(t.offset, endOffset(j) - t.offset, "catch (...)");
              counts.add("SEH __except to catch (...)");
              i = j;
              continue;
            }
          }
          // Util/Enums.hpp: ENUM(Name, Type, A, B, ...) is a class holding an `enum class Enum` with
          // conversions, validation, str() and parsing from text; ENUM_IMPL is that class's body and
          // ENUM_IMPL_NOSTRING the body without the text part. Expanded as the macros expand.
          if ((name == "ENUM" || name == "ENUM_IMPL" || name == "ENUM_IMPL_NOSTRING") && toks[i + 1].is(P::LParen) &&
              !ownMacro(name))
          {
            std::vector<std::string> args;
            uint32_t j = i + 2;
            int depth = 0;
            bool simple = true;
            uint32_t argStart = j;
            for (; j < toks.size(); ++j)
            {
              if (toks[j].is(P::LParen))
                ++depth;
              else if (toks[j].is(P::RParen) && depth-- == 0)
                break;
              else if (toks[j].is(P::Comma) && depth == 0)
              {
                simple = simple && j == argStart + 1;
                args.push_back(std::string(spelling(argStart)));
                argStart = j + 1;
              }
            }
            if (j < toks.size() && j > argStart)
            {
              simple = simple && j == argStart + 1;
              args.push_back(std::string(spelling(argStart)));
            }
            // Name, Type and the enumerators, each a single name (types such as `uint8_t` are one).
            if (j < toks.size() && simple && args.size() >= 3)
            {
              std::vector<std::string> values(args.begin() + 2, args.end());
              std::string body = enumClassBody(args[0], args[1], values, name != "ENUM_IMPL_NOSTRING");
              replace(t.offset, endOffset(j) - t.offset, name == "ENUM" ? "class " + args[0] + "\n{\n" + body + "}" : body);
              counts.add(name + " expanded");
              i = j;
              continue;
            }
            todo(t.offset, name + " with arguments that are not single names: left as written");
          }
          // BITFIELD(Name, member1, member2, ...) -> class Name : public BitFieldBase { enum class Enum { members }; using enum Enum; ... }
          if (name == "BITFIELD" && toks[i + 1].is(P::LParen) && !ownMacro(name))
          {
            int depth = 0;
            uint32_t j = i + 1;
            for (; j < toks.size(); ++j)
            {
              if (toks[j].is(P::LParen))
                ++depth;
              else if (toks[j].is(P::RParen) && --depth == 0)
                break;
            }
            if (j < toks.size())
            {
              // Collect all arguments: first is the Name, rest are enum members.
              std::vector<std::string> args;
              uint32_t argStart = i + 2;
              int d = 0;
              for (uint32_t k = argStart; k <= j; ++k)
              {
                if (toks[k].is(P::LParen) || toks[k].is(P::LBracket) || toks[k].is(P::LBrace))
                  ++d;
                else if (toks[k].is(P::RParen) || toks[k].is(P::RBracket) || toks[k].is(P::RBrace))
                {
                  if (d > 0) { --d; continue; }
                  // closing RParen; after a trailing comma (`Unhandled, )`) the last argument is
                  // empty: k is argStart, and endOffset(k - 1) would come before it.
                  if (k == argStart)
                    break;
                  std::string a(text.substr(toks[argStart].offset, endOffset(k - 1) - toks[argStart].offset));
                  while (!a.empty() && isspace((unsigned char)a.front())) a.erase(a.begin());
                  while (!a.empty() && isspace((unsigned char)a.back())) a.pop_back();
                  if (!a.empty())
                    args.push_back(a);
                  break;
                }
                else if (toks[k].is(P::Comma) && d == 0)
                {
                  std::string a(text.substr(toks[argStart].offset, toks[k].offset - toks[argStart].offset));
                  while (!a.empty() && isspace((unsigned char)a.front())) a.erase(a.begin());
                  while (!a.empty() && isspace((unsigned char)a.back())) a.pop_back();
                  args.push_back(a);
                  argStart = k + 1;
                }
              }
              if (args.size() >= 2)
              {
                std::string bfName = args[0];
                std::string members;
                for (size_t m = 1; m < args.size(); ++m)
                {
                  if (m > 1) members += ", ";
                  members += args[m];
                }
                // Each member as the macro has it (collectBitfieldMacro: BitField.hpp's BITFIELD among the
                // inputs), so that another version of the source gets its own: kpp-2.1.24's has no operator^,
                // ~ or ^= (thread P, 2026-11-13). An operator the expansion does not know, or no definition
                // to read, leaves the use as written, an error, never a class with other members.
                static const std::string noMacro;
                const std::string& macro = bitfieldMacro ? *bitfieldMacro : noMacro;
                auto has = [&](const char* marker) { return macro.find(marker) != std::string::npos; };
                std::string unknownOperator;
                for (size_t at = macro.find("operator"); at != std::string::npos; at = macro.find("operator", at + 1))
                {
                  size_t open = macro.find('(', at);
                  std::string op = open == std::string::npos ? std::string() : macro.substr(at, open - at);
                  while (!op.empty() && op.back() == ' ')
                    op.pop_back();
                  static const char* known[] = {"operator==", "operator!=", "operator|", "operator&", "operator^", "operator~", "operator&=", "operator|=", "operator^="};
                  if (std::find_if(std::begin(known), std::end(known), [&](const char* k) { return op == k; }) == std::end(known))
                    unknownOperator = op;
                }
                if (macro.empty() || !unknownOperator.empty())
                {
                  todo(t.offset, macro.empty() ? "BITFIELD without its definition among the inputs (Util/Container/BitField.hpp): left as written"
                                               : "BITFIELD's " + unknownOperator + ", which the converter does not write: left as written");
                  i = j;
                  continue;
                }
                auto line = [&](const char* marker, const std::string& text) { return has(marker) ? "  " + text + "\n" : std::string(); };
                std::string expanded =
                  "class " + bfName + " : public BitFieldBase\n"
                  "{\n"
                  "public:\n"
                  "  enum class Enum\n"
                  "  {\n"
                  "    " + members + "\n"
                  "  };\n"
                  "  constexpr static size_t value_count = " + std::to_string(args.size() - 1) + ";\n"
                  "  using UnderlyingType = SmallBitset<value_count>::UnderlyingType;\n"
                  "\n"
                  "  constexpr " + bfName + "() = default;\n"
                  "  " + implicitWord(bfName + "::" + bfName + "(values)") + "constexpr " + bfName + "(std::InitializerList<Enum> values) : bits(" + bfName + "::toBits(values)) {}\n"
                  "  " + implicitWord(bfName + "::" + bfName + "(value)") + "constexpr " + bfName + "(Enum value) : bits(static_cast<uint64_t>(1ULL << static_cast<size_t>(value))) {}\n"
                  "\n"
                  "private:\n"
                  "  constexpr " + bfName + "(SmallBitset<value_count> bits) : bits(bits) {}\n"
                  "\n"
                  "public:\n" +
                  line("Name& add(", bfName + "& add(Enum value) { this->bits.set(static_cast<size_t>(value)); return *this; }") +
                  line("Name& remove(", bfName + "& remove(Enum value) { this->bits.reset(static_cast<size_t>(value)); return *this; }") +
                  line("Name& flip(Enum", bfName + "& flip(Enum value) { this->bits.flip(static_cast<size_t>(value)); return *this; }") +
                  line("Name& set(Enum", bfName + "& set(Enum value, bool boolValue) { boolValue ? this->add(value) : this->remove(value); return *this; }") +
                  "\n" +
                  line("Name& set()", bfName + "& set() { this->bits.set(); return *this; }") +
                  line("Name& reset()", bfName + "& reset() { this->bits.reset(); return *this; }") +
                  line("Name& flip()", bfName + "& flip() { this->bits.flip(); return *this; }") +
                  "\n" +
                  line("bool none()", "constexpr bool none() const { return this->bits.none(); }") +
                  line("bool any()", "constexpr bool any() const { return this->bits.any(); }") +
                  line("bool all()", "constexpr bool all() const { return this->bits.all(); }") +
                  (has("bool contains()") ? std::string("  template<Enum value>\n  constexpr bool contains() const { return this->bits.test<static_cast<size_t>(value)>(); }\n") : std::string()) +
                  line("bool checkedContains(", "constexpr bool checkedContains(Enum value) const { return this->bits.test(static_cast<size_t>(value)); }") +
                  "\n" +
                  line("operator==", "constexpr bool operator==(const " + bfName + "& other) const = default;") +
                  line("Name operator|(Enum", "constexpr " + bfName + " operator|(Enum value) const { return (*this) | " + bfName + "(value); }") +
                  line("Name operator|(const Name", "constexpr " + bfName + " operator|(const " + bfName + " other) const { return " + bfName + "(this->bits | other.bits); }") +
                  line("Name operator&(Enum", "constexpr " + bfName + " operator&(Enum value) const { return (*this) & " + bfName + "(value); }") +
                  line("Name operator&(const Name", "constexpr " + bfName + " operator&(const " + bfName + " other) const { return " + bfName + "(this->bits & other.bits); }") +
                  line("Name operator^(Enum", "constexpr " + bfName + " operator^(Enum value) const { return (*this) ^ " + bfName + "(value); }") +
                  line("Name operator^(const Name", "constexpr " + bfName + " operator^(const " + bfName + " other) const { return " + bfName + "(this->bits ^ other.bits); }") +
                  line("Name operator~()", "constexpr " + bfName + " operator~() const { return " + bfName + "(~this->bits); }") +
                  line("Name& operator&=(", bfName + "& operator&=(const " + bfName + "& other) { this->bits &= other.bits; return *this; }") +
                  line("Name& operator|=(", bfName + "& operator|=(const " + bfName + "& other) { this->bits |= other.bits; return *this; }") +
                  line("Name& operator^=(", bfName + "& operator^=(const " + bfName + "& other) { this->bits ^= other.bits; return *this; }") +
                  "\n" +
                  line("getBits()", "constexpr SmallBitset<value_count>::UnderlyingType getBits() const { return this->bits.getBits(); }") +
                  line("fromBits(", "static " + bfName + " fromBits(uint64_t bits) { " + bfName + " value; value.bits = SmallBitset<value_count>(bits); return value; }") +
                  "\n"
                  "  using enum Enum;\n"
                  "private:\n"
                  "  constexpr static uint64_t toBits(std::InitializerList<Enum> values)\n"
                  "  {\n"
                  "    uint64_t acc = 0;\n"
                  "    for (auto value : values)\n"
                  "      acc |= static_cast<uint64_t>(1ULL << static_cast<size_t>(value));\n"
                  "    return acc;\n"
                  "  }\n"
                  "\n"
                  "  SmallBitset<value_count> bits;\n"
                  "};";
                // The expansion ends the class with its own `;`, so a `;` after the use goes with it.
                uint32_t end = j;
                if (end + 1 < toks.size() && toks[end + 1].is(P::Semi))
                  end = j + 1;
                replace(t.offset, endOffset(end) - t.offset, expanded);
                counts.add("BITFIELD expanded");
                i = end;
                continue;
              }
            }
          }
          // MAKE_OPTIONAL(BaseClass, EmptyExpr) -> what the macro defines: the OptionalEmptyValue<BaseClass>
          // specialisation returning EmptyExpr, and `using OptionalBaseClass = Optional<BaseClass>;`.
          if (name == "MAKE_OPTIONAL" && toks[i + 1].is(P::LParen) && !ownMacro(name))
          {
            int depth = 0;
            uint32_t j = i + 1;
            for (; j < toks.size(); ++j)
            {
              if (toks[j].is(P::LParen))
                ++depth;
              else if (toks[j].is(P::RParen) && --depth == 0)
                break;
            }
            if (j < toks.size())
            {
              // First argument is BaseClass name.
              uint32_t firstArgStart = i + 2;
              uint32_t firstArgEnd = firstArgStart;
              for (; firstArgEnd < j; ++firstArgEnd)
                if (toks[firstArgEnd].is(P::Comma))
                  break;
              if (firstArgEnd < j)
              {
                std::string baseClass(text.substr(toks[firstArgStart].offset, toks[firstArgEnd].offset - toks[firstArgStart].offset));
                while (!baseClass.empty() && isspace((unsigned char)baseClass.back())) baseClass.pop_back();
                while (!baseClass.empty() && isspace((unsigned char)baseClass.front())) baseClass.erase(baseClass.begin());
                std::string empty(text.substr(toks[firstArgEnd + 1].offset, toks[j].offset - toks[firstArgEnd + 1].offset));
                while (!empty.empty() && isspace((unsigned char)empty.back())) empty.pop_back();
                while (!empty.empty() && isspace((unsigned char)empty.front())) empty.erase(empty.begin());
                std::string expanded = "template<>\n"
                                       "struct OptionalEmptyValue<" + baseClass + ">\n"
                                       "{\n"
                                       "  constexpr static " + baseClass + " value() { return " + empty + "; }\n"
                                       "};\n"
                                       "using Optional" + baseClass + " = Optional<" + baseClass + ">;";
                uint32_t end = j;
                if (end + 1 < toks.size() && toks[end + 1].is(P::Semi))
                  end = j + 1;
                replace(t.offset, endOffset(end) - t.offset, expanded);
                counts.add("MAKE_OPTIONAL expanded");
                i = end;
                continue;
              }
            }
          }
          // (C: not a member called so, which a macro's use never is where the library has no macro of the name: OpenSSL's
          // x509_vfy.c `ctx->verify(ctx)`, a function pointer of X509_STORE_CTX, took the game's verify for it,
          // `ctx->[&] { ... }()`, until 2026-12-08: cppinput/c_member_called_like_a_known_macro)
          const std::string* am =
            declaresFunction(name) || ownMacro(name) || (in.c && memberAccessAt(i)) ? nullptr : argumentMacroFor(name);
          if (am && toks[i + 1].is(P::LParen))
          {
            // Recorded with its arguments' token ranges; the tokens inside stay in the stream for
            // the other rewrites, and run() replaces the whole use.
            ArgumentMacroUse use{t.offset, 0, {}, am};
            uint32_t j = i + 2, argStart = j;
            int depth = 0;
            for (; j < toks.size(); ++j)
            {
              const Token& tj = toks[j];
              if (tj.is(P::LParen) || tj.is(P::LBracket) || tj.is(P::LBrace))
                ++depth;
              else if ((tj.is(P::RParen) || tj.is(P::RBracket) || tj.is(P::RBrace)) && depth-- == 0)
                break;
              else if (tj.is(P::Comma) && depth == 0)
              {
                use.args.push_back({toks[argStart].offset, endOffset(j - 1)});
                argStart = j + 1;
              }
            }
            if (j < toks.size() && toks[j].is(P::RParen) && j > argStart)
            {
              use.args.push_back({toks[argStart].offset, endOffset(j - 1)});
              use.end = endOffset(j);
            }
            if (use.end && use.args.size() == arityOf(*am))
            {
              argumentMacroUses.push_back(std::move(use));
              counts.add("argument macro expanded");
            }
            else
              todo(t.offset, name + " with arguments it does not take: left as written");
            continue;
          }
          const std::string* kf = declaresFunction(name) || ownMacro(name) ? nullptr : knownFunctionMacroFor(name);
          if (kf && toks[i + 1].is(P::LParen))
          {
            int depth = 0;
            uint32_t j = i + 1;
            for (; j < toks.size(); ++j)
            {
              if (toks[j].is(P::LParen))
                ++depth;
              else if (toks[j].is(P::RParen) && --depth == 0)
                break;
            }
            if (j < toks.size())
            {
              // The text before $1 replaces `MACRO(`, the text after it the closing `)`; the
              // argument's own tokens stay in the stream for the other rewrites.
              const std::string& macro = functionMacroText(name, kf);
              size_t dollar = macro.find("$1");
              std::string before = withFileAndLine(dollar == std::string::npos ? macro : macro.substr(0, dollar), t.offset);
              std::string after = withFileAndLine(dollar == std::string::npos ? std::string() : macro.substr(dollar + 2), t.offset);
              if (dollar == std::string::npos && j > i + 2)
              {
                // The arguments go with the macro (LOG_DEBUG is `((void)0)` here); the use stays
                // readable as a comment.
                std::string use(text.substr(t.offset, endOffset(j) - t.offset));
                for (size_t p = use.find("*/"); p != std::string::npos; p = use.find("*/", p))
                  use.replace(p, 2, "* /");
                replace(t.offset, endOffset(j) - t.offset, before + " /* " + use + " */");
              }
              else if (dollar == std::string::npos)
                replace(t.offset, endOffset(j) - t.offset, before);
              else
              {
                replace(t.offset, toks[i + 2].offset - t.offset, before);
                replace(toks[j].offset, toks[j].length, after);
              }
              counts.add("macro use rewritten");
            }
          }
        }
      }
      noteDirectiveFunctionsOfMacros();
      writeDirectiveFunctions();
      writeHiddenFunctionUsings();
      countUndecidedCalls();
    }

    // --- declaration-level rewrites ---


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
  // A computed include's header (C's 6.10.2p4: `#include FT_FREETYPE_H`, FreeType's headers by the macros ft2build.h
  // defines, Blender's `#include BLI_SYSTEM_PID_H`): the body of the object-like macro the directive names, as the table
  // has it there, `<freetype/freetype.h>`, through a macro that names another such macro in turn; empty where the
  // directive is no macro's name or its body is no header's name in <> or "". `looked`: the macros it read.
  std::string computedInclude(const std::string& rest, const MacroTable& table, std::vector<std::string>& looked)
  {
    std::string spelled = rest;
    for (int depth = 0; depth < 16; ++depth)
    {
      size_t b = spelled.find_first_not_of(" \t\r\n"), e = spelled.find_last_not_of(" \t\r\n");
      if (b == std::string::npos)
        return std::string();
      spelled = spelled.substr(b, e + 1 - b);
      if (spelled.size() >= 2 && ((spelled[0] == '<' && spelled.back() == '>') || (spelled[0] == '"' && spelled.back() == '"')))
        return depth > 0 && spelled.find_first_of("<>\"", 1) == spelled.size() - 1 ? spelled : std::string();
      if (isdigit((unsigned char)spelled[0]) || !std::all_of(spelled.begin(), spelled.end(), [](char ch) { return isIdentChar(ch); }))
        return std::string();
      looked.push_back(spelled);
      auto it = table.find(spelled);
      if (it == table.end() || isFunctionMacroEntry(it->second))
        return std::string();
      spelled = it->second;
    }
    return std::string();
  }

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
      else if (size_t literal = quotedEnd(text, i); literal != std::string::npos)
      {
        out.append(text, i, literal - i);
        i = literal;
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

  // Where a directive's line comment starts, outside its literals and block comments, or npos: a `//` in a string is the
  // string's (SDL's shader sources, `"uniform vec4 texel_size; // texel size\n" \`, a #define's line that a cut there
  // ended inside its literal, its next lines taken for the comment's).
  size_t lineCommentAt(std::string_view text)
  {
    for (size_t i = 0; i < text.size();)
    {
      char ch = text[i];
      size_t number = i; // (a digit separator, as in directiveWithoutComments)
      while (ch == '\'' && number > 0 && (isIdentChar(text[number - 1]) || text[number - 1] == '\''))
        --number;
      if (ch == '\'' && number < i && isdigit((unsigned char)text[number]))
        ++i;
      else if (size_t literal = quotedEnd(text, i); literal != std::string::npos)
        i = literal;
      else if (text.compare(i, 2, "//") == 0)
        return i;
      else if (text.compare(i, 2, "/*") == 0)
      {
        size_t close = text.find("*/", i + 2);
        i = close == std::string_view::npos ? text.size() : close + 2;
      }
      else
        ++i;
    }
    return std::string_view::npos;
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

  // Whether the line that the line end `end` (a '\n' of text) ends goes on onto the next: a backslash ends it, spaces, tabs
  // and a CR after it allowed, as the readers of the lines take them.
  bool continuedAt(std::string_view text, size_t end)
  {
    while (end > 0 && (text[end - 1] == '\r' || text[end - 1] == ' ' || text[end - 1] == '\t'))
      --end;
    return end > 0 && text[end - 1] == '\\';
  }

  // Where the logical line that the offset `at` of text is on starts: the start of its line, back over the lines before
  // it that a backslash continues (continuedAt). A block comment that opens on a #define's later line is the directive's
  // as much as one its first line opens: OpenSSL's list.h, whose DEFINE_LIST_OF_IMPL has a `/*` on a line of its own and
  // the comment's lines ending with the body's backslashes; its body read as a line of its own there was cut before it.
  size_t logicalLineStart(std::string_view text, size_t at)
  {
    size_t start = at == 0 ? std::string_view::npos : text.rfind('\n', at - 1);
    start = start == std::string_view::npos ? 0 : start + 1;
    while (start > 0 && continuedAt(text, start - 1))
    {
      size_t previous = start < 2 ? std::string_view::npos : text.rfind('\n', start - 2);
      start = previous == std::string_view::npos ? 0 : previous + 1;
    }
    return start;
  }

  // The parts of a text that an include guard holds which does not hold all of it, and which a file therefore reads at its
  // first #include of it only: an #ifndef G or an #if of !defined(G) alone whose next line defines G as nothing, 1 or (1), to
  // its #elif, #else or #endif (zstd.h's ZSTD_H_235446, which holds the most of it, as its ZSTD_STATIC_LINKING_ONLY part
  // comes after).
  std::vector<std::pair<size_t, size_t>> guardGroups(std::string_view t)
  {
    std::vector<std::pair<size_t, size_t>> held;
    struct Group
    {
      size_t begin;
      bool guard;
    };
    std::vector<Group> groups;
    std::string pending; // (G of an #ifndef G on the line before)
    bool comment = false;
    for (size_t pos = 0; pos < t.size();)
    {
      size_t end = logicalLineEnd(t, pos, comment);
      size_t first = t.find_first_not_of(" \t\r", pos);
      bool directive = !comment && first < end && t[first] == '#';
      comment = blockCommentOpenAfter(t.substr(pos, end - pos), comment);
      std::string guardName;
      if (directive)
      {
        std::string line = std::string(t.substr(first + 1, end - first - 1));
        line = collapsedSpaces(directiveWithoutComments(continuationsAsSpaces(line)));
        size_t a = line.find_first_not_of(' '), w = a;
        while (w < line.size() && isalpha((unsigned char)line[w]))
          ++w;
        std::string word = a < line.size() ? line.substr(a, w - a) : std::string();
        size_t r = w < line.size() ? line.find_first_not_of(' ', w) : std::string::npos;
        std::string rest = r == std::string::npos ? std::string() : line.substr(r);
        while (!rest.empty() && rest.back() == ' ')
          rest.pop_back();
        auto name = [](const std::string& text)
        {
          return !text.empty() && !isdigit((unsigned char)text[0]) &&
                 std::all_of(text.begin(), text.end(), [](char ch) { return isIdentChar(ch); });
        };
        if (word == "if" || word == "ifdef" || word == "ifndef")
        {
          groups.push_back({end + 1, false});
          std::string tested = rest;
          tested.erase(std::remove(tested.begin(), tested.end(), ' '), tested.end());
          if (word == "ifndef" && name(rest))
            guardName = rest;
          else if (word == "if" && tested.rfind("!defined(", 0) == 0 && tested.back() == ')' &&
                   name(tested.substr(9, tested.size() - 10)))
            guardName = tested.substr(9, tested.size() - 10);
          else if (word == "if" && tested.rfind("!defined", 0) == 0 && name(tested.substr(8)))
            guardName = tested.substr(8);
        }
        else if (word == "define" && !pending.empty() && !groups.empty())
        {
          size_t n = rest.find(' ');
          std::string defined = rest.substr(0, n), body = n == std::string::npos ? std::string() : rest.substr(n + 1);
          if (defined == pending && (body.empty() || body == "1" || body == "(1)"))
            groups.back().guard = true;
        }
        else if ((word == "elif" || word == "else" || word == "endif") && !groups.empty())
        {
          if (groups.back().guard)
            held.push_back({groups.back().begin, pos});
          groups.back().guard = false;
          if (word == "endif")
            groups.pop_back();
        }
      }
      if (directive || first < end)
        pending = guardName;
      pos = end + 1;
    }
    return held;
  }

  // Whether text has anything but directives, comments and blanks: code, which an #include of it puts where it stands.
  bool textHasCode(std::string_view text)
  {
    bool directive = false, lineStart = true;
    for (size_t i = text.substr(0, 3) == "\xEF\xBB\xBF" ? 3 : 0; i < text.size(); ++i)
      if (text[i] == '\n')
      {
        directive = directive && continuedAt(text, i);
        lineStart = true;
      }
      else if (text.compare(i, 2, "/*") == 0)
      {
        i = text.find("*/", i + 2);
        if (i == std::string_view::npos)
          return false;
        ++i;
      }
      else if (text.compare(i, 2, "//") == 0)
      {
        i = text.find('\n', i);
        if (i == std::string_view::npos)
          return false;
        --i;
      }
      else if (text[i] != ' ' && text[i] != '\t' && text[i] != '\r' && text[i] != '\f' && text[i] != '\v')
      {
        directive = directive || (lineStart && text[i] == '#');
        if (!directive)
          return true;
        lineStart = false;
      }
    return false;
  }

  // Converted files by their index (SourceConfiguration's), a bit each: Preprocessed::once.
  struct FileSet
  {
    std::vector<uint64_t> words;
    bool count(uint32_t file) const { return file / 64 < words.size() && (words[file / 64] >> (file % 64) & 1) != 0; }

    void insert(uint32_t file)
    {
      if (file / 64 >= words.size())
        words.resize(file / 64 + 1);
      words[file / 64] |= uint64_t(1) << (file % 64);
    }

    void insert(const FileSet& other)
    {
      if (other.words.size() > words.size())
        words.resize(other.words.size());
      for (size_t w = 0; w < other.words.size(); ++w)
        words[w] |= other.words[w];
    }
  };

  // A macro that other files give a file from a place of it on, as a line of the file's own there would: its #define line, or
  // none where the name is no macro there (SourceConfiguration's givenMacros).
  struct GivenMacro
  {
    uint32_t at;
    std::string name, line;
  };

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
    std::map<uint32_t, std::string> computedIncludes;    // its taken `#include MACRO` lines, by offset: the header as C names it there (computedInclude)
    std::set<uint32_t> codeIncludes;                     // its #include lines, by offset, of a converted file with code that C reads at each of them: no include guard, no `#pragma once`
    bool code = false;                                   // whether it has code (textHasCode), or a file of its codeIncludes has
    MacroTable defined;                                  // the macros it leaves defined beyond the build's (its includes' too)
    std::set<std::string> undefined;                     // the build's or its includes' macros it #undefs
    std::set<std::string> systemDefined;                 // C: those of `defined` whose value a system header gave (SystemHeaders)
    // The names its #if lines read whose value is not its own, no line of it or of a header it includes having set
    // them before (C: a system header's `depends` name too, which chooses the header's section), by name: that value
    // (nullopt: undefined), the one it has where the file begins. In C it is the includer's: an #include where the
    // includer has another value preprocesses the file otherwise than the converter did, once (includerErrors). Only
    // names whose value can differ by where a file is included are kept (preprocessText's `varying`). A header's
    // read is none where C skips the header, its guard defined or its `#pragma once` file included before (origins:
    // the headers it includes that read it, none for its own lines' or past 64, then read wherever it is included).
    struct Origin
    {
      std::string guard;
      uint32_t onceFile = UINT32_MAX;
      auto operator<=>(const Origin&) const = default;
    };
    struct Read
    {
      std::optional<std::string> value;
      bool system = false; // (only `depends` read it: no question where a system header gave its value, as SystemHeaders has it)
      std::vector<Origin> origins; // (sorted)
    };
    std::map<std::string, Read> reads;
    // Its include guard: G of an `#ifndef G` or `#if !defined(G)` that holds the rest of the file and whose next line
    // defines G. An #include where it is defined defines nothing, as C skips the file; so does one of a file of
    // `#pragma once` without a guard where `once` holds it (onceFile: its index, SourceConfiguration's `of`).
    std::string guard;
    bool pragmaOnce = false;
    uint32_t onceFile = UINT32_MAX;
    FileSet once; // the `#pragma once` files it includes (theirs too)
    // A run of a header where an #include of an include cycle includes it, as the converter preprocesses the header
    // (SourceConfiguration's `of`): C's preprocessing of it there, which the includer takes as it is.
    bool atInclude = false;
    // The headers such runs preprocessed in it, or in the headers it includes: their guard or `once` file each. C skips
    // such a header where it is included already, so that an includer where it is (its own preprocessing, which the
    // cycle reached) has none of the header's macros from it: there it reads otherwise (preprocessText).
    std::vector<Origin> cycled;
    // Each #if, #ifdef, #ifndef, #elif and #else line whose group C may take there (its parent group taken, no
    // earlier group of its chain), by offset: whether C takes it, and the names its condition read, with their values.
    struct Condition
    {
      bool taken = false;
      std::map<std::string, std::optional<std::string>> read;
    };
    std::map<uint32_t, Condition> conditions;
    // A run of a header as C preprocesses it at an #include (preprocessText's `converted`: the converter's run of it,
    // which it converts): the groups C skips there that the converter's run took, taken as it took them where they
    // are groups C read before there, its condition reading names the group itself sets, as it is there, and nothing
    // the group sets being otherwise there (fse.h's `#ifndef FSE_H`, a guard of half the file, and its
    // `#if defined(FSE_STATIC_LINKING_ONLY) && !defined(FSE_H_FSE_STATIC_LINKING_ONLY)`, which defines the latter;
    // SDL_begin_code.h's `#ifndef SDL_DEPRECATED`, the file included again after SDL_close_code.h): [begin, end).
    // A group of nothing but comments, #error and #warning lines and macros as they are there (SDL_close_code.h's
    // `#ifndef SDL_begin_code_h` `#error ...`) is one too. A group of more whose condition reads a name its lines do
    // not set is none (notReread: its line, and why); one whose lines set a macro otherwise than it is there has
    // lines C read before, with other macros (rereadChanged: its line, the macro, as its lines and C have it), and
    // the run goes on with C's macros either way.
    std::vector<std::pair<uint32_t, uint32_t>> reread;
    struct NotReread
    {
      uint32_t begin, end; // (the group's lines)
      std::string why;
    };
    std::vector<NotReread> notReread;
    struct Changed
    {
      uint32_t at;
      std::string name;
      std::optional<std::string> lines, here;
    };
    std::vector<Changed> rereadChanged;
    // The #include lines of headers C preprocesses otherwise there than the converter did, so that it would convert
    // them otherwise (headerDifference), with the header (one an include of it includes, which an error inside it
    // names), as the #include spells it: a scoped library's is not converted here (convertToKpp).
    // One of a line of code that uses a macro has the macro and what it is there: no error where that is what the converter
    // gives the line (SourceConfiguration's findGivenMacros). `configured`: one that cConfiguredFunctionMacro says is written
    // out as C has it at the end of the file, where no place gives it.
    struct IncluderError
    {
      uint32_t at;
      std::string header, message;
      std::string macro;
      std::optional<std::string> value;
      bool configured = false;
    };
    std::vector<IncluderError> includerErrors;
    // The macros that its lines, or those of the headers that it includes, give another text after a first one, or take
    // away: a header that includes the first one's header again, where C skips that one, leaves them as they are.
    std::set<std::string> redefined;
    // The macros it leaves that C has otherwise than the converter, which has a header's macros as it preprocessed
    // the header, once, after an #include of a header that C preprocesses otherwise there (headerDifference's
    // `afterward`), or one such a header leaves: the header, the #include lines that reach it, `#include of "a.h" at
    // line 3 and its #include of "b.h" at line 5`, and the value each has. A line of the code of the file, or of an
    // includer's, that uses one, where its value is not a #define or #undef of that file's, is an error (preprocessText).
    struct Differing
    {
      std::string header, chain;
      std::optional<std::string> c, converted;
    };
    std::map<std::string, Differing> differing;
    std::vector<Blank> blanked;
    // The names that the parse must not see (blankForParse), until every file is read: Windows' macros of nothing
    // (`LRESULT CALLBACK WndProc(`) and the game's FORMAT_STRING around a parameter, [from, to) with its `(`, close its `)`;
    // macro: whether one can stand there, where a program may have an enumerator NEAR (SourceConfiguration's findOwnNames).
    struct HiddenName
    {
      std::string name;
      uint32_t from, to, close;
      bool macro;
    };
    std::vector<HiddenName> hiddenNames;
    // C: a use of a macro whose expansion declares (blankForParse's CMacros::declaration), which the conversion writes as
    // one replacement of [begin, end) once the edits inside the arguments it keeps are known: pieces[k] before the kth
    // argument's text [args[k].first, args[k].second) and pieces.back() after the last (local macros are written so too).
    struct DeclarationUse
    {
      uint32_t begin, end;
      std::vector<std::string> pieces;
      std::vector<std::pair<uint32_t, uint32_t>> args;
    };
    std::vector<DeclarationUse> declarationUses;
    // C++: the uses in its code of the macros that open or close braces (SourceConfiguration's braceMacros), each with
    // the text C has there (braceMacroText), in a file's own run (SourceConfiguration's `of`): from its name to its end,
    // a function-like one's `)`.
    struct BraceUse
    {
      uint32_t at, end;
      std::string name, text;
    };
    std::vector<BraceUse> braceUses;
    // C++: the names of braceMacros in the code of a file's own run where no macro of the run has the name: a header's, whose
    // includers define it before they include the header (SourceConfiguration's braceMacrosAsIncluded).
    std::set<std::string> undefinedBraceMacros;
    // C++: every use in the file's code of a macro that is no system header's nor a constant (operandText), where asked for
    // (preprocessText's keepUses), from its name to its end, a function-like one's `)`: as it is written, its comments and
    // line breaks a space each, and the macros there that its text reaches (macroUseText), or, `written`, as C++ has it.
    struct MacroUse
    {
      uint32_t at, end;
      std::string name, text;
      std::map<std::string, std::string> table;
      bool written = false;
    };
    std::vector<MacroUse> macroUses;
    // C++: where asked for (keepUses), the names in the file's code that some file of the program defines as macros and that
    // are none where they stand: a header's, whose includers may define them before they include it (macrosAsIncluded).
    std::set<std::string> undefinedMacros;
  };

  // A macro that a C file has otherwise than the converter (Preprocessed::differing) that its conversion writes out at
  // its uses as C has it there: a function-like macro of something either way (convertToKpp's cIncluderConfiguredMacros).
  bool cConfiguredFunctionMacro(const Preprocessed::Differing& d)
  {
    auto something = [](const std::optional<std::string>& entry)
    { return entry && isFunctionMacroEntry(*entry) && entry->find_first_not_of(" \t\r\n", entry->find(functionMacroMark, 1) + 1) != std::string::npos; };
    return something(d.c) && something(d.converted);
  }

  // A macro's entry (a MacroTable's) with only the spaces that keep two tokens apart, one each: entries of
  // the same tokens are the same macro for what code means (a system header's `((void*)0)` and a library's
  // `((void *) 0)`; C11 6.10.3.2 asks a redefinition for the same spaces, which change a # of it alone).
  // String and character literals as written.
  std::string macroTokens(const std::string& entry)
  {
    std::string out;
    auto word = [](char ch) { return isIdentChar(ch) || ch == '.'; };
    auto alone = [](char ch) { return ch == '(' || ch == ')' || ch == '[' || ch == ']' || ch == '{' || ch == '}' || ch == ',' || ch == ';'; };
    for (size_t i = 0; i < entry.size();)
    {
      char ch = entry[i];
      if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r')
      {
        while (i < entry.size() && (entry[i] == ' ' || entry[i] == '\t' || entry[i] == '\n' || entry[i] == '\r'))
          ++i;
        // (a space between two words, or between two other characters that may make one token: `- -`)
        if (!out.empty() && i < entry.size() && !alone(out.back()) && !alone(entry[i]) && word(out.back()) == word(entry[i]))
          out += ' ';
      }
      else if (size_t literal = quotedEnd(entry, i); literal != std::string::npos)
      {
        out.append(entry, i, literal - i);
        i = literal;
      }
      else
        out += entry[i++];
    }
    return out;
  }
  // Whether an object-like macro's entry is no tokens, or attributes that lay nothing out (GCC's `__attribute__((...))`,
  // MSVC's `__declspec(...)`, but for packed, aligned, mode, vector_size and align, which a C library's conversion keeps:
  // CMacros::layoutAttributes): nothing to the conversion, which drops them, but for noreturn, which it writes as kpp's
  // [[noreturn]] (CMacros::noreturn): whether one of them says it, in *noreturn.
  bool attributesOnly(const std::string& entry, bool* noreturn = nullptr)
  {
    static const std::set<std::string> layoutWords = {"packed", "aligned", "mode", "vector_size", "align"};
    for (size_t k = 0; k < entry.size();)
    {
      if (entry[k] == ' ' || entry[k] == '\t' || entry[k] == '\r' || entry[k] == '\n')
      {
        ++k;
        continue;
      }
      size_t e = k;
      while (e < entry.size() && isIdentChar(entry[e]))
        ++e;
      std::string word = entry.substr(k, e - k);
      k = entry.find_first_not_of(" \t\r\n", e);
      if ((word != "__attribute__" && word != "__declspec") || k == std::string::npos || entry[k] != '(')
        return false;
      int depth = 0;
      for (; k < entry.size(); ++k)
        if (size_t literal = quotedEnd(entry, k); literal != std::string::npos)
          k = literal - 1;
        else if (entry[k] == '(')
          ++depth;
        else if (entry[k] == ')' && --depth == 0)
          break;
        else if (isIdentChar(entry[k]))
        {
          size_t w = k;
          while (k + 1 < entry.size() && isIdentChar(entry[k + 1]))
            ++k;
          std::string attribute = entry.substr(w, k + 1 - w);
          if (attribute.size() > 4 && attribute.compare(0, 2, "__") == 0 && attribute.compare(attribute.size() - 2, 2, "__") == 0)
            attribute = attribute.substr(2, attribute.size() - 4);
          if (layoutWords.count(attribute))
            return false;
          if (noreturn && attribute == "noreturn")
            *noreturn = true;
        }
      if (depth != 0)
        return false;
      ++k;
    }
    return true;
  }

  // Whether a macro's entry is one decimal floating literal (a `.` or an exponent in its digits), and then its type, by
  // its suffix (`f` float, `l` long double, `d` double: none), and its value as that type has it.
  bool floatingLiteral(const std::string& entry, char& type, long double& value)
  {
    std::string text = macroTokens(entry);
    while (!text.empty() && text.back() == ' ')
      text.pop_back();
    if (text.empty() || text.front() == ' ')
      return false;
    char last = char(tolower((unsigned char)text.back()));
    type = last == 'f' || last == 'l' ? last : 'd';
    std::string digits = type == 'd' ? text : text.substr(0, text.size() - 1);
    if (digits.empty() || (!isdigit((unsigned char)digits[0]) && digits[0] != '.') || digits.find_first_of(".eE") == std::string::npos ||
        digits.find_first_not_of("0123456789.eE+-") != std::string::npos)
      return false;
    char* end = nullptr;
    value = type == 'f' ? std::strtof(digits.c_str(), &end) : type == 'd' ? std::strtod(digits.c_str(), &end) : std::strtold(digits.c_str(), &end);
    return end == digits.c_str() + digits.size();
  }

  // (two macros of attributes that lay nothing out, or of none, are the same to the conversion: SDL's SDL_DECLSPEC,
  // `__attribute__ ((visibility("default")))` in SDL_begin_code.h and nothing in SDL_internal.h, which defines it
  // first, wherever a header that uses it is included; so are two floating literals of one type and value, written with
  // other digits: glibc's math.h's M_1_PI, `0.31830988618379067154`, and that of Blender's BLI_math_constants.hh where
  // it is undefined, `0.318309886183790671538`, one double; and two texts that a library's system headers say clang
  // compiles as one constant, SystemHeaders::same: FreeBSD's INT_MAX, `__INT_MAX` and `__INT_MAX__`)
  bool sameMacro(const std::optional<std::string>& a, const std::optional<std::string>& b, const SystemHeaders* system = nullptr)
  {
    if (a.has_value() != b.has_value())
      return false;
    if (!a || *a == *b || macroTokens(*a) == macroTokens(*b) || (attributesOnly(*a) && attributesOnly(*b)))
      return true;
    char typeA = 0, typeB = 0;
    long double valueA = 0, valueB = 0;
    if (floatingLiteral(*a, typeA, valueA) && floatingLiteral(*b, typeB, valueB) && typeA == typeB && valueA == valueB)
      return true;
    if (system)
      for (const auto& [x, y] : system->same)
        if (macroTokens(x) == macroTokens(*a) && macroTokens(y) == macroTokens(*b))
          return true;
    return false;
  }

  // A file's configured text (Preprocessed::configured) with its comments and #error and #warning lines spaces, the
  // newlines kept: the lines whose difference changes what the conversion makes of them.
  std::string significantText(const std::string& configured)
  {
    std::string out = configured;
    auto blank = [&](size_t from, size_t to)
    {
      for (size_t k = from; k < to && k < out.size(); ++k)
        if (out[k] != '\n' && out[k] != '\r')
          out[k] = ' ';
    };
    bool lineStart = true;
    for (size_t i = 0; i < out.size();)
    {
      char ch = out[i];
      if (ch == '\n')
      {
        lineStart = true;
        ++i;
        continue;
      }
      if (ch == ' ' || ch == '\t' || ch == '\r')
      {
        ++i;
        continue;
      }
      if (lineStart && ch == '#')
      {
        size_t p = i + 1;
        while (p < out.size() && (out[p] == ' ' || out[p] == '\t'))
          ++p;
        size_t w = p;
        while (p < out.size() && isalpha((unsigned char)out[p]))
          ++p;
        std::string word = out.substr(w, p - w);
        if (word == "error" || word == "warning")
        {
          size_t end = logicalLineEnd(out, i, false);
          blank(i, end);
          i = end;
          continue;
        }
      }
      lineStart = false;
      if (out.compare(i, 2, "//") == 0)
      {
        size_t end = out.find('\n', i);
        end = end == std::string::npos ? out.size() : end;
        blank(i, end);
        i = end;
      }
      else if (out.compare(i, 2, "/*") == 0)
      {
        size_t close = out.find("*/", i + 2);
        size_t end = close == std::string::npos ? out.size() : close + 2;
        blank(i, end);
        i = end;
      }
      else if (size_t literal = quotedEnd(out, i); literal != std::string::npos) // (none in `1'000`)
        i = literal;
      else
        ++i;
    }
    return out;
  }

  // The identifiers of the code [from, to) of s, and their offsets, with comments, strings, characters and numbers
  // left out; commentOpen: whether a block comment is open where it starts.
  template <typename F>
  void identifiersIn(std::string_view s, size_t from, size_t to, bool commentOpen, F&& f)
  {
    for (size_t i = from; i < to;)
      if (commentOpen)
      {
        size_t close = s.find("*/", i);
        if (close == std::string_view::npos || close >= to)
          return;
        commentOpen = false;
        i = close + 2;
      }
      else if (s.compare(i, 2, "/*") == 0)
      {
        commentOpen = true;
        i += 2;
      }
      else if (s.compare(i, 2, "//") == 0)
        return;
      else if (size_t literal = quotedEnd(s, i); literal != std::string::npos)
        i = literal;
      else if (isIdentChar(s[i]) && !isdigit((unsigned char)s[i]))
      {
        size_t n = i;
        while (i < to && isIdentChar(s[i]))
          ++i;
        f(std::string(s.substr(n, i - n)), n);
      }
      else if (isdigit((unsigned char)s[i]) || (s[i] == '.' && i + 1 < to && isdigit((unsigned char)s[i + 1])))
      {
        // (a number, with its suffix and its exponent's sign: `1e-5f`, `0x1p+3`)
        for (++i; i < to && (isIdentChar(s[i]) || s[i] == '.' || (s[i] == '\'' && isDigitSeparator(s, i)) ||
                             ((s[i] == '+' || s[i] == '-') && strchr("eEpP", s[i - 1]))); ++i)
          ;
      }
      else
        ++i;
  }

  // Whether an object-like macro's text is an operand where its name stands, as the name alone reads: a constant, a
  // function's or a variable's name, an expression; the parse reads the name so, and the conversion keeps it. Not a text
  // of nothing, of a declaration's or a statement's words, a list's, one of unbalanced parentheses, nor where a macro of
  // its words (table's) is such a one, or is a function-like one that a use's own `(` calls.
  bool operandText(std::string_view s, const MacroTable& table, int depth = 0)
  {
    static const std::set<std::string, std::less<>> declares = {
      "alignas", "asm", "auto", "bool", "break", "case", "catch", "char", "class", "concept", "const", "constexpr", "consteval",
      "constinit", "continue", "decltype", "default", "delete", "do", "double", "else", "enum", "explicit", "extern", "final",
      "float", "for", "friend", "goto", "if", "inline", "int", "long", "mutable", "namespace", "new", "noexcept", "operator",
      "override", "private", "protected", "public", "register", "requires", "return", "short", "signed", "static",
      "static_assert", "struct", "switch", "template", "thread_local", "throw", "try", "typedef", "typename", "union",
      "unsigned", "using", "virtual", "void", "volatile", "while", "__attribute__", "__declspec", "__extension__",
      "__forceinline", "__inline", "__inline__", "__pragma", "__restrict", "__restrict__", "_Pragma"};
    if (depth > 8)
      return false;
    int nesting = 0, choices = 0;
    bool operand = false, literal = false; // (after an operand, a string literal)
    for (size_t i = 0; i < s.size();)
    {
      const char c = s[i];
      if (isspace((unsigned char)c) || c == '\\')
        ++i;
      else if (size_t end = quotedEnd(s, i); end != std::string_view::npos)
      {
        if (operand && !literal)
          return false;
        i = end;
        operand = true;
        literal = c == '"';
      }
      else if (isIdentChar(c) || (c == '.' && i + 1 < s.size() && isdigit((unsigned char)s[i + 1])))
      {
        if (operand && !literal)
          return false;
        const size_t from = i;
        const bool number = !isalpha((unsigned char)c) && c != '_';
        while (i < s.size() && (isIdentChar(s[i]) || (number && (s[i] == '.' || (s[i] == '\'' && isDigitSeparator(s, i)) ||
                                                                 ((s[i] == '+' || s[i] == '-') && strchr("eEpP", s[i - 1]))))))
          ++i;
        operand = true;
        literal = false;
        if (number || (i < s.size() && (s[i] == '"' || s[i] == '\''))) // (a literal's prefix)
        {
          operand = number;
          continue;
        }
        const std::string word(s.substr(from, i - from));
        if (declares.count(word))
          return false;
        if (auto m = table.find(word); m != table.end())
        {
          const bool called = isFunctionMacroEntry(m->second);
          const size_t next = s.find_first_not_of(" \t\r\n\\", i);
          if (called && (next == std::string_view::npos || s[next] != '('))
          {
            if (next == std::string_view::npos)
              return false;
          }
          else if (!operandText(called ? std::string_view(m->second).substr(m->second.find(functionMacroMark, 1) + 1) : std::string_view(m->second),
                                table, depth + 1))
            return false;
        }
      }
      else if (c == '(' || c == '[')
      {
        ++nesting;
        ++i;
        operand = false;
      }
      else if (c == ')' || c == ']')
      {
        if (--nesting < 0)
          return false;
        ++i;
        operand = true;
        literal = false;
      }
      else if (c == ';' || c == '{' || c == '}' || c == '#' || (c == ',' && nesting == 0))
        return false;
      else
      {
        const bool qualifies = s.compare(i, 2, "::") == 0;
        choices += c == '?';
        if (c == ':' && !qualifies && choices-- == 0)
          return false;
        i += qualifies ? 2 : 1;
        operand = false;
      }
    }
    return operand && nesting == 0;
  }

  // A use of a macro (its name, and a function-like one's arguments) as C++ has it where the macros are table's, every
  // macro in it written out but those that system headers define, whose uses the conversion writes itself, and, where C++
  // has the same either way, constants (operandText), which keep their names. Nothing where a name in it is made of its
  // line's number, or has its place's count (__COUNTER__), or IfEval::writeOutMacros does not read it.
  std::optional<std::string> macroUseText(const std::string& use, const MacroTable& table, const std::set<std::string>& system)
  {
    bool constants = false;
    const std::function<bool(const std::string&, const std::string&)> systems = [&](const std::string& name, const std::string&)
    {
      return system.count(name) != 0;
    };
    const std::function<bool(const std::string&, const std::string&)> kept = [&](const std::string& name, const std::string& entry)
    {
      const bool constant = !isFunctionMacroEntry(entry) && operandText(entry, table);
      constants = constants || constant;
      return constant || system.count(name) != 0;
    };
    auto withoutSpaces = [](const std::string& s)
    {
      std::string out;
      for (size_t i = 0; i < s.size(); ++i)
        if (s[i] != ' ' || (i > 0 && i + 1 < s.size() && isIdentChar(s[i - 1]) && isIdentChar(s[i + 1])))
          out += s[i];
      return out;
    };
    std::string written, named, again;
    if (!IfEval::writeOutMacros(use, table, written, nullptr, true, &systems))
      return std::nullopt;
    if (IfEval::writeOutMacros(use, table, named, nullptr, true, &kept) && constants &&
        IfEval::writeOutMacros(named, table, again, nullptr, true, &systems) && withoutSpaces(again) == withoutSpaces(written))
      written = std::move(named);
    bool counts = false;
    identifiersIn(written, 0, written.size(), false, [&](const std::string& word, size_t)
    {
      counts = counts || word.find("__COUNTER__") != std::string::npos || (word != "__LINE__" && word.find("__LINE__") != std::string::npos);
    });
    if (counts)
      return std::nullopt;
    while (!written.empty() && written.back() == ' ')
      written.pop_back();
    return written;
  }

  // What a use of an object-like macro of names (SourceConfiguration's braceMacros) is where the macros are table's: its
  // text on one line, the uses of such macros in it written out in turn, as the preprocessor rescans it, but those of
  // hidden (the ones being written out, whose own names C leaves in their expansion).
  std::string braceMacroText(const std::string& body, const MacroTable& table, const std::set<std::string>& names,
                             std::set<std::string>& hidden)
  {
    std::string out;
    size_t from = 0;
    identifiersIn(body, 0, body.size(), false, [&](const std::string& name, size_t at)
    {
      if (!names.count(name) || hidden.count(name))
        return;
      auto t = table.find(name);
      if (t == table.end() || isFunctionMacroEntry(t->second))
        return;
      out.append(body, from, at - from);
      hidden.insert(name);
      out += braceMacroText(t->second, table, names, hidden);
      hidden.erase(name);
      from = at + name.size();
    });
    out.append(body, from, std::string::npos);
    // (its spaces outside its literals one each, its line breaks among them)
    std::string text;
    for (size_t i = 0; i < out.size(); ++i)
      if (out[i] == ' ' || out[i] == '\t' || out[i] == '\r' || out[i] == '\n')
      {
        if (!text.empty() && text.back() != ' ')
          text += ' ';
      }
      else if (size_t literal = quotedEnd(out, i); literal != std::string::npos)
      {
        text.append(out, i, literal - i);
        i = literal - 1;
      }
      else
        text += out[i];
    while (!text.empty() && text.back() == ' ')
      text.pop_back();
    // (a namespace's name that macros make, json.hpp's `inline namespace NLOHMANN_JSON_NAMESPACE_CONCAT(
    // NLOHMANN_JSON_ABI_TAGS, NLOHMANN_JSON_NAMESPACE_VERSION) {`, written out whole, as C has it: `json_abi_v3_11_3`,
    // where it is a name so, or names joined by `::`; also one whose `{` stands after the use, toml++'s
    // `inline namespace TOML_CONCAT(TOML_EVAL_BOOL_, TOML_EXCEPTIONS)(impl_ex, impl_noex)`)
    std::vector<std::pair<size_t, size_t>> made; // (from `namespace` to its `{`, or the text's end)
    identifiersIn(text, 0, text.size(), false, [&](const std::string& word, size_t at)
    {
      const size_t from = at + word.size(), open = std::min(text.find('{', from), text.size());
      if (word == "namespace" && text.find('(', from) < open)
        made.push_back({from, open});
    });
    for (auto m = made.rbegin(); m != made.rend(); ++m)
    {
      std::string written, name;
      if (!IfEval::writeOutMacros(text.substr(m->first, m->second - m->first), table, written, nullptr, true))
        continue;
      bool nameNext = true;
      size_t k = 0;
      while (k < written.size())
        if (isspace((unsigned char)written[k]))
          ++k;
        else if (nameNext && (isalpha((unsigned char)written[k]) || written[k] == '_'))
        {
          size_t e = k;
          while (e < written.size() && isIdentChar(written[e]))
            ++e;
          name.append(written, k, e - k);
          k = e;
          nameNext = false;
        }
        else if (!nameNext && written.compare(k, 2, "::") == 0)
        {
          name += "::";
          k += 2;
          nameNext = true;
        }
        else
          break;
      if (k == written.size() && !nameNext)
        text.replace(m->first, m->second - m->first, " " + name + (m->second < text.size() ? " " : ""));
    }
    return text;
  }

  // A macro's value in a message: `undefined`, `defined` (as nothing), its text, or a function-like macro's (its first
  // 60 characters).
  std::string shownMacro(const std::optional<std::string>& v)
  {
    if (!v)
      return "undefined";
    if (v->empty())
      return "defined";
    // (a value over lines on one: its spaces one each)
    auto oneLine = [](const std::string& text)
    {
      std::string out;
      for (char ch : text)
        if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n')
          out += ch;
        else if (!out.empty() && out.back() != ' ')
          out += ' ';
      while (!out.empty() && out.back() == ' ')
        out.pop_back();
      return out;
    };
    if (!isFunctionMacroEntry(*v))
      return "`" + oneLine(*v) + "`";
    std::string body = oneLine(v->substr(v->find(functionMacroMark, 1) + 1));
    return body.empty() ? std::string("a function-like macro of nothing")
                        : "a function-like macro of `" + (body.size() > 60 ? body.substr(0, 60) + " ..." : body) + "`";
  }

  // Whether the `{` at `brace` of a text (significantText's) opens a class's, a struct's, a union's or an enum's
  // members: what is before it, from the end of the declaration before it (a `;`, a `{` or a `}`, a directive's line, an
  // access specifier), is `[template<...>] [typedef] class|struct|union|enum [class|struct] [attributes] [NAME]
  // [final] [: BASES]`, NAME one name, qualified or with template arguments. Anything else is code: a function's body,
  // an initializer's braces (`struct X x{...}` too), a statement's block, and a class whose head names more, a macro
  // before its name (`class EXPORT Name {`).
  bool membersBrace(const std::string& text, size_t brace)
  {
    // (the logical line that ends at `end` (a newline's offset) is a directive's: its first line begins with `#`)
    auto directiveEndingAt = [&](size_t end)
    {
      size_t begin = end;
      for (;;)
      {
        while (begin > 0 && text[begin - 1] != '\n')
          --begin;
        // (a line after one that ends with `\` continues it)
        size_t previous = begin >= 1 ? begin - 1 : 0;
        while (previous > 0 && (text[previous - 1] == '\r' || text[previous - 1] == ' ' || text[previous - 1] == '\t'))
          --previous;
        if (begin == 0 || previous == 0 || text[previous - 1] != '\\')
          break;
        begin = previous - 1;
      }
      size_t first = text.find_first_not_of(" \t", begin);
      return first < end && text[first] == '#';
    };
    size_t start = brace;
    int parens = 0;
    while (start > 0)
    {
      char ch = text[start - 1];
      if (ch == '\n' && directiveEndingAt(start - 1))
        break;
      if (parens == 0 && (ch == ';' || ch == '{' || ch == '}'))
        break;
      parens += ch == ')' ? 1 : ch == '(' ? -1 : 0;
      --start;
    }
    // (its tokens: names, `::`, and single characters but string literals', which only an attribute has here)
    std::vector<std::string> tokens;
    for (size_t i = start; i < brace;)
      if (isspace((unsigned char)text[i]))
        ++i;
      else if (isIdentChar(text[i]))
      {
        size_t from = i;
        while (i < brace && isIdentChar(text[i]))
          ++i;
        tokens.push_back(text.substr(from, i - from));
      }
      else if (text.compare(i, 2, "::") == 0)
      {
        tokens.push_back("::");
        i += 2;
      }
      else if (text[i] == '"')
      {
        const size_t from = i;
        i = std::min(quotedEnd(text, i), brace);
        tokens.push_back(text.substr(from, i - from));
      }
      else
        tokens.push_back(std::string(1, text[i++]));
    size_t t = 0;
    auto is = [&](const char* token) { return t < tokens.size() && tokens[t] == token; };
    auto name = [&] { return t < tokens.size() && (isalpha((unsigned char)tokens[t][0]) || tokens[t][0] == '_'); };
    // (past brackets from an opening one at t: `<` `>` nesting with `(` `)` and `[` `]`, a `>` inside parentheses
    // closing nothing; false if they do not close)
    auto skipBrackets = [&]
    {
      std::vector<char> open;
      do
      {
        const std::string& token = tokens[t++];
        if (token == "<" || token == "(" || token == "[")
          open.push_back(token[0]);
        else if ((token == ">" && open.back() == '<') || (token == ")" && open.back() == '(') || (token == "]" && open.back() == '['))
          open.pop_back();
        else if (token == ")" || token == "]")
          return false;
      } while (!open.empty() && t < tokens.size());
      return open.empty();
    };
    auto attributes = [&]
    {
      for (;;)
        if (is("[") && t + 1 < tokens.size() && tokens[t + 1] == "[")
        {
          if (!skipBrackets())
            return false;
        }
        else if ((is("alignas") || is("__attribute__") || is("__declspec")) && t + 1 < tokens.size() && tokens[t + 1] == "(")
        {
          ++t;
          if (!skipBrackets())
            return false;
        }
        else
          return true;
    };
    while ((is("public") || is("protected") || is("private")) && t + 1 < tokens.size() && tokens[t + 1] == ":")
      t += 2;
    if (is("template"))
    {
      ++t;
      if (!is("<") || !skipBrackets())
        return false;
    }
    if (is("typedef"))
      ++t;
    if (!attributes())
      return false;
    bool isEnum = is("enum");
    if (!is("class") && !is("struct") && !is("union") && !isEnum)
      return false;
    ++t;
    if (isEnum && (is("class") || is("struct")))
      ++t;
    if (!attributes())
      return false;
    // (its name: `::`-joined names, each perhaps with template arguments)
    if (is("::"))
      ++t;
    while (name() && !is("final"))
    {
      ++t;
      if (is("<") && !skipBrackets())
        return false;
      if (!is("::"))
        break;
      ++t;
    }
    if (!isEnum && is("final"))
      ++t;
    if (is(":"))
    {
      for (++t; t < tokens.size();)
        if (name() || is("::") || is(",") || is("."))
          ++t;
        else if (!is("<") || !skipBrackets())
          return false;
    }
    return t == tokens.size();
  }

  // The names of macros whose value where a file includes a header may not be one that a header gives where the converter
  // preprocessed it (preprocessText's `perturbed`), and whether a line of the file's own, or of one that includes it, says so
  // rather than a header's that it includes, after another header's.
  using PerturbedMacros = std::map<std::string, bool>;

  // How C's preprocessing of a header at an #include (`here`: preprocessText's run of it with `converted`) differs
  // from the converter's (`header`, which it converts) in what the conversion makes of its lines, or empty: a line
  // C reads that the converter dropped or the other way round, comments and #error and #warning lines aside (a
  // group it skips not as one it read before: Preprocessed::notReread), and a line of its code that uses a macro its
  // lines have otherwise there (a #define or #undef either way, a group read before with other macros, what it leaves
  // defined after it), or a macro of its own made of one. `table`: the includer's macros at the #include.
  // `afterward`: the macros the includer has otherwise after the #include, either way: C's value, the converter's.
  // `membersMayDiffer`: C reads it otherwise here only by predefines that some files' builds lack (file-undefines.txt):
  // a class's, a struct's, a union's or an enum's members that the converter read and C skips here are no difference,
  // the program having one class, of the predefine, as the build's implementation of the class has it (Blender's
  // GHOST_IWindow, whose input method functions the GPU module's files, built without WITH_INPUT_IME, do not see;
  // GHOST_Types.hh's NDOF events, after which the next events' values are others in those files' builds than in GHOST's).
  // The lines of a function or an initializer still differ. `system`: the library's system headers (sameMacro).
  // `perturbed`: the includer's; a use of one that other headers have changed is no difference, its text there being given
  // by the place (SourceConfiguration's findGivenMacros, which has an error where two places give a header two).
  std::string headerDifference(const Preprocessed& header, const Preprocessed& here, const MacroTable& table,
                               std::map<std::string, std::pair<std::optional<std::string>, std::optional<std::string>>>* afterward = nullptr,
                               bool membersMayDiffer = false, const SystemHeaders* system = nullptr,
                               const PerturbedMacros* perturbed = nullptr)
  {
    const std::string& is = here.configured;
    auto lineOf = [&](size_t offset) { return std::to_string(1 + std::count(is.begin(), is.begin() + std::min(offset, is.size()), '\n')); };
    // (what it leaves defined: the includer's macros after it, either way)
    std::map<std::string, std::string> leaves;
    {
      // (the includer's table with what each run leaves: only the names either sets differ)
      auto after = [&](const Preprocessed& run, const std::string& name) -> std::optional<std::string>
      {
        if (auto d = run.defined.find(name); d != run.defined.end())
          return d->second;
        if (run.undefined.count(name))
          return std::nullopt;
        auto t = table.find(name);
        return t == table.end() ? std::nullopt : std::optional<std::string>(t->second);
      };
      auto compare = [&](const std::string& name)
      {
        std::optional<std::string> converted = after(header, name), c = after(here, name);
        if (!sameMacro(converted, c, system) && !leaves.count(name))
        {
          leaves[name] = "it is " + shownMacro(c) + " after it here, and " + shownMacro(converted) + " where the converter preprocessed it";
          if (afterward)
            (*afterward)[name] = {c, converted};
        }
      };
      for (const Preprocessed* run : {&header, &here})
      {
        for (const auto& [name, body] : run->defined)
          compare(name);
        for (const std::string& name : run->undefined)
          compare(name);
      }
    }
    std::string was = significantText(header.configured), now = header.configured == is ? was : significantText(is);
    // (the braces open before a code line: extern "C"'s and a namespace's, which hold top-level declarations, a class's,
    // a struct's, a union's or an enum's, which hold its members (membersBrace), and a function's, an initializer's or a
    // statement's, which hold code; a directive's line's are none)
    enum class Brace : uint8_t { Declarations, Members, Code };
    using Braces = std::vector<Brace>;
    auto topLevel = [](const Braces& b) { return std::all_of(b.begin(), b.end(), [](Brace x) { return x == Brace::Declarations; }); };
    // (and no code's: top-level declarations, or a class's or an enum's members, which differ only where !membersMayDiffer)
    auto declarations = [&](const Braces& b)
    { return membersMayDiffer ? std::none_of(b.begin(), b.end(), [](Brace x) { return x == Brace::Code; }) : topLevel(b); };
    auto scanBraces = [](const std::string& text, size_t from, size_t to, Braces& braces)
    {
      for (size_t i = from; i < to; ++i)
        if (size_t literal = quotedEnd(text, i); literal != std::string::npos)
          i = literal - 1;
        else if (text[i] == '}' && !braces.empty())
          braces.pop_back();
        else if (text[i] == '{')
        {
          size_t k = i;
          auto back = [&]
          {
            while (k > 0 && isspace((unsigned char)text[k - 1]))
              --k;
          };
          back();
          bool holdsDeclarations = false;
          if (k > 0 && text[k - 1] == '"') // (extern "C" {, extern "C++" {)
          {
            size_t quote = text.rfind('"', k - 2);
            k = quote == std::string::npos ? 0 : quote;
            back();
            holdsDeclarations = k >= 6 && text.compare(k - 6, 6, "extern") == 0;
          }
          else
          {
            size_t e = k;
            while (k > 0 && isIdentChar(text[k - 1]))
              --k;
            std::string word = text.substr(k, e - k);
            if (word != "namespace")
            {
              // (its name, qualified too, C++17's nested namespace definition, `namespace blender::ed {`, and C++20's
              // `namespace a::inline b {`: until 2026-12-08 the word before the last name was read, `::`, so a header's
              // lines inside such a block were taken for a class's or a function's, and differences of declarations
              // there, which kpp has for every file, were errors)
              // (k: where the name read so far begins)
              auto colons = [&] { return k >= 2 && text[k - 1] == ':' && text[k - 2] == ':'; };
              for (;;)
              {
                size_t at = k;
                back();
                if (colons())
                {
                  k -= 2;
                  back();
                  size_t end = k;
                  while (k > 0 && isIdentChar(text[k - 1]))
                    --k;
                  if (k < end)
                    continue;
                }
                else
                {
                  // (`inline` after `::`)
                  size_t end = k;
                  while (k > 0 && isIdentChar(text[k - 1]))
                    --k;
                  if (end - k == 6 && text.compare(k, 6, "inline") == 0)
                  {
                    size_t inlineAt = k;
                    back();
                    if (colons())
                    {
                      k = inlineAt;
                      continue;
                    }
                  }
                }
                k = at;
                break;
              }
              back();
              e = k;
              while (k > 0 && isIdentChar(text[k - 1]))
                --k;
              word = text.substr(k, e - k);
            }
            holdsDeclarations = word == "namespace";
          }
          braces.push_back(holdsDeclarations ? Brace::Declarations : membersBrace(text, i) ? Brace::Members : Brace::Code);
        }
    };
    // (the braces before offset `to` of a text)
    auto bracesAt = [&](const std::string& text, size_t to)
    {
      Braces braces;
      for (size_t pos = 0; pos < to && pos < text.size();)
      {
        size_t end = logicalLineEnd(text, pos, false);
        size_t p = text.find_first_not_of(" \t\r\n", pos);
        if (p < end && text[p] != '#')
          scanBraces(text, pos, std::min(end, to), braces);
        pos = end + 1;
      }
      return braces;
    };
    // (a group C skips that it did not read before: declarations at the top level, which the converted program has
    // for every file, as kpp has every top-level name (vorbisfile.h's static callbacks, which vorbisfile.c leaves
    // out by OV_EXCLUDE_STATIC_CALLBACKS), or lines of a class, a function or an initializer, which differ)
    for (const Preprocessed::NotReread& group : here.notReread)
      if (!declarations(bracesAt(was, group.begin)) || !declarations(bracesAt(was, group.end)))
        return "line " + lineOf(group.begin) + " is dropped here, and read where the converter preprocessed it: " + group.why +
               ", and they are lines of a class, a function or an initializer";
    struct Otherwise
    {
      size_t at;
      std::string how;
    };
    std::map<std::string, Otherwise> otherwise; // (a macro its lines have otherwise here, from where, and how)
    auto note = [&](const std::string& name, size_t at, const std::string& how)
    {
      auto [it, added] = otherwise.emplace(name, Otherwise{at, how});
      if (!added && at < it->second.at)
        it->second = {at, how};
    };
    auto directiveWord = [](const std::string& text, size_t p, size_t end)
    {
      p = text.find_first_not_of(" \t", p + 1);
      size_t w = p;
      while (p < end && isalpha((unsigned char)text[p]))
        ++p;
      return std::make_pair(text.substr(w, p - w), p);
    };
    auto identifierAt = [](const std::string& text, size_t p)
    {
      p = text.find_first_not_of(" \t", p);
      size_t n = p;
      while (p < text.size() && isIdentChar(text[p]))
        ++p;
      return n == std::string::npos ? std::string() : text.substr(n, p - n);
    };
    // (its lines, a run of them that differ at a time: C reads it and the converter dropped it, or the other way round.
    // Top-level declarations C does not read here are the converted program's for every file, as kpp has every
    // top-level name (curl's smb.h's structs, which smb.c alone reads); those C reads that the converter dropped are
    // function declarations, which kpp's order-independent names do without (opus_custom.h's, of celt_encoder.c's
    // static functions, which only it reads), or differ (another definition of a name, a member, a statement). A
    // #define or #undef is a macro its lines have otherwise.)
    struct Run
    {
      size_t at = SIZE_MAX; // (its first line, SIZE_MAX for none)
      bool read = false;
      Braces before;
      bool declarations = true; // (C reads it: no braces, no initializer, no typedef)
    } run;
    Braces bracesWas, bracesNow;
    auto endRun = [&]() -> std::string
    {
      if (run.at == SIZE_MAX)
        return std::string();
      bool ok = run.read ? topLevel(run.before) && run.declarations : declarations(run.before) && declarations(bracesWas);
      size_t at = run.at;
      bool read = run.read;
      run = Run();
      if (ok)
        return std::string();
      return "line " + lineOf(at) + (read ? " is read here, and dropped where the converter preprocessed it" : " is dropped here, and read where the converter preprocessed it");
    };
    for (size_t pos = 0; pos < was.size() && was != now;)
    {
      size_t end = std::max(logicalLineEnd(was, pos, false), logicalLineEnd(now, pos, false));
      size_t pWas = was.find_first_not_of(" \t\r\n", pos), pNow = now.find_first_not_of(" \t\r\n", pos);
      bool codeWas = pWas < end && was[pWas] != '#', codeNow = pNow < end && now[pNow] != '#';
      if (was.compare(pos, end - pos, now, pos, end - pos) != 0)
      {
        bool read = pNow < end;
        const std::string& text = read ? now : was;
        size_t p = read ? pNow : pWas;
        if (text[p] == '#')
        {
          auto [word, after] = directiveWord(text, p, end);
          if (word == "define" || word == "undef")
            note(identifierAt(text, after), p, "its line " + lineOf(p) + ", which " + word + "s it," +
                                                   (read ? " is read here, and dropped where the converter preprocessed it" : " is dropped here, and read where the converter preprocessed it"));
          else if (word == "pragma" && identifierAt(text, after) == "pack")
            return "line " + lineOf(p) + (read ? " is read here, and dropped where the converter preprocessed it" : " is dropped here, and read where the converter preprocessed it");
        }
        else
        {
          if (run.at != SIZE_MAX && run.read != read)
            if (std::string why = endRun(); !why.empty())
              return why;
          if (run.at == SIZE_MAX)
          {
            run.at = p;
            run.read = read;
            run.before = read ? bracesNow : bracesWas;
          }
          if (read)
            for (size_t i = p; i < end && run.declarations; ++i)
              if (text[i] == '{' || text[i] == '}' || text[i] == '=' ||
                  (text.compare(i, 7, "typedef") == 0 && (i == 0 || !isIdentChar(text[i - 1])) && !isIdentChar(text[std::min(i + 7, end)])))
                run.declarations = false;
        }
      }
      else if (codeWas)
        if (std::string why = endRun(); !why.empty())
          return why;
      if (codeWas)
        scanBraces(was, pos, end, bracesWas);
      if (codeNow)
        scanBraces(now, pos, end, bracesNow);
      pos = end + 1;
    }
    if (std::string why = endRun(); !why.empty())
      return why;
    for (const Preprocessed::Changed& changed : here.rereadChanged)
      note(changed.name, changed.at, "a group of its lines from line " + lineOf(changed.at) + ", which C skips here, sets it " +
                                         shownMacro(changed.lines) + ", and it is " + shownMacro(changed.here) + " here");
    for (const auto& [name, how] : leaves)
      if (!otherwise.count(name))
        note(name, 0, how);
    if (otherwise.empty())
      return std::string();
    // (the macros of its own made of them, by its #define lines either way: the macro each comes from)
    std::map<std::string, std::string> from;
    for (const auto& [name, o] : otherwise)
      from[name] = name;
    std::vector<std::pair<std::string, std::set<std::string>>> defines;
    for (const std::string* text : {&was, &now})
      for (size_t pos = 0; pos < text->size();)
      {
        size_t end = logicalLineEnd(*text, pos, false);
        size_t p = text->find_first_not_of(" \t\r\n", pos);
        if (p < end && (*text)[p] == '#')
          if (auto [word, after] = directiveWord(*text, p, end); word == "define")
          {
            std::string name = identifierAt(*text, after);
            std::set<std::string> uses;
            for (size_t i = text->find(name, after) + name.size(); i < end;)
              if (isIdentChar((*text)[i]) && !isdigit((unsigned char)(*text)[i]))
              {
                size_t n = i;
                while (i < end && isIdentChar((*text)[i]))
                  ++i;
                uses.insert(text->substr(n, i - n));
              }
              else
                ++i;
            defines.push_back({name, uses});
          }
        pos = end + 1;
      }
    for (bool grew = true; grew;)
    {
      grew = false;
      for (const auto& [name, uses] : defines)
        if (!from.count(name))
          for (const std::string& use : uses)
            if (auto f = from.find(use); f != from.end())
            {
              from[name] = f->second;
              grew = true;
              break;
            }
    }
    // (its code that uses one after it is otherwise, strings and characters aside: lines C reads here, which are
    // the converter's, not those of a group C skips as read before or as declarations every file has)
    auto skipped = [&](size_t at)
    {
      for (const auto& [begin, end] : here.reread)
        if (at >= begin && at < end)
          return true;
      for (const Preprocessed::NotReread& group : here.notReread)
        if (at >= group.begin && at < group.end)
          return true;
      return false;
    };
    auto givenByPlace = [&](const std::string& name)
    {
      auto macro = perturbed ? perturbed->find(name) : PerturbedMacros::const_iterator();
      return perturbed && macro != perturbed->end() && !macro->second;
    };
    for (size_t pos = 0; pos < was.size();)
    {
      size_t end = logicalLineEnd(was, pos, false);
      size_t p = was.find_first_not_of(" \t\r\n", pos);
      if (p < end && was[p] != '#' && was.compare(pos, end - pos, now, pos, end - pos) == 0 && !skipped(p))
      {
        for (size_t i = p; i < end;)
          if (size_t literal = quotedEnd(was, i); literal != std::string::npos)
            i = literal;
          else if (isIdentChar(was[i]) && !isdigit((unsigned char)was[i]))
          {
            size_t n = i;
            while (i < end && isIdentChar(was[i]))
              ++i;
            std::string use = was.substr(n, i - n);
            if (auto f = from.find(use); f != from.end() && n > otherwise.at(f->second).at && !givenByPlace(f->second))
              return "line " + lineOf(n) + " uses " + use + (use != f->second ? ", a macro of its own made of " + f->second : std::string()) + ", and " +
                     (use != f->second ? f->second : std::string("it")) + " is otherwise there: " + otherwise.at(f->second).how;
          }
          else if (isIdentChar(was[i]))
          {
            while (i < end && (isIdentChar(was[i]) || was[i] == '.'))
              ++i;
          }
          else
            ++i;
      }
      pos = end + 1;
    }
    return std::string();
  }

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
  // `inContext`: a header that an #include reads otherwise than where it was preprocessed (Preprocessed::reads),
  // preprocessed as C does there, with the macros there, which `once` files were included and how deep such headers
  // go; null where it is not one of the converted files. `baseOnce`: the `#pragma once` files included before.
  // `converted`: such a run's file as the converter preprocessed it, whose groups C skips here as read before are
  // taken as it took them (Preprocessed::reread). `basePerturbed`: such a run's names of `base` whose value there no
  // header gives where the converter preprocessed it. `varying`: the names whose value can differ by where a file is
  // included, which a #define or #undef of some file names, or a system header defines (SourceConfiguration's
  // `varying`): the reads of only these are kept (Preprocessed::reads), every name's without it. `fileUndefined`: C++'s
  // predefines that some files' builds lack (SourceConfiguration's, file-undefines.txt): a header that reads otherwise
  // here only names of these may differ here in a class's or an enum's members (headerDifference's membersMayDiffer).
  // `braceMacros`: C++'s macros that open or close braces (SourceConfiguration's), whose uses in the code it keeps, as C
  // has them there (Preprocessed::braceUses).
  // (each with the #include's header as written and whether it is written <header>, which C looks for in the include
  // directories only, never beside the file that includes it; with the `once` files included before there too, and the
  // #include line's offset)
  using IncludedHeader = std::function<const Preprocessed*(const std::string&, bool, const MacroTable&, const std::set<std::string>&,
                                                           const FileSet&, uint32_t)>;
  using HeaderInContext = std::function<std::unique_ptr<Preprocessed>(const std::string&, bool, const MacroTable&, const std::set<std::string>&,
                                                                      const FileSet&, const PerturbedMacros&, uint32_t)>;
  // `includedHere`: told of each #include of a converted header that C reads, not skipping it: the header as `included`
  // gives it, and C's preprocessing of it there where that reads otherwise (inContext's), null where C reads it as the
  // converter did, and the macros there (SourceConfiguration's sites; not an include cycle's run, Preprocessed::atInclude,
  // nor an #include C reads otherwise that inContext does not preprocess, an error).
  using HeaderIncludedHere = std::function<void(const Preprocessed&, const Preprocessed*, const MacroTable&)>;
  Preprocessed preprocessText(std::string_view text, const IncludedHeader& included, const std::set<std::string>* known = nullptr,
                              const MacroTable* base = nullptr, bool c = false, const SystemHeaders* system = nullptr,
                              const std::set<std::string>* baseSystem = nullptr, const HeaderInContext& inContext = nullptr,
                              const FileSet* baseOnce = nullptr, const Preprocessed* converted = nullptr,
                              const PerturbedMacros* basePerturbed = nullptr, const std::set<std::string>* varying = nullptr,
                              const std::set<std::string>* fileUndefined = nullptr, const std::set<std::string>* braceMacros = nullptr,
                              const HeaderIncludedHere* includedHere = nullptr, bool keepUses = false)
  {
    Preprocessed out;
    out.configured = std::string(text);
    if (baseOnce)
      out.once = *baseOnce;
    // (a run of a `#pragma once` file where it is included: C skips the file where it includes itself again)
    if (converted && converted->onceFile != UINT32_MAX)
      out.once.insert(converted->onceFile);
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
      bool parentActive, taken; // (taken: whether C takes one of the chain's groups)
      // (a run of `converted`: the names that made C take a group of the chain the converter's run did not take)
      std::set<std::string> decisive;
      // (a group C skips that the converter's run took, taken as it took it (Preprocessed::reread): its line, the names
      // that make C skip it, the values the names its lines set had before it, and whether it has lines beyond
      // comments, #error, #warning and macros)
      bool forced = false;
      uint32_t forcedAt = 0;
      std::set<std::string> skippedFor;
      struct Before
      {
        std::optional<std::string> value;
        bool system, undefined; // (in systemDefined, in out.undefined)
      };
      std::map<std::string, Before> before;
      bool content = false;
    };
    std::vector<Level> stack;
    size_t forcedOpen = 0; // (the levels of stack whose group is forced)
    bool active = true;
    size_t dropStart = SIZE_MAX;
    std::string guard; // the symbol of a #ifndef that the next directive may define, as a guard
    size_t guardNote = SIZE_MAX;
    bool guardHoldsRest = false; // (C: its #if holds the rest of the file, where a #define of (1) is a guard too)
    std::string fileGuard;       // (the name the next directive defines if it is the file's guard: Preprocessed::guard)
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
    // (the names this file's lines and its includes have set: an #if's read of any other is a read of its includer's)
    std::set<std::string> assigned;
    // (the macros C has otherwise here than the converter, which has a header's macros as it preprocessed the header,
    // once: the header, and how (Preprocessed::differing); the names whose value is a #define or #undef of this
    // file's, which its conversion has as its own, and the names each such #define uses; the converter's own run of
    // the file, without `converted`: the first line of its code that uses each, the macro of its own it uses it
    // through, if any, and the header and how)
    std::map<std::string, Preprocessed::Differing> differing;
    std::set<std::string> ownCurrent;
    std::map<std::string, std::set<std::string>> ownUses;
    struct DifferingUse
    {
      uint32_t at;
      std::string name, through;
      Preprocessed::Differing how;
    };
    std::vector<DifferingUse> differingUses;
    // (the macros whose value here may not be one a header gives where the converter preprocessed it: one of this
    // file's lines gives it, or a header after another one, or a header C preprocesses otherwise here leaves it otherwise, or
    // the includer's (basePerturbed). Where a header that sets one is included, C may skip the #include in it that sets it,
    // as one of a header included before (one with a guard), and keep the value here: level.h's `#ifndef LEVEL` `#define
    // LEVEL 1` in a header that includes it, where this file has defined LEVEL 0 and included level.h before. C reads such
    // a header otherwise here than the converter did, which preprocesses it again here.)
    PerturbedMacros perturbed = basePerturbed ? *basePerturbed : PerturbedMacros();
    auto valueOf = [&](const std::string& name) -> std::optional<std::string>
    {
      auto it = table.find(name);
      return it == table.end() ? std::nullopt : std::optional<std::string>(it->second);
    };
    // (a name read here, by an #if line, a system header's `depends` (no origins) or headers it includes, which is the
    // includer's where nothing here has set it before: its value here is the one it has where the file begins; none in
    // a forced group, which C does not read)
    auto addRead = [&](const std::string& name, bool system, std::vector<Preprocessed::Origin> origins)
    {
      if (forcedOpen || assigned.count(name) || (varying && !varying->count(name)))
        return;
      auto it = out.reads.find(name);
      if (it == out.reads.end())
      {
        out.reads.emplace(name, Preprocessed::Read{valueOf(name), system, std::move(origins)});
        return;
      }
      Preprocessed::Read& read = it->second;
      read.system = read.system && system;
      if (read.origins.empty() || origins.empty())
      {
        read.origins.clear();
        return;
      }
      std::vector<Preprocessed::Origin> both;
      std::set_union(read.origins.begin(), read.origins.end(), origins.begin(), origins.end(), std::back_inserter(both));
      if (both.size() > 64)
        both.clear();
      read.origins = std::move(both);
    };
    // (whether C skips a header here: its guard defined, a `#pragma once` file included before)
    auto skipsOrigin = [&](const Preprocessed::Origin& origin)
    {
      return origin.onceFile != UINT32_MAX ? out.once.count(origin.onceFile) : !origin.guard.empty() && table.count(origin.guard) != 0;
    };
    auto skips = [&](const Preprocessed& header) { return skipsOrigin({header.guard, header.onceFile}); };
    // (a macro this file's lines or an include set, before it changes: a line C reads, or one of a forced group's,
    // which C skips here, the value it had before the group)
    auto setting = [&](const std::string& name)
    {
      if (!forcedOpen)
      {
        assigned.insert(name);
        return;
      }
      for (Level& l : stack)
        if (l.forced && !l.before.count(name))
          l.before.emplace(name, Level::Before{valueOf(name), systemDefined.count(name) != 0, out.undefined.count(name) != 0});
    };
    auto shown = [](const std::optional<std::string>& v) { return shownMacro(v); };
    // (a run of `converted`, where a chain's directive at `at` has C take or skip its group, `now`, otherwise than the
    // converter's run did: whether this run takes it)
    auto decide = [&](Level& l, uint32_t at, bool now) -> bool
    {
      if (!converted)
        return now;
      auto it = converted->conditions.find(at);
      // (in a forced group, which C skips here as one it read before, its chains are taken as the converter's run took
      // them, as C read them before, not as the macros here would have them: a header included since may define what
      // they test, gbm.h's __GBM__ before SDL3's SDL_egl.h is included again. Where C read them before otherwise, the
      // #include there preprocesses the header as C does there, and finds it.)
      if (forcedOpen && it != converted->conditions.end())
        return it->second.taken;
      if (it == converted->conditions.end() || it->second.taken == now)
        return now;
      std::set<std::string> readOtherwise;
      for (const auto& [name, value] : it->second.read)
        if (!sameMacro(valueOf(name), value, system))
          readOtherwise.insert(name);
      if (now)
      {
        l.decisive.insert(readOtherwise.begin(), readOtherwise.end());
        return true; // (lines C reads that the converter's run dropped, unless the group has none: an error of the includer's)
      }
      readOtherwise.insert(l.decisive.begin(), l.decisive.end());
      if (readOtherwise.empty())
        return false; // (no name C reads otherwise chose it: lines the converter's run read that C drops, an error of the includer's)
      l.forced = true;
      l.forcedAt = at;
      l.skippedFor = readOtherwise;
      l.before.clear();
      l.content = false;
      ++forcedOpen;
      return true;
    };
    // (the end of a forced group: one C read before, or why it is none; the macros C has after it, as C skips it)
    auto endForced = [&](Level& l, size_t at)
    {
      if (!l.forced)
        return;
      l.forced = false;
      --forcedOpen;
      for (const auto& [name, was] : l.before)
        if (!sameMacro(valueOf(name), was.value, system))
        {
          out.rereadChanged.push_back({l.forcedAt, name, valueOf(name), was.value});
          if (was.value)
            table[name] = *was.value;
          else
            table.erase(name);
          if (was.system)
            systemDefined.insert(name);
          else
            systemDefined.erase(name);
          if (was.undefined)
            out.undefined.insert(name);
          else
            out.undefined.erase(name);
        }
      std::string why;
      if (l.content)
        for (const std::string& name : l.skippedFor)
          if (!l.before.count(name))
          {
            why = "its #if lines read " + name + ", which is " + shown(valueOf(name)) +
                  " here, and its lines do not set it, as those of a group C read before would";
            break;
          }
      if (!why.empty())
        out.notReread.push_back({l.forcedAt, uint32_t(at), why});
      else
        out.reread.push_back({l.forcedAt, uint32_t(at)}); // (with other macros where changed)
      l.before.clear();
    };
    auto evaluate = [&](const std::string& expr, uint32_t at, const std::string& line, std::map<std::string, std::optional<std::string>>* read = nullptr)
    {
      std::set<std::string> undefined, looked;
      IfEval e{expr, table, &undefined, known};
      e.c = c;
      e.system = system;
      e.looked = &looked;
      bool value = e.expression().v != 0;
      bool readToEnd = e.readToEnd();
      // (a line not read macro by macro, read again with its macros written out first, as C reads it:
      // IfEval::writeOutMacros)
      std::string written;
      std::set<std::string> writtenUndefined, writtenLooked;
      if (!readToEnd && IfEval::writeOutMacros(expr, table, written, &writtenLooked))
      {
        IfEval w{written, table, &writtenUndefined, known};
        w.c = c;
        w.system = system;
        w.looked = &writtenLooked;
        bool writtenValue = w.expression().v != 0;
        if (w.readToEnd())
        {
          value = writtenValue;
          readToEnd = true;
          undefined = std::move(writtenUndefined);
          looked = std::move(writtenLooked);
        }
      }
      for (const std::string& name : looked)
      {
        if (read)
          (*read)[name] = valueOf(name);
        addRead(name, false, {});
      }
      if (!readToEnd && !forcedOpen)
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
    // The offsets of the #if lines at the file's top level whose #endif ends the file (only comments after
    // it), the groups that hold the rest of the file: the file's guard's (Preprocessed::guard). C: an #if of `!defined(X)` alone is a guard only there (opus's entcode.h
    // includes its headers, then `#if !defined(_entcode_H)` `# define _entcode_H (1)` to its end), where
    // trio's `#if !defined(TRIO_C99)` `# define TRIO_C99 1` `#endif` is a fallback, a question of its own.
    std::set<size_t> holdRestOfFile; // (also C++'s, for the file's guard)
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
    // (a forced group's line beyond comments, #error, #warning and macros: Level::content)
    auto content = [&]
    {
      for (Level& l : stack)
        if (l.forced)
          l.content = true;
    };
    // (a use of a function-like macro, its name [at, open), its `(` on the line that ends at lineEnd: where its `)` is, npos
    // where there is none, and in `use` its text, its comments and line breaks a space each)
    auto useWithArguments = [&](size_t at, size_t open, size_t lineEnd, std::string& use) -> size_t
    {
      while (open < lineEnd && (text[open] == ' ' || text[open] == '\t'))
        ++open;
      if (open >= lineEnd || text[open] != '(')
        return std::string::npos;
      int depth = 0;
      use = text.substr(at, open - at);
      for (size_t close = open; close < text.size(); ++close)
        if (size_t literal = quotedEnd(text, close); literal != std::string::npos)
        {
          use.append(text, close, literal - close);
          close = literal - 1;
        }
        else if (text.compare(close, 2, "//") == 0)
        {
          size_t commentEnd = text.find('\n', close);
          if (commentEnd == std::string_view::npos)
            return std::string::npos;
          close = commentEnd - 1; // (its line break next)
        }
        else if (text.compare(close, 2, "/*") == 0)
        {
          size_t commentClose = text.find("*/", close + 2);
          if (commentClose == std::string_view::npos)
            return std::string::npos;
          close = commentClose + 1;
          use += ' ';
        }
        else if (text[close] == '\\' && close + 1 < text.size() && text[close + 1] == '\n')
        {
          ++close;
          use += ' ';
        }
        else if (text[close] == '\n')
        {
          if (size_t next = text.find_first_not_of(" \t", close + 1); next != std::string_view::npos && text[next] == '#')
            return std::string::npos;
          use += ' ';
        }
        else if (text[close] == '\r')
          use += ' ';
        else
        {
          use += text[close];
          if (text[close] == '(')
            ++depth;
          else if (text[close] == ')' && --depth == 0)
            return close;
        }
      return std::string::npos;
    };
    // (whether an object-like macro's text ends with the name of a function-like one, or of another object-like one of whose
    // text that is so: C reads the text again with what follows the use, whose `(` calls that macro, as in UI_icons.hh's
    // `DEF_ICON_SCENE(OUTPUT)` after `#define DEF_ICON_SCENE DEF_ICON`)
    auto endsWithFunctionMacro = [&](const std::string& entry)
    {
      const std::string* words = &entry;
      for (int depth = 0; depth < 16; ++depth)
      {
        const size_t to = words->find_last_not_of(" \t\r\n\\") + 1;
        size_t from = to;
        while (from > 0 && isIdentChar((*words)[from - 1]))
          --from;
        const auto m = table.find(words->substr(from, to - from));
        if (from == to || m == table.end())
          return false;
        if (isFunctionMacroEntry(m->second))
          return true;
        words = &m->second;
      }
      return false;
    };
    // (whether the line [from, to) has more than comments and spaces, a block comment open where it starts or not)
    auto hasCode = [&](size_t from, size_t to, bool commentOpen)
    {
      for (size_t i = from; i < to;)
        if (commentOpen)
        {
          size_t close = text.find("*/", i);
          if (close == std::string_view::npos || close >= to)
            return false;
          commentOpen = false;
          i = close + 2;
        }
        else if (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n' || text[i] == '\\')
          ++i;
        else if (text.compare(i, 2, "/*") == 0)
        {
          commentOpen = true;
          i += 2;
        }
        else
          return text.compare(i, 2, "//") != 0;
      return false;
    };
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
        else if (forcedOpen && hasCode(start, end, commentAtStart))
          content();
        else if (!converted && !differing.empty())
          identifiersIn(text, start, end, commentAtStart, [&](const std::string& name, size_t at)
          {
            if (auto d = differing.find(name); d != differing.end())
              differingUses.push_back({uint32_t(at), name, std::string(), d->second});
            if (!ownUses.count(name))
              return;
            // (a macro of its own, made of one, at any depth)
            std::set<std::string> seen = {name};
            std::vector<std::string> next = {name};
            while (!next.empty())
            {
              std::string macro = std::move(next.back());
              next.pop_back();
              if (auto uses = ownUses.find(macro); uses != ownUses.end())
                for (const std::string& use : uses->second)
                  if (seen.insert(use).second)
                  {
                    if (auto d = differing.find(use); d != differing.end())
                      differingUses.push_back({uint32_t(at), use, name, d->second});
                    next.push_back(use);
                  }
            }
          });
        if (active && keepUses)
          identifiersIn(text, start, end, commentAtStart, [&](const std::string& name, size_t at)
          {
            const auto t = table.find(name);
            if (t == table.end() && known && known->count(name))
              out.undefinedMacros.insert(name);
            if (t == table.end() || systemDefined.count(name) || (!isFunctionMacroEntry(t->second) && operandText(t->second, table)))
              return;
            Preprocessed::MacroUse use{uint32_t(at), uint32_t(at + name.size()), name, name, {}};
            if (const bool called = isFunctionMacroEntry(t->second); called || endsWithFunctionMacro(t->second))
            {
              const size_t close = useWithArguments(at, at + name.size(), end, use.text);
              if (close != std::string::npos)
                use.end = uint32_t(close + 1);
              else if (called)
                return;
              else
                use.text = name;
            }
            // (the macros its text reaches: those of its words, of their texts', and so on; a name that `##` makes can be any,
            // so that such a use is written out here, where they all are)
            std::vector<std::string> next = {use.text};
            while (!next.empty())
            {
              const std::string words = std::move(next.back());
              next.pop_back();
              use.written = use.written || words.find("##") != std::string::npos;
              identifiersIn(words, 0, words.size(), false, [&](const std::string& word, size_t)
              {
                if (auto m = table.find(word); m != table.end() && !systemDefined.count(word) && use.table.emplace(word, m->second).second)
                  next.push_back(isFunctionMacroEntry(m->second) ? m->second.substr(m->second.find(functionMacroMark, 1) + 1) : m->second);
              });
            }
            if (use.written)
            {
              std::optional<std::string> written = macroUseText(use.text, table, systemDefined);
              if (!written)
                return;
              use.text = std::move(*written);
              use.table.clear();
            }
            out.macroUses.push_back(std::move(use));
          });
        if (active && braceMacros)
          identifiersIn(text, start, end, commentAtStart, [&](const std::string& name, size_t at)
          {
            if (!braceMacros->count(name))
              return;
            auto t = table.find(name);
            if (t == table.end())
            {
              out.undefinedBraceMacros.insert(name);
              return;
            }
            std::set<std::string> hidden = {name};
            // (an object-like one whose text is the name of a function-like one of them, that one's `(` after it on its
            // line, is a use of that one: Blender's `#define UNUSED_FUNCTION_NO_SLIM UNUSED_FUNCTION` before
            // `(p_chart_...)`, cppBraceMacroNames)
            bool called = isFunctionMacroEntry(t->second);
            if (!called && braceMacros->count(t->second))
              if (auto f = table.find(t->second); f != table.end() && isFunctionMacroEntry(f->second))
              {
                size_t open = at + name.size();
                while (open < end && (text[open] == ' ' || text[open] == '\t'))
                  ++open;
                called = open < end && text[open] == '(';
              }
            if (called)
            {
              // (a function-like one, its `(` on its line, written out with its arguments, as C has it: json.hpp's
              // `JSON_CATCH (std::out_of_range&)`; arguments that go on over lines, oneTBB's `__TBB_requires(
              // tbb::detail::hash_compare<HashCompare, Key> &&` and the line after it, but not past a directive, their
              // comments and line breaks a space each)
              std::string use;
              const size_t close = useWithArguments(at, at + name.size(), end, use);
              if (close == std::string::npos)
                return;
              std::string written;
              // (a function-like one whose text is an `if`'s head, Cycles' `#define IF_KERNEL_NODES_FEATURE(feature) if
              // constexpr ((node_feature_mask & (KERNEL_FEATURE_NODE_##feature)) != 0U)`: written out alone, the macros of
              // its text and of its arguments left as they are, which the conversion keeps, KERNEL_FEATURE_NODE_BSDF a
              // constant)
              bool head = false;
              if (isFunctionMacroEntry(t->second))
              {
                const std::string& entry = t->second;
                size_t first = entry.find_first_not_of(" \t\r\n\\", entry.find(functionMacroMark, 1) + 1), last = first;
                while (last < entry.size() && isIdentChar(entry[last]))
                  ++last;
                std::string_view word =
                  first == std::string::npos ? std::string_view() : std::string_view(entry).substr(first, last - first);
                head = word == "if";
              }
              if (!IfEval::writeOutMacros(use, head ? MacroTable{{name, t->second}} : table, written, nullptr, true))
                return;
              out.braceUses.push_back({uint32_t(at), uint32_t(close + 1), name, braceMacroText(written, table, *braceMacros, hidden)});
              return;
            }
            if (t->second.find("##") == std::string::npos)
              out.braceUses.push_back({uint32_t(at), uint32_t(at + name.size()), name, braceMacroText(t->second, table, *braceMacros, hidden)});
          });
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
      std::string pendingFileGuard = std::move(fileGuard);
      fileGuard.clear();
      if (word == "if" || word == "ifdef" || word == "ifndef")
      {
        bool value = false, taken = false;
        Preprocessed::Condition condition;
        if (active)
        {
          if (word == "if")
          {
            size_t notesBefore = out.notes.size();
            value = evaluate(rest, uint32_t(start), directive, &condition.read);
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
            value = evaluate("defined(" + sym + ")", uint32_t(start), directive, &condition.read);
            if (word == "ifndef")
            {
              value = !value;
              guard = sym;
              guardNote = out.notes.size() > notesBefore ? notesBefore : SIZE_MAX;
            }
          }
          // (the file's guard: G of an `#ifndef G` or `#if !defined(G)` that holds the rest of the file, if the next
          // directive defines it; where G is defined already, a run of the file where an include cycle includes it
          // again (SourceConfiguration's atInclude), the guard by which C skips it there)
          if (holdRestOfFile.count(start) && out.guard.empty() && stack.empty())
            fileGuard = word == "ifndef" ? firstWord(rest) : word == "if" ? negatedDefinedAlone(rest) : std::string();
          condition.taken = value;
          out.conditions[uint32_t(start)] = condition;
        }
        stack.push_back({active, value});
        if (active)
          taken = decide(stack.back(), uint32_t(start), value);
        setActive(active && taken, start);
        blank(start, end);
      }
      else if (word == "elif" || word == "else")
      {
        if (!stack.empty())
        {
          Level& l = stack.back();
          endForced(l, start);
          Preprocessed::Condition condition;
          bool now = l.parentActive && !l.taken && (word == "else" || evaluate(rest, uint32_t(start), directive, &condition.read));
          if (l.parentActive && !l.taken)
          {
            condition.taken = now;
            out.conditions[uint32_t(start)] = condition;
          }
          l.taken = l.taken || now;
          setActive(l.parentActive && decide(l, uint32_t(start), now), start);
        }
        blank(start, end);
      }
      else if (word == "endif")
      {
        if (!stack.empty())
        {
          endForced(stack.back(), start);
          setActive(stack.back().parentActive, start);
          stack.pop_back();
        }
        blank(start, end);
      }
      else if (!active)
      {
        if (word == "define" && !pendingFileGuard.empty() && firstWord(rest) == pendingFileGuard)
          out.guard = pendingFileGuard; // (its guard, the file skipped: above)
        blank(start, end);
      }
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
          setting(name);
          std::string entry = functionLike ? functionMacroEntry(rest.substr(e + 1, close - e - 1), body) : body;
          if (auto was = table.find(name); was != table.end() && !forcedOpen && was->second != entry)
            out.redefined.insert(name);
          table[name] = std::move(entry);
          if (!forcedOpen)
          {
            differing.erase(name);
            perturbed[name] = true;
            ownCurrent.insert(name);
            std::set<std::string>& uses = ownUses[name];
            uses.clear();
            identifiersIn(body, 0, body.size(), false, [&](const std::string& use, size_t) { uses.insert(use); });
            if (functionLike)
              identifiersIn(rest, e + 1, close, false, [&](const std::string& parameter, size_t) { uses.erase(parameter); });
          }
          if (!pendingFileGuard.empty() && name == pendingFileGuard)
            out.guard = name;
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
      else if (word == "pragma" && firstWord(rest) == "once")
        out.pragmaOnce = true;
      else if (word == "undef")
      {
        std::string sym = firstWord(rest);
        setting(sym);
        systemDefined.erase(sym);
        if (table.erase(sym) != 0 && !forcedOpen)
          out.redefined.insert(sym);
        out.undefined.insert(sym); // (one its includer defines too: SDL_close_code.h's `#undef SDL_begin_code_h`)
        if (!forcedOpen)
        {
          differing.erase(sym);
          perturbed[sym] = true;
          ownCurrent.insert(sym);
          ownUses.erase(sym);
        }
      }
      else if (word == "include" && included)
      {
        // (a computed include, `#include FT_FREETYPE_H`: the header its macro's body names here, as C expands it, which
        // this file includes and its conversion imports as any header so named: Preprocessed::computedIncludes)
        std::vector<std::string> looked;
        if (std::string computed = computedInclude(rest, table, looked); !computed.empty())
        {
          out.computedIncludes.emplace(uint32_t(start), computed);
          rest = " " + computed;
        }
        for (const std::string& name : looked)
          addRead(name, false, {});
        size_t open = rest.find_first_of("<\"");
        size_t close = open == std::string::npos ? open : rest.find_first_of(">\"", open + 1);
        if (close != std::string::npos)
        {
          std::string name = rest.substr(open + 1, close - open - 1);
          bool angled = rest[open] == '<';
          const Preprocessed* header = included(name, angled, table, systemDefined, out.once, uint32_t(start));
          if (header && skips(*header))
            ; // (C skips it here: nothing it defines changes)
          else if (header)
          {
            if (header->code && header->guard.empty() && !header->pragmaOnce)
            {
              out.codeIncludes.insert(uint32_t(start));
              out.code = true;
            }
            std::string spelled = rest.substr(open, close - open + 1);
            // (a name it read where it was preprocessed that is otherwise here, but in headers it includes that C skips here)
            std::string otherwise;
            // (and whether every such name is a predefine that some files' builds lack, fileUndefined)
            bool membersMayDiffer = fileUndefined != nullptr;
            // (none in a run of it here, an include cycle's, which is C's preprocessing of it here: Preprocessed::atInclude)
            if (!header->atInclude)
              for (const auto& [readName, read] : header->reads)
                if (!(read.system && systemDefined.count(readName)) && !sameMacro(valueOf(readName), read.value, system) &&
                    (read.origins.empty() || !std::all_of(read.origins.begin(), read.origins.end(), skipsOrigin)))
                {
                  if (otherwise.empty())
                    otherwise = "its #if lines read " + readName + ", which is " + shown(valueOf(readName)) + " here and " + shown(read.value) + " there";
                  if (!fileUndefined || !fileUndefined->count(readName))
                  {
                    membersMayDiffer = false;
                    break;
                  }
                }
            membersMayDiffer = membersMayDiffer && !otherwise.empty();
            // (or it sets a macro this file may have as no header gives it, where the #include in it that sets it may
            // be one C skips here: perturbed)
            // Until 2026-12-29 only one that a line of this file or of its includer's sets: after `#include "limit.h"`,
            // strict.h, which defines LIMIT anew, and users.h, which includes limit.h too, this file's #if lines had
            // limit.h's LIMIT.
            if (otherwise.empty() && !header->atInclude)
              for (const auto& [macro, own] : perturbed)
                if (auto d = header->defined.find(macro); d != header->defined.end() || header->undefined.count(macro))
                {
                  const std::optional<std::string> there =
                    d != header->defined.end() ? std::optional<std::string>(d->second) : std::nullopt;
                  if (!own && sameMacro(valueOf(macro), there, system))
                    continue;
                  otherwise = "it leaves " + macro + " " + shown(there) + " where the converter preprocessed it, and " + macro +
                              " is " + shown(valueOf(macro)) + " here";
                  break;
                }
            // (or it includes a header of an include cycle that C skips here, the header being included already, which the
            // converter preprocessed in it, its macros all defined after it: Preprocessed::cycled. Bullet's
            // btVoronoiSimplexSolver.h includes btSimplexSolverInterface.h, which includes it again: where the former
            // is included first, the latter's #include of it is nothing, and the macros it defines after that #include
            // are not yet defined.)
            if (otherwise.empty() && !header->atInclude)
              for (const Preprocessed::Origin& origin : header->cycled)
                if (skipsOrigin(origin))
                {
                  otherwise = "it includes a header that includes it again (an include cycle), which " + std::string(c ? "C" : "C++") +
                              " skips here, " + (origin.guard.empty() ? std::string("its `#pragma once` file included already") : origin.guard + " being defined") +
                              ", and whose macros the converter has after it";
                  break;
                }
            // C preprocesses it otherwise here: preprocessed so (inContext), taking the groups C skips as read before
            // as the converter's preprocessing took them (Preprocessed::reread). Where its lines and what it defines
            // are then the converter's, which it converts, it reads a value otherwise and makes the same of it, and
            // this file goes on with what C has here. Otherwise the converter would convert the header otherwise than
            // C reads it here: an error.
            std::unique_ptr<Preprocessed> here;
            if (!otherwise.empty() && inContext)
              here = inContext(name, angled, table, systemDefined, out.once, perturbed, uint32_t(start));
            std::map<std::string, std::pair<std::optional<std::string>, std::optional<std::string>>> afterward;
            if (!otherwise.empty() && !here)
              out.includerErrors.push_back({uint32_t(start), name, "an #include of " + spelled + ", which " + (c ? "C" : "C++") + " preprocesses otherwise here than the converter, "
                                                                 "which converts a header once: " + otherwise + ", and the converter does not preprocess it "
                                                                 "here as C does (an #include of itself, or one 200 such headers deep)"});
            if (here)
              if (std::string why = headerDifference(*header, *here, table, &afterward, membersMayDiffer, system, &perturbed);
                  !why.empty())
                out.includerErrors.push_back({uint32_t(start), name, "an #include of " + spelled + ", which " + (c ? "C" : "C++") + " preprocesses otherwise here than the converter, "
                                                                   "which converts a header once: " + otherwise + ", and " + why +
                                                                   (c ? " (includer-headers.txt gives a header the macros of the header its includers include first)" : "")});
            // (what C's preprocessing of it here finds wrong, as one of this file's #include lines: such a run's, or one
            // of an include cycle's)
            if (const Preprocessed* run = here ? here.get() : header->atInclude ? header : nullptr)
            {
              const std::string& is = run->configured;
              auto lineOf = [&](size_t offset) { return std::to_string(1 + std::count(is.begin(), is.begin() + std::min(offset, is.size()), '\n')); };
              for (const auto& [offset, message] : run->systemErrors)
                out.includerErrors.push_back({uint32_t(start), name, "an #include of " + spelled + ", at its line " + lineOf(offset) + " where included here: " + message});
              for (const Preprocessed::IncluderError& error : run->includerErrors)
                out.includerErrors.push_back({uint32_t(start), error.header, "an #include of " + spelled + ", at its line " + lineOf(error.at) + " where included here: " + error.message});
              for (const auto& [offset, line] : run->unread)
                out.includerErrors.push_back({uint32_t(start), name, "an #include of " + spelled + ", whose line " + lineOf(offset) + " here, `" + line +
                                                                   "`, the converter does not read to its end"});
            }
            if (includedHere && !header->atInclude && (here || otherwise.empty()))
              (*includedHere)(*header, here.get(), table);
            const Preprocessed& applied = here ? *here : *header;
            // (a read of this file's includer's is this file's own read, from the header or from those it includes)
            Preprocessed::Origin self{header->guard, header->onceFile};
            for (const auto& [readName, read] : applied.reads)
              addRead(readName, read.system, !read.origins.empty() ? read.origins
                                             : self.guard.empty() && self.onceFile == UINT32_MAX ? std::vector<Preprocessed::Origin>()
                                                                                                  : std::vector<Preprocessed::Origin>{self});
            out.once.insert(applied.once);
            if (header->onceFile != UINT32_MAX)
              out.once.insert(header->onceFile);
            for (const Preprocessed::Origin& origin : applied.cycled)
              if (std::find(out.cycled.begin(), out.cycled.end(), origin) == out.cycled.end())
                out.cycled.push_back(origin);
            for (const auto& [name, body] : applied.defined)
            {
              setting(name);
              if (auto [macro, added] = table.try_emplace(name, body); !added && macro->second != body)
              {
                macro->second = body;
                if (!forcedOpen && !applied.systemDefined.count(name))
                {
                  perturbed.try_emplace(name, false);
                  out.redefined.insert(name);
                }
              }
              out.undefined.erase(name);
              if (applied.systemDefined.count(name))
                systemDefined.insert(name);
              else
                systemDefined.erase(name);
            }
            for (const std::string& name : applied.undefined)
            {
              setting(name);
              if (table.erase(name) != 0 && !forcedOpen)
              {
                perturbed.try_emplace(name, false);
                out.redefined.insert(name);
              }
              out.undefined.insert(name);
              systemDefined.erase(name);
            }
            // (what C has otherwise after it than the converter, as the header leaves it here, the macros the
            // headers it includes leave so too, but a #define or #undef of this file's it leaves as it is)
            if (!forcedOpen)
            {
              for (const std::string& name : applied.redefined)
              {
                perturbed.try_emplace(name, false);
                out.redefined.insert(name);
              }
              for (const auto& [macro, body] : applied.defined)
              {
                differing.erase(macro);
                ownCurrent.erase(macro);
              }
              for (const std::string& macro : applied.undefined)
              {
                differing.erase(macro);
                ownCurrent.erase(macro);
              }
              // (what C's preprocessing of it here leaves otherwise than the converter's)
              for (const auto& [macro, values] : afterward)
                perturbed.try_emplace(macro, true);
              if (!afterward.empty() || !applied.differing.empty())
              {
                std::string chain = "#include of " + spelled + " at line " + std::to_string(1 + std::count(text.begin(), text.begin() + start, '\n'));
                for (const auto& [macro, values] : afterward)
                  if (!ownCurrent.count(macro))
                    differing[macro] = {name, chain, values.first, values.second};
                for (const auto& [macro, d] : applied.differing)
                  if (!ownCurrent.count(macro))
                    differing[macro] = {d.header, chain + " and its " + d.chain, d.c, d.converted};
              }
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
            // (a C++ conversion's: its build, Blender's, with the build's flags)
            std::string build = c ? "the library's C build" : "the build", flags = c ? "the library's flags" : "the build's flags";
            if (system && system->missing.count(name))
              out.systemErrors.push_back({uint32_t(start), "an #include of " + spelled + ", which " + build + " does not find on this platform (" +
                                                               system->file + "): the build takes no branch that includes it"});
            else if (system && system->failing.count(name))
              out.systemErrors.push_back({uint32_t(start), "an #include of " + spelled + ", which does not compile alone with " + flags + " on this platform (" +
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
                  addRead(dependency, true, {}); // (the section C's header takes)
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
                  setting(macro);
                  table[macro] = body;
                  systemDefined.insert(macro);
                }
                for (const std::string& macro : *optimization)
                {
                  setting(macro);
                  table.erase(macro);
                  systemDefined.erase(macro);
                }
              }
            if (c && name == "math.h" && (convertPlatform != "windows" || table.count("_USE_MATH_DEFINES")))
              for (const auto& [constant, value] : mathHeaderConstants)
              {
                setting(constant);
                table[constant] = value;
                systemDefined.insert(constant);
              }
          }
        }
      }
      else if (forcedOpen && word != "error" && word != "warning" && word != "include" && !word.empty())
        content(); // (a #pragma's, a #line's: a group of more than comments and macros)
    }
    if (!active && dropStart != SIZE_MAX)
      out.dropped.push_back({uint32_t(dropStart), uint32_t(text.size())});
    out.code = out.code || textHasCode(out.configured);
    if (auto r = out.guard.empty() ? out.reads.end() : out.reads.find(out.guard); r != out.reads.end() && !r->second.value)
      out.reads.erase(r); // (its guard's #ifndef: C reads it, and skips the file where it is defined)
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
    out.differing = std::move(differing);
    // (its code that uses a macro C has otherwise than the converter, which would convert it with the macro's value
    // where it preprocessed the header that has it, once; but not a system header's string macro that C has as the
    // system header defines it, which the conversion writes at every use as its literals, SystemHeaders::strings:
    // Vulkan's VK_KHR_XLIB_SURFACE_EXTENSION_NAME, which vulkan_xlib.h defines where volk.h includes it, for an includer
    // that defines VK_USE_PLATFORM_XLIB_KHR before it, GHOST_ContextVK.cc; nor C's function-like ones, which the
    // conversion writes out as C has them there: cConfiguredFunctionMacro)
    for (const DifferingUse& use : differingUses)
    {
      if (auto string = system ? system->strings.find(use.name) : std::map<std::string, std::string>::const_iterator();
          system && string != system->strings.end() && use.how.c == string->second)
        continue;
      out.includerErrors.push_back({use.at, use.how.header, "a line of its code that uses " + use.name +
                                                            (use.through.empty() ? std::string() : " (its macro " + use.through + " does)") + ", which " + (c ? "C" : "C++") + " has " +
                                                            shown(use.how.c) + " here, after the " + use.how.chain + ", and the converter " +
                                                            shown(use.how.converted) + ", which converts " + use.how.header +
                                                            " once, preprocessed alone",
                                    use.name, use.how.c, c && cConfiguredFunctionMacro(use.how)});
    }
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
    // GCC's spelling of thread_local (Unreal's UnixPlatformTLS.h and UnixPlatformCrashContext.h), which the parser reads
    // as it (parseDeclSpecifiers).
    {"__thread", "thread_local"},
    // GCC's and clang's spelling of offsetof (Unreal's STRUCT_OFFSET under clang: `__builtin_offsetof(struc, member)`,
    // offsetof elsewhere), which kpp's offsetof is.
    {"__builtin_offsetof", "offsetof"},
    // GCC's null pointer constant, NULL in its stddef.h for C++ (as NULL, below).
    {"__null", "nullptr"},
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
    // <atomic>'s value of a clear std::atomic_flag, which every AtomicFlag is made with.
    {"ATOMIC_FLAG_INIT", "{}"},
    // luaconf.h's number format, a string the import does not make a constant (StringUtil formats
    // numbers as Lua writes them).
    {"LUA_NUMBER_FMT", "\"%.14g\""},
    // guiddef.h's reference to an interface id, which C (and so the import and the COM classes,
    // native/generate_com.py) has as a pointer (GDIPlus's IStream::QueryInterface).
    {"REFIID", "const IID*"},
    // Windows' functions with an A and a W form, as the game's narrow build has them (a wide one's: useTheBuildsWindowsNames).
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

  // knownMacros' Windows functions with an A and a W form: a build that defines UNICODE (Unreal Engine's, kpp
  // --convert-define UNICODE) has the W one, as windows.h names them there, where the game's narrow build has the A one.
  // useTheBuildsWindowsNames, at the start of a conversion, writes those W. Until 2026-11-30 the A one in every build:
  // Unreal's `GetModuleHandle(TEXT("ntdll.dll"))` was GetModuleHandleA of a wide string, "a pointer (const wchar_t*) does
  // not convert to const char*", and its DISPLAY_DEVICE (DISPLAY_DEVICEW in that build) went to EnumDisplayDevicesA.
  const char* const windowsFunctionsOfTwoForms[] = {"LoadLibrary", "GetModuleHandle", "GetModuleHandleEx", "MapVirtualKey",
                                                     "GetModuleFileName", "GetFileAttributes", "GetEnvironmentVariable",
                                                     "WriteConsoleInput", "GetMonitorInfo", "EnumDisplayDevices", "EnumDisplaySettings",
                                                     "GetModuleFileNameEx", "GetFileVersionInfoSize", "GetFileVersionInfo", "VerQueryValue"};

  void useTheBuildsWindowsNames()
  {
    if (!buildDefines().count("UNICODE"))
      return;
    for (const char* name : windowsFunctionsOfTwoForms)
      if (auto known = knownMacros.find(name); known != knownMacros.end() && !known->second.empty() && known->second.back() == 'A')
        known->second.back() = 'W'; // (GetModuleFileNameEx's K32GetModuleFileNameExA too)
  }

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
                                                                  // winuser.h's MAKEINTRESOURCE, which OpenTTD's Windows code
                                                                  // gives its dialogs' and icons' resources: the narrow form, the
                                                                  // wide one in a build that defines UNICODE (wideFunctionMacros)
                                                                  {"MAKEINTRESOURCE", "((LPSTR)((ULONG_PTR)((WORD)($1))))"},
                                                                  // zlib.h's inflateInit, as zlib.h defines it.
                                                                  {"inflateInit", "inflateInit_(($1), ZLIB_VERSION, (int)sizeof(z_stream))"}};
  // knownFunctionMacros' text for a use of the macro name, its entry known (knownFunctionMacroFor), in this build. tchar.h's
  // _T and winnt.h's TEXT are the text as written in the game's narrow build, and wide in one that defines UNICODE (Unreal
  // Engine's, which defines _UNICODE with it, kpp --convert-define UNICODE): `_T("%s")` is `L"%s"`, as tchar.h's
  // `__T(x) L ## x` makes it. Until 2026-12-01 narrow in every build: Unreal's `_tprintf(_T("%s\n"), Data)` was wprintf of
  // a narrow string, "a pointer (const char*) does not convert to const wchar_t* without a cast".
  // And winuser.h's MAKEINTRESOURCE, of two forms: MAKEINTRESOURCEW's where UNICODE is defined (OpenTTD's Windows build),
  // as winuser.h names it there (DialogBox's: wideArgumentMacros).
  const std::map<std::string, std::string> wideFunctionMacros = {{"MAKEINTRESOURCE", "((LPWSTR)((ULONG_PTR)((WORD)($1))))"}};
  const std::string& functionMacroText(const std::string& name, const std::string* known)
  {
    static const std::string wide = "L$1";
    if (!buildDefines().count("UNICODE"))
      return *known;
    if (name == "_T" || name == "TEXT")
      return wide;
    auto w = wideFunctionMacros.find(name);
    return w != wideFunctionMacros.end() ? w->second : *known;
  }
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
    // minwindef.h's MAKEWORD, winnt.h's MAKELCID and winuser.h's DialogBox, which OpenTTD's Windows code uses (WSAStartup's
    // version, its locale ids, its crash dialog): DialogBoxA's, DialogBoxW's in a build that defines UNICODE
    // (wideArgumentMacros). They were undeclared.
    {"MAKEWORD", "((WORD)(((BYTE)(((DWORD_PTR)($1)) & 0xff)) | ((WORD)((BYTE)(((DWORD_PTR)($2)) & 0xff))) << 8))"},
    {"MAKELCID", "((DWORD)((((DWORD)((WORD)($2))) << 16) | ((DWORD)((WORD)($1)))))"},
    {"DialogBox", "DialogBoxParamA(($1), ($2), ($3), ($4), 0)"},
    {"FD_SET", "kppFdSet((SOCKET)($1), (fd_set*)($2))"},
    // winnt.h's InterlockedIncrement and InterlockedDecrement, MSVC intrinsics on x64: the new value,
    // by the atomic add the library's Atomic is made of (stdlib/core/Thread.kpp, codegen's intrinsic).
    {"InterlockedIncrement", "(std::kpp_atomic_add32((long*)($1), 1) + 1)"}, {"InterlockedDecrement", "(std::kpp_atomic_add32((long*)($1), -1) - 1)"},
    {"ZeroMemory", "memset(($1), 0, ($2))"},
    // stdlib.h's element count of an array, as its C definition has it (GraphicsInterfaceDX11's
    // `_countof(lvl)` of the feature levels).
    {"_countof", "(sizeof($1) / sizeof(($1)[0]))"},
    // clang's, GCC's and MSVC's builtin of std::bit_cast, which takes the type as its first argument (Unreal's BitCast):
    // the library's bitCast. It was undeclared.
    {"__builtin_bit_cast", "std::bitCast<$1>($2)"},
    // d3d11.h's inline function, which it has only for C++ (the import's C has none).
    {"D3D11CalcSubresource", "((UINT)($1) + (UINT)($2) * (UINT)($3))"}};

  // sys/select.h's fd_set macros off Windows (--convert-platform linux, freebsd), where a set is an array of bits, as
  // glibc's bits/select.h and FreeBSD's sys/select.h write them (`__FDS_BITS(s)[__FD_ELT(d)] |= __FD_MASK(d)`, by
  // __fd_mask, which both declare; FD_ZERO a set of none): the tables above have Windows', a count and an array of
  // sockets (winsock2.h's, `kppFdSet((SOCKET)(fd), set)`), which OpenTTD's POSIX network code took on Linux (24 errors:
  // its SOCKET is Windows' alone, and Linux's fd_set has no fd_count).
  const std::map<std::string, std::string> posixArgumentMacros = {
    {"FD_ZERO", "(*(fd_set*)($1) = fd_set{})"},
    {"FD_SET", "((void)(((__fd_mask*)($2))[($1) / (8 * (i32)sizeof(__fd_mask))] |= (__fd_mask)1 << (($1) % (8 * (i32)sizeof(__fd_mask)))))"},
    {"FD_CLR", "((void)(((__fd_mask*)($2))[($1) / (8 * (i32)sizeof(__fd_mask))] &= ~((__fd_mask)1 << (($1) % (8 * (i32)sizeof(__fd_mask))))))"},
    {"FD_ISSET",
     "((((__fd_mask*)($2))[($1) / (8 * (i32)sizeof(__fd_mask))] & ((__fd_mask)1 << (($1) % (8 * (i32)sizeof(__fd_mask))))) != 0)"}};

  // macOS's (--convert-platform mac), before posixArgumentMacros': its sys/_types/_fd_def.h's FD_SET, FD_CLR and FD_ISSET
  // call the SDK's inline functions, which check the descriptor against the set's size (`__darwin_fd_set((n), (p))`; its
  // set is an array of __int32_t, and it has no __fd_mask; FD_ZERO is POSIX's), and its sys/_endian.h's byte order,
  // htons, ntohs, htonl and ntohl, is macros alone (no function of those names is declared): libkern's inline functions
  // _OSSwapInt16 and _OSSwapInt32, as `__DARWIN_OSSwapInt16(x)` writes them (its __builtin_constant_p arm is the same
  // value). OpenTTD's network code on macOS, converted as FreeBSD: 13 "'__fd_mask' is not declared", and htons, ntohs and
  // htonl not declared. CoreFoundation's CFSTR("text"), a CFStringRef of a literal, is CFString.h's function where
  // clang's builtin is not (`__CFStringMakeConstantString("" cStr "")`): the same immortal string for the same text (a
  // CFRelease of it does nothing, as of the builtin's), the C import having no function-like macro (OpenTTD's
  // font_osx.cpp, `CFSTR("en")`: "'CFSTR' is not declared").
  const std::map<std::string, std::string> macArgumentMacros = {
    {"FD_SET", "__darwin_fd_set(($1), ($2))"},         {"FD_CLR", "__darwin_fd_clr(($1), ($2))"},
    {"FD_ISSET", "(__darwin_fd_isset(($1), ($2)) != 0)"}, {"htons", "((__uint16_t)_OSSwapInt16($1))"},
    {"ntohs", "((__uint16_t)_OSSwapInt16($1))"},        {"htonl", "(_OSSwapInt32($1))"},
    {"ntohl", "(_OSSwapInt32($1))"},                    {"CFSTR", "__CFStringMakeConstantString($1)"}};

  // winuser.h's DialogBox where UNICODE is defined (OpenTTD's Windows build): DialogBoxW's, as winuser.h names it there.
  const std::map<std::string, std::string> wideArgumentMacros = {{"DialogBox", "DialogBoxParamW(($1), ($2), ($3), ($4), 0)"}};

  // The argument macro of this name for the platform converted for (convertPlatform), or null: off Windows
  // posixArgumentMacros' before the tables' own (on macOS macArgumentMacros' first), and a wide build's
  // wideArgumentMacros'.
  const std::string* argumentMacroFor(const std::string& name)
  {
    if (convertPlatform == "mac")
      if (auto m = macArgumentMacros.find(name); m != macArgumentMacros.end())
        return &m->second;
    if (convertPlatform != "windows")
      if (auto p = posixArgumentMacros.find(name); p != posixArgumentMacros.end())
        return &p->second;
    if (buildDefines().count("UNICODE"))
      if (auto w = wideArgumentMacros.find(name); w != wideArgumentMacros.end())
        return &w->second;
    auto a = argumentMacros.find(name);
    return a == argumentMacros.end() ? nullptr : &a->second;
  }

  // A known function-like macro's replacement for that platform, or null (off Windows FD_ZERO is posixArgumentMacros').
  const std::string* knownFunctionMacroFor(const std::string& name)
  {
    if (convertPlatform != "windows" && (posixArgumentMacros.count(name) || (convertPlatform == "mac" && macArgumentMacros.count(name))))
      return nullptr;
    auto k = knownFunctionMacros.find(name);
    return k == knownFunctionMacros.end() ? nullptr : &k->second;
  }

  // The game's macros of a class that the conversion writes as classes (FileConverterTokens.inl): Util/Enums.hpp's enumeration
  // with its values' names, its class of bits, its Optional's empty value.
  const std::set<std::string> macrosWrittenAsClasses = {"ENUM", "ENUM_IMPL", "ENUM_IMPL_NOSTRING", "BITFIELD", "MAKE_OPTIONAL"};

  // Whether the conversion writes a macro of this name by its name, wherever a file has it and it is no macro of the
  // program's own (OwnMacros.inl).
  bool writtenByName(const std::string& name)
  {
    return knownMacros.count(name) || knownFunctionMacros.count(name) || argumentMacroFor(name) ||
           macrosWrittenAsClasses.count(name);
  }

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
  // compiler's traits with it. A name not here keeps its `std::` (C's names, cStandardLibraryName, go bare) and is
  // counted. What clib/ declares stays C's, and global: `::name`, as inside a namespace with its own `malloc`,
  // `std::malloc` meant the C one.
  const std::map<std::string, std::string> stdNames = {
    {"string", "std::String"}, {"string_view", "std::StringView"}, {"wstring", "std::WString"}, {"wstring_view", "std::WStringView"},
    {"char_traits", "std::CharTraits"},
    {"vector", "std::Vector"}, {"pair", "std::Pair"},
    {"optional", "std::Optional"}, {"map", "std::Map"}, {"set", "std::Set"}, {"unordered_map", "std::HashMap"}, {"unordered_set", "std::HashSet"},
    {"deque", "std::Deque"}, {"list", "std::List"}, {"array", "std::Array"}, {"span", "std::Span"}, {"dynamic_extent", "std::dynamicExtent"}, {"unique_ptr", "std::UniquePtr"}, {"default_delete", "std::DefaultDelete"}, {"queue", "std::Queue"},
    {"replace", "std::replace"}, {"advance", "std::advance"}, {"make_optional", "std::makeOptional"}, {"clock", "::clock"}, {"abort", "::abort"},
    {"shared_ptr", "std::SharedPtr"}, {"weak_ptr", "std::WeakPtr"}, {"function", "std::Function"}, {"identity", "std::Identity"}, {"tuple", "std::Tuple"}, {"variant", "std::Variant"},
    {"initializer_list", "std::InitializerList"}, {"numeric_limits", "std::Limits"}, {"endian", "std::Endian"}, {"runtime_error", "std::RuntimeError"},
    {"strong_ordering", "std::strong_ordering"}, {"weak_ordering", "std::weak_ordering"}, {"partial_ordering", "std::partial_ordering"},
    {"is_eq", "std::isEq"}, {"is_neq", "std::isNeq"}, {"is_lt", "std::isLt"}, {"is_lteq", "std::isLteq"}, {"is_gt", "std::isGt"}, {"is_gteq", "std::isGteq"},
    {"logic_error", "std::LogicError"}, {"exception", "std::Exception"}, {"out_of_range", "std::OutOfRange"}, {"invalid_argument", "std::InvalidArgument"},
    {"move", "std::move"}, {"forward", "std::forward"}, {"swap", "std::swap"}, {"min", "std::min"}, {"max", "std::max"}, {"clamp", "std::clamp"},
    {"sort", "std::sort"}, {"stable_sort", "std::stableSort"}, {"find", "std::find"}, {"find_if", "std::findIf"}, {"remove_if", "std::removeIf"}, {"erase_if", "std::eraseIf"},
    {"remove", "std::remove"}, {"transform", "std::transform"}, {"count_if", "std::countIf"}, {"all_of", "std::allOf"}, {"any_of", "std::anyOf"},
    {"none_of", "std::noneOf"}, {"lower_bound", "std::lowerBound"}, {"upper_bound", "std::upperBound"}, {"reverse", "std::reverse"},
    {"fill", "std::fill"}, {"copy", "std::copy"}, {"accumulate", "std::accumulate"}, {"begin", "std::begin"}, {"end", "std::end"}, {"size", "std::size"},
    {"ssize", "std::ssize"},
    {"isgreater", "std::isgreater"}, {"isgreaterequal", "std::isgreaterequal"}, {"isless", "std::isless"}, {"islessequal", "std::islessequal"}, {"islessgreater", "std::islessgreater"}, {"isunordered", "std::isunordered"},
    {"isnan", "std::isnan"}, {"isinf", "std::isinf"}, {"abs", "std::abs"}, {"floor", "std::floor"}, {"ceil", "std::ceil"}, {"round", "std::round"},
    {"sqrt", "std::sqrt"}, {"pow", "std::pow"}, {"tolower", "::tolower"}, {"toupper", "::toupper"}, {"size_t", "size_t"}, {"align_val_t", "std::align_val_t"},
    {"nothrow_t", "std::nothrow_t"}, {"nothrow", "std::nothrow"},
    {"nullptr_t", "nullptr_t"}, {"to_string", "std::toString"}, {"make_unique", "std::makeUnique"}, {"make_shared", "std::makeShared"},
    {"static_pointer_cast", "std::staticPointerCast"}, {"dynamic_pointer_cast", "std::dynamicPointerCast"},
    {"const_pointer_cast", "std::constPointerCast"}, {"reinterpret_pointer_cast", "std::reinterpretPointerCast"},
    {"make_pair", "std::makePair"}, {"make_tuple", "std::makeTuple"}, {"get", "std::get"}, {"declval", "std::declval"}, {"memcpy", "std::memcpy"},
    {"memset", "std::memset"}, {"strlen", "std::strlen"}, {"is_same_v", "std::isSame"}, {"is_constructible_v", "std::isConstructible"}, {"is_array_v", "std::isArray"}, {"is_signed_v", "std::isSigned"},
    {"is_unsigned_v", "std::isUnsigned"}, {"is_pointer_v", "std::isPointer"}, {"is_enum_v", "std::isEnum"}, {"is_integral_v", "std::isIntegral"},
    {"is_floating_point_v", "std::isFloatingPoint"}, {"is_base_of_v", "std::isBaseOf"}, {"is_trivially_copyable_v", "std::isTriviallyCopyable"},
    {"is_arithmetic_v", "std::isArithmetic"}, {"is_fundamental_v", "std::isFundamental"},
    {"is_trivially_destructible_v", "std::isTriviallyDestructible"}, {"is_trivially_copy_assignable_v", "std::isTriviallyCopyAssignable"},
    {"is_trivially_copy_constructible_v", "std::isTriviallyCopyConstructible"}, {"is_trivially_default_constructible_v", "std::isTriviallyDefaultConstructible"},
    {"remove_reference_t", "std::RemoveReference"}, {"remove_const_t", "std::RemoveConst"}, {"remove_cv_t", "std::RemoveCv"},
    {"remove_cvref_t", "std::RemoveCvRef"}, {"remove_cvref", "std::RemoveCvRef"},
    {"remove_extent_t", "std::RemoveExtent"}, {"remove_all_extents_t", "std::RemoveAllExtents"}, {"remove_pointer_t", "std::RemovePointer"}, {"decay_t", "std::Decay"}, {"underlying_type_t", "std::UnderlyingType"},
    {"conditional_t", "std::Conditional"}, {"enable_if_t", "std::EnableIf"}, {"chrono", "std::Chrono"}, {"atomic", "std::Atomic"}, {"mutex", "std::Mutex"},
    {"lock_guard", "std::LockGuard"}, {"unique_lock", "std::UniqueLock"}, {"thread", "std::Thread"}, {"condition_variable", "std::ConditionVariable"},
    {"condition_variable_any", "std::ConditionVariableAny"}, {"atomic_flag", "std::AtomicFlag"},
    {"exchange", "std::exchange"}, {"hash", "std::Hash"}, {"less", "std::Less"}, {"equal_to", "std::EqualTo"}, {"bind", "std::bind"}, {"ref", "std::ref"},
    {"cref", "std::cref"}, {"reference_wrapper", "std::ReferenceWrapper"}, {"is_const_v", "std::isConst"}, {"is_reference_v", "std::isReference"},
    {"numeric_limits", "std::Limits"}, {"strtoll", "::strtoll"}, {"strtoull", "::strtoull"}, {"strtod", "::strtod"}, {"strtof", "::strtof"},
    {"ostream", "std::OutStream"}, {"istream", "std::InStream"}, {"stringstream", "std::StringStream"}, {"ostringstream", "std::OutStringStream"}, {"istringstream", "std::InStringStream"},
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
    // math → global; acos, atan and log10 std's, whose overloads take a complex number too
    {"acos", "std::acos"}, {"atan", "std::atan"}, {"hypot", "::hypot"}, {"log2", "::log2"},
    {"log10", "std::log10"}, {"modf", "::modf"}, {"isnormal", "::isnormal"},
    {"nextafterf", "std::nextafterf"},
    // time → global
    {"gmtime", "::gmtime"}, {"strftime", "::strftime"},
    // string conversion → global
    {"stoi", "std::stoi"}, {"stod", "std::stod"}, {"stoul", "std::stoul"}, {"stoull", "std::stoull"}, {"stof", "std::stof"}, {"stoll", "std::stoll"},
    {"from_chars", "std::fromChars"}, {"from_chars_result", "std::FromCharsResult"},
    {"to_chars", "std::toChars"}, {"to_chars_result", "std::ToCharsResult"},
    {"allocator", "std::Allocator"}, {"allocator_traits", "std::AllocatorTraits"}, {"any", "std::Any"}, {"any_cast", "std::anyCast"}, {"make_any", "std::makeAny"}, {"bad_any_cast", "std::BadAnyCast"},
    {"regex", "std::Regex"}, {"regex_error", "std::RegexError"}, {"regex_constants", "std::regexConstants"}, {"regex_match", "std::regexMatch"},
    {"regex_search", "std::regexSearch"}, {"regex_replace", "std::regexReplace"}, {"match_results", "std::MatchResults"}, {"smatch", "std::SMatch"},
    {"cmatch", "std::CMatch"}, {"sub_match", "std::SubMatch"}, {"ssub_match", "std::SSubMatch"}, {"csub_match", "std::CSubMatch"},
    {"regex_iterator", "std::RegexIterator"}, {"sregex_iterator", "std::SRegexIterator"}, {"cregex_iterator", "std::CRegexIterator"},
    {"regex_token_iterator", "std::RegexTokenIterator"}, {"sregex_token_iterator", "std::SRegexTokenIterator"},
    {"cregex_token_iterator", "std::CRegexTokenIterator"},
    {"iterator_traits", "std::IteratorTraits"}, {"make_move_iterator", "std::makeMoveIterator"}, {"iterator", "std::Iterator"},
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
    {"set_union", "std::setUnion"}, {"set_symmetric_difference", "std::setSymmetricDifference"},
    {"find_first_of", "std::findFirstOf"}, {"partial_sort", "std::partialSort"}, {"partial_sort_copy", "std::partialSortCopy"},
    {"destroy", "std::destroy"}, {"uninitialized_default_construct", "std::uninitializedDefaultConstruct"},
    {"uninitialized_move", "std::uninitializedMove"},
    {"uninitialized_value_construct", "std::uninitializedValueConstruct"},
    {"destroy_n", "std::destroyN"}, {"destroy_at", "std::destroyAt"}, {"construct_at", "std::constructAt"},
    {"uninitialized_copy_n", "std::uninitializedCopyN"}, {"uninitialized_move_n", "std::uninitializedMoveN"},
    {"uninitialized_default_construct_n", "std::uninitializedDefaultConstructN"},
    {"uninitialized_value_construct_n", "std::uninitializedValueConstructN"},
    {"uninitialized_fill", "std::uninitializedFill"}, {"uninitialized_fill_n", "std::uninitializedFillN"},
    {"make_reverse_iterator", "std::makeReverseIterator"},
    // numbers: complex numbers, and the functions of <cmath> that <complex> overloads for them (std's, which has C's too)
    {"complex", "std::Complex"}, {"real", "std::real"}, {"imag", "std::imag"}, {"arg", "std::arg"}, {"norm", "std::norm"},
    {"conj", "std::conj"}, {"proj", "std::proj"}, {"polar", "std::polar"}, {"asin", "std::asin"}, {"tan", "std::tan"},
    {"sinh", "std::sinh"}, {"cosh", "std::cosh"}, {"tanh", "std::tanh"}, {"asinh", "std::asinh"}, {"acosh", "std::acosh"},
    {"atanh", "std::atanh"},
    // containers and data structures
    {"bitset", "std::Bitset"}, {"stack", "std::Stack"}, {"priority_queue", "std::PriorityQueue"},
    {"forward_list", "std::ForwardList"}, {"multimap", "std::MultiMap"}, {"multiset", "std::MultiSet"},
    {"unordered_multimap", "std::HashMultiMap"}, {"unordered_multiset", "std::HashMultiSet"},
    // concurrency
    {"atomic_bool", "std::Atomic<bool>"}, {"atomic_size_t", "std::Atomic<size_t>"},
    {"atomic_uint8_t", "std::Atomic<u8>"}, {"atomic_uint16_t", "std::Atomic<u16>"}, {"atomic_uint32_t", "std::Atomic<u32>"},
    {"atomic_uint64_t", "std::Atomic<u64>"}, {"atomic_int8_t", "std::Atomic<i8>"}, {"atomic_int16_t", "std::Atomic<i16>"},
    {"atomic_int32_t", "std::Atomic<i32>"}, {"atomic_int64_t", "std::Atomic<i64>"}, {"atomic_load", "std::atomicLoad"},
    {"atomic_store", "std::atomicStore"}, {"atomic_exchange", "std::atomicExchange"}, {"atomic_is_lock_free", "std::atomicIsLockFree"},
    {"atomic_fetch_add", "std::atomicFetchAdd"}, {"atomic_fetch_sub", "std::atomicFetchSub"}, {"atomic_fetch_and", "std::atomicFetchAnd"},
    {"atomic_fetch_or", "std::atomicFetchOr"}, {"atomic_fetch_xor", "std::atomicFetchXor"},
    {"atomic_compare_exchange_strong", "std::atomicCompareExchange"}, {"atomic_compare_exchange_weak", "std::atomicCompareExchange"},
    // (with an order or two last: overloads of the same names)
    {"atomic_load_explicit", "std::atomicLoad"}, {"atomic_store_explicit", "std::atomicStore"},
    {"atomic_exchange_explicit", "std::atomicExchange"}, {"atomic_fetch_add_explicit", "std::atomicFetchAdd"},
    {"atomic_fetch_sub_explicit", "std::atomicFetchSub"}, {"atomic_fetch_and_explicit", "std::atomicFetchAnd"},
    {"atomic_fetch_or_explicit", "std::atomicFetchOr"}, {"atomic_fetch_xor_explicit", "std::atomicFetchXor"},
    {"atomic_compare_exchange_strong_explicit", "std::atomicCompareExchange"},
    {"atomic_compare_exchange_weak_explicit", "std::atomicCompareExchange"},
    {"async", "std::async"}, {"future", "std::Future"}, {"shared_future", "std::SharedFuture"},
    {"promise", "std::Promise"}, {"packaged_task", "std::PackagedTask"}, {"future_status", "std::FutureStatus"}, {"launch", "std::Launch"},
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
    {"is_nothrow_copy_constructible_v", "std::isNothrowCopyConstructible"},
    {"is_nothrow_default_constructible_v", "std::isNothrowDefaultConstructible"},
    {"is_nothrow_copy_assignable_v", "std::isNothrowCopyAssignable"},
    {"is_trivially_move_assignable_v", "std::isTriviallyMoveAssignable"},
    {"is_trivially_move_constructible_v", "std::isTriviallyMoveConstructible"},
    {"is_invocable_v", "std::isInvocable"}, {"is_invocable_r_v", "std::isInvocableR"},
    {"is_copy_constructible_v", "std::isCopyConstructible"}, {"is_copy_assignable_v", "std::isCopyAssignable"},
    {"is_member_pointer_v", "std::isMemberPointer"}, {"is_member_function_pointer_v", "std::isMemberFunctionPointer"},
    {"is_member_object_pointer_v", "std::isMemberObjectPointer"},
    {"alignment_of_v", "std::alignmentOf"},
    {"add_const_t", "std::AddConst"}, {"add_lvalue_reference_t", "std::AddLvalueReference"},
    {"remove_cv", "std::RemoveCv"}, {"is_const", "std::IsConst"}, {"is_same", "std::IsSame"}, {"is_constructible", "std::IsConstructible"}, {"is_assignable", "std::IsAssignable"}, {"is_assignable_v", "std::isAssignable"}, {"invoke_result_t", "std::InvokeResult"}, {"type_identity_t", "std::TypeIdentity"},
    {"is_enum", "std::IsEnum"}, {"is_convertible", "std::IsConvertible"}, {"negation", "std::Negation"},
    {"is_array", "std::IsArray"}, {"is_signed", "std::IsSigned"}, {"is_unsigned", "std::IsUnsigned"}, {"is_pointer",
    "std::IsPointer"}, {"is_integral", "std::IsIntegral"}, {"is_floating_point", "std::IsFloatingPoint"}, {"is_base_of",
    "std::IsBaseOf"}, {"is_trivially_copyable", "std::IsTriviallyCopyable"}, {"is_arithmetic", "std::IsArithmetic"},
    {"is_fundamental", "std::IsFundamental"}, {"is_trivially_destructible", "std::IsTriviallyDestructible"},
    {"is_trivially_copy_assignable", "std::IsTriviallyCopyAssignable"}, {"is_trivially_copy_constructible",
    "std::IsTriviallyCopyConstructible"}, {"is_trivially_default_constructible", "std::IsTriviallyDefaultConstructible"},
    {"is_reference", "std::IsReference"}, {"is_class", "std::IsClass"}, {"is_null_pointer", "std::IsNullPointer"}, {"is_void",
    "std::IsVoid"}, {"is_function", "std::IsFunction"}, {"is_abstract", "std::IsAbstract"}, {"is_final", "std::IsFinal"},
    {"is_polymorphic", "std::IsPolymorphic"}, {"is_move_assignable", "std::IsMoveAssignable"}, {"is_move_constructible",
    "std::IsMoveConstructible"}, {"is_nothrow_move_assignable", "std::IsNothrowMoveAssignable"},
    {"is_nothrow_move_constructible", "std::IsNothrowMoveConstructible"}, {"is_nothrow_copy_constructible",
    "std::IsNothrowCopyConstructible"}, {"is_nothrow_default_constructible", "std::IsNothrowDefaultConstructible"},
    {"is_nothrow_copy_assignable", "std::IsNothrowCopyAssignable"}, {"is_trivially_move_assignable",
    "std::IsTriviallyMoveAssignable"}, {"is_trivially_move_constructible", "std::IsTriviallyMoveConstructible"},
    {"is_invocable", "std::IsInvocable"}, {"is_invocable_r", "std::IsInvocableR"}, {"is_copy_constructible",
    "std::IsCopyConstructible"}, {"is_copy_assignable", "std::IsCopyAssignable"}, {"is_member_pointer", "std::IsMemberPointer"},
    {"is_member_function_pointer", "std::IsMemberFunctionPointer"}, {"is_member_object_pointer", "std::IsMemberObjectPointer"},
    {"is_lvalue_reference", "std::IsLvalueReference"}, {"is_rvalue_reference", "std::IsRvalueReference"}, {"is_volatile",
    "std::IsVolatile"}, {"is_object", "std::IsObject"}, {"is_scalar", "std::IsScalar"}, {"is_empty", "std::IsEmpty"},
    {"is_default_constructible", "std::IsDefaultConstructible"}, {"is_aggregate", "std::IsAggregate"}, {"is_pod", "std::IsPod"},
    {"is_standard_layout", "std::IsStandardLayout"}, {"is_trivial", "std::IsTrivial"},
    {"is_union", "std::IsUnion"}, {"is_union_v", "std::isUnion"}, {"is_scoped_enum", "std::IsScopedEnum"},
    {"is_scoped_enum_v", "std::isScopedEnum"}, {"is_compound", "std::IsCompound"}, {"is_compound_v", "std::isCompound"},
    {"is_bounded_array", "std::IsBoundedArray"}, {"is_bounded_array_v", "std::isBoundedArray"},
    {"is_unbounded_array", "std::IsUnboundedArray"}, {"is_unbounded_array_v", "std::isUnboundedArray"},
    {"is_destructible", "std::IsDestructible"}, {"is_destructible_v", "std::isDestructible"},
    {"is_nothrow_destructible", "std::IsNothrowDestructible"}, {"is_nothrow_destructible_v", "std::isNothrowDestructible"},
    {"has_virtual_destructor", "std::HasVirtualDestructor"}, {"has_virtual_destructor_v", "std::hasVirtualDestructor"},
    {"has_unique_object_representations", "std::HasUniqueObjectRepresentations"},
    {"has_unique_object_representations_v", "std::hasUniqueObjectRepresentations"},
    {"is_trivially_constructible", "std::IsTriviallyConstructible"},
    {"is_trivially_constructible_v", "std::isTriviallyConstructible"},
    {"is_nothrow_constructible", "std::IsNothrowConstructible"}, {"is_nothrow_constructible_v", "std::isNothrowConstructible"},
    {"is_nothrow_assignable", "std::IsNothrowAssignable"}, {"is_nothrow_assignable_v", "std::isNothrowAssignable"},
    {"is_nothrow_convertible", "std::IsNothrowConvertible"}, {"is_nothrow_convertible_v", "std::isNothrowConvertible"},
    {"is_nothrow_invocable", "std::IsNothrowInvocable"}, {"is_nothrow_invocable_v", "std::isNothrowInvocable"},
    {"is_nothrow_invocable_r", "std::IsNothrowInvocableR"}, {"is_nothrow_invocable_r_v", "std::isNothrowInvocableR"},
    {"conjunction", "std::Conjunction"}, {"disjunction", "std::Disjunction"},
    {"make_unsigned_t", "std::MakeUnsigned"}, {"make_signed_t", "std::MakeSigned"}, {"conditional", "std::Conditional"},
    {"enable_if", "std::EnableIf"}, {"void_t", "std::VoidT"},
    {"bool_constant", "std::BoolConstant"}, {"integral_constant", "std::IntegralConstant"},
    {"enable_shared_from_this", "std::EnableSharedFromThis"}, {"bad_weak_ptr", "std::BadWeakPtr"},
    {"bad_optional_access", "std::BadOptionalAccess"}, {"bad_function_call", "std::BadFunctionCall"},
    // variant helpers
    {"holds_alternative", "std::holdsAlternative"}, {"get_if", "std::getIf"}, {"monostate", "std::Monostate"},
    {"in_place_index", "std::inPlaceIndex"}, {"in_place_type_t", "std::InPlaceType"},
    {"in_place_type", "std::inPlaceType"}, {"in_place_index_t", "std::InPlaceIndex"}, {"in_place_t", "std::InPlaceTag"},
    {"in_place", "std::inPlace"}, {"negation_v", "std::negation"}, {"terminate", "std::terminate"},
    {"atto", "std::Atto"}, {"femto", "std::Femto"}, {"pico", "std::Pico"},
    {"variant_alternative_t", "std::VariantAlternative"}, {"variant_size_v", "std::variantSize"},
    // tuple helpers
    {"forward_as_tuple", "std::forwardAsTuple"}, {"tuple_size_v", "std::tupleSize"}, {"tuple_size", "std::TupleSize"}, {"tuple_element", "std::TupleElement"}, {"tuple_element_t", "std::TupleElementType"},
    {"tuple_cat", "std::tupleCat"},
    {"piecewise_construct", "std::piecewiseConstruct"}, {"piecewise_construct_t", "std::PiecewiseConstruct_t"},
    // iterator tags
    {"input_iterator_tag", "std::InputIteratorTag"},
    {"forward_iterator_tag", "std::ForwardIteratorTag"},
    {"bidirectional_iterator_tag", "std::BidirectionalIteratorTag"},
    {"random_access_iterator_tag", "std::RandomAccessIteratorTag"},
    {"output_iterator_tag", "std::OutputIteratorTag"},
    {"default_sentinel_t", "std::DefaultSentinel"}, {"default_sentinel", "std::defaultSentinel"},
    // heaps, arrays, sequences
    {"make_heap", "std::makeHeap"}, {"push_heap", "std::pushHeap"}, {"pop_heap", "std::popHeap"}, {"sort_heap", "std::sortHeap"},
    {"is_heap", "std::isHeap"}, {"is_heap_until", "std::isHeapUntil"}, {"to_array", "std::toArray"}, {"erase", "std::erase"},
    {"not_equal_to", "std::NotEqualTo"}, {"integer_sequence", "std::IntegerSequence"}, {"make_integer_sequence", "std::MakeIntegerSequence"},
    // misc
    {"greater", "std::Greater"}, {"greater_equal", "std::GreaterEqual"}, {"less_equal", "std::LessEqual"},
    {"plus", "std::Plus"}, {"minus", "std::Minus"}, {"multiplies", "std::Multiplies"}, {"divides", "std::Divides"},
    {"modulus", "std::Modulus"}, {"negate", "std::Negate"}, {"logical_and", "std::LogicalAnd"}, {"logical_or", "std::LogicalOr"},
    {"logical_not", "std::LogicalNot"}, {"bit_and", "std::BitAnd"}, {"bit_or", "std::BitOr"}, {"bit_xor", "std::BitXor"},
    {"bit_not", "std::BitNot"},
    {"as_const", "std::asConst"}, {"to_address", "std::toAddress"},
    {"mem_fn", "std::memFn"}, {"move_iterator", "std::MoveIterator"},
    {"inserter", "std::inserter"}, {"back_inserter", "std::backInserter"},
    {"insert_iterator", "std::InsertIterator"}, {"back_insert_iterator", "std::BackInsertIterator"},
    {"make_exception_ptr", "std::makeExceptionPtr"}, {"exception_ptr", "std::ExceptionPtr"}, {"rethrow_exception", "std::rethrowException"},
    {"current_exception", "std::currentException"},
    {"set_terminate", "std::setTerminate"},
    {"make_unique_for_overwrite", "std::makeUniqueForOverwrite"},
    {"basic_string_view", "std::StringView"},
    {"istreambuf_iterator", "std::IstreambufIterator"}, {"istream_iterator", "std::IstreamIterator"}, {"ostream_iterator", "std::OstreamIterator"},
    {"streamsize", "std::StreamSize"},
    // I/O
    {"cerr", "std::cerr"}, {"endl", "std::endl"}, {"ifstream", "std::InFileStream"},
    {"ofstream", "std::OutFileStream"},
    // the rest of <ios>, <istream>, <ostream>, <iostream>, <fstream> and <iomanip> (docs/stdlib/streams.md): the types
    // kpp spells otherwise, and the names it spells as C++ does, listed so that a `using namespace std;` or a `using
    // std::setw;` finds them as it finds the library's other names. ios's type members and constants (`ios::in`,
    // `ios_base::fmtflags`) are Ios's of the same names. Locales, stream buffers, wide streams and put_time have
    // no entry: kpp's library has none of them, and a use stays an error naming it.
    {"ios", "std::Ios"}, {"ios_base", "std::Ios"}, {"iostream", "std::IoStream"},
    {"fstream", "std::FileStream"}, {"streamoff", "std::StreamOff"}, {"streampos", "std::StreamPos"},
    {"cout", "std::cout"}, {"cin", "std::cin"}, {"clog", "std::clog"},
    {"setw", "std::setw"}, {"setprecision", "std::setprecision"}, {"setfill", "std::setfill"}, {"setbase", "std::setbase"},
    {"quoted", "std::quoted"},
    {"setiosflags", "std::setiosflags"}, {"resetiosflags", "std::resetiosflags"}, {"hex", "std::hex"}, {"dec", "std::dec"},
    {"oct", "std::oct"}, {"fixed", "std::fixed"}, {"scientific", "std::scientific"}, {"hexfloat", "std::hexfloat"},
    {"defaultfloat", "std::defaultfloat"}, {"boolalpha", "std::boolalpha"}, {"noboolalpha", "std::noboolalpha"},
    {"showbase", "std::showbase"}, {"noshowbase", "std::noshowbase"}, {"showpos", "std::showpos"}, {"noshowpos", "std::noshowpos"},
    {"showpoint", "std::showpoint"}, {"noshowpoint", "std::noshowpoint"}, {"uppercase", "std::uppercase"},
    {"nouppercase", "std::nouppercase"}, {"skipws", "std::skipws"}, {"noskipws", "std::noskipws"}, {"unitbuf", "std::unitbuf"},
    {"nounitbuf", "std::nounitbuf"}, {"left", "std::left"}, {"right", "std::right"}, {"internal", "std::internal"},
    {"ws", "std::ws"}, {"ends", "std::ends"}, {"flush", "std::flush"},
    // random
    {"default_random_engine", "std::DefaultRandomEngine"},
    {"random_device", "std::RandomDevice"}, {"mt19937", "std::Mt19937"}, {"mt19937_64", "std::Mt19937_64"},
    {"mersenne_twister_engine", "std::MersenneTwisterEngine"}, {"generate_canonical", "std::generateCanonical"},
    {"uniform_int_distribution", "std::UniformIntDistribution"}, {"uniform_real_distribution", "std::UniformRealDistribution"},
    {"normal_distribution", "std::NormalDistribution"}, {"bernoulli_distribution", "std::BernoulliDistribution"},
    // concepts
    {"convertible_to", "std::ConvertibleTo"}, {"equality_comparable", "std::EqualityComparable"},
    {"same_as", "std::SameAs"}, {"derived_from", "std::DerivedFrom"}, {"integral", "std::Integral"},
    {"signed_integral", "std::SignedIntegral"}, {"unsigned_integral", "std::UnsignedIntegral"}, {"floating_point", "std::FloatingPoint"},
    {"invocable", "std::Invocable"}, {"regular_invocable", "std::RegularInvocable"}, {"predicate", "std::Predicate"},
    // misc C++
    {"sig_atomic_t", "::sig_atomic_t"}, {"isupper", "::isupper"},
    {"ratio", "std::Ratio"}, {"nano", "std::Nano"}, {"micro", "std::Micro"}, {"milli", "std::Milli"}, {"centi", "std::Centi"}, {"deci", "std::Deci"}, {"kilo", "std::Kilo"}, {"mega", "std::Mega"},
    {"string_literals", "std::stringLiterals"},
    {"numbers", "std::Numbers"},
    {"filesystem", "std::filesystem"},
    {"error_code", "std::ErrorCode"}, {"errc", "std::Errc"}, {"bad_cast", "std::BadCast"}, {"bad_typeid", "std::BadTypeid"},
    {"bad_variant_access", "std::BadVariantAccess"}, {"format_error", "std::FormatError"},
    {"exclusive_scan", "std::exclusiveScan"}, {"inclusive_scan", "std::inclusiveScan"},
    {"transform_exclusive_scan", "std::transformExclusiveScan"}, {"transform_inclusive_scan", "std::transformInclusiveScan"},
    {"shift_left", "std::shiftLeft"}, {"shift_right", "std::shiftRight"}, {"for_each_n", "std::forEachN"},
    {"lexicographical_compare_three_way", "std::lexicographicalCompareThreeWay"},
    {"sized_sentinel_for", "std::SizedSentinelFor"},
    {"unwrap_ref_decay_t", "std::UnwrapRefDecay"},
    {"ratio_add", "std::RatioAdd"}, {"ratio_subtract", "std::RatioSubtract"}, {"ratio_multiply", "std::RatioMultiply"},
    {"ratio_divide", "std::RatioDivide"}, {"ratio_equal_v", "std::ratioEqual"}, {"ratio_not_equal_v", "std::ratioNotEqual"},
    {"ratio_less_v", "std::ratioLess"}, {"ratio_less_equal_v", "std::ratioLessEqual"}, {"ratio_greater_v", "std::ratioGreater"},
    {"ratio_greater_equal_v", "std::ratioGreaterEqual"},
    {"system_error", "std::SystemError"}, {"system_category", "std::systemCategory"}, {"generic_category", "std::genericCategory"},
    {"error_category", "std::ErrorCategory"}, {"make_error_code", "std::make_error_code"},
    {"length_error", "std::LengthError"}, {"overflow_error", "std::OverflowError"},
    {"domain_error", "std::DomainError"}, {"range_error", "std::RangeError"}, {"underflow_error", "std::UnderflowError"},
    {"float_round_style", "std::FloatRoundStyle"}, {"round_indeterminate", "std::FloatRoundStyle::round_indeterminate"},
    {"round_toward_zero", "std::FloatRoundStyle::round_toward_zero"}, {"round_to_nearest", "std::FloatRoundStyle::round_to_nearest"},
    {"round_toward_infinity", "std::FloatRoundStyle::round_toward_infinity"},
    {"round_toward_neg_infinity", "std::FloatRoundStyle::round_toward_neg_infinity"},
    {"float_denorm_style", "std::FloatDenormStyle"}, {"denorm_indeterminate", "std::FloatDenormStyle::denorm_indeterminate"},
    {"denorm_absent", "std::FloatDenormStyle::denorm_absent"}, {"denorm_present", "std::FloatDenormStyle::denorm_present"},
    {"codecvt_utf8", "std::CodecvtUtf8"}, {"wstring_convert", "std::WStringConvert"},
    {"milli", "std::Milli"}, {"throw_with_nested", "std::throw_with_nested"}, {"rotr", "std::rotr"}, {"lcm", "std::lcm"},
    {"gcd", "std::gcd"}, {"atomic_ref", "std::AtomicRef"},
    // Unreal Engine's Core (2026-11-22)
    {"is_lvalue_reference_v", "std::isLvalueReference"}, {"is_rvalue_reference_v", "std::isRvalueReference"}, {"is_volatile_v", "std::isVolatile"},
    {"is_object_v", "std::isObject"}, {"is_scalar_v", "std::isScalar"}, {"is_empty_v", "std::isEmpty"},
    {"is_default_constructible_v", "std::isDefaultConstructible"}, {"add_volatile_t", "std::AddVolatile"},
    {"conjunction_v", "std::conjunction"}, {"disjunction_v", "std::disjunction"}, {"addressof", "std::addressOf"}, {"launder", "std::launder"},
    {"memory_order", "std::memory_order"}, {"memory_order_relaxed", "std::memory_order_relaxed"}, {"memory_order_consume", "std::memory_order_consume"},
    {"memory_order_acquire", "std::memory_order_acquire"}, {"memory_order_release", "std::memory_order_release"},
    {"memory_order_acq_rel", "std::memory_order_acq_rel"}, {"memory_order_seq_cst", "std::memory_order_seq_cst"},
    {"atomic_thread_fence", "std::atomicThreadFence"}, {"atomic_int", "std::Atomic<i32>"}, {"atomic_uint", "std::Atomic<u32>"},
    {"is_constant_evaluated", "std::isConstantEvaluated"}, {"common_type_t", "std::CommonType"}, {"common_type", "std::CommonTypeOf"},
    // Unreal Engine's Core (2026-11-29: TIsImplicitlyConstructible)
    {"is_aggregate_v", "std::isAggregate"},
    // the standard's names of the traits of Unreal's `__is_pod` (2026-11-30: TIsPODType)
    {"is_pod_v", "std::isPod"}, {"is_standard_layout_v", "std::isStandardLayout"}, {"is_trivial_v", "std::isTrivial"},
    // <bit>, <numeric> and <iterator> functions the library has (OpenTTD, 2026-12-01: `std::byteswap(x)` and
    // `std::bit_cast<SQFloat>(arg1)` lost their `std::`, "'byteswap' is not declared; did you mean std::byteswap?")
    {"bit_cast", "std::bitCast"}, {"byteswap", "std::byteswap"}, {"rotl", "std::rotl"}, {"popcount", "std::popcount"},
    {"countl_zero", "std::countlZero"}, {"countl_one", "std::countlOne"}, {"countr_zero", "std::countrZero"}, {"countr_one", "std::countrOne"},
    {"bit_width", "std::bitWidth"}, {"bit_ceil", "std::bitCeil"}, {"bit_floor", "std::bitFloor"}, {"has_single_bit", "std::hasSingleBit"},
    {"iota", "std::iota"}, {"reduce", "std::reduce"}, {"cbegin", "std::cbegin"}, {"cend", "std::cend"},
    // more of them (OpenTTD, 2026-12-02: kdtree.hpp's `std::partition(begin, end, ...)` and gfx_layout.h's
    // `std::transform_reduce(std::begin(vec), ...)` lost their `std::`, "'partition' is not declared")
    {"partition", "std::partition"}, {"stable_partition", "std::stablePartition"}, {"partition_point", "std::partitionPoint"},
    {"is_partitioned", "std::isPartitioned"}, {"partition_copy", "std::partitionCopy"}, {"transform_reduce", "std::transformReduce"},
    {"inner_product", "std::innerProduct"}, {"data", "std::data"}, {"empty", "std::empty"}, {"not_fn", "std::notFn"},
    // the rest of <algorithm>'s and <numeric>'s that the library has (abseil's and ceres's)
    {"adjacent_difference", "std::adjacentDifference"}, {"partial_sum", "std::partialSum"}, {"inplace_merge", "std::inplaceMerge"},
    {"includes", "std::includes"}, {"mismatch", "std::mismatch"}, {"is_permutation", "std::isPermutation"},
    {"prev_permutation", "std::prevPermutation"}, {"minmax_element", "std::minmaxElement"}, {"search_n", "std::searchN"},
    {"remove_copy", "std::removeCopy"}, {"remove_copy_if", "std::removeCopyIf"}, {"replace_copy", "std::replaceCopy"},
    {"replace_copy_if", "std::replaceCopyIf"}, {"reverse_copy", "std::reverseCopy"}, {"rotate_copy", "std::rotateCopy"},
    {"unique_copy", "std::uniqueCopy"}, {"swap_ranges", "std::swapRanges"}, {"shuffle", "std::shuffle"}, {"sample", "std::sample"},
    // <type_traits>', <iterator>'s and <memory>'s (Blender's libraries, 2026-12-22: Eigen's, abseil's, oneTBB's and json.hpp's)
    {"rank", "std::Rank"}, {"rank_v", "std::rank"}, {"extent", "std::Extent"}, {"extent_v", "std::extent"},
    {"is_swappable", "std::IsSwappable"}, {"is_swappable_v", "std::isSwappable"},
    {"is_swappable_with", "std::IsSwappableWith"}, {"is_swappable_with_v", "std::isSwappableWith"},
    {"is_nothrow_swappable", "std::IsNothrowSwappable"}, {"is_nothrow_swappable_v", "std::isNothrowSwappable"},
    {"is_nothrow_swappable_with", "std::IsNothrowSwappableWith"}, {"is_nothrow_swappable_with_v", "std::isNothrowSwappableWith"},
    {"add_pointer_t", "std::AddPointer"}, {"add_rvalue_reference_t", "std::AddRvalueReference"},
    {"contiguous_iterator_tag", "std::ContiguousIteratorTag"},
    {"front_inserter", "std::frontInserter"}, {"front_insert_iterator", "std::FrontInsertIterator"},
    {"move_if_noexcept", "std::moveIfNoexcept"}, {"assume_aligned", "std::assumeAligned"}};

  // std's streams and strings of char and wchar_t, whose traits_type is std::char_traits of the character.
  bool isTextClassOfStd(std::string_view name)
  {
    static const std::set<std::string_view> names = {
      "ios",     "istream",       "ostream",       "iostream",     "ifstream", "ofstream",
      "fstream", "istringstream", "ostringstream", "stringstream", "string",   "string_view", "wstring", "wstring_view"};
    return names.count(name) != 0;
  }

  // C's names of number types, which are kpp's own types (`int64_t` i64): no namespace has one.
  bool isNumberNameOfC(std::string_view name)
  {
    static const std::set<std::string_view> names = {"int8_t",   "int16_t",  "int32_t",  "int64_t",   "uint8_t",
                                                     "uint16_t", "uint32_t", "uint64_t", "intptr_t",  "intmax_t",
                                                     "uintptr_t", "uintmax_t", "ptrdiff_t", "size_t"};
    return names.count(name) != 0;
  }

  // The header of C's standard library that declares a name (ISO C's, which C++ has as <cctype>, <cmath>, <cstdio>, ...), without its `.h`;
  // empty for another name. abs, which C++'s <cmath> declares too, is <stdlib.h>'s.
  std::string_view cStandardHeaderOf(std::string_view name)
  {
    static const std::unordered_map<std::string_view, std::string_view> headers = []
    {
      std::unordered_map<std::string_view, std::string_view> out;
      auto add = [&](std::string_view header, std::initializer_list<std::string_view> names)
      {
        for (std::string_view n : names)
          out.emplace(n, header);
      };
      add("ctype", {"isalnum", "isalpha", "isblank", "iscntrl", "isdigit", "isgraph", "islower", "isprint", "ispunct", "isspace", "isupper",
                    "isxdigit", "tolower", "toupper"});
      add("wctype", {"wctrans_t", "wctype_t", "iswalnum", "iswalpha", "iswblank", "iswcntrl", "iswdigit", "iswgraph", "iswlower", "iswprint",
                     "iswpunct", "iswspace", "iswupper", "iswxdigit", "iswctype", "wctype", "towlower", "towupper", "towctrans", "wctrans"});
      add("fenv", {"fenv_t", "fexcept_t", "feclearexcept", "fegetexceptflag", "feraiseexcept", "fesetexceptflag", "fetestexcept", "fegetround",
                   "fesetround", "fegetenv", "feholdexcept", "fesetenv", "feupdateenv"});
      add("inttypes", {"imaxdiv_t", "imaxabs", "imaxdiv", "strtoimax", "strtoumax", "wcstoimax", "wcstoumax"});
      add("locale", {"lconv", "setlocale", "localeconv"});
      add("setjmp", {"jmp_buf", "longjmp"});
      add("signal", {"sig_atomic_t", "signal", "raise"});
      add("stdarg", {"va_list"});
      add("stddef", {"ptrdiff_t", "size_t", "max_align_t"});
      add("stdint", {"int8_t", "int16_t", "int32_t", "int64_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t", "int_least8_t", "int_least16_t",
                     "int_least32_t", "int_least64_t", "uint_least8_t", "uint_least16_t", "uint_least32_t", "uint_least64_t", "int_fast8_t",
                     "int_fast16_t", "int_fast32_t", "int_fast64_t", "uint_fast8_t", "uint_fast16_t", "uint_fast32_t", "uint_fast64_t",
                     "intmax_t", "uintmax_t", "intptr_t", "uintptr_t"});
      add("stdio", {"FILE", "fpos_t", "remove", "rename", "tmpfile", "tmpnam", "fclose", "fflush", "fopen", "freopen", "setbuf", "setvbuf",
                    "fprintf", "fscanf", "printf", "scanf", "snprintf", "sprintf", "sscanf", "vfprintf", "vfscanf", "vprintf", "vscanf",
                    "vsnprintf", "vsprintf", "vsscanf", "fgetc", "fgets", "fputc", "fputs", "getc", "getchar", "gets", "putc", "putchar", "puts",
                    "ungetc", "fread", "fwrite", "fgetpos", "fseek", "fsetpos", "ftell", "rewind", "clearerr", "feof", "ferror", "perror"});
      add("stdlib", {"div_t", "ldiv_t", "lldiv_t", "atof", "atoi", "atol", "atoll", "strtod", "strtof", "strtold", "strtol", "strtoll", "strtoul",
                     "strtoull", "rand", "srand", "aligned_alloc", "calloc", "free", "malloc", "realloc", "abort", "atexit", "at_quick_exit",
                     "exit", "_Exit", "getenv", "quick_exit", "system", "bsearch", "qsort", "abs", "labs", "llabs", "div", "ldiv", "lldiv",
                     "mblen", "mbtowc", "wctomb", "mbstowcs", "wcstombs"});
      add("string", {"memcpy", "memmove", "strcpy", "strncpy", "strcat", "strncat", "memcmp", "strcmp", "strcoll", "strncmp", "strxfrm",
                     "memchr", "strchr", "strcspn", "strpbrk", "strrchr", "strspn", "strstr", "strtok", "memset", "strerror", "strlen"});
      add("time", {"clock_t", "time_t", "tm", "timespec", "clock", "difftime", "mktime", "time", "timespec_get", "asctime", "ctime", "gmtime",
                   "localtime", "strftime"});
      add("uchar", {"mbrtoc8", "c8rtomb", "mbrtoc16", "c16rtomb", "mbrtoc32", "c32rtomb"});
      add("wchar", {"wint_t", "mbstate_t", "fwprintf", "fwscanf", "swprintf", "swscanf", "vfwprintf", "vfwscanf", "vswprintf", "vswscanf",
                    "vwprintf", "vwscanf", "wprintf", "wscanf", "fgetwc", "fgetws", "fputwc", "fputws", "fwide", "getwc", "getwchar", "putwc",
                    "putwchar", "ungetwc", "wcstod", "wcstof", "wcstold", "wcstol", "wcstoll", "wcstoul", "wcstoull", "wcscpy", "wcsncpy",
                    "wmemcpy", "wmemmove", "wcscat", "wcsncat", "wcscmp", "wcscoll", "wcsncmp", "wcsxfrm", "wmemcmp", "wcschr", "wcscspn",
                    "wcspbrk", "wcsrchr", "wcsspn", "wcsstr", "wcstok", "wmemchr", "wcslen", "wmemset", "wcsftime", "btowc", "wctob",
                    "mbsinit", "mbrlen", "mbrtowc", "wcrtomb", "mbsrtowcs", "wcsrtombs"});
      // <math.h>'s types and classification macros, which C++'s <cmath> has as functions, and its functions, each also with f and l after
      // it (sqrtf, sqrtl)
      add("math", {"float_t", "double_t", "fpclassify", "isfinite", "isinf", "isnan", "isnormal", "signbit", "isgreater", "isgreaterequal",
                   "isless", "islessequal", "islessgreater", "isunordered"});
      static const std::vector<std::string> mathFunctions = []
      {
        std::vector<std::string> all;
        for (const char* f : {"acos", "asin", "atan", "atan2", "cos", "sin", "tan", "acosh", "asinh", "atanh", "cosh", "sinh", "tanh", "exp", "exp2",
                              "expm1", "frexp", "ilogb", "ldexp", "log", "log10", "log1p", "log2", "logb", "modf", "scalbn", "scalbln", "cbrt", "fabs",
                              "hypot", "pow", "sqrt", "erf", "erfc", "lgamma", "tgamma", "ceil", "floor", "nearbyint", "rint", "lrint", "llrint",
                              "round", "lround", "llround", "trunc", "fmod", "remainder", "remquo", "copysign", "nan", "nextafter", "nexttoward",
                              "fdim", "fmax", "fmin", "fma"})
          for (const char* suffix : {"", "f", "l"})
            all.push_back(std::string(f) + suffix);
        return all;
      }();
      for (const std::string& f : mathFunctions)
        out.emplace(f, "math");
      return out;
    }();
    auto it = headers.find(name);
    return it == headers.end() ? std::string_view() : it->second;
  }
  // Whether a name is one of the C standard library's: a std:: name stdNames has not, which kpp's library declares as C's, global (clib/,
  // core/Memory.kpp) or a C import does, so `std::strcmp` is `strcmp`. Any other unmapped std name keeps its `std::` (an error naming it
  // until the library or stdNames has it), never the bare name, which a declaration of the program's own of that name would take.
  bool cStandardLibraryName(std::string_view name) { return !cStandardHeaderOf(name).empty(); }

  // The headers, by their file names, that declare a function of the C library which the C standard has not, POSIX's or an extension; none for
  // another name.
  const std::vector<std::string_view>& posixHeadersOf(std::string_view name)
  {
    static const std::vector<std::string_view> none;
    static const std::unordered_map<std::string_view, std::vector<std::string_view>> headers = []
    {
      std::unordered_map<std::string_view, std::vector<std::string_view>> out;
      auto add = [&](std::initializer_list<std::string_view> theirs, std::initializer_list<std::string_view> names)
      {
        for (std::string_view n : names)
          out[n].insert(out[n].end(), theirs.begin(), theirs.end());
      };
      add({"unistd.h"}, {"access", "alarm", "brk", "chdir", "chown", "close", "confstr", "crypt", "daemon", "dup", "dup2", "execl", "execle", "execlp",
                         "execv", "execve", "execvp", "faccessat", "fchdir", "fchown", "fchownat", "fork", "fpathconf", "fsync", "ftruncate", "getcwd",
                         "getegid", "getentropy", "geteuid", "getgid", "getgroups", "gethostname", "getlogin", "getopt", "getpagesize", "getpgid",
                         "getpgrp", "getpid", "getppid", "getsid", "getuid", "isatty", "lchown", "link", "linkat", "lockf", "lseek", "nice",
                         "pathconf", "pause", "pipe", "pread", "pwrite", "read", "readlink", "rmdir", "sbrk", "setegid", "seteuid", "setgid",
                         "setpgid", "setregid", "setreuid", "setsid", "setuid", "sleep", "swab", "symlink", "sync", "sysconf", "tcgetpgrp",
                         "tcsetpgrp", "truncate", "ttyname", "unlink", "unlinkat", "usleep", "vfork", "write"});
      add({"fcntl.h"}, {"creat", "fcntl", "open", "openat"});
      add({"io.h"}, {"access", "chmod", "close", "creat", "dup", "dup2", "isatty", "lseek", "mktemp", "open", "read", "umask", "unlink", "write"});
      add({"direct.h"}, {"chdir", "getcwd", "mkdir", "rmdir"});
      add({"process.h"}, {"execl", "execle", "execlp", "execv", "execve", "execvp", "getpid"});
      add({"stat.h"}, {"chmod", "fchmod", "fstat", "fstatat", "lstat", "mkdir", "mkdirat", "mkfifo", "mknod", "stat", "umask"});
      add({"socket.h", "winsock.h", "winsock2.h"},
          {"accept", "bind", "connect", "getpeername", "getsockname", "getsockopt", "listen", "recv", "recvfrom", "recvmsg", "send", "sendmsg",
           "sendto", "setsockopt", "shutdown", "socket", "socketpair"});
      add({"select.h", "types.h", "stdlib.h", "cstdlib", "winsock.h", "winsock2.h"}, {"select", "pselect"});
      add({"poll.h"}, {"poll"});
      add({"dirent.h"}, {"alphasort", "closedir", "dirfd", "fdopendir", "opendir", "readdir", "rewinddir", "scandir", "seekdir", "telldir"});
      add({"wait.h", "stdlib.h", "cstdlib"}, {"wait", "waitpid"});
      add({"mman.h"}, {"mlock", "mmap", "mprotect", "msync", "munlock", "munmap"});
      add({"signal.h", "csignal"}, {"kill", "killpg"});
      add({"dlfcn.h"}, {"dlclose", "dlerror", "dlopen", "dlsym"});
      add({"libgen.h", "string.h", "cstring"}, {"basename"});
      add({"libgen.h"}, {"dirname"});
      add({"strings.h", "string.h", "cstring"}, {"bcmp", "bcopy", "bzero", "ffs", "index", "rindex", "strcasecmp", "strncasecmp"});
      add({"string.h", "cstring"}, {"memccpy", "memmem", "mempcpy", "memrchr", "stpcpy", "stpncpy", "strdup", "strlcat", "strlcpy", "strndup",
                                    "strnlen", "strsep", "strsignal", "strtok_r"});
      add({"math.h", "cmath"}, {"drem", "exp10", "finite", "gamma", "j0", "j1", "jn", "scalb", "significand", "sincos", "y0", "y1", "yn"});
      add({"stdlib.h", "cstdlib"}, {"drand48", "getloadavg", "mkdtemp", "mkstemp", "mktemp", "putenv", "random", "realpath", "setenv", "srandom",
                                    "unsetenv"});
      add({"stdio.h", "cstdio"}, {"dprintf", "fdopen", "fileno", "getdelim", "pclose", "popen"});
      add({"time.h", "ctime"}, {"clock_getres", "clock_gettime", "gmtime_r", "localtime_r", "nanosleep", "strptime", "timegm", "tzset"});
      return out;
    }();
    auto it = headers.find(name);
    return it == headers.end() ? none : it->second;
  }


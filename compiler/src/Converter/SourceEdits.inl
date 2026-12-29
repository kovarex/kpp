// SourceEdits.inl: overrides/source-edits.txt, hand edits of the C++ the converter reads.
// Part of convert.cpp, included after its anonymous namespace.

// The list's edits: each an `@ FILE: why` line (FILE as Factorio's repository names it: the input
// whose path ends with it), then the old text's lines, each after `- `, and the new text's, each after
// `+ ` (a lone `-` or `+` is an empty line). Every occurrence of the old text in FILE becomes the new
// text, before the configuration and the front end read it, on every platform and configuration
// alike. An edit whose file is not an input of this conversion is skipped (a conversion of a part of
// the game: convert.cmd's CommonUtil, Agui and Util); one whose old text the file does not have is
// an error, so that an edit that went stale with Factorio's source is seen. Used where the game's
// code differs between Windows and Linux by more than the converter can merge, and the edit is what
// kpp decided: kpp's strings are UTF-8 on every platform, wide only at the Windows API's boundaries (kovarex, 2026-11-05;
// design.md 12, "One spelling on every platform").
std::string applyConvertSourceEdits(const std::filesystem::path& overridesDir, const std::vector<std::filesystem::path>& paths,
                                    const std::vector<std::string*>& texts)
{
  std::string list;
  std::filesystem::path listPath = overridesDir / "source-edits.txt";
  std::error_code ec;
  if (overridesDir.empty() || !std::filesystem::exists(listPath, ec) || !readFile(listPath, list))
    return std::string();
  struct SourceEdit
  {
    std::string file, why;
    std::string from, to;
    bool hasFrom = false, hasTo = false;
    int line = 0;
  };
  std::vector<SourceEdit> edits;
  std::string errors;
  auto error = [&](int line, const std::string& what)
  { errors += listPath.generic_string() + ":" + std::to_string(line) + ": " + what + "\n"; };
  int lineNumber = 0;
  for (size_t at = 0; at < list.size();)
  {
    size_t end = list.find('\n', at);
    if (end == std::string::npos)
      end = list.size();
    std::string line = list.substr(at, end - at);
    at = end + 1;
    ++lineNumber;
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    if (line.empty() || line[0] == '#')
      continue;
    if (line[0] == '@')
    {
      size_t colon = line.find(": ");
      if (line.size() < 3 || line[1] != ' ' || colon == std::string::npos)
      {
        error(lineNumber, "`" + line + "` is not `@ FILE: why`");
        continue;
      }
      edits.push_back({line.substr(2, colon - 2), line.substr(colon + 2)});
      edits.back().line = lineNumber;
      continue;
    }
    if ((line[0] != '-' && line[0] != '+') || (line.size() > 1 && line[1] != ' ') || edits.empty())
    {
      error(lineNumber, "`" + line + "` is not `- old line` or `+ new line` after an `@ FILE: why` line");
      continue;
    }
    SourceEdit& e = edits.back();
    std::string text = line.size() > 1 ? line.substr(2) : std::string();
    if (line[0] == '-')
    {
      if (e.hasTo)
      {
        error(lineNumber, "an old line after the new ones (an edit is its `-` lines, then its `+` lines)");
        continue;
      }
      e.from += (e.hasFrom ? "\n" : "") + text;
      e.hasFrom = true;
    }
    else
    {
      e.to += (e.hasTo ? "\n" : "") + text;
      e.hasTo = true;
    }
  }
  for (const SourceEdit& e : edits)
    if (!e.hasFrom)
      error(e.line, "the edit of " + e.file + " has no old text");
  if (!errors.empty())
    return errors;
  auto lower = [](std::string s)
  {
    for (char& c : s)
      c = char(std::tolower((unsigned char)c));
    return s;
  };
  // An edit's file is the input whose path ends with it (the conversions of convert.cmd's kpp\ give
  // no --convert-base).
  std::vector<std::string> inputPaths;
  for (const std::filesystem::path& path : paths)
    inputPaths.push_back(lower("/" + std::filesystem::absolute(path, ec).lexically_normal().generic_string()));
  for (const SourceEdit& e : edits)
  {
    std::string suffix = lower("/" + e.file);
    size_t input = 0;
    while (input < inputPaths.size() && !(inputPaths[input].size() >= suffix.size() &&
                                          inputPaths[input].compare(inputPaths[input].size() - suffix.size(), suffix.size(), suffix) == 0))
      ++input;
    if (input == inputPaths.size())
      continue;
    std::string& text = *texts[input];
    // In the file's own line endings.
    bool crlf = text.find("\r\n") != std::string::npos;
    auto lineEndings = [&](std::string s)
    {
      if (!crlf)
        return s;
      std::string out;
      for (char c : s)
      {
        if (c == '\n')
          out += '\r';
        out += c;
      }
      return out;
    };
    std::string from = lineEndings(e.from), to = lineEndings(e.to);
    size_t count = 0;
    for (size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size()))
    {
      text.replace(at, from.size(), to);
      ++count;
    }
    if (count == 0)
      error(e.line, e.file + " does not have the edit's old text (" + e.why + "): its source changed, the edit is to be written again");
  }
  return errors;
}

// The list's headers written in place (overrides/in-place-includes.txt): each line `FILE: HEADER`, both as
// Factorio's repository names them, says that FILE includes HEADER as its own code, which the header's text makes
// with FILE's macros where FILE includes it: each line of FILE that includes HEADER's file name, outside block
// comments, becomes HEADER's text, between two comment lines that name it, as the preprocessor reads it, before
// the configuration and the front end read FILE (after its source edits). No file includes HEADER then, so it is
// converted only as each includer's code, and on its own not at all (a header no file includes is left out, and
// so is such a header given alone: convertInPlaceOnly). imgui's stb headers: stb_textedit.h, which
// imgui_internal.h includes in its namespace ImGuiStb (its declarations, with `#define STB_TEXTEDIT_STRING
// ImGuiTextEditState`) and imgui.cpp again with its implementation and the functions and macros that
// implementation calls; stb_truetype.h, which imgui_draw.cpp includes with its implementation, static to that
// file (STBTT_STATIC), allocating through imgui (`#define STBTT_malloc(x,u) ((void)(u), ImGui::MemAlloc(x))`). A
// template's header, which its includer includes again with other macros each time, is its text each time, as C
// reads it: SDL3's yuv_rgb_std.c defines RGB_FORMAT and STD_FUNCTION_NAME and includes yuv_rgb_std_func.h, 19
// times, and SDL_x11dyn.c and SDL_x11dyn.h define SDL_X11_SYM and include the X macros' SDL_x11sym.h. FILE is the
// input whose path ends with it (an entry whose FILE is no input of this conversion is skipped, as a source
// edit's is); HEADER is the input whose path ends with it, its text after its own source edits, else the file at
// that path below the conversion's base (--convert-base): fontstash's stb_truetype.h, beside no imgui file. (A
// header that has headers of its own written in place has them in its text where its entries come before those
// that take it in.) A HEADER found nowhere, or a FILE with no line that includes it, is an error.
std::string applyConvertInPlaceIncludes(const std::filesystem::path& overridesDir, const std::filesystem::path& convertBase,
                                        const std::vector<std::filesystem::path>& paths, const std::vector<std::string*>& texts)
{
  convertInPlaceHeaders.clear();
  convertInPlaceOnly.clear();
  std::string list;
  std::filesystem::path listPath = overridesDir / "in-place-includes.txt";
  std::error_code ec;
  if (overridesDir.empty() || !std::filesystem::exists(listPath, ec) || !readFile(listPath, list))
    return std::string();
  std::string errors;
  auto error = [&](int line, const std::string& what)
  { errors += listPath.generic_string() + ":" + std::to_string(line) + ": " + what + "\n"; };
  auto lower = [](std::string s)
  {
    for (char& c : s)
      c = char(std::tolower((unsigned char)c));
    return s;
  };
  std::vector<std::string> inputPaths;
  for (const std::filesystem::path& path : paths)
    inputPaths.push_back(lower("/" + std::filesystem::absolute(path, ec).lexically_normal().generic_string()));
  auto inputEndingWith = [&](const std::string& file)
  {
    std::string suffix = lower("/" + file);
    for (size_t k = 0; k < inputPaths.size(); ++k)
      if (inputPaths[k].size() >= suffix.size() && inputPaths[k].compare(inputPaths[k].size() - suffix.size(), suffix.size(), suffix) == 0)
        return k;
    return SIZE_MAX;
  };
  // The lines of a text that include a file (`#include "stb_textedit.h"`, `#  include <stb_truetype.h>`), by where each
  // starts and ends, with the file's name; not one in a block comment, which C does not read (yuv_rgb_sse.c's functions
  // that SDL does not build, `/* SDL doesn't use these atm ...`, 18 of its includes of yuv_rgb_sse_func.h).
  struct IncludeLine
  {
    size_t start = 0, end = 0;
    std::string name;
  };
  auto allIncludeLines = [](const std::string& text)
  {
    std::vector<IncludeLine> includes;
    bool inComment = false; // (whether a block comment is open where the line starts, as preprocessText reads it)
    for (size_t lineStart = 0; lineStart < text.size();)
    {
      size_t lineEnd = logicalLineEnd(text, lineStart, inComment);
      bool commentAtStart = inComment;
      inComment = blockCommentOpenAfter(std::string_view(text).substr(lineStart, lineEnd - lineStart), inComment);
      size_t k = text.find_first_not_of(" \t", lineStart);
      if (!commentAtStart && k < lineEnd && text[k] == '#')
      {
        k = text.find_first_not_of(" \t", k + 1);
        if (k != std::string::npos && text.compare(k, 7, "include") == 0)
        {
          size_t open = text.find_first_not_of(" \t", k + 7);
          if (open < lineEnd && (text[open] == '"' || text[open] == '<'))
          {
            size_t close = text.find(text[open] == '<' ? '>' : '"', open + 1);
            std::string included = text.substr(open + 1, close - open - 1);
            if (close < lineEnd)
              includes.push_back({lineStart, lineEnd > lineStart && text[lineEnd - 1] == '\r' ? lineEnd - 1 : lineEnd,
                                  std::filesystem::path(included).filename().generic_string()});
          }
        }
      }
      lineStart = lineEnd + 1;
    }
    return includes;
  };
  auto includeLines = [&](const std::string& text, const std::string& name)
  {
    std::vector<std::pair<size_t, size_t>> includes;
    for (const IncludeLine& include : allIncludeLines(text))
      if (include.name == name)
        includes.push_back({include.start, include.end});
    return includes;
  };
  std::set<size_t> placedInputs; // (the headers written in place that are inputs)
  int lineNumber = 0;
  for (size_t at = 0; at < list.size();)
  {
    size_t end = list.find('\n', at);
    if (end == std::string::npos)
      end = list.size();
    std::string line = list.substr(at, end - at);
    at = end + 1;
    ++lineNumber;
    size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
    if (a == std::string::npos || line[a] == '#')
      continue;
    line = line.substr(a, b - a + 1);
    size_t colon = line.find(": ");
    if (colon == std::string::npos || colon == 0 || colon + 2 >= line.size())
    {
      error(lineNumber, "`" + line + "` is not `FILE: HEADER`");
      continue;
    }
    std::string file = line.substr(0, colon), headerPath = line.substr(colon + 2);
    size_t includer = inputEndingWith(file);
    if (includer == SIZE_MAX)
      continue;
    std::string header;
    if (size_t input = inputEndingWith(headerPath); input != SIZE_MAX)
    {
      header = *texts[input];
      placedInputs.insert(input);
    }
    else if (convertBase.empty() || !readFile(convertBase / headerPath, header))
    {
      error(lineNumber, headerPath + " is no input of this conversion and no file below its base (--convert-base)");
      continue;
    }
    std::string& text = *texts[includer];
    std::string name = std::filesystem::path(headerPath).filename().generic_string();
    std::vector<std::pair<size_t, size_t>> includes = includeLines(text, name);
    if (includes.empty())
    {
      error(lineNumber, file + " has no line that includes " + name);
      continue;
    }
    // In the includer's line endings, ending with one.
    bool crlf = text.find("\r\n") != std::string::npos;
    std::string body;
    for (size_t k = 0; k < header.size(); ++k)
      if (header[k] != '\r' || k + 1 >= header.size() || header[k + 1] != '\n')
      {
        if (header[k] == '\n' && crlf)
          body += '\r';
        body += header[k];
      }
    if (!body.empty() && body.back() != '\n')
      body += crlf ? "\r\n" : "\n";
    std::string lineEnd = crlf ? "\r\n" : "\n";
    std::string placed = "// " + name + ", written here as the preprocessor reads it (in-place-includes.txt)" + lineEnd + body +
                         "// (the end of " + name + ")";
    for (size_t k = includes.size(); k-- > 0;) // (from the last, so that the lines before keep their places)
      text.replace(includes[k].first, includes[k].second - includes[k].first, placed);
    convertInPlaceHeaders[pathKeyOf(paths[includer])].insert(name);
  }
  // A header written in place that no input includes now is its includers' code only: alone, it has none of the macros
  // they give it (yuv_rgb_sse_func.h, without RGB_FORMAT, reaches its `#error PACK_PIXEL unimplemented`, and its function
  // is named SSE_FUNCTION_NAME). Its text goes, so that nothing parses it alone, and the conversion leaves it out, where
  // it is given alone too (convertInPlaceOnly). Each text is read once for the names it includes, and an includer whose
  // text went before counts no more, as a text read again then would show: Blender's 815 headers written in place (765
  // generated shader files among them), each looked for in its 9,645 inputs, took the conversion ten minutes.
  std::map<std::string, std::vector<size_t>> placedIncluders;
  for (size_t input : placedInputs)
    placedIncluders[paths[input].filename().generic_string()];
  if (!placedIncluders.empty())
    for (size_t k = 0; k < texts.size(); ++k)
      for (const IncludeLine& include : allIncludeLines(*texts[k]))
        if (auto found = placedIncluders.find(include.name); found != placedIncluders.end() && (found->second.empty() || found->second.back() != k))
          found->second.push_back(k);
  std::set<size_t> cleared;
  for (size_t input : placedInputs)
  {
    const std::vector<size_t>& includers = placedIncluders[paths[input].filename().generic_string()];
    if (std::any_of(includers.begin(), includers.end(), [&](size_t k) { return k != input && !cleared.count(k); }))
      continue;
    texts[input]->clear();
    cleared.insert(input);
    convertInPlaceOnly.insert(pathKeyOf(paths[input]));
  }
  return errors;
}

// C11's keyword _Static_assert, as C23 and C++ spell it, static_assert, which kpp has: in a C library's texts before
// anything reads them, so that one at file scope is a declaration and a macro's is one where it is used (SDL_stdinc.h's
// SDL_COMPILE_TIME_ASSERT is `_Static_assert(x, #x)` for C11, which SDL_copyp asserts with). Not in a comment, a string
// or a character constant. Returns how many it spelled so.
int spellCStaticAsserts(std::string& text)
{
  static const std::string keyword = "_Static_assert";
  int count = 0;
  for (size_t i = 0; i < text.size();)
  {
    char c = text[i];
    if (c == '/' && i + 1 < text.size() && (text[i + 1] == '/' || text[i + 1] == '*'))
    {
      size_t end = text[i + 1] == '/' ? text.find('\n', i) : text.find("*/", i + 2);
      i = end == std::string::npos ? text.size() : end + (text[i + 1] == '/' ? 0 : 2);
      continue;
    }
    if (c == '"' || c == '\'')
    {
      size_t j = i + 1;
      while (j < text.size() && text[j] != c && text[j] != '\n')
        j += text[j] == '\\' ? 2 : 1;
      i = j + 1;
      continue;
    }
    if (!(isalpha((unsigned char)c) || c == '_'))
    {
      ++i;
      continue;
    }
    size_t j = i;
    while (j < text.size() && (isalnum((unsigned char)text[j]) || text[j] == '_'))
      ++j;
    if (j - i == keyword.size() && text.compare(i, keyword.size(), keyword) == 0)
    {
      text.replace(i, keyword.size(), "static_assert");
      ++count;
      j = i + 13;
    }
    i = j;
  }
  return count;
}

// C++: clang's nullability qualifiers (`_Nonnull`, `_Nullable`, `_Nullable_result`, `_Null_unspecified`), which say
// nothing about a pointer's type or its code, only what clang's warnings and sanitizers check, erased from the texts,
// directives' included, as the C import's parse drops them: so a macro of one is a macro of nothing, erased at its uses
// (Vulkan Memory Allocator's `#define VMA_NULLABLE _Nullable` under clang, `VmaAllocator VMA_NULLABLE allocator`). Each
// goes as as many spaces, so that every other place keeps its line and column. Until 2026-12-14 such a macro was a
// constant of the qualifier's name, its uses parse errors (38 errors of Blender's check, in vk_mem_alloc).
int eraseNullabilityQualifiers(std::string& text)
{
  static const std::array<std::string_view, 4> qualifiers = {"_Nonnull", "_Nullable", "_Nullable_result",
                                                              "_Null_unspecified"};
  if (text.find("_N") == std::string::npos)
    return 0;
  int count = 0;
  for (size_t i = 0; i < text.size();)
  {
    char c = text[i];
    if (c == '/' && i + 1 < text.size() && (text[i + 1] == '/' || text[i + 1] == '*'))
    {
      size_t end = text[i + 1] == '/' ? text.find('\n', i) : text.find("*/", i + 2);
      i = end == std::string::npos ? text.size() : end + (text[i + 1] == '/' ? 0 : 2);
      continue;
    }
    // (a raw string, whose text holds quotes that end nothing, and a number's digit separator, `1'000`, which starts
    // no character literal)
    if (size_t raw = c == '"' ? rawStringEnd(text, i) : std::string::npos; raw != std::string::npos)
    {
      i = raw;
      continue;
    }
    if (c == '\'' && isDigitSeparator(text, i))
    {
      ++i;
      continue;
    }
    if (c == '"' || c == '\'')
    {
      size_t j = i + 1;
      while (j < text.size() && text[j] != c && text[j] != '\n')
        j += text[j] == '\\' ? 2 : 1;
      i = j + 1;
      continue;
    }
    if (!isIdentChar(c))
    {
      ++i;
      continue;
    }
    size_t j = i;
    while (j < text.size() && isIdentChar(text[j]))
      ++j;
    std::string_view word(text.data() + i, j - i);
    if (std::find(qualifiers.begin(), qualifiers.end(), word) != qualifiers.end())
    {
      text.replace(i, j - i, j - i, ' ');
      ++count;
    }
    i = j;
  }
  return count;
}

namespace
{
  // A function-like macro of a C library's texts.
  struct CMacroDefinition
  {
    std::vector<std::string> params; // (`...` last for a variadic macro)
    std::string body;                // its text, each run of spaces outside literals and comments one space
  };

  // A directive's logical line from offset at (its `#`): its text with continuations joined, a `//` comment a space and
  // a block comment kept on the line (its line breaks spaces), and where it ends (the offset of its last line's newline,
  // or the text's end).
  std::string cMacroLogicalLine(const std::string& text, size_t at, size_t& end)
  {
    std::string out;
    size_t i = at;
    while (i < text.size() && text[i] != '\n')
    {
      size_t newline = text[i] != '\\' ? 0 : text.compare(i + 1, 1, "\n") == 0 ? 2 : text.compare(i + 1, 2, "\r\n") == 0 ? 3 : 0;
      if (newline)
      {
        i += newline;
        out += ' ';
        continue;
      }
      if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '*')
      {
        size_t close = text.find("*/", i + 2);
        for (size_t stop = close == std::string::npos ? text.size() : close + 2; i < stop; ++i)
          if (text[i] == '\\' && text.compare(i + 1, 1, "\n") == 0)
            ++i;
          else if (text[i] == '\\' && text.compare(i + 1, 2, "\r\n") == 0)
            i += 2;
          else
            out += text[i] == '\n' || text[i] == '\r' || text[i] == '\t' ? ' ' : text[i];
        continue;
      }
      if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '/')
      {
        while (i < text.size() && text[i] != '\n')
          i += text[i] != '\\' ? 1 : text.compare(i + 1, 1, "\n") == 0 ? 2 : text.compare(i + 1, 2, "\r\n") == 0 ? 3 : 1;
        break;
      }
      if (size_t quoted = quotedEnd(text, i); quoted != std::string::npos)
      {
        out += text.substr(i, quoted - i);
        i = quoted;
        continue;
      }
      out += text[i] == '\r' || text[i] == '\t' ? ' ' : text[i];
      ++i;
    }
    end = std::min(i, text.size());
    return out;
  }

  // The extent of the literal or block comment at offset i of s (its last character's offset), or i.
  size_t cMacroLiteralEnd(const std::string& s, size_t i)
  {
    if (size_t quoted = quotedEnd(s, i); quoted != std::string::npos)
      return quoted - 1;
    if (s.compare(i, 2, "/*") == 0)
    {
      size_t close = s.find("*/", i + 2);
      return close == std::string::npos ? s.size() - 1 : close + 1;
    }
    return i;
  }

  // s with its block comments a space each.
  std::string cMacroWithoutComments(const std::string& s)
  {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i)
    {
      size_t end = cMacroLiteralEnd(s, i);
      if (s.compare(i, 2, "/*") == 0)
        out += ' ';
      else
        out.append(s, i, end - i + 1);
      i = end;
    }
    return out;
  }

  // s with each run of spaces outside its literals and comments one space, and none at either end.
  std::string cMacroCollapsed(const std::string& s)
  {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i)
    {
      if (s[i] == ' ')
      {
        if (!out.empty() && out.back() != ' ')
          out += ' ';
        continue;
      }
      size_t end = cMacroLiteralEnd(s, i);
      out.append(s, i, end - i + 1);
      i = end;
    }
    while (!out.empty() && out.back() == ' ')
      out.pop_back();
    return out;
  }

  std::string cMacroIdentifierAt(const std::string& text, size_t at)
  {
    size_t end = at;
    if (at < text.size() && (isalpha((unsigned char)text[at]) || text[at] == '_'))
      while (end < text.size() && isIdentChar(text[end]))
        ++end;
    return text.substr(at, end - at);
  }

  // The function-like macro that a directive's logical line (cMacroLogicalLine) defines, `#define NAME(PARAMS) BODY`: its
  // name, with its definition in d; nothing for another line.
  std::string cMacroDefined(const std::string& line, CMacroDefinition& d)
  {
    size_t k = line.find_first_not_of(' ', 1);
    if (k == std::string::npos || line.compare(k, 6, "define") != 0 || k + 6 >= line.size() || line[k + 6] != ' ')
      return std::string();
    k = line.find_first_not_of(' ', k + 6);
    std::string name = k == std::string::npos ? std::string() : cMacroIdentifierAt(line, k);
    if (name.empty() || k + name.size() >= line.size() || line[k + name.size()] != '(')
      return std::string();
    size_t close = line.find(')', k + name.size());
    if (close == std::string::npos)
      return std::string();
    d = CMacroDefinition();
    std::string list = line.substr(k + name.size() + 1, close - k - name.size() - 1);
    for (size_t from = 0; from <= list.size();)
    {
      size_t comma = std::min(list.find(',', from), list.size());
      std::string param = cMacroCollapsed(list.substr(from, comma - from));
      if (!param.empty() && param[0] == ' ')
        param.erase(0, 1);
      if (!param.empty())
        d.params.push_back(param);
      from = comma + 1;
    }
    d.body = cMacroCollapsed(line.substr(close + 1));
    if (!d.body.empty() && d.body[0] == ' ')
      d.body.erase(0, 1);
    standardVariadicParameter(d.params, d.body);
    return name;
  }

  // C's replacement of a use: each parameter the argument's text, its spelling as a string after `#`, and `##` pasting
  // the tokens either side of it. The body's comments are kept where they are, as the conversion keeps the comments of a
  // macro's expansion, but beside `##` and after `#`, where they are spaces those operators skip; and so are those within
  // the arguments (withComments: CMacroArgumentComments' within) where neither takes them.
  std::string cMacroExpansion(const CMacroDefinition& d, const std::vector<std::string>& args,
                              const std::vector<std::string>* withComments = nullptr)
  {
    struct Piece
    {
      std::string text;
      bool spaceBefore = false;
    };
    std::vector<Piece> tokens;
    const std::string& b = d.body;
    for (size_t i = 0; i < b.size();)
    {
      bool space = false;
      while (i < b.size() && b[i] == ' ')
      {
        space = true;
        ++i;
      }
      if (i >= b.size())
        break;
      size_t end = i + 1;
      if (isIdentChar(b[i]))
        while (end < b.size() && isIdentChar(b[end]))
          ++end;
      else if (size_t quoted = quotedEnd(b, i); quoted != std::string::npos)
        end = quoted;
      else if (b[i] == '#' && i + 1 < b.size() && b[i + 1] == '#')
        end = i + 2;
      else if (b.compare(i, 2, "/*") == 0)
        end = cMacroLiteralEnd(b, i) + 1;
      tokens.push_back({b.substr(i, end - i), space});
      i = end;
    }
    auto comment = [](const Piece& t) { return t.text.compare(0, 2, "/*") == 0; };
    std::vector<Piece> kept;
    for (size_t k = 0; k < tokens.size(); ++k)
    {
      size_t next = k;
      while (next < tokens.size() && comment(tokens[next]))
        ++next;
      bool beforePaste = next < tokens.size() && tokens[next].text == "##";
      bool afterOperator = !kept.empty() && (kept.back().text == "##" || kept.back().text == "#");
      if (!comment(tokens[k]) || (!beforePaste && !afterOperator))
        kept.push_back(std::move(tokens[k]));
    }
    tokens = std::move(kept);
    auto parameterOf = [&](const std::string& name)
    {
      for (size_t p = 0; p < d.params.size(); ++p)
        if (d.params[p] == name || (name == "__VA_ARGS__" && d.params[p] == "..."))
          return p < args.size() ? p : std::string::npos;
      return std::string::npos;
    };
    std::string out;
    bool paste = false;
    for (size_t k = 0; k < tokens.size(); ++k)
    {
      const Piece& t = tokens[k];
      if (t.text == "##")
      {
        paste = true;
        continue;
      }
      std::string piece = t.text;
      if (t.text == "#" && k + 1 < tokens.size())
        if (size_t p = parameterOf(tokens[k + 1].text); p != std::string::npos)
        {
          piece = "\"";
          for (char c : args[p])
            piece += c == '"' || c == '\\' ? std::string("\\") + c : std::string(1, c);
          piece += "\"";
          ++k;
        }
      if (size_t p = parameterOf(t.text); p != std::string::npos && piece == t.text)
      {
        bool pasted = paste || (k + 1 < tokens.size() && tokens[k + 1].text == "##");
        piece = withComments && p < withComments->size() && !pasted ? (*withComments)[p] : args[p];
      }
      if (!paste && t.spaceBefore && !out.empty())
        out += ' ';
      out += piece;
      paste = false;
    }
    return out;
  }

  // A use's arguments' comments (cMacroArguments), on the line, a `//` one as a block comment: each argument with those
  // between its first token and its last, and on their own, in order, those before and after them, which say what an
  // argument is at the use (`buffer, /* the resource */`), to be written once, before the use's expansion, not at each
  // place of its parameter.
  struct CMacroArgumentComments
  {
    std::vector<std::string> within;
    std::string around;
  };

  // An argument's text with its comments (cMacroArguments) with those before its first token and after its last spaces,
  // as `#` reads them, and added to around.
  std::string cMacroArgumentCommentsApart(const std::string& kept, std::string& around)
  {
    std::vector<std::pair<size_t, size_t>> comments;            // [begin, end] of each
    size_t first = std::string::npos, last = std::string::npos; // the argument's first and last character but them
    for (size_t i = 0; i < kept.size(); ++i)
    {
      size_t end = cMacroLiteralEnd(kept, i);
      if (kept.compare(i, 2, "/*") == 0)
        comments.push_back({i, end});
      else if (kept[i] != ' ')
      {
        first = std::min(first, i);
        last = end;
      }
      i = end;
    }
    std::string out = kept;
    for (auto it = comments.rbegin(); it != comments.rend(); ++it)
      if (first == std::string::npos || it->first < first || it->first > last)
        out.replace(it->first, it->second - it->first + 1, " ");
    for (const auto& [begin, end] : comments)
      if (first == std::string::npos || begin < first || begin > last)
        around += (around.empty() ? "" : " ") + kept.substr(begin, end - begin + 1);
    return out;
  }

  // A use's arguments, from its `(` at offset open of text to the `)` that closes it: each with its comments and line
  // breaks spaces and each run of spaces one, none at either end, as `#` spells it; a variadic macro's last ones one,
  // `__VA_ARGS__`, with the commas and spaces between them. comments, when given, gets their comments. Returns the offset
  // of the `)`, or npos where the text ends first or the arguments are not d's parameters.
  size_t cMacroArguments(const std::string& text, size_t open, const CMacroDefinition& d, std::vector<std::string>& args,
                         CMacroArgumentComments* comments = nullptr)
  {
    args.clear();
    std::vector<std::string> commented;
    std::string arg, kept;
    int depth = 0;
    size_t i = open;
    for (; i < text.size(); ++i)
    {
      char c = text[i];
      if (size_t quoted = quotedEnd(text, i); quoted != std::string::npos)
      {
        arg += text.substr(i, quoted - i);
        kept += text.substr(i, quoted - i);
        i = quoted - 1;
        continue;
      }
      if (c == '/' && i + 1 < text.size() && (text[i + 1] == '*' || text[i + 1] == '/'))
      {
        // (a comment is a space; the loop steps past its last character)
        bool block = text[i + 1] == '*';
        size_t close = block ? text.find("*/", i + 2) : text.find('\n', i);
        if (close != std::string::npos)
        {
          std::string comment = text.substr(i + 2, close - i - 2);
          for (size_t star = comment.find("*/"); star != std::string::npos; star = comment.find("*/", star))
            comment.insert(star + 1, " ");
          for (char& ch : comment)
            ch = ch == '\n' || ch == '\r' || ch == '\t' ? ' ' : ch;
          kept += " /*" + comment + (block ? "*/ " : " */ ");
        }
        i = close == std::string::npos ? text.size() : block ? close + 1 : close - 1;
        arg += ' ';
        continue;
      }
      if (c == '(' && depth++ == 0)
        continue;
      if (c == ')' && --depth == 0)
        break;
      if (c == ',' && depth == 1)
      {
        args.push_back(arg);
        commented.push_back(kept);
        arg.clear();
        kept.clear();
        continue;
      }
      arg += c == '\n' || c == '\r' || c == '\t' ? ' ' : c;
      kept += c == '\n' || c == '\r' || c == '\t' ? ' ' : c;
    }
    if (i >= text.size())
      return std::string::npos;
    args.push_back(arg);
    commented.push_back(kept);
    std::string around;
    for (std::string& k : commented)
      k = cMacroArgumentCommentsApart(k, around);
    bool variadic = !d.params.empty() && d.params.back() == "...";
    for (std::vector<std::string>* list : {&args, &commented})
      if (variadic && list->size() >= d.params.size())
      {
        // (the variadic arguments are one, `__VA_ARGS__`, with the commas and spaces between them)
        size_t fixed = d.params.size() - 1;
        std::string rest;
        for (size_t a = fixed; a < list->size(); ++a)
          rest += (a > fixed ? "," : "") + (*list)[a];
        list->resize(fixed);
        list->push_back(rest);
      }
    for (std::string& a : args)
      a = cMacroCollapsed(a); // (each run of spaces one, none at either end, as `#` spells it)
    if (args.size() == 1 && args[0].empty() && d.params.empty())
      args.clear();
    if (comments)
    {
      comments->within.clear();
      for (size_t a = 0; a < args.size(); ++a)
        comments->within.push_back(cMacroCollapsed(commented[a]));
      comments->around = std::move(around);
    }
    return args.size() == d.params.size() ? i : std::string::npos;
  }

  // s with each run of spaces in its block comments one (a comment of a macro's body whose lines the macro's continued
  // lines indented, written on one line: `/* Find the right place for |first|. * My apologies for var reuse. */`).
  std::string cMacroCommentSpacesCollapsed(const std::string& s)
  {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i)
    {
      size_t end = cMacroLiteralEnd(s, i);
      bool comment = s.compare(i, 2, "/*") == 0;
      for (size_t k = i; k <= end; ++k)
        if (!comment || s[k] != ' ' || out.empty() || out.back() != ' ')
          out += s[k];
      i = end;
    }
    return out;
  }
}

namespace
{
  // A token of C text (cNextToken): a directive, which is its logical line, a word, a literal or a number, or a punctuator.
  struct CToken
  {
    enum class Kind
    {
      Directive,
      Word,
      Literal,
      Punctuator
    };
    Kind kind = Kind::Punctuator;
    size_t begin = 0, end = 0;
  };

  // The token from offset i of s, past spaces and comments, with i moved past it; false at the text's end. A `#` that
  // starts a line (lineStart, which the newlines read set) starts a directive.
  bool cNextToken(const std::string& s, size_t& i, bool& lineStart, CToken& t)
  {
    while (i < s.size())
    {
      char c = s[i];
      if (c == '\n')
      {
        lineStart = true;
        ++i;
        continue;
      }
      if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v')
      {
        ++i;
        continue;
      }
      if (c == '\\' && (s.compare(i + 1, 1, "\n") == 0 || s.compare(i + 1, 2, "\r\n") == 0))
      {
        i += s[i + 1] == '\n' ? 2 : 3; // (a line continued outside a directive)
        continue;
      }
      if (c == '/' && i + 1 < s.size() && s[i + 1] == '*')
      {
        size_t close = s.find("*/", i + 2);
        i = close == std::string::npos ? s.size() : close + 2;
        continue;
      }
      if (c == '/' && i + 1 < s.size() && s[i + 1] == '/')
      {
        while (i < s.size() && s[i] != '\n')
          ++i;
        continue;
      }
      t.begin = i;
      if (lineStart && c == '#')
      {
        size_t end = i;
        cMacroLogicalLine(s, i, end);
        t.kind = CToken::Kind::Directive;
        i = t.end = std::max(end, i + 1);
        return true;
      }
      lineStart = false;
      if (size_t quoted = quotedEnd(s, i); quoted != std::string::npos)
      {
        i = quoted;
        t.kind = CToken::Kind::Literal;
      }
      else if (isdigit((unsigned char)c) || (c == '.' && i + 1 < s.size() && isdigit((unsigned char)s[i + 1])))
      {
        // (a number, C's pp-number: its letters are no names, `1e+5`'s sign after its exponent part of it)
        size_t j = i + 1;
        while (j < s.size() && (isIdentChar(s[j]) || s[j] == '.' || ((s[j] == '+' || s[j] == '-') && strchr("eEpP", s[j - 1]))))
          ++j;
        i = j;
        t.kind = CToken::Kind::Literal;
      }
      else if (isalpha((unsigned char)c) || c == '_')
      {
        size_t j = i + 1;
        while (j < s.size() && isIdentChar(s[j]))
          ++j;
        i = j;
        t.kind = CToken::Kind::Word;
      }
      else
      {
        ++i;
        t.kind = CToken::Kind::Punctuator;
      }
      t.end = i;
      return true;
    }
    return false;
  }

  // The names in C text, outside its literals.
  std::vector<std::string> cNamesIn(const std::string& s)
  {
    std::vector<std::string> out;
    bool lineStart = false;
    CToken t;
    for (size_t i = 0; cNextToken(s, i, lineStart, t);)
      if (t.kind == CToken::Kind::Word)
        out.push_back(s.substr(t.begin, t.end - t.begin));
    return out;
  }

  // The tokens of C text (cNextToken), each with its text.
  std::vector<std::pair<CToken::Kind, std::string>> cTokensOf(const std::string& s)
  {
    std::vector<std::pair<CToken::Kind, std::string>> out;
    bool lineStart = false;
    CToken t;
    for (size_t i = 0; cNextToken(s, i, lineStart, t);)
      out.push_back({t.kind, s.substr(t.begin, t.end - t.begin)});
    return out;
  }

  // A call around a place of C text: the name before its `(` and the argument the place is in.
  struct CCallAround
  {
    std::string name;
    size_t argument = 0;
  };

  // A place of a parameter in a macro's body: whether # or ## takes it as written, and the calls around it, outermost
  // first.
  struct CParameterPlace
  {
    bool quoted = false;
    std::vector<CCallAround> calls;
  };

  // The places of a parameter (its name; __VA_ARGS__ for a variadic macro's last) in a macro's body.
  std::vector<CParameterPlace> cParameterPlaces(const std::string& body, const std::string& param)
  {
    std::vector<std::pair<CToken::Kind, std::string>> tokens = cTokensOf(body);
    std::vector<CParameterPlace> places;
    std::vector<CCallAround> open; // each open parenthesis (a call's without a name where no word is before it)
    for (size_t k = 0; k < tokens.size(); ++k)
    {
      const std::string& w = tokens[k].second;
      if (w == "(")
        open.push_back({k > 0 && tokens[k - 1].first == CToken::Kind::Word ? tokens[k - 1].second : std::string(), 0});
      else if (w == ")" && !open.empty())
        open.pop_back();
      else if (w == "," && !open.empty())
        ++open.back().argument;
      else if (w == param && tokens[k].first == CToken::Kind::Word)
      {
        CParameterPlace place;
        bool stringized = k > 0 && tokens[k - 1].second == "#" && !(k > 1 && tokens[k - 2].second == "#");
        bool pasted = (k > 1 && tokens[k - 1].second == "#" && tokens[k - 2].second == "#") ||
                      (k + 2 < tokens.size() && tokens[k + 1].second == "#" && tokens[k + 2].second == "#");
        place.quoted = stringized || pasted;
        for (const CCallAround& c : open)
          if (!c.name.empty())
            place.calls.push_back(c);
        places.push_back(std::move(place));
      }
    }
    return places;
  }

  // Where statements start in C code read token by token: after `;`, `{`, `}`, a case's or a label's `:`, else, do and
  // the `)` of an if's, a loop's or a switch's condition, outside parentheses, in a function's body or a block of one. A
  // brace opens such code after a `)` (a function's body) or where a statement starts in it; not a struct's members, an
  // initializer or an `extern "C"` block.
  struct CStatementStarts
  {
    std::vector<bool> braces;     // each open brace: whether it opens code
    std::vector<size_t> outer;    // the parentheses open where each brace opened
    std::vector<bool> conditions; // each open parenthesis: whether it is an if's, a loop's or a switch's condition
    bool topCode = false;         // whether it is code where no brace is open (an expansion's text)
    bool startsNext = true;       // whether a statement starts at the next token, where it is code
    bool afterParen = false;      // whether the last token was a `)`
    bool afterCondition = false;  // whether it was if, while, for or switch

    bool code() const { return braces.empty() ? topCode : braces.back(); }
    bool here() const { return startsNext && code() && conditions.size() == (outer.empty() ? 0 : outer.back()); }
    void word(const std::string& w)
    {
      startsNext = w == "else" || w == "do";
      afterCondition = w == "if" || w == "while" || w == "for" || w == "switch";
      afterParen = false;
    }
    void literal() { startsNext = afterParen = afterCondition = false; }
    // (before and after: the characters beside it, a `::`'s other colon)
    void punctuator(char c, char before, char after)
    {
      bool condition = afterCondition, paren = afterParen, statement = here();
      startsNext = afterParen = afterCondition = false;
      if (c == '(')
        conditions.push_back(condition);
      else if (c == ')')
      {
        if (conditions.size() > (outer.empty() ? 0 : outer.back()))
        {
          startsNext = conditions.back();
          conditions.pop_back();
        }
        afterParen = true;
      }
      else if (c == '{')
      {
        braces.push_back(paren || statement);
        outer.push_back(conditions.size());
        startsNext = true;
      }
      else if (c == '}')
      {
        if (!braces.empty())
        {
          conditions.resize(outer.back());
          braces.pop_back();
          outer.pop_back();
        }
        startsNext = true;
      }
      else
        startsNext = c == ';' || (c == ':' && before != ':' && after != ':');
    }
  };

  // Whether C text is statements: a block or a statement of if, for, while, switch, return, goto, break, continue, case
  // or default first, or a `;` outside parentheses and brackets; not a do/while statement; its braces, parentheses and
  // brackets balanced.
  bool cStatements(const std::string& s)
  {
    static const std::set<std::string> words = {"if", "for", "while", "switch", "return", "goto", "break", "continue", "case",
                                                "default"};
    std::vector<char> open;
    bool semicolon = false, first = true, starts = false, lineStart = false;
    CToken t;
    for (size_t i = 0; cNextToken(s, i, lineStart, t);)
    {
      std::string text = s.substr(t.begin, t.end - t.begin);
      if (first)
      {
        if (text == "do")
          return false;
        starts = text == "{" || (t.kind == CToken::Kind::Word && words.count(text));
        first = false;
      }
      if (t.kind != CToken::Kind::Punctuator)
        continue;
      char c = s[t.begin];
      if (c == '(' || c == '[' || c == '{')
        open.push_back(c == '(' ? ')' : c == '[' ? ']' : '}');
      else if (c == ')' || c == ']' || c == '}')
      {
        if (open.empty() || open.back() != c)
          return false;
        open.pop_back();
      }
      else if (c == ';' && std::all_of(open.begin(), open.end(), [](char o) { return o == '}'; }))
        semicolon = true;
    }
    return open.empty() && (starts || semicolon);
  }

  // A directive's word (`define`, `if`, ...) in its logical line (cMacroLogicalLine), and where it ends.
  std::string cDirectiveWord(const std::string& line, size_t& after)
  {
    size_t k = line.find_first_not_of(' ', 1);
    std::string word = k == std::string::npos ? std::string() : cMacroIdentifierAt(line, k);
    after = k == std::string::npos ? line.size() : k + word.size();
    return word;
  }
  // The library's macros by name, each distinct definition once: every macro's bodies, the function-like ones'
  // definitions and the object-like ones' bodies.
  struct CMacroTable
  {
    std::map<std::string, std::vector<std::string>> bodies, objectLike;
    std::map<std::string, std::vector<CMacroDefinition>> functionLike;
  };

  // Whether an #if, #ifdef, #ifndef or #elif line's condition is true or false by the names decided alone (each true where
  // the build defines it, false where it leaves it undefined): `#ifdef NAME`, `#ifndef NAME`, `#if defined(NAME)`, `#if
  // !defined NAME`; nothing for any other condition, or a name not decided.
  std::optional<bool> cConditionByNames(const std::string& word, const std::string& condition,
                                        const std::map<std::string, bool>& decided)
  {
    std::vector<std::pair<CToken::Kind, std::string>> tokens = cTokensOf(condition);
    bool negated = word == "ifndef";
    size_t k = 0;
    if (word == "if" || word == "elif")
    {
      if (k < tokens.size() && tokens[k].second == "!")
      {
        negated = true;
        ++k;
      }
      if (k >= tokens.size() || tokens[k].second != "defined")
        return std::nullopt;
      ++k;
      bool parenthesized = k < tokens.size() && tokens[k].second == "(";
      k += parenthesized;
      if (k >= tokens.size() || tokens[k].first != CToken::Kind::Word)
        return std::nullopt;
      std::string name = tokens[k++].second;
      if (parenthesized && (k >= tokens.size() || tokens[k++].second != ")"))
        return std::nullopt;
      if (k != tokens.size())
        return std::nullopt;
      auto known = decided.find(name);
      return known == decided.end() ? std::nullopt : std::optional<bool>(known->second != negated);
    }
    if (tokens.size() != 1 || tokens[0].first != CToken::Kind::Word)
      return std::nullopt;
    auto known = decided.find(tokens[0].second);
    return known == decided.end() ? std::nullopt : std::optional<bool>(known->second != negated);
  }

  // The #defines of the library's texts. With decided, not those of a branch its build leaves out, as far as the #if
  // lines decide by those names alone (cConditionByNames): OpenSSL's types.h, whose `#ifdef NO_ASN1_TYPEDEFS` branch
  // defines its ASN.1 types as macros (`#define ASN1_BIT_STRING ASN1_STRING`), where its build has their typedefs. A
  // branch after one not decided is read.
  CMacroTable cMacroTableOf(const std::vector<std::string*>& texts, const std::map<std::string, bool>* decided = nullptr)
  {
    CMacroTable table;
    struct Branches
    {
      bool taken = false;   // (a branch of the #if decided true)
      bool unknown = false; // (one not decided)
      bool left = false;    // (this branch is decided false, or one around it)
    };
    for (const std::string* text : texts)
    {
      std::vector<Branches> open;
      bool lineStart = true;
      CToken token;
      for (size_t i = 0; cNextToken(*text, i, lineStart, token);)
      {
        if (token.kind != CToken::Kind::Directive)
          continue;
        size_t end = token.begin, after = 0;
        std::string line = cMacroLogicalLine(*text, token.begin, end);
        std::string word = cDirectiveWord(line, after);
        if (decided)
        {
          bool outerLeft = open.size() > 1 && open[open.size() - 2].left;
          if (word == "if" || word == "ifdef" || word == "ifndef")
          {
            bool around = !open.empty() && open.back().left;
            std::optional<bool> c = cConditionByNames(word, line.substr(after), *decided);
            open.push_back({c == true, !c, around || c == false});
            continue;
          }
          if ((word == "elif" || word == "else") && !open.empty())
          {
            Branches& b = open.back();
            std::optional<bool> c = word == "else" ? std::optional<bool>(true) : cConditionByNames(word, line.substr(after), *decided);
            bool decidedFalse = b.taken || (!b.unknown && c == false);
            b.unknown = b.unknown || (!b.taken && !c);
            b.taken = b.taken || (!b.unknown && c == true);
            b.left = outerLeft || decidedFalse;
            continue;
          }
          if (word == "endif" && !open.empty())
          {
            open.pop_back();
            continue;
          }
          if (!open.empty() && open.back().left)
            continue;
        }
        if (word != "define")
          continue;
        size_t k = line.find_first_not_of(' ', after);
        std::string name = k == std::string::npos ? std::string() : cMacroIdentifierAt(line, k);
        if (name.empty())
          continue;
        CMacroDefinition d;
        bool function = !cMacroDefined(line, d).empty();
        std::string body = function ? d.body : cMacroCollapsed(line.substr(k + name.size()));
        if (!body.empty() && body[0] == ' ')
          body.erase(0, 1);
        for (std::vector<std::string>* of : {&table.bodies[name], function ? nullptr : &table.objectLike[name]})
          if (of && std::find(of->begin(), of->end(), body) == of->end())
            of->push_back(body);
        if (!function)
          continue;
        std::vector<CMacroDefinition>& definitions = table.functionLike[name];
        auto same = [&](const CMacroDefinition& e) { return e.params == d.params && e.body == d.body; };
        if (std::none_of(definitions.begin(), definitions.end(), same))
          definitions.push_back(std::move(d));
      }
    }
    return table;
  }

  // What C does with a use of the library's function-like macro that the text written out for it, its body with the
  // arguments put in as written (cMacroExpansion), would make another thing of once the conversion reads it.
  class CMacroUseChecks
  {
  public:
    explicit CMacroUseChecks(const CMacroTable& table) : table(table) {}

    // Whether C leaves the macro's name as it is somewhere in the expansion of a use of d, name's definition, with these
    // arguments: the body (but its parameters) or an argument names it, or a macro whose bodies do, through them. The
    // text written out would have the conversion expand it there.
    bool namesItself(const std::string& name, const CMacroDefinition& d, const std::vector<std::string>& args)
    {
      std::vector<std::string> names;
      for (std::string& n : cNamesIn(d.body))
        if (n != "__VA_ARGS__" && std::find(d.params.begin(), d.params.end(), n) == d.params.end())
          names.push_back(std::move(n));
      for (const std::string& a : args)
        for (std::string& n : cNamesIn(a))
          names.push_back(std::move(n));
      return reaches(std::move(names), name);
    }
    // Whether C expands an argument of a use of d before it puts it in, where a macro it goes to stringizes or pastes
    // it: C writes `SHOW(V)` of `#define SHOW(x) puts(STR(x));` as `puts("12")` where V is 12 (C11 6.10.3.1), which
    // `puts(STR(V));` would make `puts("V")`. An argument that names an object-like macro of the library's, or a
    // function-like one with a `(` after it, at a place in the body that no # or ## takes, inside a call that may
    // stringize or paste it (calleeQuotes).
    bool expandedThenQuoted(const CMacroDefinition& d, const std::vector<std::string>& args)
    {
      for (size_t p = 0; p < d.params.size() && p < args.size(); ++p)
        if (preExpanded(args[p]))
          for (const CParameterPlace& place : cParameterPlaces(d.body, d.params[p] == "..." ? "__VA_ARGS__" : d.params[p]))
            for (const CCallAround& c : place.quoted ? std::vector<CCallAround>() : place.calls)
              if (calleeQuotes(d, c, 0))
                return true;
      return false;
    }

    // Whether the library's function-like macro name may stringize or paste the argument at position k of a use as
    // written (C puts that argument in without expanding it first).
    bool quotesArgument(const std::string& name, size_t k) { return quotes(name, k); }

  private:
    // Whether C leaves name as it is in an expansion with these names: whether it is one, or a name in the bodies of the
    // macros they name, through them.
    bool reaches(std::vector<std::string> pending, const std::string& name)
    {
      std::set<std::string> seen;
      while (!pending.empty())
      {
        std::string n = std::move(pending.back());
        pending.pop_back();
        if (n == name)
          return true;
        auto b = table.bodies.find(n);
        if (b == table.bodies.end() || !seen.insert(n).second)
          continue;
        auto names = namesOfMacro.find(n);
        if (names == namesOfMacro.end())
        {
          std::vector<std::string> all;
          for (const std::string& body : b->second)
            for (std::string& m : cNamesIn(body))
              all.push_back(std::move(m));
          names = namesOfMacro.emplace(n, std::move(all)).first;
        }
        pending.insert(pending.end(), names->second.begin(), names->second.end());
      }
      return false;
    }
    // Whether a call around a place of d's parameter may stringize or paste the argument there as written: a call of a
    // parameter (what the argument names), of the library's function-like macro that may (quotes), or of its
    // object-like one that names either (one whose body is no name may be anything).
    bool calleeQuotes(const CMacroDefinition& d, const CCallAround& c, int depth)
    {
      if (std::find(d.params.begin(), d.params.end(), c.name) != d.params.end())
        return true;
      if (table.functionLike.count(c.name) && quotes(c.name, c.argument))
        return true;
      auto o = table.objectLike.find(c.name);
      if (o != table.objectLike.end())
        for (const std::string& body : o->second)
          if (depth > 16 || body.empty() || cMacroIdentifierAt(body, 0) != body || calleeQuotes(d, {body, c.argument}, depth + 1))
            return true;
      return false;
    }
    // Whether the library's function-like macro may stringize or paste the argument at position k of a use as written:
    // # or ## takes its parameter there, or a call around a place of it may (calleeQuotes).
    bool quotes(const std::string& name, size_t k)
    {
      auto key = std::make_pair(name, k);
      if (auto known = quoting.find(key); known != quoting.end())
        return known->second;
      auto definitions = table.functionLike.find(name);
      if (definitions == table.functionLike.end())
        return false;
      quoting[key] = true; // (a macro that reaches itself again: taken to)
      bool out = false;
      for (const CMacroDefinition& d : definitions->second)
      {
        bool variadic = !d.params.empty() && d.params.back() == "...";
        std::string param = variadic && k + 1 >= d.params.size() ? "__VA_ARGS__" : k < d.params.size() ? d.params[k] : "";
        if (!std::all_of(param.begin(), param.end(), [](char c) { return isIdentChar(c); }))
          out = true; // (GNU's `args...`: not read here)
        else if (!param.empty())
          for (const CParameterPlace& place : cParameterPlaces(d.body, param))
            out = out || place.quoted || std::any_of(place.calls.begin(), place.calls.end(),
                                                      [&](const CCallAround& c) { return calleeQuotes(d, c, 0); });
      }
      quoting[key] = out;
      return out;
    }
    // Whether C's expansion of an argument before it is put in changes it, as far as the library's macros go: it names
    // an object-like one, or a function-like one with a `(` after it.
    bool preExpanded(const std::string& arg) const
    {
      std::vector<std::pair<CToken::Kind, std::string>> tokens = cTokensOf(arg);
      for (size_t k = 0; k < tokens.size(); ++k)
        if (tokens[k].first == CToken::Kind::Word &&
            (table.objectLike.count(tokens[k].second) ||
             (table.functionLike.count(tokens[k].second) && k + 1 < tokens.size() && tokens[k + 1].second == "(")))
          return true;
      return false;
    }

    const CMacroTable& table;
    std::map<std::string, std::vector<std::string>> namesOfMacro; // (the names in each macro's bodies, as they are asked for)
    std::map<std::pair<std::string, size_t>, bool> quoting;
  };

}

namespace
{
  // Whether the `{` at offset brace of a C text opens an `extern "C"` block, whose declarations are at file scope.
  bool cOpensExternC(const std::string& text, size_t brace)
  {
    size_t end = brace == 0 ? std::string::npos : text.find_last_not_of(" \t\r\n", brace - 1);
    if (end == std::string::npos || end < 2 || text.compare(end - 2, 3, "\"C\"") != 0)
      return false;
    size_t word = end < 3 ? std::string::npos : text.find_last_not_of(" \t\r\n", end - 3);
    return word != std::string::npos && word >= 5 && text.compare(word - 5, 6, "extern") == 0;
  }
  // Calls fn(offset of a line's first token, whether it starts a directive, whether it is at file scope) for each line
  // of a C text outside comments and literals, and skips a directive's lines. File scope is outside every brace but an
  // `extern "C"` block's (the braces of #if branches counted as they are written: an unbalanced pair makes the rest of
  // the file look inside one, and its uses stay as they were).
  template <typename Fn>
  void cEachLine(const std::string& text, Fn fn)
  {
    bool lineStart = true;
    std::vector<bool> braces; // the open braces, each whether it opens an extern "C" block
    size_t depth = 0;         // those that do not
    for (size_t i = 0; i < text.size();)
    {
      char c = text[i];
      if (c == '\n')
      {
        lineStart = true;
        ++i;
        continue;
      }
      if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v')
      {
        ++i;
        continue;
      }
      if (c == '/' && i + 1 < text.size() && text[i + 1] == '*')
      {
        size_t close = text.find("*/", i + 2);
        i = close == std::string::npos ? text.size() : close + 2;
        continue;
      }
      if (c == '/' && i + 1 < text.size() && text[i + 1] == '/')
      {
        while (i < text.size() && text[i] != '\n')
          ++i;
        continue;
      }
      if (lineStart && c == '#')
      {
        size_t end = i;
        fn(i, true, depth == 0);
        cMacroLogicalLine(text, i, end);
        i = end;
        continue;
      }
      if (size_t quoted = quotedEnd(text, i); quoted != std::string::npos)
      {
        i = quoted;
        lineStart = false;
        continue;
      }
      if (lineStart)
      {
        lineStart = false;
        size_t next = fn(i, false, depth == 0);
        if (next > i)
        {
          i = next;
          continue;
        }
      }
      if (c == '{')
      {
        braces.push_back(cOpensExternC(text, i));
        depth += braces.back() ? 0 : 1;
      }
      else if (c == '}' && !braces.empty())
      {
        depth -= braces.back() ? 0 : 1;
        braces.pop_back();
      }
      ++i;
    }
  }
}

// C: a function-like macro's use in text, [begin, end), written out as its expansion, on one line, and the use's line
// breaks after it, so that the lines after it keep theirs. The expansion's __LINE__ is written as the number of the
// line of the use's closing parenthesis, end - 1 (FileConverter's sourceLine), which clang's C gives __LINE__ in a
// function-like macro's body (FileConverter's withFileAndLine); left to the conversion, it read as the line it stands
// on, the use's first. OpenSSL's tests' checks, written out at their uses (written-out-macros.txt: `#define
// TEST_true(a) test_true(__FILE__, __LINE__, #a, (a) != 0)`), printed the line of a check's name where the check is
// written on several lines (pemtest.c's `TEST_true(PEM_read_bio_ex(b, &name, &header, &data, &len,` then
// `PEM_FLAG_ONLY_B64))`).
static std::string cUseWrittenOut(const std::string& text, size_t begin, size_t end, std::string expansion)
{
  size_t lines = std::count(text.begin() + begin, text.begin() + end, '\n');
  std::string line; // (read at the first __LINE__)
  bool lineStart = false;
  CToken token;
  for (size_t i = 0; lines > 0 && cNextToken(expansion, i, lineStart, token);)
    if (token.kind == CToken::Kind::Word && expansion.compare(token.begin, token.end - token.begin, "__LINE__") == 0)
    {
      if (line.empty())
        line = std::to_string(FileConverter::sourceLine(text, end - 1));
      expansion.replace(token.begin, token.end - token.begin, line);
      i = token.begin + line.size();
    }
  return expansion + std::string(lines, '\n');
}

// C: the macros a library's recipe names (overrides/written-out-macros.txt: a name a line, # starts a comment), written
// out at each use in its code before anything reads its texts, as C expands them there. OpenSSL's `#define
// STACK_OF(type) struct stack_st_##type` is a type where a declaration's stands (`STACK_OF(X509) *chain;`), which the
// parse read as a call ("the declaration declares nothing"), and its ASN.1 templates' `ASN1_SEQUENCE(X509_ALGOR) = {
// ... } ASN1_SEQUENCE_END(X509_ALGOR)` declare a template's array and the function that returns its item, braces
// opened in one use and closed in another. A use's definition is its C file's own where that file defines the macro
// before it (OpenSSL's cipher_aes_wrp.c and cipher_aes_xts.c have their own IMPLEMENT_cipher), else the headers', and
// the macros the checks below read are the headers' and its file's own (another C file's do not reach it: rsa_sign.c's
// `#define ASN1_SEQUENCE 0x30` is nothing to asn1t.h's `DECLARE_ASN1_ITEM(ASN1_SEQUENCE)`), in the branches the build
// takes as far as defines.txt and undefined.txt decide them (cMacroTableOf). A use's expansion is C's: the arguments
// put in as written (cMacroExpansion), then the uses of listed macros in it written out the same way, but those of the
// macros being written out, which C leaves as they are there. A use in a directive stays: a #define's body is
// expanded where its macro is used, as the conversion expands it. The expansion is one line, and the use's line breaks
// follow it. An object-like macro listed is written out so too, each use its name (its body, one line, the uses of
// listed macros in it written out): digestcommon.h's IMPLEMENT_digest_functions ends with the empty
// PROV_DISPATCH_FUNC_DIGEST_GET_CTX_PARAMS_APPEND and PROV_DISPATCH_FUNC_DIGEST_CONSTRUCT_END, the `{ 0, NULL } };` that
// closes the table its use opens, two names in an initializer to the parse ("expected '}' to close initializer") where
// they stayed. An error: a name no #define of the inputs defines, or the headers or a C file in several ways (which
// one C reads at a use is not known here), or the headers both as a function-like macro and as an object-like one, a
// use where no definition is known, a use whose `(` does not close, one where C leaves the name as it is in the
// expansion (CMacroUseChecks::namesItself), one where C expands an argument before a macro in the body stringizes or
// pastes it (expandedThenQuoted), one in an argument that a macro around it may stringize or paste (C puts in the use
// as written there), one of a name its file defines as an object-like macro too, and an expansion that ends with a
// listed function-like macro's name, whose arguments C would take from the text after the use. Returns the errors,
// empty if none; written counts the uses written out.
std::string writeOutCListedMacros(const std::filesystem::path& overridesDir, const std::vector<std::filesystem::path>& paths,
                                  const std::vector<std::string*>& texts, int& written)
{
  written = 0;
  std::string list;
  std::filesystem::path listPath = overridesDir / "written-out-macros.txt";
  std::error_code ec;
  if (overridesDir.empty() || !std::filesystem::exists(listPath, ec) || !readFile(listPath, list))
    return std::string();
  std::string errors;
  std::map<std::string, int> listed; // name -> its line in the list
  int lineNumber = 0;
  for (size_t at = 0; at < list.size();)
  {
    size_t end = list.find('\n', at);
    if (end == std::string::npos)
      end = list.size();
    std::string line = list.substr(at, end - at);
    at = end + 1;
    ++lineNumber;
    size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
    if (a == std::string::npos || line[a] == '#')
      continue;
    std::string name = line.substr(a, b - a + 1);
    if (cMacroIdentifierAt(name, 0) != name)
      errors += listPath.generic_string() + ":" + std::to_string(lineNumber) + ": `" + name + "` is not a macro's name\n";
    else
      listed.emplace(name, lineNumber);
  }
  // (the macros of the branches the build takes, as far as defines.txt and undefined.txt decide them)
  std::map<std::string, bool> decided;
  for (const char* file : {"undefined.txt", "defines.txt"})
    if (std::string names; readFile(overridesDir / file, names))
      for (size_t at = 0; at < names.size();)
      {
        size_t end = std::min(names.find('\n', at), names.size());
        std::string line = names.substr(at, end - at);
        at = end + 1;
        size_t a = line.find_first_not_of(" \t\r");
        if (a == std::string::npos || line[a] == '#')
          continue;
        std::string name = cMacroIdentifierAt(line, a);
        if (!name.empty())
          decided[name] = std::string(file) == "defines.txt";
      }
  auto isC = [&](size_t k) { return paths[k].extension() == ".c"; };
  std::vector<std::string*> headerTexts;
  for (size_t k = 0; k < texts.size(); ++k)
    if (!isC(k))
      headerTexts.push_back(texts[k]);
  CMacroTable headerTable = cMacroTableOf(headerTexts, &decided);
  // Each C file's own macros, and where it first defines each listed one as a function-like macro or an object-like one.
  std::vector<CMacroTable> own(texts.size());
  std::vector<std::map<std::string, size_t>> ownFunctionAt(texts.size()), ownObjectAt(texts.size());
  std::set<std::string> definedSomewhere;
  for (const auto& [name, definitions] : headerTable.functionLike)
    if (listed.count(name))
      definedSomewhere.insert(name);
  for (const auto& [name, bodies] : headerTable.objectLike)
    if (listed.count(name))
      definedSomewhere.insert(name);
  for (size_t k = 0; k < texts.size(); ++k)
  {
    if (isC(k))
    {
      own[k] = cMacroTableOf({texts[k]}, &decided);
      auto ways = [&](const std::string& name, size_t count)
      {
        if (!listed.count(name))
          return;
        definedSomewhere.insert(name);
        if (count != 1)
          errors += paths[k].generic_string() + ": error: it defines " + name + " " + std::to_string(count) +
                    " ways, so which one C reads at a use is not known here (written-out-macros.txt)\n";
      };
      for (const auto& [name, definitions] : own[k].functionLike)
        ways(name, definitions.size());
      for (const auto& [name, bodies] : own[k].objectLike)
        ways(name, bodies.size());
    }
    bool lineStart = true;
    CToken token;
    for (size_t i = 0; cNextToken(*texts[k], i, lineStart, token);)
    {
      if (token.kind != CToken::Kind::Directive)
        continue;
      size_t end = token.begin, after = 0;
      std::string line = cMacroLogicalLine(*texts[k], token.begin, end);
      if (cDirectiveWord(line, after) != "define")
        continue;
      size_t n = line.find_first_not_of(' ', after);
      std::string name = n == std::string::npos ? std::string() : cMacroIdentifierAt(line, n);
      if (!listed.count(name))
        continue;
      CMacroDefinition d;
      (cMacroDefined(line, d).empty() ? ownObjectAt : ownFunctionAt)[k].emplace(name, token.begin);
    }
  }
  for (const auto& [name, line] : listed)
  {
    auto h = headerTable.functionLike.find(name);
    auto o = headerTable.objectLike.find(name);
    size_t ways = (h != headerTable.functionLike.end() ? h->second.size() : 0) + (o != headerTable.objectLike.end() ? o->second.size() : 0);
    if (!definedSomewhere.count(name))
      errors += listPath.generic_string() + ":" + std::to_string(line) + ": " + name + " is defined by no #define of the inputs\n";
    else if (ways > 1)
      errors += listPath.generic_string() + ":" + std::to_string(line) + ": the headers define " + name + " " +
                std::to_string(ways) + " ways, so which one C reads at a use is not known here\n";
  }
  if (!errors.empty() || listed.empty())
    return errors;
  CMacroUseChecks headerChecks(headerTable);
  std::unique_ptr<CMacroTable> fileTable;
  std::unique_ptr<CMacroUseChecks> fileChecks;
  const CMacroTable* useTable = &headerTable;
  CMacroUseChecks* checksHere = &headerChecks;
  size_t file = 0;    // (the file whose uses are being read)
  size_t useAt = 0;   // (and where its use being written out is)
  // The definition C reads at a use in the file: its own, after its #define, else the headers'.
  auto definitionOf = [&](const std::string& name) -> const CMacroDefinition*
  {
    if (auto at = ownFunctionAt[file].find(name); at != ownFunctionAt[file].end() && at->second < useAt && isC(file))
      return &own[file].functionLike.at(name)[0];
    auto h = headerTable.functionLike.find(name);
    return h == headerTable.functionLike.end() ? nullptr : &h->second[0];
  };
  // And the body of an object-like one there, null where the name is a function-like macro's there or no macro's.
  auto objectBodyOf = [&](const std::string& name) -> const std::string*
  {
    auto object = ownObjectAt[file].find(name);
    auto function = ownFunctionAt[file].find(name);
    bool ownObject = isC(file) && object != ownObjectAt[file].end() && object->second < useAt;
    bool ownFunction = isC(file) && function != ownFunctionAt[file].end() && function->second < useAt;
    if (ownObject && (!ownFunction || function->second < object->second))
      return &own[file].objectLike.at(name)[0];
    if (ownFunction)
      return nullptr;
    auto o = headerTable.objectLike.find(name);
    return o == headerTable.objectLike.end() ? nullptr : &o->second[0];
  };
  struct Use
  {
    size_t begin = 0, end = 0;
    std::string expansion;
  };
  std::function<bool(const std::string&, bool, std::set<std::string>&, std::vector<Use>&, size_t&, std::string&)> usesIn;
  // (a use's expansion, with the uses of listed macros in it written out but those of painted, which C leaves)
  auto expandUse = [&](const std::string& name, const CMacroDefinition& d, const std::vector<std::string>& args,
                       std::set<std::string>& painted, std::string& out, std::string& why)
  {
    if (checksHere->namesItself(name, d, args))
    {
      why = "C leaves " + name + " as it is in the expansion of this use of it";
      return false;
    }
    if (checksHere->expandedThenQuoted(d, args))
    {
      why = "C expands an argument of this use of " + name + " before a macro in its expansion stringizes or pastes it";
      return false;
    }
    out = cMacroExpansion(d, args);
    std::vector<Use> inner;
    painted.insert(name);
    size_t innerAt = 0;
    bool ok = usesIn(out, false, painted, inner, innerAt, why);
    painted.erase(name);
    if (!ok)
      return false;
    for (auto it = inner.rbegin(); it != inner.rend(); ++it)
      out.replace(it->begin, it->end - it->begin, it->expansion);
    return true;
  };
  // The uses in text of the listed macros but those of painted, each with its expansion; text is a file's (where a `#`
  // that starts a line starts a directive) or an expansion's. False at an error: its offset in errorAt, said in why.
  usesIn = [&](const std::string& text, bool whole, std::set<std::string>& painted, std::vector<Use>& uses, size_t& errorAt,
               std::string& why) -> bool
  {
    struct Open
    {
      std::string macro; // the library's function-like macro whose use the parenthesis opens, if any
      size_t argument = 0;
    };
    std::vector<Open> opens;
    std::string previousWord;
    bool lineStart = whole;
    CToken t;
    for (size_t i = 0; cNextToken(text, i, lineStart, t);)
    {
      std::string word = t.kind == CToken::Kind::Word ? text.substr(t.begin, t.end - t.begin) : std::string();
      if (t.kind == CToken::Kind::Punctuator)
      {
        char c = text[t.begin];
        if (c == '(')
          opens.push_back({useTable->functionLike.count(previousWord) ? previousWord : std::string()});
        else if (c == ')' && !opens.empty())
          opens.pop_back();
        else if (c == ',' && !opens.empty())
          ++opens.back().argument;
      }
      previousWord = word;
      if (word.empty() || !listed.count(word) || painted.count(word))
        continue;
      if (whole)
        useAt = t.begin;
      // (an object-like macro's use is its name: its body, with the uses of listed macros in it written out)
      if (const std::string* body = objectBodyOf(word))
      {
        errorAt = t.begin;
        for (const Open& o : opens)
          if (!o.macro.empty() && checksHere->quotesArgument(o.macro, o.argument))
          {
            why = "a use of " + word + " in an argument that " + o.macro + " may stringize or paste, which C puts in as written";
            return false;
          }
        std::string expansion = cMacroCollapsed(cMacroWithoutComments(*body));
        std::vector<Use> inner;
        painted.insert(word);
        size_t innerAt = 0;
        bool ok = usesIn(expansion, false, painted, inner, innerAt, why);
        painted.erase(word);
        if (!ok)
          return false;
        for (auto it = inner.rbegin(); it != inner.rend(); ++it)
          expansion.replace(it->begin, it->end - it->begin, it->expansion);
        uses.push_back({t.begin, t.end, std::move(expansion)});
        previousWord.clear();
        continue;
      }
      size_t next = i;
      bool nextLineStart = lineStart;
      CToken open;
      if (!cNextToken(text, next, nextLineStart, open) || open.kind != CToken::Kind::Punctuator || text[open.begin] != '(')
      {
        // (a function-like macro's name without a `(` after it is no use of it, but at an expansion's end, where C takes
        // the text after the use)
        if (!whole && next >= text.size())
        {
          errorAt = t.begin;
          why = "an expansion ends with " + word + ", whose arguments C would take from the text after the use";
          return false;
        }
        continue;
      }
      errorAt = t.begin;
      if (auto object = ownObjectAt[file].find(word); object != ownObjectAt[file].end())
      {
        why = "a use of " + word + ", which this file defines as an object-like macro too";
        return false;
      }
      const CMacroDefinition* d = definitionOf(word);
      if (!d)
      {
        why = "a use of " + word + ", which no header defines, nor this file before it";
        return false;
      }
      for (const Open& o : opens)
        if (!o.macro.empty() && checksHere->quotesArgument(o.macro, o.argument))
        {
          why = "a use of " + word + " in an argument that " + o.macro + " may stringize or paste, which C puts in as written";
          return false;
        }
      std::vector<std::string> args;
      size_t close = cMacroArguments(text, open.begin, *d, args);
      if (close == std::string::npos)
      {
        why = "the arguments of this use of " + word + " do not close";
        return false;
      }
      std::string expansion;
      if (!expandUse(word, *d, args, painted, expansion, why))
        return false;
      uses.push_back({t.begin, close + 1, std::move(expansion)});
      i = close + 1;
      previousWord.clear();
    }
    return true;
  };
  for (size_t k = 0; k < texts.size(); ++k)
  {
    std::string& text = *texts[k];
    std::vector<Use> uses;
    std::set<std::string> painted;
    size_t errorAt = 0;
    std::string why;
    file = k;
    useTable = &headerTable;
    checksHere = &headerChecks;
    if (isC(k) && !own[k].bodies.empty())
    {
      fileTable = std::make_unique<CMacroTable>(headerTable);
      for (const auto& [name, bodies] : own[k].bodies)
        for (const std::string& b : bodies)
          if (auto& of = fileTable->bodies[name]; std::find(of.begin(), of.end(), b) == of.end())
            of.push_back(b);
      for (const auto& [name, bodies] : own[k].objectLike)
        for (const std::string& b : bodies)
          if (auto& of = fileTable->objectLike[name]; std::find(of.begin(), of.end(), b) == of.end())
            of.push_back(b);
      for (const auto& [name, definitions] : own[k].functionLike)
        for (const CMacroDefinition& d : definitions)
          if (auto& of = fileTable->functionLike[name];
              std::none_of(of.begin(), of.end(), [&](const CMacroDefinition& e) { return e.params == d.params && e.body == d.body; }))
            of.push_back(d);
      fileChecks = std::make_unique<CMacroUseChecks>(*fileTable);
      useTable = fileTable.get();
      checksHere = fileChecks.get();
    }
    if (!usesIn(text, true, painted, uses, errorAt, why))
    {
      long long line = 1 + std::count(text.begin(), text.begin() + std::min(errorAt, text.size()), '\n');
      errors += paths[k].generic_string() + ":" + std::to_string(line) + ": error: " + why + " (written-out-macros.txt)\n";
      continue;
    }
    for (auto it = uses.rbegin(); it != uses.rend(); ++it)
    {
      text.replace(it->begin, it->end - it->begin, cUseWrittenOut(text, it->begin, it->end, it->expansion));
    }
    written += int(uses.size());
  }
  return errors;
}

// C: a library's function-like macros whose expansion defines one function or several (SDL_egl_c.h's
// `#define SDL_EGL_CreateContext_impl(BACKEND) SDL_GLContext BACKEND##_GLES_CreateContext(SDL_VideoDevice *_this,
// SDL_Window *window) { return SDL_EGL_CreateContext(_this, window->internal->egl_surface); }`), written out where the
// library uses them, as C expands them there, before anything reads its texts, so that the conversion converts the
// functions as the code they are: a driver's struct read through the core's pointer is cast to the driver's, as in the
// driver's own functions (`((kmsdrm_SDL_WindowData *)window->internal)->egl_surface`), and a void* given to an object
// pointer is cast. Until 2026-12-01 the conversion wrote such a use as the expansion's text, unconverted
// ("SDL_WindowData is only declared (no definition in the program): it has no member 'egl_surface'"). A use is a line
// at file scope (outside every brace but an `extern "C"` block's) that is the macro's name, its arguments and an
// optional `;`. A macro that the library defines otherwise somewhere too, whose definition at a use this does not
// know, stays as it was, and so does one whose body is a statement (`do { ... } while (0)`), and a use where C leaves
// the macro's name as it is in the expansion or expands an argument before it puts it in, where a macro it goes to
// stringizes or pastes it (CMacroUseChecks: `DEFINE_NAMED(f, LIMIT)` of `#define DEFINE_NAMED(name, x) const char
// *name(void) { return STR(x); }` returns "12" where LIMIT is 12, which `return STR(LIMIT);` would make "LIMIT"). The
// expansion is one line, as the macro's body is, and the use's line breaks follow it. Returns how many uses it wrote
// out.
int writeOutCFunctionMacros(const std::vector<std::string*>& texts)
{
  // The library's function-like macros by name, each distinct definition of a name once.
  std::map<std::string, std::vector<CMacroDefinition>> definitions;
  for (const std::string* text : texts)
    cEachLine(*text, [&](size_t at, bool directive, bool) -> size_t
    {
      if (!directive)
        return at;
      size_t end = at;
      CMacroDefinition d;
      std::string name = cMacroDefined(cMacroLogicalLine(*text, at, end), d);
      if (name.empty())
        return at;
      std::vector<CMacroDefinition>& of = definitions[name];
      auto same = [&](const CMacroDefinition& e) { return e.params == d.params && e.body == d.body; };
      if (std::none_of(of.begin(), of.end(), same))
        of.push_back(std::move(d));
      return at;
    });
  // Those whose body defines functions: words before a name, its parameters and its braces, first (`static int
  // NAME##_count(Window *window) { ... }`), and a `}` last; not a statement's (`if (x) { ... }`).
  static const std::set<std::string> statementWords = {"if", "else", "for", "while", "do", "switch", "return", "case", "default",
                                                       "goto", "break", "continue", "sizeof"};
  auto definesFunctions = [&](const CMacroDefinition& d)
  {
    std::string b = cMacroCollapsed(cMacroWithoutComments(d.body));
    if (b.empty() || b.back() != '}' || statementWords.count(cMacroIdentifierAt(b, 0)) || cMacroIdentifierAt(b, 0).empty())
      return false;
    if (b.find("__VA_OPT__") != std::string::npos)
      return false; // (C23's, not read here)
    for (const std::string& p : d.params)
      if (p != "..." && !std::all_of(p.begin(), p.end(), [](char c) { return isIdentChar(c); }))
        return false; // (GNU's named variadic parameter, `args...`: not read here)
    size_t brace = b.find('{');
    size_t before = brace == std::string::npos || brace == 0 ? std::string::npos : b.find_last_not_of(' ', brace - 1);
    if (before == std::string::npos || b[before] != ')' || b.find_first_of(";=", 0) < brace)
      return false;
    int depth = 0;
    size_t open = before;
    for (; open != std::string::npos; --open)
    {
      depth += b[open] == ')' ? 1 : b[open] == '(' ? -1 : 0;
      if (depth == 0 || open == 0)
        break;
    }
    if (depth != 0 || open == 0)
      return false;
    size_t nameEnd = b.find_last_not_of(' ', open - 1);
    return nameEnd != std::string::npos && isIdentChar(b[nameEnd]);
  };
  std::map<std::string, const CMacroDefinition*> functionMacros;
  for (const auto& [name, of] : definitions)
    if (of.size() == 1 && definesFunctions(of[0]))
      functionMacros[name] = &of[0];
  if (functionMacros.empty())
    return 0;
  CMacroTable table = cMacroTableOf(texts);
  CMacroUseChecks checks(table);
  int written = 0;
  for (std::string* text : texts)
  {
    std::vector<std::pair<std::pair<size_t, size_t>, std::string>> uses; // [begin, end) of each, its replacement
    cEachLine(*text, [&](size_t at, bool directive, bool fileScope) -> size_t
    {
      if (directive || !fileScope)
        return at;
      std::string name = cMacroIdentifierAt(*text, at);
      auto macro = functionMacros.find(name);
      if (macro == functionMacros.end())
        return at;
      size_t open = text->find_first_not_of(" \t\r\n", at + name.size());
      if (open == std::string::npos || (*text)[open] != '(')
        return at;
      std::vector<std::string> args;
      size_t i = cMacroArguments(*text, open, *macro->second, args);
      if (i == std::string::npos || checks.namesItself(name, *macro->second, args) ||
          checks.expandedThenQuoted(*macro->second, args))
        return at;
      // (alone on its line: an optional `;`, then a comment or the line's end)
      size_t after = text->find_first_not_of(" \t\r", i + 1);
      if (after != std::string::npos && (*text)[after] == ';')
        after = text->find_first_not_of(" \t\r", after + 1);
      bool ends = after == std::string::npos || (*text)[after] == '\n';
      if (!ends && text->compare(after, 2, "//") != 0 && text->compare(after, 2, "/*") != 0)
        return at;
      uses.push_back({{at, i + 1}, cUseWrittenOut(*text, at, i + 1, cMacroExpansion(*macro->second, args))});
      return i + 1;
    });
    for (auto it = uses.rbegin(); it != uses.rend(); ++it)
      text->replace(it->first.first, it->first.second - it->first.first, it->second);
    written += int(uses.size());
  }
  return written;
}

// C: the declarations that a library's function-like macros make at file scope, where its texts as the configuration
// preprocesses them (Preprocessed::configured) use them: SDL_x11dyn.h's `#define SDL_X11_SYM(rc, fn, params) typedef
// rc(*SDL_DYNX11FN_##fn) params; extern SDL_DYNX11FN_##fn X11_##fn;`, then SDL_x11sym.h's uses, in place there
// (`SDL_X11_SYM(Bool,XrmGetResource,(XrmDatabase db, char* str_name, ...))`). The parse reads such a use as a macro's,
// whose expansion the conversion writes out, so its declarations are in none of the files the conversion reads: a call
// of X11_XrmGetResource had no declaration to convert its arguments by. For each text, the expansion of each use alone
// on its lines (an optional `;` after it) at file scope (outside every brace but an `extern "C"` block's) whose first
// word is `typedef` or `extern`, of the definition that the text's own #define gives there: a configured text keeps the
// branches the configuration takes only, and the definition is known where no #undef or other #define of the name, no
// #include (whose file may define it again, a system header too) and no pragma that pops a macro comes between them.
// Its system headers' macros of type words (wordsOf, a map per text: X11's Bool) are their words and the library's
// macros that are nothing (emptyMacros: SDL's SDLCALL) nothing, as C expands them; not one that names any other macro
// of the library's, which C would expand again (a use of another function-like one, an object-like one), nor C23's
// __VA_OPT__ or GNU's named variadic parameter (`args...`), which this does not read.
std::vector<std::vector<std::string>> cFileScopeMacroDeclarations(const std::vector<const std::string*>& texts,
                                                                  const std::vector<std::map<std::string, std::string>>& wordsOf,
                                                                  const std::set<std::string>& emptyMacros)
{
  // (the names the library's texts #define)
  std::set<std::string> macros;
  for (const std::string* text : texts)
    cEachLine(*text, [&](size_t at, bool directive, bool) -> size_t
    {
      if (!directive)
        return at;
      size_t end = at, after = 0;
      std::string line = cMacroLogicalLine(*text, at, end);
      size_t k = cDirectiveWord(line, after) == "define" ? line.find_first_not_of(' ', after) : std::string::npos;
      if (k != std::string::npos && !cMacroIdentifierAt(line, k).empty())
        macros.insert(cMacroIdentifierAt(line, k));
      return at;
    });
  std::vector<std::vector<std::string>> out(texts.size());
  for (size_t t = 0; t < texts.size(); ++t)
  {
    const std::string& text = *texts[t];
    std::map<std::string, CMacroDefinition> inEffect; // (the function-like macros the text's #defines give where the scan is)
    cEachLine(text, [&](size_t at, bool directive, bool fileScope) -> size_t
    {
      if (directive)
      {
        size_t end = at, after = 0;
        std::string line = cMacroLogicalLine(text, at, end);
        std::string word = cDirectiveWord(line, after);
        if (word == "define" || word == "undef")
        {
          size_t k = line.find_first_not_of(' ', after);
          inEffect.erase(k == std::string::npos ? std::string() : cMacroIdentifierAt(line, k));
          CMacroDefinition d;
          if (std::string name = word == "define" ? cMacroDefined(line, d) : std::string(); !name.empty())
            inEffect[name] = std::move(d);
        }
        else if (word == "include" || word == "include_next" || word == "import" ||
                 (word == "pragma" && line.find("pop_macro") != std::string::npos))
          inEffect.clear();
        return at;
      }
      std::string name = cMacroIdentifierAt(text, at);
      if (name == "_Pragma")
        inEffect.clear(); // (it may pop a macro)
      auto macro = fileScope ? inEffect.find(name) : inEffect.end();
      size_t open = macro == inEffect.end() ? std::string::npos : text.find_first_not_of(" \t\r\n", at + name.size());
      std::vector<std::string> args;
      if (open == std::string::npos || text[open] != '(')
        return at;
      size_t close = cMacroArguments(text, open, macro->second, args);
      if (close == std::string::npos)
        return at;
      const CMacroDefinition& d = macro->second;
      size_t after = text.find_first_not_of(" \t\r", close + 1);
      if (after != std::string::npos && text[after] == ';')
        after = text.find_first_not_of(" \t\r", after + 1);
      bool ends = after == std::string::npos || text[after] == '\n';
      if (!ends && text.compare(after, 2, "//") != 0 && text.compare(after, 2, "/*") != 0)
        return at;
      auto named = [](const std::string& p)
      { return p == "..." || std::all_of(p.begin(), p.end(), [](char c) { return isIdentChar(c); }); };
      if (d.body.find("__VA_OPT__") != std::string::npos || !std::all_of(d.params.begin(), d.params.end(), named))
        return close + 1;
      const std::map<std::string, std::string>* words = t < wordsOf.size() ? &wordsOf[t] : nullptr;
      std::string expansion = cMacroWithoutComments(cMacroExpansion(d, args)), declaration, first;
      bool lineStart = false, another = false;
      size_t copied = 0;
      CToken token;
      for (size_t i = 0; cNextToken(expansion, i, lineStart, token);)
      {
        std::string w = expansion.substr(token.begin, token.end - token.begin);
        if (token.kind == CToken::Kind::Word && (emptyMacros.count(w) || (words && words->count(w))))
        {
          w = emptyMacros.count(w) ? std::string() : words->at(w);
          declaration += expansion.substr(copied, token.begin - copied) + w;
          copied = token.end;
        }
        else if (token.kind == CToken::Kind::Word && macros.count(w))
          another = true;
        if (first.empty() && !w.empty())
          first = token.kind == CToken::Kind::Word ? cMacroIdentifierAt(w, 0) : std::string(" "); // (a punctuator: no word)
      }
      declaration = cMacroCollapsed(declaration + expansion.substr(copied));
      if (!another && (first == "typedef" || first == "extern"))
        out[t].push_back(declaration);
      return close + 1;
    });
  }
  return out;
}

// C: a library's function-like macros used as statements (SDL_gpu_vulkan.c's
// `TRACK_RESOURCE(buffer, VulkanBuffer *, usedBuffers, usedBufferCount, usedBufferCapacity, buffer->referenceCount);`,
// a loop and the statements that grow an array with `commandBuffer->array = SDL_realloc(...)`), written out where they
// are used, as C expands them there, before anything reads the texts, so that the conversion converts them as the code
// they are: the void* SDL_realloc returns is cast to the array's type, a bool that a function returning an enumeration
// returns is cast to it (SDL_x11window.c's CHECK_WINDOW_DATA). The conversion wrote such a use as its expansion's text,
// unconverted, which code generation refused ("a pointer (void*) does not convert to VulkanBuffer** without a cast"). A
// use is a statement (where one starts in a function's body: CStatementStarts) that is the name and the arguments of a
// macro that its own text #defines before it, so that the definition C reads there is known: no #undef or other #define
// of the name between them, nor an #include (where a file, the library's or a system header, may define the name again)
// or a pragma that pops a macro, and the #if groups around the #define around the use too, in the same branches. Its
// expansion, the body with the arguments put in (cMacroExpansion), has the uses of such macros that start its
// statements written out too, as C rescans it (SDL_gtk.c's SDL_GTK_SYM, whose body is a use of SDL_GTK_SYM2, whose body
// starts with one of SDL_GTK_SYM2_OPTIONAL, an assignment), and is written out where it is statements (cStatements).
// Not a do/while statement, which the conversion writes at the use without its wrapper (doWhileBody); not where C
// leaves a macro's name as it is, a macro that names itself through the macros its body and its arguments name (the
// text written out would expand it again); not C23's __VA_OPT__, GNU's named variadic parameter (`args...`) and its
// comma pasted to __VA_ARGS__ (`, ## __VA_ARGS__`), which this does not read. Not a use whose argument names a macro of
// the library's that C expands before it puts the argument in, where a macro it goes to stringizes or pastes it
// (`SHOW(LIMIT);` of `#define SHOW(x) puts(STR(x));`, which the text written out would make `puts("LIMIT")`). The
// comments among the arguments before or after one are written before the expansion, once. The expansion is one line,
// as the macro's body is, and the use's line breaks follow it; a `;` after it stays. Returns how many uses it wrote
// out.
int writeOutCStatementMacros(const std::vector<std::string*>& texts)
{
  CMacroTable table = cMacroTableOf(texts);
  CMacroUseChecks checks(table);
  int written = 0;
  for (size_t t = 0; t < texts.size(); ++t)
  {
    std::string& text = *texts[t];
    // The function-like macros in effect where the scan is, as this text #defines them, each with the #if groups around
    // its #define (each group's offset and branch), and the groups open there.
    struct InEffect
    {
      CMacroDefinition d;
      std::vector<std::pair<size_t, int>> groups;
    };
    std::map<std::string, InEffect> inEffect;
    std::vector<std::pair<size_t, int>> groups;
    auto heldHere = [&](const std::string& name) -> const InEffect*
    {
      auto e = inEffect.find(name);
      if (e == inEffect.end() || e->second.groups.size() > groups.size() ||
          !std::equal(e->second.groups.begin(), e->second.groups.end(), groups.begin()))
        return nullptr;
      return &e->second;
    };
    // A use's expansion as C expands it where the scan is, the uses of the macros held there that start its statements
    // written out too, or nothing where this does not write it out.
    // (args as `#` spells them, within with the comments within them: cMacroArguments)
    using Arguments = std::vector<std::string>;
    using Expansion = std::optional<std::string>;
    std::function<Expansion(const std::string&, const CMacroDefinition&, const Arguments&, const Arguments&, int)> expanded;
    expanded = [&](const std::string& name, const CMacroDefinition& d, const Arguments& args, const Arguments& within,
                   int depth) -> Expansion
    {
      if (depth > 16 || d.body.find("__VA_OPT__") != std::string::npos)
        return std::nullopt;
      for (const std::string& p : d.params)
        if (p != "..." && !std::all_of(p.begin(), p.end(), [](char c) { return isIdentChar(c); }))
          return std::nullopt;
      for (size_t v = d.body.find("__VA_ARGS__"); v != std::string::npos; v = d.body.find("__VA_ARGS__", v + 1))
      {
        size_t before = v == 0 ? std::string::npos : d.body.find_last_not_of(' ', v - 1);
        size_t after = d.body.find_first_not_of(' ', v + 11);
        if ((before != std::string::npos && before > 0 && d.body.compare(before - 1, 2, "##") == 0) ||
            (after != std::string::npos && d.body.compare(after, 2, "##") == 0))
          return std::nullopt;
      }
      if (checks.namesItself(name, d, args) || checks.expandedThenQuoted(d, args))
        return std::nullopt;
      std::string body = cMacroCommentSpacesCollapsed(cMacroExpansion(d, args, &within)), out;
      CStatementStarts starts;
      starts.topCode = true;
      bool lineStart = false;
      size_t copied = 0;
      CToken token;
      for (size_t i = 0; cNextToken(body, i, lineStart, token);)
      {
        if (token.kind == CToken::Kind::Literal)
          starts.literal();
        else if (token.kind != CToken::Kind::Word)
          starts.punctuator(body[token.begin], token.begin > 0 ? body[token.begin - 1] : ' ', i < body.size() ? body[i] : ' ');
        if (token.kind != CToken::Kind::Word)
          continue;
        std::string w = body.substr(token.begin, token.end - token.begin);
        const InEffect* e = token.begin >= copied && starts.here() ? heldHere(w) : nullptr;
        starts.word(w);
        size_t open = e ? body.find_first_not_of(' ', token.end) : std::string::npos;
        Arguments nestedArgs;
        CMacroArgumentComments nestedComments;
        if (open == std::string::npos || body[open] != '(')
          continue;
        size_t close = cMacroArguments(body, open, e->d, nestedArgs, &nestedComments);
        if (close == std::string::npos)
          continue;
        std::optional<std::string> nested = expanded(w, e->d, nestedArgs, nestedComments.within, depth + 1);
        if (!nested)
          continue;
        std::vector<std::string> first = cNamesIn(nested->substr(0, nested->find_first_of("({;")));
        if (!first.empty() && first[0] == "do")
          continue; // (a do/while statement stays a use, written at it without its wrapper)
        out.append(body, copied, token.begin - copied);
        out += nestedComments.around + (nestedComments.around.empty() ? "" : " ") + *nested;
        copied = close + 1;
      }
      return out + body.substr(copied);
    };
    std::vector<std::pair<std::pair<size_t, size_t>, std::string>> uses; // [begin, end) of each, its replacement
    CStatementStarts starts;
    bool lineStart = true;
    size_t skip = 0; // (a use written out: its arguments are no uses' places)
    CToken token;
    for (size_t i = 0; cNextToken(text, i, lineStart, token);)
    {
      if (token.kind == CToken::Kind::Directive)
      {
        size_t end = token.begin, after = 0;
        std::string line = cMacroLogicalLine(text, token.begin, end);
        std::string word = cDirectiveWord(line, after);
        if (word == "if" || word == "ifdef" || word == "ifndef")
          groups.push_back({token.begin, 0});
        else if ((word == "elif" || word == "elifdef" || word == "elifndef" || word == "else") && !groups.empty())
          ++groups.back().second;
        else if (word == "endif" && !groups.empty())
          groups.pop_back();
        else if (word == "define" || word == "undef")
        {
          size_t k = line.find_first_not_of(' ', after);
          inEffect.erase(k == std::string::npos ? std::string() : cMacroIdentifierAt(line, k));
          InEffect e;
          std::string name = word == "define" ? cMacroDefined(line, e.d) : std::string();
          e.groups = groups;
          if (!name.empty())
            inEffect[name] = std::move(e);
        }
        else if (word == "include" || word == "include_next" || word == "import" ||
                 (word == "pragma" && line.find("pop_macro") != std::string::npos))
          inEffect.clear(); // (a file may define a name again, a system header's too, and a popped macro is not known)
        continue;
      }
      if (token.kind == CToken::Kind::Literal)
        starts.literal();
      else if (token.kind != CToken::Kind::Word)
        starts.punctuator(text[token.begin], token.begin > 0 ? text[token.begin - 1] : ' ', i < text.size() ? text[i] : ' ');
      if (token.kind != CToken::Kind::Word)
        continue;
      std::string w = text.substr(token.begin, token.end - token.begin);
      if (w == "_Pragma")
        inEffect.clear(); // (it may pop a macro)
      const InEffect* e = token.begin >= skip && starts.here() ? heldHere(w) : nullptr;
      starts.word(w);
      size_t open = e ? text.find_first_not_of(" \t\r\n", token.end) : std::string::npos;
      std::vector<std::string> args;
      CMacroArgumentComments comments;
      if (open == std::string::npos || text[open] != '(')
        continue;
      size_t close = cMacroArguments(text, open, e->d, args, &comments);
      if (close == std::string::npos)
        continue;
      // (not one with an #if inside it, whose arguments the branches choose)
      bool directive = false;
      for (size_t n = text.find('\n', token.begin); n < close && !directive; n = text.find('\n', n + 1))
      {
        size_t next = text.find_first_not_of(" \t", n + 1);
        directive = next != std::string::npos && text[next] == '#';
      }
      std::optional<std::string> expansion = directive ? std::nullopt : expanded(w, e->d, args, comments.within, 0);
      if (!expansion || !cStatements(*expansion))
        continue;
      if (!comments.around.empty())
        *expansion = comments.around + " " + *expansion;
      // (the use's line breaks after its `;`)
      size_t end = close + 1, semicolon = text.find_first_not_of(" \t", end);
      if (semicolon != std::string::npos && text[semicolon] == ';')
      {
        end = semicolon + 1;
        *expansion += ';';
      }
      uses.push_back({{token.begin, end}, cUseWrittenOut(text, token.begin, end, *expansion)});
      skip = end;
    }
    for (auto it = uses.rbegin(); it != uses.rend(); ++it)
      text.replace(it->first.first, it->first.second - it->first.first, it->second);
    written += int(uses.size());
  }
  return written;
}

namespace
{
  // A C++ text's tokens as the passes over it before the conversion reads it see them: names, literals (a raw string
  // literal whole, rawStringEnd; a number's digit separator is no character literal), a directive's logical line (a `#`
  // that starts a line, lineStart, which the newlines read set) and single characters, past spaces and comments, with i
  // moved past the token; false at the text's end. (cNextToken reads C, which has neither raw strings nor separators.)
  bool cppNextTextToken(const std::string& s, size_t& i, bool& lineStart, CToken& t)
  {
    while (i < s.size())
    {
      char c = s[i];
      if (c == '\n')
      {
        lineStart = true;
        ++i;
        continue;
      }
      if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v')
      {
        ++i;
        continue;
      }
      if (c == '\\' && (s.compare(i + 1, 1, "\n") == 0 || s.compare(i + 1, 2, "\r\n") == 0))
      {
        i += s[i + 1] == '\n' ? 2 : 3;
        continue;
      }
      if (s.compare(i, 2, "/*") == 0)
      {
        size_t close = s.find("*/", i + 2);
        i = close == std::string::npos ? s.size() : close + 2;
        continue;
      }
      if (s.compare(i, 2, "//") == 0)
      {
        while (i < s.size() && s[i] != '\n')
          ++i;
        continue;
      }
      t.begin = i;
      if (lineStart && c == '#')
      {
        size_t end = i;
        cMacroLogicalLine(s, i, end);
        t.kind = CToken::Kind::Directive;
        i = t.end = std::max(end, i + 1);
        return true;
      }
      lineStart = false;
      if (isalpha((unsigned char)c) || c == '_')
      {
        size_t j = i + 1;
        while (j < s.size() && isIdentChar(s[j]))
          ++j;
        if (size_t raw = j < s.size() && s[j] == '"' ? rawStringEnd(s, j) : std::string::npos; raw != std::string::npos)
        {
          t.kind = CToken::Kind::Literal;
          i = t.end = raw;
          return true;
        }
        t.kind = CToken::Kind::Word;
        i = t.end = j;
        return true;
      }
      if (isdigit((unsigned char)c) || (c == '.' && i + 1 < s.size() && isdigit((unsigned char)s[i + 1])))
      {
        size_t j = i + 1;
        while (j < s.size() && (isIdentChar(s[j]) || s[j] == '.' || (s[j] == '\'' && j + 1 < s.size() && isIdentChar(s[j + 1])) ||
                                ((s[j] == '+' || s[j] == '-') && strchr("eEpP", s[j - 1]))))
          ++j;
        t.kind = CToken::Kind::Literal;
        i = t.end = j;
        return true;
      }
      if (size_t quoted = quotedEnd(s, i); quoted != std::string::npos)
      {
        i = t.end = quoted;
        t.kind = CToken::Kind::Literal;
        return true;
      }
      t.kind = CToken::Kind::Punctuator;
      i = t.end = i + 1;
      return true;
    }
    return false;
  }

  // How many namespaces an object-like macro's body (comments gone, spaces collapsed) opens, `namespace aud {`,
  // `namespace a::b {`, `inline namespace v1 {`, `namespace {` and several of them; how many it closes, `}` or `} }`,
  // negative; 0 for any other body.
  int namespaceMacroBraces(const std::string& body)
  {
    int opens = 0, closes = 0;
    size_t i = 0;
    auto spaces = [&]()
    {
      while (i < body.size() && body[i] == ' ')
        ++i;
    };
    for (spaces(); i < body.size(); spaces())
    {
      if (body[i] == '}')
      {
        ++closes;
        ++i;
        continue;
      }
      std::string word = cMacroIdentifierAt(body, i);
      if (word == "inline")
      {
        i += word.size();
        spaces();
        word = cMacroIdentifierAt(body, i);
      }
      if (word != "namespace")
        return 0;
      i += word.size();
      for (spaces(); i < body.size() && body[i] != '{'; spaces())
        if (std::string name = cMacroIdentifierAt(body, i); !name.empty() && name != "namespace" && name != "inline")
          i += name.size();
        else if (body.compare(i, 2, "::") == 0)
          i += 2;
        else
          return 0;
      if (i == body.size())
        return 0;
      ++i;
      ++opens;
    }
    return opens && closes ? 0 : opens ? opens : -closes;
  }

  // How the branch a conditional directive opens reads in C++ (writeOutNamespaceMacros): 1 where it is C++'s (`#ifdef
  // __cplusplus`, `#if defined(__cplusplus)`), -1 where it is C's alone (`#ifndef __cplusplus`, `#if !defined
  // __cplusplus`), 0 where the directive tests anything else.
  int cplusplusBranch(const std::string& word, const std::string& condition)
  {
    std::string test;
    for (char c : cMacroWithoutComments(condition))
      if (c != ' ' && c != '\t' && c != '\r' && c != '\n' && c != '\\')
        test += c;
    if (word == "ifdef" || word == "ifndef")
      return test != "__cplusplus" ? 0 : word == "ifdef" ? 1 : -1;
    bool negated = !test.empty() && test[0] == '!';
    if (negated)
      test.erase(0, 1);
    if (test == "__cplusplus" || test == "defined(__cplusplus)" || test == "defined__cplusplus")
      return negated ? -1 : 1;
    return 0;
  }
}

// The literals and names of a text's directives that go over line ends, each on one line. C and C++ take a line splice, a `\`
// that ends a line, out before they read tokens ([lex.phases] 2): `#define USAGE "convert \` with `FILE"` on the next line is
// "convert FILE". The passes over a macro's text take one for a space, which it is between two tokens; until 2026-12-29 they
// did in a literal too, and the converted text had that space without a word. The line ends taken out go behind the directive,
// so that the lines after it keep their numbers. In a C++ raw string literal line ends are text, a `\` before one too, and
// the directive goes on with it: its lines are written as literals one after the other, `"one\n" "two"`.
void joinDirectiveLiterals(std::string& text, bool c)
{
  const bool spliced = text.find("\\\n") != std::string::npos || text.find("\\\r\n") != std::string::npos;
  if (!spliced && (c || text.find("R\"") == std::string::npos))
    return;
  // (where the splice at k ends, past its line end; k where none is there)
  auto spliceEnd = [&](size_t k)
  {
    if (k >= text.size() || text[k] != '\\')
      return k;
    return text.compare(k + 1, 1, "\n") == 0 ? k + 2 : text.compare(k + 1, 2, "\r\n") == 0 ? k + 3 : k;
  };
  std::string out;
  size_t copied = 0;
  bool lineStart = true;
  CToken t;
  for (size_t i = 0; c ? cNextToken(text, i, lineStart, t) : cppNextTextToken(text, i, lineStart, t);)
  {
    if (t.kind != CToken::Kind::Directive || text.find('\n', t.begin) >= t.end)
      continue;
    std::string joined, lineEnds; // the directive's text, and the line ends taken out of it
    bool changed = false;
    // (the splices from k on, which is moved past them)
    auto takeSplices = [&](size_t& k)
    {
      for (size_t end; k < t.end && (end = spliceEnd(k)) > k; k = end)
        lineEnds.append(text, k + 1, end - k - 1);
    };
    for (size_t k = t.begin; k < t.end;)
    {
      if (size_t end = commentEnd(text, k); end != std::string::npos)
      {
        end = text[k + 1] == '/' ? t.end : std::min(end, t.end); // (a splice continues a line comment)
        joined.append(text, k, end - k);
        k = end;
      }
      else if (size_t raw = c ? std::string::npos : rawStringEnd(text, k); raw != std::string::npos)
      {
        if (text.find('\n', k) < raw)
        {
          size_t prefix = k - 1;
          while (prefix > t.begin && isIdentChar(text[prefix - 1]))
            --prefix;
          joined.pop_back(); // (the `R`)
          const size_t open = text.find('(', k), close = raw - (open - k) - 1;
          for (size_t from = open + 1;;)
          {
            const size_t end = std::min(text.find('\n', from), close);
            const bool carriage = end < close && end > from && text[end - 1] == '\r';
            if (from > open + 1 && from < close)
              joined.append(text, prefix, k - 1 - prefix);
            if (from == open + 1 || from < close)
            {
              joined += '"';
              for (size_t at = from; at < end - (carriage ? 1 : 0); ++at)
                joined += text[at] == '"' || text[at] == '\\' ? std::string("\\") + text[at] : std::string(1, text[at]);
              joined += end < close ? "\\n\"" : "\"";
            }
            if (end == close)
              break;
            joined += carriage ? " \\\r\n" : " \\\n";
            from = end + 1;
          }
          changed = true;
        }
        else
          joined.append(text, k, raw - k);
        k = raw;
      }
      else if (text[k] == '"' || (text[k] == '\'' && !isDigitSeparator(text, k)))
      {
        const size_t from = k, taken = lineEnds.size();
        const char quote = text[k++];
        std::string literal(1, quote);
        for (takeSplices(k); k < t.end && text[k] != quote && text[k] != '\n'; takeSplices(k))
        {
          if (text[k] == '\\' && k + 1 < t.end)
          {
            literal += text[k++];
            takeSplices(k); // (between the `\` and what it escapes)
            if (k == t.end)
              break;
          }
          literal += text[k++];
        }
        const bool closed = k < t.end && text[k] == quote;
        k += closed;
        if (closed && lineEnds.size() > taken)
        {
          joined += literal + quote;
          changed = true;
        }
        else // (one that nothing closes, an apostrophe in an #error's words, is no literal)
        {
          lineEnds.resize(taken);
          joined.append(text, from, k - from);
        }
      }
      else if (isIdentChar(text[k]))
      {
        joined += text[k++];
        if (const size_t end = spliceEnd(k); end > k && end < t.end && isIdentChar(text[end]))
        {
          takeSplices(k);
          changed = true;
        }
      }
      else
        joined += text[k++];
    }
    if (!changed)
      continue;
    out.append(text, copied, t.begin - copied);
    out += joined + lineEnds;
    copied = t.end;
  }
  if (copied > 0)
    text = out.append(text, copied, std::string::npos);
}

// C++: the lines of raw string literals that start with a `#`, and a `/*` in them, are the literals' text, no directives
// and no comment: a mark in each (rawStringMark) keeps every pass over a text's lines from taking it for one, one before the
// end of a literal of several lines tells them where code goes on, and the files are written without them. A program that
// compiles shaders or makes C++ has whole ones in its texts, Blender's shader tool's tests `R"(#define access_SRT_a() ...)"` over
// many lines: until 2026-12-29 those lines, and the branches of their `#if`s that C++'s own macros do not take, were gone from
// the converted literal without a word.
void markRawStrings(std::string& text)
{
  std::vector<size_t> marks;
  bool lineStart = true;
  CToken t;
  for (size_t i = text.find("R\"") == std::string::npos ? text.size() : 0; cppNextTextToken(text, i, lineStart, t);)
    // (of the literals only a raw string's starts with a letter, its prefix)
    if (t.kind == CToken::Kind::Literal && isalpha((unsigned char)text[t.begin]))
    {
      bool blanksOnly = false; // since the line's start
      for (size_t k = t.begin; k < t.end; ++k)
      {
        if ((blanksOnly && text[k] == '#') || (text[k] == '*' && text[k - 1] == '/'))
          marks.push_back(k);
        blanksOnly = text[k] == '\n' || (blanksOnly && (text[k] == ' ' || text[k] == '\t'));
      }
      if (text.find('\n', t.begin) < t.end)
        marks.push_back(text.rfind(')', t.end - 1));
    }
  for (size_t k = marks.size(); k-- > 0;)
    text.insert(marks[k], 1, rawStringMark);
}

// C++: the declarations that the function-like macros a text #defines make where the text uses them at a namespace's
// scope (Eigen's Matrix.h: `EIGEN_MAKE_TYPEDEFS_ALL_SIZES(double, d)` in namespace Eigen, whose uses of
// EIGEN_MAKE_TYPEDEFS declare Matrix2d, Matrix3d... by `typedef Matrix<Type, Size, Size> Matrix##SizeSuffix##TypeSuffix;`),
// which the parse reads as no declaration: for each, the namespace's ScopeNames key (namespaceKey's; empty outside
// every namespace) and the expansion, for convertToKpp to parse (Converter/SourceEdits.inl). A use is the macro's name
// and its arguments where a declaration starts (the first word on its line, or after a `;`, `{` or `}`), each brace
// open there a namespace's or a linkage block's, and nothing but a `;` and a comment after it on its line; its macro is
// the one the text's own #define gives there, as cFileScopeMacroDeclarations reads C's at file scope: no #undef or other
// #define of the name between them and no #include (whose file may define it again) or pragma that pops a macro. The
// expansion has the uses of such macros in it written out too, as C++ rescans it, a macro's name in its own expansion
// staying a name; not C++20's __VA_OPT__ or GNU's named variadic parameter (`args...`), which this does not read.
std::vector<std::pair<std::string, std::string>> cppNamespaceMacroDeclarations(const std::string& text)
{
  std::vector<std::pair<std::string, std::string>> out;
  if (text.find("define") == std::string::npos)
    return out;
  std::map<std::string, CMacroDefinition> inEffect;
  auto readable = [](const CMacroDefinition& d)
  {
    auto named = [](const std::string& p) { return p == "..." || std::all_of(p.begin(), p.end(), [](char c) { return isIdentChar(c); }); };
    return d.body.find("__VA_OPT__") == std::string::npos && std::all_of(d.params.begin(), d.params.end(), named);
  };
  // (the expansion, the uses of the macros in effect in it written out, but those of painted, the macros being expanded)
  using Expansion = std::optional<std::string>;
  std::function<Expansion(const CMacroDefinition&, const std::vector<std::string>&, std::set<std::string>&, int)> expanded;
  expanded = [&](const CMacroDefinition& d, const std::vector<std::string>& args, std::set<std::string>& painted, int depth) -> Expansion
  {
    if (depth > 16 || !readable(d))
      return std::nullopt;
    std::string body = cMacroExpansion(d, args), result;
    bool lineStart = false;
    size_t copied = 0;
    CToken token;
    for (size_t i = 0; cppNextTextToken(body, i, lineStart, token);)
    {
      if (token.kind != CToken::Kind::Word || token.begin < copied)
        continue;
      std::string w = body.substr(token.begin, token.end - token.begin);
      auto e = painted.count(w) ? inEffect.end() : inEffect.find(w);
      size_t open = e == inEffect.end() ? std::string::npos : body.find_first_not_of(' ', token.end);
      std::vector<std::string> nestedArgs;
      if (open == std::string::npos || body[open] != '(')
        continue;
      size_t close = cMacroArguments(body, open, e->second, nestedArgs);
      if (close == std::string::npos)
        continue;
      painted.insert(w);
      Expansion nested = expanded(e->second, nestedArgs, painted, depth + 1);
      painted.erase(w);
      if (!nested)
        return std::nullopt;
      result.append(body, copied, token.begin - copied);
      result += *nested;
      copied = close + 1;
      i = copied;
    }
    return result + body.substr(copied);
  };
  // (the braces open: each a namespace's, with its key, or a linkage block's, which keeps the key around it; or another
  // block's, nullopt)
  std::vector<std::optional<std::string>> open;
  auto key = [&]() -> std::string
  {
    for (auto it = open.rbegin(); it != open.rend(); ++it)
      if (*it)
        return **it;
    return std::string();
  };
  auto atNamespaceScope = [&]()
  { return std::all_of(open.begin(), open.end(), [](const std::optional<std::string>& o) { return o.has_value(); }); };
  bool namespaceNext = false, declarationStart = true;
  std::string names; // (a namespace's, read after `namespace`: `a::b`, empty for an unnamed one)
  int externNext = 0; // (`extern` read, 1, and its string literal, 2)
  bool lineStart = true;
  CToken token;
  for (size_t i = 0; cppNextTextToken(text, i, lineStart, token);)
  {
    if (token.kind == CToken::Kind::Directive)
    {
      size_t end = token.begin, after = 0;
      std::string line = cMacroLogicalLine(text, token.begin, end);
      std::string word = cDirectiveWord(line, after);
      if (word == "define" || word == "undef")
      {
        size_t k = line.find_first_not_of(' ', after);
        inEffect.erase(k == std::string::npos ? std::string() : cMacroIdentifierAt(line, k));
        CMacroDefinition d;
        if (std::string name = word == "define" ? cMacroDefined(line, d) : std::string(); !name.empty())
          inEffect[name] = std::move(d);
      }
      else if (word == "include" || word == "include_next" || word == "import" ||
               (word == "pragma" && line.find("pop_macro") != std::string::npos))
        inEffect.clear();
      declarationStart = true;
      continue;
    }
    char c = text[token.begin];
    std::string word = token.kind == CToken::Kind::Word ? text.substr(token.begin, token.end - token.begin) : std::string();
    bool startsDeclaration = declarationStart;
    declarationStart = c == ';' || c == '{' || c == '}';
    if (word == "_Pragma")
      inEffect.clear(); // (it may pop a macro)
    if (namespaceNext)
    {
      if (c == '{')
      {
        open.push_back(namespaceKey(key(), names));
        namespaceNext = false;
        continue;
      }
      if (!word.empty() || c == ':')
      {
        if (word != "inline")
          names += word.empty() ? std::string(1, c) : word;
        continue;
      }
      namespaceNext = false; // (an alias's `=`, an attribute: no namespace's block)
    }
    if (word == "namespace")
    {
      // (not `using namespace x;`)
      size_t before = token.begin == 0 ? std::string::npos : text.find_last_not_of(" \t\r\n", token.begin - 1);
      if (before == std::string::npos || before < 4 || text.compare(before - 4, 5, "using") != 0)
      {
        namespaceNext = true;
        names.clear();
      }
      continue;
    }
    if (word == "extern")
    {
      externNext = 1;
      continue;
    }
    if (externNext == 1 && token.kind == CToken::Kind::Literal)
    {
      externNext = 2;
      continue;
    }
    if (c == '{')
    {
      open.push_back(externNext == 2 ? std::optional<std::string>(key()) : std::nullopt);
      externNext = 0;
      continue;
    }
    externNext = 0;
    if (c == '}')
    {
      if (!open.empty())
        open.pop_back();
      continue;
    }
    auto macro = startsDeclaration && !word.empty() && atNamespaceScope() ? inEffect.find(word) : inEffect.end();
    size_t paren = macro == inEffect.end() ? std::string::npos : text.find_first_not_of(" \t\r\n", token.end);
    if (paren == std::string::npos || text[paren] != '(')
      continue;
    std::vector<std::string> args;
    size_t close = cMacroArguments(text, paren, macro->second, args);
    if (close == std::string::npos)
      continue;
    size_t after = text.find_first_not_of(" \t\r", close + 1);
    if (after != std::string::npos && text[after] == ';')
      after = text.find_first_not_of(" \t\r", after + 1);
    bool ends = after == std::string::npos || text[after] == '\n';
    if (!ends && text.compare(after, 2, "//") != 0 && text.compare(after, 2, "/*") != 0)
      continue;
    std::set<std::string> painted = {word};
    if (Expansion expansion = expanded(macro->second, args, painted, 0))
      out.push_back({key(), *expansion});
    i = close + 1;
    declarationStart = true;
  }
  return out;
}

// C++: the uses of the object-like macros that open or close namespaces (Blender's audaspace: `#define
// AUD_NAMESPACE_BEGIN namespace aud {` and `#define AUD_NAMESPACE_END }`; glog's _START_GOOGLE_NAMESPACE_; Cycles'
// CCL_NAMESPACE_BEGIN and CCL_NAMESPACE_END, -D flags of its build that --convert-predefines' file gives) written out in
// the texts before anything reads them, so that the conversion's parse reads the namespace as C++ does: until 2026-12-07
// it read the declarations in one as the global namespace's, and wrote their `static` as `private`, which kpp has at a
// file's top level only (2,675 errors in audaspace), and a -D flag's stayed a name (3,600 parse errors in Cycles). A
// macro whose definitions, the texts' and the flags', all give it one such body; not one a text #undefs or defines
// function-like. An opening one is written out where it starts a declaration (the first word on its line, or after a
// `;`, `{` or `}`) at namespace scope (each brace open there a namespace's, as the text reads without its macros); a
// closing one where it starts a declaration and the braces it closes are namespaces', of the source or of an opening
// macro written out: a `}` that closes a block a function-like macro opened (Blender's `#define END_DVAR_TYPEDEF }`
// after BEGIN_DVAR_TYPEDEF(type)) is no namespace's, and is written out where the conversion writes it (its name stays
// for the parse, which reads none of that macro's braces either). A definition for C alone, in the `#else` of an `#ifdef
// __cplusplus`, is none of C++'s: audaspace's Audaspace.h defines AUD_NAMESPACE_BEGIN and AUD_NAMESPACE_END empty there,
// and until 2026-12-07 its namespace macros, of two bodies, stayed names in 263 of its 276 files. Returns how many
// uses it wrote out.
int writeOutNamespaceMacros(const std::vector<std::string*>& texts)
{
  std::map<std::string, std::set<std::string>> bodies;
  std::set<std::string> excluded;
  for (const std::string* text : texts)
  {
    if (text->find("namespace") == std::string::npos && text->find('}') == std::string::npos)
      continue;
    bool lineStart = true;
    CToken token;
    std::vector<int> branches; // (the conditional directives open at the line, cplusplusBranch)
    for (size_t i = 0; cppNextTextToken(*text, i, lineStart, token);)
    {
      if (token.kind != CToken::Kind::Directive)
        continue;
      size_t end = token.begin, after = 0;
      std::string line = cMacroLogicalLine(*text, token.begin, end);
      std::string word = cDirectiveWord(line, after);
      if (word == "if" || word == "ifdef" || word == "ifndef")
        branches.push_back(cplusplusBranch(word, line.substr(after)));
      else if ((word == "else" || word == "elif") && !branches.empty())
        branches.back() = branches.back() == 1 ? -1 : word == "else" ? -branches.back() : 0;
      else if (word == "endif" && !branches.empty())
        branches.pop_back();
      if ((word != "define" && word != "undef") || std::find(branches.begin(), branches.end(), -1) != branches.end())
        continue;
      size_t k = line.find_first_not_of(' ', after);
      std::string name = k == std::string::npos ? std::string() : cMacroIdentifierAt(line, k);
      if (name.empty())
        continue;
      if (word == "undef" || (k + name.size() < line.size() && line[k + name.size()] == '('))
        excluded.insert(name);
      else
        bodies[name].insert(cMacroCollapsed(cMacroWithoutComments(line.substr(k + name.size()))));
    }
  }
  // (the build's -D flags, but the implementation's names: `__x`, `_X`)
  for (const auto& [name, body] : convertPredefines)
    if (!(name.size() > 1 && name[0] == '_' && (name[1] == '_' || isupper((unsigned char)name[1]))))
      bodies[name].insert(cMacroCollapsed(cMacroWithoutComments(body)));
  std::map<std::string, std::pair<int, std::string>> macros; // (its braces, namespaceMacroBraces, and its body)
  for (const auto& [name, of] : bodies)
    if (of.size() == 1 && !excluded.count(name))
      if (int braces = namespaceMacroBraces(*of.begin()))
        macros[name] = {braces, *of.begin()};
  if (macros.empty())
    return 0;
  int written = 0;
  for (std::string* text : texts)
  {
    bool any = false;
    for (const auto& [name, macro] : macros)
      if ((any = text->find(name) != std::string::npos))
        break;
    if (!any)
      continue;
    std::vector<bool> braces; // (the braces open, innermost last: whether each is a namespace's or a linkage block's)
    bool namespaceNext = false; // (a `namespace` read, its `{` not yet)
    int externNext = 0;         // (`extern` read, 1, and its string literal, 2: `extern "C" {`)
    char previous = ';'; // (the last token read but a directive: its character, a name's first; `;` at the text's start)
    std::vector<std::pair<std::pair<size_t, size_t>, std::string>> uses;
    // (the #if groups open: the braces open at each one's #if, and those where its first branch ends once it has another;
    // each branch is read from the braces open at the #if, and the group leaves those its first branch leaves, as C++
    // reads one branch of it. Until 2026-12-14 the branches were read one after another: glog's symbolize.cc opens a
    // block in both branches of `#if defined(PRINT_UNSYMBOLIZED_STACK_TRACES)`, read as two, so that its
    // _END_GOOGLE_NAMESPACE_ after them closed a block, not written out, while its _START_GOOGLE_NAMESPACE_ was)
    std::vector<std::pair<std::vector<bool>, std::optional<std::vector<bool>>>> groups;
    bool lineStart = true;
    CToken token;
    for (size_t i = 0; cppNextTextToken(*text, i, lineStart, token);)
    {
      if (token.kind == CToken::Kind::Directive)
      {
        size_t end = token.begin, after = 0;
        std::string word = cDirectiveWord(cMacroLogicalLine(*text, token.begin, end), after);
        if (word == "if" || word == "ifdef" || word == "ifndef")
          groups.push_back({braces, std::nullopt});
        else if ((word == "elif" || word == "else" || word == "elifdef" || word == "elifndef") && !groups.empty())
        {
          if (!groups.back().second)
            groups.back().second = braces;
          braces = groups.back().first;
        }
        else if (word == "endif" && !groups.empty())
        {
          if (groups.back().second)
            braces = *groups.back().second;
          groups.pop_back();
        }
        continue;
      }
      bool firstOnLine = token.begin == 0 || text->find_last_not_of(" \t", token.begin - 1) == std::string::npos ||
                         (*text)[text->find_last_not_of(" \t", token.begin - 1)] == '\n';
      char c = (*text)[token.begin];
      std::string word = token.kind == CToken::Kind::Word ? text->substr(token.begin, token.end - token.begin) : std::string();
      auto macro = word.empty() ? macros.end() : macros.find(word);
      bool startsDeclaration = previous == ';' || previous == '{' || previous == '}' || firstOnLine;
      if (macro != macros.end() && startsDeclaration && std::all_of(braces.begin(), braces.end(), [](bool b) { return b; }))
      {
        int count = macro->second.first;
        if (count > 0)
        {
          braces.insert(braces.end(), size_t(count), true);
          uses.push_back({{token.begin, token.end}, macro->second.second});
          previous = '{';
          continue;
        }
        if (size_t(-count) <= braces.size())
        {
          braces.resize(braces.size() - size_t(-count));
          uses.push_back({{token.begin, token.end}, macro->second.second});
          previous = '}';
          continue;
        }
      }
      if (word == "extern")
        externNext = 1;
      else
        externNext = externNext == 1 && token.kind == CToken::Kind::Literal ? 2 : externNext == 2 && c == '{' ? 3 : 0;
      if (word == "namespace")
        namespaceNext = true;
      else if (c == '{')
      {
        braces.push_back(namespaceNext || externNext == 3);
        namespaceNext = false;
      }
      else if (c == '}')
      {
        if (!braces.empty())
          braces.pop_back();
      }
      else if (c == ';' || c == '=' || c == '(')
        namespaceNext = false; // (an alias, `namespace fs = std::filesystem;`, or `using namespace x;`)
      previous = token.kind == CToken::Kind::Literal ? '"' : c;
    }
    for (auto it = uses.rbegin(); it != uses.rend(); ++it)
      text->replace(it->first.first, it->first.second - it->first.first, it->second);
    written += int(uses.size());
  }
  return written;
}

namespace
{
  // A name macro's definition as a text reads it at a point (writeOutNamespaceNameMacros): not known there (a header's
  // includer may give it one), undefined there (an #undef, or no definition before it in a text that no text includes),
  // one name, or another (a body that is no name, or what an #if group that this reading does not decide may change). And
  // in what a text leaves (effects), a definition that holds where the name is undefined before it (orDefault), and one
  // that such an #if group may make, where the name may stay what it was before.
  struct NameMacroState
  {
    enum class Kind
    {
      Unknown,
      Undefined,
      Defined,
      Other,
      DefinedWhereUndefined,
      DefinedOrAsBefore
    };
    Kind kind = Kind::Unknown;
    std::string body;
    bool operator==(const NameMacroState& other) const { return kind == other.kind && body == other.body; }
  };

  // A text's #include, #define and #undef lines, by which a name macro's definition is read at a point: an #include's
  // spelling (name) and whether it is in angle brackets, a #define's name and its body where that is one name (empty
  // otherwise: no name macro's definition, which ends one as an #undef does), an #undef's name. reach: whether C++ reads
  // the line wherever it reads the text, by the #if groups around it: always (none, the text's include guard, `#if 1`),
  // never (`#if 0`) or maybe (any other condition). orDefault: a #define of the name that the #ifndef right around it tests
  // (`#ifndef NS` `#define NS lib` `#endif`), which defines it only where it is undefined.
  struct NameMacroDirective
  {
    enum class Kind
    {
      Include,
      Define,
      Undef
    };
    enum class Reach
    {
      Always,
      Never,
      Maybe
    };
    Kind kind = Kind::Include;
    size_t offset = 0;
    std::string name, body;
    bool angled = false;
    Reach reach = Reach::Always;
    bool orDefault = false;
  };

  // The directive of a text's logical line (cMacroLogicalLine) that a name macro's definition depends on, if it is one.
  std::optional<NameMacroDirective> nameMacroDirective(const std::string& line, size_t offset)
  {
    size_t after = 0;
    std::string word = cDirectiveWord(line, after);
    NameMacroDirective d;
    d.offset = offset;
    if (word == "include" || word == "include_next" || word == "import")
    {
      size_t open = line.find_first_not_of(' ', after);
      if (open == std::string::npos || (line[open] != '"' && line[open] != '<'))
        return std::nullopt;
      size_t close = line.find(line[open] == '"' ? '"' : '>', open + 1);
      if (close == std::string::npos)
        return std::nullopt;
      d.kind = NameMacroDirective::Kind::Include;
      d.name = line.substr(open + 1, close - open - 1);
      d.angled = line[open] == '<';
      return d;
    }
    if (word != "define" && word != "undef")
      return std::nullopt;
    size_t k = line.find_first_not_of(' ', after);
    d.name = k == std::string::npos ? std::string() : cMacroIdentifierAt(line, k);
    if (d.name.empty())
      return std::nullopt;
    d.kind = word == "undef" ? NameMacroDirective::Kind::Undef : NameMacroDirective::Kind::Define;
    if (d.kind == NameMacroDirective::Kind::Define)
    {
      bool functionLike = k + d.name.size() < line.size() && line[k + d.name.size()] == '(';
      std::string body = functionLike ? std::string() : cMacroCollapsed(cMacroWithoutComments(line.substr(k + d.name.size())));
      d.body = isPlainName(body) && body != d.name ? body : std::string();
    }
    return d;
  }
}

// C++: the uses of the object-like macros that are a namespace's name (glog's
// `#define MUTEX_NAMESPACE glog_internal_namespace_` and gflags' `#define MUTEX_NAMESPACE gflags_mutex_namespace`, each
// its library's mutex.h's; gflags' `#define GFLAGS_NAMESPACE google`) or a name after `::` (Blender's eevee_defines.hh
// `#define RAYTRACE_RADIANCE_FORMAT UFLOAT_11_11_10`, an enumerator's name in
// `gpu::TextureFormat::RAYTRACE_RADIANCE_FORMAT`), written out in the texts before anything reads them, so that the
// conversion's parse reads the namespace or the member C++ names: until 2026-12-13 the namespace kept the macro's name,
// which made glog's and gflags' Mutex classes one namespace's (17 errors of Blender's check; the overloads of two such
// namespaces, one namespace in kpp, would have been one set, silently), and gflags' namespace another than glog's
// `google`; until 2026-12-14 the member kept it, a name the enumeration does not declare, beside a constant
// `const auto RAYTRACE_RADIANCE_FORMAT = UFLOAT_11_11_10;` of a name not declared where it stands (eevee's and
// gpencil's texture formats, 36 errors of Blender's check). A macro whose body is a name, in one of its definitions at
// least, and that a text names after `namespace` (`namespace NAME {`, `using namespace NAME;`) or, where it is no alias
// macro (an all-caps name: the conversion writes an alias, OpenTTD's `#define GetString OTTD_GetString`, out at each of
// its uses, after `::` too), after `::`, or before `::` where the body is a namespace's name: each use after `namespace` (an alias's `namespace a = NAME` too), before `::`
// (`NAME::Mutex`) and after `::`, in the code and in the bodies of other macros (gflags'
// `#define DECLARE_int32(name) DECLARE_VARIABLE(::GFLAGS_NAMESPACE::int32, I, name)`), is the body of the definition
// that the text reads there: by its own #define and #undef lines before it and those of the texts it includes (by their
// spellings: from the text's directory, or the one text whose path ends with it), as the #if groups around them say C++
// reads them (the include guard and `#if 1` always, `#if 0` never, another maybe: a definition there is none this
// reading decides, but `#ifndef NAME` `#define NAME body`, the body where the name is undefined). A text that no text
// includes reads every name undefined but the build's -D flags; a use of a namespace's name where the definition is
// unknown (a header whose includer defines the name) is the body of the macro's one definition, among the texts' and
// the -D flags, where it has one and no #if group may give it another; one of a name only after `::` stays the name
// there. One that the text reads undefined stays the name, as in C++ (Blender's `namespace theme` in resources.cc,
// beside overlay_shader_shared.hh's `#define theme uniform_buf` for its shaders alone, `#ifdef GPU_SHADER`); so does
// one of a definition that is no name, or of two. Returns how many uses it wrote out.
int writeOutNamespaceNameMacros(const std::vector<std::string*>& texts, const std::vector<std::filesystem::path>& paths)
{
  namespaceNameMacroNames.clear();
  // Each text's directives, the definitions of each name whose body is a name (and whether one is no name, or one that an
  // #if group may skip), and the names written after `namespace` and after `::`.
  std::vector<std::vector<NameMacroDirective>> directives(texts.size());
  std::map<std::string, std::set<std::string>> bodies;
  std::set<std::string> otherBodies, afterNamespace, afterScope, beforeScope;
  for (size_t t = 0; t < texts.size(); ++t)
  {
    const std::string& text = *texts[t];
    if (text.find("namespace") == std::string::npos && text.find('#') == std::string::npos && text.find("::") == std::string::npos)
      continue;
    // (the #if groups open at a line: the include guard, a group C++ always reads, one it never reads, one it may, and
    // each #ifndef's name; the first #if of the text, an #ifndef whose name the next directive defines, is the guard)
    enum class Group
    {
      Guard,
      Always,
      Never,
      Maybe
    };
    struct Open
    {
      Group group;
      std::string ifndef;
    };
    std::vector<Open> groups;
    bool firstIf = true;
    std::string guard; // (the first #if's #ifndef name, until the next directive)
    bool lineStart = true;
    bool namespaceBefore = false;
    // (whether the last token is the second ':' of `::`, and where a ':' token ends, if the last is one)
    bool scopeBefore = false;
    size_t colonEnd = std::string::npos;
    std::string wordBefore, qualifier; // (the last token where it is a word, and the one before a ':' right after it)
    CToken token;
    for (size_t i = 0; cppNextTextToken(text, i, lineStart, token);)
    {
      if (token.kind == CToken::Kind::Directive)
      {
        size_t end = token.begin;
        std::string line = cMacroLogicalLine(text, token.begin, end);
        size_t after = 0;
        std::string word = cDirectiveWord(line, after);
        std::string condition = after < line.size() ? cMacroCollapsed(cMacroWithoutComments(line.substr(after))) : std::string();
        std::string guardName = std::move(guard);
        guard.clear();
        if (word == "if" || word == "ifdef" || word == "ifndef")
        {
          Group group = word == "if" && condition == "0" ? Group::Never : word == "if" && condition == "1" ? Group::Always : Group::Maybe;
          groups.push_back({group, word == "ifndef" ? condition : std::string()});
          if (firstIf && word == "ifndef" && isPlainName(condition))
            guard = condition;
          firstIf = false;
          continue;
        }
        if (word == "else" || word == "elif" || word == "elifdef" || word == "elifndef")
        {
          if (!groups.empty())
          {
            Open& open = groups.back();
            open.ifndef.clear();
            open.group = open.group == Group::Always ? Group::Never
                         : word == "else" && open.group == Group::Never ? Group::Always
                                                                         : Group::Maybe;
          }
          continue;
        }
        if (word == "endif")
        {
          if (!groups.empty())
            groups.pop_back();
          continue;
        }
        // (a #define's text names names after `::` too: `#define DEFAULT_FORMAT gpu::TextureFormat::VARIANCE_FORMAT`; and
        // before it)
        if (word == "define")
          for (size_t c = line.find("::", after); c != std::string::npos; c = line.find("::", c + 2))
          {
            if (size_t n = line.find_first_not_of(" \t", c + 2); n != std::string::npos)
              if (std::string name = cMacroIdentifierAt(line, n); !name.empty())
                afterScope.insert(name);
            size_t start = c;
            while (start > 0 && (std::isalnum(static_cast<unsigned char>(line[start - 1])) || line[start - 1] == '_'))
              --start;
            if (start < c)
              beforeScope.insert(line.substr(start, c - start));
          }
        std::optional<NameMacroDirective> d = nameMacroDirective(line, token.begin);
        if (!d)
          continue;
        if (!guardName.empty() && d->kind == NameMacroDirective::Kind::Define && d->name == guardName && groups.size() == 1)
          groups.back().group = Group::Guard;
        for (size_t g = 0; g < groups.size(); ++g)
        {
          if (groups[g].group == Group::Never)
            d->reach = NameMacroDirective::Reach::Never;
          else if (groups[g].group == Group::Maybe && d->reach == NameMacroDirective::Reach::Always)
          {
            // (`#ifndef NAME` right around `#define NAME body`: the body where the name is undefined)
            if (g + 1 == groups.size() && d->kind == NameMacroDirective::Kind::Define && groups[g].ifndef == d->name)
              d->orDefault = true;
            else
              d->reach = NameMacroDirective::Reach::Maybe;
          }
        }
        if (d->reach == NameMacroDirective::Reach::Never)
          continue;
        if (d->kind == NameMacroDirective::Kind::Define)
        {
          if (d->body.empty())
            otherBodies.insert(d->name);
          else
          {
            bodies[d->name].insert(d->body);
            if (d->reach == NameMacroDirective::Reach::Maybe)
              otherBodies.insert(d->name);
          }
        }
        directives[t].push_back(std::move(*d));
        continue;
      }
      std::string word = token.kind == CToken::Kind::Word ? text.substr(token.begin, token.end - token.begin) : std::string();
      if (namespaceBefore && !word.empty())
        afterNamespace.insert(word);
      if (scopeBefore && !word.empty())
        afterScope.insert(word);
      namespaceBefore = word == "namespace";
      bool colon = token.kind == CToken::Kind::Punctuator && text[token.begin] == ':';
      scopeBefore = colon && colonEnd == token.begin;
      if (scopeBefore && !qualifier.empty())
        beforeScope.insert(qualifier);
      qualifier = colon && !scopeBefore ? wordBefore : std::string();
      wordBefore = word;
      colonEnd = colon && !scopeBefore ? token.end : std::string::npos;
    }
  }
  // (the build's -D flags, as the texts' definitions)
  for (const auto& [name, body] : convertPredefines)
    if (std::string collapsed = cMacroCollapsed(cMacroWithoutComments(body)); isPlainName(collapsed) && collapsed != name)
      bodies[name].insert(collapsed);
  // (one after `::` that is no alias macro, which the conversion writes out at every use, after `::` too: OpenTTD's
  // `#define GetString OTTD_GetString`. And one before `::` alone whose text is the name of a namespace: glog's `#define
  // GOOGLE_NAMESPACE google` in `GOOGLE_NAMESPACE::GLOG_ERROR`, until 2026-12-23 `const auto GOOGLE_NAMESPACE = google;`)
  std::set<std::string> candidates;
  for (const auto& [name, of] : bodies)
    if (afterNamespace.count(name) || (afterScope.count(name) && !isAliasMacro(name, *of.begin())) ||
        (beforeScope.count(name) && !isAliasMacro(name, *of.begin()) &&
         std::all_of(of.begin(), of.end(), [&](const std::string& body) { return afterNamespace.count(body) || body == "std"; })))
      candidates.insert(name);
  if (candidates.empty())
    return 0;
  // The texts by their paths, and by their file names, for the #include lines (includedTexts).
  std::map<std::string, size_t> byPath;
  std::map<std::string, std::vector<size_t>> byFileName;
  for (size_t t = 0; t < texts.size() && t < paths.size(); ++t)
  {
    byPath.emplace(paths[t].lexically_normal().generic_string(), t);
    byFileName[paths[t].filename().string()].push_back(t);
  }
  auto includedTexts = [&](size_t t, const NameMacroDirective& d) -> std::vector<size_t>
  {
    std::filesystem::path spelled = std::filesystem::path(d.name).lexically_normal();
    if (!d.angled && t < paths.size())
      if (auto found = byPath.find((paths[t].parent_path() / spelled).lexically_normal().generic_string()); found != byPath.end())
        return {found->second};
    std::vector<size_t> out;
    std::string suffix = "/" + spelled.generic_string();
    if (auto named = byFileName.find(spelled.filename().string()); named != byFileName.end())
      for (size_t k : named->second)
      {
        std::string path = paths[k].lexically_normal().generic_string();
        if (path.size() >= suffix.size() && path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0)
          out.push_back(k);
      }
    return out;
  };
  // (the texts that another text includes: a header, whose includer may define a name before it)
  std::vector<bool> included(texts.size());
  for (size_t t = 0; t < texts.size(); ++t)
    for (const NameMacroDirective& d : directives[t])
      if (d.kind == NameMacroDirective::Kind::Include)
        for (size_t k : includedTexts(t, d))
          if (k != t)
            included[k] = true;
  using States = std::map<std::string, NameMacroState>;
  // A definition after another: `into`, the name's in a state (null where a text's effects have none of it yet), and
  // what a directive or an included text leaves; maybe: the directive's #if group may skip it.
  auto compose = [](const NameMacroState* into, const NameMacroState& effect, bool maybe) -> NameMacroState
  {
    using Kind = NameMacroState::Kind;
    NameMacroState out = effect;
    if (effect.kind == Kind::DefinedWhereUndefined && into)
      out = into->kind == Kind::Undefined ? NameMacroState{Kind::Defined, effect.body} : *into;
    maybe = maybe || effect.kind == Kind::DefinedOrAsBefore;
    if (!maybe || (into && *into == out))
      return out;
    // (a group that defines the name as it is defined already changes nothing: OpenColorIO's SSE.h includes OpenColorIO.h,
    // whose OCIO_NAMESPACE its includers have, under `#if OCIO_USE_SSE2`; until 2026-12-22 the definition was not known after
    // it, and eight source files' `namespace OCIO_NAMESPACE` was to the conversion another than their headers')
    auto defines = [](const NameMacroState& s) { return s.kind == Kind::Defined || s.kind == Kind::DefinedOrAsBefore; };
    if (!defines(out) || (into && into->kind != Kind::Unknown && !(defines(*into) && into->body == out.body)))
      return {Kind::Other, std::string()};
    return into && into->kind == Kind::Defined ? *into : NameMacroState{Kind::DefinedOrAsBefore, out.body};
  };
  // What a text leaves of the candidates' definitions, read from its start to its end (effects, the names it changes),
  // with those of the texts it includes; one an include cycle reads again changes nothing there.
  std::map<size_t, States> effects;
  std::set<size_t> reading;
  std::function<void(size_t, size_t, States&)> apply;
  std::function<const States&(size_t)> effectOf = [&](size_t t) -> const States&
  {
    if (auto found = effects.find(t); found != effects.end())
      return found->second;
    static const States none;
    if (!reading.insert(t).second)
      return none;
    States state;
    apply(t, std::string::npos, state);
    reading.erase(t);
    return effects[t] = std::move(state);
  };
  // The definitions after a text's directives before offset `before`, from those in `state` (a later #define of a name
  // the text defines is the one, as in C++).
  apply = [&](size_t t, size_t before, States& state)
  {
    for (const NameMacroDirective& d : directives[t])
    {
      if (d.offset >= before)
        break;
      bool maybe = d.reach == NameMacroDirective::Reach::Maybe;
      if (d.kind == NameMacroDirective::Kind::Include)
      {
        std::vector<size_t> included = includedTexts(t, d);
        for (size_t k : included)
          for (const auto& [name, s] : effectOf(k))
          {
            auto found = state.find(name);
            state[name] = included.size() == 1 ? compose(found == state.end() ? nullptr : &found->second, s, maybe) : NameMacroState{};
          }
        continue;
      }
      if (!candidates.count(d.name))
        continue;
      auto found = state.find(d.name);
      NameMacroState next = d.kind == NameMacroDirective::Kind::Undef ? NameMacroState{NameMacroState::Kind::Undefined, std::string()}
                            : d.body.empty()                          ? NameMacroState{NameMacroState::Kind::Other, std::string()}
                            : d.orDefault ? NameMacroState{NameMacroState::Kind::DefinedWhereUndefined, d.body}
                                          : NameMacroState{NameMacroState::Kind::Defined, d.body};
      state[d.name] = compose(found == state.end() ? nullptr : &found->second, next, maybe);
    }
  };
  int written = 0;
  std::unordered_set<std::string_view> candidateNames(candidates.begin(), candidates.end());
  for (size_t t = 0; t < texts.size(); ++t)
  {
    std::string& text = *texts[t];
    // (a text that names none of them anywhere, by its words: one reading, whatever their number)
    bool names = false;
    for (size_t i = 0; i < text.size() && !names;)
    {
      if (!(std::isalpha(static_cast<unsigned char>(text[i])) || text[i] == '_'))
      {
        ++i;
        continue;
      }
      size_t start = i;
      while (i < text.size() && (std::isalnum(static_cast<unsigned char>(text[i])) || text[i] == '_'))
        ++i;
      names = candidateNames.count(std::string_view(text).substr(start, i - start)) != 0;
    }
    if (!names)
      continue;
    std::vector<std::pair<std::pair<size_t, size_t>, std::string>> uses;
    // The definition of name that the text reads at offset.
    auto definitionAt = [&](const std::string& name, size_t offset) -> NameMacroState
    {
      States state;
      if (auto flag = convertPredefines.find(name); flag != convertPredefines.end())
      {
        std::string collapsed = cMacroCollapsed(cMacroWithoutComments(flag->second));
        state[name] = isPlainName(collapsed) ? NameMacroState{NameMacroState::Kind::Defined, collapsed} : NameMacroState{NameMacroState::Kind::Other, std::string()};
      }
      else
        state[name] = {included[t] ? NameMacroState::Kind::Unknown : NameMacroState::Kind::Undefined, std::string()};
      apply(t, offset, state);
      NameMacroState s = state[name];
      if (s.kind == NameMacroState::Kind::DefinedWhereUndefined || s.kind == NameMacroState::Kind::DefinedOrAsBefore)
        s = {NameMacroState::Kind::Unknown, std::string()};
      // (a namespace's name only: one after `::` alone is written out where the text reads its definition)
      const std::set<std::string>& of = bodies[name];
      if (s.kind == NameMacroState::Kind::Unknown && of.size() == 1 && !otherBodies.count(name) &&
          (afterNamespace.count(name) || afterNamespace.count(*of.begin())))
        s = {NameMacroState::Kind::Defined, *of.begin()};
      return s;
    };
    // The uses in [from, to): `NAME::`, `::NAME` and `namespace NAME`, each written as the definition at offset `at` gives
    // it (the code's at the use, a macro body's at its #define line).
    std::function<void(size_t, size_t, std::optional<size_t>)> collect = [&](size_t from, size_t to, std::optional<size_t> at)
    {
      // (the last three tokens before this one: a word's text, or a punctuator's character; and where the last begins)
      std::string last[3];
      size_t lastBegin = 0;
      bool lineStart = !at.has_value();
      CToken token;
      for (size_t i = from; i < to && cppNextTextToken(text, i, lineStart, token) && token.begin < to;)
      {
        if (token.kind == CToken::Kind::Directive)
        {
          // (a #define's body, past its name and parameters)
          size_t end = token.begin;
          std::string line = cMacroLogicalLine(text, token.begin, end);
          size_t after = 0;
          if (cDirectiveWord(line, after) == "define")
          {
            size_t name = text.find("define", token.begin) + 6;
            name = text.find_first_not_of(" \t", name);
            size_t body = name;
            while (body < token.end && (std::isalnum(static_cast<unsigned char>(text[body])) || text[body] == '_'))
              ++body;
            if (body < token.end && text[body] == '(')
              body = std::min(token.end, text.find(')', body) + 1);
            if (body < token.end)
              collect(body, token.end, token.begin);
          }
          continue;
        }
        std::string spelled = text.substr(token.begin, token.end - token.begin);
        if (token.kind == CToken::Kind::Word && candidates.count(spelled))
        {
          size_t next = text.find_first_not_of(" \t", token.end);
          bool qualifier = next != std::string::npos && text.compare(next, 2, "::") == 0;
          bool named = last[0] == "namespace" || (last[0] == "=" && !last[1].empty() && isPlainName(last[1]) && last[2] == "namespace");
          bool member = last[0] == ":" && last[1] == ":" && lastBegin > 0 && text[lastBegin - 1] == ':';
          if (qualifier || named || member)
            if (NameMacroState s = definitionAt(spelled, at ? *at : token.begin); s.kind == NameMacroState::Kind::Defined)
              uses.push_back({{token.begin, token.end}, s.body});
        }
        last[2] = last[1];
        last[1] = last[0];
        last[0] = spelled;
        lastBegin = token.begin;
      }
    };
    collect(0, text.size(), std::nullopt);
    std::sort(uses.begin(), uses.end());
    for (auto it = uses.rbegin(); it != uses.rend(); ++it)
    {
      namespaceNameMacroNames.insert(text.substr(it->first.first, it->first.second - it->first.first));
      text.replace(it->first.first, it->first.second - it->first.first, it->second);
    }
    written += int(uses.size());
  }
  return written;
}

namespace
{
  // Whether a macro's body (collapsed, without comments) is the heads of statements one after another, each `for (...)`,
  // `if (...)`, `if constexpr (...)`, `while (...)`, `switch (...)` or the name of a macro of such heads (heads), and
  // nothing else: what the statement after a use of the macro is the body of (writeOutStatementHeadMacros).
  bool statementHeads(const std::string& body, const std::map<std::string, std::string>& heads)
  {
    size_t count = 0;
    for (size_t i = 0;;)
    {
      i = body.find_first_not_of(' ', i);
      if (i == std::string::npos)
        return count > 0;
      std::string word = cMacroIdentifierAt(body, i);
      if (word.empty())
        return false;
      i += word.size();
      ++count;
      if (heads.count(word))
        continue;
      if (word != "for" && word != "if" && word != "while" && word != "switch")
        return false;
      i = body.find_first_not_of(' ', i);
      if (word == "if" && i != std::string::npos && cMacroIdentifierAt(body, i) == "constexpr")
        i = body.find_first_not_of(' ', i + 9);
      if (i == std::string::npos || body[i] != '(')
        return false;
      int depth = 0;
      for (; i < body.size(); ++i)
        if (size_t end = cMacroLiteralEnd(body, i); end != i)
          i = end;
        else if (body[i] == '(')
          ++depth;
        else if (body[i] == ')' && --depth == 0)
          break;
      if (i++ >= body.size())
        return false;
    }
  }
}

// C++: the uses of the object-like macros that are the heads of a statement (Blender's particle_edit_utildefines.h:
// `#define LOOP_POINTS for (p = 0, point = edit->points; p < edit->totpoint; p++, point++)`, used as `LOOP_POINTS {
// ... }`, and `#define LOOP_VISIBLE_POINTS for (...) if (!(point->flag & PEP_HIDE))`; BKE_particle.h's LOOP_PARTICLES)
// written out in the texts before anything reads them, so that the conversion's parse reads the loops as C++ does: until
// 2026-12-08 such a name was a name to it, the parse lost at the `{` after it and at the statements of the block, and
// the declarations after them were no longer read in their namespace (a source file's static functions written private
// there, "private is for a file's top-level declarations"): 326 of the parse errors of Blender's conversion, in its
// particle files. A macro whose definitions all give it one body of such heads (statementHeads), the heads of such a
// macro among them; not one a text #undefs or defines function-like, nor a definition for C alone (cplusplusBranch). Each
// use in code is written out, its text one line, the heads of the macros it names written out too, as the preprocessor
// rescans it. Returns how many uses it wrote out.
int writeOutStatementHeadMacros(const std::vector<std::string*>& texts)
{
  std::map<std::string, std::set<std::string>> bodies;
  std::set<std::string> excluded;
  for (const std::string* text : texts)
  {
    if (text->find("define") == std::string::npos)
      continue;
    bool lineStart = true;
    CToken token;
    std::vector<int> branches; // (the conditional directives open at the line, cplusplusBranch)
    for (size_t i = 0; cppNextTextToken(*text, i, lineStart, token);)
    {
      if (token.kind != CToken::Kind::Directive)
        continue;
      size_t end = token.begin, after = 0;
      std::string line = cMacroLogicalLine(*text, token.begin, end);
      std::string word = cDirectiveWord(line, after);
      if (word == "if" || word == "ifdef" || word == "ifndef")
        branches.push_back(cplusplusBranch(word, line.substr(after)));
      else if ((word == "else" || word == "elif") && !branches.empty())
        branches.back() = branches.back() == 1 ? -1 : word == "else" ? -branches.back() : 0;
      else if (word == "endif" && !branches.empty())
        branches.pop_back();
      if ((word != "define" && word != "undef") || std::find(branches.begin(), branches.end(), -1) != branches.end())
        continue;
      size_t k = line.find_first_not_of(' ', after);
      std::string name = k == std::string::npos ? std::string() : cMacroIdentifierAt(line, k);
      if (name.empty())
        continue;
      if (word == "undef" || (k + name.size() < line.size() && line[k + name.size()] == '('))
        excluded.insert(name);
      else
        bodies[name].insert(cMacroCollapsed(cMacroWithoutComments(line.substr(k + name.size()))));
    }
  }
  std::map<std::string, std::string> heads; // (each macro of heads and its body)
  for (bool added = true; added;)
  {
    added = false;
    for (const auto& [name, of] : bodies)
      if (!heads.count(name) && of.size() == 1 && !excluded.count(name) && statementHeads(*of.begin(), heads))
      {
        heads[name] = *of.begin();
        added = true;
      }
  }
  if (heads.empty())
    return 0;
  // (a body with the names of the macros of heads in it written out: each was added before the macros that name it, so
  // the text ends)
  std::function<std::string(const std::string&)> writtenOut = [&](const std::string& body)
  {
    std::string out;
    size_t from = 0;
    bool lineStart = false;
    CToken token;
    for (size_t i = 0; cppNextTextToken(body, i, lineStart, token);)
      if (auto head = token.kind == CToken::Kind::Word ? heads.find(body.substr(token.begin, token.end - token.begin))
                                                       : heads.end();
          head != heads.end())
      {
        out += body.substr(from, token.begin - from) + writtenOut(head->second);
        from = token.end;
      }
    return out + body.substr(from);
  };
  int written = 0;
  for (std::string* text : texts)
  {
    bool any = false;
    for (const auto& [name, body] : heads)
      if ((any = text->find(name) != std::string::npos))
        break;
    if (!any)
      continue;
    std::vector<std::pair<std::pair<size_t, size_t>, std::string>> uses;
    bool lineStart = true;
    CToken token;
    for (size_t i = 0; cppNextTextToken(*text, i, lineStart, token);)
      if (token.kind == CToken::Kind::Word)
        if (auto head = heads.find(text->substr(token.begin, token.end - token.begin)); head != heads.end())
          uses.push_back({{token.begin, token.end}, writtenOut(head->second)});
    for (auto it = uses.rbegin(); it != uses.rend(); ++it)
      text->replace(it->first.first, it->first.second - it->first.first, it->second);
    written += int(uses.size());
  }
  return written;
}

namespace
{
  // An #include line of a C++ text and the namespaces open around it as the text reads (namespacedIncludes): the header
  // as written and whether it is written <header>; the namespaces' names, outermost first (an inline one's after
  // `inline `); not known (known false) in a function's or a class's braces, in an unnamed namespace, in a linkage
  // block inside a namespace, or in a text whose braces do not add up, each #if group's branches leaving them alike.
  // cLinkage: whether the innermost linkage block around it, in whatever namespaces, is `extern "C" {`; none without one.
  struct NamespacedInclude
  {
    std::string name;
    bool angled = false;
    std::vector<std::string> namespaces;
    bool known = true;
    std::optional<bool> cLinkage;
  };

  std::vector<NamespacedInclude> namespacedIncludes(const std::string& text)
  {
    // (the braces open: a namespace's, with its names, a linkage block's, `extern "C" {`, with its literal, another
    // block's, an unnamed namespace's)
    enum class Brace
    {
      Namespace,
      Linkage,
      Block,
      Unnamed
    };
    struct Open
    {
      Brace brace = Brace::Block;
      std::vector<std::string> names;
      bool operator==(const Open&) const = default;
    };
    struct Group
    {
      std::vector<Open> atIf;
      std::optional<std::vector<Open>> firstBranch; // (the braces where its first branch ends)
    };
    std::vector<Open> open;
    std::vector<Group> groups;
    std::vector<NamespacedInclude> includes;
    bool balanced = true;
    bool namespaceNext = false, inlineNext = false, previousInline = false;
    std::vector<std::string> names; // (a namespace's, read after `namespace`)
    int externNext = 0;             // (`extern` read, 1, and its string literal, 2)
    std::string linkage;            // (that literal)
    bool lineStart = true;
    CToken token;
    for (size_t i = 0; cppNextTextToken(text, i, lineStart, token);)
    {
      if (token.kind == CToken::Kind::Directive)
      {
        size_t end = token.begin, after = 0;
        std::string line = cMacroLogicalLine(text, token.begin, end);
        std::string word = cDirectiveWord(line, after);
        if (word == "if" || word == "ifdef" || word == "ifndef")
          groups.push_back({open, std::nullopt});
        else if ((word == "elif" || word == "else" || word == "elifdef" || word == "elifndef") && !groups.empty())
        {
          Group& group = groups.back();
          if (!group.firstBranch)
            group.firstBranch = open;
          else if (*group.firstBranch != open)
            balanced = false;
          open = group.atIf;
        }
        else if (word == "endif" && !groups.empty())
        {
          if (const std::optional<std::vector<Open>>& first = groups.back().firstBranch)
          {
            if (*first != open)
              balanced = false;
            open = *first;
          }
          groups.pop_back();
        }
        else if (word == "include" || word == "include_next" || word == "import")
        {
          size_t start = line.find_first_not_of(' ', after);
          size_t close = start == std::string::npos || (line[start] != '"' && line[start] != '<')
                           ? std::string::npos
                           : line.find(line[start] == '<' ? '>' : '"', start + 1);
          if (close != std::string::npos)
          {
            NamespacedInclude include;
            include.name = line.substr(start + 1, close - start - 1);
            include.angled = line[start] == '<';
            for (const Open& o : open)
              if (o.brace == Brace::Namespace)
                include.namespaces.insert(include.namespaces.end(), o.names.begin(), o.names.end());
              else if (o.brace == Brace::Linkage)
                include.cLinkage = o.names.front() == "\"C\"";
              else
                include.known = false;
            if (!include.known)
              include.cLinkage = false;
            else if (include.cLinkage && !include.namespaces.empty())
              include.known = false;
            includes.push_back(std::move(include));
          }
        }
        continue;
      }
      char c = text[token.begin];
      std::string word = token.kind == CToken::Kind::Word ? text.substr(token.begin, token.end - token.begin) : std::string();
      if (namespaceNext && c == '{')
      {
        open.push_back({names.empty() ? Brace::Unnamed : Brace::Namespace, names});
        namespaceNext = false;
        externNext = 0;
        previousInline = false;
        continue;
      }
      if (namespaceNext && !word.empty())
      {
        // (`namespace a::b {`, C++20's `namespace a::inline b {`)
        if (word == "inline")
          inlineNext = true;
        else
        {
          names.push_back(inlineNext ? "inline " + word : word);
          inlineNext = false;
        }
        continue;
      }
      if (namespaceNext && c == ':')
        continue;
      namespaceNext = false; // (an alias's `=`, `using namespace x;`, an attribute: no namespace's block)
      if (word == "namespace")
      {
        namespaceNext = true;
        names.clear();
        inlineNext = previousInline;
      }
      previousInline = word == "inline";
      if (word == "extern")
        externNext = 1;
      else if (externNext == 1 && token.kind == CToken::Kind::Literal)
      {
        externNext = 2;
        linkage = text.substr(token.begin, token.end - token.begin);
      }
      else if (c == '{')
      {
        if (externNext == 2)
          open.push_back({Brace::Linkage, {linkage}});
        else
          open.push_back({Brace::Block, {}});
        externNext = 0;
      }
      else
      {
        externNext = 0;
        if (c == '}')
        {
          if (open.empty())
            balanced = false;
          else
            open.pop_back();
        }
      }
    }
    if (!balanced || !open.empty() || !groups.empty())
      for (NamespacedInclude& include : includes)
      {
        include.known = false;
        include.cLinkage = false;
      }
    return includes;
  }

  // Where a header's text holds its code: after its include guard's #define (an `#ifndef G` or `#if !defined(G)`
  // first, its next directive `#define G`, its #endif the text's last, only comments after it) and its `#pragma once`
  // where that comes first, to the guard's #endif or the text's end; the offsets of the lines' starts (from, to).
  std::pair<size_t, size_t> headerCodeLines(const std::string& text)
  {
    std::vector<CToken> tokens;
    bool lineStart = true;
    CToken token;
    for (size_t i = 0; cppNextTextToken(text, i, lineStart, token);)
      tokens.push_back(token);
    auto lineAfter = [&](const CToken& directive)
    {
      size_t end = directive.begin;
      cMacroLogicalLine(text, directive.begin, end);
      return end < text.size() ? end + 1 : text.size();
    };
    auto directiveWord = [&](const CToken& directive, std::string& rest)
    {
      size_t end = directive.begin, after = 0;
      std::string line = cMacroLogicalLine(text, directive.begin, end);
      std::string word = cDirectiveWord(line, after);
      rest = cMacroCollapsed(cMacroWithoutComments(line.substr(after)));
      while (!rest.empty() && rest.front() == ' ')
        rest.erase(rest.begin());
      while (!rest.empty() && rest.back() == ' ')
        rest.pop_back();
      return word;
    };
    std::string rest;
    size_t first = 0; // (the guard's #if: after a `#pragma once` that comes first)
    size_t whole = 0; // (where the code starts without a guard: after that `#pragma once`)
    if (!tokens.empty() && tokens[0].kind == CToken::Kind::Directive && directiveWord(tokens[0], rest) == "pragma" && rest == "once")
    {
      first = 1;
      whole = lineAfter(tokens[0]);
    }
    if (tokens.size() <= first || tokens[first].kind != CToken::Kind::Directive)
      return {whole, text.size()};
    std::string word = directiveWord(tokens[first], rest);
    std::string guard;
    if (word == "ifndef")
      guard = rest;
    else if (word == "if" && rest.rfind("!defined", 0) == 0)
    {
      guard = rest.substr(8);
      guard.erase(std::remove_if(guard.begin(), guard.end(), [](char ch) { return ch == '(' || ch == ')' || ch == ' '; }), guard.end());
    }
    std::string defined;
    if (guard.empty() || tokens.size() < first + 3 || tokens[first + 1].kind != CToken::Kind::Directive ||
        directiveWord(tokens[first + 1], defined) != "define" || cMacroIdentifierAt(defined, 0) != guard ||
        tokens.back().kind != CToken::Kind::Directive || directiveWord(tokens.back(), rest) != "endif")
      return {whole, text.size()};
    int depth = 0;
    for (size_t k = first; k < tokens.size(); ++k)
      if (tokens[k].kind == CToken::Kind::Directive)
      {
        std::string w = directiveWord(tokens[k], rest);
        depth += w == "if" || w == "ifdef" || w == "ifndef" ? 1 : w == "endif" ? -1 : 0;
        if (depth == 0 && k + 1 < tokens.size())
          return {whole, text.size()}; // (the guard's #if ends before the text does)
      }
    size_t endifLine = text.rfind('\n', tokens.back().begin);
    return {lineAfter(tokens[first + 1]), endifLine == std::string::npos ? 0 : endifLine + 1};
  }
}

// C++: the headers that every #include line of them reads inside one namespace (glog's log_severity.h and vlog_is_on.h,
// which logging.h and raw_logging.h include inside `namespace google {`, vlog_is_on.h including log_severity.h in turn),
// written inside that namespace in their texts before anything reads them, so that the conversion declares their names
// in the namespace where C++ declares them: until 2026-12-14 they were global, `google::GLOG_ERROR` "not declared" in
// Blender's libmv (21 errors of its check, 35 in all). An #include line's namespace is the one its text has open there
// (namespacedIncludes), inside the namespace of its text where that is such a header too; a header is written inside one
// where each of its #include lines in the texts, one at least, has that one: not where one is at the top level of a text
// that no text includes, or not known (namespacedIncludes), or names the header ambiguously (by its spelling, from its
// text's directory, or the one text whose path ends with it; a line that names several texts is each one's, not known).
// The namespace opens on a line of its own where the header's code starts (after its include guard's #define or its
// `#pragma once`) and closes on one where the code ends (before its guard's #endif).
// So too the headers that every #include line of them reads inside a linkage block, `extern "C" {`, whatever namespaces are
// around it: a C library's that knows nothing of C++, curve_fit_nd.h, whose functions were kpp's by their names until
// 2026-12-23, "used, but no definition of it was found". Returns how many headers it wrote so.
int writeHeadersInTheirIncludersBlocks(const std::vector<std::filesystem::path>& paths, const std::vector<std::string*>& texts)
{
  size_t count = texts.size();
  // (the texts' #include lines: first those of the texts that name a namespace or C's linkage, and the others' only where
  // one of those is inside one)
  std::vector<std::vector<NamespacedInclude>> includes(count);
  auto mayOpenBlocks = [&](size_t k) { return texts[k]->find("namespace") != std::string::npos || texts[k]->find("\"C\"") != std::string::npos; };
  bool anyInside = false;
  for (size_t k = 0; k < count; ++k)
    if (mayOpenBlocks(k) && texts[k]->find("include") != std::string::npos)
    {
      includes[k] = namespacedIncludes(*texts[k]);
      for (const NamespacedInclude& include : includes[k])
        anyInside = anyInside || !include.namespaces.empty() || include.cLinkage.value_or(false);
    }
  if (!anyInside)
    return 0;
  for (size_t k = 0; k < count; ++k)
    if (!mayOpenBlocks(k) && (texts[k]->find("include") != std::string::npos || texts[k]->find("import") != std::string::npos))
      includes[k] = namespacedIncludes(*texts[k]);
  // (each #include line's texts: from its text's directory, else those whose path ends with it)
  std::map<std::string, size_t> byKey;
  std::map<std::string, std::vector<size_t>> byName;
  std::vector<std::string> keys(count);
  for (size_t k = 0; k < count; ++k)
  {
    keys[k] = pathKeyOf(paths[k]);
    byKey[keys[k]] = k;
    std::string name = paths[k].filename().generic_string();
    for (char& c : name)
      c = (char)tolower((unsigned char)c);
    byName[name].push_back(k);
  }
  struct Site
  {
    size_t includer;
    const NamespacedInclude* include;
    bool named; // (the line names this text alone)
  };
  std::vector<std::vector<Site>> sites(count);
  for (size_t k = 0; k < count; ++k)
    for (const NamespacedInclude& include : includes[k])
    {
      if (!include.angled)
        if (auto own = byKey.find(pathKeyOf(paths[k].parent_path() / include.name)); own != byKey.end())
        {
          if (own->second != k)
            sites[own->second].push_back({k, &include, true});
          continue;
        }
      std::string spelled = std::filesystem::path(include.name).lexically_normal().generic_string();
      for (char& c : spelled)
        c = (char)tolower((unsigned char)c);
      if (spelled.find("..") != std::string::npos)
        continue;
      auto named = byName.find(std::filesystem::path(spelled).filename().generic_string());
      if (named == byName.end())
        continue;
      std::vector<size_t> found;
      for (size_t j : named->second)
        if (keys[j].size() > spelled.size() && keys[j].compare(keys[j].size() - spelled.size(), spelled.size(), spelled) == 0 &&
            keys[j][keys[j].size() - spelled.size() - 1] == '/')
          found.push_back(j);
      for (size_t j : found)
        if (j != k)
          sites[j].push_back({k, &include, found.size() == 1});
    }
  // (each text's namespace, as its #include lines give it: none where no text includes it; not known, nullopt, where
  // they differ or one is not known, or where an include cycle reaches it again)
  std::vector<int> state(count, 0); // (0 not yet, 1 being found, 2 found)
  std::vector<std::optional<std::vector<std::string>>> namespaceOf(count);
  std::function<const std::optional<std::vector<std::string>>&(size_t)> find = [&](size_t h) -> const std::optional<std::vector<std::string>>&
  {
    if (state[h] == 2)
      return namespaceOf[h];
    if (state[h] == 1)
    {
      static const std::optional<std::vector<std::string>> cycle;
      return cycle;
    }
    state[h] = 1;
    std::optional<std::vector<std::string>> found = std::vector<std::string>();
    bool first = true;
    for (const Site& site : sites[h])
    {
      if (!site.named || !site.include->known)
      {
        found.reset();
        break;
      }
      const std::optional<std::vector<std::string>>& around = find(site.includer);
      if (!around)
      {
        found.reset();
        break;
      }
      std::vector<std::string> here = *around;
      here.insert(here.end(), site.include->namespaces.begin(), site.include->namespaces.end());
      if (first)
        found = std::move(here);
      else if (*found != here)
      {
        found.reset();
        break;
      }
      first = false;
    }
    namespaceOf[h] = std::move(found);
    state[h] = 2;
    return namespaceOf[h];
  };
  // (and whether every #include line of a text gives it C's linkage: not where no text includes it, or an include cycle
  // reaches it again)
  std::vector<std::optional<bool>> linkageOf(count);
  std::function<bool(size_t)> cLinkage = [&](size_t h)
  {
    if (linkageOf[h])
      return *linkageOf[h];
    linkageOf[h] = false;
    linkageOf[h] = !sites[h].empty() && std::all_of(sites[h].begin(), sites[h].end(), [&](const Site& site)
    {
      return site.named && (site.include->cLinkage ? *site.include->cLinkage : cLinkage(site.includer));
    });
    return *linkageOf[h];
  };
  int written = 0;
  for (size_t h = 0; h < count; ++h)
  {
    if (sites[h].empty())
      continue;
    const std::optional<std::vector<std::string>>& names = find(h);
    const bool linkage = cLinkage(h);
    if (!linkage && (!names || names->empty()))
      continue;
    std::string& text = *texts[h];
    std::string lineEnd = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
    std::string opening, closing, of;
    if (names)
      for (const std::string& name : *names)
      {
        opening += (opening.empty() ? "" : " ") + std::string(name.rfind("inline ", 0) == 0 ? "inline namespace " + name.substr(7) : "namespace " + name) + " {";
        closing += closing.empty() ? "}" : " }";
        of += (of.empty() ? "namespace " : "::") + (name.rfind("inline ", 0) == 0 ? name.substr(7) : name);
      }
    if (linkage)
    {
      opening += std::string(opening.empty() ? "" : " ") + "extern \"C\" {";
      closing += closing.empty() ? "}" : " }";
      of = "extern \"C\"" + (of.empty() ? of : ", " + of);
    }
    auto [from, to] = headerCodeLines(text);
    std::string closeLine = closing + "  // " + of + lineEnd;
    if (to > 0 && to == text.size() && text[to - 1] != '\n')
      closeLine = lineEnd + closeLine;
    text.insert(to, closeLine);
    text.insert(from, opening + lineEnd);
    ++written;
  }
  return written;
}

namespace
{
  // The braces of a macro's text (collapsed, without comments), outside its literals: 1 for each `{` and -1 for each `}`.
  std::vector<int> bracesOf(const std::string& body)
  {
    std::vector<int> braces;
    for (size_t i = 0; i < body.size(); ++i)
      if (size_t end = cMacroLiteralEnd(body, i); end != i)
        i = end;
      else if (body[i] == '{' || body[i] == '}')
        braces.push_back(body[i] == '{' ? 1 : -1);
    return braces;
  }

  // How far the braces of a macro's text (collapsed, without comments) leave it from balanced: its `{` less its `}`, and
  // whether a `}` closes more than the text opened before it (outside its literals).
  std::pair<int, bool> macroBraces(const std::string& body)
  {
    int depth = 0;
    bool closesOutside = false;
    for (int brace : bracesOf(body))
      closesOutside |= (depth += brace) < 0;
    return {depth, closesOutside};
  }

  // Whether a macro's text (collapsed, without comments) is clang's or GCC's diagnostic pragma operators alone, one or
  // more: `_Pragma("clang diagnostic push")`, json.hpp's JSON_HEDLEY_DIAGNOSTIC_PUSH on Linux, which say nothing of the
  // code but which warnings the compiler gives.
  bool diagnosticPragmasOnly(const std::string& text)
  {
    bool lineStart = false, any = false;
    CToken token;
    for (size_t i = 0; cppNextTextToken(text, i, lineStart, token);)
    {
      if (token.kind != CToken::Kind::Word || text.compare(token.begin, token.end - token.begin, "_Pragma") != 0 ||
          !cppNextTextToken(text, i, lineStart, token) || text[token.begin] != '(' || !cppNextTextToken(text, i, lineStart, token) ||
          token.kind != CToken::Kind::Literal || !(text.compare(token.begin, 18, "\"clang diagnostic ") == 0 ||
                                                   text.compare(token.begin, 16, "\"GCC diagnostic ") == 0) ||
          !cppNextTextToken(text, i, lineStart, token) || text[token.begin] != ')')
        return false;
      any = true;
    }
    return any;
  }

  // Whether a macro's text (collapsed, without comments) is the head of a catch clause, `catch(exception)`: json.hpp's
  // JSON_CATCH and JSON_INTERNAL_CATCH where the build has exceptions, after a try block that its JSON_TRY, `try`, opens.
  bool catchHead(const std::string& text)
  {
    size_t open = text.compare(0, 5, "catch") == 0 ? text.find_first_not_of(' ', 5) : std::string::npos;
    if (open == std::string::npos || text[open] != '(')
      return false;
    int depth = 0;
    for (size_t i = open; i < text.size(); ++i)
      if (size_t end = cMacroLiteralEnd(text, i); end != i)
        i = end;
      else if (text[i] == '(')
        ++depth;
      else if (text[i] == ')' && --depth == 0)
        return i + 1 == text.size();
    return false;
  }

  // Whether a function-like macro's text (collapsed, without comments) is what C++ reads as the end of the words before
  // it, which no expression or declaration starts with: a requires clause (oneTBB's `#define __TBB_requires(...) requires
  // __VA_ARGS__` where the compiler has concepts, after a template's head), or a text that starts with `,` or `=` (its
  // `#define __TBB_FLOW_GRAPH_METAINFO_ARG(metainfo) , metainfo`, one parameter or argument more where a preview is on,
  // and `#define RML_PURE(T) = 0;`, a pure virtual function's specifier, after its parameters).
  bool macroContinuation(const std::string& text)
  {
    return (text.compare(0, 8, "requires") == 0 && (text.size() == 8 || !isIdentChar(text[8]))) ||
           (!text.empty() && (text[0] == ',' || text[0] == '='));
  }

  // Whether a macro's text (collapsed, without comments) is a template's head alone, `template<...>`: json.hpp's
  // NLOHMANN_BASIC_JSON_TPL_DECLARATION, basic_json's eleven parameters, before the functions of a basic_json.
  bool templateHead(const std::string& text)
  {
    size_t open = text.compare(0, 8, "template") == 0 ? text.find_first_not_of(' ', 8) : std::string::npos;
    if (open == std::string::npos || text[open] != '<')
      return false;
    int angles = 0, parentheses = 0;
    for (size_t i = open; i < text.size(); ++i)
      if (size_t end = cMacroLiteralEnd(text, i); end != i)
        i = end;
      else if (text[i] == '(')
        ++parentheses;
      else if (text[i] == ')')
        --parentheses;
      else if (text[i] == '<' && parentheses == 0)
        ++angles;
      else if (text[i] == '>' && parentheses == 0 && --angles == 0)
        return i + 1 == text.size();
    return false;
  }

  // The tokens of a macro's text (collapsed, without comments), each as written.
  std::vector<std::string> macroTextTokens(const std::string& text)
  {
    std::vector<std::string> tokens;
    bool lineStart = false;
    CToken token;
    for (size_t i = 0; cppNextTextToken(text, i, lineStart, token);)
      tokens.push_back(text.substr(token.begin, token.end - token.begin));
    return tokens;
  }

  // Whether a macro's text (collapsed, without comments) is statements, as a use of it with no `;` after it stands among
  // other statements (cppBraceMacrosWrittenOut): it ends with a `;` or a `}`, and starts with a brace, a `;` or a
  // statement's keyword, or has a `;` outside parentheses and brackets (declarations and expression statements); its
  // braces need not balance, as a macro's that opens loops another closes. Bullet's btDbvt.h, `#define DBVT_CHECKTYPE
  // static const ICollide& typechecker = *(T*)1; (void)typechecker;` where it is a template (nothing elsewhere);
  // Blender's lineart_cpu.cc, `#define REMOVE_TRIANGLE_EDGE if (tri_adj->e[0]) { ... } if (tri_adj->e[1]) { ... } ...`.
  bool statementsText(const std::string& text)
  {
    std::vector<std::string> tokens = macroTextTokens(text);
    if (tokens.empty() || (tokens.back() != ";" && tokens.back() != "}"))
      return false;
    static const std::set<std::string> starts = {"{", "}", ";", "if", "for", "while", "switch", "do", "return", "break",
                                                 "continue", "goto", "try"};
    if (starts.count(tokens.front()))
      return true;
    int depth = 0;
    for (size_t k = 0; k + 1 < tokens.size(); ++k)
      if (tokens[k] == "(" || tokens[k] == "[")
        ++depth;
      else if (tokens[k] == ")" || tokens[k] == "]")
        --depth;
      else if (tokens[k] == ";" && depth == 0)
        return true;
    return false;
  }

  // Whether a macro's text (collapsed, without comments) is items of an initializer that carry their own comma, a `,` last
  // outside brackets and braces, its braces balanced and no `;` among them: Blender's rna_space.cc, `#define
  // V3D_S3D_CAMERA_LEFT {STEREO_LEFT_ID, "LEFT", ICON_RESTRICT_RENDER_OFF, "Left", ""},`, used as `{ V3D_S3D_CAMERA_LEFT
  // V3D_S3D_CAMERA_RIGHT V3D_S3D_CAMERA_S3D{0, nullptr, 0, nullptr, nullptr}, }` (cppBraceMacrosWrittenOut).
  bool initializerItemsText(const std::string& text)
  {
    std::vector<std::string> tokens = macroTextTokens(text);
    if (tokens.size() < 2 || tokens.back() != ",")
      return false;
    int depth = 0;
    for (const std::string& token : tokens)
      if (token == "(" || token == "[" || token == "{")
        ++depth;
      else if ((token == ")" || token == "]" || token == "}") && --depth < 0)
        return false;
      else if (token == ";")
        return false;
    return depth == 0;
  }

  // From tokens[k], GCC's attributes, `__attribute__((...))`, read past; false where one does not close.
  bool pastAttributes(const std::vector<std::string>& tokens, size_t& k)
  {
    while (k < tokens.size() && tokens[k] == "__attribute__")
    {
      if (++k >= tokens.size() || tokens[k] != "(")
        return false;
      for (int depth = 0; k < tokens.size(); ++k)
        if (tokens[k] == "(")
          ++depth;
        else if (tokens[k] == ")" && --depth == 0)
          break;
      if (k++ >= tokens.size())
        return false;
    }
    return true;
  }

  // Whether a function-like macro's text (collapsed, without comments; `parameters`, its parameters) is the name of
  // something declared, written before its parameters where it names a function: words pasted with `##`, a parameter
  // among them (Cycles' `#define BVH_NAME_JOIN(x, y) x##_##y`), a parameter alone, or a call of a macro of `known`, such
  // macros (`#define BVH_FUNCTION_FULL_NAME(prefix) BVH_NAME_EVAL(prefix, BVH_FUNCTION_NAME)`); in parentheses too, after a
  // `*` there (a pointer to a function: wayland_dynload's `#define WL_DYN_FN(a) (*a)`), and with GCC's attributes before
  // it (Blender's `#define UNUSED_FUNCTION(x) __attribute__((__unused__)) UNUSED_##x`) (cppBraceMacroNames).
  bool declaratorNameMacro(const std::string& text, const std::vector<std::string>& parameters, const std::set<std::string>& known)
  {
    std::vector<std::string> tokens = macroTextTokens(text);
    auto word = [&](size_t k) { return k < tokens.size() && (isalpha((unsigned char)tokens[k][0]) || tokens[k][0] == '_'); };
    size_t k = 0;
    if (!pastAttributes(tokens, k))
      return false;
    bool parenthesized = k < tokens.size() && tokens[k] == "(";
    if (parenthesized && ++k < tokens.size() && tokens[k] == "*")
      ++k;
    if (word(k) && known.count(tokens[k]) && k + 1 < tokens.size() && tokens[k + 1] == "(")
    {
      ++k;
      for (int depth = 0; k < tokens.size(); ++k)
        if (tokens[k] == "(")
          ++depth;
        else if (tokens[k] == ")" && --depth == 0)
          break;
      if (k++ >= tokens.size())
        return false;
    }
    else
    {
      bool named = false;
      for (bool first = true;; first = false)
      {
        if (!word(k) && (first || k >= tokens.size() || !isdigit((unsigned char)tokens[k][0])))
          return false;
        named = named || std::find(parameters.begin(), parameters.end(), tokens[k]) != parameters.end();
        if (++k + 1 >= tokens.size() || tokens[k] != "#" || tokens[k + 1] != "#")
          break;
        k += 2;
      }
      if (!named)
        return false;
    }
    if (parenthesized && (k >= tokens.size() || tokens[k++] != ")"))
      return false;
    return k == tokens.size();
  }

  // The function-like macros of a declared name in each of their definitions (declaratorNameMacro) among those given
  // (each one's definitions: its parameters and its text), but the names of `other`, a call of one of them counting as
  // such a name: of the program's files (cppBraceMacroNames) and of its system headers (SourceConfiguration's braceMacros).
  std::set<std::string> declaratorNameMacros(const std::map<std::string, std::set<std::pair<std::vector<std::string>, std::string>>>& definitions,
                                             const std::set<std::string>& other)
  {
    std::set<std::string> declarators;
    for (bool more = true; more;)
    {
      more = false;
      for (const auto& [name, of] : definitions)
        if (!declarators.count(name) && !other.count(name) &&
            std::all_of(of.begin(), of.end(), [&](const auto& definition)
                        { return declaratorNameMacro(definition.second, definition.first, declarators); }))
        {
          declarators.insert(name);
          more = true;
        }
    }
    return declarators;
  }

  // A use of such a macro (declaratorNameMacro), written out (Preprocessed::BraceUse's text), where it is a name: in
  // parentheses too, after a `*` there, and with GCC's attributes before it; its tokens with a space only between two
  // words and after a `)` before one (`(*wl_display_connect)`). Empty for another text, and for one the preprocessor
  // writes with its own line or count (__LINE__, __COUNTER__), which a written-out use leaves a name.
  std::string declaratorNameText(const std::string& text)
  {
    if (text.find("__LINE__") != std::string::npos || text.find("__COUNTER__") != std::string::npos)
      return std::string();
    std::vector<std::string> tokens = macroTextTokens(text);
    auto word = [&](size_t k) { return isalpha((unsigned char)tokens[k][0]) || tokens[k][0] == '_' || isdigit((unsigned char)tokens[k][0]); };
    size_t k = 0;
    if (!pastAttributes(tokens, k))
      return std::string();
    bool parenthesized = k < tokens.size() && tokens[k] == "(";
    if (parenthesized && ++k < tokens.size() && tokens[k] == "*")
      ++k;
    if (k >= tokens.size() || isdigit((unsigned char)tokens[k][0]) || !word(k) || tokens[k] == "__attribute__")
      return std::string();
    ++k;
    if ((parenthesized && (k >= tokens.size() || tokens[k++] != ")")) || k != tokens.size())
      return std::string();
    std::string written;
    for (size_t i = 0; i < tokens.size(); ++i)
    {
      if (i > 0 && word(i) && (word(i - 1) || tokens[i - 1] == ")"))
        written += ' ';
      written += tokens[i];
    }
    return written;
  }

  // The text C has at a use of a function-like macro (use.text) whose arguments go on over lines (lineBreaks, the use's),
  // to be written out on its first line: the arguments as the file writes them, their line breaks and comments with them,
  // where the text has them as they are, one after another (oneTBB's `requires __VA_ARGS__`), and lineBreaks less the
  // ones so written.
  std::string argumentsAsWritten(const std::string& configured, std::string_view text, size_t name, const Preprocessed::BraceUse& use,
                                 size_t& lineBreaks)
  {
    size_t open = configured.find_first_not_of(" \t", name);
    if (lineBreaks == 0 || open == std::string::npos || configured[open] != '(' || open + 2 > use.end)
      return use.text;
    std::string arguments = configured.substr(open + 1, use.end - 1 - (open + 1));
    std::vector<CToken> argumentTokens, writtenTokens;
    bool lineStart = false;
    CToken token;
    for (size_t i = 0; cppNextTextToken(arguments, i, lineStart, token);)
      argumentTokens.push_back(token);
    for (size_t i = 0; cppNextTextToken(use.text, i, lineStart, token);)
      writtenTokens.push_back(token);
    for (size_t p = 0; !argumentTokens.empty() && p + argumentTokens.size() <= writtenTokens.size(); ++p)
    {
      size_t k = 0;
      while (k < argumentTokens.size() &&
             arguments.compare(argumentTokens[k].begin, argumentTokens[k].end - argumentTokens[k].begin, use.text, writtenTokens[p + k].begin,
                               writtenTokens[p + k].end - writtenTokens[p + k].begin) == 0)
        ++k;
      if (k < argumentTokens.size())
        continue;
      size_t from = argumentTokens.front().begin, to = argumentTokens.back().end;
      lineBreaks -= size_t(std::count(arguments.begin() + from, arguments.begin() + to, '\n'));
      return use.text.substr(0, writtenTokens[p].begin) + std::string(text.substr(open + 1 + from, to - from)) +
             use.text.substr(writtenTokens[p + k - 1].end);
    }
    return use.text;
  }

  // File text with the uses of the macros that open or close braces that the configuration's run of it (configured, the
  // text as that run configured it, the branches it drops blank) found, as C has them there (Preprocessed::braceUses),
  // written out where C++ reads them as declarations at namespace scope: a use that starts a declaration (the first word
  // on its line, or after a `;`, `{` or `}`) where each brace open is a namespace's, a linkage block's (`extern "C" {`)
  // or one that a use written out opened, and whose text closes only such braces; written on its line, so that the lines
  // after it stay where they were. Wherever they are: diagnostic pragmas (nothing), the heads of a try block, a catch
  // clause (a function-like macro's, written out with its arguments) or statements, and a function-like macro's text
  // that goes on from the words before it (macroContinuation) or nothing; an access specifier where its `:` follows. In
  // code (a function's, a class's or an initializer's braces), a use that starts a statement whose text is nothing or
  // statements, and one after an initializer's `{` or an item's `,` whose text is items that carry their own comma; not
  // one of inCodeOnly (cppBraceMacroNames) at namespace scope. A use whose arguments go on over lines is written on its
  // first line, as many line breaks after it. Empty where it writes none out.
  std::string cppBraceMacrosWrittenOut(const std::string& configured, std::string_view text, const std::vector<Preprocessed::BraceUse>& uses,
                                       const std::set<std::string>& inCodeOnly)
  {
    enum class Brace
    {
      Namespace, // (a namespace's or a linkage block's)
      Macro,     // (opened by a use written out)
      Code
    };
    struct State
    {
      std::vector<Brace> braces;
      bool namespaceNext = false; // (a `namespace` read, its `{` not yet)
      int externNext = 0;         // (`extern` read, 1, and its string literal, 2: `extern "C" {`)
      char previous = ';';        // (the last token read: its character, a name's first; `;` at the text's start)
      bool labelColon = false;    // (the last token read is a `:` that is no part of a `::`)
      std::string word;           // (the last token read, where it is a word)
    } state;
    // (a token of s read, of a use's text written out where `macro`: false where it closes a brace the code opened, or a
    // namespace's where the text is not namespaces closed alone, namespaceMacroBraces: a `}` of a block that a
    // function-like macro opened, which stays a name, Blender's END_DVAR_TYPEDEF after BEGIN_DVAR_TYPEDEF(type))
    bool namespaces = false;
    auto read = [&](const std::string& s, const CToken& token, bool macro)
    {
      char c = s[token.begin];
      std::string word = token.kind == CToken::Kind::Word ? s.substr(token.begin, token.end - token.begin) : std::string();
      if (word == "extern")
        state.externNext = 1;
      else
        state.externNext = state.externNext == 1 && token.kind == CToken::Kind::Literal ? 2 : state.externNext == 2 && c == '{' ? 3 : 0;
      if (word == "namespace")
        state.namespaceNext = true;
      else if (c == '{' && token.kind == CToken::Kind::Punctuator)
      {
        state.braces.push_back(state.namespaceNext || state.externNext == 3 ? Brace::Namespace : macro ? Brace::Macro : Brace::Code);
        state.namespaceNext = false;
      }
      else if (c == '}' && token.kind == CToken::Kind::Punctuator)
      {
        if (macro && (state.braces.empty() || state.braces.back() == Brace::Code || (state.braces.back() == Brace::Namespace && !namespaces)))
          return false;
        if (!state.braces.empty())
          state.braces.pop_back();
      }
      else if (c == ';' || c == '=' || c == '(')
        state.namespaceNext = false; // (an alias, `namespace fs = std::filesystem;`, or `using namespace x;`)
      state.previous = token.kind == CToken::Kind::Literal ? '"' : c;
      state.labelColon = c == ':' && token.kind == CToken::Kind::Punctuator && (token.begin == 0 || s[token.begin - 1] != ':') &&
                         (token.end >= s.size() || s[token.end] != ':');
      state.word = std::move(word);
      return true;
    };
    std::string out;
    size_t from = 0, next = 0;
    bool lineStart = true;
    CToken token;
    for (size_t i = 0; cppNextTextToken(configured, i, lineStart, token);)
    {
      if (token.kind == CToken::Kind::Directive)
        continue;
      while (next < uses.size() && uses[next].at < token.begin)
        ++next;
      if (next < uses.size() && uses[next].at == token.begin && token.kind == CToken::Kind::Word &&
          configured.compare(token.begin, token.end - token.begin, uses[next].name) == 0)
      {
        const Preprocessed::BraceUse& use = uses[next++];
        if (diagnosticPragmasOnly(use.text))
        {
          out.append(text, from, token.begin - from);
          from = token.end;
          continue;
        }
        if (use.text == "try" || catchHead(use.text) || statementHeads(use.text, {}) || use.text == "if" || use.text == "if constexpr" ||
            (use.end != token.end && (use.text.empty() || macroContinuation(use.text))))
        {
          out.append(text, from, token.begin - from);
          // (a use whose arguments go on over lines: its arguments as written where the text has them so, the other line
          // breaks after it, so that the lines after it stay where they were)
          size_t lineBreaks = size_t(std::count(text.begin() + token.begin, text.begin() + use.end, '\n'));
          out += argumentsAsWritten(configured, text, token.end, use, lineBreaks);
          out.append(lineBreaks, '\n');
          from = use.end;
          read(configured, token, false);
          // (a function-like macro's arguments, read as the code they are)
          while (i < use.end && cppNextTextToken(configured, i, lineStart, token))
            read(configured, token, false);
          continue;
        }
        // (a use of a macro of a declared name (cppBraceMacroNames' declaratorNameMacro): written out, so that the parse
        // reads the name, the line breaks of its arguments after it, wherever it is: before the parameters of a function
        // or of a pointer to one, before a call's arguments, and where it names a type, glog's `ElfW(Half) sh_num` with
        // link.h's ElfW, which pastes Elf64_Half: written out only before a `(` until 2026-12-14, the parse lost at it in a
        // function's parameters, "expected ')' after parameters", and a block's `ElfW(Ehdr) elf_header;` was an
        // expression to it)
        if (std::string name = use.end != token.end ? declaratorNameText(use.text) : std::string(); !name.empty())
        {
          out.append(text, from, token.begin - from);
          out += name;
          out.append(size_t(std::count(text.begin() + token.begin, text.begin() + use.end, '\n')), '\n');
          from = use.end;
          read(configured, token, false);
          while (i < use.end && cppNextTextToken(configured, i, lineStart, token))
            read(configured, token, false);
          continue;
        }
        if (use.end != token.end)
        {
          read(configured, token, false); // (a function-like macro of another text: as written)
          continue;
        }
        if (use.text == "public" || use.text == "protected" || use.text == "private")
        {
          size_t k = i;
          bool afterLineStart = lineStart, found = false;
          CToken after;
          while ((found = cppNextTextToken(configured, k, afterLineStart, after)) && after.kind == CToken::Kind::Directive)
            ;
          if (found && configured[after.begin] == ':' && configured.compare(after.begin, 2, "::") != 0)
          {
            out.append(text, from, token.begin - from);
            out += use.text;
            from = token.end;
          }
          read(configured, token, false);
          continue;
        }
        // (in code, a function's body or a class's or an initializer's braces: a use that starts a statement, after a `;`,
        // a brace, a label's `:`, `else` or `do`, whose text is nothing or statements, written out (the parse read its name as
        // the start of an expression or a declaration, and lost at the statement after it, Bullet's `DBVT_CHECKTYPE
        // policy.Process(root);` with an empty DBVT_CHECKTYPE, Cycles' `IF_NOT_USING_EMBREE { ... }`, which is nothing
        // without Embree on the GPU); one of nothing or of balanced braces where a `;` follows it stays (the parse reads
        // `NAME;`); and a use after an initializer's `{` or an item's `,` whose text is items that carry their own comma,
        // written out (Blender's `V3D_S3D_CAMERA_LEFT V3D_S3D_CAMERA_RIGHT V3D_S3D_CAMERA_S3D{0, nullptr, 0, nullptr,
        // nullptr}`, where the parse lost the initializer, and with it the namespace around it). Its braces are read as a use
        // written out at namespace scope reads them: one that closes a brace it did not open stays.)
        bool inCode = std::any_of(state.braces.begin(), state.braces.end(), [](Brace b) { return b == Brace::Code; });
        bool startsStatement = state.previous == ';' || state.previous == '{' || state.previous == '}' || state.labelColon ||
                               state.word == "else" || state.word == "do";
        bool items = (state.previous == '{' || state.previous == ',') && initializerItemsText(use.text);
        if (inCode && ((startsStatement && (use.text.empty() || statementsText(use.text))) || items))
        {
          size_t k = i;
          bool afterLineStart = lineStart, found = false;
          CToken after;
          while ((found = cppNextTextToken(configured, k, afterLineStart, after)) && after.kind == CToken::Kind::Directive)
            ;
          auto [depth, closesOutside] = macroBraces(use.text);
          bool semicolonAfter = found && configured[after.begin] == ';';
          if (!items && semicolonAfter && depth == 0 && !closesOutside)
          {
            read(configured, token, false);
            continue;
          }
          State saved = state;
          namespaces = false;
          bool written = true, useLineStart = false;
          CToken part;
          for (size_t k2 = 0; written && cppNextTextToken(use.text, k2, useLineStart, part);)
            written = read(use.text, part, true);
          if (written)
          {
            out.append(text, from, token.begin - from);
            out += use.text;
            from = token.end;
            continue;
          }
          state = std::move(saved);
          read(configured, token, false);
          continue;
        }
        size_t before = token.begin == 0 ? std::string::npos : configured.find_last_not_of(" \t", token.begin - 1);
        bool startsDeclaration = state.previous == ';' || state.previous == '{' || state.previous == '}' || before == std::string::npos ||
                                 configured[before] == '\n';
        if (startsDeclaration && !inCodeOnly.count(use.name) &&
            std::all_of(state.braces.begin(), state.braces.end(), [](Brace b) { return b != Brace::Code; }))
        {
          State saved = state;
          namespaces = namespaceMacroBraces(use.text) < 0;
          bool written = true, useLineStart = false;
          CToken part;
          for (size_t k = 0; written && cppNextTextToken(use.text, k, useLineStart, part);)
            written = read(use.text, part, true);
          if (written)
          {
            out.append(text, from, token.begin - from);
            out += use.text;
            from = token.end;
            continue;
          }
          state = std::move(saved);
        }
      }
      read(configured, token, false);
    }
    if (from == 0)
      return std::string();
    out.append(text, from, std::string_view::npos);
    return out;
  }

  // Where a text's statements begin: its own beginning and the end of each `;`, `{` and `}`, but those of an expression's
  // braces, which hold no `;` and stand in parentheses or have the expression go on after them (`set(Pair{a, b});`,
  // `Pair{a, b}.sum()`). openedAt gets each `}`'s end with its `{`.
  std::vector<uint32_t> statementBegins(const std::string& text, std::map<uint32_t, uint32_t>& openedAt)
  {
    struct Bracket
    {
      char open;
      uint32_t at;
      size_t begin = 0; // (a `{`'s own place in begins)
      bool statements = false;
    };
    std::vector<std::pair<uint32_t, bool>> begins = {{0, true}}; // (and whether it is one)
    std::vector<Bracket> brackets;
    std::optional<size_t> closed; // (the `{` of the `}` just before the token, by its place in begins)
    bool lineStart = true;
    CToken token;
    for (size_t i = 0; cppNextTextToken(text, i, lineStart, token);)
    {
      const std::optional<size_t> before = closed;
      closed.reset();
      if (token.kind != CToken::Kind::Punctuator)
        continue;
      const char c = text[token.begin];
      if (before && (strchr(")],.?=<>|^%/!", c) || (c == '-' && token.begin + 1 < text.size() && text[token.begin + 1] == '>')))
        begins[*before].second = begins.back().second = false;
      if (c == '(' || c == '[' || c == '{')
        brackets.push_back({c, uint32_t(token.begin), begins.size()});
      else if (c == ')' || c == ']')
      {
        if (!brackets.empty() && brackets.back().open == (c == ')' ? '(' : '['))
          brackets.pop_back();
      }
      else if (c == ';' && !brackets.empty())
        brackets.back().statements = true;
      if (c != ';' && c != '{' && c != '}')
        continue;
      begins.push_back({uint32_t(token.end), true});
      if (c != '}')
        continue;
      while (!brackets.empty() && brackets.back().open != '{')
        brackets.pop_back();
      if (brackets.empty())
        continue;
      const Bracket brace = brackets.back();
      brackets.pop_back();
      openedAt[uint32_t(token.end)] = brace.at;
      const bool inBraces = brackets.empty() || brackets.back().open == '{';
      if (brace.statements)
      {
        if (inBraces && !brackets.empty())
          brackets.back().statements = true;
      }
      else if (inBraces)
        closed = brace.begin;
      else
        begins[brace.begin].second = begins.back().second = false;
    }
    std::vector<uint32_t> result;
    for (const auto& [at, begin] : begins)
      if (begin)
        result.push_back(at);
    return result;
  }

  // File text with the uses of the program's macros (Preprocessed::macroUses) written out, as C++ has them, that stand where
  // the parse does not read a name or a call: SourceConfiguration::writeOutMacrosNotRead. configured is the text as the
  // parse reads it, errorsIn the offsets of its errors in such a text. The errors in turn, from the first: the uses in the
  // statement it is in (statementBegins) are written out and the file parsed again, and they stay so where its next error is
  // further on; else, tried in turn,
  // - with them, those before them that open the braces which they close (mantaflow's `LOOP_NEIGHBORS_BEGIN(points, p, r)
  //   ... LOOP_NEIGHBORS_END`, five `for`s' braces);
  // - for the first statement in braces, those before the braces, alone and with them (abseil's `ABSL_INTERNAL_TRY { f(); }`);
  // - those before the braces that end right before it (ufbx's `typedef enum ufbx_axis UFBX_ENUM_REPR { ... } ufbx_axis;`,
  //   `: int`), alone, with those in the braces and with these and them;
  // - the one before it whose text opens or closes a brace (Blender's `END_DVAR_TYPEDEF, };`, a `}`), and all of those
  //   together (toml++'s `TOML_NAMESPACE_START { ... } TOML_NAMESPACE_END;`, twice in a file: `namespace toml { inline namespace
  //   v3` and `} static_assert(true)`, whose missing braces are an error at the file's end).
  // Any other error stays, with its statement as it is, a construct that the parse does not read. A use whose arguments go
  // on over lines is written on its first line, as many line breaks after it (argumentsAsWritten). Empty where it writes
  // none out.
  std::string macrosNotReadWrittenOut(const std::string& configured, std::string_view text, const std::vector<Preprocessed::MacroUse>& uses,
                                      const std::function<std::vector<uint32_t>(const std::string&)>& errorsIn)
  {
    std::vector<std::optional<Preprocessed::BraceUse>> writtenOut(uses.size()); // (each once it is asked for)
    std::vector<char> asked(uses.size()), out(uses.size());
    auto asCppHas = [&](size_t u) -> const std::optional<Preprocessed::BraceUse>&
    {
      const Preprocessed::MacroUse& use = uses[u];
      if (!asked[u])
      {
        asked[u] = 1;
        if (std::optional<std::string> written = use.written ? std::optional(use.text) : macroUseText(use.text, use.table, {}))
          writtenOut[u] = Preprocessed::BraceUse{use.at, use.end, use.name, std::move(*written)};
      }
      return writtenOut[u];
    };
    struct Piece
    {
      uint32_t in, at; // (its offset in the text made, and in the file's)
      bool use;
    };
    auto withUsesOut = [&](std::string_view of, std::vector<Piece>* pieces)
    {
      std::string made;
      uint32_t from = 0;
      for (size_t u = 0; u < uses.size(); ++u)
        if (out[u] && uses[u].at >= from)
        {
          const Preprocessed::BraceUse& use = *asCppHas(u);
          if (pieces)
            pieces->push_back({uint32_t(made.size()), from, false});
          made.append(of, from, use.at - from);
          if (pieces)
            pieces->push_back({uint32_t(made.size()), use.at, true});
          size_t lineBreaks = size_t(std::count(text.begin() + use.at, text.begin() + use.end, '\n'));
          made += argumentsAsWritten(configured, of, use.at + use.name.size(), use, lineBreaks);
          made.append(lineBreaks, '\n');
          from = use.end;
        }
      if (pieces)
        pieces->push_back({uint32_t(made.size()), from, false});
      made.append(of, from, std::string_view::npos);
      return made;
    };
    // (the errors' offsets in the file, one in a use written out where the use begins)
    auto errors = [&]
    {
      std::vector<Piece> pieces;
      std::vector<uint32_t> found = errorsIn(withUsesOut(configured, &pieces));
      for (uint32_t& e : found)
      {
        const Piece& piece = *(std::upper_bound(pieces.begin(), pieces.end(), e, [](uint32_t at, const Piece& p) { return at < p.in; }) - 1);
        e = piece.use ? piece.at : piece.at + (e - piece.in);
      }
      std::sort(found.begin(), found.end());
      return found;
    };
    std::map<uint32_t, uint32_t> openedAt; // (the end of a `}` -> its `{`)
    const std::vector<uint32_t> begins = statementBegins(configured, openedAt);
    std::vector<uint32_t> found = errors();
    uint32_t done = 0; // (the errors before it stay)
    for (;;)
    {
      auto error = std::lower_bound(found.begin(), found.end(), done);
      if (error == found.end())
        break;
      const auto next = std::upper_bound(begins.begin(), begins.end(), *error);
      const uint32_t begin = *(next - 1), end = next == begins.end() ? uint32_t(configured.size()) : *next;
      // (the uses from one offset to another that are not written out yet, one in another's arguments with it)
      auto usesIn = [&](uint32_t from, uint32_t to)
      {
        std::vector<size_t> in;
        uint32_t covered = from;
        for (size_t u = size_t(std::lower_bound(uses.begin(), uses.end(), from, [](const Preprocessed::MacroUse& use, uint32_t at) { return use.at < at; }) -
                               uses.begin());
             u < uses.size() && uses[u].at < to; ++u)
          if (uses[u].at >= covered && (out[u] || asCppHas(u)))
          {
            if (!out[u])
              in.push_back(u);
            covered = uses[u].end;
          }
        return in;
      };
      auto readsFurther = [&](const std::vector<size_t>& tried)
      {
        if (tried.empty())
          return false;
        for (size_t u : tried)
          out[u] = 1;
        const uint32_t from = std::min(begin, uses[tried.front()].at);
        std::vector<uint32_t> after = errors();
        if (auto still = std::lower_bound(after.begin(), after.end(), from); still == after.end() || *still > *error)
        {
          found = std::move(after);
          done = std::min(done, from);
          return true;
        }
        for (size_t u : tried)
          out[u] = 0;
        return false;
      };
      const std::vector<size_t> here = usesIn(begin, end);
      auto withThese = [](std::vector<size_t> before, const std::vector<size_t>& these)
      {
        before.insert(before.end(), these.begin(), these.end());
        return before;
      };
      auto headOf = [&](uint32_t brace) { return *(std::upper_bound(begins.begin(), begins.end(), brace) - 1); };
      if (readsFurther(here))
        continue;
      int depth = 0, closed = 0; // (of the braces the statement's uses open and close: how many of those before it they close)
      for (size_t u : here)
        for (int brace : bracesOf(asCppHas(u)->text))
          closed = std::max(closed, -(depth += brace));
      std::vector<size_t> opening;
      for (size_t u = here.empty() ? 0 : here.front(); closed > 0 && u-- > 0;)
        if (!out[u] && asCppHas(u))
          if (const std::vector<int> braces = bracesOf(asCppHas(u)->text); !braces.empty())
          {
            opening.insert(opening.begin(), u);
            closed -= std::accumulate(braces.begin(), braces.end(), 0);
          }
      if (!opening.empty() && closed <= 0 && readsFurther(withThese(opening, here)))
        continue;
      if (begin > 0 && configured[begin - 1] == '{')
      {
        const std::vector<size_t> head = usesIn(headOf(begin - 1), begin - 1);
        if (!head.empty() && (readsFurther(head) || readsFurther(withThese(head, here))))
          continue;
      }
      if (auto braces = openedAt.find(begin); braces != openedAt.end())
      {
        const uint32_t head = headOf(braces->second);
        const std::vector<size_t> before = usesIn(head, braces->second);
        if (!before.empty() && (readsFurther(before) || readsFurther(usesIn(head, begin)) || readsFurther(usesIn(head, end))))
          continue;
      }
      std::vector<size_t> unbalanced;
      for (size_t u : usesIn(0, begin))
        if (auto [depth, closesOutside] = macroBraces(asCppHas(u)->text); depth != 0 || closesOutside)
          unbalanced.push_back(u);
      if (unbalanced.empty() || (!readsFurther({unbalanced.back()}) && !readsFurther(unbalanced)))
        done = std::max(end, *error + 1);
    }
    return std::find(out.begin(), out.end(), 1) == out.end() ? std::string() : withUsesOut(text, nullptr);
  }
}

// C++: the object-like macros that the texts define with a text whose braces do not balance, in one definition at least
// (Blender's MaterialX node macros: node_parser.h's `#define NODE_SHADER_MATERIALX_BEGIN class MaterialXNodeParser :
// public materialx::NodeParser { ... }; materialx::NodeItem MaterialXNodeParser::compute() { using NodeItem =
// materialx::NodeItem;` and its NODE_SHADER_MATERIALX_END, `} static void node_shader_materialx(...) { ... }`), and
// those whose text names such a macro, in any branch, but a definition for C alone (cplusplusBranch): the macros whose
// uses the configuration writes out as C has them there (SourceConfiguration's braceMacros). A macro whose body is
// namespaces opened or closed alone is one too: writeOutNamespaceMacros writes out those of one body. And those of
// json.hpp that the parse cannot read as a name, in one definition at least: an access specifier (`#define
// JSON_PRIVATE_UNLESS_TESTED private`, `public` in its tests), diagnostic pragmas (JSON_HEDLEY_DIAGNOSTIC_PUSH,
// `_Pragma("clang diagnostic push")` with clang), a try block's head (`#define JSON_TRY try`, `if(true)` without
// exceptions) and, function-like, a catch clause's (`#define JSON_CATCH(exception) catch(exception)`, `if(false)`), and
// a template's head (NLOHMANN_BASIC_JSON_TPL_DECLARATION, `template<template<typename, typename, typename...> class
// ObjectType, ...>`, before `std::string to_string(const NLOHMANN_BASIC_JSON_TPL& j)`). And, in inCodeOnly too, those
// written out in code alone, in one definition at least: statements (statementsText), a statement's heads, `if` or `if
// constexpr` alone (toml11's TOML11_CONSTEXPR_IF), initializer items that carry their own comma (initializerItemsText),
// and, function-like, an `if`'s head (Cycles' IF_KERNEL_NODES_FEATURE), and those whose text names them.
std::set<std::string> cppBraceMacroNames(const std::vector<std::string*>& texts, std::set<std::string>* inCodeOnly)
{
  std::map<std::string, std::set<std::string>> bodies;
  // (function-like macros of a catch clause's head or of a text that goes on from the words before it, in a definition at
  // least)
  std::set<std::string> functionLike;
  // (function-like macros of an `if`'s head, in a definition at least: Cycles' IF_KERNEL_NODES_FEATURE)
  std::set<std::string> functionHeads;
  // (each function-like macro's definitions: its parameters and its text)
  std::map<std::string, std::set<std::pair<std::vector<std::string>, std::string>>> functionBodies;
  for (const std::string* text : texts)
  {
    if (text->find("define") == std::string::npos)
      continue;
    bool lineStart = true;
    CToken token;
    std::vector<int> branches; // (the conditional directives open at the line, cplusplusBranch)
    for (size_t i = 0; cppNextTextToken(*text, i, lineStart, token);)
    {
      if (token.kind != CToken::Kind::Directive)
        continue;
      size_t end = token.begin, after = 0;
      std::string line = cMacroLogicalLine(*text, token.begin, end);
      std::string word = cDirectiveWord(line, after);
      if (word == "if" || word == "ifdef" || word == "ifndef")
        branches.push_back(cplusplusBranch(word, line.substr(after)));
      else if ((word == "else" || word == "elif") && !branches.empty())
        branches.back() = branches.back() == 1 ? -1 : word == "else" ? -branches.back() : 0;
      else if (word == "endif" && !branches.empty())
        branches.pop_back();
      if (word != "define" || std::find(branches.begin(), branches.end(), -1) != branches.end())
        continue;
      size_t k = line.find_first_not_of(' ', after);
      std::string name = k == std::string::npos ? std::string() : cMacroIdentifierAt(line, k);
      if (name.empty())
        continue;
      if (!(k + name.size() < line.size() && line[k + name.size()] == '('))
        bodies[name].insert(cMacroCollapsed(cMacroWithoutComments(line.substr(k + name.size()))));
      else if (size_t close = line.find(')', k + name.size()); close != std::string::npos)
      {
        std::string body = cMacroCollapsed(cMacroWithoutComments(line.substr(close + 1)));
        if (catchHead(body) || macroContinuation(body))
          functionLike.insert(name);
        else if (statementHeads(body, {}) && body.compare(0, 2, "if") == 0)
          functionHeads.insert(name);
        std::vector<std::string> parameters;
        for (const std::string& parameter : macroTextTokens(line.substr(k + name.size() + 1, close - k - name.size() - 1)))
          if (parameter != ",")
            parameters.push_back(parameter);
        functionBodies[name].insert({std::move(parameters), std::move(body)});
      }
    }
  }
  std::set<std::string> names = functionLike;
  // (statements and initializer items, written out in code alone, and a function-like macro of an `if`'s head:
  // cppBraceMacrosWrittenOut)
  std::set<std::string> code = functionHeads;
  for (const auto& [name, of] : bodies)
    for (const std::string& body : of)
    {
      if (auto [depth, closesOutside] = macroBraces(body); depth != 0 || closesOutside || body == "public" || body == "protected" ||
                                                             body == "private" || body == "try" || diagnosticPragmasOnly(body) ||
                                                             templateHead(body))
        names.insert(name);
      if (statementsText(body) || statementHeads(body, {}) || initializerItemsText(body) || body == "if" || body == "if constexpr")
        code.insert(name);
    }
  // (and those that name them, at any depth)
  auto naming = [&](std::set<std::string>& of)
  {
    for (bool more = !of.empty(); more;)
    {
      more = false;
      for (const auto& [name, defined] : bodies)
        if (!of.count(name))
          for (const std::string& body : defined)
          {
            bool names = false;
            for (size_t i = 0; i < body.size() && !names; ++i)
              if (size_t end = cMacroLiteralEnd(body, i); end != i)
                i = end;
              else if ((isalpha((unsigned char)body[i]) || body[i] == '_') && (i == 0 || !isIdentChar(body[i - 1])))
              {
                std::string word = cMacroIdentifierAt(body, i);
                names = of.count(word) != 0;
                i += word.size() - 1;
              }
            if (names)
            {
              of.insert(name);
              more = true;
              break;
            }
          }
    }
  };
  naming(names);
  naming(code);
  for (const std::string& name : code)
    if (names.insert(name).second && inCodeOnly)
      inCodeOnly->insert(name);
  // (and the function-like macros of a declared name in each of their definitions, declaratorNameMacro, which the parse
  // cannot read before the parameters of a function or of a pointer to one, `bool BVH_FUNCTION_FULL_NAME(BVH)(KernelGlobals
  // kg, ...)`: their uses there written out, those of the name of a function called too, cppBraceMacrosWrittenOut; and an
  // object-like macro whose text is such a macro's name in each of its definitions, Blender's uv_parametrizer.cc's
  // `#define UNUSED_FUNCTION_NO_SLIM UNUSED_FUNCTION`)
  std::set<std::string> declarators = declaratorNameMacros(functionBodies, names);
  for (const std::string& name : declarators)
    if (auto object = bodies.find(name);
        object == bodies.end() || std::all_of(object->second.begin(), object->second.end(), [&](const std::string& body) { return declarators.count(body) != 0; }))
      names.insert(name);
  for (const auto& [name, of] : bodies)
    if (!names.count(name) && !functionBodies.count(name) &&
        std::all_of(of.begin(), of.end(), [&](const std::string& body) { return declarators.count(body) != 0; }))
      names.insert(name);
  return names;
}

namespace
{
  // A macro of a header whose macros are written out in the texts (writeOutHeaderMacros): a function-like one's
  // parameters and body, an object-like one's body.
  struct WrittenOutMacro
  {
    bool function = false;
    CMacroDefinition definition;
  };

  // The text t with the uses of macros in it written out as the preprocessor writes them, but those of the names in hidden
  // (C's rescan of a macro's expansion leaves its own name: `#define Py_TYPE(ob) Py_TYPE((PyObject *)(ob))`). A
  // function-like macro's arguments are written out before they go in, but where its body stringizes or pastes them
  // (cMacroExpansion's raw arguments); its name with no `(` after it in t stays a name.
  std::string writtenOutMacroText(const std::string& t, const std::map<std::string, WrittenOutMacro>& macros,
                                  std::set<std::string>& hidden)
  {
    std::string out;
    size_t from = 0;
    bool lineStart = false;
    CToken token;
    for (size_t i = 0; cppNextTextToken(t, i, lineStart, token);)
    {
      if (token.kind != CToken::Kind::Word)
        continue;
      std::string name = t.substr(token.begin, token.end - token.begin);
      auto macro = macros.find(name);
      if (macro == macros.end())
        continue;
      // (a name its own expansion leaves is a name for good, as C paints it, also where a later rescan reads it again:
      // the one Py_TYPE(x) leaves inside PyType_FastSubclass(Py_TYPE(x), flag)'s expansion; marked by a \x01 before it,
      // which the use's text loses)
      if (bool painted = token.begin > 0 && t[token.begin - 1] == '\x01'; painted || hidden.count(name))
      {
        if (!painted)
        {
          out.append(t, from, token.begin - from);
          out += '\x01';
          from = token.begin;
        }
        continue;
      }
      std::string expansion;
      size_t end = token.end;
      if (macro->second.function)
      {
        size_t open = t.find_first_not_of(" \t\r\n", token.end);
        std::vector<std::string> args;
        size_t close = open == std::string::npos || t[open] != '(' ? std::string::npos : cMacroArguments(t, open, macro->second.definition, args);
        if (close == std::string::npos)
          continue;
        std::vector<std::string> expanded;
        for (const std::string& arg : args)
          expanded.push_back(writtenOutMacroText(arg, macros, hidden));
        expansion = cMacroExpansion(macro->second.definition, args, &expanded);
        end = close + 1;
        i = end;
      }
      else
        expansion = macro->second.definition.body;
      hidden.insert(name);
      expansion = writtenOutMacroText(expansion, macros, hidden);
      hidden.erase(name);
      out.append(t, from, token.begin - from);
      out += expansion;
      from = end;
    }
    out.append(t, from, std::string::npos);
    return out;
  }

  // Where the body of the #define at offset at of text (its `#`) starts: after its name, and its parameters' `)`.
  size_t cDefineBodyStart(const std::string& text, size_t at, size_t end)
  {
    size_t k = text.find("define", at);
    if (k == std::string::npos || k >= end)
      return end;
    k = text.find_first_not_of(" \t", k + 6);
    if (k == std::string::npos || k >= end)
      return end;
    k += cMacroIdentifierAt(text, k).size();
    if (k < end && text[k] == '(')
    {
      size_t close = text.find(')', k);
      return close == std::string::npos || close >= end ? end : close + 1;
    }
    return k;
  }
}

// The headers that overrides/expand-macros.txt names `written-out HEADER` (a header of the conversion's own, beside the
// list where its path is relative: Blender's fork gives Python's macros so, which kpp's import of Python's headers does
// not carry): their macros are written out in the texts before anything reads them, wherever a text uses them, as the
// preprocessor writes them, in code and in the bodies of the texts' own macros (not where `#` or `##` takes the name, nor
// a use there whose arguments go on over a line, which the conversion writes out where it writes that macro out). So
// the conversion reads what the preprocessor makes of them as code: a struct's members (`PyObject_HEAD`, `PyObject
// ob_base;`), the braces of a static object's initializer (`PyVarObject_HEAD_INIT(nullptr, 0)`) and of a block
// (`Py_BEGIN_ALLOW_THREADS`), a statement (`Py_RETURN_NONE`). Written out at its uses as the conversion writes a
// header's macros, such a name was a name to the conversion's parse, which lost the declarations around it: a file's
// static object was no file's own, and the struct's members were not read. A use spread over several lines is one line
// and as many line breaks after it, so that the lines after it stay where they were. Such a header is #defines alone,
// and its names are no text's macros: anything else is an error. Returns the errors, empty if none.
std::string writeOutHeaderMacros(const std::filesystem::path& overridesDir, const std::vector<std::filesystem::path>& paths,
                                 const std::vector<std::string*>& texts)
{
  std::string list;
  std::filesystem::path listPath = overridesDir / "expand-macros.txt";
  std::error_code ec;
  if (overridesDir.empty() || !std::filesystem::exists(listPath, ec) || !readFile(listPath, list))
    return std::string();
  std::string errors;
  std::map<std::string, WrittenOutMacro> macros;
  std::map<std::string, std::string> headerOf; // (each name's header, for the errors)
  // (the macro a directive's logical line defines, in macro: its name, or nothing for another line)
  auto defined = [](const std::string& directive, WrittenOutMacro& macro) -> std::string
  {
    size_t after = 0;
    if (cDirectiveWord(directive, after) != "define")
      return std::string();
    size_t k = directive.find_first_not_of(' ', after);
    std::string name = k == std::string::npos ? std::string() : cMacroIdentifierAt(directive, k);
    if (name.empty())
      return name;
    macro = WrittenOutMacro();
    macro.function = k + name.size() < directive.size() && directive[k + name.size()] == '(';
    if (macro.function)
      cMacroDefined(directive, macro.definition);
    else
      macro.definition.body = cMacroCollapsed(cMacroWithoutComments(directive.substr(k + name.size())));
    return name;
  };
  for (size_t pos = 0; pos < list.size();)
  {
    size_t lineEnd = list.find('\n', pos);
    if (lineEnd == std::string::npos)
      lineEnd = list.size();
    std::string line = list.substr(pos, lineEnd - pos);
    pos = lineEnd + 1;
    size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
    if (a == std::string::npos || line.compare(a, 12, "written-out ") != 0)
      continue;
    size_t from = line.find_first_not_of(" \t", a + 12);
    std::filesystem::path path = line.substr(from, b + 1 - from);
    if (path.is_relative())
      path = overridesDir / path;
    std::string header;
    if (!readFile(path, header))
    {
      errors += listPath.generic_string() + ": error: cannot read " + path.generic_string() + ", a header of macros written out\n";
      continue;
    }
    bool lineStart = true;
    CToken token;
    for (size_t i = 0; cppNextTextToken(header, i, lineStart, token);)
    {
      size_t end = token.begin;
      WrittenOutMacro macro;
      std::string name = token.kind == CToken::Kind::Directive ? defined(cMacroLogicalLine(header, token.begin, end), macro) : std::string();
      if (name.empty())
      {
        errors += path.generic_string() + ":" + std::to_string(std::count(header.begin(), header.begin() + token.begin, '\n') + 1) +
                  ": error: a header of macros written out (expand-macros.txt) has #defines alone\n";
        break;
      }
      macros[name] = std::move(macro);
      headerOf[name] = path.generic_string();
    }
  }
  if (macros.empty() || !errors.empty())
    return errors;
  for (size_t t = 0; t < texts.size(); ++t)
  {
    std::string& text = *texts[t];
    bool any = false;
    for (const auto& [name, macro] : macros)
      if ((any = text.find(name) != std::string::npos))
        break;
    if (!any)
      continue;
    // (a text that defines them as the header does is the library's own header, which the conversion's copies: it stays
    // as it is; one that defines one of them otherwise, or undefines one, is an error)
    bool library = false;
    {
      bool lineStart = true;
      CToken token;
      for (size_t i = 0; cppNextTextToken(text, i, lineStart, token);)
      {
        if (token.kind != CToken::Kind::Directive)
          continue;
        size_t end = token.begin, after = 0;
        std::string directive = cMacroLogicalLine(text, token.begin, end);
        std::string word = cDirectiveWord(directive, after);
        size_t k = word == "undef" ? directive.find_first_not_of(' ', after) : std::string::npos;
        WrittenOutMacro macro;
        std::string name = word == "define" ? defined(directive, macro) : k != std::string::npos ? cMacroIdentifierAt(directive, k) : std::string();
        auto known = macros.find(name);
        if (known == macros.end())
          continue;
        if (word == "define" && macro.function == known->second.function && macro.definition.params == known->second.definition.params &&
            macro.definition.body == known->second.definition.body)
        {
          library = true;
          continue;
        }
        errors += paths[t].generic_string() + ":" + std::to_string(std::count(text.begin(), text.begin() + token.begin, '\n') + 1) +
                  ": error: #" + word + " of " + name + ", a macro of " + headerOf[name] + " (expand-macros.txt), " +
                  (word == "define" ? "otherwise" : "which the conversion writes out") + "\n";
      }
    }
    if (library)
      continue;
    std::vector<std::pair<std::pair<size_t, size_t>, std::string>> uses; // [begin, end) of each, its replacement
    auto use = [&](size_t begin, size_t end, bool inDirective)
    {
      std::string original = text.substr(begin, end - begin);
      if (inDirective && original.find('\n') != std::string::npos)
        return;
      std::set<std::string> hidden;
      std::string written = writtenOutMacroText(original, macros, hidden);
      written.erase(std::remove(written.begin(), written.end(), '\x01'), written.end());
      if (written == original)
        return;
      uses.push_back({{begin, end}, written + std::string(std::count(original.begin(), original.end(), '\n'), '\n')});
    };
    // (the end of the use whose name is the token at begin..end: a function-like macro's `)`, or npos for none)
    auto useEnd = [&](const CToken& name, const WrittenOutMacro& macro, size_t limit)
    {
      if (!macro.function)
        return name.end;
      size_t open = text.find_first_not_of(" \t\r\n", name.end);
      std::vector<std::string> args;
      size_t close = open == std::string::npos || open >= limit || text[open] != '(' ? std::string::npos
                                                                                     : cMacroArguments(text, open, macro.definition, args);
      return close == std::string::npos || close >= limit ? std::string::npos : close + 1;
    };
    bool lineStart = true;
    CToken token;
    for (size_t i = 0; cppNextTextToken(text, i, lineStart, token);)
    {
      if (token.kind == CToken::Kind::Directive)
      {
        size_t end = token.begin, after = 0;
        if (cDirectiveWord(cMacroLogicalLine(text, token.begin, end), after) != "define")
          continue;
        // (the body's uses, but one that `#` or `##` takes)
        bool bodyLineStart = false;
        CToken inner, previous;
        previous.kind = CToken::Kind::Word;
        for (size_t j = cDefineBodyStart(text, token.begin, token.end); j < token.end && cppNextTextToken(text, j, bodyLineStart, inner);)
        {
          if (inner.begin >= token.end)
            break;
          auto macro = inner.kind == CToken::Kind::Word ? macros.find(text.substr(inner.begin, inner.end - inner.begin)) : macros.end();
          bool taken = previous.kind == CToken::Kind::Punctuator && text[previous.begin] == '#';
          previous = inner;
          if (macro == macros.end() || taken)
            continue;
          size_t stop = useEnd(inner, macro->second, token.end);
          size_t next = stop == std::string::npos ? std::string::npos : text.find_first_not_of(" \t\\\r\n", stop);
          if (stop == std::string::npos || (next != std::string::npos && next < token.end && text[next] == '#'))
            continue;
          use(inner.begin, stop, true);
          j = stop;
        }
        continue;
      }
      if (token.kind != CToken::Kind::Word)
        continue;
      auto macro = macros.find(text.substr(token.begin, token.end - token.begin));
      if (macro == macros.end())
        continue;
      size_t end = useEnd(token, macro->second, text.size());
      if (end == std::string::npos)
        continue;
      use(token.begin, end, false);
      i = end;
    }
    for (auto it = uses.rbegin(); it != uses.rend(); ++it)
      text.replace(it->first.first, it->first.second - it->first.first, it->second);
  }
  return errors;
}

// The build's predefined macros (buildDefines: the compiler's, --convert-predefines FILE's and the -D flags among them),
// as #define lines, one to a macro: for cppSpecifierMacroNames beside the configured texts, in which a header's own
// definition of a macro the build predefines is dropped (gflags.h's `#ifndef GFLAGS_DLL_DECL` / `#define GFLAGS_DLL_DECL`,
// the macro an empty -D flag of Blender's build).
std::string convertPredefinedMacroText()
{
  std::string text;
  for (const auto& [name, entry] : buildDefines())
  {
    if (!isFunctionMacroEntry(entry))
    {
      text += "#define " + name + " " + entry + "\n";
      continue;
    }
    size_t mark = entry.find(functionMacroMark, 1);
    if (mark != std::string::npos)
      text += "#define " + name + "(" + entry.substr(1, mark - 1) + ") " + entry.substr(mark + 1) + "\n";
  }
  return text;
}

// C++: the object-like macros whose every definition in the texts is specifier words, those of storage, linkage or
// inlining and attributes (Cycles' `#define ccl_device static inline`, `#define ccl_device_inline static inline
// __attribute__((always_inline))` and `static __forceinline`, ufbx's ufbx_inline), an explicit specialization's
// `template<>` among them (`#define ccl_device_template_spec template<> inline __attribute__((always_inline))`), nothing
// (`#define ccl_private`) or such macros (`#define ccl_ray_data ccl_private`); not one a text defines function-like too,
// nor C++'s keywords and contextual ones. The parse of the C++ the converter reads takes a name in capitals for a macro
// (`STBTT_DEF int f()`); these are macros whatever their case (until 2026-12-07 `ccl_device int f()` was "a declaration
// that declares nothing", 1,259 of the parse errors of Blender's conversion). With nothingFunctions, the function-like
// macros whose every definition in the texts is nothing, which no text defines object-like, for the parse to pass over
// with their arguments where it passes over those: Vulkan Memory Allocator's `#define VMA_LEN_IF_NOT_NULL(len)` and
// `#define VMA_EXTENDS_VK_STRUCT(s)`, which vk_mem_alloc.h writes after a parameter's `*` and a member's, `const
// VkMemoryRequirements* VMA_NOT_NULL VMA_LEN_IF_NOT_NULL(allocationCount) pVkMemoryRequirements` (until 2026-12-14 the
// parse lost at the parameter, "expected ')' after parameters", and the function's body was not converted). With values,
// the object-like macros whose every definition in the texts begins as no type does, with a literal, `(`, a sign, `{`, a
// keyword of an expression, a call of a literal (Unreal's `TEXT("...")`) or such a macro: no function's parameter begins
// with one, so `Registrar joined(PREFIX SUFFIX);` is an object. With definers, where the texts define each of the names of
// the three, for SourceConfiguration::macroPlaces.
std::set<std::string, std::less<>> cppSpecifierMacroNames(const std::vector<std::string*>& texts,
                                                          std::set<std::string, std::less<>>* specializations,
                                                          std::set<std::string, std::less<>>* nothingFunctions,
                                                          std::set<std::string, std::less<>>* values,
                                                          std::map<std::string, std::vector<MacroDefinitions>, std::less<>>* definers)
{
  std::map<std::string, std::vector<MacroDefinitions>, std::less<>> definedIn;
  std::map<std::string, std::set<std::string>> bodies;
  std::set<std::string> functionLike;
  std::map<std::string, bool> functionOfNothing; // (each function-like macro: whether its every body is nothing)
  for (size_t t = 0; t < texts.size(); ++t)
  {
    const std::string* text = texts[t];
    if (text->find("define") == std::string::npos)
      continue;
    bool lineStart = true;
    CToken token;
    for (size_t i = 0; cppNextTextToken(*text, i, lineStart, token);)
    {
      if (token.kind != CToken::Kind::Directive)
        continue;
      size_t end = token.begin, after = 0;
      std::string line = cMacroLogicalLine(*text, token.begin, end);
      const std::string word = cDirectiveWord(line, after);
      if (word != "define" && word != "undef")
        continue;
      size_t k = line.find_first_not_of(' ', after);
      std::string name = k == std::string::npos ? std::string() : cMacroIdentifierAt(line, k);
      if (name.empty())
        continue;
      if (word == "undef")
      {
        if (auto of = definedIn.find(name); of != definedIn.end() && of->second.back().text == t && of->second.back().ranges.back().second == SIZE_MAX)
          of->second.back().ranges.back().second = token.begin;
        continue;
      }
      std::vector<MacroDefinitions>& of = definedIn[name];
      if (of.empty() || of.back().text != t)
        of.push_back({t, {}});
      if (std::vector<std::pair<size_t, size_t>>& ranges = of.back().ranges; ranges.empty() || ranges.back().second != SIZE_MAX)
        ranges.push_back({token.begin, SIZE_MAX});
      if (k + name.size() < line.size() && line[k + name.size()] == '(')
      {
        functionLike.insert(name);
        size_t close = line.find(')', k + name.size());
        bool nothing = close != std::string::npos && cMacroCollapsed(cMacroWithoutComments(line.substr(close + 1))).empty();
        auto [of, added] = functionOfNothing.try_emplace(name, nothing);
        if (!added)
          of->second = of->second && nothing;
      }
      else
        bodies[name].insert(cMacroCollapsed(cMacroWithoutComments(line.substr(k + name.size()))));
    }
  }
  if (nothingFunctions)
    for (const auto& [name, nothing] : functionOfNothing)
      if (nothing && !bodies.count(name))
        nothingFunctions->insert(name);
  static const std::set<std::string> words = {"static", "inline", "extern", "constexpr", "consteval", "constinit", "thread_local",
                                              "const", "volatile", "register", "__forceinline", "__inline", "__inline__",
                                              "__restrict", "__restrict__", "__vectorcall", "__cdecl", "__stdcall", "__fastcall",
                                              "__thiscall"};
  static const std::set<std::string> keywords = {"final", "override", "import", "module", "true", "false", "nullptr", "this",
                                                 "static", "inline", "extern", "const", "volatile", "constexpr", "auto"};
  std::set<std::string, std::less<>> out;
  // (a body of specifier words, attributes and the names of macros already taken: rounds until none is added)
  auto specifierBody = [&](const std::string& body)
  {
    for (size_t i = 0; i < body.size();)
    {
      if (body[i] == ' ')
        ++i;
      else if (body.compare(i, 3, "\"C\"") == 0)
        i += 3; // (extern "C")
      else if (body.compare(i, 2, "[[") == 0)
      {
        size_t close = body.find("]]", i + 2);
        if (close == std::string::npos)
          return false;
        i = close + 2;
      }
      else if (std::string word = cMacroIdentifierAt(body, i); !word.empty())
      {
        i += word.size();
        if (word == "__attribute__" || word == "__declspec" || word == "alignas")
        {
          size_t open = body.find_first_not_of(' ', i);
          if (open == std::string::npos || body[open] != '(')
            return false;
          int depth = 0;
          for (i = open; i < body.size(); ++i)
            if (body[i] == '(')
              ++depth;
            else if (body[i] == ')' && --depth == 0)
              break;
          if (i++ >= body.size())
            return false;
        }
        else if (word == "template")
        {
          // (an explicit specialization's `template<>`: Cycles' ccl_device_template_spec)
          size_t open = body.find_first_not_of(' ', i);
          size_t close = open == std::string::npos || body[open] != '<' ? std::string::npos
                                                                          : body.find_first_not_of(' ', open + 1);
          if (close == std::string::npos || body[close] != '>')
            return false;
          i = close + 1;
        }
        else if (!words.count(word) && !out.count(word))
          return false;
      }
      else
        return false;
    }
    return true;
  };
  for (bool added = true; added;)
  {
    added = false;
    for (const auto& [name, of] : bodies)
      if (!out.count(name) && !functionLike.count(name) && !keywords.count(name) &&
          std::all_of(of.begin(), of.end(), specifierBody))
      {
        out.insert(name);
        added = true;
      }
  }
  // (those whose every body begins with `template<>`, or with the name of such a macro: the parse reads the name as an
  // explicit specialization's header, so that the declaration after it is a specialization, as the preprocessor makes it,
  // not a function of its own beside the template it specializes)
  auto beginsSpecialization = [&](const std::string& body)
  {
    size_t i = body.find_first_not_of(' ');
    std::string word = i == std::string::npos ? std::string() : cMacroIdentifierAt(body, i);
    if (word != "template")
      return !word.empty() && specializations->count(word) != 0;
    size_t open = body.find_first_not_of(' ', i + word.size());
    size_t close = open == std::string::npos || body[open] != '<' ? std::string::npos : body.find_first_not_of(' ', open + 1);
    return close != std::string::npos && body[close] == '>';
  };
  for (bool added = specializations != nullptr; added;)
  {
    added = false;
    for (const std::string& name : out)
      if (!specializations->count(name) && std::all_of(bodies[name].begin(), bodies[name].end(), beginsSpecialization))
      {
        specializations->insert(name);
        added = true;
      }
  }
  auto beginsAsValue = [&](const std::string& body)
  {
    auto literal = [&](size_t i)
    {
      return i < body.size() && (body[i] == '"' || body[i] == '\'' || isdigit((unsigned char)body[i]) ||
                                 (body[i] == '.' && i + 1 < body.size() && isdigit((unsigned char)body[i + 1])));
    };
    static const std::set<std::string> expressionWords = {"true", "false", "nullptr", "this", "sizeof", "alignof", "new", "static_cast",
                                                          "reinterpret_cast", "const_cast", "dynamic_cast"};
    size_t i = body.find_first_not_of(' ');
    if (i == std::string::npos)
      return false;
    std::string word = cMacroIdentifierAt(body, i);
    if (word.empty())
      return literal(i) || strchr("(-+~!{", body[i]) != nullptr;
    if (expressionWords.count(word) || values->count(word))
      return true;
    i += word.size();
    if (i < body.size() && (body[i] == '"' || body[i] == '\'')) // (a literal's prefix, `L"..."`)
      return true;
    size_t open = body.find_first_not_of(' ', i);
    return open != std::string::npos && body[open] == '(' && literal(body.find_first_not_of(' ', open + 1));
  };
  for (bool added = values != nullptr; added;)
  {
    added = false;
    for (const auto& [name, of] : bodies)
      if (!values->count(name) && !out.count(name) && !functionLike.count(name) && !keywords.count(name) &&
          std::all_of(of.begin(), of.end(), beginsAsValue))
      {
        values->insert(name);
        added = true;
      }
  }
  if (definers)
    for (auto& [name, of] : definedIn)
      if (out.count(name) || (nothingFunctions && nothingFunctions->count(name)) || (values && values->count(name)))
        definers->emplace(name, std::move(of));
  return out;
}
